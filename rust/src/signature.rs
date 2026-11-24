//! Authenticode 数字签名校验（P1-2）
//!
//! 用 WinVerifyTrust 校验文件的 Authenticode 签名，取代界面上恒显示的
//! "无签名"假数据。只做校验、不弹 UI（WTD_UI_NONE）、不改文件。
//!
//! 关键坑：
//! 1. WINTRUST_DATA 是 union 结构，必须按 MSVC 的布局逐字段对齐，
//!    否则 WinVerifyTrust 会读错内存直接返回无效参数。
//! 2. 必须 CoInitialize，否则某些签名提供程序加载失败。
//! 3. 卸载卷/网络路径可能返回 TRUST_E_SUBJECT_FORM_UNKNOWN，
//!    这不等于"无签名"，要区分成"无法校验"。
//! 4. 每个文件都验签很贵（要读证书链），只在用户选中文件时调一次，
//!    不要放进扫描/列表循环。

use std::ffi::c_void;

use crate::win32::wide;

#[link(name = "wintrust")]
extern "system" {
    fn WinVerifyTrust(
        hwnd: *mut c_void,
        pguidActionAgent: *const GUID,
        pData: *mut WINTRUST_DATA,
    ) -> i32;
}

#[repr(C)]
#[derive(Clone, Copy)]
struct GUID {
    data1: u32,
    data2: u16,
    data3: u16,
    data4: [u8; 8],
}

// WINTRUST_ACTION_GENERIC_VERIFY_V2 = {00AAC56B-CD44-11d0-8CC2-00C04FC295EE}
const ACTION_VERIFY: GUID = GUID {
    data1: 0x00aa_c56b,
    data2: 0xcd44,
    data3: 0x11d0,
    data4: [0x8c, 0xc2, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee],
};

#[repr(C)]
struct WINTRUST_FILE_INFO {
    cbStruct: u32,
    pcwszFilePath: *const u16,
    hFile: *mut c_void,
    pgKnownSubject: *mut GUID,
}

// WINTRUST_DATA 按 SDK（wintrust.h）逐字段声明，字段顺序与尺寸必须与之一致。
// union 部分我们只用 pFile（WTD_CHOICE_FILE），其余成员按最大宽度（指针 8B）占位。
#[repr(C)]
struct WINTRUST_DATA {
    cbStruct: u32,
    pPolicyCallbackData: *mut c_void,
    pSIPCallbackData: *mut c_void,
    dwUIChoice: u32,
    fdwRevocationChecks: u32,
    dwUnionChoice: u32,
    // union { pFile, pCatalog, pBlob, pSgnr, pCert, pSignatureSettings } —— 最大 8 字节
    pFile: *mut WINTRUST_FILE_INFO,
    dwStateAction: u32,
    hWVTStateData: *mut c_void,
    pwszURLReference: *const u16,
    dwProvFlags: u32,
    dwUIContext: u32,
    pSignatureSettings: *mut c_void,
}

// WTD_UI_NONE / WTD_CHOICE_FILE / WTD_STATEACTION_IGNORE
const WTD_UI_NONE: u32 = 2;
const WTD_CHOICE_FILE: u32 = 1;
const WTD_STATEACTION_IGNORE: u32 = 0;
// WTD_REVOKE_NONE / WTD_DISABLE_MD2_MD4（跳过弱哈希算法）
const WTD_REVOKE_NONE: u32 = 0;
const WTD_USE_IE4_TRUST_FLAG: u32 = 0x0000_0001;

// WinVerifyTrust 返回码
const ERROR_SUCCESS: i32 = 0;
const TRUST_E_NOSIGNATURE: i32 = 0x800b_0100u32 as i32;
const TRUST_E_BAD_DIGEST: i32 = 0x800b_0103u32 as i32;
const TRUST_E_EXPLICIT_DISTRUST: i32 = 0x800b_0111u32 as i32;
const TRUST_E_SUBJECT_FORM_UNKNOWN: i32 = 0x800b_0005u32 as i32;

