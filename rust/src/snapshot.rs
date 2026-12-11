//! 文件内容快照（差异预览与撤销的数据基础）
//!
//! # 为什么需要它
//!
//! 现有的 `changes` 表只记录 size / mtime / hash —— 能回答"这个文件改了多少字节"，
//! 但回答不了"改了什么内容"和"能不能撤回"。两者都要拿到历史内容，所以必须在
//! 变更发生时把文件内容留一份。
//!
//! # 设计取舍
//!
//! **只存文本文件**。全存的话，一个 1 GB 的视频文件改一次就是 1 GB 副本，
//! 用户磁盘会炸。文本文件的典型大小是几 KB 到几 MB，50 MB 总上限能覆盖
//! 绝大多数真实场景（配置、脚本、日志、文档）。
//!
//! **按内容 hash 命名**。同一个文件反复修改但内容相同（比如 touched）时，
//! 不会产生重复副本 —— 天然去重。
//!
//! **磁盘目录 + 数据库索引**，不把内容塞进 SQLite。BLOB 塞库会让库文件膨胀，
//! VACUUM 变慢，而且读取大 BLOB 需要整行加载。目录存文件、库里只存路径和元数据，
//! 清理时删目录、删行，各管各的。
//!
//! # 上限与清理
//!
//! 总上限默认 50 MB（`snapshot.max_mb`）。每次写完检查一次，超了就按
//! `created_at` 从旧到新删，直到降到上限的 80% —— 留 20% 余量避免每次写都触发清理。

use crate::db::Db;
use crate::logger;
use std::fs;
use std::path::{Path, PathBuf};

/// 单文件最大快照体积。超过就不存 —— 一个 20 MB 的日志文件存 3 个版本
/// 就吃掉 60 MB，不划算。超限时该条变更的差异预览显示"文件过大，未存快照"。
pub const MAX_FILE_BYTES: u64 = 8 * 1024 * 1024;

/// 总上限默认值（MB）
pub const DEFAULT_TOTAL_MB: u64 = 50;

/// 哪些扩展名算"文本文件"。
///
/// 白名单而不是"检测二进制"：检测要读内容看有没有 NUL 字节，不可靠
/// （有些 UTF-16 文本也含 NUL）。显式白名单更好预测，用户也容易理解
/// 为什么某个文件没有快照。
const TEXT_EXTS: &[&str] = &[
    // 文本与配置
    "txt", "log", "md", "rst", "ini", "cfg", "conf", "toml", "yaml", "yml", "json", "xml",
    "csv", "tsv", "env", "properties", "lock", // 代码
    "c", "h", "cpp", "hpp", "cc", "hh", "cxx", "rs", "py", "js", "ts", "jsx", "tsx", "go",
    "java", "kt", "cs", "php", "rb", "swift", "lua", "pl", "sh", "bat", "ps1", "psm1", "cmd",
    "sql", "html", "htm", "css", "scss", "sass", "less", "vue", "svelte", // 其它纯文本
    "gitignore", "gitattributes", "editorconfig", "dockerfile", "makefile",
];

/// 判断路径是否是"值得存快照的文本文件"
pub fn is_text(path: &str) -> bool {
    let p = Path::new(path);
    // 文件名本身就是白名单里的（Dockerfile / Makefile 没有扩展名）
    if let Some(name) = p.file_name().and_then(|s| s.to_str()) {
        let lower = name.to_ascii_lowercase();
        if TEXT_EXTS.contains(&lower.as_str()) {
            return true;
        }
    }
    match p.extension().and_then(|s| s.to_str()) {
        Some(ext) => TEXT_EXTS.contains(&ext.to_ascii_lowercase().as_str()),
        None => false,
    }
}

/// 取库文件所在目录。
///
/// `Db` 结构体本身不存路径（只有 conn 和 scan_mode），所以从 SQLite 直接问：
/// `PRAGMA database_list` 第二列是文件路径，取它的父目录即为数据目录。
fn data_dir(db: &Db) -> PathBuf {
    let p: String = db
        .conn
        .query_row("PRAGMA database_list", [], |r| r.get::<_, String>(2))
        .unwrap_or_default();
    Path::new(&p)
        .parent()
        .unwrap_or(Path::new("."))
        .to_path_buf()
}

/// 快照根目录：`<data>\snapshots\`
pub fn snapshot_dir(db: &Db) -> PathBuf {
    data_dir(db).join("snapshots")
}

/// 快照文件名：用内容 hash 前 2 位做子目录（避免单目录几万文件），
/// 完整 hash 做文件名。同一内容只存一份。
fn blob_path(dir: &Path, hash: &str) -> PathBuf {
    let prefix = if hash.len() >= 2 { &hash[..2] } else { "00" };
    dir.join(prefix).join(hash)
}

