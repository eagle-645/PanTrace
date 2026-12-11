//! 各表仓储（**全部直写 SQL，不用 ORM**）

use rusqlite::{params, Connection, OptionalExtension};

use crate::model::*;

// ───────────────────────── baseline ─────────────────────────

/// 分批 upsert（每批由调用方控制大小）
///
/// 冲突键是 **path 而不是 file_id** —— 目录联接（如 `Program Files (x86)`
/// 指向 `Program Files`）会让两个不同路径共享同一个 FileId，
/// 用它做键会互相覆盖。
pub fn upsert_baseline_batch(conn: &mut Connection, batch: &[Entry]) -> rusqlite::Result<()> {
    let tx = conn.transaction()?;
    {
        let mut st = tx.prepare_cached(
            "INSERT INTO baseline
               (path,file_id,parent_id,entry_type,size,mtime,attrs,volume_id,state,watched,
                first_seen,last_seen,hash,hash_size,hash_mtime)
             VALUES (?1,?2,?3,?4,?5,?6,?7,0,?8,?9,?10,?11,?12,?13,?14)
             ON CONFLICT(path) DO UPDATE SET
               file_id=excluded.file_id, parent_id=excluded.parent_id,
               entry_type=excluded.entry_type,
               size=excluded.size, mtime=excluded.mtime, attrs=excluded.attrs,
               state=excluded.state, watched=excluded.watched, last_seen=excluded.last_seen,
               hash=COALESCE(excluded.hash, baseline.hash),
               hash_size=CASE WHEN excluded.hash IS NOT NULL THEN excluded.hash_size ELSE baseline.hash_size END,
               hash_mtime=CASE WHEN excluded.hash IS NOT NULL THEN excluded.hash_mtime ELSE baseline.hash_mtime END",
        )?;
        for e in batch {
            st.execute(params![
                e.path,
                e.file_id,
                e.parent_id,
                if e.is_dir { 1i32 } else { 0i32 },
                e.size as i64,
                e.mtime,
                e.attrs as i64,
                e.state.as_i32(),
                if e.watched { 1i32 } else { 0i32 },
                e.first_seen,
                e.last_seen,
                e.hash,
                e.hash_size as i64,
                e.hash_mtime,
            ])?;
        }
    }
    tx.commit()
}

pub fn baseline_count(conn: &Connection) -> i64 {
    conn.query_row("SELECT COUNT(*) FROM baseline", [], |r| r.get(0))
        .unwrap_or(0)
}

/// 哈希库真实统计：已计算哈希的条目数 + 这些文件的字节总量。
///
/// 口径是 `baseline.hash` 非空 —— 只有真正算过并落库的才算，
/// 不拿"应算多少"或设计稿数字充数。
pub fn hash_stats(conn: &Connection) -> (i64, i64) {
    conn.query_row(
        "SELECT COUNT(*), COALESCE(SUM(size),0) FROM baseline
         WHERE hash IS NOT NULL AND hash <> ''",
        [],
        |r| Ok((r.get::<_, i64>(0)?, r.get::<_, i64>(1)?)),
    )
    .unwrap_or((0, 0))
}

/// 写回单个文件的哈希三元组（`path` 是 baseline 主键）。
pub fn set_baseline_hash(
    conn: &Connection,
    path: &str,
    hash: &str,
    size: u64,
    mtime: i64,
) -> rusqlite::Result<usize> {
    conn.execute(
        "UPDATE baseline SET hash=?1, hash_size=?2, hash_mtime=?3 WHERE path=?4",
        params![hash, size as i64, mtime, path],
    )
}

/// 载入 (path, size, mtime, file_id) 供 diff 使用，**按 path 升序**。
///
/// 排序键是 path：diff 的双指针必须和唯一键一致，否则归并会错配。
/// path 上的主键索引让这个 ORDER BY 走索引扫描，不需要额外排序。
pub fn load_snapshot(conn: &Connection) -> rusqlite::Result<Vec<(String, u64, i64, i64)>> {
    let mut st = conn.prepare("SELECT path,size,mtime,file_id FROM baseline ORDER BY path")?;
    let rows = st.query_map([], |r| {
        Ok((
            r.get::<_, String>(0)?,
            r.get::<_, i64>(1)? as u64,
            r.get::<_, i64>(2)?,
            r.get::<_, i64>(3)?,
        ))
    })?;
    rows.collect()
}

/// 流式差异用的单行类型：(path, size, mtime, file_id)
pub type SnapRow = (String, u64, i64, i64);

/// 把「上一轮基线」快照物化到 TEMP 表，供流式 diff 用。
///
/// 为什么需要它：全量 diff 要同时持有 old + now 两份快照（40 万条时约
/// 238 MB，两份 Vec<string> 常驻）。流式版改成把 old 落到 SQLite 的 TEMP
/// 表（磁盘，`temp_store=FILE` 且目录指向软件根），now 留在 baseline，
/// 两侧各开一个 `ORDER BY path` 游标逐行归并，内存与文件数解耦。
/// 典型一轮变更只有几十到几千条，changes Vec 很小。
///
/// **调用顺序铁律**：必须在扫描开始（upsert 覆盖 baseline）之前调用；
/// 扫描完再调 `stream_diff_baseline`。TEMP 表随连接关闭自动消失。
pub fn snapshot_old_to_temp(conn: &Connection) -> rusqlite::Result<usize> {
    conn.execute_batch(
        "DROP TABLE IF EXISTS _diff_old;
         CREATE TEMP TABLE _diff_old (
           path TEXT PRIMARY KEY, size INTEGER NOT NULL,
           mtime INTEGER NOT NULL, file_id INTEGER NOT NULL
         );
         INSERT INTO _diff_old(path,size,mtime,file_id)
           SELECT path,size,mtime,file_id FROM baseline;",
    )?;
    conn.query_row("SELECT COUNT(*) FROM _diff_old", [], |r| r.get::<_, i64>(0))
        .map(|n| n as usize)
}

/// 流式差异（**分块回调版**）：边归并边把变更交给调用方，不把全部变更攒在内存里。
///
/// ## 为什么需要这个版本
///
/// `stream_diff_baseline` 虽然读的时候是流式的，但它把结果**全部 push 进
/// 一个 `Vec<Change>`** 才返回。首次全量扫描时（baseline 为空），每个文件
/// 都是一条 Added —— 34 万条 `Change`（每条含 `String` 路径）一次性驻留，
/// 实测把峰值顶到 256 MB。
///
/// 这里改成每攒够 `chunk` 条就回调一次，调用方可以立即落库并清空缓冲，
/// 峰值与"总变更数"解耦。
///
/// `on_chunk` 收到的是 `&mut Vec<Change>`，允许调用方就地修改
/// （例如 `backfill_dir_key` 回填、`judge_changes` 打判定）。
pub fn stream_diff_chunked<F>(
    conn: &Connection,
    ts: i64,
    chunk: usize,
    make: impl Fn(crate::model::ChangeKind, i64, String, Option<String>, u64, Option<i64>, i64, i64) -> crate::model::Change,
    mut on_chunk: F,
) -> rusqlite::Result<usize>
where
    F: FnMut(&mut Vec<crate::model::Change>) -> rusqlite::Result<()>,
{
    use crate::model::ChangeKind;

    fn row_to(r: &rusqlite::Row<'_>) -> rusqlite::Result<SnapRow> {
        Ok((
            r.get::<_, String>(0)?,
            r.get::<_, i64>(1)? as u64,
            r.get::<_, i64>(2)?,
            r.get::<_, i64>(3)?,
        ))
    }

    let mut old_rows = conn.prepare("SELECT path,size,mtime,file_id FROM _diff_old ORDER BY path")?;
    let mut new_rows = conn.prepare("SELECT path,size,mtime,file_id FROM baseline ORDER BY path")?;
    let mut oi = old_rows.query_map([], row_to)?;
    let mut ni = new_rows.query_map([], row_to)?;

    let mut o = oi.next().transpose()?;
    let mut n = ni.next().transpose()?;
    let chunk = chunk.max(1);
    let mut buf: Vec<crate::model::Change> = Vec::with_capacity(chunk);
    let mut total = 0usize;

    let (added, modified, deleted) =
        (ChangeKind::Added, ChangeKind::Modified, ChangeKind::Deleted);

    // 攒够就吐一批。用宏避免在三处重复写同样的 6 行。
    macro_rules! flush_if_full {
        () => {
            if buf.len() >= chunk {
                total += buf.len();
                on_chunk(&mut buf)?;
                buf.clear();
            }
        };
    }

    while o.is_some() && n.is_some() {
        let (opath, osize, omtime, ofid) = o.as_ref().unwrap();
        let (npath, nsize, nmtime, nfid) = n.as_ref().unwrap();
        match opath.cmp(npath) {
            std::cmp::Ordering::Less => {
                buf.push(make(deleted, *ofid, opath.clone(), None, *osize, None, 0, ts));
                o = oi.next().transpose()?;
            }
            std::cmp::Ordering::Greater => {
                buf.push(make(added, *nfid, npath.clone(), None, *nsize, None, 0, ts));
                n = ni.next().transpose()?;
            }
            std::cmp::Ordering::Equal => {
                if osize != nsize || omtime != nmtime {
                    let delta = *nsize as i64 - *osize as i64;
                    buf.push(make(modified, *nfid, npath.clone(), None, *nsize, Some(delta), 0, ts));
                } else if ofid != nfid {
                    buf.push(make(modified, *nfid, npath.clone(), None, *nsize, Some(0), 0, ts));
                }
                o = oi.next().transpose()?;
                n = ni.next().transpose()?;
            }
        }
        flush_if_full!();
    }
    while let Some((p, s, _m, f)) = o {
        buf.push(make(deleted, f, p, None, s, None, 0, ts));
        o = oi.next().transpose()?;
        flush_if_full!();
    }
    while let Some((p, s, _m, f)) = n {
        buf.push(make(added, f, p, None, s, None, 0, ts));
        n = ni.next().transpose()?;
        flush_if_full!();
    }

    // 尾批
    if !buf.is_empty() {
        total += buf.len();
        on_chunk(&mut buf)?;
    }
    Ok(total)
}

