//! SHA-256 哈希（流式，绝不整文件入内存）
//!
//! 不变量：`hash` 必须与 `(hash_size, hash_mtime)` 成三元组存储。
//! 查询时先比当前 `(size, mtime)` 与快照是否一致，一致才可信。

use std::fs::File;
use std::io::{BufReader, Read, Seek, SeekFrom};
use std::path::Path;

use sha2::{Digest, Sha256};

/// 默认大文件阈值 256 MB，取样 64 MB
pub const DEFAULT_LARGE_MB: u64 = 256;
pub const DEFAULT_PART_MB: u64 = 64;

/// 计算文件哈希。
///
/// - 普通文件：全量流式 SHA-256
/// - 大文件（> `large_threshold`）：`SHA256(首 part ‖ 尾 part ‖ 文件长度)`
pub fn hash_file(path: &Path, large_threshold: u64, part: u64) -> std::io::Result<String> {
    let meta = std::fs::metadata(path)?;
    let len = meta.len();

    if len > large_threshold && part > 0 {
        return hash_large(path, len, part);
    }
    hash_stream(path)
}

fn hash_stream(path: &Path) -> std::io::Result<String> {
    let f = File::open(path)?;
    let mut r = BufReader::with_capacity(256 * 1024, f);
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 256 * 1024];
    loop {
        let n = r.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(to_hex(&h.finalize()))
}

fn hash_large(path: &Path, len: u64, part: u64) -> std::io::Result<String> {
    let mut f = File::open(path)?;
    let mut h = Sha256::new();

    // 首段
    let head_n = part.min(len);
    copy_n(&mut f, &mut h, head_n)?;

    // 尾段
    if len > part {
        let tail_n = part.min(len - part);
        f.seek(SeekFrom::Start(len - tail_n))?;
        copy_n(&mut f, &mut h, tail_n)?;
    }

    // 长度
    h.update(len.to_le_bytes());
    Ok(to_hex(&h.finalize()))
}

fn copy_n(f: &mut File, h: &mut Sha256, n: u64) -> std::io::Result<()> {
    let mut left = n;
    let mut buf = vec![0u8; 256 * 1024];
    while left > 0 {
        let want = (buf.len() as u64).min(left) as usize;
        let got = f.read(&mut buf[..want])?;
        if got == 0 {
            break;
        }
        h.update(&buf[..got]);
        left -= got as u64;
    }
    Ok(())
}

pub fn to_hex(b: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut s = String::with_capacity(b.len() * 2);
    for &x in b {
        s.push(HEX[(x >> 4) as usize] as char);
        s.push(HEX[(x & 0xF) as usize] as char);
    }
    s
}

/// 三元组校验：快照里的哈希是否对应当前文件
pub fn hash_is_trusted(hash_size: u64, hash_mtime: i64, cur_size: u64, cur_mtime: i64) -> bool {
    hash_size == cur_size && hash_mtime == cur_mtime && hash_size > 0
}

/// 生成 6 段空格分组的显示形式（检查器用）
pub fn pretty_hash(h: &str) -> String {
    if h.len() < 12 {
        return h.to_string();
    }
    let mut out = String::with_capacity(h.len() + 8);
    for (i, ch) in h.chars().enumerate() {
        if i > 0 && i % 6 == 0 {
            out.push(' ');
        }
        out.push(ch);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hex_is_lowercase_padded() {
        assert_eq!(to_hex(&[0x0a, 0xff]), "0aff");
    }

    #[test]
    fn trust_requires_all_three() {
        assert!(hash_is_trusted(100, 1000, 100, 1000));
        assert!(!hash_is_trusted(100, 1000, 101, 1000));
        assert!(!hash_is_trusted(0, 0, 0, 0));
    }

    #[test]
    fn pretty_groups_by_six() {
        let s = pretty_hash("abcdefghijkl");
        assert!(s.starts_with("abcdef "));
    }
}
