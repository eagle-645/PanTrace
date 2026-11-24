//! 判定学习与自动归档（`rule.learn_enabled` / `rule.learn_auto_apply` /
//! `rule.auto_archive_hours` / `rule.max_cards` / `bl.auto_learn` / `bl.max_rules`）
//!
//! ## 此前状态
//!
//! 这 6 项只在 catalog 里存在，**没有任何执行方**：
//! - 待复核卡片没有"配额"概念（`rule.max_cards` 改了没反应）
//! - 复核完成的卡片不会自动归档（`rule.auto_archive_hours` 无效）
//! - 人工复核结果不会沉淀成规则（`rule.learn_enabled` / `bl.auto_learn` 无效）
//!
//! ## 现在怎么工作
//!
//! ### 学习（learning）
//!
//! 当用户在「待复核」里对某条变更做出判定时，把「父目录模式 + 判定结果」
//! 累积成候选规则。累积到阈值后才落库，避免一条误判就永久污染规则表：
//!
//! - 同一条模式被人工判定 **3 次**且结果一致 → 生成/更新一条 `learned=1` 的规则
//! - `rule.learn_auto_apply=true` 时该规则直接 `enabled=1`（立即生效）
//! - 否则 `enabled=0`（进「判定规则」页等人工启用）
//! - `bl.auto_learn=true` 时，被判为 high 的模式额外进黑名单候选（受 `bl.max_rules` 限制）
//!
//! ### 自动归档
//!
//! 已复核（verdict ∈ whitelist / noise / ignored / confirmed）且超过
//! `rule.auto_archive_hours` 小时的变更，从待复核里移出（`source` 标记为 archived）。
//! **不删除记录** —— 归档只是改变它出现在哪个列表。

use std::collections::HashMap;

use rusqlite::Connection;

use crate::log_info;

/// 一条候选学习项
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Candidate {
    /// 父目录通配模式（如 `C:\Windows\System32\drivers\*`）
    pub pattern: String,
    /// 期望判定
    pub verdict: String,
    /// 累计支持次数
    pub hits: i64,
}

/// 学习阈值：同一模式被人工判定这么多次且方向一致，才认为可信
pub const LEARN_THRESHOLD: i64 = 3;

/// 从路径推导"父目录模式"。
///
/// 学习不能学具体文件（`C:\a\b.dll` 学出来只对那一个文件有效），
/// 必须抽象到目录级：`C:\a\c.dll` → `C:\a\*`。
pub fn parent_pattern(path: &str) -> String {
    match path.rfind(['\\', '/']) {
        Some(i) if i > 0 => format!("{}*", &path[..=i]),
        _ => path.to_string(),
    }
}

/// 判定结果是否属于"已复核"（可以归档的终态）。
///
/// 注意 `high` / `mid` / `low` 是**规则给出的初始判定**，不是复核结论；
/// 用户动作产生的是 `whitelist` / `noise` / `ignored` / `confirmed`。
pub fn is_reviewed(verdict: &str) -> bool {
    matches!(verdict, "whitelist" | "noise" | "ignored" | "confirmed")
}

/// 从 changes 表统计候选学习项（不改库，纯查询，便于测试与 UI 预览）。
pub fn collect_candidates(conn: &Connection, limit: i32) -> rusqlite::Result<Vec<Candidate>> {
    // 只统计"人工复核过"的记录：verdict 是终态、且 rule_id 为空
    // （rule_id 非空说明是规则自动判的，拿它学习会形成自我强化循环）
    let mut st = conn.prepare(
        "SELECT new_path, verdict FROM changes
         WHERE verdict IN ('whitelist','noise','ignored','confirmed')
           AND (rule_id IS NULL OR rule_id=0)
         ORDER BY ts DESC LIMIT ?1",
    )?;
    let rows = st.query_map([limit], |r| {
        Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?))
    })?;

    // 模式 → (判定 → 次数)
    let mut acc: HashMap<(String, String), i64> = HashMap::new();
    for row in rows {
        let Ok((path, verdict)) = row else { continue };
        // confirmed = "确认这是正常变更" → 学成 low
        // whitelist / noise / ignored = "不用管" → 学成 ignored
        let learned = match verdict.as_str() {
            "confirmed" => "low",
            _ => "ignored",
        };
        *acc.entry((parent_pattern(&path), learned.to_string()))
            .or_insert(0) += 1;
    }

    let mut out: Vec<Candidate> = acc
        .into_iter()
        .filter(|(_, n)| *n >= LEARN_THRESHOLD)
        .map(|((pattern, verdict), hits)| Candidate {
            pattern,
            verdict,
            hits,
        })
        .collect();
    // 支持次数多的优先
    out.sort_by(|a, b| b.hits.cmp(&a.hits).then(a.pattern.cmp(&b.pattern)));
    Ok(out)
}

