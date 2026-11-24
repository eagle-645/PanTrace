//! 路径规则匹配（给变更打风险级别）
//!
//! **为什么必须有这一层**：`changes.verdict` 是待复核页面唯一的筛选依据
//! （`WHERE verdict IN ('high','mid','low')`）。落库时它如果恒为 `''`，
//! 待复核就永远是空的 —— 这不是 UI 问题，是数据没被判定。
//!
//! 规则来自 `rules` 表，pattern 是 Windows 风格通配（`*` 跨段、`?` 单字符），
//! 大小写不敏感（NTFS 语义）。命中多条时**取最高风险**：
//! `high > mid > low`。一条都不命中则视为 `low`（普通路径变更），
//! 这样"任何变更都至少能被复核页看到"，而不是被静默丢弃。

use crate::model::{Change, ChangeKind};
use crate::settings::Values;

/// 一条已启用的判定规则
#[derive(Debug, Clone)]
pub struct Rule {
    pub id: i64,
    pub pattern: String,
    pub verdict: String,
}

/// 黑名单配置（`bl.*` 七项）。
///
/// ## 为什么黑名单要单独一层，而不是直接写进 `rules` 表
///
/// 两者语义不同：
/// - `rules` 表是**分层的路径模式**，按 layer 顺序、取最高风险，可学习、可增删；
/// - 黑名单是**用户显式圈定的高危区**（`bl.paths` 手写、可含 `*`），
///   它要做的不只是"打 high"，还有 `bl.force_hash`（命中必算哈希）、
///   `bl.notify_new`（新增即提醒）、`bl.scan_interval_sec`（额外高频扫描）。
///
/// 把这些塞进 `rules` 会污染规则表结构（还要加 3 个列），所以独立成结构体，
/// 由扫描/判定链路显式消费。此前这 7 项**完全没有执行方**。
#[derive(Debug, Clone, Default)]
pub struct BlackList {
    /// 是否启用（`bl.enabled`）
    pub enabled: bool,
    /// 路径模式列表，支持 `*` 通配，逗号分隔（`bl.paths`）
    pub patterns: Vec<String>,
    /// 额外扫描间隔秒数（`bl.scan_interval_sec`），0 = 不额外扫
    pub scan_interval_sec: i64,
    /// 命中必算哈希（`bl.force_hash`）
    pub force_hash: bool,
    /// 新增即提醒（`bl.notify_new`）：命中黑名单的"新增"直接抬成 high
    pub notify_new: bool,
    /// 黑名单最多条目数（`bl.max_rules`）
    pub max_rules: i64,
    /// 自动学习（`bl.auto_learn`）：允许从复核结果反推黑名单模式
    pub auto_learn: bool,
}

impl BlackList {
    /// 从设置表构造。`bl.paths` 用逗号分隔，允许 `/` 与 `\` 混写。
    pub fn from_values(v: &Values) -> Self {
        let g = |k: &str| v.get(k).cloned().unwrap_or_default();
        let enabled = g("bl.enabled") != "false";
        let mut patterns: Vec<String> = g("bl.paths")
            .split(',')
            .map(|s| s.trim().to_string())
            .filter(|s| !s.is_empty())
            .collect();
        let max_rules = g("bl.max_rules").parse::<i64>().unwrap_or(500).max(0);
        // 上限保护：超过 max_rules 的部分不生效（而不是拒绝整个配置）
        if max_rules > 0 && patterns.len() as i64 > max_rules {
            patterns.truncate(max_rules as usize);
        }
        BlackList {
            enabled,
            patterns,
            scan_interval_sec: g("bl.scan_interval_sec").parse().unwrap_or(60),
            force_hash: g("bl.force_hash") == "true",
            notify_new: g("bl.notify_new") == "true",
            max_rules,
            auto_learn: g("bl.auto_learn") == "true",
        }
    }

    /// 路径是否命中黑名单。未启用或列表为空时恒 false。
    pub fn matches(&self, path: &str) -> bool {
        if !self.enabled {
            return false;
        }
        self.patterns.iter().any(|p| wildcard_match(p, path))
    }

    /// 该路径是否强制算哈希
    pub fn should_force_hash(&self, path: &str) -> bool {
        self.force_hash && self.matches(path)
    }

    /// 命中黑名单的"新增"是否要直接抬成 high
    pub fn should_alert_new(&self, path: &str) -> bool {
        self.notify_new && self.matches(path)
    }
}

