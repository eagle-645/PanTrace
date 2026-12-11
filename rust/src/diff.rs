//! 差异计算（双指针归并，O(n)）
//!
//! **比对键是 `path`，不是 `file_id`**。
//!
//! 原因：`C:\Program Files (x86)` 是 `C:\Program Files` 的目录联接，
//! 两者指向同一份物理文件，FileId 完全相同（实测 `iexplore.exe.mui`
//! 在两边都是 `0x1000000008ca8`）。用 file_id 归并会把两条不同路径
//! 错配到一起，产出上千条假 rename。
//!
//! 前提：两侧都必须**按 path 升序**，否则双指针会静默失效。

use crate::model::{Change, ChangeKind};

/// 快照一行：(path, size, mtime, file_id)，**必须按 path 升序**
pub type Snapshot = Vec<(String, u64, i64, i64)>;

/// 计算差异（两份 Snapshot 直接比，不中转 `Vec<Entry>`）。
///
/// **为什么要这个版本**：旧实现是
/// `diff(&old, &entries_from_snapshot(&now), ts)`，
/// `entries_from_snapshot` 会把 375k 条快照再复制成一份 `Vec<Entry>`（约 119 MB）。
/// 加上 `old` 和 `now`，diff 阶段同时持有 **三份全量快照 ≈ 357 MB**，
/// 直接顶穿 Job Object 的 400 MB 硬上限，Rust 分配失败 → `abort()`
/// → Windows 报 `0xC0000409 / FAST_FAIL_FATAL_APP_EXIT`（扫描完就闪退）。
///
/// 这里两侧都按引用读，`path` 只在真正产生变更时才 `clone`。
/// 正常一轮只有几十到几千条变更，内存占用从 357 MB 降到 ~238 MB（两份快照）。
///
/// `parent_id` 用 0：`Snapshot` 不含父 id，`collapse_dir_moves` 依赖的 `dir_key`
/// 由调用方按路径回填（`backfill_dir_key`）。之前传 `Entry.parent_id` 也是 0
/// （`entries_from_snapshot` 里写死 `parent_id: 0`），行为一致。
pub fn diff_snapshots(old: &Snapshot, now: &Snapshot, ts: i64) -> Vec<Change> {
    let mut out = Vec::new();
    let mut i = 0usize;
    let mut j = 0usize;

    while i < old.len() && j < now.len() {
        let (opath, osize, omtime, ofid) = &old[i];
        let (npath, nsize, nmtime, nfid) = &now[j];
        // 排序键是 path，双侧同一位置只可能相等/大于/小于
        match opath.cmp(npath) {
            std::cmp::Ordering::Less => {
                // 旧有新无 → 删除
                out.push(make_change(
                    ChangeKind::Deleted,
                    *ofid,
                    opath.clone(),
                    None,
                    *osize,
                    None,
                    0,
                    ts,
                ));
                i += 1;
            }
            std::cmp::Ordering::Greater => {
                // 新有旧无 → 新增
                out.push(make_change(
                    ChangeKind::Added,
                    *nfid,
                    npath.clone(),
                    None,
                    *nsize,
                    None,
                    0,
                    ts,
                ));
                j += 1;
            }
            std::cmp::Ordering::Equal => {
                // 同一路径：比大小 / 修改时间 / FileId
                if osize != nsize || omtime != nmtime {
                    let delta = *nsize as i64 - *osize as i64;
                    out.push(make_change(
                        ChangeKind::Modified,
                        *nfid,
                        npath.clone(),
                        None,
                        *nsize,
                        Some(delta),
                        0,
                        ts,
                    ));
                } else if ofid != nfid {
                    // 路径没变、大小没变，但 FileId 变了：
                    // 说明这个路径下的文件被删掉重建过（NTFS 换了 inode）。
                    // 这是真实变更，按"修改"上报，不要当 noise 丢掉。
                    out.push(make_change(
                        ChangeKind::Modified,
                        *nfid,
                        npath.clone(),
                        None,
                        *nsize,
                        Some(0),
                        0,
                        ts,
                    ));
                }
                i += 1;
                j += 1;
            }
        }
    }

    while i < old.len() {
        let (opath, osize, _omtime, ofid) = &old[i];
        out.push(make_change(
            ChangeKind::Deleted,
            *ofid,
            opath.clone(),
            None,
            *osize,
            None,
            0,
            ts,
        ));
        i += 1;
    }
    while j < now.len() {
        let (npath, nsize, _nmtime, nfid) = &now[j];
        out.push(make_change(
            ChangeKind::Added,
            *nfid,
            npath.clone(),
            None,
            *nsize,
            None,
            0,
            ts,
        ));
        j += 1;
    }
    out
}

