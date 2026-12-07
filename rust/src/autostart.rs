//! 开机自启（注册表 `HKCU\...\CurrentVersion\Run`）
//!
//! 为什么用 HKCU 而不是 HKLM：
//! - 安装包是 `PrivilegesRequired=lowest`（免 UAC），进程没有管理员权限，
//!   写 HKLM 会直接失败。
//! - HKCU 只影响当前用户，卸载或换机时不会留下全局残留。
//!
//! 为什么不用「启动文件夹快捷方式」：
//! - 那要在 exe 里造 .lnk（COM IShellLink），代码量大得多，
//!   而且目标路径变了不会自动更新。注册表一条字符串更直接。
//!
//! 手写 FFI 而不是引 `winreg` crate —— 与 `win32.rs` 同样的理由：
//! 只用 5 个函数，手写更可控，也少一个编译期依赖。

use crate::win32::{HKEY, KEY_READ, KEY_SET_VALUE, REG_SZ};

const RUN_KEY: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const VALUE_NAME: &str = "PanTrace";

type LSTATUS = i32;
/// HKEY_CURRENT_USER 是一个预定义句柄常量，不是真指针
const HKEY_CURRENT_USER: HKEY = 0x80000001usize as HKEY;
const ERROR_SUCCESS: LSTATUS = 0;
const ERROR_FILE_NOT_FOUND: LSTATUS = 2;

#[allow(non_snake_case)]
#[link(name = "advapi32")]
extern "system" {
    fn RegOpenKeyExW(
        hKey: HKEY,
        lpSubKey: *const u16,
        ulOptions: u32,
        samDesired: u32,
        phkResult: *mut HKEY,
    ) -> LSTATUS;

    fn RegSetValueExW(
        hKey: HKEY,
        lpValueName: *const u16,
        reserved: u32,
        dwType: u32,
        lpData: *const u8,
        cbData: u32,
    ) -> LSTATUS;

    fn RegQueryValueExW(
        hKey: HKEY,
        lpValueName: *const u16,
        lpReserved: *mut u32,
        lpType: *mut u32,
        lpData: *mut u8,
        lpcbData: *mut u32,
    ) -> LSTATUS;

    fn RegDeleteValueW(hKey: HKEY, lpValueName: *const u16) -> LSTATUS;

    fn RegCloseKey(hKey: HKEY) -> LSTATUS;
}

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

/// 当前 exe 的启动命令。**带引号** —— 路径含空格时（很常见）不加引号会被
/// Windows 当成两条命令，启动失败且没有任何提示。
fn exe_command() -> String {
    match std::env::current_exe() {
        Ok(p) => format!("\"{}\"", p.display()),
        Err(_) => String::new(),
    }
}

/// 是否已开启开机自启。
///
/// 判定标准是「Run 项存在**且**指向当前 exe」。
/// 只判存在不够：用户可能把旧版本装在别的目录，那条例目还留着但指向
/// 已不存在的路径 —— 那种情况应该算"没开"。
pub fn is_enabled() -> bool {
    let want = exe_command();
    if want.is_empty() {
        return false;
    }
    unsafe {
        let mut key: HKEY = std::ptr::null_mut();
        if RegOpenKeyExW(HKEY_CURRENT_USER, wide(RUN_KEY).as_ptr(), 0, KEY_READ, &mut key)
            != ERROR_SUCCESS
        {
            return false;
        }
        let name = wide(VALUE_NAME);
        let mut buf = [0u16; 1024];
        let mut cb: u32 = (buf.len() * 2) as u32;
        let mut ty: u32 = 0;
        let rc = RegQueryValueExW(
            key,
            name.as_ptr(),
            std::ptr::null_mut(),
            &mut ty,
            buf.as_mut_ptr() as *mut u8,
            &mut cb,
        );
        RegCloseKey(key);
        if rc != ERROR_SUCCESS || ty != REG_SZ {
            return false;
        }
        let n = (cb as usize / 2).saturating_sub(1);
        let stored = String::from_utf16_lossy(&buf[..n]);
        stored.trim() == want.trim()
    }
}

/// 写入 / 删除 Run 项。删除时"本来就没有"视为成功（幂等）。
pub fn set_enabled(on: bool) -> Result<(), String> {
    unsafe {
        let mut key: HKEY = std::ptr::null_mut();
        let rc = RegOpenKeyExW(
            HKEY_CURRENT_USER,
            wide(RUN_KEY).as_ptr(),
            0,
            KEY_SET_VALUE,
            &mut key,
        );
        if rc != ERROR_SUCCESS {
            return Err(format!("打开注册表失败（错误码 {}）", rc));
        }

        let name = wide(VALUE_NAME);
        let rc2 = if on {
            let cmd = wide(&exe_command());
            RegSetValueExW(
                key,
                name.as_ptr(),
                0,
                REG_SZ,
                cmd.as_ptr() as *const u8,
                (cmd.len() * 2) as u32,
            )
        } else {
            let r = RegDeleteValueW(key, name.as_ptr());
            if r == ERROR_FILE_NOT_FOUND {
                ERROR_SUCCESS
            } else {
                r
            }
        };
        RegCloseKey(key);

        if rc2 != ERROR_SUCCESS {
            return Err(format!("写入注册表失败（错误码 {}）", rc2));
        }
        Ok(())
    }
}

/// 把界面上"开机自启"的勾选状态同步成注册表的**真实**状态。
///
/// 用户可能在「任务管理器 → 启动」里手动关掉，那时注册表项还在。
/// 本函数返回的是"Run 项在不在、且指向当前 exe"，这是程序能可靠判断的部分；
/// StartupApproved 那种细粒度禁用状态不在这里处理（查询链路长且各家不一）。
pub fn sync_from_registry() -> bool {
    is_enabled()
}
