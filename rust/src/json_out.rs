//! JSON 输出拼装（手写，不引序列化框架，保证字段顺序稳定、体积可控）

use crate::model::*;
use crate::settings::{SettingDefinition, SettingKind, Values};
use crate::{hasher, repo};

/// JSON 字符串转义（UTF-8 原样保留，只转义必须转义的）
pub fn esc(s: &str) -> String {
    let mut o = String::with_capacity(s.len() + 8);
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            '\n' => o.push_str("\\n"),
            '\r' => o.push_str("\\r"),
            '\t' => o.push_str("\\t"),
            c if (c as u32) < 0x20 => o.push_str(&format!("\\u{:04x}", c as u32)),
            c => o.push(c),
        }
    }
    o
}

fn q(s: &str) -> String {
    format!("\"{}\"", esc(s))
}

fn qopt(s: &Option<String>) -> String {
    match s {
        Some(v) => q(v),
        None => "null".into(),
    }
}

// ───────────────────────── summary ─────────────────────────

pub fn summary_json(s: &Summary, scan: &ScanStats) -> String {
    let arr = |a: &[i32; 9]| {
        a.iter()
            .map(|x| x.to_string())
            .collect::<Vec<_>>()
            .join(",")
    };
    format!(
        concat!(
            "{{\"series\":{{\"add\":[{}],\"mod\":[{}],\"del\":[{}]}},",
            "\"prev\":{{\"add\":{},\"mod\":{},\"del\":{}}},",
            "\"mv\":{},",
            "\"review\":{{\"total\":{},\"high\":{},\"mid\":{}}},",
            "\"scan\":{{",
            "\"pct\":{},\"state\":{},\"current_path\":{},",
            "\"stats\":{{\"entries\":{},\"unstable\":{},\"skipped\":{},\"hashed\":{}}},",
            "\"step\":{{\"now\":{},\"total\":{}}},\"elapsed_sec\":{:.1}",
            "}}}}"
        ),
        arr(&s.add_series),
        arr(&s.mod_series),
        arr(&s.del_series),
        s.prev_add,
        s.prev_mod,
        s.prev_del,
        s.renamed,
        s.review_total,
        s.review_high,
        s.review_mid,
        scan.pct,
        scan.state,
        q(&scan.current_path),
        scan.entries,
        scan.unstable,
        scan.skipped,
        scan.hashed,
        scan.step_now,
        scan.step_total,
        scan.elapsed_ms as f64 / 1000.0
    )
}

// ───────────────────────── nav counts ─────────────────────────

pub fn nav_counts_json(n: &NavCounts) -> String {
    format!(
        "{{\"review\":{},\"watchlist\":{},\"rules\":{},\"index_mb\":{},\"timeline\":{},\"whitelist\":{},\"recent\":{}}}",
        n.review, n.watchlist, n.rules, n.index_mb, n.timeline, n.whitelist, n.recent
    )
}

// ───────────────────────── 列表页（名单 / 规则 / 归档 / 索引统计） ─────────────────────────

/// 通用列表 JSON。`enabled` 为 -1 表示该行不适用开关（名单/归档/统计行）。
pub fn list_json(kind: i32, rows: &[ListRow], total: i64, offset: i32, limit: i32) -> String {
    let items: Vec<String> = rows
        .iter()
        .map(|r| {
            format!(
                "{{\"id\":{},\"a\":{},\"b\":{},\"c\":{},\"enabled\":{}}}",
                r.id,
                q(&r.a),
                q(&r.b),
                q(&r.c),
                r.enabled
            )
        })
        .collect();
    format!(
        "{{\"kind\":{},\"total\":{},\"offset\":{},\"limit\":{},\"rows\":[{}]}}",
        kind,
        total,
        offset,
        limit,
        items.join(",")
    )
}

