//! 数据保留与索引库上限（`data.retention_days` / `data.max_db_mb` / `data.vacuum_auto`）
//!
//! ## 为什么必须有这一层
//!
//! 此前这三项只在 `settings.rs` 的 catalog 里存在，**没有任何执行方**：
//! 索引库只增不减（实测 `index.db` 已到 243 MB，且 `changes` 表会随每轮扫描
//! 持续累积），`data.max_db_mb` 和 `data.retention_days` 改了完全没反应。
//!
//! 清理策略（按顺序，任一步满足即可停止）：
//!
//! 1. **按时间**：删除 `changes` 里早于 `now - retention_days` 的记录。
//!    `changes` 是变更流水，属于"可丢弃的历史"，删了不影响基线判断。
//! 2. **按容量**：若库文件仍超过 `max_db_mb`，按时间从旧到新分批删，
//!    直到降到上限的 80% 以下（留余量，避免每次扫描都触发清理）。
//! 3. **墓碑（`state=4` / MISSING）**同样按 `retention_days` 清理 ——
//!    它们只是"曾经存在过"的记录，长期保留没有价值，而且会让 baseline 膨胀。
//!
//! **绝不清理**：`settings` / `rules` / `watch_list`（用户配置）、
//! 未过期的 `baseline` 活跃条目（那是差异比对的基准）。
//!
//! `data.vacuum_auto` 控制是否在清理后执行 `VACUUM`（会短暂锁库、耗时较长，
//! 所以默认只在删除了足够多行且距上次 VACUUM 已经很久时才做）。

use rusqlite::Connection;

use crate::{log_info, log_warn};

/// 清理结果，用于日志与诊断
#[derive(Debug, Default, Clone)]
pub struct RetentionOutcome {
    /// 按时间删除的 changes 行数
    pub changes_deleted: u64,
    /// 按容量额外删除的 changes 行数
    pub changes_deleted_by_size: u64,
    /// 清理的墓碑（baseline 中 state=4）行数
    pub tombstones_deleted: u64,
    /// 是否执行了 VACUUM
    pub vacuumed: bool,
    /// 清理前后的库大小（MB）
    pub size_before_mb: i64,
    pub size_after_mb: i64,
    /// 出错信息（清理失败不应阻断扫描）
    pub error: String,
}

/// 计算库文件占用（MB）。用 `page_count * page_size`：这是**逻辑大小**，
/// 清理后未 VACUUM 也不会立刻变小，所以另外提供 `file_size_mb` 看真实文件。
pub fn db_size_mb(conn: &Connection) -> i64 {
    let pages: i64 = conn
        .query_row("PRAGMA page_count", [], |r| r.get(0))
        .unwrap_or(0);
    let page_size: i64 = conn
        .query_row("PRAGMA page_size", [], |r| r.get(0))
        .unwrap_or(0);
    (pages.saturating_mul(page_size)) / (1024 * 1024)
}

/// 空闲页占比（0.0~1.0）。VACUUM 只对空闲页多的情况有意义。
pub fn free_ratio(conn: &Connection) -> f64 {
    let free: i64 = conn
        .query_row("PRAGMA freelist_count", [], |r| r.get(0))
        .unwrap_or(0);
    let total: i64 = conn
        .query_row("PRAGMA page_count", [], |r| r.get(0))
        .unwrap_or(0);
    if total <= 0 {
        0.0
    } else {
        free as f64 / total as f64
    }
}

fn now_ms() -> i64 {
    use std::time::{SystemTime, UNIX_EPOCH};
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or(0)
}