/// 规则学习配置（`rule.learn_enabled` / `rule.learn_auto_apply`）
#[derive(Debug, Clone, Default)]
pub struct LearnCfg {
    pub enabled: bool,
    /// 学习结果直接生效（不再人工确认）—— 危险项，默认 false
    pub auto_apply: bool,
}

impl LearnCfg {
    pub fn from_values(v: &Values) -> Self {
        LearnCfg {
            enabled: v.get("rule.learn_enabled").map(|x| x != "false").unwrap_or(true),
            auto_apply: v
                .get("rule.learn_auto_apply")
                .map(|x| x == "true")
                .unwrap_or(false),
        }
    }
}

/// 判定增强配置（`rule.unknown_action` / `rule.risk_high_exts` /
/// `rule.require_signature` / `rule.sort_default`）
#[derive(Debug, Clone)]
pub struct JudgeCfg {
    /// 未命中任何规则时的处理：grey（默认=low）/ review（进待复核）/ ignore（忽略）
    pub unknown_action: String,
    /// 高危扩展名（小写，不含点），如 sys / dll / exe
    pub risk_high_exts: Vec<String>,
    /// 可执行文件必须有有效签名，否则抬高风险
    pub require_signature: bool,
    /// 默认排序：risk / time（只影响 UI 排序提示，后端记录用）
    pub sort_default: String,
    /// 信任系统目录（`hash.trust_catalog`）：Windows 目录下的文件默认可信，
    /// 判定时降一档（high→mid、mid→low），把"系统更新产生的正常变更"噪音压下去。
    pub trust_catalog: bool,
}

impl Default for JudgeCfg {
    fn default() -> Self {
        JudgeCfg {
            unknown_action: "grey".into(),
            risk_high_exts: vec!["sys".into(), "dll".into(), "exe".into()],
            require_signature: false,
            sort_default: "risk".into(),
            trust_catalog: true,
        }
    }
}

impl JudgeCfg {
    pub fn from_values(v: &Values) -> Self {
        let g = |k: &str, d: &str| v.get(k).cloned().unwrap_or_else(|| d.to_string());
        JudgeCfg {
            unknown_action: g("rule.unknown_action", "grey"),
            risk_high_exts: g("rule.risk_high_exts", "sys,dll,exe")
                .split(',')
                .map(|s| s.trim().trim_start_matches('.').to_lowercase())
                .filter(|s| !s.is_empty())
                .collect(),
            require_signature: g("rule.require_signature", "false") == "true",
            sort_default: g("rule.sort_default", "risk"),
            trust_catalog: g("hash.trust_catalog", "true") != "false",
        }
    }

    /// 是否属于"系统目录"（`hash.trust_catalog` 的判定范围）。
    ///
    /// 只认 `\Windows\` 与 `\Program Files`：这两处的变更绝大多数来自
    /// Windows Update / 应用安装，逐条要求人工复核会把待复核页彻底淹没。
    pub fn is_catalog_path(path: &str) -> bool {
        let l = path.to_lowercase();
        l.contains("\\windows\\") || l.contains("\\program files")
    }

    /// 降一档：high → mid，mid → low，其余不变
    fn downgrade(v: &str) -> &'static str {
        match v {
            "high" => "mid",
            "mid" => "low",
            _ => "low",
        }
    }
    /// 取出扩展名（小写、不含点）
    fn ext_of(path: &str) -> String {
        match path.rsplit('.').next() {
            Some(e) if !e.contains('\\') && e != path => e.to_lowercase(),
            _ => String::new(),
        }
    }

    /// 是否为高危扩展名
    pub fn is_high_risk_ext(&self, path: &str) -> bool {
        let e = Self::ext_of(path);
        !e.is_empty() && self.risk_high_exts.iter().any(|x| x == &e)
    }
}


/// 从 `rules` 表载入启用中的规则（按 layer 升序，特化程度递增）
pub fn load_rules(conn: &rusqlite::Connection) -> rusqlite::Result<Vec<Rule>> {
    let mut st = conn.prepare(
        "SELECT id,pattern,verdict FROM rules
         WHERE enabled=1 AND verdict<>'' ORDER BY layer ASC, id ASC",
    )?;
    let rows = st.query_map([], |r| {
        Ok(Rule {
            id: r.get(0)?,
            pattern: r.get(1)?,
            verdict: r.get(2)?,
        })
    })?;
    rows.collect()
}

