//! SQLite 连接与建表
//!
//! 关键约束（《Rust后端开发指引》§2.3）：
//! - `cache_size` **分两档**：稳态 8 MB / 扫描期 32 MB（原规格的 -64000=64MB 会击穿内存预算）
//! - `temp_store=FILE` 且 `temp_store_directory` 指到软件根（否则临时文件落 C 盘 temp）
//! - 时间统一 Unix 毫秒 i64
//! - `file_id` 必须是 INTEGER（不是 BLOB，否则双指针归并静默失效）

use std::path::Path;

use rusqlite::Connection;

use crate::log_warn;

/// 4：baseline 主键 file_id → path（目录联接导致 FileId 重复）
/// 5：分组折叠默认值（true + 0）
/// 6：分组折叠默认值改用「收起 + 预览 6 行」，配合「显示更多」按钮
/// 7：分组收起改为**完全收起**（preview=0）：收起只看组头 + 「显示更多」，
///    点开才显示文件行（用户两次截图确认要这个形态）
pub const SCHEMA_VERSION: i32 = 8;

/// 稳态 / 扫描期两档页缓存（单位 KB，负值表示 KB）
///
/// **为什么稳态只有 512 KB**：这个程序的核心操作是"打开看一眼、切屏、点某一行"，
/// 不是 OLTP 式的持续随机读写。页缓存开大对体感几乎没有帮助，却直接计进
/// 私有提交（Private Bytes）——实测 8 MB 时代空闲私有提交 19.0 MB，
/// 降到 512 KB 后是 9.9 MB，省下约 9 MB。这正是"静态内存压到 10 MB"的关键一步。
///
/// **扫描期 8 MB**（原 32 MB）：扫描是顺序写 + 顺序读（`ORDER BY path` 双游标归并），
/// 命中率本来就不低，32 MB 的边际收益很小。降到 8 MB 后扫描峰值约降 20 MB，
/// 代价是实测全盘耗时从 ~100 秒升到 ~110 秒，可以接受。
///
/// 两个值都是"连接级"设置，改完立即生效，不需要重启。
pub const CACHE_STEADY_KB: i64 = -512;
pub const CACHE_SCAN_KB: i64 = -8192;

/// 扫描期单批落库条数（原 40000）。
///
/// 这个数直接决定扫描期内存里那一个 `Vec<Entry>` 的大小：
/// 每条 `Entry` 含 `String` 路径（约 60–150 B）与若干计数器，约 300 B/条。
/// 4 万条 ≈ 12 MB，8000 条 ≈ 2.4 MB。分批小一点只是事务次数变多，
/// 而 SQLite 的批量事务开销远小于内存压力带来的 GC 与换页成本。
pub const SCAN_BATCH: usize = 20000;

pub struct Db {
    pub conn: Connection,
    pub scan_mode: bool,
}

impl Db {
    pub fn open(path: &Path, temp_dir: &Path) -> Result<Self, String> {
        if let Some(p) = path.parent() {
            std::fs::create_dir_all(p).map_err(|e| format!("建库目录失败：{}", e))?;
        }
        let _ = std::fs::create_dir_all(temp_dir);

        let conn = Connection::open(path).map_err(|e| format!("打开数据库失败：{}", e))?;

        // 临时目录必须在最前面设（SQLite 在后续排序时才用）
        let tmp = temp_dir.display().to_string().replace('\'', "''");
        let _ = conn.execute_batch(&format!("PRAGMA temp_store_directory='{}';", tmp));

        conn.execute_batch(
            "PRAGMA journal_mode=WAL;
             PRAGMA synchronous=NORMAL;
             PRAGMA temp_store=FILE;
             PRAGMA foreign_keys=OFF;
             PRAGMA busy_timeout=5000;",
        )
        .map_err(|e| format!("设置 PRAGMA 失败：{}", e))?;

        conn.execute_batch(&format!("PRAGMA cache_size={};", CACHE_STEADY_KB))
            .map_err(|e| format!("设置 cache_size 失败：{}", e))?;
        conn.execute_batch("PRAGMA wal_autocheckpoint=256;").ok();

        let mut db = Db {
            conn,
            scan_mode: false,
        };
        db.migrate()?;
        Ok(db)
    }