/// 流式差异：两个 `ORDER BY path` 游标逐行归并，内存只保留当前行。
///
/// 返回与 `diff::diff_snapshots` 相同的语义（path 主键；size/mtime 变→Modified，
/// file_id 变→Modified；旧有新无→Deleted；新有旧无→Added）。
/// 返回的 Change 里 parent_id/dir_key 置 0，由调用方 `backfill_dir_key` 回填。
///
/// **注意**：这个版本会把全部变更累积进 `Vec` 才返回。首次全量扫描时
/// 峰值会很高，扫描主流程用的是 `stream_diff_chunked`（分块落库）。
/// 保留本函数是为了 diff 等价性测试与需要全量的场景。
pub fn stream_diff_baseline(
    conn: &Connection,
    ts: i64,
    make: impl Fn(crate::model::ChangeKind, i64, String, Option<String>, u64, Option<i64>, i64, i64) -> crate::model::Change,
) -> rusqlite::Result<Vec<crate::model::Change>> {
    use crate::model::ChangeKind;

    fn row_to(r: &rusqlite::Row<'_>) -> rusqlite::Result<SnapRow> {
        Ok((
            r.get::<_, String>(0)?,
            r.get::<_, i64>(1)? as u64,
            r.get::<_, i64>(2)?,
            r.get::<_, i64>(3)?,
        ))
    }

    let mut old_rows = conn.prepare("SELECT path,size,mtime,file_id FROM _diff_old ORDER BY path")?;
    let mut new_rows = conn.prepare("SELECT path,size,mtime,file_id FROM baseline ORDER BY path")?;
    let mut oi = old_rows.query_map([], row_to)?;
    let mut ni = new_rows.query_map([], row_to)?;

    let mut o = oi.next().transpose()?;
    let mut n = ni.next().transpose()?;
    let mut out = Vec::new();

    let (added, modified, deleted) =
        (ChangeKind::Added, ChangeKind::Modified, ChangeKind::Deleted);

    while o.is_some() && n.is_some() {
        let (opath, osize, omtime, ofid) = o.as_ref().unwrap();
        let (npath, nsize, nmtime, nfid) = n.as_ref().unwrap();
        match opath.cmp(npath) {
            std::cmp::Ordering::Less => {
                out.push(make(deleted, *ofid, opath.clone(), None, *osize, None, 0, ts));
                o = oi.next().transpose()?;
            }
            std::cmp::Ordering::Greater => {
                out.push(make(added, *nfid, npath.clone(), None, *nsize, None, 0, ts));
                n = ni.next().transpose()?;
            }
            std::cmp::Ordering::Equal => {
                if osize != nsize || omtime != nmtime {
                    let delta = *nsize as i64 - *osize as i64;
                    out.push(make(modified, *nfid, npath.clone(), None, *nsize, Some(delta), 0, ts));
                } else if ofid != nfid {
                    out.push(make(modified, *nfid, npath.clone(), None, *nsize, Some(0), 0, ts));
                }
                o = oi.next().transpose()?;
                n = ni.next().transpose()?;
            }
        }
    }
    while let Some((p, s, _m, f)) = o {
        out.push(make(deleted, f, p, None, s, None, 0, ts));
        o = oi.next().transpose()?;
    }
    while let Some((p, s, _m, f)) = n {
        out.push(make(added, f, p, None, s, None, 0, ts));
        n = ni.next().transpose()?;
    }
    Ok(out)
}

/// 把本轮没见到的标为 MISSING（不删行，墓碑保留 90 天）
/// **用 `last_seen` 判断，不再建 temp 表塞全量 id**：
/// 旧实现要先把 37 万个 id 灌进 `_seen` 临时表再做 `NOT IN` 子查询，
/// 不但慢（临时表本身就在磁盘上），还在内存里额外维护一份 id 列表。
/// 扫描时每条 entry 都会写 `last_seen = 本轮开始时间`，
/// 所以"本轮没见到"等价于 `last_seen < scan_started_ms`，一条 UPDATE 搞定。
///
/// `scan_started_ms` 必须是**本轮开始时间**（`unstable_cut`），
/// 不能是结束时间 —— 否则扫描期间才被访问的文件会被误判为缺失。
pub fn mark_missing(conn: &mut Connection, scan_started_ms: i64) -> rusqlite::Result<usize> {
    let n = conn.execute(
        "UPDATE baseline SET state=4
         WHERE state<>4 AND last_seen < ?1",
        [scan_started_ms],
    )?;
    Ok(n)
}

/// 取路径的父目录（纯字符串操作，不查库）
pub fn dir_path(path: &str) -> String {
    std::path::Path::new(path)
        .parent()
        .map(|x| x.to_string_lossy().to_string())
        .unwrap_or_else(|| path.to_string())
}

pub fn entry_type_str(is_dir: bool, path: &str) -> String {
    if is_dir {
        return "dir".into();
    }
    let ext = std::path::Path::new(path)
        .extension()
        .and_then(|e| e.to_str())
        .unwrap_or("")
        .to_lowercase();
    if ext.is_empty() {
        "file".into()
    } else {
        ext
    }
}

// ───────────────────────── changes ─────────────────────────

/// 批量写变更。
///
/// **接收 `&Connection` 而不是 `&mut Connection`**（2026-11-22 改）。
///
/// 原因：扫描主流程现在是"边流式归并、边落库"，而流式归并期间
/// `Connection` 已经被 `query_map` 的迭代器**不可变借用**了。
/// rusqlite 的 `conn.transaction()` 需要 `&mut self`，拿不到；
/// 但 `execute_batch` 只需要 `&self`，所以这里手写 BEGIN/COMMIT。
///
/// 语义与用 `transaction()` 完全一致：要么全成功、要么全回滚。
pub fn insert_changes_batch(conn: &Connection, cs: &[Change]) -> rusqlite::Result<()> {
    if cs.is_empty() {
        return Ok(());
    }
    conn.execute_batch("BEGIN")?;
    let r = (|| -> rusqlite::Result<()> {
        let mut st = conn.prepare_cached(
            "INSERT INTO changes (ts,kind,entry_type,file_id,old_path,new_path,size,dir_key,verdict,hash_ok,rule_id,source,prev_hash)
             VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13)",
        )?;
        // 目录不能靠 path 尾部的反斜杠判断（扫描出来的路径不带尾斜杠），
        // 必须回查 baseline.entry_type；删除的路径在墓碑里仍能查到。
        let mut et_stmt = conn.prepare_cached("SELECT entry_type FROM baseline WHERE path=?1")?;
        for c in cs {
            let et: i32 = et_stmt.query_row([&c.path], |r| r.get(0)).unwrap_or(0);
            st.execute(params![
                c.ts,
                c.kind.as_i32(),
                et,
                c.file_id,
                c.old_path,
                c.path,
                c.size as i64,
                c.dir_key,
                c.verdict,
                c.hash_ok.map(|b| if b { 1i32 } else { 0i32 }),
                c.rule_id,
                c.source,
                c.prev_hash,
            ])?;
        }
        Ok(())
    })();
    match r {
        Ok(()) => conn.execute_batch("COMMIT"),
        Err(e) => {
            let _ = conn.execute_batch("ROLLBACK");
            Err(e)
        }
    }
}

pub fn changes_count(conn: &Connection, filter: i32) -> i64 {
    let sql = if filter == 0 {
        "SELECT COUNT(*) FROM changes".to_string()
    } else {
        format!("SELECT COUNT(*) FROM changes WHERE kind={}", filter)
    };
    conn.query_row(&sql, [], |r| r.get(0)).unwrap_or(0)
}

/// 取一页变更（按 ts 倒序）
pub fn changes_page(
    conn: &Connection,
    offset: i32,
    limit: i32,
    filter: i32,
) -> rusqlite::Result<Vec<Change>> {
    let where_sql = if filter == 0 {
        String::new()
    } else {
        format!("WHERE kind={}", filter)
    };
    let sql = format!(
        "SELECT id,ts,kind,file_id,old_path,new_path,size,dir_key,verdict,hash_ok,rule_id,source
         FROM changes {} ORDER BY ts DESC LIMIT ?1 OFFSET ?2",
        where_sql
    );
    let mut st = conn.prepare(&sql)?;
    let rows = st.query_map(params![limit, offset], |r| {
        let size_i: i64 = r.get(6)?;
        Ok(Change {
            id: r.get(0)?,
            ts: r.get(1)?,
            kind: ChangeKind::from_i32(r.get(2)?),
            file_id: r.get(3)?,
            old_path: r.get(4)?,
            path: r.get(5)?,
            size: size_i.max(0) as u64,
            size_delta: None,
            dir_key: r.get(7)?,
            verdict: r.get(8)?,
            hash_ok: r.get::<_, Option<i32>>(9)?.map(|v| v != 0),
            rule_id: r.get(10)?,
            white_hit: false,
        prev_hash: None,
            source: r.get(11)?,
        })
    })?;
    rows.collect()
}

