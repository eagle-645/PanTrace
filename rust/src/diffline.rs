//! 文本行级差异（Myers 算法简化版：先做公共前后缀裁剪，中间走 O(N*M) LCS）
//!
//! # 为什么不用现成 crate
//!
//! 只需要"把两份文本按行对比给界面看"，不需要最小编辑脚本、不需要三路合并。
//! 引入 `similar` 或 `diff` crate 会带来依赖和版本管理成本，而这里的实现
//! 只有 80 行，逻辑直观、可单测。
//!
//! # 复杂度
//!
//! 先剥掉公共前缀和公共后缀（真实场景里文件改动通常只集中在中间一小段），
//! 剩下的部分才做 LCS。这样 5000 行的日志文件改 3 行，实际计算量是 3 行级别的，
//! 而不是 5000×5000。极端情况（整个文件重写）会退化到 O(N*M)，所以调用方
//! 要限制单侧行数上限。

/// 一行差异
#[derive(Debug, Clone, PartialEq)]
pub struct Line {
    /// 0 = 上下文（两侧相同），1 = 新增，2 = 删除
    pub kind: u8,
    /// 旧文件行号（1 起）。0 表示该行在旧文件里不存在（新增行）。
    pub old_no: i32,
    /// 新文件行号（1 起）。0 表示该行在新文件里不存在（删除行）。
    pub new_no: i32,
    pub text: String,
}

#[derive(Debug, Clone, Default)]
pub struct Diff {
    pub lines: Vec<Line>,
    pub added: i32,
    pub removed: i32,
    /// 是否因为行数超限被截断
    pub truncated: bool,
}

/// 单侧最大参与对比的行数。超过就截断 —— 一个 5 万行的日志文件
/// 做 LCS 会卡住界面好几秒，而用户其实只看开头几处改动。
pub const MAX_LINES: usize = 4000;

/// 上下文行数：改动附近带几行不变的内容做参考。
/// 3 行是 git diff 的默认值，用户最熟悉。
const CONTEXT: usize = 3;

fn split_lines(s: &str) -> Vec<&str> {
    // 统一按 \n 切，容忍 \r\n（末尾的 \r 去掉）
    s.split('\n')
        .map(|l| l.strip_suffix('\r').unwrap_or(l))
        .collect()
}

/// 计算两份文本的行级差异。
///
/// 返回的 `lines` 已经按"合并视图"排好序：改动前后的内容交错出现，
/// 界面直接从第一行画到最后一行即可，不需要二次排序。
pub fn diff_text(old: &str, new: &str) -> Diff {
    let a = split_lines(old);
    let b = split_lines(new);

    let mut out = Diff::default();

    // 行数超限：只比前 MAX_LINES 行，并标记截断
    let (a, b, truncated) = if a.len() > MAX_LINES || b.len() > MAX_LINES {
        let an = a.len().min(MAX_LINES);
        let bn = b.len().min(MAX_LINES);
        (a[..an].to_vec(), b[..bn].to_vec(), true)
    } else {
        (a.to_vec(), b.to_vec(), false)
    };
    out.truncated = truncated;

    // ① 公共前缀
    let mut start = 0;
    while start < a.len() && start < b.len() && a[start] == b[start] {
        start += 1;
    }

    // ② 公共后缀（不能越过前缀的边界）
    let mut end_a = a.len();
    let mut end_b = b.len();
    while end_a > start && end_b > start && a[end_a - 1] == b[end_b - 1] {
        end_a -= 1;
        end_b -= 1;
    }

    // ③ 前缀部分作为上下文（只保留最后 CONTEXT 行贴近改动处）
    let ctx_start = start.saturating_sub(CONTEXT);
    if ctx_start > 0 {
        // 前面被省略了，界面能看出"从中间开始"
        out.lines.push(Line {
            kind: 0,
            old_no: 0,
            new_no: 0,
            text: format!("⋯ 前 {} 行相同 ⋯", ctx_start),
        });
    }
    for i in ctx_start..start {
        out.lines.push(Line {
            kind: 0,
            old_no: (i + 1) as i32,
            new_no: (i + 1) as i32,
            text: a[i].to_string(),
        });
    }

    // ④ 中间部分做 LCS
    let mid_a = &a[start..end_a];
    let mid_b = &b[start..end_b];
    let lcs = lcs_table(mid_a, mid_b);
    emit_lcs(mid_a, mid_b, &lcs, start, &mut out);

    // ⑤ 后缀部分作为上下文（只保留最前 CONTEXT 行）
    let suffix_len = a.len() - end_a;
    let take = suffix_len.min(CONTEXT);
    for k in 0..take {
        let i = end_a + k;
        out.lines.push(Line {
            kind: 0,
            old_no: (i + 1) as i32,
            new_no: (i + 1) as i32,
            text: a[i].to_string(),
        });
    }
    if suffix_len > take {
        out.lines.push(Line {
            kind: 0,
            old_no: 0,
            new_no: 0,
            text: format!("⋯ 后 {} 行相同 ⋯", suffix_len - take),
        });
    }

    out.added = out.lines.iter().filter(|l| l.kind == 1).count() as i32;
    out.removed = out.lines.iter().filter(|l| l.kind == 2).count() as i32;
    out
}