    /// 扫描期：放大缓存换吞吐
    pub fn enter_scan_mode(&mut self) {
        let _ = self
            .conn
            .execute_batch(&format!("PRAGMA cache_size={};", CACHE_SCAN_KB));
        self.scan_mode = true;
    }

    /// 扫描结束：切回稳态并回收
    pub fn exit_scan_mode(&mut self) {
        if !self.scan_mode {
            return;
        }
        let _ = self
            .conn
            .execute_batch(&format!("PRAGMA cache_size={};", CACHE_STEADY_KB));
        self.scan_mode = false;
        let _ = self.conn.execute_batch("PRAGMA shrink_memory;");
        let _ = self.conn.execute_batch("PRAGMA wal_checkpoint(TRUNCATE);");
    }

    pub fn shrink(&self) {
        let _ = self.conn.execute_batch("PRAGMA shrink_memory;");
    }

    fn migrate(&mut self) -> Result<(), String> {
        // ── 版本 3 → 4：baseline 主键从 file_id 换成 path
        //
        // 为什么必须换：`C:\Program Files (x86)` 是 `C:\Program Files` 的目录联接，
        // 两者指向同一份物理文件，**FileId 完全相同**（实测
        // `iexplore.exe.mui` 两边都是 `0x1000000008ca8`）。
        // 用 file_id 做唯一键时，同一份文件的两条路径会互相覆盖/错配，
        // diff 时产出上千条假 rename。
        //
        // 老库直接丢弃 baseline/changes 重建：这两张表是纯缓存，
        // 丢掉的代价只是下次扫描要重新建基线（本来换主键也得全量重扫），
        // 但省下"逐行搬迁 37 万行 + 处理主键冲突"的复杂度和失败风险。
        // settings / rules / watch_list 一律不动 —— 那些是用户配置。
        let cur: i32 = self
            .conn
            .query_row(
                "SELECT COALESCE(schema_version,0) FROM settings_meta WHERE id=1",
                [],
                |r| r.get(0),
            )
            .unwrap_or(0);

        if cur > 0 && cur < 4 {
            let has_old_pk: bool = self
                .conn
                .query_row(
                    "SELECT COUNT(*) FROM pragma_table_info('baseline') WHERE name='path' AND pk>0",
                    [],
                    |r| r.get::<_, i64>(0),
                )
                .map(|n| n == 0)
                .unwrap_or(false);
            if has_old_pk {
                log_warn!("db", "baseline 主键升级（file_id → path），重建缓存表");
                let _ = self.conn.execute_batch(
                    "DROP TABLE IF EXISTS baseline;
                     DROP TABLE IF EXISTS changes;
                     DROP TABLE IF EXISTS scan_log;",
                );
            }
        }

        // ── 版本 5 → 6：分组折叠默认值回到「收起 + 预览 6 行」
        //
        // 版本历史（这块反复过几轮，记录下来免得再来回改）：
        //   v4：false + 6 —— 默认收起并预览 6 行，但折叠时多出来的行**没有
        //        任何入口**，用户以为数据丢了，于是报"点了不能展开"。
        //   v5：true + 0  —— 干脆默认全展开、折叠即全收。结果列表太长，
        //        且用户本意是"收起但能预览几行"。
        //   v6：false + 6 —— 回到 v4 的值，但**补上了卡片底部的「显示更多」**，
        //        v4 真正缺的是那个按钮，不是默认值。
        //   v7：false + 0 —— 收起 = 完全收起（组头 + 「显示更多」，不显示文件行），
        //        点开才显示内容。用户用两张对照截图确认要这个形态。
        //
        // 只翻旧版本留下的默认值，用户自己改过的不动。
        if cur > 0 && cur < 6 {
            let _ = self.conn.execute(
                "UPDATE settings SET value='false'
                   WHERE key='ui.group_expanded' AND value='true'",
                [],
            );
            let _ = self.conn.execute(
                "UPDATE settings SET value='6'
                   WHERE key='ui.group_preview_count' AND value='0'",
                [],
            );
            log_warn!("db", "分组折叠默认值升级（默认收起 + 预览 6 行 + 显示更多）");
        }

        // ── 版本 6 → 7：收起 = 完全收起（预览 0 行）
        //
        // 这是关键一步：老库上 `preview_count` 可能是 6（v6 默认）或根本没写
        // （用 catalog 默认值）。只翻"仍然是 v6 默认值 6"的库，用户自己调过
        // （比如 3）的保留 —— 尊重显式设置。
        if cur > 0 && cur < 7 {
            let n = self
                .conn
                .execute(
                    "UPDATE settings SET value='0'
                       WHERE key='ui.group_preview_count' AND value='6'",
                    [],
                )
                .unwrap_or(0);
            if n > 0 {
                log_warn!("db", "分组收起改为完全收起（折叠预览条数 6 → 0）");
            }
        }

        self.conn
            .execute_batch(SCHEMA_SQL)
            .map_err(|e| format!("建表失败：{}", e))?;

        // ── 轻量列迁移 ──
        //
        // `CREATE TABLE IF NOT EXISTS` 对已存在的表**不会**补新列，
        // 所以给老库加字段必须显式 ALTER。这里用"查一下有没有这一列"的方式，
        // 没有就补，有就跳过 —— 幂等，可以每次启动都跑。
        //
        // scan_log.complete：见 SCHEMA_SQL 里的说明，用于判定基线是否完整。
        let has_complete: bool = self
            .conn
            .query_row(
                "SELECT COUNT(*) FROM pragma_table_info('scan_log') WHERE name='complete'",
                [],
                |r| r.get::<_, i64>(0),
            )
            .map(|n| n > 0)
            .unwrap_or(false);
        if !has_complete {
            // 老库里的历史行没有这个信息。保守起见填 1（当作完整），
            // 否则一次升级就会让程序误以为"基线一直不完整"而永不超时。
            let _ = self
                .conn
                .execute_batch("ALTER TABLE scan_log ADD COLUMN complete INTEGER NOT NULL DEFAULT 1");
            log_warn!("db", "scan_log 补列 complete（老库迁移）");
        }

        // changes.prev_hash：差异预览需要"变更前"的内容 hash。
        // 老库没有这一列，补一个可空列（NULL = 这条变更没存旧快照）。
        let has_prev_hash: bool = self
            .conn
            .query_row(
                "SELECT COUNT(*) FROM pragma_table_info('changes') WHERE name='prev_hash'",
                [],
                |r| r.get::<_, i64>(0),
            )
            .map(|n| n > 0)
            .unwrap_or(false);
        if !has_prev_hash {
            let _ = self
                .conn
                .execute_batch("ALTER TABLE changes ADD COLUMN prev_hash TEXT");
            log_warn!("db", "changes 补列 prev_hash（老库迁移）");
        }

        // baseline.snapshot_hash：记上一次存快照的内容 hash，
        // 用于下一轮修改时找回"变更前"的内容。
        let has_snap_hash: bool = self
            .conn
            .query_row(
                "SELECT COUNT(*) FROM pragma_table_info('baseline') WHERE name='snapshot_hash'",
                [],
                |r| r.get::<_, i64>(0),
            )
            .map(|n| n > 0)
            .unwrap_or(false);
        if !has_snap_hash {
            let _ = self
                .conn
                .execute_batch("ALTER TABLE baseline ADD COLUMN snapshot_hash TEXT");
            log_warn!("db", "baseline 补列 snapshot_hash（老库迁移）");
        }

        if cur < SCHEMA_VERSION {
            self.conn
                .execute(
                    "INSERT INTO settings_meta(id, schema_version) VALUES(1, ?1)
                     ON CONFLICT(id) DO UPDATE SET schema_version=excluded.schema_version",
                    [SCHEMA_VERSION],
                )
                .map_err(|e| format!("写 schema_version 失败：{}", e))?;
        }
        Ok(())
    }