pub fn find_change(conn: &Connection, id: i64) -> Option<Change> {
    conn.query_row(
        "SELECT id,ts,kind,file_id,old_path,new_path,size,dir_key,verdict,hash_ok,rule_id,source
         FROM changes WHERE id=?1",
        [id],
        |r| {
            Ok(Change {
                id: r.get(0)?,
                ts: r.get(1)?,
                kind: ChangeKind::from_i32(r.get(2)?),
                file_id: r.get(3)?,
                old_path: r.get(4)?,
                path: r.get(5)?,
                size: r.get::<_, i64>(6)?.max(0) as u64,
                size_delta: None,
                dir_key: r.get(7)?,
                verdict: r.get(8)?,
                hash_ok: r.get::<_, Option<i32>>(9)?.map(|v| v != 0),
                rule_id: r.get(10)?,
                white_hit: false,
        prev_hash: None,
                source: r.get(11)?,
            })
        },
    )
    .optional()
    .ok()
    .flatten()
}

pub fn set_change_verdict(conn: &Connection, change_id: i64, verdict: &str) -> rusqlite::Result<()> {
    conn.execute("UPDATE changes SET verdict=?2 WHERE id=?1", params![change_id, verdict])?;
    Ok(())
}

// ───────────────────────── reviews ─────────────────────────

/// 待复核卡片：只取**需要人工判断**的变更（high / mid）。
///
/// 为什么不收 `low`：`rules::judge` 会把所有普通路径变更标成 `low`，
/// 一盘扫下来动辄上万条。全塞进待复核等于把"待复核"变成"全部变更"，
/// 用户永远清不完，这个页面就废了。`low` 在变更流页照常可见。
pub fn load_review_cards(conn: &Connection, limit: i32) -> rusqlite::Result<Vec<ReviewCard>> {
    load_review_cards_sorted(conn, limit, "risk")
}

/// 待复核卡片（带排序策略）。
///
/// `sort` 来自 `rule.sort_default`：
/// - `risk`（默认）：先按风险 high→mid，再按时间倒序 —— 高危的先看
/// - `time`：纯按时间倒序（最新变化优先）
///
/// `limit` 由调用方用 `rule.max_cards` 决定（本函数不做二次裁剪）。
pub fn load_review_cards_sorted(
    conn: &Connection,
    limit: i32,
    sort: &str,
) -> rusqlite::Result<Vec<ReviewCard>> {
    load_review_cards_q(conn, limit, sort, "", -1)
}

/// 单行 → `ReviewCard`。两个查询入口共用，避免映射逻辑写两遍。
fn card_from_row(r: &rusqlite::Row) -> rusqlite::Result<ReviewCard> {
    let id: i64 = r.get(0)?;
    let v: String = r.get(2)?;
    let path: String = r.get(3)?;
    let size: i64 = r.get(4)?;
    let source: String = r.get(5)?;
    let kind: i32 = r.get(6)?;
    Ok(ReviewCard {
        id: format!("r-{}", id),
        risk: match v.as_str() {
            "high" => Risk::High,
            "mid" => Risk::Mid,
            _ => Risk::Low,
        },
        title: title_for(&v, kind),
        ts: r.get(1)?,
        path: path.clone(),
        size: size.max(0) as u64,
        entry_type: entry_type_str(false, &path),
        source,
        signed: false,
        verdict: v,
    })
}

/// 待复核卡片（带排序策略 + 关键词 + 级别过滤）。
///
/// `level`：-1 = 高危 + 提醒（默认待复核队列）；0 = 只看高危；1 = 只看提醒；
/// 2 = 只看已忽略。
///
/// `query`：非空时在**数据库里**按路径过滤。
///
/// 【为什么过滤必须下推到 SQL】以前待复核页的搜索框只在前端过滤
/// `board.cards`（最多 `rule.max_cards` = 20 张），用户库里有 25,121 条
/// 待复核时，搜"chrome"只会在这 20 张里找出结果，命中率不到千分之一，
/// 表现为"搜索框形同虚设"。现在由 SQL 负责，搜的是全库。
pub fn load_review_cards_q(
    conn: &Connection,
    limit: i32,
    sort: &str,
    query: &str,
    level: i32,
) -> rusqlite::Result<Vec<ReviewCard>> {
    // 归档过的（source='archived'）不再进待复核；
    // 「已忽略」本身就是终态，不再套这条（ignored 的 source 就是它自己）。
    let order = if sort == "time" {
        "ts DESC"
    } else {
        "CASE verdict WHEN 'high' THEN 0 ELSE 1 END, ts DESC"
    };
    let (vfilt, drawn) = match level {
        0 => ("verdict='high'", " AND source<>'archived'"),
        1 => ("verdict='mid'", " AND source<>'archived'"),
        2 => ("verdict='ignored'", ""),
        _ => ("verdict IN ('high','mid')", " AND source<>'archived'"),
    };
    const COLS: &str = "SELECT id,ts,verdict,new_path,size,source,kind FROM changes";

    if query.is_empty() {
        let sql = format!("{COLS} WHERE {vfilt}{drawn} ORDER BY {order} LIMIT ?1");
        let mut st = conn.prepare(&sql)?;
        let rows = st.query_map([limit], card_from_row)?;
        return rows.collect();
    }

    // LIKE 的通配符要转义，否则用户搜 "100%" 会变成"以 100 开头"。
    // 反斜杠必须最先替换，否则会给后面插入的转义符再转一次。
    let esc = query
        .replace('\\', "\\\\")
        .replace('%', "\\%")
        .replace('_', "\\_");
    let like = format!("%{}%", esc);
    let sql = format!(
        "{COLS} WHERE {vfilt}{drawn} AND new_path LIKE ?2 ESCAPE '\\' ORDER BY {order} LIMIT ?1"
    );
    let mut st = conn.prepare(&sql)?;
    let rows = st.query_map(rusqlite::params![limit, like], card_from_row)?;
    rows.collect()
}

/// 待复核条数（按关键词 + 级别统计）。
///
/// 目前只用于测试与后续「共命中 N 条」文案；`#[allow(dead_code)]` 是因为
/// release 构建里暂时没有调用点，但语义上它是查询层的公共 API。
#[allow(dead_code)]
pub fn review_count_q(conn: &Connection, query: &str, level: i32) -> i64 {
    let (vfilt, drawn) = match level {
        0 => ("verdict='high'", " AND source<>'archived'"),
        1 => ("verdict='mid'", " AND source<>'archived'"),
        2 => ("verdict='ignored'", ""),
        _ => ("verdict IN ('high','mid')", " AND source<>'archived'"),
    };
    if query.is_empty() {
        return conn
            .query_row(
                &format!("SELECT COUNT(*) FROM changes WHERE {vfilt}{drawn}"),
                [],
                |r| r.get(0),
            )
            .unwrap_or(0);
    }
    let esc = query
        .replace('\\', "\\\\")
        .replace('%', "\\%")
        .replace('_', "\\_");
    let like = format!("%{}%", esc);
    conn.query_row(
        &format!("SELECT COUNT(*) FROM changes WHERE {vfilt}{drawn} AND new_path LIKE ?1 ESCAPE '\\'"),
        [like],
        |r| r.get(0),
    )
    .unwrap_or(0)
}

fn title_for(verdict: &str, kind: i32) -> String {
    let act = match ChangeKind::from_i32(kind) {
        ChangeKind::Added => "新增",
        ChangeKind::Modified => "修改",
        ChangeKind::Deleted => "删除",
        ChangeKind::Renamed => "改名",
    };
    match verdict {
        "high" => format!("系统目录出现未签名{}", act),
        "mid" => format!("非白名单路径发生{}", act),
        _ => format!("普通路径{}", act),
    }
}

/// 已归档：verdict ∈ {whitelist, suspicious} 且较旧
pub fn load_archive(conn: &Connection, limit: i32) -> rusqlite::Result<Vec<ArchiveRow>> {
    let mut st = conn.prepare(
        "SELECT verdict,new_path,ts FROM changes
         WHERE verdict IN ('whitelist','noise','ignored','confirmed') ORDER BY ts DESC LIMIT ?1",
    )?;
    let rows = st.query_map([limit], |r| {
        let v: String = r.get(0)?;
        Ok(ArchiveRow {
            dot: if v == "whitelist" { "cyan".into() } else { "line3".into() },
            text: r.get::<_, String>(1)?,
            verdict: v,
            ts: r.get(2)?,
        })
    })?;
    rows.collect()
}