/// 统计报表：趋势（总 + 分类型，长度随 days）+ 类型分布 + 上期对比 + 判定分布 + 热点 + 存储。
pub fn report_json(
    trend: &[i32],
    kind_trend: &[Vec<i32>; 3],
    kinds: &[i64; 4],
    prev: &[i64; 4],
    verdicts: &[(String, i64)],
    exts: &[(String, i64)],
    dirs: &[(String, i64)],
    db_mb: i64,
    baseline: i64,
    changes: i64,
    hash_count: i64,
    hash_bytes: i64,
    days: i64,
) -> String {
    let tr: Vec<String> = trend.iter().map(|x| x.to_string()).collect();
    // 分类型趋势：3 条序列（新增 / 修改 / 删除），长度 = days
    let kt: Vec<String> = kind_trend
        .iter()
        .map(|row| {
            row.iter()
                .map(|x| x.to_string())
                .collect::<Vec<_>>()
                .join(",")
        })
        .collect();
    let vd: Vec<String> = verdicts
        .iter()
        .map(|(v, n)| format!("{{\"key\":{},\"count\":{}}}", q(v), n))
        .collect();
    // 热点：[[名称, 数量], ...]
    let pairs = |xs: &[(String, i64)]| -> Vec<String> {
        xs.iter().map(|(k, n)| format!("[{},{}]", q(k), n)).collect()
    };
    format!(
        concat!(
            "{{\"days\":{},\"trend\":[{}],",
            "\"kind_trend\":[[{}],[{}],[{}]],",
            "\"kinds\":{{\"add\":{},\"mod\":{},\"del\":{},\"ren\":{}}},",
            "\"prev\":{{\"add\":{},\"mod\":{},\"del\":{},\"ren\":{}}},",
            "\"verdicts\":[{}],",
            "\"exts\":[{}],\"dirs\":[{}],",
            "\"storage\":{{\"db_mb\":{},\"baseline\":{},\"changes\":{},\"hash_count\":{},\"hash_bytes\":{}}}}}"
        ),
        days,
        tr.join(","),
        kt[0],
        kt[1],
        kt[2],
        kinds[0],
        kinds[1],
        kinds[2],
        kinds[3],
        prev[0],
        prev[1],
        prev[2],
        prev[3],
        vd.join(","),
        pairs(exts).join(","),
        pairs(dirs).join(","),
        db_mb,
        baseline,
        changes,
        hash_count,
        hash_bytes
    )
}

// ───────────────────────── statusbar ─────────────────────────

/// 状态栏数据。
///
/// `next_scan_sec` 是**真实倒计时秒数**（不是"间隔/60 分钟"那种静态值）：
/// - `-1` = 定时扫描已关闭
/// - `>= 0` = 距下次自动扫描还有多少秒
///
/// 此前 C++ 侧写死了 `"下次扫描 02:41"` 字符串，这个字段就是用来替换它的。
/// `auto_scan_count` / `pending_events` 是调度器的诊断量，便于排查
/// "为什么没自动扫"这类问题。
pub fn statusbar_json(s: &Summary) -> String {
    format!(
        "{{\"baseline\":{},\"last_scan_ms\":{},\"last_scan_ts\":{},\"skipped_rounds\":{},\"review\":{},\
\"next_scan_min\":{},\"next_scan_sec\":{},\"hash_count\":{},\"hash_bytes\":{},\"whitelist\":{},\
\"auto_scan_count\":{},\"pending_events\":{},\"schedule_on\":{}}}",
        s.status_baseline,
        s.status_last_scan_ms,
        s.status_last_scan_ts,
        s.status_skipped_rounds,
        s.review_total,
        s.status_next_scan_min,
        s.status_next_scan_sec,
        s.status_hash_count,
        s.status_hash_bytes,
        s.status_whitelist,
        s.status_auto_scan_count,
        s.status_pending_events,
        if s.status_next_scan_sec >= 0 { 1 } else { 0 }
    )
}

