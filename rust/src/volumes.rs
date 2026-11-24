//! 逻辑卷枚举（P1-4 多盘扫描范围）
//!
//! 让设置页能列出本机固定盘（C:\ D:\ ...），用户可把 scan.root 改到任意盘，
//! 不再只能扫 C:\。默认仍是 C:\，保持向后兼容。
//!
//! 同时提供每个盘的**剩余空间 / 总容量**（2026-11-22 加）：
//! 设置页「盘符…」下拉里显示 `C:\  剩余 42.3 GB / 共 238 GB`，
//! 用户选扫描范围时能一眼看出哪个盘还有位置、哪个快满了
//! —— 以前只列盘符，等于什么信息都没有。

use crate::win32::{self, DRIVE_FIXED};

/// 单个卷的信息
#[derive(Debug, Clone)]
pub struct VolumeInfo {
    /// 形如 `C:\`
    pub root: String,
    /// 总字节数
    pub total_bytes: u64,
    /// 可用字节数（普通用户可用，已扣配额）
    pub free_bytes: u64,
}

/// 枚举固定磁盘并带回容量信息。
pub fn fixed_volumes() -> Vec<VolumeInfo> {
    let mask = unsafe { win32::GetLogicalDrives() };
    let mut out = Vec::new();
    for i in 0..26u32 {
        if mask & (1u32 << i) == 0 {
            continue;
        }
        let letter = (b'A' + i as u8) as char;
        let root = format!("{}:\\", letter);
        let w = win32::wide(&root);
        let ty = unsafe { win32::GetDriveTypeW(w.as_ptr()) };
        if ty == DRIVE_FIXED {
            let (total, free) = disk_space(&root);
            out.push(VolumeInfo {
                root,
                total_bytes: total,
                free_bytes: free,
            });
        }
    }
    out
}

/// 取某卷的（总容量, 可用空间）字节数。
///
/// 用 `GetDiskFreeSpaceExW`：它返回的是**调用者可用**的配额
/// （`lpFreeBytesAvailable`），对大文件配额、用户配额都准确；
/// `lpTotalNumberOfBytes` 是卷的总容量。
/// 拿不到就返回 (0, 0)，UI 那边负责显示成"—"。
fn disk_space(root: &str) -> (u64, u64) {
    #[link(name = "kernel32")]
    extern "system" {
        fn GetDiskFreeSpaceExW(
            lpDirectoryName: *const u16,
            lpFreeBytesAvailableToCaller: *mut u64,
            lpTotalNumberOfBytes: *mut u64,
            lpTotalNumberOfFreeBytes: *mut u64,
        ) -> i32;
    }
    let w = win32::wide(root);
    let mut avail: u64 = 0;
    let mut total: u64 = 0;
    let mut free: u64 = 0;
    let ok = unsafe { GetDiskFreeSpaceExW(w.as_ptr(), &mut avail, &mut total, &mut free) };
    if ok == 0 {
        (0, 0)
    } else {
        (total, avail)
    }
}

/// 只取盘符列表（保持老接口语义，供仍需要纯列表的调用方使用）
pub fn fixed_drives() -> Vec<String> {
    fixed_volumes().into_iter().map(|v| v.root).collect()
}

/// 把字节数渲染成人类可读（`42.3 GB`）。
///
/// 用 1024 进制（与日志容量单位一致），保留 1 位小数。
pub fn human_bytes(b: u64) -> String {
    const K: f64 = 1024.0;
    let f = b as f64;
    if f >= K * K * K {
        format!("{:.1} GB", f / (K * K * K))
    } else if f >= K * K {
        format!("{:.1} MB", f / (K * K))
    } else if f >= K {
        format!("{:.1} KB", f / K)
    } else {
        format!("{} B", b)
    }
}

/// 转成 FFI 输出 JSON。
///
/// 向后兼容：仍然有 `drives`（纯字符串数组）与 `default`，
/// 老版本 UI 读这两个字段照样能用；
/// 新版本 UI 读 `volumes` 拿容量信息。
///
/// ```json
/// {
///   "drives": ["C:\\","D:\\"],
///   "default": "C:\\",
///   "volumes": [
///     {"root":"C:\\","total":255000000000,"free":45000000000,
///      "free_text":"41.9 GB","total_text":"237.4 GB"}
///   ]
/// }
/// ```
pub fn to_json() -> String {
    let vols = fixed_volumes();
    let default = if vols.iter().any(|v| v.root == "C:\\") {
        "C:\\".to_string()
    } else {
        vols.first()
            .map(|v| v.root.clone())
            .unwrap_or_else(|| "C:\\".to_string())
    };

    let drives: Vec<String> = vols
        .iter()
        .map(|v| format!("\"{}\"", v.root.replace('\\', "\\\\")))
        .collect();

    let volumes: Vec<String> = vols
        .iter()
        .map(|v| {
            format!(
                "{{\"root\":\"{}\",\"total\":{},\"free\":{},\"free_text\":\"{}\",\"total_text\":\"{}\"}}",
                v.root.replace('\\', "\\\\"),
                v.total_bytes,
                v.free_bytes,
                human_bytes(v.free_bytes),
                human_bytes(v.total_bytes)
            )
        })
        .collect();

    format!(
        "{{\"drives\":[{}],\"default\":\"{}\",\"volumes\":[{}]}}",
        drives.join(","),
        default.replace('\\', "\\\\"),
        volumes.join(",")
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn human_bytes_uses_binary_units() {
        assert_eq!(human_bytes(0), "0 B");
        assert_eq!(human_bytes(512), "512 B");
        assert_eq!(human_bytes(1024), "1.0 KB");
        assert_eq!(human_bytes(1024 * 1024), "1.0 MB");
        assert_eq!(human_bytes(1024 * 1024 * 1024), "1.0 GB");
        // 1.5 GB
        assert_eq!(human_bytes(3 * 512 * 1024 * 1024), "1.5 GB");
    }

    #[test]
    fn json_keeps_backward_compatible_fields() {
        let js = to_json();
        // 老字段必须还在，否则旧 UI 的下拉会空
        assert!(js.contains("\"drives\""), "必须保留 drives 字段");
        assert!(js.contains("\"default\""), "必须保留 default 字段");
        // 新字段
        assert!(js.contains("\"volumes\""), "应包含 volumes 字段");
        assert!(js.contains("free_text"), "应包含可读的剩余空间");
    }

    #[test]
    fn drive_list_is_not_empty_on_windows() {
        // 任何 Windows 机器至少有一个固定盘
        let d = fixed_drives();
        assert!(!d.is_empty(), "至少应枚举到一个固定盘");
        assert!(d.iter().any(|x| x.len() == 3 && x.ends_with(":\\")));
    }
}