pub fn load_folded(conn: &Connection, limit: i32) -> rusqlite::Result<Vec<ArchiveRow>> {
    let mut st = conn.prepare(
        "SELECT verdict,new_path,ts FROM changes
         WHERE verdict IN ('ignored') ORDER BY ts DESC LIMIT ?1",
    )?;
    let rows = st.query_map([limit], |r| {
        let v: String = r.get(0)?;
        Ok(ArchiveRow {
            dot: "blue".into(),
            text: r.get::<_, String>(1)?,
            verdict: v,
            ts: r.get(2)?,
        })
    })?;
    rows.collect()
}

pub fn review_counts(conn: &Connection) -> (i64, i64, i64) {
    let high = conn
        .query_row("SELECT COUNT(*) FROM changes WHERE verdict='high'", [], |r| r.get::<_, i64>(0))
        .unwrap_or(0);
    let mid = conn
        .query_row("SELECT COUNT(*) FROM changes WHERE verdict='mid'", [], |r| r.get::<_, i64>(0))
        .unwrap_or(0);
    let ign = conn
        .query_row("SELECT COUNT(*) FROM changes WHERE verdict='ignored'", [], |r| r.get::<_, i64>(0))
        .unwrap_or(0);
    (high, mid, ign)
}

/// 近 14 天每天的变更数（末位=今天）
/// 近 14 天每天的变更总数（用于报表折线）。
///
/// 近 14 天每天的变更总数（用于报表折线）。
///
/// ## 为什么保持"循环 14 次查询"而不是合并成一条 GROUP BY
///
/// 2026-11-24 实测过合并版本，**反而慢了 9 倍**（47 万行数据）：
///
/// | 实现 | 耗时 |
/// |---|---:|
/// | 14 条 `WHERE ts>=? AND ts<?` | **8.8 ms** |
/// | 1 条 `GROUP BY date(ts/1000,...)` | 78.9 ms |
///
/// 原因：`ix_changes_ts ON changes(ts DESC)` 让每条查询都是**索引范围扫描**
/// （只读那一小段），而 `GROUP BY date(...)` 无法利用任何索引，
/// 必须全表扫并对 47 万行逐行计算日期函数。
///
/// 教训：**"合并查询"不等于"更快"**。判断依据是能否用上索引，
/// 不是 SQL 语句的条数。以后要改这里，先跑 `EXPLAIN QUERY PLAN` 验证。
pub fn trend14(conn: &Connection) -> [i32; 14] {
    let v = trend_n(conn, 14);
    let mut out = [0i32; 14];
    for (i, n) in v.into_iter().enumerate().take(14) {
        out[i] = n;
    }
    out
}

/// 近 `days` 天每日变更总数（下标 0 = 最早，末尾 = 今天）。
///
/// 报表页支持 7 / 14 / 30 天切换，所以长度跟着 `days` 走；
/// 每格仍然是一次带 `ix_changes_ts` 的范围查询。
pub fn trend_n(conn: &Connection, days: u32) -> Vec<i32> {
    let n_days = days.clamp(1, 90) as i64;
    let mut out = vec![0i32; n_days as usize];
    let now_ms = chrono_now_ms();
    let day_ms: i64 = 86_400_000;
    for i in 0..n_days {
        let end = now_ms - (n_days - 1 - i) * day_ms;
        let start = end - day_ms;
        let n: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM changes WHERE ts>=?1 AND ts<?2",
                params![start, end],
                |r| r.get(0),
            )
            .unwrap_or(0);
        out[i as usize] = n as i32;
    }
    out
}

/// 近 `days` 天分类型趋势：`[新增, 修改, 删除]`，每条长度 = `days`。
pub fn kind_trend_n(conn: &Connection, days: u32) -> [Vec<i32>; 3] {
    let n_days = days.clamp(1, 90) as i64;
    let mut out = [
        vec![0i32; n_days as usize],
        vec![0i32; n_days as usize],
        vec![0i32; n_days as usize],
    ];
    let now_ms = chrono_now_ms();
    let day_ms: i64 = 86_400_000;
    let kinds = [1i64, 2, 3];
    for i in 0..n_days {
        let end = now_ms - (n_days - 1 - i) * day_ms;
        let start = end - day_ms;
        for (k, kind) in kinds.iter().enumerate() {
            let n: i64 = conn
                .query_row(
                    "SELECT COUNT(*) FROM changes WHERE ts>=?1 AND ts<?2 AND kind=?3",
                    params![start, end, kind],
                    |r| r.get(0),
                )
                .unwrap_or(0);
            out[k][i as usize] = n as i32;
        }
    }
    out
}

/// 上一周期（紧邻当前 `days` 天之前的那 `days` 天）的分类计数 `[新增,修改,删除,改名]`。
///
/// 报表 KPI 的「较上期 ±%」用；上一周期为 0 时前端显示「—」而不是除零。
pub fn kind_counts_prev(conn: &Connection, days: u32) -> [i64; 4] {
    let n_days = days.clamp(1, 90) as i64;
    let now_ms = chrono_now_ms();
    let day_ms: i64 = 86_400_000;
    let end = now_ms - n_days * day_ms;
    let start = end - n_days * day_ms;
    kind_counts_range(conn, start, end)
}

/// 指定时间窗内的分类计数 `[新增,修改,删除,改名]`。
fn kind_counts_range(conn: &Connection, start: i64, end: i64) -> [i64; 4] {
    let mut out = [0i64; 4];
    if let Ok(mut st) = conn.prepare(
        "SELECT kind, COUNT(*) FROM changes WHERE ts>=?1 AND ts<?2 GROUP BY kind",
    ) {
        if let Ok(rows) = st.query_map(params![start, end], |r| {
            Ok((r.get::<_, i64>(0)?, r.get::<_, i64>(1)?))
        }) {
            for (k, n) in rows.flatten() {
                let idx = match k {
                    1 => 0,
                    2 => 1,
                    3 => 2,
                    4 => 3,
                    _ => continue,
                };
                out[idx] = n;
            }
        }
    }
    out
}

/// 9 个时段序列（用于 sparkline）。按最近 9 个 1 小时窗口统计。
///
/// 同样保持循环查询 —— 理由见 `trend14` 上方的实测数据：
/// 每条都走 `ix_changes_ts` 索引范围扫描，比 GROUP BY 全表扫快得多。
pub fn series9(conn: &Connection, kind: i32) -> [i32; 9] {
    let mut out = [0i32; 9];
    let now_ms = chrono_now_ms();
    let slot: i64 = 3_600_000;
    for i in 0..9 {
        let end = now_ms - (8 - i as i64) * slot;
        let start = end - slot;
        let n: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM changes WHERE kind=?3 AND ts>=?1 AND ts<?2",
                params![start, end, kind],
                |r| r.get(0),
            )
            .unwrap_or(0);
        out[i] = n as i32;
    }
    out
}

// ───────────────────────── rules / watch ─────────────────────────

pub fn seed_rules(conn: &mut Connection) -> rusqlite::Result<()> {
    let n: i64 = conn.query_row("SELECT COUNT(*) FROM rules", [], |r| r.get(0))?;
    if n > 0 {
        return Ok(());
    }
    let tx = conn.transaction()?;
    let seeds: [(&str, &str); 8] = [
        ("C:\\Windows\\System32\\drivers\\*", "high"),
        ("C:\\Windows\\System32\\*", "mid"),
        ("C:\\Windows\\SysWOW64\\*", "mid"),
        ("C:\\Program Files\\*", "low"),
        ("C:\\Program Files (x86)\\*", "low"),
        ("C:\\Users\\*\\Downloads\\*", "mid"),
        ("C:\\Users\\*\\AppData\\Roaming\\*", "low"),
        ("C:\\Windows\\Temp\\*", "low"),
    ];
    {
        let mut st = tx.prepare(
            "INSERT INTO rules (layer,pattern,verdict,enabled,created_at) VALUES (1,?1,?2,1,?3)",
        )?;
        let now = chrono_now_ms();
        for (p, v) in seeds {
            st.execute(params![p, v, now])?;
        }
    }
    tx.commit()
}

pub fn rules_count(conn: &Connection) -> i64 {
    conn.query_row("SELECT COUNT(*) FROM rules WHERE enabled=1", [], |r| r.get(0))
        .unwrap_or(0)
}

extern "system" {
    fn GetSystemTimeAsFileTime(lpSystemTimeAsFileTime: *mut u64);
}

pub fn chrono_now_ms() -> i64 {
    // 用 FILETIME 转换，避免引 chrono
    let mut ft: u64 = 0;
    unsafe { GetSystemTimeAsFileTime(&mut ft) };
    const EPOCH_DIFF: u64 = 116_444_736_000_000_000;
    if ft < EPOCH_DIFF {
        0
    } else {
        ((ft - EPOCH_DIFF) / 10_000) as i64
    }
}

// ───────────────────────── watch_list ─────────────────────────

pub fn watch_add(conn: &Connection, target: &str, reason: &str) -> rusqlite::Result<()> {
    conn.execute(
        "INSERT INTO watch_list (kind,target,reason,created_at) VALUES (1,?1,?2,?3)",
        params![target, reason, chrono_now_ms()],
    )?;
    Ok(())
}

pub fn watch_remove(conn: &Connection, target: &str) -> rusqlite::Result<()> {
    conn.execute("DELETE FROM watch_list WHERE target=?1", [target])?;
    Ok(())
}