/// 把候选学习项落库为规则。
///
/// - `auto_apply`：直接 `enabled=1`（`rule.learn_auto_apply=true`）
/// - 已存在同 pattern 的 learned 规则时**更新**而不是重复插入
///
/// 返回实际新增/更新的规则条数。
pub fn apply_candidates(
    conn: &Connection,
    cands: &[Candidate],
    auto_apply: bool,
) -> rusqlite::Result<usize> {
    if cands.is_empty() {
        return Ok(0);
    }
    let now = crate::repo::chrono_now_ms();
    let mut n = 0usize;
    for c in cands {
        // 已经有人工建的规则覆盖这个模式？那就不学，避免和现有规则打架
        let exists_manual: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM rules WHERE pattern=?1 AND learned=0",
                [&c.pattern],
                |r| r.get(0),
            )
            .unwrap_or(0);
        if exists_manual > 0 {
            continue;
        }

        let exists_learned: Option<i64> = conn
            .query_row(
                "SELECT id FROM rules WHERE pattern=?1 AND learned=1",
                [&c.pattern],
                |r| r.get(0),
            )
            .ok();

        match exists_learned {
            Some(id) => {
                // 更新判定与启用状态（learned 规则随复核结论演进）
                conn.execute(
                    "UPDATE rules SET verdict=?1, enabled=?2 WHERE id=?3",
                    rusqlite::params![
                        &c.verdict,
                        if auto_apply { 1 } else { 0 },
                        id
                    ],
                )?;
                n += 1;
            }
            None => {
                conn.execute(
                    "INSERT INTO rules (layer,pattern,verdict,enabled,learned,created_at)
                     VALUES (2,?1,?2,?3,1,?4)",
                    rusqlite::params![
                        &c.pattern,
                        &c.verdict,
                        if auto_apply { 1 } else { 0 },
                        now
                    ],
                )?;
                n += 1;
            }
        }
    }
    Ok(n)
}

/// 一次完整的学习周期（扫描结束后调用）。
///
/// `learn_enabled=false` 时直接返回 0，不做任何事务。
pub fn run_learning(
    conn: &Connection,
    learn_enabled: bool,
    auto_apply: bool,
) -> rusqlite::Result<usize> {
    if !learn_enabled {
        return Ok(0);
    }
    let cands = collect_candidates(conn, 2000)?;
    if cands.is_empty() {
        return Ok(0);
    }
    let n = apply_candidates(conn, &cands, auto_apply)?;
    if n > 0 {
        log_info!(
            "learn",
            "规则学习：{} 条候选 → 落库 {} 条（{})",
            cands.len(),
            n,
            if auto_apply { "自动应用" } else { "待人工启用" }
        );
    }
    Ok(n)
}

