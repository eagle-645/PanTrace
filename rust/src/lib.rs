//! 盘迹 PanTrace 后端核心
//!
//! 编译为 `staticlib`，由 C++ UI 通过 `extern "C"` 链接。
//! 模块职责：
//! - `win32`      Win32 API 声明（手写，避免 windows crate 版本耦合）
//! - `app_paths`  落盘路径铁律（唯一入口）
//! - `config_json` config.json 容错解析（允许注释与尾逗号）
//! - `logger`     日志（按天滚动、总量上限、1024 进制）
//! - `model`      数据结构
//! - `db`         SQLite 连接与建表
//! - `repo`       各表仓储
//! - `settings`   55 项配置 + 校验矩阵
//! - `hasher`     SHA-256 流式
//! - `diff`       快照差异（双指针归并）
//! - `scan`       扫描引擎（分批落库）
//! - `rules`      路径规则匹配（给变更打 high/mid/low）
//! - `monitor`    ReadDirectoryChangesW
//! - `reclaim`    内存回收（含低内存通知）
//! - `locate`     Shell COM 定位
//! - `signature`  Authenticode 签名校验（WinVerifyTrust）
//! - `ffi`        对外 FFI 接口

#![allow(non_snake_case)]
#![allow(non_camel_case_types)]
#![allow(non_upper_case_globals)]
#![allow(dead_code)]

// ── Clippy 豁免（每条都有明确理由，不是"懒得改"）──

// SAFETY 文档：FFI 导出的 unsafe 前置条件在 cpp/ffi.h 与各函数上方注释里，
// 不在每个函数顶部重复一遍。
#![allow(clippy::missing_safety_doc)]

// Win32 结构体名必须与系统 API 一致（`SYSTEMTIME` / `PMC` / `GUID`）。
// 改成本地风格会让"对照 MSDN 抄结构体"变得容易出错，这是有意保留的。
#![allow(clippy::upper_case_acronyms)]

// FFI 边界的函数参数天然多（指针 + 长度 + 各种输出槽）。
// 合并成结构体会让 C++ 侧的多语言调用变得脆弱，得不偿失。
#![allow(clippy::too_many_arguments)]

// `ptr.add(i)` 形式的索引循环在解析 Win32 二进制缓冲时最直观，
// 改成迭代器反而看不清"第 i 个结构体的偏移"。
#![allow(clippy::needless_range_loop)]

// FFI 导出的函数签名天然接受裸指针（C++ 侧按契约传 `char* buf, int32_t cap`），
// 函数内部用 `unsafe` 块做边界检查后再写。把整个函数标成 `unsafe fn` 会让
// C++ 侧的调用契约变得模糊，而且 Rust 里也照样要写 unsafe 块。
// 缓冲区契约见 `cpp/ffi.h` 顶部与 `write_out` 的实现。
#![allow(clippy::not_unsafe_ptr_arg_deref)]

pub mod win32;
pub mod autostart;
pub mod snapshot;
pub mod diffline;
pub mod app_paths;
pub mod config_json;
pub mod logger;
pub mod model;
pub mod db;
pub mod repo;
pub mod settings;
pub mod hasher;
pub mod diff;
pub mod scan;
pub mod rules;
pub mod monitor;
pub mod reclaim;
pub mod locate;
pub mod signature;
pub mod volumes;
pub mod scheduler;
pub mod retention;
pub mod learning;
pub mod json_out;
pub mod ffi;

/// 日志宏导出到 crate 根，便于各模块 `use crate::{log_info, log_warn};`
pub(crate) use logger::{log_error, log_info, log_warn};