pub fn watch_count(conn: &Connection) -> i64 {
    conn.query_row("SELECT COUNT(*) FROM watch_list", [], |r| r.get(0))
        .unwrap_or(0)
}

// ───────────────────────── scan_log ─────────────────────────

pub fn scan_log_begin(conn: &Connection, root: &str) -> i64 {
    let now = chrono_now_ms();
    conn.execute(
        "INSERT INTO scan_log (started_at,root,ok) VALUES (?1,?2,0)",
        params![now, root],
    )
    .ok();
    conn.last_insert_rowid()
}

/// 记录一轮扫描结束。
///
/// `ok`       = 正常结束（不是被用户取消）
/// `complete` = **走完了整个目录树**（没被 `round_timeout` 掐断）
///
/// 两者必须分开：一轮被超时截断的扫描 `ok=1`（它正常落库、正常算 diff 了），
/// 但它只覆盖了一部分目录 —— 把这种情况当成"成功"，下一轮就会继续截断，
/// 基线永远集不齐。只有 `complete=1` 才代表"这一轮的基线是完整的"。
pub fn scan_log_end(
    conn: &Connection,
    id: i64,
    entries: u64,
    unstable: u64,
    skipped: u64,
    errors: u64,
    ok: bool,
    complete: bool,
) {
    let _ = conn.execute(
        "UPDATE scan_log SET finished_at=?2,entries=?3,unstable=?4,skipped=?5,errors=?6,ok=?7,complete=?8 WHERE id=?1",
        params![
            id,
            chrono_now_ms(),
            entries as i64,
            unstable as i64,
            skipped as i64,
            errors as i64,
            if ok { 1i32 } else { 0i32 },
            if complete { 1i32 } else { 0i32 }
        ],
    );
}

/// 上一轮扫描是否**完整走完**了整个目录树。
///
/// 用于决定本轮要不要豁免 `round_timeout_sec`：
/// - `false` = 上一轮被截断过（或从没扫过）→ 基线残缺，本轮必须跑完
/// - `true`  = 上一轮确实完整 → 本轮可以按超时保护
///
/// 从没扫过（没有任何 scan_log 行）时返回 `false`，即"该跑完一次"。
pub fn last_scan_was_complete(conn: &Connection) -> bool {
    conn.query_row(
        "SELECT complete FROM scan_log WHERE finished_at IS NOT NULL ORDER BY id DESC LIMIT 1",
        [],
        |r| r.get::<_, i64>(0),
    )
    .map(|v| v != 0)
    .unwrap_or(false)
}

pub fn last_scan_duration_ms(conn: &Connection) -> i64 {
    conn.query_row(
        "SELECT finished_at-started_at FROM scan_log WHERE finished_at IS NOT NULL ORDER BY id DESC LIMIT 1",
        [],
        |r| r.get::<_, i64>(0),
    )
    .unwrap_or(0)
}

pub fn last_scan_finished_at(conn: &Connection) -> i64 {
    conn.query_row(
        "SELECT finished_at FROM scan_log WHERE finished_at IS NOT NULL ORDER BY id DESC LIMIT 1",
        [],
        |r| r.get::<_, i64>(0),
    )
    .unwrap_or(0)
}

pub fn skipped_rounds(conn: &Connection) -> i64 {
    conn.query_row(
        "SELECT COUNT(*) FROM scan_log WHERE ok=0 AND finished_at IS NOT NULL",
        [],
        |r| r.get(0),
    )
    .unwrap_or(0)
}

// ───────────────────────── 过滤 / 搜索（变更流） ─────────────────────────

/// SQL 字面量转义（只用于由程序拼装的 WHERE，值来自 UI 受控输入）。
fn sql_quote(s: &str) -> String {
    format!("'{}'", s.replace('\'', "''"))
}

/// 拼 changes 的 WHERE：kind（0=全部）+ verdict（空=全部）+ 起始时间（0=不限）+ 关键词。
/// 白名单目标（`watch_list.target`）：支持 `*` 通配。
pub fn whitelist_patterns(conn: &Connection) -> Vec<String> {
    let mut out = Vec::new();
    if let Ok(mut st) = conn.prepare("SELECT target FROM watch_list WHERE target<>''") {
        if let Ok(rows) = st.query_map([], |r| r.get::<_, String>(0)) {
            out = rows.flatten().collect();
        }
    }
    out
}

/// 白名单目标 → SQL LIKE 模式：`*` 变 `%`，其余通配符与反斜杠转义，分隔符统一成 `\`。
///
/// 注意：这里用 `ESCAPE '\'`，所以路径里的 `\` 本身必须写成 `\\`，
/// 否则 `C:\Temp\*` 会被 SQLite 当成"转义 T / 转义 e"而匹配不到任何东西。
fn like_from_target(target: &str) -> String {
    let t = target.replace('/', "\\");
    let mut out = String::with_capacity(t.len() * 2 + 4);
    for ch in t.chars() {
        match ch {
            '*' => out.push('%'),
            '%' => out.push_str("\\%"),
            '_' => out.push_str("\\_"),
            '\\' => out.push_str("\\\\"),
            c => out.push(c),
        }
    }
    out
}

/// 拼 "不匹配任何白名单目标" 的子句（命中任一 `*` 通配即折叠）。
fn white_exclusion(white: &[String]) -> Option<String> {
    if white.is_empty() {
        return None;
    }
    let mut parts: Vec<String> = Vec::new();
    for t in white {
        let p = sql_quote(&like_from_target(t));
        parts.push(format!("new_path LIKE {} ESCAPE '\\'", p));
        parts.push(format!("COALESCE(old_path,'') LIKE {} ESCAPE '\\'", p));
    }
    Some(format!("NOT ({})", parts.join(" OR ")))
}

fn changes_where(
    kind: i32,
    verdict: &str,
    since_ts: i64,
    query: &str,
    white: &[String],
    hide_white: bool,
) -> String {
    let mut w: Vec<String> = Vec::new();
    if kind > 0 {
        w.push(format!("kind={}", kind));
    }
    if !verdict.is_empty() {
        w.push(format!("verdict={}", sql_quote(verdict)));
    }
    if since_ts > 0 {
        w.push(format!("ts>={}", since_ts));
    }
    if !query.is_empty() {
        // 关键词搜索：转义 LIKE 的通配符，避免用户输入 % / _ 变成通配
        let q = query
            .replace('\\', "\\\\")
            .replace('%', "\\%")
            .replace('_', "\\_");
        let pat = sql_quote(&format!("%{}%", q));
        w.push(format!(
            "(new_path LIKE {} ESCAPE '\\' OR COALESCE(old_path,'') LIKE {} ESCAPE '\\')",
            pat, pat
        ));
    }
    if hide_white {
        if let Some(ex) = white_exclusion(white) {
            w.push(ex);
        }
    }
    if w.is_empty() {
        String::new()
    } else {
        format!("WHERE {}", w.join(" AND "))
    }
}

/// 带 关键词 / 判定 / 时间范围 / 白名单折叠 的变更分页（搜索框与两个下拉框的数据源）。
pub fn changes_page_filtered(
    conn: &Connection,
    offset: i32,
    limit: i32,
    kind: i32,
    verdict: &str,
    since_ts: i64,
    query: &str,
    white: &[String],
    hide_white: bool,
) -> rusqlite::Result<Vec<Change>> {
    let w = changes_where(kind, verdict, since_ts, query, white, hide_white);
    let sql = format!(
        "SELECT id,ts,kind,file_id,old_path,new_path,size,dir_key,verdict,hash_ok,rule_id,source
         FROM changes {} ORDER BY ts DESC LIMIT ?1 OFFSET ?2",
        w
    );
    let mut st = conn.prepare(&sql)?;
    let rows = st.query_map(params![limit, offset], |r| {
        let size_i: i64 = r.get(6)?;
        Ok(Change {
            id: r.get(0)?,
            ts: r.get(1)?,
            kind: ChangeKind::from_i32(r.get(2)?),
            file_id: r.get(3)?,
            old_path: r.get(4)?,
            path: r.get(5)?,
            size: size_i.max(0) as u64,
            size_delta: None,
            dir_key: r.get(7)?,
            verdict: r.get(8)?,
            hash_ok: r.get::<_, Option<i32>>(9)?.map(|v| v != 0),
            rule_id: r.get(10)?,
            white_hit: false,
        prev_hash: None,
            source: r.get(11)?,
        })
    })?;
    let mut out: Vec<Change> = rows.flatten().collect();

    // 标记哪些行命中白名单（供 UI「逐条展开」用）。
    //
    // 只在**没做 SQL 折叠**时才有意义：`hide_white=1` 时白名单行已经被
    // WHERE 排除了，不会出现在结果里。用 `rules::wildcard_match` 判定，
    // 语义与 SQL 的 LIKE 过滤一致（同样支持 `*`、`/`↔`\`、大小写不敏感）。
    if !white.is_empty() {
        for c in out.iter_mut() {
            let hit_new = white.iter().any(|t| crate::rules::wildcard_match(t, &c.path));
            let hit_old = c
                .old_path
                .as_deref()
                .map(|p| white.iter().any(|t| crate::rules::wildcard_match(t, p)))
                .unwrap_or(false);
            c.white_hit = hit_new || hit_old;
        }
    }
    Ok(out)
}