#[allow(clippy::too_many_arguments)]
pub fn make_change(
    kind: ChangeKind,
    file_id: i64,
    path: String,
    old_path: Option<String>,
    size: u64,
    size_delta: Option<i64>,
    dir_key: i64,
    ts: i64,
) -> Change {
    Change {
        id: 0,
        ts,
        kind,
        file_id,
        path,
        old_path,
        size,
        size_delta,
        dir_key,
        verdict: String::new(),
        hash_ok: None,
        rule_id: None,
        white_hit: false,
        prev_hash: None,
        source: "扫描比对".into(),
    }
}

/// 按路径回填 `dir_key`（父目录路径的哈希）。
///
/// `collapse_dir_moves` 要判断"同一个父目录下大量子项同时增删"，
/// 没有真实 parent_id 时用父目录路径的稳定哈希代替，效果等价。
pub fn backfill_dir_key(changes: &mut [Change]) {
    use std::collections::hash_map::DefaultHasher;
    use std::hash::{Hash, Hasher};
    for c in changes.iter_mut() {
        let dir = match c.path.rfind(['\\', '/']) {
            Some(p) => &c.path[..p],
            None => "",
        };
        let mut h = DefaultHasher::new();
        dir.hash(&mut h);
        c.dir_key = h.finish() as i64;
    }
}