/// 把文件内容存成快照，返回内容 hash。
///
/// `hash` 是调用方已经算好的 SHA-256（十六进制）。这里不再重复算 ——
/// changes 表里已经存了 hash，直接用，省一次全文件读取。
pub fn store(db: &Db, src_path: &str, total_limit_mb: u64) -> Result<String, String> {
    let meta = fs::metadata(src_path).map_err(|e| format!("读取文件信息失败：{}", e))?;
    if meta.len() > MAX_FILE_BYTES {
        return Err(format!(
            "文件 {} MB 超过单文件上限 {} MB",
            meta.len() / 1024 / 1024,
            MAX_FILE_BYTES / 1024 / 1024
        ));
    }

    // 自己算内容 hash —— 调用方（扫描流程）手上没有 hash，
    // 而且就算有也可能是上一轮的值，不能用来命名这一轮的内容。
    let bytes = fs::read(src_path).map_err(|e| format!("读取文件失败：{}", e))?;
    use sha2::{Digest, Sha256};
    let mut hasher = Sha256::new();
    hasher.update(&bytes);
    let hash = format!("{:x}", hasher.finalize());

    let dir = snapshot_dir(db);
    let dst = blob_path(&dir, &hash);

    // 已存在就不重写（内容相同 = 天然去重）
    if !dst.exists() {
        if let Some(parent) = dst.parent() {
            fs::create_dir_all(parent).map_err(|e| format!("创建快照目录失败：{}", e))?;
        }
        fs::write(&dst, &bytes).map_err(|e| format!("写快照失败：{}", e))?;

        db.conn
            .execute(
                "INSERT OR IGNORE INTO snapshots(hash,path,size,created_at) VALUES(?1,?2,?3,?4)",
                rusqlite::params![
                    hash,
                    dst.to_string_lossy().to_string(),
                    meta.len() as i64,
                    crate::repo::chrono_now_ms()
                ],
            )
            .map_err(|e| format!("写快照索引失败：{}", e))?;

        enforce_limit(db, total_limit_mb);
    }
    Ok(hash)
}

/// 按 hash 取快照文件路径（不存在则 None）
pub fn path_of(db: &Db, hash: &str) -> Option<String> {
    if hash.is_empty() {
        return None;
    }
    db.conn
        .query_row("SELECT path FROM snapshots WHERE hash=?1", [hash], |r| {
            r.get::<_, String>(0)
        })
        .ok()
        .filter(|p| Path::new(p).exists())
}

/// 读取快照内容为字节
pub fn read(db: &Db, hash: &str) -> Option<Vec<u8>> {
    let p = path_of(db, hash)?;
    fs::read(&p).ok()
}

/// 总占用（字节）
pub fn total_bytes(db: &Db) -> u64 {
    db.conn
        .query_row("SELECT COALESCE(SUM(size),0) FROM snapshots", [], |r| {
            r.get::<_, i64>(0)
        })
        .unwrap_or(0) as u64
}

/// 超限时从旧到新删，降到上限的 80%。
///
/// 为什么留 20% 余量：如果删到刚好等于上限，下次再写一条立刻又超，
/// 每次都触发全表扫描 + 删文件，变成抖动。留余量后清理是低频事件。
fn enforce_limit(db: &Db, limit_mb: u64) {
    let limit = limit_mb * 1024 * 1024;
    if limit == 0 {
        return; // 0 = 不限制
    }
    let total = total_bytes(db);
    if total <= limit {
        return;
    }
    let target = limit / 5 * 4; // 80%

    let mut removed_bytes: u64 = 0;
    let mut removed_count: u64 = 0;

    let rows: Vec<(String, String, i64)> = {
        let mut st = match db
            .conn
            .prepare("SELECT hash,path,size FROM snapshots ORDER BY created_at ASC")
        {
            Ok(s) => s,
            Err(_) => return,
        };
        let it = st.query_map([], |r| {
            Ok((
                r.get::<_, String>(0)?,
                r.get::<_, String>(1)?,
                r.get::<_, i64>(2)?,
            ))
        });
        match it {
            Ok(m) => m.flatten().collect(),
            Err(_) => return,
        }
    };

    for (hash, path, size) in rows {
        if total.saturating_sub(removed_bytes) <= target {
            break;
        }
        let _ = fs::remove_file(&path);
        let _ = db.conn.execute("DELETE FROM snapshots WHERE hash=?1", [&hash]);
        removed_bytes += size as u64;
        removed_count += 1;
    }

    if removed_count > 0 {
        logger::log(
            logger::Level::Info,
            "snapshot",
            format!(
                "快照超限清理：删除 {} 个文件 / {} MB",
                removed_count,
                removed_bytes / 1024 / 1024
            ),
        );
    }
}

/// 删除某条快照（撤销后可能不再需要）
pub fn remove(db: &Db, hash: &str) {
    if let Some(p) = path_of(db, hash) {
        let _ = fs::remove_file(p);
    }
    let _ = db.conn.execute("DELETE FROM snapshots WHERE hash=?1", [hash]);
}

/// 清空所有快照
pub fn clear_all(db: &Db) {
    let dir = snapshot_dir(db);
    let _ = fs::remove_dir_all(&dir);
    let _ = db.conn.execute("DELETE FROM snapshots", []);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn text_extension_detection() {
        assert!(is_text("C:\\a\\config.json"));
        assert!(is_text("C:\\a\\notes.md"));
        assert!(is_text("C:\\a\\main.rs"));
        assert!(is_text("C:\\a\\app.log"));
        assert!(is_text("C:\\a\\Dockerfile"));
        assert!(is_text("C:\\a\\Makefile"));
        // 大小写不敏感
        assert!(is_text("C:\\a\\README.MD"));

        assert!(!is_text("C:\\a\\video.mp4"));
        assert!(!is_text("C:\\a\\photo.jpg"));
        assert!(!is_text("C:\\a\\archive.zip"));
        assert!(!is_text("C:\\a\\app.exe"));
        assert!(!is_text("C:\\a\\noext"));
    }

    #[test]
    fn blob_path_shards_by_prefix() {
        let dir = Path::new("C:\\snap");
        let p = blob_path(dir, "abcdef123456");
        assert!(p.ends_with("ab\\abcdef123456") || p.ends_with("ab/abcdef123456"));
    }

    #[test]
    fn blob_path_handles_short_hash() {
        let dir = Path::new("C:\\snap");
        let p = blob_path(dir, "a");
        assert!(p.to_string_lossy().contains("00"));
    }
}