// ───────────────────────── changes page ─────────────────────────
/// 按 dir_key 分组输出。
///
/// `folded` = 因白名单被折叠掉的行数（仅 `hide_white=1` 时非 0），
/// 工具条用它显示「白名单折叠 N 项」。
pub fn changes_page_json(
    _conn: &rusqlite::Connection,
    changes: &[Change],
    total: i64,
    offset: i32,
    limit: i32,
    folded: i64,
    hide_white: bool,
) -> String {
    use std::collections::BTreeMap;

    // dir_key -> rows
    let mut groups: BTreeMap<i64, Vec<&Change>> = BTreeMap::new();
    for c in changes {
        groups.entry(c.dir_key).or_default().push(c);
    }

    let mut gs = Vec::new();
    for (dir_key, rows) in groups {
        let first_path = rows.first().map(|c| c.path.as_str()).unwrap_or("");
        // dir_key 现在是"父目录路径的稳定哈希"，无法反查路径，
        // 直接取组内首条记录的父目录即可（同组必然同父目录）。
        let dir_path = repo::dir_path(first_path);
        let last_ts = rows.iter().map(|c| c.ts).max().unwrap_or(0);
        let alert = rows
            .iter()
            .any(|c| c.kind == ChangeKind::Deleted || c.verdict == "high");

        let row_jsons: Vec<String> = rows
            .iter()
            .map(|c| {
                let name = std::path::Path::new(&c.path)
                    .file_name()
                    .map(|x| x.to_string_lossy().to_string())
                    .unwrap_or_else(|| c.path.clone());
                let delta = match c.size_delta {
                    Some(d) => d.to_string(),
                    None => "null".into(),
                };
                format!(
                    "{{\"id\":{},\"file_id\":{},\"name\":{},\"kind\":{},\"size\":{},\"size_delta\":{},\"mtime\":{},\"verdict\":{},\"white\":{}}}",
                    c.id,
                    c.file_id,
                    q(&name),
                    q(c.kind.tag()),
                    c.size,
                    delta,
                    c.ts,
                    q(&c.verdict),
                    if c.white_hit { 1 } else { 0 }
                )
            })
            .collect();

        gs.push(format!(
            "{{\"dir_key\":{},\"path\":{},\"count\":{},\"last_ts\":{},\"alert\":{},\"rows\":[{}]}}",
            dir_key,
            q(&dir_path),
            rows.len(),
            last_ts,
            if alert { "true" } else { "false" },
            row_jsons.join(",")
        ));
    }

    format!(
        "{{\"total\":{},\"offset\":{},\"limit\":{},\"folded\":{},\"hide_white\":{},\"groups\":[{}]}}",
        total,
        offset,
        limit,
        folded,
        if hide_white { "true" } else { "false" },
        gs.join(",")
    )
}

// ───────────────────────── review board ─────────────────────────