    pub fn db_file_size(&self) -> i64 {
        self.conn
            .query_row("PRAGMA page_count", [], |r| r.get::<_, i64>(0))
            .unwrap_or(0)
            * self
                .conn
                .query_row("PRAGMA page_size", [], |r| r.get::<_, i64>(0))
                .unwrap_or(0)
    }
}

const SCHEMA_SQL: &str = r#"
CREATE TABLE IF NOT EXISTS baseline (
  path        TEXT    PRIMARY KEY,
  file_id     INTEGER NOT NULL DEFAULT 0,
  parent_id   INTEGER NOT NULL DEFAULT 0,
  entry_type  INTEGER NOT NULL DEFAULT 0,   -- 0=file 1=dir
  size        INTEGER NOT NULL DEFAULT 0,
  mtime       INTEGER NOT NULL DEFAULT 0,
  attrs       INTEGER NOT NULL DEFAULT 0,
  volume_id   INTEGER NOT NULL DEFAULT 0,
  state       INTEGER NOT NULL DEFAULT 1,
  watched     INTEGER NOT NULL DEFAULT 0,
  first_seen  INTEGER NOT NULL DEFAULT 0,
  last_seen   INTEGER NOT NULL DEFAULT 0,
  hash        TEXT,
  hash_size   INTEGER NOT NULL DEFAULT 0,
  hash_mtime  INTEGER NOT NULL DEFAULT 0,
  -- 该路径**上一次存快照时**的内容 hash。用途：下一轮发现它被修改时，
  -- 靠这个值找回"变更前"的内容做差异对比。与 hash 列的区别：
  -- hash 是基线校验用的（可能因策略没算），snapshot_hash 只在真存了快照时写。
  snapshot_hash TEXT
);
CREATE INDEX IF NOT EXISTS ix_baseline_file_id ON baseline(file_id);
CREATE INDEX IF NOT EXISTS ix_baseline_parent ON baseline(parent_id);
CREATE INDEX IF NOT EXISTS ix_baseline_state  ON baseline(state);

