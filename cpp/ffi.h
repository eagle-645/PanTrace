// FFI 声明（与 rust/src/ffi.rs 严格对应）
// 修改任一侧都必须同步另一侧，否则链接期或运行期崩
#pragma once
#include <cstdint>

extern "C" {

// ── 初始化 / 关闭
int32_t pt_init(const char* config_path);
int32_t pt_init_ex(const char* config_path, const char* db_override);
void    pt_shutdown(void);
int32_t pt_last_error(char* buf, int32_t cap);

// ── 概览
int32_t pt_get_summary(char* buf, int32_t cap);
int32_t pt_get_summary_size(void);
int32_t pt_get_nav_counts(char* buf, int32_t cap);
int32_t pt_get_statusbar(char* buf, int32_t cap);

// ── 扫描
int32_t pt_scan_start(void);
int32_t pt_scan_pause(void);
int32_t pt_scan_cancel(void);
int32_t pt_scan_progress(int32_t* pct, int32_t* state);
// 扫描实时统计：纯原子读，不碰 DB，适合 150 ms 轮询
int32_t pt_scan_stats(int64_t* entries, int64_t* unstable, int64_t* skipped,
                      int64_t* elapsed_ms, char* pathBuf, int32_t pathCap);

// ── 变更列表
// 距下次定时扫描剩余秒数（-1 = 定时扫描已关闭）。轻量原子读，可 150 ms 轮询。
// 状态栏「下次扫描 mm:ss」的真实倒计时靠它实时更新。
int64_t pt_next_scan_sec(void);

// 扫描期已哈希的文件数（ScanStats.hashed）；扫描页显示「已哈希 N 个文件」。
// 单独一个函数而不是扩 pt_scan_stats 的参数：那个函数 C++ 侧按位置逐个传，
// 加参数要两侧同时改，且容易错位。开销同级，可一起 150 ms 轮询。
int64_t pt_scan_hashed(void);

int32_t pt_get_changes_page(int32_t offset, int32_t limit, int32_t filter,
                            char* buf, int32_t cap);
int32_t pt_get_changes_page_size(int32_t filter);
// 带 关键词 / 判定 / 时间范围 / 白名单折叠 的变更分页（搜索框 + 两个下拉 + 折叠开关）
// verdict: "" = 全部，或 high / mid / low / whitelist
// since_ts: 0 = 不限，否则只取该 Unix ms 之后的变更
// query: "" = 不限，否则在 new_path / old_path 上模糊匹配
// hide_white: 1 = 折叠命中 watch_list 目标（支持 * 通配）的行
// 返回 JSON 含 "folded"（本轮被折叠的行数）与 "hide_white"
int32_t pt_get_changes_page_ex(int32_t offset, int32_t limit, int32_t kind,
                               const char* verdict, int64_t since_ts, const char* query,
                               int32_t hide_white, char* buf, int32_t cap);
int32_t pt_get_changes_page_size_ex(int32_t kind, const char* verdict, int64_t since_ts,
                                    const char* query);
int32_t pt_get_file_detail(int64_t file_id, char* buf, int32_t cap);

// 内容差异（0.3.0）。change_id 是 changes 表主键，不是 file_id ——
// 同一文件可以有多条变更，各自的旧版本内容不同。
// 返回 JSON：{status, added, removed, truncated, lines:[{k,o,n,t}]}
// status: ok / noold / deleted / binary / toolarge / empty
int32_t pt_get_diff(int64_t change_id, char* buf, int32_t cap);
int32_t pt_get_diff_size(int64_t change_id);

// 规则测试器：给一个路径，返回命中哪些规则、最终判定成什么。
// 返回 JSON：{verdict, rule_id, blacklist, high_ext, catalog, hits:[{id,pattern,verdict}]}
int32_t pt_test_rule(const char* path, char* buf, int32_t cap);

// ── 列表页（名单 / 规则 / 归档 / 索引统计）
// kind: 0=白名单 1=判定规则 2=归档 3=索引库统计
int32_t pt_get_list_page(int32_t kind, int32_t offset, int32_t limit, char* buf, int32_t cap);
int32_t pt_get_list_page_size(int32_t kind);
// 白名单: action=1 删除；规则: action=1 启用 / 0 停用 / 2 删除
int32_t pt_list_action(int32_t kind, int64_t id, int32_t action);

// ── 统计报表
int32_t pt_get_report(char* buf, int32_t cap);
int32_t pt_get_report_size(void);
/// 设置报表时间窗（7 / 14 / 30 天）。非法值返回 -5，不改动当前设置。
int32_t pt_set_report_days(int32_t days);

// ── 待复核（唯一入口：聚合「卡片 + 归档 + 折叠 + 趋势 + 计数」一张 JSON）
// 旧的 pt_get_reviews / _size、pt_get_review_detail、pt_get_review_board_size、
// pt_get_archive 已于 2026-11-18 删除（长期零调用，避免误导后续开发）。
int32_t pt_get_review_board(char* buf, int32_t cap);
// 待复核看板（服务端过滤版）：query = 关键词（NULL/空 = 不筛），
// level = -1 全部 / 0 高危 / 1 提醒 / 2 已忽略。
// 旧签名保留给"无筛选"场景，内部等价于 ex("", -1)。
int32_t pt_get_review_board_ex(const char* query, int32_t level, char* buf, int32_t cap);

// ── 判定 / 白名单 / 监控
int32_t pt_set_verdict(const char* id, const char* verdict);
int32_t pt_add_whitelist(const char* path, const char* reason);

// 新增一条判定规则：pattern = 匹配模式（如 C:\Windows\Temp\*），
// verdict = high / mid / low。返回 0 成功。
int32_t pt_add_rule(const char* pattern, const char* verdict, const char* note);
int32_t pt_toggle_watch(const char* path, int32_t on);
int32_t pt_locate_file(const char* path);
int32_t pt_export_report(const char* path, int32_t kind);

// ── 设置
int32_t pt_get_settings(char* buf, int32_t cap);
int32_t pt_set_setting(const char* key, const char* value);
// 导出用：全部 55 项（含不进 UI 的高级项）的 key/value/default/kind/effect/title
int32_t pt_get_all_settings(char* buf, int32_t cap);
int32_t pt_get_all_settings_size(void);
// 导入单项：0=应用 1=未知项跳过 2=值非法 3=路径本机不存在跳过 -2=未初始化 -99=内部错误
int32_t pt_import_setting(const char* key, const char* value);

// ── 日志
int32_t pt_get_log_tail(int32_t n, char* buf, int32_t cap);

// 日志当前实际使用的目录（已解析为绝对路径）。
// 设置项 log.directory 默认空串 = 跟随软件根，界面要显示解析后的真实路径。
int32_t pt_get_log_dir(char* buf, int32_t cap);

// ── 卷枚举（P1-4）：返回 {"drives":["C:\\","D:\\"],"default":"C:\\"}
int32_t pt_list_volumes(char* buf, int32_t cap);
// ── 重启监控（P1-3）：卷插拔后重新枚举并挂载监控
int32_t pt_restart_monitor(void);

// ── 签名校验（P1-2）
// 返回 {"status":"signed|unsigned|invalid|unknown","text":"签名有效"}；
// 同步校验、可能耗时几十毫秒，只在选中文件时调一次。
int32_t pt_verify_signature(const char* path, char* buf, int32_t cap);

// ── 诊断
int32_t pt_mem_stats(char* buf, int32_t cap);
int32_t pt_reclaim_now(void);

} // extern "C"

// ── 便捷封装
namespace pt {

constexpr int32_t OK = 0;
constexpr int32_t E_BUFCAP = -1;
constexpr int32_t E_NOINIT = -2;
constexpr int32_t E_DB = -3;
constexpr int32_t E_NOWRITE = -4;
constexpr int32_t E_PARAM = -5;
constexpr int32_t E_PANIC = -99;

} // namespace pt