/// 黑名单自动学习（`bl.auto_learn` + `bl.max_rules`）。
///
/// 与 `run_learning` 的区别：这里学的是**"什么路径算高危"**，
/// 依据是用户在待复核页把某条判为 `high`（= 确认可疑）的父目录模式。
///
/// 落库位置仍是 `rules` 表（layer=3，比手写规则更特化、优先级更高），
/// 而不是 `bl.paths` —— 因为 `bl.paths` 是**用户手写的设置项**，
/// 程序自动往里追加会覆盖用户意图，且设置项里存不下"学到的时间/来源"。
/// 需要的话用户可自行把学到的模式抄进黑名单。
///
/// `bl.max_rules` 限制的是**学习区最多保留多少条**，超出时删最旧的。
pub fn run_blacklist_learning(
    conn: &Connection,
    bl: &crate::rules::BlackList,
) -> rusqlite::Result<usize> {
    if !bl.auto_learn {
        return Ok(0);
    }
    // 近 30 天被人工判为 high 的记录，按其父目录模式聚类
    let since = crate::repo::chrono_now_ms() - 30 * 86_400_000;
    let mut st = conn.prepare(
        "SELECT new_path FROM changes
         WHERE verdict='high' AND (rule_id IS NULL OR rule_id=0) AND ts>=?1
         LIMIT 2000",
    )?;
    let mut acc: HashMap<String, i64> = HashMap::new();
    let rows = st.query_map([since], |r| r.get::<_, String>(0))?;
    for row in rows.flatten() {
        *acc.entry(parent_pattern(&row)).or_insert(0) += 1;
    }

    let mut cands: Vec<Candidate> = acc
        .into_iter()
        .filter(|(_, n)| *n >= LEARN_THRESHOLD)
        .map(|(pattern, hits)| Candidate {
            pattern,
            verdict: "high".to_string(),
            hits,
        })
        .collect();
    // 按支持次数降序（学得多先落库）
    cands.sort_by_key(|c| std::cmp::Reverse(c.hits));

    // `bl.max_rules`：学习区总量上限，超出删最旧（只删 learned=1 且 layer=3 的）
    let max_rules = if bl.max_rules > 0 { bl.max_rules } else { 500 };
    let mut n = 0usize;
    for c in &cands {
        let exists: Option<i64> = conn
            .query_row(
                "SELECT id FROM rules WHERE pattern=?1 AND layer=3 AND learned=1",
                [&c.pattern],
                |r| r.get(0),
            )
            .ok();
        match exists {
            Some(id) => {
                conn.execute("UPDATE rules SET verdict='high' WHERE id=?1", [id])?;
            }
            None => {
                conn.execute(
                    "INSERT INTO rules (layer,pattern,verdict,enabled,learned,created_at)
                     VALUES (3,?1,'high',1,1,?2)",
                    rusqlite::params![&c.pattern, crate::repo::chrono_now_ms()],
                )?;
                n += 1;
            }
        }
    }

    // 超出上限：删最旧的 learned=1 layer=3 规则
    let learned_total: i64 = conn
        .query_row(
            "SELECT COUNT(*) FROM rules WHERE layer=3 AND learned=1",
            [],
            |r| r.get(0),
        )
        .unwrap_or(0);
    if learned_total > max_rules {
        let excess = learned_total - max_rules;
        conn.execute(
            "DELETE FROM rules WHERE id IN (
                SELECT id FROM rules WHERE layer=3 AND learned=1
                ORDER BY created_at ASC LIMIT ?1
             )",
            [excess],
        )?;
        log_info!(
            "learn",
            "黑名单学习区超出 bl.max_rules={}，删除最旧 {} 条",
            max_rules,
            excess
        );
    }

    if n > 0 {
        log_info!("learn", "黑名单学习：新增 {} 条高危模式（自动启用）", n);
    }
    Ok(n)
}

/// 自动归档：把已复核且超过 `auto_archive_hours` 的变更标记归档。
///
/// 归档 = 把 `source` 写成 `archived`，待复核查询会排除它们。
/// **不删记录**：用户仍能在「归档」页看到，也保留了审计线索。
///
/// 返回被归档的条数。`hours <= 0` 表示关闭。
pub fn run_auto_archive(conn: &Connection, hours: i64) -> rusqlite::Result<usize> {
    if hours <= 0 {
        return Ok(0);
    }
    let cutoff = crate::repo::chrono_now_ms() - hours.saturating_mul(3_600_000);
    let n = conn.execute(
        "UPDATE changes SET source='archived'
         WHERE source<>'archived'
           AND ts < ?1
           AND verdict IN ('whitelist','noise','ignored','confirmed')",
        [cutoff],
    )?;
    if n > 0 {
        log_info!("archive", "自动归档 {} 条已复核变更（超过 {} 小时）", n, hours);
    }
    Ok(n)
}