/// 整目录移动折叠：一批同名文件从某个目录整批搬到另一个目录时，
/// 折叠成一条「整目录移动」，避免 3000 条噪音淹没真正值得看的变化。
///
/// **配对依据是"文件名集合签名"，不是父目录 id。**
/// 旧实现按 `dir_key` 配对，但"搬家"的定义就是源目录 ≠ 目标目录，
/// 两个 key 必然不同，所以它**永远配不上**，一段都没折叠过。
///
/// 约束（缺一不可）：
/// 1. 删除集与新增集**文件名集合完全相同**（同数量 + 同名字）；
/// 2. 至少 2 个文件（单个文件挪位置直接报 rename 更直观）；
/// 3. 源目录 ≠ 目标目录（同目录删了又加同名 = 覆盖写，不是移动）；
/// 4. 每个父目录至少要贡献 2 条，且占全部变更的一定比例 —— 否则
///    两批互不相关的"各删 1 个、各加 1 个"会因文件名恰好相同被误配。
///
/// 返回 (折叠后的变更, 被折叠掉的条数)
pub fn collapse_dir_moves(changes: Vec<Change>, threshold: f64) -> (Vec<Change>, usize) {
    use std::collections::HashMap;

    fn file_name(p: &str) -> &str {
        match p.rfind(['\\', '/']) {
            Some(i) => &p[i + 1..],
            None => p,
        }
    }
    fn parent_dir(p: &str) -> &str {
        match p.rfind(['\\', '/']) {
            Some(i) => &p[..i],
            None => "",
        }
    }

    // 父目录 → 该目录下删除/新增的索引
    let mut del_by_dir: HashMap<&str, Vec<usize>> = HashMap::new();
    let mut add_by_dir: HashMap<&str, Vec<usize>> = HashMap::new();
    for (idx, c) in changes.iter().enumerate() {
        match c.kind {
            ChangeKind::Deleted => del_by_dir
                .entry(parent_dir(&c.path))
                .or_default()
                .push(idx),
            ChangeKind::Added => add_by_dir
                .entry(parent_dir(&c.path))
                .or_default()
                .push(idx),
            _ => {}
        }
    }

    // 签名（排序后的文件名拼接）→ 该组的删除目录 / 新增目录
    let sig_of = |changes: &[Change], idxs: &[usize]| -> String {
        let mut names: Vec<&str> = idxs.iter().map(|&i| file_name(&changes[i].path)).collect();
        names.sort_unstable();
        names.join("\u{1}")
    };

    let mut del_by_sig: HashMap<String, Vec<&str>> = HashMap::new();
    for (dir, idxs) in del_by_dir.iter() {
        if idxs.len() >= 2 {
            del_by_sig
                .entry(sig_of(&changes, idxs))
                .or_default()
                .push(dir);
        }
    }

    let mut drop_set = std::collections::HashSet::new();
    let mut extra: Vec<Change> = Vec::new();
    let total = changes.len().max(1);

    for (adir, aidxs) in add_by_dir.iter() {
        if aidxs.len() < 2 {
            continue;
        }
        let sig = sig_of(&changes, aidxs);
        let Some(ddirs) = del_by_sig.get(&sig) else { continue };
        for &ddir in ddirs {
            if ddir == *adir {
                continue; // 同目录 = 覆盖写，不是移动
            }
            let Some(didxs) = del_by_dir.get(ddir) else { continue };
            if didxs.len() != aidxs.len() {
                continue;
            }
            // 占比门槛：这批变更必须在整轮里占一定分量
            let ratio = (didxs.len() + aidxs.len()) as f64 / total as f64;
            if ratio <= threshold {
                continue;
            }

            for &d in didxs {
                drop_set.insert(d);
            }
            for &a in aidxs {
                drop_set.insert(a);
            }
            let mut c = changes[didxs[0]].clone();
            c.kind = ChangeKind::Renamed;
            c.old_path = Some(format!("{}（整目录）", ddir));
            c.path = format!("{}（整目录）", adir);
            c.size = didxs.len() as u64;
            extra.push(c);
            break; // 一个新增目录只配一个源目录
        }
    }

    let kept: Vec<Change> = changes
        .into_iter()
        .enumerate()
        .filter(|(i, _)| !drop_set.contains(i))
        .map(|(_, c)| c)
        .collect();
    let collapsed = drop_set.len();
    let mut out = kept;
    out.extend(extra);
    (out, collapsed)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// (path, size, mtime, file_id) —— 顺序必须与 Snapshot 一致
    fn s(id: i64, size: u64, mtime: i64, path: &str) -> (String, u64, i64, i64) {
        (path.into(), size, mtime, id)
    }

    #[test]
    fn detects_add_remove_modify() {
        let old: Snapshot = vec![s(1, 10, 100, "a"), s(2, 20, 200, "b")];
        let now: Snapshot = vec![s(1, 10, 100, "a"), s(3, 30, 300, "c"), s(4, 40, 400, "d")];
        let cs = diff_snapshots(&old, &now, 0);
        let kinds: Vec<_> = cs.iter().map(|c| c.kind).collect();
        assert!(kinds.contains(&ChangeKind::Deleted)); // b
        assert!(kinds.contains(&ChangeKind::Added)); // c,d
        assert_eq!(kinds.len(), 3);
    }

    #[test]
    fn detects_modified_by_size() {
        let old: Snapshot = vec![s(1, 10, 100, "a")];
        let now: Snapshot = vec![s(1, 11, 100, "a")];
        let cs = diff_snapshots(&old, &now, 0);
        assert_eq!(cs.len(), 1);
        assert_eq!(cs[0].kind, ChangeKind::Modified);
        assert_eq!(cs[0].size_delta, Some(1));
    }

    #[test]
    fn empty_inputs_are_safe() {
        assert!(diff_snapshots(&vec![], &vec![], 0).is_empty());
    }

    /// 流式 diff 必须与内存版 diff_snapshots 等价（同一批输入、同样的变更集合）。
    /// 用内存 SQLite 建 _diff_old + baseline 两张表，走真实游标归并。
    #[test]
    fn streaming_matches_in_memory_diff() {
        use rusqlite::Connection;
        let old: Snapshot = vec![s(1, 10, 100, "a"), s(2, 20, 200, "b"), s(5, 50, 500, "e")];
        let now: Snapshot = vec![s(1, 11, 100, "a"), s(3, 30, 300, "c"), s(5, 50, 500, "e")];

        let expected = diff_snapshots(&old, &now, 0);

        let conn = Connection::open_in_memory().unwrap();
        conn.execute_batch(
            "CREATE TABLE baseline(path TEXT PRIMARY KEY,size INTEGER,mtime INTEGER,file_id INTEGER);
             CREATE TABLE _diff_old(path TEXT PRIMARY KEY,size INTEGER,mtime INTEGER,file_id INTEGER);",
        )
        .unwrap();
        for (p, sz, mt, fid) in &old {
            conn.execute(
                "INSERT INTO _diff_old VALUES(?1,?2,?3,?4)",
                rusqlite::params![p, *sz as i64, mt, fid],
            )
            .unwrap();
        }
        for (p, sz, mt, fid) in &now {
            conn.execute(
                "INSERT INTO baseline VALUES(?1,?2,?3,?4)",
                rusqlite::params![p, *sz as i64, mt, fid],
            )
            .unwrap();
        }
        let got = crate::repo::stream_diff_baseline(&conn, 0, make_change).unwrap();

        assert_eq!(got.len(), expected.len(), "流式与内存版变更条数应一致");
        for (a, b) in got.iter().zip(expected.iter()) {
            assert_eq!(a.kind, b.kind);
            assert_eq!(a.path, b.path);
            assert_eq!(a.size_delta, b.size_delta);
        }
    }

    /// 分块流式（`stream_diff_chunked`）必须与全量流式
    /// （`stream_diff_baseline`）产出**完全相同**的变更序列。
    ///
    /// 这是把扫描主流程从"一次性全量"切到"分块落库"的安全网：
    /// 分块是纯粹的内存优化，绝不能改变语义。特意用一个**小于总条数**的
    /// chunk 值，确保跨块边界也不会漏条或重复。
    #[test]
    fn chunked_matches_full_stream() {
        use crate::model::ChangeKind;

        fn s(fid: i64, sz: u64, mt: i64, p: &str) -> (String, u64, i64, i64) {
            (p.to_string(), sz, mt, fid)
        }
        let old: Snapshot = vec![
            s(1, 10, 100, "a"),
            s(2, 20, 200, "b"),
            s(3, 30, 300, "c"),
            s(4, 40, 400, "d"),
        ];
        // now：a 保留、b 改大小、c 删除、d 改 fileid、e 新增
        let now: Snapshot = vec![
            s(1, 10, 100, "a"),
            s(2, 25, 200, "b"),
            s(44, 40, 400, "d"),
            s(5, 50, 500, "e"),
        ];

        let conn = rusqlite::Connection::open_in_memory().unwrap();
        conn.execute_batch(
            "CREATE TABLE baseline(path TEXT PRIMARY KEY,size INTEGER,mtime INTEGER,file_id INTEGER);
             CREATE TABLE _diff_old(path TEXT PRIMARY KEY,size INTEGER,mtime INTEGER,file_id INTEGER);",
        )
        .unwrap();
        for (p, sz, mt, fid) in &old {
            conn.execute(
                "INSERT INTO _diff_old VALUES(?1,?2,?3,?4)",
                rusqlite::params![p, *sz as i64, mt, fid],
            )
            .unwrap();
        }
        for (p, sz, mt, fid) in &now {
            conn.execute(
                "INSERT INTO baseline VALUES(?1,?2,?3,?4)",
                rusqlite::params![p, *sz as i64, mt, fid],
            )
            .unwrap();
        }

        // 全量版
        let full = crate::repo::stream_diff_baseline(&conn, 0, make_change).unwrap();

        // 分块版：chunk = 2（故意小于 4 条，逼出跨块边界）
        let mut chunked: Vec<crate::model::Change> = Vec::new();
        let n = crate::repo::stream_diff_chunked(&conn, 0, 2, make_change, |cs| {
            chunked.append(cs);
            Ok(())
        })
        .unwrap();

        assert_eq!(n, full.len(), "分块版返回的总条数应等于全量版");
        assert_eq!(chunked.len(), full.len(), "分块收集到的条数应等于全量版");
        for (a, b) in chunked.iter().zip(full.iter()) {
            assert_eq!(a.kind, b.kind, "kind 不一致：{} vs {}", a.path, b.path);
            assert_eq!(a.path, b.path);
            assert_eq!(a.size_delta, b.size_delta);
        }

        // 顺带确认预期语义：b 改大小、c 删除、d 改 fid、e 新增
        let kinds: Vec<ChangeKind> = chunked.iter().map(|c| c.kind).collect();
        assert!(kinds.contains(&ChangeKind::Added), "应有新增");
        assert!(kinds.contains(&ChangeKind::Deleted), "应有删除");
        assert!(kinds.contains(&ChangeKind::Modified), "应有修改");
    }

    /// 同一路径被删掉重建：大小/时间都没变，只有 FileId 变了。
    /// 这必须报 Modified，不能因为"看起来一样"就丢掉。
    #[test]
    fn detects_replaced_file_by_fileid() {        let old: Snapshot = vec![s(111, 10, 100, "a")];
        let now: Snapshot = vec![s(222, 10, 100, "a")];
        let cs = diff_snapshots(&old, &now, 0);
        assert_eq!(cs.len(), 1);
        assert_eq!(cs[0].kind, ChangeKind::Modified);
    }

    /// 目录联接场景：两个不同路径共享同一个 FileId。
    /// 按 path 比对时它们是两条独立记录，既不算新增也不算删除。
    #[test]
    fn shared_fileid_across_paths_is_not_a_change() {
        let old: Snapshot = vec![
            s(999, 10, 100, "C:////Program Files////a////x.mui"),
            s(999, 10, 100, "C:////Program Files (x86)////a////x.mui"),
        ];
        let now: Snapshot = vec![
            s(999, 10, 100, "C:////Program Files////a////x.mui"),
            s(999, 10, 100, "C:////Program Files (x86)////a////x.mui"),
        ];
        assert!(diff_snapshots(&old, &now, 0).is_empty());
    }

    #[test]
    fn backfill_dir_key_groups_siblings() {
        let a: Snapshot = vec![];
        let b: Snapshot = vec![
            s(1, 1, 1, "D:////dir////a.txt"),
            s(2, 1, 1, "D:////dir////b.txt"),
            s(3, 1, 1, "D:////other////c.txt"),
        ];
        let mut cs = diff_snapshots(&a, &b, 0);
        backfill_dir_key(&mut cs);
        assert_eq!(cs[0].dir_key, cs[1].dir_key);
        assert_ne!(cs[0].dir_key, cs[2].dir_key);
    }

    /// 各删各增（文件名不同）不能被折叠成"整目录移动"
    #[test]
    fn collapse_rejects_different_names() {
        let mut cs = vec![
            mk(ChangeKind::Deleted, "D:////A////one.txt"),
            mk(ChangeKind::Deleted, "D:////A////two.txt"),
            mk(ChangeKind::Added, "D:////B////three.txt"),
            mk(ChangeKind::Added, "D:////B////four.txt"),
        ];
        backfill_dir_key(&mut cs);
        let (out, collapsed) = collapse_dir_moves(cs, 0.0);
        assert_eq!(collapsed, 0, "文件名不同，不该折叠");
        assert_eq!(out.len(), 4);
    }

    /// 同名集合整批搬家 → 折叠成一条
    #[test]
    fn collapse_accepts_same_names() {
        let mut cs = vec![
            mk(ChangeKind::Deleted, "D:////A////one.txt"),
            mk(ChangeKind::Deleted, "D:////A////two.txt"),
            mk(ChangeKind::Added, "D:////B////one.txt"),
            mk(ChangeKind::Added, "D:////B////two.txt"),
        ];
        backfill_dir_key(&mut cs);
        let (out, collapsed) = collapse_dir_moves(cs, 0.0);
        assert_eq!(collapsed, 4);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].kind, ChangeKind::Renamed);
    }

    fn mk(kind: ChangeKind, path: &str) -> Change {
        Change {
            id: 0,
            ts: 0,
            kind,
            file_id: 0,
            path: path.into(),
            old_path: None,
            size: 0,
            size_delta: None,
            dir_key: 0,
            verdict: String::new(),
            hash_ok: None,
            rule_id: None,
            white_hit: false,
        prev_hash: None,
            source: String::new(),
        }
    }
}
