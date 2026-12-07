//! 手写 Win32 API 声明
//!
//! 为什么不用 `windows` crate：
//! - 版本升级经常改模块路径和签名，编译期噪声大
//! - 本项目的 Win32 用量很小（十来个函数），手写更可控
//! - 减少依赖 = 减少用户编译时踩坑的概率

use std::ffi::c_void;

pub type HANDLE = *mut c_void;
pub type BOOL = i32;
pub type DWORD = u32;
pub type HRESULT = i32;

// ── 注册表（autostart.rs 用） ──────────────────────────────────
pub type HKEY = *mut c_void;
pub const KEY_READ: u32 = 0x20019;
pub const KEY_SET_VALUE: u32 = 0x0002;
pub const REG_SZ: u32 = 1;

pub const INVALID_HANDLE_VALUE: HANDLE = -1isize as HANDLE;

// ── 文件属性
pub const FILE_ATTRIBUTE_DIRECTORY: u32 = 0x0000_0010;
pub const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x0000_0400;

// ── FindFirstFileEx
pub const FindExInfoBasic: u32 = 1;
pub const FindExSearchNameMatch: u32 = 0;
pub const FIND_FIRST_EX_LARGE_FETCH: u32 = 0x0000_0002;

// ── CreateFile
pub const FILE_LIST_DIRECTORY: u32 = 0x0001;
pub const FILE_SHARE_READ: u32 = 0x0000_0001;
pub const FILE_SHARE_WRITE: u32 = 0x0000_0002;
pub const FILE_SHARE_DELETE: u32 = 0x0000_0004;
pub const OPEN_EXISTING: u32 = 3;
pub const FILE_FLAG_BACKUP_SEMANTICS: u32 = 0x0200_0000;
pub const FILE_FLAG_OVERLAPPED: u32 = 0x4000_0000;

// ── 变更通知过滤
pub const FILE_NOTIFY_CHANGE_FILE_NAME: u32 = 0x0000_0001;
pub const FILE_NOTIFY_CHANGE_DIR_NAME: u32 = 0x0000_0002;
pub const FILE_NOTIFY_CHANGE_ATTRIBUTES: u32 = 0x0000_0004;
pub const FILE_NOTIFY_CHANGE_SIZE: u32 = 0x0000_0008;
pub const FILE_NOTIFY_CHANGE_LAST_WRITE: u32 = 0x0000_0010;
pub const FILE_NOTIFY_CHANGE_CREATION: u32 = 0x0000_0040;

// ── 变更动作
pub const FILE_ACTION_ADDED: u32 = 1;
pub const FILE_ACTION_REMOVED: u32 = 2;
pub const FILE_ACTION_MODIFIED: u32 = 3;
pub const FILE_ACTION_RENAMED_OLD_NAME: u32 = 4;
pub const FILE_ACTION_RENAMED_NEW_NAME: u32 = 5;

// ── 等待
pub const WAIT_OBJECT_0: u32 = 0;
pub const WAIT_TIMEOUT: u32 = 258;
pub const INFINITE: u32 = 0xFFFF_FFFF;

// ── 内存通知
pub const LowMemoryResourceNotification: u32 = 0;

// ── COM
pub const COINIT_APARTMENTTHREADED: u32 = 0x2;
pub const COINIT_DISABLE_OLE1DDE: u32 = 0x4;

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct FILETIME {
    pub dwLowDateTime: u32,
    pub dwHighDateTime: u32,
}

impl FILETIME {
    /// FILETIME（100ns since 1601）转 Unix 毫秒
    pub fn to_unix_ms(self) -> i64 {
        let ft = ((self.dwHighDateTime as u64) << 32) | (self.dwLowDateTime as u64);
        if ft == 0 {
            return 0;
        }
        // 1601-01-01 到 1970-01-01 的 100ns 数
        const EPOCH_DIFF: u64 = 116_444_736_000_000_000;
        if ft < EPOCH_DIFF {
            return 0;
        }
        ((ft - EPOCH_DIFF) / 10_000) as i64
    }
}