pub fn review_board_json(
    cards: &[ReviewCard],
    archive: &[ArchiveRow],
    folded: &[ArchiveRow],
    trend: &[i32; 14],
    counts: (i64, i64, i64),
    quota_cap: i64,
) -> String {
    let card_json: Vec<String> = cards
        .iter()
        .map(|c| {
            let title = q(&c.title);
            format!(
                concat!(
                    "{{\"id\":{},\"level\":{},\"verdict\":{},\"title\":{},",
                    "\"ts\":{},\"path\":{},",
                    "\"meta\":{{\"size\":{},\"entry_type\":{},\"source\":{},\"signed\":{}}},",
                    "\"actions\":{{\"primary\":\"加白名单\",\"secondary\":[\"标记可疑\",\"定位\"],\"quiet\":\"忽略\"}}}}"
                ),
                q(&c.id),
                q(c.risk.as_str()),
                q(&c.verdict),
                title,
                c.ts,
                q(&c.path),
                c.size,
                q(&c.entry_type),
                q(&c.source),
                if c.signed { "true" } else { "false" }
            )
        })
        .collect();

    let arch_json: Vec<String> = archive
        .iter()
        .map(|r| {
            format!(
                "{{\"dot\":{},\"text\":{},\"verdict\":{},\"ts\":{}}}",
                q(&r.dot),
                q(&r.text),
                q(&r.verdict),
                r.ts
            )
        })
        .collect();

    let fold_json: Vec<String> = folded
        .iter()
        .map(|r| {
            format!(
                "{{\"dot\":{},\"text\":{},\"verdict\":{},\"ts\":{}}}",
                q(&r.dot),
                q(&r.text),
                q(&r.verdict),
                r.ts
            )
        })
        .collect();

    let trend_json = trend
        .iter()
        .map(|x| x.to_string())
        .collect::<Vec<_>>()
        .join(",");

    // 配额语义：`cap` 是"每轮最多打扰你几次"，所以实际展示/计入的 used
    // 不能超过 cap。真实的待复核总数仍由 counts 单独给出（UI 顶部的
    // 高危/提醒标签用那个），两者含义不同，不能混用。
    let used = (counts.0 + counts.1).min(quota_cap.max(0));
    let pct = if quota_cap > 0 {
        (used * 100 / quota_cap).clamp(0, 100)
    } else {
        0
    };
    let oldest_hours = cards
        .iter()
        .map(|c| c.ts)
        .min()
        .map(|t| {
            let now = repo::chrono_now_ms();
            ((now - t).max(0) / 3_600_000).max(0)
        })
        .unwrap_or(0);

    format!(
        concat!(
            "{{\"head\":{{\"sort\":\"risk\",\"chips\":{{\"high\":{},\"mid\":{},\"ignored\":{}}}}},",
            "\"cards\":[{}],",
            "\"archive\":{{\"rows\":[{}]}},",
            "\"folded\":{{\"rows\":[{}]}},",
            "\"panel\":{{",
            "\"risk\":{{\"high\":{},\"mid\":{},\"ignored\":{}}},",
            "\"trend14\":[{}],",
            "\"quota\":{{\"cap\":{},\"used\":{},\"pct\":{}}},",
            "\"oldest_wait_hours\":{},",
            "\"rules\":[\"命中黑名单路径优先\",\"签名缺失 + 可执行扩展名优先\",\"未被学习规则覆盖的变更优先\"]",
            "}}}}"
        ),
        counts.0,
        counts.1,
        counts.2,
        card_json.join(","),
        arch_json.join(","),
        fold_json.join(","),
        counts.0,
        counts.1,
        counts.2,
        trend_json,
        quota_cap,
        used,
        pct,
        oldest_hours
    )
}

// ───────────────────────── detail ─────────────────────────

pub fn review_detail_json(c: &Change, d: Option<&FileDetail>) -> String {
    let file = match d {
        Some(f) => format!(
            "{{\"path\":{},\"size\":{},\"mtime\":{},\"attrs\":{}}}",
            q(&f.path),
            f.size,
            f.mtime,
            f.attrs
        ),
        None => format!(
            "{{\"path\":{},\"size\":{},\"mtime\":{},\"attrs\":0}}",
            q(&c.path),
            c.size,
            c.ts
        ),
    };
    let hash = match d {
        Some(f) => format!(
            "{{\"value\":{},\"ok\":{},\"size\":{},\"mtime\":{}}}",
            q(&f.hash_value),
            if f.hash_ok { "true" } else { "false" },
            f.hash_size,
            f.hash_mtime
        ),
        None => "null".into(),
    };
    format!(
        concat!(
            "{{\"id\":{},\"file\":{},\"hash\":{},",
            "\"timeline\":[{{\"ts\":{},\"kind\":\"created\",\"text\":\"记录变更\"}}],",
            "\"verdict\":{{\"rule_id\":{},\"value\":{},\"reason\":{}}}}}"
        ),
        q(&format!("r-{}", c.id)),
        file,
        hash,
        c.ts,
        c.rule_id.unwrap_or(0),
        q(&c.verdict),
        q("基于路径规则与哈希校验")
    )
}

