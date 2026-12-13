//! `config.json` 容错解析
//!
//! 要求（《开发指引》规范 2/4）：
//! - 允许 `//` 行注释、允许尾逗号
//! - **解析失败不抛异常** —— 坏配置记 warning，用默认值继续启动
//! - 兼容旧字段 `logMaxSizeMB`

use std::path::Path;

/// config.json 的原始值（全部给默认值，缺失即默认）
#[derive(Debug, Clone)]
pub struct RawConfig {
    pub database: String,
    pub log_directory: String,
    pub log_enabled: bool,
    /// 数值部分（配合 log_size_unit）
    pub log_max_size: u32,
    /// KB / MB / GB
    pub log_size_unit: String,
    /// 解析告警（启动后写进日志）
    pub warnings: Vec<String>,
}

impl Default for RawConfig {
    fn default() -> Self {
        RawConfig {
            database: String::new(),
            log_directory: String::new(),
            // 与设置项 `log.enabled` 默认值保持一致（false）。
            // 这两处必须同改：启动时读 config.json 决定 logger 初始化，
            // 而设置页改的是 settings 表并回写 config —— 一旦不一致，
            // 用户会看到开关是关的但实际在写日志（或反之）。
            log_enabled: false,
            log_max_size: 20,
            log_size_unit: "MB".to_string(),
            warnings: Vec::new(),
        }
    }
}

impl RawConfig {
    pub fn load(path: &Path) -> Self {
        if !path.exists() {
            return Self::default();
        }
        let text = match std::fs::read_to_string(path) {
            Ok(t) => t,
            Err(e) => {
                let mut c = Self::default();
                c.warnings
                    .push(format!("config.json 读取失败：{}（已使用默认值）", e));
                return c;
            }
        };
        Self::parse(&text)
    }

    pub fn parse(text: &str) -> Self {
        let mut cfg = Self::default();
        let cleaned = strip_comments(text);
        let cleaned = strip_trailing_commas(&cleaned);

        let v: serde_json::Value = match serde_json::from_str(&cleaned) {
            Ok(v) => v,
            Err(e) => {
                cfg.warnings
                    .push(format!("config.json 语法错误：{}（已使用默认值）", e));
                return cfg;
            }
        };

        if let Some(s) = v.get("database").and_then(|x| x.as_str()) {
            cfg.database = s.to_string();
        }
        if let Some(s) = v.get("logDirectory").and_then(|x| x.as_str()) {
            cfg.log_directory = s.to_string();
        }
        if let Some(b) = v.get("logEnabled").and_then(|x| x.as_bool()) {
            cfg.log_enabled = b;
        }

        // 新字段优先
        let mut has_new = false;
        if let Some(n) = v.get("logMaxSize").and_then(|x| x.as_u64()) {
            cfg.log_max_size = n.clamp(1, 10240) as u32;
            has_new = true;
        }
        if let Some(u) = v.get("logSizeUnit").and_then(|x| x.as_str()) {
            let u = u.trim().to_uppercase();
            if matches!(u.as_str(), "KB" | "MB" | "GB") {
                cfg.log_size_unit = u;
                has_new = true;
            }
        }
        // 旧字段兼容：只有 logMaxSizeMB 时按 MB 处理
        if !has_new {
            if let Some(n) = v.get("logMaxSizeMB").and_then(|x| x.as_u64()) {
                cfg.log_max_size = n.clamp(1, 10240) as u32;
                cfg.log_size_unit = "MB".to_string();
            }
        }

        cfg
    }

    /// 序列化回写（设置页改路径时用）
    pub fn to_json(&self) -> String {
        let esc = |s: &str| s.replace('\\', "\\\\").replace('"', "\\\"");
        format!(
            "{{\n  \"database\": \"{}\",\n  \"logDirectory\": \"{}\",\n  \"logEnabled\": {},\n  \"logMaxSize\": {},\n  \"logSizeUnit\": \"{}\"\n}}\n",
            esc(&self.database),
            esc(&self.log_directory),
            self.log_enabled,
            self.log_max_size,
            esc(&self.log_size_unit)
        )
    }