#[repr(C)]
pub struct WIN32_FIND_DATAW {
    pub dwFileAttributes: u32,
    pub ftCreationTime: FILETIME,
    pub ftLastAccessTime: FILETIME,
    pub ftLastWriteTime: FILETIME,
    pub nFileSizeHigh: u32,
    pub nFileSizeLow: u32,
    pub dwReserved0: u32,
    pub dwReserved1: u32,
    pub cFileName: [u16; 260],
    pub cAlternateFileName: [u16; 14],
}

impl Default for WIN32_FIND_DATAW {
    fn default() -> Self {
        // SAFETY: 全零 POD 是合法初值
        unsafe { std::mem::zeroed() }
    }
}

impl WIN32_FIND_DATAW {
    pub fn size(&self) -> u64 {
        ((self.nFileSizeHigh as u64) << 32) | (self.nFileSizeLow as u64)
    }
    pub fn is_dir(&self) -> bool {
        self.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY != 0
    }
    pub fn is_reparse(&self) -> bool {
        self.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT != 0
    }
    /// 取文件名（UTF-16 → String，失败返回空串）
    pub fn file_name(&self) -> String {
        let len = self
            .cFileName
            .iter()
            .position(|&c| c == 0)
            .unwrap_or(self.cFileName.len());
        String::from_utf16_lossy(&self.cFileName[..len])
    }
}

#[repr(C)]
pub struct FILE_NOTIFY_INFORMATION {
    pub NextEntryOffset: u32,
    pub Action: u32,
    pub FileNameLength: u32,
    // FileName: [u16; FileNameLength/2] 紧随其后（变长）
}

#[link(name = "kernel32")]
extern "system" {
    pub fn FindFirstFileExW(
        lpFileName: *const u16,
        fInfoLevelId: u32,
        lpFindFileData: *mut c_void,
        fSearchOp: u32,
        lpSearchFilter: *mut c_void,
        dwAdditionalFlags: u32,
    ) -> HANDLE;

    pub fn FindNextFileW(hFindFile: HANDLE, lpFindFileData: *mut WIN32_FIND_DATAW) -> BOOL;

    pub fn FindClose(hFindFile: HANDLE) -> BOOL;

    pub fn CreateFileW(
        lpFileName: *const u16,
        dwDesiredAccess: u32,
        dwShareMode: u32,
        lpSecurityAttributes: *mut c_void,
        dwCreationDisposition: u32,
        dwFlagsAndAttributes: u32,
        hTemplateFile: HANDLE,
    ) -> HANDLE;

    pub fn ReadDirectoryChangesW(
        hDirectory: HANDLE,
        lpBuffer: *mut c_void,
        nBufferLength: u32,
        bWatchSubtree: BOOL,
        dwNotifyFilter: u32,
        lpBytesReturned: *mut u32,
        lpOverlapped: *mut c_void,
        lpCompletionRoutine: *mut c_void,
    ) -> BOOL;

    pub fn CloseHandle(hObject: HANDLE) -> BOOL;

    pub fn CancelIoEx(hFile: HANDLE, lpOverlapped: *mut c_void) -> BOOL;

    pub fn CreateMemoryResourceNotification(
        ResourceNotificationType: u32,
    ) -> HANDLE;

    pub fn WaitForSingleObject(hHandle: HANDLE, dwMilliseconds: u32) -> u32;

    pub fn GetCurrentProcess() -> HANDLE;

    pub fn CreateJobObjectW(lpJobAttributes: *mut c_void, lpName: *const u16) -> HANDLE;

    pub fn SetInformationJobObject(
        hJob: HANDLE,
        JobObjectInformationClass: u32,
        lpJobObjectInformation: *mut c_void,
        cbJobObjectInformationLength: u32,
    ) -> BOOL;

    pub fn AssignProcessToJobObject(hJob: HANDLE, hProcess: HANDLE) -> BOOL;

    pub fn GetLastError() -> u32;

    pub fn GetTickCount64() -> u64;

    /// 返回逻辑驱动器位掩码：bit0=A:, bit1=B:, ...（P1-4 多盘扫描）
    pub fn GetLogicalDrives() -> u32;

    /// 驱动器类型：0=未知 1=不存在 2=可移动 3=固定 4=远程 5=光驱 6=内存盘
    pub fn GetDriveTypeW(lpRootPathName: *const u16) -> u32;
}

