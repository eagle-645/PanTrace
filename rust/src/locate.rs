//! 一键定位（Shell COM）
//!
//! **严禁 `Command::new("explorer").arg(path)`** —— 空格 / 特殊字符 / 注入都出问题。
//!
//! 三个边界必须处理：
//! 1. 文件已删除 → 跳到父目录并提示
//! 2. 路径 > 260 字符 → 加 `\\?\` 前缀
//! 3. 解析失败 → 静默降级到打开父目录

use std::ffi::c_void;
use std::path::Path;

use crate::win32::*;

/// 在资源管理器中定位并选中文件。
///
/// 返回 `Ok(())` 表示已发出请求（**不等于窗口已打开**）。
pub fn locate(path: &str) -> Result<(), String> {
    let p = Path::new(path);
    let target = if p.exists() {
        path.to_string()
    } else {
        // 文件已删除 → 打开父目录
        match p.parent() {
            Some(parent) if parent.exists() => parent.to_string_lossy().to_string(),
            _ => return Err(format!("路径不存在，父目录也无法打开：{}", path)),
        }
    };

    let target = extended_path(&target);

    unsafe {
        // 允许在已初始化过的线程上重复调用（返回 S_FALSE 不算错）
        let hr = CoInitializeEx(std::ptr::null_mut(), COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        let need_uninit = hr >= 0;

        let w = wide(&target);
        let mut pidl: *mut c_void = std::ptr::null_mut();
        let mut sfgao: u32 = 0;

        let hr2 = SHParseDisplayName(w.as_ptr(), std::ptr::null_mut(), &mut pidl, 0, &mut sfgao);
        if hr2 < 0 || pidl.is_null() {
            if need_uninit {
                CoUninitialize();
            }
            // 降级：打开父目录
            return open_folder_fallback(&target);
        }

        let hr3 = SHOpenFolderAndSelectItems(pidl, 0, std::ptr::null(), 0);
        ILFree(pidl);
        if need_uninit {
            CoUninitialize();
        }

        if hr3 < 0 {
            return open_folder_fallback(&target);
        }
        Ok(())
    }
}

/// 最后的兜底：用 ShellExecuteW 打开目录
fn open_folder_fallback(path: &str) -> Result<(), String> {
    let dir = if Path::new(path).is_dir() {
        path.to_string()
    } else {
        Path::new(path)
            .parent()
            .map(|x| x.to_string_lossy().to_string())
            .unwrap_or_else(|| path.to_string())
    };

    #[link(name = "shell32")]
    extern "system" {
        fn ShellExecuteW(
            hwnd: *mut c_void,
            lpOperation: *const u16,
            lpFile: *const u16,
            lpParameters: *const u16,
            lpDirectory: *const u16,
            nShowCmd: i32,
        ) -> *mut c_void;
    }

    let op = wide("open");
    let file = wide(&dir);
    let r = unsafe {
        ShellExecuteW(
            std::ptr::null_mut(),
            op.as_ptr(),
            file.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            1,
        )
    };
    if (r as isize) <= 32 {
        Err(format!("无法打开目录：{}", dir))
    } else {
        Ok(())
    }
}

/// 打开一个目录（日志目录用）
pub fn open_directory(path: &str) -> Result<(), String> {
    open_folder_fallback(path)
}