pub fn changes_count_filtered(
    conn: &Connection,
    kind: i32,
    verdict: &str,
    since_ts: i64,
    query: &str,
    white: &[String],
    hide_white: bool,
) -> i64 {
    let w = changes_where(kind, verdict, since_ts, query, white, hide_white);
    conn.query_row(&format!("SELECT COUNT(*) FROM changes {}", w), [], |r| {
        r.get(0)
    })
    .unwrap_or(0)
}

// ───────────────────────── 列表页（名单 / 规则 / 归档） ─────────────────────────

/// 监控名单（白名单）分页。
pub fn watch_page(conn: &Connection, offset: i32, limit: i32) -> rusqlite::Result<Vec<ListRow>> {
    let mut st = conn.prepare(
        "SELECT id, COALESCE(target,''), COALESCE(reason,''), created_at
         FROM watch_list ORDER BY created_at DESC, id DESC LIMIT ?1 OFFSET ?2",
    )?;
    let rows = st.query_map(params![limit, offset], |r| {
        Ok(ListRow {
            id: r.get(0)?,
            a: r.get(1)?,
            b: r.get(2)?,
            c: r.get::<_, i64>(3)?.to_string(),
            enabled: -1,
        })
    })?;
    rows.collect()
}

pub fn watch_total(conn: &Connection) -> i64 {
    watch_count(conn)
}

pub fn delete_watch(conn: &Connection, id: i64) -> rusqlite::Result<usize> {
    conn.execute("DELETE FROM watch_list WHERE id=?1", [id])
}

/// 判定规则分页（按层级、id 排序，规则是 P1 无 UI 的短板）。
pub fn rule_page(conn: &Connection, offset: i32, limit: i32) -> rusqlite::Result<Vec<ListRow>> {
    let mut st = conn.prepare(
        "SELECT id, pattern, COALESCE(verdict,''), layer, enabled
         FROM rules ORDER BY layer ASC, id ASC LIMIT ?1 OFFSET ?2",
    )?;
    let rows = st.query_map(params![limit, offset], |r| {
        Ok(ListRow {
            id: r.get(0)?,
            a: r.get(1)?,
            b: r.get(2)?,
            c: r.get::<_, i64>(3)?.to_string(),
            enabled: r.get::<_, i64>(4)? as i32,
        })
    })?;
    rows.collect()
}

pub fn rule_total(conn: &Connection) -> i64 {
    conn.query_row("SELECT COUNT(*) FROM rules", [], |r| r.get(0))
        .unwrap_or(0)
}

/// 读 baseline 里某路径的内容 hash（基线校验算出来的那个）。
///
/// 与 `baseline_snapshot_hash` 的区别：这个可能为空（哈希策略没算到），
/// 但它在**首轮**就有值，而 snapshot_hash 要等到第一次存快照后才写。
/// 差异预览优先用 snapshot_hash，回退用它。
pub fn baseline_hash_value(conn: &Connection, path: &str) -> Option<String> {
    conn.query_row("SELECT hash FROM baseline WHERE path=?1", [path], |r| {
        r.get::<_, Option<String>>(0)
    })
    .ok()
    .flatten()
    .filter(|s| !s.is_empty())
}

/// 读某路径上一次存快照时的内容 hash（差异预览的"变更前"）。
pub fn baseline_snapshot_hash(conn: &Connection, path: &str) -> Option<String> {
    conn.query_row(
        "SELECT snapshot_hash FROM baseline WHERE path=?1",
        [path],
        |r| r.get::<_, Option<String>>(0),
    )
    .ok()
    .flatten()
    .filter(|s| !s.is_empty())
}

/// 写回 baseline 的 snapshot_hash（本轮已存快照）。
pub fn set_baseline_snapshot_hash(
    conn: &Connection,
    path: &str,
    hash: &str,
) -> rusqlite::Result<usize> {
    conn.execute(
        "UPDATE baseline SET snapshot_hash=?2 WHERE path=?1",
        rusqlite::params![path, hash],
    )
}

pub fn set_rule_enabled(conn: &Connection, id: i64, on: bool) -> rusqlite::Result<usize> {
    conn.execute(
        "UPDATE rules SET enabled=?2 WHERE id=?1",
        params![id, if on { 1 } else { 0 }],
    )
}

pub fn delete_rule(conn: &Connection, id: i64) -> rusqlite::Result<usize> {
    conn.execute("DELETE FROM rules WHERE id=?1", [id])
}

/// 新增一条判定规则。
///
/// `verdict` 必须是 high / mid / low 三者之一，由调用方保证（UI 只给这三个选项）。
/// `learned=0` 表示手工添加；`layer=0` 是用户层（比内置层优先级高）。
pub fn rule_add(conn: &Connection, pattern: &str, verdict: &str) -> rusqlite::Result<()> {
    conn.execute(
        "INSERT INTO rules (layer,pattern,exception,verdict,enabled,learned,created_at)
         VALUES (0,?1,NULL,?2,1,0,?3)",
        params![pattern, verdict, chrono_now_ms()],
    )?;
    Ok(())
}

/// 归档分页：白名单 / 噪声 / 已忽略的旧变更。
pub fn archive_page(conn: &Connection, offset: i32, limit: i32) -> rusqlite::Result<Vec<ListRow>> {
    let mut st = conn.prepare(
        "SELECT id, COALESCE(new_path,''), COALESCE(verdict,''), ts FROM changes
         WHERE verdict IN ('whitelist','noise','ignored','confirmed')
           AND source<>'dismissed'
         ORDER BY ts DESC LIMIT ?1 OFFSET ?2",
    )?;
    let rows = st.query_map(params![limit, offset], |r| {
        Ok(ListRow {
            id: r.get(0)?,
            a: r.get(1)?,
            b: r.get(2)?,
            c: r.get::<_, i64>(3)?.to_string(),
            enabled: -1,
        })
    })?;
    rows.collect()
}

/// 把一条归档记录"移除"（不是物理删除）。
///
/// ## 语义
///
/// 归档页展示的是 `verdict ∈ whitelist/noise/ignored` 的记录。
/// 用户点「移除」的意思是"我不想再看到它了"，但直接 DELETE 会丢掉审计线索
/// （这条变更确实发生过、确实被复核过）。
///
/// 所以改成 `source='dismissed'`：归档查询会排除它，记录仍留在库里，
/// 需要时用 SQL 能查回来。这也让"移除"变成可逆的（虽然 UI 暂时没做恢复入口）。
pub fn dismiss_archive(conn: &Connection, change_id: i64) -> rusqlite::Result<usize> {
    conn.execute(
        "UPDATE changes SET source='dismissed' WHERE id=?1 AND source<>'dismissed'",
        [change_id],
    )
}

pub fn archive_total(conn: &Connection) -> i64 {
    conn.query_row(
        "SELECT COUNT(*) FROM changes
         WHERE verdict IN ('whitelist','noise','ignored','confirmed') AND source<>'dismissed'",
        [],
        |r| r.get(0),
    )
    .unwrap_or(0)
}

// ───────────────────────── 扫描期批量哈希 / 报表 ─────────────────────────

/// 还没有哈希的文件（`hash.mode=full` 时按批补齐用）。
pub fn hash_missing(conn: &Connection, limit: i32) -> rusqlite::Result<Vec<(String, u64, i64)>> {
    let mut st = conn.prepare(
        "SELECT path, size, mtime FROM baseline
         WHERE (hash IS NULL OR hash='') AND entry_type=0 AND size>0
         ORDER BY path LIMIT ?1",
    )?;
    let rows = st.query_map([limit], |r| {
        let size_i: i64 = r.get(1)?;
        Ok((r.get::<_, String>(0)?, size_i.max(0) as u64, r.get(2)?))
    })?;
    rows.collect()
}

/// 取 baseline 里的 (size, mtime) —— 哈希三元组必须用**库里的值**，
/// 否则 std::fs::metadata 与扫描侧的计算差异会让 `hash_is_trusted` 永远为假。
pub fn baseline_meta(conn: &Connection, path: &str) -> Option<(u64, i64)> {
    conn.query_row("SELECT size, mtime FROM baseline WHERE path=?1", [path], |r| {
        let size_i: i64 = r.get(0)?;
        Ok((size_i.max(0) as u64, r.get(1)?))
    })
    .optional()
    .ok()
    .flatten()
}

/// 取一批"哈希已过期"的条目（`hash.keep_days`）。
///
/// 判据：哈希非空，但 `hash_mtime`（算哈希那一刻文件的 mtime）比
/// `now - keep_days` 还老 —— 说明这个哈希是很久以前算的，
/// 文件可能早已被替换而 (size, mtime) 恰好没变（罕见但可能，如被刻意回拨）。
///
/// 返回 `(path, size, mtime)`，与 `hash_missing` 同构，调用方可合并处理。
pub fn hash_expired(
    conn: &Connection,
    keep_days: i64,
    limit: i32,
) -> rusqlite::Result<Vec<(String, u64, i64)>> {
    if keep_days <= 0 {
        return Ok(Vec::new());
    }
    let cutoff = crate::repo::chrono_now_ms() - keep_days.saturating_mul(86_400_000);
    let mut st = conn.prepare(
        "SELECT path, size, mtime FROM baseline
         WHERE hash IS NOT NULL AND hash<>'' AND entry_type=0 AND size>0
           AND hash_mtime>0 AND hash_mtime < ?1
         ORDER BY path LIMIT ?2",
    )?;
    let rows = st.query_map(params![cutoff, limit], |r| {
        let size_i: i64 = r.get(1)?;
        Ok((r.get::<_, String>(0)?, size_i.max(0) as u64, r.get(2)?))
    })?;
    rows.collect()
}