/// Windows 通配匹配：`*` 匹配任意长度（含 `\`），`?` 匹配单个字符。
///
/// 大小写不敏感（NTFS 语义），且 `/` 与 `\` 视为同一分隔符 ——
/// 用户在规则里手写 `D:/xxx/*` 和在扫描里拿到 `D:\xxx\a.bat` 必须能匹配上。
pub fn wildcard_match(pattern: &str, text: &str) -> bool {
    let p: Vec<char> = pattern
        .chars()
        .flat_map(|c| {
            if c == '/' {
                '\\'.to_lowercase()
            } else {
                c.to_lowercase()
            }
        })
        .collect();
    let s: Vec<char> = text
        .chars()
        .flat_map(|c| {
            if c == '/' {
                '\\'.to_lowercase()
            } else {
                c.to_lowercase()
            }
        })
        .collect();
    match_inner(&p, &s)
}

fn match_inner(p: &[char], s: &[char]) -> bool {
    // 迭代 + 回溯点，避免深递归爆栈
    let (mut pi, mut si) = (0usize, 0usize);
    // 最近一个 '*' 的位置，以及它当时匹配到的 s 下标
    let mut star_p: Option<usize> = None;
    let mut star_s = 0usize;

    while si < s.len() {
        if pi < p.len() && (p[pi] == '?' || p[pi] == s[si]) {
            pi += 1;
            si += 1;
        } else if pi < p.len() && p[pi] == '*' {
            star_p = Some(pi);
            star_s = si;
            pi += 1; // '*' 先匹配空串
        } else if let Some(sp) = star_p {
            // 回溯：让最近的 '*' 多吃一个字符
            pi = sp + 1;
            star_s += 1;
            si = star_s;
        } else {
            return false;
        }
    }

    // 模式尾部可能还有 '*'（匹配空）
    while pi < p.len() && p[pi] == '*' {
        pi += 1;
    }
    pi == p.len()
}

/// 风险排序权重（越大越严重）
fn rank(v: &str) -> i32 {
    match v {
        "high" => 3,
        "mid" => 2,
        "low" => 1,
        _ => 0,
    }
}

/// 对单条路径求判定：命中多条取最高风险。
///
/// 返回 `(verdict, rule_id)`。
/// - 命中 `high` / `mid` → 需要人工复核
/// - 命中 `low`，或一条都不命中 → `low`（普通变更，只进变更流，不进待复核）
///
/// 不命中也给 `low` 而不是空串：`changes.verdict` 为空会让变更流页
/// 无法分组/着色；`low` 是明确的"已判定为普通"，语义比空更准确。
pub fn judge(path: &str, rules: &[Rule]) -> (String, Option<i64>) {
    let mut best: Option<(&Rule, i32)> = None;
    for r in rules {
        if !wildcard_match(&r.pattern, path) {
            continue;
        }
        let rk = rank(&r.verdict);
        if rk == 0 {
            continue;
        }
        if best.map_or(true, |(_, br)| rk > br) {
            best = Some((r, rk));
        }
    }
    match best {
        Some((r, _)) => (r.verdict.clone(), Some(r.id)),
        None => ("low".to_string(), None),
    }
}

/// 批量给变更打判定（就地修改 verdict / rule_id）
pub fn judge_changes(changes: &mut [Change], rules: &[Rule]) {
    judge_changes_full(
        changes,
        rules,
        &BlackList::default(),
        &JudgeCfg::default(),
        None::<fn(&str) -> bool>,
    );
}