pub const DRIVE_FIXED: u32 = 3;
pub const DRIVE_REMOVABLE: u32 = 2;

#[link(name = "shell32")]
extern "system" {
    pub fn SHParseDisplayName(
        pszName: *const u16,
        pbc: *mut c_void,
        ppidl: *mut *mut c_void,
        sfgaoIn: u32,
        psfgaoOut: *mut u32,
    ) -> HRESULT;

    pub fn SHOpenFolderAndSelectItems(
        pidlFolder: *const c_void,
        cidl: u32,
        apidl: *const *const c_void,
        dwFlags: u32,
    ) -> HRESULT;

    pub fn ILFree(pidl: *mut c_void);
}

#[link(name = "ole32")]
extern "system" {
    pub fn CoInitializeEx(pvReserved: *mut c_void, dwCoInit: u32) -> HRESULT;
    pub fn CoUninitialize();
}

/// Job Object 内存上限信息（只用到 ProcessMemoryLimit 部分，其余字段保持布局正确）
#[repr(C)]
pub struct JOBOBJECT_BASIC_LIMIT_INFORMATION {
    pub PerProcessUserTimeLimit: i64,
    pub PerJobUserTimeLimit: i64,
    pub LimitFlags: u32,
    pub MinimumWorkingSetSize: usize,
    pub MaximumWorkingSetSize: usize,
    pub ActiveProcessLimit: u32,
    pub Affinity: usize,
    pub PriorityClass: u32,
    pub SchedulingClass: u32,
}

#[repr(C)]
pub struct IO_COUNTERS {
    pub ReadOperationCount: u64,
    pub WriteOperationCount: u64,
    pub OtherOperationCount: u64,
    pub ReadTransferCount: u64,
    pub WriteTransferCount: u64,
    pub OtherTransferCount: u64,
}

#[repr(C)]
pub struct JOBOBJECT_EXTENDED_LIMIT_INFORMATION {
    pub BasicLimitInformation: JOBOBJECT_BASIC_LIMIT_INFORMATION,
    pub IoInfo: IO_COUNTERS,
    pub ProcessMemoryLimit: usize,
    pub JobMemoryLimit: usize,
    pub PeakProcessMemoryUsed: usize,
    pub PeakJobMemoryUsed: usize,
}

pub const JobObjectExtendedLimitInformation: u32 = 9;
pub const JOB_OBJECT_LIMIT_PROCESS_MEMORY: u32 = 0x0000_0100;

/// UTF-8 → 以 NUL 结尾的宽字符串
pub fn wide(s: &str) -> Vec<u16> {
    let mut v: Vec<u16> = s.encode_utf16().collect();
    v.push(0);
    v
}

/// 把 `*const u16` 变长路径转成 String（FileNameLength 是字节数）
pub unsafe fn utf16_ptr_to_string(ptr: *const u16, byte_len: u32) -> String {
    if ptr.is_null() || byte_len == 0 {
        return String::new();
    }
    let n = (byte_len as usize) / 2;
    let slice = std::slice::from_raw_parts(ptr, n);
    String::from_utf16_lossy(slice)
}

/// 递归删除目录（仅用于内部临时清理，不做用户数据删除）
pub fn remove_dir_if_exists(p: &std::path::Path) {
    if p.exists() {
        let _ = std::fs::remove_dir_all(p);
    }
}

/// 给路径加 `\\?\` 前缀以突破 260 字符限制
pub fn extended_path(p: &str) -> String {
    if p.len() >= 248 && !p.starts_with("\\\\?\\") {
        // UNC 路径（`\\server\share`）要转成 `\\?\UNC\server\share`，
        // 普通路径直接加 `\\?\`。用 strip_prefix 而不是 `&p[2..]`：
        // 后者靠硬编码的下标，前缀一旦改就会切错字节。
        if let Some(rest) = p.strip_prefix("\\\\") {
            format!("\\\\?\\UNC\\{}", rest)
        } else {
            format!("\\\\?\\{}", p)
        }
    } else {
        p.to_string()
    }
}