-- ③ 哈希统计：`WHERE hash IS NOT NULL AND hash<>''`
--    状态栏「哈希库 X / N」和报表页都要它。实测 112.5 ms → 1.9 ms（59 倍）。
--    用部分索引（只索引已算过哈希的行），体积比全列索引小得多。
CREATE INDEX IF NOT EXISTS ix_baseline_hash ON baseline(hash)
  WHERE hash IS NOT NULL AND hash<>'';

CREATE TABLE IF NOT EXISTS changes (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  ts          INTEGER NOT NULL,
  kind        INTEGER NOT NULL,
  entry_type  INTEGER NOT NULL DEFAULT 0,
  file_id     INTEGER NOT NULL,
  old_path    TEXT,
  new_path    TEXT NOT NULL,
  size        INTEGER NOT NULL DEFAULT 0,
  dir_key     INTEGER NOT NULL DEFAULT 0,
  verdict     TEXT    NOT NULL DEFAULT '',
  hash_ok     INTEGER,
  rule_id     INTEGER,
  source      TEXT    NOT NULL DEFAULT '',
  -- 变更**前**的内容 hash。差异预览靠它找回旧快照；为空表示没存。
  prev_hash   TEXT
);
CREATE INDEX IF NOT EXISTS ix_changes_ts  ON changes(ts DESC);
CREATE INDEX IF NOT EXISTS ix_changes_dir ON changes(dir_key, ts DESC);

-- ── 性能索引（2026-11-24 加，有实测数据支撑）──
--
-- `changes` 表在真实机器上会到 40–50 万行（全盘基线）。下面三条索引
-- 针对的是**最高频的查询**，加之前每条都要全表扫描：