pub fn file_detail_json(f: &FileDetail) -> String {
    let timeline: Vec<String> = f
        .timeline
        .iter()
        .map(|(ts, kind, text)| {
            format!(
                "{{\"ts\":{},\"kind\":{},\"text\":{}}}",
                ts,
                q(kind),
                q(text)
            )
        })
        .collect();

    format!(
        concat!(
            "{{\"file_id\":{},\"path\":{},\"name\":{},\"size\":{},\"size_delta\":{},",
            "\"mtime\":{},\"first_seen\":{},\"attrs\":{},\"entry_type\":{},\"watched\":{},",
            "\"hash\":{{\"value\":{},\"ok\":{},\"algo\":{},\"size\":{},\"mtime\":{}}},",
            "\"timeline\":[{}],",
            "\"verdict\":{{\"rule_id\":0,\"value\":{},\"reason\":{}}},",
            "\"actions\":{{\"primary\":\"加入白名单\",\"secondary\":[\"标记重点\",\"定位\"],\"quiet\":\"取消重点\"}}}}"
        ),
        f.file_id,
        q(&f.path),
        q(&f.name),
        f.size,
        f.size_delta,
        f.mtime,
        f.first_seen,
        f.attrs,
        q(&f.entry_type),
        if f.watched { "true" } else { "false" },
        q(&hasher::pretty_hash(&f.hash_value)),
        if f.hash_ok { "true" } else { "false" },
        q(&f.hash_algo),
        f.hash_size,
        f.hash_mtime,
        timeline.join(","),
        q(&f.verdict),
        q(&f.reason)
    )
}

// ───────────────────────── archive / log ─────────────────────────

pub fn archive_json(rows: &[ArchiveRow]) -> String {
    let items: Vec<String> = rows
        .iter()
        .map(|r| {
            format!(
                "{{\"dot\":{},\"text\":{},\"verdict\":{},\"ts\":{}}}",
                q(&r.dot),
                q(&r.text),
                q(&r.verdict),
                r.ts
            )
        })
        .collect();
    format!("{{\"rows\":[{}]}}", items.join(","))
}

pub fn log_tail_json(rows: &[(i64, String, String)]) -> String {
    let items: Vec<String> = rows
        .iter()
        .map(|(ts, tag, text)| {
            format!(
                "{{\"ts\":{},\"tag\":{},\"text\":{}}}",
                ts,
                q(tag),
                q(text)
            )
        })
        .collect();
    format!("{{\"rows\":[{}]}}", items.join(","))
}

// ───────────────────────── settings ─────────────────────────

/// `SettingKind` 的稳定字符串名（导出文件 / JSON 输出共用，**改这个等于改文件格式**）。
pub fn kind_name(k: SettingKind) -> &'static str {
    match k {
        SettingKind::Bool => "bool",
        SettingKind::Int => "int",
        SettingKind::Enum => "enum",
        SettingKind::Path => "path",
        SettingKind::Dir => "dir",
        SettingKind::Str => "string",
        SettingKind::List => "list",
    }
}

/// 导出用：**全部 56 项**（含不进 UI 的高级项）的 key/value/默认值/类型/生效方式。
///
/// 为什么单独一个函数：`settings_json` 只输出进 UI 的 28 项，
/// 而「导出设置」必须覆盖全部配置，否则导入到另一台机器会丢高级项。
pub fn all_settings_json(values: &Values) -> String {
    let items: Vec<String> = crate::settings::catalog()
        .iter()
        .map(|d| {
            let v = values
                .get(d.key)
                .cloned()
                .unwrap_or_else(|| d.default.to_string());
            format!(
                "{{\"key\":{},\"value\":{},\"default\":{},\"kind\":{},\"effect\":{},\"title\":{}}}",
                q(d.key),
                q(&v),
                q(d.default),
                q(kind_name(d.kind)),
                q(d.effect.as_str()),
                q(d.title)
            )
        })
        .collect();
    format!(
        "{{\"count\":{},\"settings\":[{}]}}",
        items.len(),
        items.join(",")
    )
}