/// 验签结果
#[derive(Debug, Clone)]
pub struct SignatureInfo {
    /// signed / unsigned / invalid / unknown
    pub status: &'static str,
    /// 中文显示文案
    pub text: String,
}

/// 便捷判定：文件是否"有有效签名"。
///
/// 供 `rule.require_signature`（强制验签）在判定链路里使用。
/// `invalid`（签名存在但摘要不符）算**未通过** —— 那比完全没签名更可疑。
pub fn is_signed(path: &std::path::Path) -> bool {
    let s = path.to_string_lossy();
    matches!(verify(&s).status, "signed")
}

/// 校验单个文件的 Authenticode 签名。
///
/// 返回 JSON：`{"status":"signed|unsigned|invalid|unknown","text":"签名有效"}`。
/// 不弹窗、不联网校验证书吊销（WTD_REVOKE_NONE），只判断"是否签名 + 摘要是否有效"。
pub fn verify(path: &str) -> SignatureInfo {
    if !path.is_empty() && !std::path::Path::new(path).exists() {
        return SignatureInfo {
            status: "unknown",
            text: "文件不存在，无法校验".into(),
        };
    }

    let wpath = wide(path);
    let mut file_info = WINTRUST_FILE_INFO {
        cbStruct: std::mem::size_of::<WINTRUST_FILE_INFO>() as u32,
        pcwszFilePath: wpath.as_ptr(),
        hFile: std::ptr::null_mut(),
        pgKnownSubject: std::ptr::null_mut(),
    };
    let mut data = WINTRUST_DATA {
        cbStruct: std::mem::size_of::<WINTRUST_DATA>() as u32,
        pPolicyCallbackData: std::ptr::null_mut(),
        pSIPCallbackData: std::ptr::null_mut(),
        dwUIChoice: WTD_UI_NONE,
        fdwRevocationChecks: WTD_REVOKE_NONE,
        dwUnionChoice: WTD_CHOICE_FILE,
        pFile: &mut file_info,
        dwStateAction: WTD_STATEACTION_IGNORE,
        hWVTStateData: std::ptr::null_mut(),
        pwszURLReference: std::ptr::null(),
        dwProvFlags: WTD_USE_IE4_TRUST_FLAG,
        dwUIContext: 0,
        pSignatureSettings: std::ptr::null_mut(),
    };

    // 某些签名提供程序需要 COM 已初始化；这里只调一次，失败也不影响主流程。
    unsafe {
        crate::win32::CoInitializeEx(
            std::ptr::null_mut(),
            crate::win32::COINIT_APARTMENTTHREADED | crate::win32::COINIT_DISABLE_OLE1DDE,
        );
    }

    let hr = unsafe {
        WinVerifyTrust(
            std::ptr::null_mut(),
            &ACTION_VERIFY,
            &mut data as *mut WINTRUST_DATA,
        )
    };

    unsafe { crate::win32::CoUninitialize() };

    match hr {
        ERROR_SUCCESS => SignatureInfo {
            status: "signed",
            text: "签名有效".into(),
        },
        TRUST_E_NOSIGNATURE => SignatureInfo {
            status: "unsigned",
            text: "无签名".into(),
        },
        TRUST_E_BAD_DIGEST | TRUST_E_EXPLICIT_DISTRUST => SignatureInfo {
            status: "invalid",
            text: "签名无效或被篡改".into(),
        },
        TRUST_E_SUBJECT_FORM_UNKNOWN => SignatureInfo {
            status: "unknown",
            text: "无法校验（非 PE / 卸载卷）".into(),
        },
        _ => SignatureInfo {
            status: "unknown",
            text: format!("无法校验（0x{:08X}）", hr as u32),
        },
    }
}

/// 转成 FFI 输出用的 JSON
pub fn to_json(info: &SignatureInfo) -> String {
    fn esc(s: &str) -> String {
        s.chars()
            .flat_map(|c| match c {
                '"' => vec!['\\', '"'],
                '\\' => vec!['\\', '\\'],
                _ => vec![c],
            })
            .collect()
    }
    format!(
        "{{\"status\":\"{}\",\"text\":\"{}\"}}",
        info.status,
        esc(&info.text)
    )
}