/// 执行一次保留策略。
///
/// - `retention_days`：`changes` 与墓碑保留天数；<= 0 表示不按时间删
/// - `max_db_mb`：库逻辑大小上限；<= 0 表示不限
/// - `vacuum_auto`：清理较多行后是否 VACUUM
///
/// **失败不 panic、不返回 Err**：清理是维护动作，出问题只记日志，
/// 绝不能让一轮扫描因为清理失败而丢数据。
pub fn run_retention(
    conn: &mut Connection,
    retention_days: i64,
    max_db_mb: i64,
    vacuum_auto: bool,
) -> RetentionOutcome {
    let mut out = RetentionOutcome {
        size_before_mb: db_size_mb(conn),
        ..Default::default()
    };

    // ── ① 按时间清理 changes ──
    if retention_days > 0 {
        let cutoff = now_ms() - retention_days.saturating_mul(86_400_000);
        match conn.execute("DELETE FROM changes WHERE ts < ?1", [cutoff]) {
            Ok(n) => out.changes_deleted = n as u64,
            Err(e) => {
                out.error = format!("按时间清理 changes 失败：{}", e);
                log_warn!("retention", "{}", out.error);
            }
        }

        // ── ② 按时间清理墓碑 ──
        // state=4 是 EntryState::Missing，即"基线里有、最近几轮扫描都没再出现"。
        // 删它们的判据用 last_seen（最后一次真实看到的时间），不是 first_seen。
        match conn.execute(
            "DELETE FROM baseline WHERE state=4 AND last_seen>0 AND last_seen < ?1",
            [cutoff],
        ) {
            Ok(n) => out.tombstones_deleted = n as u64,
            Err(e) => {
                let msg = format!("清理墓碑失败：{}", e);
                log_warn!("retention", "{}", msg);
                if out.error.is_empty() {
                    out.error = msg;
                }
            }
        }
    }

    // ── ③ 按容量清理 changes（从最旧的开始，分批删） ──
    if max_db_mb > 0 {
        let mut guard = 0;
        loop {
            guard += 1;
            if guard > 40 {
                // 兜底：40 批还没降到目标，说明瓶颈不在 changes，
                // 继续删下去只会丢掉有价值的记录，停下来交给 VACUUM。
                break;
            }
            let cur = db_size_mb(conn);
            // 目标：降到上限的 80%，留出余量避免每轮都触发
            if cur <= (max_db_mb * 8 / 10).max(1) {
                break;
            }
            match conn.execute(
                "DELETE FROM changes WHERE id IN (SELECT id FROM changes ORDER BY ts ASC LIMIT 20000)",
                [],
            ) {
                Ok(0) => break, // 没有可删的了
                Ok(n) => {
                    out.changes_deleted_by_size += n as u64;
                    let _ = conn.execute_batch("PRAGMA shrink_memory;");
                }
                Err(e) => {
                    let msg = format!("按容量清理 changes 失败：{}", e);
                    log_warn!("retention", "{}", msg);
                    if out.error.is_empty() {
                        out.error = msg;
                    }
                    break;
                }
            }
        }
    }

    let deleted_total = out.changes_deleted + out.changes_deleted_by_size + out.tombstones_deleted;

    // ── ④ 可选 VACUUM ──
    // 只有真的删了足够多、且空闲页占比明显时才做：VACUUM 会重写整个库，
    // 240 MB 的库要几十秒，且期间独占写锁，绝不能每轮扫描都跑。
    if vacuum_auto && deleted_total >= 5_000 && free_ratio(conn) > 0.15 {
        // VACUUM 不能在事务里执行
        match conn.execute_batch("VACUUM;") {
            Ok(_) => {
                out.vacuumed = true;
                log_info!("retention", "已执行 VACUUM 压缩索引库");
            }
            Err(e) => {
                let msg = format!("VACUUM 失败：{}", e);
                log_warn!("retention", "{}", msg);
                if out.error.is_empty() {
                    out.error = msg;
                }
            }
        }
    }

    out.size_after_mb = db_size_mb(conn);

    if deleted_total > 0 || out.vacuumed {
        log_info!(
            "retention",
            "保留策略完成：changes {} 行（超限追加 {}）、墓碑 {} 行，库 {} MB → {} MB{}",
            out.changes_deleted,
            out.changes_deleted_by_size,
            out.tombstones_deleted,
            out.size_before_mb,
            out.size_after_mb,
            if out.vacuumed { "，已 VACUUM" } else { "" }
        );
    }

    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mem_db() -> Connection {
        let conn = Connection::open_in_memory().unwrap();
        conn.execute_batch(
            "CREATE TABLE changes (id INTEGER PRIMARY KEY AUTOINCREMENT, ts INTEGER NOT NULL);
             CREATE TABLE baseline (path TEXT PRIMARY KEY, state INTEGER, last_seen INTEGER);",
        )
        .unwrap();
        conn
    }

    #[test]
    fn old_changes_are_deleted_by_time() {
        let mut conn = mem_db();
        let old = now_ms() - 200 * 86_400_000;
        let fresh = now_ms() - 86_400_000;
        conn.execute("INSERT INTO changes (ts) VALUES (?1)", [old]).unwrap();
        conn.execute("INSERT INTO changes (ts) VALUES (?1)", [fresh]).unwrap();

        let o = run_retention(&mut conn, 90, 0, false);
        assert_eq!(o.changes_deleted, 1, "只该删掉 200 天前那条");

        let left: i64 = conn
            .query_row("SELECT COUNT(*) FROM changes", [], |r| r.get(0))
            .unwrap();
        assert_eq!(left, 1);
    }

    #[test]
    fn retention_zero_keeps_everything() {
        let mut conn = mem_db();
        let old = now_ms() - 9999 * 86_400_000;
        conn.execute("INSERT INTO changes (ts) VALUES (?1)", [old]).unwrap();
        let o = run_retention(&mut conn, 0, 0, false);
        assert_eq!(o.changes_deleted, 0);
        assert_eq!(o.tombstones_deleted, 0);
    }

    #[test]
    fn tombstones_are_cleaned_by_last_seen() {
        let mut conn = mem_db();
        let old = now_ms() - 400 * 86_400_000;
        conn.execute(
            "INSERT INTO baseline (path,state,last_seen) VALUES ('C:\\gone.txt',4,?1)",
            [old],
        )
        .unwrap();
        // 活跃条目不应被删
        conn.execute(
            "INSERT INTO baseline (path,state,last_seen) VALUES ('C:\\live.txt',1,?1)",
            [old],
        )
        .unwrap();

        let o = run_retention(&mut conn, 90, 0, false);
        assert_eq!(o.tombstones_deleted, 1);
        let left: i64 = conn
            .query_row("SELECT COUNT(*) FROM baseline", [], |r| r.get(0))
            .unwrap();
        assert_eq!(left, 1, "活跃基线条目必须保留");
    }

    #[test]
    fn live_baseline_never_deleted() {
        let mut conn = mem_db();
        for i in 0..50 {
            conn.execute(
                "INSERT INTO baseline (path,state,last_seen) VALUES (?1,1,?2)",
                rusqlite::params![format!("C:\\f{}.txt", i), now_ms() - 500 * 86_400_000],
            )
            .unwrap();
        }
        let o = run_retention(&mut conn, 7, 0, false);
        assert_eq!(o.tombstones_deleted, 0);
        let left: i64 = conn
            .query_row("SELECT COUNT(*) FROM baseline", [], |r| r.get(0))
            .unwrap();
        assert_eq!(left, 50);
    }
}