-- ① 待复核页：`WHERE verdict IN ('high','mid') ... ORDER BY ts DESC`
--    实测 115.9 ms → 0.7 ms（166 倍）。切到待复核页的卡顿就是它。
CREATE INDEX IF NOT EXISTS ix_changes_verdict_ts ON changes(verdict, ts DESC);

-- ② 概览趋势 / 报表分组：`WHERE kind=? AND ts>=?`、`GROUP BY kind`
--    实测 series9 119.5 ms → 17.9 ms，kind_counts 172.2 ms → 28.7 ms。
--    概览页每次刷新都会跑 series9（三条），不建索引等于每次刷新卡 350 ms。
CREATE INDEX IF NOT EXISTS ix_changes_kind_ts ON changes(kind, ts DESC);

CREATE TABLE IF NOT EXISTS rules (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  layer      INTEGER NOT NULL DEFAULT 0,
  pattern    TEXT    NOT NULL,
  exception  TEXT,
  verdict    TEXT    NOT NULL DEFAULT '',
  hash_force INTEGER NOT NULL DEFAULT 0,
  scan_sec   INTEGER NOT NULL DEFAULT 0,
  enabled    INTEGER NOT NULL DEFAULT 1,
  learned    INTEGER NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS watch_list (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  kind       INTEGER NOT NULL DEFAULT 0,
  target     TEXT    NOT NULL,
  reason     TEXT,
  created_at INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS ix_watch_target ON watch_list(target);

CREATE TABLE IF NOT EXISTS settings (
  key        TEXT PRIMARY KEY,
  value      TEXT NOT NULL,
  value_type TEXT NOT NULL DEFAULT 'string',
  updated_at INTEGER NOT NULL DEFAULT 0,
  updated_by TEXT NOT NULL DEFAULT 'system'
);

CREATE TABLE IF NOT EXISTS settings_meta (
  id             INTEGER PRIMARY KEY CHECK(id=1),
  schema_version INTEGER NOT NULL DEFAULT 0,
  exported_at    INTEGER
);

CREATE TABLE IF NOT EXISTS sync_state (
  entity_kind TEXT    NOT NULL,
  entity_id   TEXT    NOT NULL,
  PRIMARY KEY(entity_kind, entity_id)
);

-- 文件内容快照索引（差异预览 / 撤销恢复的数据基础）。
-- 内容本体存在磁盘上（<data>\snapshots\<hash前2位>\<hash>），
-- 库里只放索引：BLOB 塞库会让库文件膨胀、VACUUM 变慢、读大字段要整行加载。
-- hash 是内容 SHA-256：同一内容只存一份，天然去重。
CREATE TABLE IF NOT EXISTS snapshots (
  hash       TEXT    PRIMARY KEY,
  path       TEXT    NOT NULL,
  size       INTEGER NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS ix_snapshots_created ON snapshots(created_at ASC);

CREATE TABLE IF NOT EXISTS scan_log (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  started_at  INTEGER NOT NULL,
  finished_at INTEGER,
  root        TEXT    NOT NULL DEFAULT '',
  entries     INTEGER NOT NULL DEFAULT 0,
  unstable    INTEGER NOT NULL DEFAULT 0,
  skipped     INTEGER NOT NULL DEFAULT 0,
  errors      INTEGER NOT NULL DEFAULT 0,
  ok          INTEGER NOT NULL DEFAULT 1,
  -- 本轮是否**走完整个目录树**（没有被 round_timeout 掐断、没有被取消）。
  -- 与 ok 不同：ok=true 只表示"正常结束"，一轮被超时截断的扫描
  -- ok 仍是 1，但它只覆盖了一部分目录，不能当作完整基线。
  -- 判定"基线是否完整"、要不要豁免下一轮超时，全靠这个字段。
  complete    INTEGER NOT NULL DEFAULT 1
);
"#;