/// LCS 表（只存长度，回溯时再走一遍）
fn lcs_table(a: &[&str], b: &[&str]) -> Vec<Vec<u32>> {
    let n = a.len();
    let m = b.len();
    // 边界用 1 行/列的 padding，省掉下标判断
    let mut t = vec![vec![0u32; m + 1]; n + 1];
    for i in 0..n {
        for j in 0..m {
            t[i + 1][j + 1] = if a[i] == b[j] {
                t[i][j] + 1
            } else {
                t[i + 1][j].max(t[i][j + 1])
            };
        }
    }
    t
}

/// 按 LCS 表回溯，产出交错的增删/上下文行
fn emit_lcs(a: &[&str], b: &[&str], t: &[Vec<u32>], offset: usize, out: &mut Diff) {
    let mut i = a.len();
    let mut j = b.len();
    let mut tmp: Vec<Line> = Vec::new();

    while i > 0 || j > 0 {
        if i > 0 && j > 0 && a[i - 1] == b[j - 1] {
            tmp.push(Line {
                kind: 0,
                old_no: (offset + i) as i32,
                new_no: (offset + j) as i32,
                text: a[i - 1].to_string(),
            });
            i -= 1;
            j -= 1;
        } else if j > 0 && (i == 0 || t[i][j - 1] >= t[i - 1][j]) {
            tmp.push(Line {
                kind: 1,
                old_no: 0,
                new_no: (offset + j) as i32,
                text: b[j - 1].to_string(),
            });
            j -= 1;
        } else if i > 0 {
            tmp.push(Line {
                kind: 2,
                old_no: (offset + i) as i32,
                new_no: 0,
                text: a[i - 1].to_string(),
            });
            i -= 1;
        }
    }
    tmp.reverse();
    out.lines.extend(tmp);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn identical_text_has_no_changes() {
        let d = diff_text("a\nb\nc", "a\nb\nc");
        assert_eq!(d.added, 0);
        assert_eq!(d.removed, 0);
        assert!(d.lines.iter().all(|l| l.kind == 0));
    }

    #[test]
    fn single_line_change() {
        let old = "line1\nold\nline3";
        let new = "line1\nnew\nline3";
        let d = diff_text(old, new);
        assert_eq!(d.removed, 1);
        assert_eq!(d.added, 1);
        // 中间应有一删一增
        let kinds: Vec<u8> = d.lines.iter().map(|l| l.kind).collect();
        assert!(kinds.contains(&1));
        assert!(kinds.contains(&2));
    }

    #[test]
    fn pure_addition() {
        let d = diff_text("a\nb", "a\nb\nc\nd");
        assert_eq!(d.added, 2);
        assert_eq!(d.removed, 0);
    }

    #[test]
    fn pure_deletion() {
        let d = diff_text("a\nb\nc\nd", "a\nb");
        assert_eq!(d.removed, 2);
        assert_eq!(d.added, 0);
    }

    #[test]
    fn crlf_is_normalized() {
        let d = diff_text("a\r\nb\r\n", "a\nb\n");
        assert_eq!(d.added, 0, "换行符差异不该算成内容变化");
        assert_eq!(d.removed, 0);
    }

    #[test]
    fn long_common_prefix_is_collapsed() {
        let mut old = String::new();
        for i in 0..100 {
            old.push_str(&format!("same{}\n", i));
        }
        old.push_str("OLD\n");
        let mut new = old.clone().replace("OLD", "NEW");
        new.push_str("tail\n");

        let d = diff_text(&old, &new);
        // 前面 100 行被折叠成一行提示 + 3 行上下文
        let ctx: Vec<&Line> = d.lines.iter().filter(|l| l.old_no == 0).collect();
        assert!(!ctx.is_empty(), "长公共前缀应折叠出省略提示");
        assert!(d.lines.len() < 20, "折叠后行数应很少，实际 {}", d.lines.len());
    }

    #[test]
    fn context_lines_included() {
        let old = "a\nb\nc\nX\nd\ne\nf";
        let new = "a\nb\nc\nY\nd\ne\nf";
        let d = diff_text(old, new);
        // 改动前后各 3 行上下文，总行数应在 3+2+3 附近
        let total = d.lines.len();
        assert!(total >= 6 && total <= 10, "上下文行数异常：{}", total);
    }
}
