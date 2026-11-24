//! 落盘路径铁律 —— **所有持久化路径的唯一入口**
//!
//! 规范（《开发指引》第 0 栏）：
//! 1. exe / config / data / log 同在软件根目录同一层
//! 2. 数据库强制落安装目录，禁写 C 盘/其他盘，除非用户手动设置
//! 3. 运行时缓存（含 SQLite 临时文件）也不写 C 盘
//! 4. 日志落 `<软件根>\log`
//!
//! 本文件是全 crate **唯一**允许提到 AppData / LOCALAPPDATA 的地方（仅用于识别旧库做迁移）。

use std::path::{Path, PathBuf};

use crate::config_json::RawConfig;

/// 解析后的全部落盘路径
#[derive(Debug, Clone)]
pub struct AppPaths {
    /// 软件根 = exe 所在目录
    pub install: PathBuf,
    /// 数据目录 `<root>\data`
    pub data: PathBuf,
    /// 日志目录 `<root>\log`
    pub log: PathBuf,
    /// 数据库文件
    pub db: PathBuf,
    /// 启动配置 `config.json`
    pub config: PathBuf,
}

impl AppPaths {
    /// 取 exe 所在目录。失败时退化为当前工作目录（**只在这种极端情况**）。
    pub fn install_dir() -> PathBuf {
        std::env::current_exe()
            .ok()
            .and_then(|p| p.parent().map(|x| x.to_path_buf()))
            .unwrap_or_else(|| std::env::current_dir().unwrap_or_else(|_| PathBuf::from(".")))
    }

    /// 按优先级解析：
    /// `db_override`（命令行） > config.json > settings 表 > 软件根默认值
    ///
    /// 注意：settings 表要在开库之后才能读，所以这里只处理前两层，
    /// 开库后再由 `apply_settings_override` 覆盖。
    pub fn resolve(config_path: &str, db_override: &str) -> Self {
        let install = Self::install_dir();

        let config_file = if config_path.is_empty() {
            install.join("config.json")
        } else {
            Self::absolute(config_path, &install)
        };

        let raw = RawConfig::load(&config_file);

        // 数据库
        let db = if !db_override.is_empty() {
            Self::absolute(db_override, &install)
        } else if !raw.database.is_empty() {
            Self::absolute(&raw.database, &install)
        } else {
            install.join("data").join("index.db")
        };

        // 数据目录 = 数据库所在目录
        let data = db
            .parent()
            .map(|p| p.to_path_buf())
            .unwrap_or_else(|| install.join("data"));

        // 日志目录
        let log = if !raw.log_directory.is_empty() {
            Self::absolute(&raw.log_directory, &install)
        } else {
            install.join("log")
        };

        AppPaths {
            install,
            data,
            log,
            db,
            config: config_file,
        }
    }

    /// 相对路径一律以**软件根**为基准（不是当前工作目录）
    pub fn absolute(p: &str, base: &Path) -> PathBuf {
        let trimmed = p.trim().trim_matches('"');
        let pb = Path::new(trimmed);
        if pb.is_absolute() {
            pb.to_path_buf()
        } else {
            base.join(pb)
        }
    }

    /// 建目录 + 写探针 + 删除，真正确认可写。失败返回可读错误。
    pub fn ensure_writable(dir: &Path) -> Result<(), String> {
        if let Err(e) = std::fs::create_dir_all(dir) {
            return Err(format!("无法创建目录 {}：{}", dir.display(), e));
        }
        let probe = dir.join(".pt_write_probe");
        match std::fs::write(&probe, b"1") {
            Ok(_) => {
                let _ = std::fs::remove_file(&probe);
                Ok(())
            }
            Err(e) => Err(format!(
                "目录 {} 不可写：{}。\n请将程序移动到有写权限的位置（例如 D 盘用户目录），\
                 或以管理员身份运行。",
                dir.display(),
                e
            )),
        }
    }

    /// 启动时必须调用的检查：data 与 log 都可写
    pub fn ensure_all_writable(&self) -> Result<(), String> {
        Self::ensure_writable(&self.data)?;
        Self::ensure_writable(&self.log)?;
        if let Some(parent) = self.db.parent() {
            Self::ensure_writable(parent)?;
        }
        Ok(())
    }

    /// 必须从扫描范围里剔除的目录（current 与 baseline 两侧都要剔）
    ///
    /// **不要**剔除整个软件根 —— exe 被替换正是这工具要抓的。
    pub fn self_directories(&self) -> Vec<PathBuf> {
        let mut v = vec![self.data.clone(), self.log.clone()];
        v.dedup();
        v
    }

    /// 旧库位置（v1.3 之前在 %LOCALAPPDATA%\PanTrace\index.db）
    ///
    /// **本 crate 唯一允许读环境变量拼 AppData 的地方**，仅用于一次性搬运。
    pub fn legacy_database_path() -> Option<PathBuf> {
        let local = std::env::var_os("LOCALAPPDATA")?;
        let p = PathBuf::from(local).join("PanTrace").join("index.db");
        if p.exists() {
            Some(p)
        } else {
            None
        }
    }

    /// 旧库一次性搬运：目标不存在且旧库存在时复制一次（含 -wal / -shm）
    ///
    /// **只复制不删除** —— 删用户数据不可逆。
    pub fn migrate_legacy_db(&self) -> Option<String> {
        if self.db.exists() {
            return None;
        }
        let legacy = Self::legacy_database_path()?;
        if let Some(parent) = self.db.parent() {
            let _ = std::fs::create_dir_all(parent);
        }
        let mut copied = 0;
        for suffix in ["", "-wal", "-shm"] {
            let src = PathBuf::from(format!("{}{}", legacy.display(), suffix));
            let dst = PathBuf::from(format!("{}{}", self.db.display(), suffix));
            if src.exists() && std::fs::copy(&src, &dst).is_ok() {
                copied += 1;
            }
        }
        if copied > 0 {
            Some(format!(
                "已从旧位置复制 {} 个文件到 {}（原文件保留未删）",
                copied,
                self.data.display()
            ))
        } else {
            None
        }
    }

    /// SQLite 临时目录（规范 3：不许落 C 盘 temp）
    pub fn temp_dir(&self) -> PathBuf {
        self.data.join("tmp")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn relative_path_uses_install_base() {
        let base = Path::new("D:\\App");
        assert_eq!(
            AppPaths::absolute("data", base),
            PathBuf::from("D:\\App\\data")
        );
    }

    #[test]
    fn absolute_path_passes_through() {
        let base = Path::new("D:\\App");
        assert_eq!(
            AppPaths::absolute("E:\\other\\db.db", base),
            PathBuf::from("E:\\other\\db.db")
        );
    }
}