/// 完整判定：规则表 + 黑名单 + 判定配置，三者共同决定 risk。
///
/// 优先级（从强到弱）：
/// 1. 人工已判定（`verdict` 非空）—— 绝不覆盖
/// 2. 黑名单命中 + `bl.notify_new` + 新增 → high
/// 3. 黑名单命中 → 至少 mid（规则表若给 high 则保留 high）
/// 4. 规则表命中（取最高风险）
/// 5. 高危扩展名（`rule.risk_high_exts`）→ mid
/// 6. `rule.require_signature` 且验签失败 → high（需要 signature 回调）
/// 7. 一条都不命中 → 按 `rule.unknown_action`：
///    grey → low（普通）/ review → mid（进待复核）/ ignore → ignored（不显示）
///
/// `signature_check` 是可选的验签回调：只在 `require_signature` 为真且
/// 文件扩展名属于高危时才会被调用 —— 验签要走 WinVerifyTrust，
/// 几十毫秒一次，绝不能对 40 万条变更逐条调用。
pub fn judge_changes_full<F>(
    changes: &mut [Change],
    rules: &[Rule],
    bl: &BlackList,
    cfg: &JudgeCfg,
    mut signature_check: Option<F>,
) where
    F: FnMut(&str) -> bool,
{
    for c in changes.iter_mut() {
        // 已被人工判定过的不覆盖（"确认正确"/"加入白名单"等）
        if !c.verdict.is_empty() {
            continue;
        }

        let mut verdict = String::new();
        let mut rule_id: Option<i64> = None;

        // ── ② 黑名单 ──
        if bl.matches(&c.path) {
            let is_new = c.kind == ChangeKind::Added;
            if is_new && bl.notify_new {
                verdict = "high".to_string();
            } else {
                verdict = "mid".to_string();
            }
        }

        // ── ③ 规则表（取最高风险；比现有更严重才覆盖）──
        let (rv, rid) = judge(&c.path, rules);
        if rank(&rv) > rank(&verdict) {
            verdict = rv;
            rule_id = rid;
        } else if rule_id.is_none() && rank(&rv) >= rank(&verdict) {
            rule_id = rid;
        }

        // ── ④ 高危扩展名 ──
        if rank(&verdict) < rank("mid") && cfg.is_high_risk_ext(&c.path) {
            verdict = "mid".to_string();
        }

        // ── ⑤ 强制验签（只对已判定为需关注、且是高危扩展名的条目）──
        if cfg.require_signature
            && rank(&verdict) >= rank("mid")
            && cfg.is_high_risk_ext(&c.path)
        {
            if let Some(check) = signature_check.as_mut() {
                if !check(&c.path) {
                    verdict = "high".to_string();
                }
            }
        }

        // ── ⑥ 未命中任何来源：按 unknown_action 处理 ──
        if verdict.is_empty() || rank(&verdict) == 0 {
            verdict = match cfg.unknown_action.as_str() {
                "review" => "mid".to_string(),
                "ignore" => "ignored".to_string(),
                _ => "low".to_string(),
            };
        }

        // ── ⑦ 信任系统目录（`hash.trust_catalog`）──
        // 只在"不是黑名单命中"的前提下降档：用户显式圈进黑名单的路径
        // 即使位于 Windows 目录也必须保持原来的严重度，否则黑名单等于失效。
        if cfg.trust_catalog
            && !bl.matches(&c.path)
            && JudgeCfg::is_catalog_path(&c.path)
            && matches!(verdict.as_str(), "high" | "mid")
        {
            verdict = JudgeCfg::downgrade(&verdict).to_string();
        }

        c.verdict = verdict;
        c.rule_id = rule_id;
    }
}

/// 静态辅助（避免在循环里借用 `cfg` 造成借用冲突）
impl JudgeCfg {
    fn is_catalog_path_static(path: &str) -> bool {
        Self::is_catalog_path(path)
    }

    fn downgrade_static(v: &str) -> &'static str {
        Self::downgrade(v)
    }
}


/// 便于测试/自检：判断某个风险级别是否属于"需要复核"
pub fn is_reviewable(v: &str) -> bool {
    matches!(v, "high" | "mid" | "low")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wildcard_basics() {
        assert!(wildcard_match("C:\\Windows\\*", "C:\\Windows\\System32\\a.dll"));
        assert!(wildcard_match("C:\\Windows\\*", "c:\\windows\\system32\\a.dll"));
        assert!(!wildcard_match("C:\\Windows\\*", "C:\\Program Files\\a.dll"));
        assert!(wildcard_match("C:\\Users\\*\\Downloads\\*", "C:\\Users\\bob\\Downloads\\x.zip"));
        assert!(wildcard_match("a?c", "abc"));
        assert!(!wildcard_match("a?c", "abbc"));
        assert!(wildcard_match("*", ""));
        assert!(wildcard_match("", ""));
        assert!(!wildcard_match("", "x"));
        // 正反斜杠等价
        assert!(wildcard_match("D:/Temp/*.bat", "D:\\Temp\\a.bat"));
        assert!(wildcard_match("D:\\Temp\\*.bat", "D:/Temp/a.bat"));
    }

    #[test]
    fn highest_risk_wins() {
        let rules = vec![
            Rule { id: 1, pattern: "C:\\Windows\\*".into(), verdict: "mid".into() },
            Rule { id: 2, pattern: "C:\\Windows\\System32\\drivers\\*".into(), verdict: "high".into() },
        ];
        let (v, id) = judge("C:\\Windows\\System32\\drivers\\rtknaud.sys", &rules);
        assert_eq!(v, "high");
        assert_eq!(id, Some(2));
    }
}