/// 近 14 天**分类型**的每日变更数：[[新增], [修改], [删除]]（各 14 个点）。
///
/// 报表页的趋势图要画堆叠柱，只有总数不够。仍然按天循环查（每段都走
/// `ix_changes_ts` 范围扫），14×3 次小查询比一次 GROUP BY 全表扫快。
pub fn kind_trend14(conn: &Connection) -> [[i32; 14]; 3] {
    let mut out = [[0i32; 14]; 3];
    let now_ms = chrono_now_ms();
    let day_ms: i64 = 86_400_000;
    let kinds = [1i64, 2, 3]; // 1=新增 2=修改 3=删除（4=改名，报表里单列）
    for i in 0..14 {
        let end = now_ms - (13 - i as i64) * day_ms;
        let start = end - day_ms;
        for (k, kind) in kinds.iter().enumerate() {
            let n: i64 = conn
                .query_row(
                    "SELECT COUNT(*) FROM changes WHERE ts>=?1 AND ts<?2 AND kind=?3",
                    params![start, end, kind],
                    |r| r.get(0),
                )
                .unwrap_or(0);
            out[k][i] = n as i32;
        }
    }
    out
}

/// 热点统计结果类型别名（避免 clippy::type_complexity）
pub type HotspotList = Vec<(String, i64)>;

/// 报表用热点统计：返回 (扩展名 Top5, 目录 Top5)，均为 (名称, 变更数) 降序。
///
/// 一次查询最近 N 天的路径（上限 2 万行，避免超大库把报表拖慢），
/// 在 Rust 里做两次聚合：
///   · 扩展名：取最后一个 '.' 之后、长度 ≤ 6 的字母数字，转小写；否则记"(无扩展名)"
///   · 目录  ：取路径前 4 段（如 `C:\Users\张三\AppData\Local`），再长的截断
pub fn hotspots(conn: &Connection, since_ts: i64, limit_rows: i64) -> (HotspotList, HotspotList) {
    use std::collections::HashMap;

    let mut ext: HashMap<String, i64> = HashMap::new();
    let mut dir: HashMap<String, i64> = HashMap::new();

    if let Ok(mut st) = conn.prepare(
        "SELECT new_path FROM changes WHERE ts>=?1 ORDER BY ts DESC LIMIT ?2",
    ) {
        if let Ok(rows) = st.query_map(params![since_ts, limit_rows], |r| r.get::<_, String>(0)) {
            for path in rows.flatten() {
                // 扩展名
                let name = path.rsplit(['\\', '/']).next().unwrap_or("");
                let e = match name.rfind('.') {
                    Some(pos) if pos + 1 < name.len() && name.len() - pos - 1 <= 6 => {
                        let s = &name[pos + 1..];
                        if s.chars().all(|c| c.is_ascii_alphanumeric()) {
                            s.to_ascii_lowercase()
                        } else {
                            "(无扩展名)".to_string()
                        }
                    }
                    _ => "(无扩展名)".to_string(),
                };
                *ext.entry(e).or_insert(0) += 1;

                // 目录前缀（前 3 段）
                let mut parts: Vec<&str> = Vec::new();
                for seg in path.split(['\\', '/']) {
                    if seg.is_empty() {
                        continue;
                    }
                    parts.push(seg);
                    if parts.len() == 4 {
                        break;
                    }
                }
                let d = if parts.is_empty() {
                    "(未知)".to_string()
                } else {
                    parts.join("\\")
                };
                *dir.entry(d).or_insert(0) += 1;
            }
        }
    }

    let mut e: Vec<(String, i64)> = ext.into_iter().collect();
    e.sort_by(|a, b| b.1.cmp(&a.1).then(a.0.cmp(&b.0)));
    e.truncate(5);

    let mut d: Vec<(String, i64)> = dir.into_iter().collect();
    d.sort_by(|a, b| b.1.cmp(&a.1).then(a.0.cmp(&b.0)));
    d.truncate(5);

    (e, d)
}
/// 近 N 天各类变更计数：[新增, 修改, 删除, 改名]
pub fn kind_counts(conn: &Connection, since_ts: i64) -> [i64; 4] {
    let mut out = [0i64; 4];
    if let Ok(mut st) = conn.prepare("SELECT kind, COUNT(*) FROM changes WHERE ts>=?1 GROUP BY kind") {
        if let Ok(rows) = st.query_map([since_ts], |r| {
            Ok((r.get::<_, i64>(0)?, r.get::<_, i64>(1)?))
        }) {
            for (k, n) in rows.flatten() {
                let idx = match k {
                    1 => 0,
                    2 => 1,
                    3 => 2,
                    4 => 3,
                    _ => continue,
                };
                out[idx] = n;
            }
        }
    }
    out
}