pub fn settings_json(values: &Values, navsum: &[(&str, String)], progress: i32) -> String {
    use crate::settings::{
        catalog, UI_BASE, UI_HASH, UI_LOG, UI_RULE, UI_SCAN, UI_STORE, UI_UI, UI_WATCH,
    };

    // 展示组顺序固定（与屏 03 导航一致）
    let order = [UI_BASE, UI_SCAN, UI_WATCH, UI_RULE, UI_HASH, UI_STORE, UI_UI, UI_LOG];

    let mut groups = Vec::new();
    for ui in order {
        let mut defs: Vec<&SettingDefinition> = catalog()
            .iter()
            .filter(|d| d.ui_group == Some(ui))
            .collect();
        defs.sort_by_key(|d| d.ui_order);

        let items: Vec<String> = defs
            .iter()
            .map(|d| {
                let v = values.get(d.key).cloned().unwrap_or_else(|| d.default.to_string());
                let opts = if d.options.is_empty() {
                    "[]".to_string()
                } else {
                    format!(
                        "[{}]",
                        d.options
                            .iter()
                            .map(|o| q(o))
                            .collect::<Vec<_>>()
                            .join(",")
                    )
                };
                format!(
                    concat!(
                        "{{\"key\":{},\"title\":{},\"desc\":{},\"type\":{},",
                        "\"value\":{},\"default\":{},\"min\":{},\"max\":{},\"options\":{},",
                        "\"effect\":{},\"hard_locked\":{},\"dangerous\":{}}}"
                    ),
                    q(d.key),
                    q(d.title),
                    q(d.desc),
                    q(match d.kind {
                        SettingKind::Bool => "bool",
                        SettingKind::Int => "int",
                        SettingKind::Enum => "enum",
                        SettingKind::Path => "path",
                        SettingKind::Dir => "dir",
                        SettingKind::Str => "string",
        SettingKind::List => "list",
                    }),
                    q(&v),
                    q(d.default),
                    d.min,
                    d.max,
                    opts,
                    q(d.effect.as_str()),
                    if d.hard_locked { "true" } else { "false" },
                    if d.dangerous { "true" } else { "false" }
                )
            })
            .collect();

        groups.push(format!(
            "{{\"ui_group\":{},\"items\":[{}]}}",
            q(ui),
            items.join(",")
        ));
    }

    let nav_rows: Vec<String> = navsum
        .iter()
        .map(|(k, v)| format!("{{\"k\":{},\"v\":{}}}", q(k), q(v)))
        .collect();

    format!(
        "{{\"groups\":[{}],\"navsum\":{{\"rows\":[{}],\"progress_pct\":{}}}}}",
        groups.join(","),
        nav_rows.join(","),
        progress
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::settings::{with_defaults, Values};

    /// 导出必须是**全量 58 项**（含不进 UI 的高级项），否则跨机器导入会丢配置。
    #[test]
    fn all_settings_export_covers_whole_catalog() {
        let v = with_defaults(&Values::new());
        let js = all_settings_json(&v);
        assert!(js.starts_with("{\"count\":61,"), "导出条数应为 61: {}", &js[..40.min(js.len())]);
        // 抽查：UI 不暴露的高级项也必须出现
        for k in [
            "\"scan.root\"",
            "\"sync.endpoint\"",
            "\"hash.large_part_mb\"",
            "\"data.db_path\"",
        ] {
            assert!(js.contains(k), "导出缺少 {}", k);
        }
        // 每项都带类型与生效方式（导入端据其做兼容）
        assert!(js.contains("\"kind\":"));
        assert!(js.contains("\"effect\":"));
    }
}