    /// 写回文件（先备份，再原子替换）
    pub fn save(&self, path: &Path) -> std::io::Result<()> {
        if let Some(parent) = path.parent() {
            let _ = std::fs::create_dir_all(parent);
        }
        let text = self.to_json();
        let tmp = path.with_extension("json.tmp");
        std::fs::write(&tmp, text.as_bytes())?;
        if path.exists() {
            let bak = path.with_extension("json.bak");
            let _ = std::fs::copy(path, bak);
        }
        std::fs::rename(&tmp, path)?;
        Ok(())
    }

    /// 字节上限（1024 进制）
    pub fn log_max_bytes(&self) -> u64 {
        let mult: u64 = match self.log_size_unit.as_str() {
            "KB" => 1024,
            "GB" => 1024 * 1024 * 1024,
            _ => 1024 * 1024,
        };
        (self.log_max_size as u64).saturating_mul(mult)
    }
}

/// 剥离 `//` 行注释（不误伤字符串内部）
fn strip_comments(src: &str) -> String {
    let mut out = String::with_capacity(src.len());
    let bytes: Vec<char> = src.chars().collect();
    let mut i = 0;
    let mut in_str = false;
    let mut esc = false;
    while i < bytes.len() {
        let c = bytes[i];
        if in_str {
            out.push(c);
            if esc {
                esc = false;
            } else if c == '\\' {
                esc = true;
            } else if c == '"' {
                in_str = false;
            }
            i += 1;
            continue;
        }
        if c == '"' {
            in_str = true;
            out.push(c);
            i += 1;
            continue;
        }
        if c == '/' && i + 1 < bytes.len() && bytes[i + 1] == '/' {
            while i < bytes.len() && bytes[i] != '\n' {
                i += 1;
            }
            continue;
        }
        out.push(c);
        i += 1;
    }
    out
}

/// 去掉 `,}` 与 `,]` 里的尾逗号
fn strip_trailing_commas(src: &str) -> String {
    let mut out = String::with_capacity(src.len());
    let cs: Vec<char> = src.chars().collect();
    let mut in_str = false;
    let mut esc = false;
    for i in 0..cs.len() {
        let c = cs[i];
        if in_str {
            out.push(c);
            if esc {
                esc = false;
            } else if c == '\\' {
                esc = true;
            } else if c == '"' {
                in_str = false;
            }
            continue;
        }
        if c == '"' {
            in_str = true;
            out.push(c);
            continue;
        }
        if c == ',' {
            // 向后看第一个非空白字符
            let mut j = i + 1;
            while j < cs.len() && cs[j].is_whitespace() {
                j += 1;
            }
            if j < cs.len() && (cs[j] == '}' || cs[j] == ']') {
                continue; // 丢弃这个逗号
            }
        }
        out.push(c);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_with_comments_and_trailing_comma() {
        let s = r#"{
            // 数据库路径
            "database": "",
            "logEnabled": true,
            "logMaxSize": 20,
            "logSizeUnit": "MB",
        }"#;
        let c = RawConfig::parse(s);
        assert_eq!(c.log_max_size, 20);
        assert_eq!(c.log_size_unit, "MB");
        assert!(c.warnings.is_empty());
    }

    #[test]
    fn legacy_field_compat() {
        let c = RawConfig::parse(r#"{"logMaxSizeMB": 5}"#);
        assert_eq!(c.log_max_size, 5);
        assert_eq!(c.log_size_unit, "MB");
    }

    #[test]
    fn bad_json_falls_back() {
        let c = RawConfig::parse("{ this is not json }");
        assert_eq!(c.log_max_size, 20);
        assert_eq!(c.warnings.len(), 1);
    }

    #[test]
    fn byte_conversion_is_1024_based() {
        let mut c = RawConfig::default();
        c.log_max_size = 1;
        c.log_size_unit = "MB".into();
        assert_eq!(c.log_max_bytes(), 1_048_576);
        c.log_size_unit = "KB".into();
        assert_eq!(c.log_max_bytes(), 1024);
        c.log_size_unit = "GB".into();
        assert_eq!(c.log_max_bytes(), 1_073_741_824);
    }

    #[test]
    fn string_with_slashes_not_stripped() {
        let c = RawConfig::parse(r#"{"database": "D:/a//b/index.db"}"#);
        assert_eq!(c.database, "D:/a//b/index.db");
    }
}