/// 判定分布：[(verdict, count)]
pub fn verdict_counts(conn: &Connection) -> Vec<(String, i64)> {
    let mut out = Vec::new();
    if let Ok(mut st) = conn.prepare(
        "SELECT COALESCE(verdict,''), COUNT(*) FROM changes GROUP BY verdict ORDER BY 2 DESC",
    ) {
        if let Ok(rows) = st.query_map([], |r| {
            Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?))
        }) {
            out = rows.flatten().collect();
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mem() -> Connection {
        let c = Connection::open_in_memory().unwrap();
        c.execute_batch(
            "CREATE TABLE baseline(path TEXT PRIMARY KEY, file_id INTEGER, entry_type INTEGER,
                                   hash TEXT, snapshot_hash TEXT);
             CREATE TABLE changes(
               id INTEGER PRIMARY KEY AUTOINCREMENT,
               ts INTEGER NOT NULL, kind INTEGER NOT NULL,
               entry_type INTEGER NOT NULL DEFAULT 0,
               file_id INTEGER NOT NULL, old_path TEXT, new_path TEXT NOT NULL,
               size INTEGER NOT NULL DEFAULT 0, dir_key INTEGER NOT NULL DEFAULT 0,
               verdict TEXT NOT NULL DEFAULT '', hash_ok INTEGER, rule_id INTEGER,
               source TEXT NOT NULL DEFAULT '', prev_hash TEXT);",
        )
        .unwrap();
        c
    }

    fn ch(path: &str) -> Change {
        Change {
            id: 0,
            ts: 1,
            kind: ChangeKind::Modified,
            file_id: 0,
            path: path.to_string(),
            old_path: None,
            size: 0,
            size_delta: None,
            dir_key: 0,
            verdict: String::new(),
            hash_ok: None,
            rule_id: None,
            white_hit: false,
        prev_hash: None,
            source: "test".into(),
        }
    }

    /// changes.entry_type 必须来自 baseline，不能看 path 有没有尾部反斜杠
    /// （扫描出来的目录路径不带 `\`，旧实现会把目录全记成文件）。
    #[test]
    fn changes_entry_type_comes_from_baseline() {        let mut c = mem();
        c.execute(
            "INSERT INTO baseline(path,file_id,entry_type) VALUES('C:\\dir', 1, 1)",
            [],
        )
        .unwrap();
        c.execute(
            "INSERT INTO baseline(path,file_id,entry_type) VALUES('C:\\dir\\a.txt', 2, 0)",
            [],
        )
        .unwrap();

        insert_changes_batch(&mut c, &[ch("C:\\dir"), ch("C:\\dir\\a.txt")]).unwrap();

        let rows: Vec<(i32, String)> = c
            .prepare("SELECT entry_type, new_path FROM changes ORDER BY id")
            .unwrap()
            .query_map([], |r| Ok((r.get(0)?, r.get(1)?)))
            .unwrap()
            .map(|x| x.unwrap())
            .collect();
        assert_eq!(rows[0].0, 1, "目录应为 entry_type=1");
        assert_eq!(rows[1].0, 0, "文件应为 entry_type=0");
    }

    /// 搜索 / 判定 / 时间 / 类型 四类过滤必须同时生效（顶栏搜索框 + 两个下拉的数据源）。
    #[test]
    fn changes_filter_combines_query_verdict_kind_time() {
        let mut c = mem();
        let mut rows = Vec::new();
        for (i, (path, verdict, kind, ts)) in [
            ("C:\\a\\report.docx", "high", 1, 1000i64),
            ("C:\\a\\notes.txt", "low", 2, 2000),
            ("C:\\b\\report.xlsx", "mid", 1, 3000),
        ]
        .iter()
        .enumerate()
        {
            let mut ch = ch(path);
            ch.ts = *ts;
            ch.verdict = verdict.to_string();
            ch.kind = ChangeKind::from_i32(*kind);
            rows.push(ch);
            let _ = i;
        }
        insert_changes_batch(&mut c, &rows).unwrap();

        // 纯关键词：两条 report
        assert_eq!(changes_count_filtered(&c, 0, "", 0, "report", &[], false), 2);
        // 关键词 + 判定 high：只剩一条
        assert_eq!(changes_count_filtered(&c, 0, "high", 0, "report", &[], false), 1);
        // 关键词 + 时间（>=3000）：
        assert_eq!(changes_count_filtered(&c, 0, "", 3000, "report", &[], false), 1);
        // 关键词 + 类型（kind=2 修改）：
        assert_eq!(changes_count_filtered(&c, 2, "", 0, "notes", &[], false), 1);
        // LIKE 通配符必须被转义：`%` 不能当成"匹配所有"
        assert_eq!(changes_count_filtered(&c, 0, "", 0, "%", &[], false), 0);
        // 正常无过滤 = 全部
        assert_eq!(changes_count_filtered(&c, 0, "", 0, "", &[], false), 3);
        // 白名单折叠：`C:\a\*` 通配把两条 C:\a 的行折叠掉，只剩 C:\b 那条
        let white = vec!["C:\\a\\*".to_string()];
        assert_eq!(changes_count_filtered(&c, 0, "", 0, "", &white, false), 3);
        assert_eq!(changes_count_filtered(&c, 0, "", 0, "", &white, true), 1);
        // 白名单里的 `/` 与 `\` 等价
        let white2 = vec!["C:/b/*".to_string()];
        assert_eq!(changes_count_filtered(&c, 0, "", 0, "", &white2, true), 2);
        // 分页取回的行数与内容
        let page = changes_page_filtered(&c, 0, 10, 0, "", 0, "report", &[], false).unwrap();
        assert_eq!(page.len(), 2);
    }

    /// 规则开关（列表页的启用/停用按钮）必须真写库。
    #[test]
    fn rule_toggle_persists() {
        let c = mem();
        c.execute_batch(
            "CREATE TABLE rules(
               id INTEGER PRIMARY KEY AUTOINCREMENT, layer INTEGER NOT NULL DEFAULT 0,
               pattern TEXT NOT NULL, exception TEXT, verdict TEXT NOT NULL DEFAULT '',
               hash_force INTEGER NOT NULL DEFAULT 0, scan_sec INTEGER NOT NULL DEFAULT 0,
               enabled INTEGER NOT NULL DEFAULT 1, learned INTEGER NOT NULL DEFAULT 0,
               created_at INTEGER NOT NULL DEFAULT 0);
             INSERT INTO rules(pattern,verdict) VALUES('C:\\Windows\\System32\\*','mid');",
        )
        .unwrap();
        let id = rule_page(&c, 0, 10).unwrap()[0].id;
        set_rule_enabled(&c, id, false).unwrap();
        assert_eq!(rule_page(&c, 0, 10).unwrap()[0].enabled, 0);
        set_rule_enabled(&c, id, true).unwrap();
        assert_eq!(rule_page(&c, 0, 10).unwrap()[0].enabled, 1);
        assert_eq!(rule_total(&c), 1);
        delete_rule(&c, id).unwrap();
        assert_eq!(rule_total(&c), 0);
    }

    /// 待复核看板：关键词与级别过滤必须下推到 SQL。
    ///
    /// 这是"搜索框只在前端过滤 20 张卡"那个 bug 的回归测试：库里放 8 条、
    /// `rule.max_cards` 只取 2 条时，按关键词搜索仍应能命中第 7 条。
    #[test]
    fn review_query_filters_in_sql() {
        let mut c = mem();
        let rows: Vec<Change> = [
            ("C:\\Windows\\a.dll", "high"),
            ("C:\\Windows\\b.dll", "high"),
            ("C:\\Users\\me\\chrome.exe", "mid"),
            ("C:\\Users\\me\\notes.txt", "mid"),
            ("C:\\Users\\me\\chrome_cache.dat", "ignored"),
            ("C:\\Program Files\\chrome\\app.dll", "high"),
            ("C:\\Windows\\System32\\chrome.dll", "mid"),
            ("C:\\Temp\\x.log", "low"),
        ]
        .iter()
        .map(|(p, v)| {
            let mut ch = ch(p);
            ch.verdict = v.to_string();
            ch
        })
        .collect();
        insert_changes_batch(&mut c, &rows).unwrap();

        // 无过滤：只取 2 条（limit 生效）
        let all = load_review_cards_q(&c, 2, "risk", "", -1).unwrap();
        assert_eq!(all.len(), 2);
        // 高危优先：limit=2 时两条都该是 high
        assert!(all.iter().all(|c| c.verdict == "high"));

        // 关键词搜索：全库命中 3 条 chrome（1 条 ignored 不在待复核队列里）
        let hit = load_review_cards_q(&c, 20, "risk", "chrome", -1).unwrap();
        assert_eq!(hit.len(), 3, "关键词必须搜全库，而不是只搜已加载的 20 张卡");
        assert!(hit.iter().all(|c| c.path.to_lowercase().contains("chrome")));

        // 级别过滤：高危 + 关键词 = 1 条（`Program Files\chrome\app.dll`）
        let high = load_review_cards_q(&c, 20, "risk", "chrome", 0).unwrap();
        assert_eq!(high.len(), 1);
        // 已忽略 + 关键词 = 1 条（且 ignored 不套 source<>'archived'）
        let ign = load_review_cards_q(&c, 20, "risk", "chrome", 2).unwrap();
        assert_eq!(ign.len(), 1);
        assert_eq!(ign[0].verdict, "ignored");

        // 计数与查询结果一致
        assert_eq!(review_count_q(&c, "chrome", -1), 3);
        assert_eq!(review_count_q(&c, "chrome", 0), 1);
        assert_eq!(review_count_q(&c, "", -1), 6); // high×3 + mid×3（不含 low / ignored）
        // LIKE 通配符必须转义：搜 `%` 不能返回全部
        assert_eq!(load_review_cards_q(&c, 20, "risk", "%", -1).unwrap().len(), 0);
        assert_eq!(load_review_cards_q(&c, 20, "risk", "_", -1).unwrap().len(), 0);
    }
    /// 分类型趋势：14 天 × 3 类，且今天这一格必须落在最后一列。
    ///
    /// 这个函数是报表堆叠柱的唯一数据源，之前没有任何单测 —— 一旦查询里
    /// 的时间窗写反（`(13 - i)` 写成 `i`），柱子会整体镜像，界面上看不出错，
    /// 但"今天"会显示成 14 天前。
    #[test]
    fn kind_trend14_buckets_by_day_and_kind() {
        let c = mem();
        let now = chrono_now_ms();
        let day = 86_400_000i64;
        // 今天：新增 2 条、修改 1 条；3 天前：删除 1 条；20 天前：不该进窗口
        let ins = |ts: i64, kind: i64, path: &str| {
            c.execute(
                "INSERT INTO changes(ts,kind,file_id,new_path) VALUES(?1,?2,0,?3)",
                params![ts, kind, path],
            )
            .unwrap();
        };
        ins(now - 1_000, 1, "a.txt");
        ins(now - 2_000, 1, "b.txt");
        ins(now - 3_000, 2, "c.txt");
        ins(now - 3 * day - day / 2, 3, "d.txt");  // 3.5 天前，避开桶边界
        ins(now - 20 * day, 1, "old.txt");

        let t = kind_trend14(&c);
        assert_eq!(t[0][13], 2, "今天应有 2 条新增");
        assert_eq!(t[0][10], 0, "3 天前没有新增");
        assert_eq!(t[1][13], 1, "今天应有 1 条修改");
        // 桶 i 覆盖 [now-(14-i)day, now-(13-i)day)：3.5 天前落在 i=10
        assert_eq!(t[2][10], 1, "3.5 天前应有 1 条删除");
        // 20 天前那条不能进任何一格
        let total: i32 = t.iter().flat_map(|r| r.iter()).sum();
        assert_eq!(total, 4, "窗口外的不计入，共 4 条");
    }

    /// 热点聚合：扩展名归一化（大小写 / 无扩展名）+ 目录按前 4 段截断。
    #[test]
    fn hotspots_normalizes_ext_and_truncates_dir() {
        let c = mem();
        let now = chrono_now_ms();
        let ins = |path: &str| {
            c.execute(
                "INSERT INTO changes(ts,kind,file_id,new_path) VALUES(?1,1,0,?2)",
                params![now - 1_000, path],
            )
            .unwrap();
        };
        ins(r"C:\Users\A\Desktop\a.TXT");
        ins(r"C:\Users\A\Desktop\b.txt");
        ins(r"C:\Users\A\Desktop\noext");
        ins(r"C:\Users\A\Docs\deep\x.PNG");

        let (exts, dirs) = hotspots(&c, now - 86_400_000, 1000);
        // txt 两票、png 一票、无扩展名一票，且大小写已归一
        assert_eq!(exts[0], ("txt".to_string(), 2));
        assert!(exts.iter().any(|(k, v)| k == "png" && *v == 1));
        assert!(exts.iter().any(|(k, _)| k == "(无扩展名)"));
        // 目录按前 4 段：Desktop 下有 3 个文件，应排第一
        assert_eq!(dirs[0], (r"C:\Users\A\Desktop".to_string(), 3));
        // 只保留前 4 段，第 5 段（deep）被丢掉
        assert!(dirs.iter().any(|(k, _)| k == r"C:\Users\A\Docs"));
        // 截断到 4 段，不能把整个路径当目录名
        assert!(!dirs.iter().any(|(k, _)| k.contains("a.TXT")));
    }
}