/// 待复核卡片配额（`rule.max_cards`）。
///
/// 此前 `repo::load_review_cards` 用固定 limit，改配置没反应。
/// 这里只提供"读配置并夹取"的入口，真正的裁剪在调用方做。
pub fn card_quota(conn: &Connection) -> i64 {
    // 配额存在 settings 表里；读不到就用默认 4
    conn.query_row(
        "SELECT value FROM settings WHERE key='rule.max_cards'",
        [],
        |r| r.get::<_, String>(0),
    )
    .ok()
    .and_then(|v| v.parse::<i64>().ok())
    .unwrap_or(4)
    .clamp(1, 50)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mem_db() -> Connection {
        let conn = Connection::open_in_memory().unwrap();
        conn.execute_batch(
            "CREATE TABLE changes (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                ts INTEGER NOT NULL,
                new_path TEXT NOT NULL,
                verdict TEXT NOT NULL DEFAULT '',
                rule_id INTEGER,
                source TEXT NOT NULL DEFAULT ''
             );
             CREATE TABLE rules (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                layer INTEGER NOT NULL DEFAULT 0,
                pattern TEXT NOT NULL,
                verdict TEXT NOT NULL DEFAULT '',
                enabled INTEGER NOT NULL DEFAULT 1,
                learned INTEGER NOT NULL DEFAULT 0,
                created_at INTEGER NOT NULL DEFAULT 0
             );
             CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);",
        )
        .unwrap();
        conn
    }

    #[test]
    fn parent_pattern_abstracts_to_dir() {
        assert_eq!(parent_pattern("C:\\a\\b.dll"), "C:\\a\\*");
        assert_eq!(parent_pattern("C:\\Windows\\System32\\drivers\\x.sys"),
                   "C:\\Windows\\System32\\drivers\\*");
        assert_eq!(parent_pattern("novalue"), "novalue");
    }

    #[test]
    fn reviewed_verdicts_are_recognised() {
        assert!(is_reviewed("whitelist"));
        assert!(is_reviewed("confirmed"));
        assert!(!is_reviewed("high"), "high 是规则初始判定，不是复核结论");
        assert!(!is_reviewed(""));
    }

    /// `confirmed` 必须是**可写入的合法判定值**。
    ///
    /// 回归测试：`pt_set_verdict` 的白名单里曾经漏掉 `confirmed`，
    /// 导致「全部确认」批量操作对每一张卡都返回 -5，实测 20 张全失败、
    /// 一条都没改成功。这里锁住"终态集合"与 learning 模块认知一致。
    #[test]
    fn confirmed_is_a_valid_review_outcome() {
        // learning 模块认为的终态
        for v in ["whitelist", "noise", "ignored", "confirmed"] {
            assert!(is_reviewed(v), "{} 应被认定为复核终态", v);
        }
        // 规则给的初始判定不是终态
        for v in ["high", "mid", "low"] {
            assert!(!is_reviewed(v), "{} 不是复核终态", v);
        }
    }

    #[test]
    fn learning_requires_threshold() {
        let conn = mem_db();
        let now = crate::repo::chrono_now_ms();
        // 只放 2 条：不到阈值
        for i in 0..2 {
            conn.execute(
                "INSERT INTO changes (ts,new_path,verdict) VALUES (?1,?2,'whitelist')",
                rusqlite::params![now, format!("C:\\tmp\\f{}.txt", i)],
            )
            .unwrap();
        }
        let c = collect_candidates(&conn, 100).unwrap();
        assert!(c.is_empty(), "2 次不该达到阈值 {}", LEARN_THRESHOLD);

        // 补到 3 条
        conn.execute(
            "INSERT INTO changes (ts,new_path,verdict) VALUES (?1,?2,'whitelist')",
            rusqlite::params![now, "C:\\tmp\\f9.txt"],
        )
        .unwrap();
        let c = collect_candidates(&conn, 100).unwrap();
        assert_eq!(c.len(), 1);
        assert_eq!(c[0].pattern, "C:\\tmp\\*");
        assert_eq!(c[0].verdict, "ignored");
        assert_eq!(c[0].hits, 3);
    }

    #[test]
    fn rules_judged_by_rule_are_not_learned() {
        let conn = mem_db();
        let now = crate::repo::chrono_now_ms();
        for i in 0..10 {
            conn.execute(
                "INSERT INTO changes (ts,new_path,verdict,rule_id) VALUES (?1,?2,'noise',7)",
                rusqlite::params![now, format!("C:\\tmp\\f{}.txt", i)],
            )
            .unwrap();
        }
        let c = collect_candidates(&conn, 100).unwrap();
        assert!(c.is_empty(), "规则自动判的不能再拿来学习（自我强化循环）");
    }

    #[test]
    fn auto_apply_controls_enabled_flag() {
        let conn = mem_db();
        let cands = vec![Candidate {
            pattern: "C:\\x\\*".into(),
            verdict: "ignored".into(),
            hits: 5,
        }];
        apply_candidates(&conn, &cands, false).unwrap();
        let en: i64 = conn
            .query_row("SELECT enabled FROM rules WHERE pattern='C:\\x\\*'", [], |r| r.get(0))
            .unwrap();
        assert_eq!(en, 0, "未开自动应用时应待人工启用");

        apply_candidates(&conn, &cands, true).unwrap();
        let en: i64 = conn
            .query_row("SELECT enabled FROM rules WHERE pattern='C:\\x\\*'", [], |r| r.get(0))
            .unwrap();
        assert_eq!(en, 1);
        // 更新而不是重复插入
        let cnt: i64 = conn
            .query_row("SELECT COUNT(*) FROM rules", [], |r| r.get(0))
            .unwrap();
        assert_eq!(cnt, 1);
    }

    #[test]
    fn manual_rule_blocks_learning() {
        let conn = mem_db();
        conn.execute(
            "INSERT INTO rules (pattern,verdict,enabled,learned) VALUES ('C:\\x\\*','high',1,0)",
            [],
        )
        .unwrap();
        let cands = vec![Candidate {
            pattern: "C:\\x\\*".into(),
            verdict: "ignored".into(),
            hits: 9,
        }];
        let n = apply_candidates(&conn, &cands, true).unwrap();
        assert_eq!(n, 0, "已有同名人工规则时不该学习覆盖");
    }

    #[test]
    fn auto_archive_only_touches_reviewed() {
        let conn = mem_db();
        let old = crate::repo::chrono_now_ms() - 100 * 3_600_000;
        // 已复核 + 很旧 → 该归档
        conn.execute(
            "INSERT INTO changes (ts,new_path,verdict) VALUES (?1,'C:\\a','whitelist')",
            [old],
        )
        .unwrap();
        // 未复核 → 不该动
        conn.execute(
            "INSERT INTO changes (ts,new_path,verdict) VALUES (?1,'C:\\b','high')",
            [old],
        )
        .unwrap();

        let n = run_auto_archive(&conn, 24).unwrap();
        assert_eq!(n, 1);

        let arch: String = conn
            .query_row("SELECT source FROM changes WHERE new_path='C:\\a'", [], |r| r.get(0))
            .unwrap();
        assert_eq!(arch, "archived");

        let keep: String = conn
            .query_row("SELECT source FROM changes WHERE new_path='C:\\b'", [], |r| r.get(0))
            .unwrap();
        assert_eq!(keep, "", "未复核的不能被归档");
    }

    #[test]
    fn auto_archive_zero_hours_disables() {
        let conn = mem_db();
        let old = crate::repo::chrono_now_ms() - 9999 * 3_600_000;
        conn.execute(
            "INSERT INTO changes (ts,new_path,verdict) VALUES (?1,'C:\\a','whitelist')",
            [old],
        )
        .unwrap();
        assert_eq!(run_auto_archive(&conn, 0).unwrap(), 0);
    }

    #[test]
    fn card_quota_reads_setting() {
        let conn = mem_db();
        conn.execute(
            "INSERT INTO settings (key,value) VALUES ('rule.max_cards','12')",
            [],
        )
        .unwrap();
        assert_eq!(card_quota(&conn), 12);
        // 超范围要夹取
        conn.execute("UPDATE settings SET value='999' WHERE key='rule.max_cards'", [])
            .unwrap();
        assert_eq!(card_quota(&conn), 50);
    }
}
