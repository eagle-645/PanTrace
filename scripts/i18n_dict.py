# 多语言词典（人工翻译）
#
# 这是**唯一需要手工维护**的文件。键是简体原文（必须与代码里的字面量逐字节一致），
# 值是 (繁体, 英文)。
#
# 为什么单独放这里而不是直接写进 .cpp：
#   · 词条数量和 cpp/i18n_table.cpp（自动生成）保持单一来源
#   · 译者只需要看这一个文件，不用碰代码
#   · gen_i18n.py 会校验：源码里出现但词典没收录的键会被报出来
#
# 占位符规则：原文里有 %d / %lld / %s / %02lld 等，译文里必须保留**同样数量和类型**，
# 否则 sprintf 会读错参数（这类错误编译器不报，运行时才崩）。
#
# 带前/后缀碎片的条目（如 "占 " 后面接数字）按原样翻译，保留尾随空格。
#
# 繁体策略：这里只放最常用的；没收录的由 i18n.cpp 的逐字简→繁映射兜底，
#          所以繁体的覆盖率天然接近 100%，不必逐条维护。
#
# 英文策略：**必须逐条收录**（没有兜底，未收录会原样显示中文）。
#          gen_i18n.py --check 会列出所有未收录项。

DICT = {
    # ══════════════════ 一、外壳 / 侧栏 ══════════════════
    "监控": ("監控", "MONITOR"),
    "规则": ("規則", "RULES"),
    "数据": ("資料", "DATA"),
    "监 控": ("監 控", "MONITOR"),
    "规 则": ("規 則", "RULES"),
    "数 据": ("數 據", "DATA"),
    "变更概览": ("變更概覽", "Overview"),
    "变更流": ("變更流", "Stream"),
    "时间轴": ("時間軸", "Timeline"),
    "待复核": ("待複核", "Review"),
    "监控名单": ("監控名單", "Watchlist"),
    "判定规则": ("判定規則", "Rules"),
    "索引库": ("索引庫", "Index"),
    "统计报表": ("統計報表", "Reports"),
    "设置": ("設定", "Settings"),
    "设 置": ("設 定", "SETTINGS"),
    "导出 · 导入": ("匯出 · 匯入", "Export · Import"),
    "盘迹 PanTrace": ("盤跡 PanTrace", "PanTrace"),
    "个目录": ("個目錄", "folders"),
    " 个目录": (" 個目錄", " folders"),
    "多个盘": ("多個磁碟", "multiple drives"),

    # ══════════════════ 二、顶栏 / 通用按钮 ══════════════════
    "上次扫描": ("上次掃描", "Last scan"),
    "上次扫描 ": ("上次掃描 ", "Last scan "),
    "立即扫描": ("立即掃描", "Scan now"),
    "路径、文件名或关键词…": ("路徑、檔名或關鍵詞…", "Path, name or keyword…"),
    "导出": ("匯出", "Export"),
    "导出报告": ("匯出報告", "Export report"),
    "导出配置": ("匯出設定", "Export settings"),
    "导入配置": ("匯入設定", "Import settings"),
    "恢复默认": ("恢復預設", "Reset"),
    "重置": ("重設", "Reset"),
    "展开": ("展開", "Expand"),
    "收起": ("收起", "Collapse"),
    "收起此项": ("收起此項", "Collapse"),
    "折叠": ("摺疊", "Collapse"),
    "查看全部 ›": ("檢視全部 ›", "View all ›"),
    "上一页": ("上一頁", "Prev"),
    "下一页": ("下一頁", "Next"),
    "打开": ("開啟", "Open"),
    "打开位置": ("開啟位置", "Open location"),
    "定位": ("定位", "Locate"),
    "移除": ("移除", "Remove"),
    "复制路径": ("複製路徑", "Copy path"),
    "标记重点": ("標記重點", "Mark watched"),
    "取消重点": ("取消重點", "Unmark"),
    "重点": ("重點", "Watch"),
    "白名单": ("白名單", "Whitelist"),
    "加入白名单": ("加入白名單", "Add to whitelist"),
    "白名单命中": ("白名單命中", "Whitelisted"),
    "在资源管理器里显示": ("在檔案總管中顯示", "Show in Explorer"),
    "立即回收内存": ("立即回收記憶體", "Free memory"),
    "数据库位置": ("資料庫位置", "Database"),
    "刚 刚": ("剛剛", "just now"),
    "刚刚": ("剛剛", "just now"),
    "分钟前": ("分鐘前", "min ago"),
    "小时前": ("小時前", "h ago"),
    "天前": ("天前", "d ago"),

    # ══════════════════ 三、概览页 ══════════════════
    "今日新增": ("今日新增", "Added today"),
    "今日修改": ("今日修改", "Modified today"),
    "今日删除": ("今日刪除", "Deleted today"),
    "较昨日": ("較昨日", "vs yesterday"),
    "全部为墓碑记录": ("全部為墓碑記錄", "All tombstones"),
    "项高危": ("項高危", "high risk"),
    "项提醒": ("項提醒", "warnings"),
    "3 项高危 · 1 项提醒": ("3 項高危 · 1 項提醒", "3 high · 1 warning"),
    "全部": ("全部", "All"),
    "新增": ("新增", "Added"),
    "修改": ("修改", "Modified"),
    "删除": ("刪除", "Deleted"),
    "改名": ("改名", "Renamed"),
    "已修改": ("已修改", "Modified"),
    "已删除": ("已刪除", "Deleted"),
    "判定全部": ("判定全部", "All verdicts"),
    "全部时间": ("全部時間", "All time"),
    "今天": ("今天", "Today"),
    "昨天": ("昨天", "Yesterday"),
    "天": ("天", "d"),
    "系统噪声 · 已折叠": ("系統雜訊 · 已摺疊", "System noise · collapsed"),
    "系统噪声": ("系統雜訊", "System noise"),
    "暂无变更记录": ("暫無變更記錄", "No changes"),
    "未选中文件": ("未選中檔案", "No file selected"),
    "在左侧列表点选一条记录": ("在左側列表點選一條記錄", "Pick a row on the left"),
    "点击右上角「立即扫描」开始建立基线":
        ("點擊右上角「立即掃描」開始建立基線", 'Click "Scan now" to build the baseline'),
    "基线已建立": ("基線已建立", "Baseline built"),
    "建立基线索引": ("建立基線索引", "Build baseline index"),
    "即将扫描…": ("即將掃描…", "Starting…"),
    "已开始扫描，右上角环形进度可随时点一下取消":
        ("已開始掃描，右上角環形進度可隨時點一下取消",
         "Scanning. Click the ring at top-right to cancel"),
    "回到概览": ("回到概覽", "Back to overview"),
    "进入后台监控": ("進入後台監控", "Monitoring in background"),

    # ══════════════════ 四、检查器 ══════════════════
    "文件 / 修改": ("檔案 / 修改", "File / Modified"),
    "文件 / ": ("檔案 / ", "File / "),
    "元数据": ("中繼資料", "Metadata"),
    "大小 / 变化": ("大小 / 變化", "Size / Change"),
    "大小": ("大小", "Size"),
    "修改时间": ("修改時間", "Modified"),
    "首次入库": ("首次入庫", "First indexed"),
    "首次出现": ("首次出現", "First seen"),
    "数字签名": ("數位簽章", "Signature"),
    "签名": ("簽章", "Signature"),
    "无签名": ("無簽章", "Unsigned"),
    "完整性校验 · SHA-256": ("完整性校驗 · SHA-256", "Integrity · SHA-256"),
    "未计算": ("未計算", "Not computed"),
    "变更时间线": ("變更時間軸", "Timeline"),
    "最近": ("最近", "recent"),
    "判定依据": ("判定依據", "Why this verdict"),
    "快捷操作": ("快速操作", "Quick actions"),
    "处理建议": ("處理建議", "Suggestions"),
    "处 理 建 议": ("處 理 建 議", "SUGGESTIONS"),
    "该文件还没有计算哈希": ("該檔案還沒有計算雜湊", "Hash not computed yet"),
    "SHA-256 已复制到剪贴板": ("SHA-256 已複製到剪貼簿", "SHA-256 copied"),
    "哈希一致": ("雜湊一致", "Hash matches"),
    "哈希不一致": ("雜湊不一致", "Hash differs"),
    "待校验": ("待校驗", "Unverified"),
    "校验失败": ("校驗失敗", "Check failed"),
    "确认正确": ("確認正確", "Looks right"),
    "稍后处理": ("稍後處理", "Later"),
    "人工确认": ("人工確認", "Confirmed by hand"),
    "手动加入": ("手動加入", "Added by hand"),
    "重扫比对": ("重掃比對", "Rescan compare"),
    "来源": ("來源", "Source"),
    "类型": ("類型", "Type"),
    "未判定": ("未判定", "Unjudged"),
    "已跳过": ("已跳過", "Skipped"),
    "已确认": ("已確認", "Confirmed"),
    "已标记重点": ("已標記重點", "Marked"),

    # ══════════════════ 五、待复核页 ══════════════════
    "按风险排序": ("按風險排序", "By risk"),
    "按时间排序": ("按時間排序", "By time"),
    "高危": ("高危", "High"),
    "提醒": ("提醒", "Warning"),
    "轻微": ("輕微", "Low"),
    "噪声": ("雜訊", "Noise"),
    "已忽略": ("已忽略", "Ignored"),
    "批量忽略": ("批量忽略", "Ignore all"),
    "全部确认": ("全部確認", "Confirm all"),
    "在待复核中检索": ("在待複核中檢索", "Search in review"),
    "没有待复核项": ("沒有待複核項", "Nothing to review"),
    "当前没有待复核项": ("目前沒有待複核項", "Nothing to review right now"),
    "当前筛选（高危 / 提醒 / 已忽略）下没有条目。":
        ("目前篩選（高危 / 提醒 / 已忽略）下沒有條目。",
         "No items under the current filter (high / warning / ignored)."),
    "普通路径的变更不进待复核，可在「变更概览」里查看。":
        ("普通路徑的變更不進待複核，可在「變更概覽」裡查看。",
         "Ordinary changes skip review; see them in Overview."),
    "复核完成后自动归档至时间轴":
        ("複核完成後自動歸檔至時間軸", "Archived to timeline once reviewed"),
    "已归档": ("已歸檔", "Archived"),
    "归档": ("歸檔", "Archive"),
    "暂无归档记录": ("暫無歸檔記錄", "No archived items"),
    "确认或忽略后的条目会出现在这里":
        ("確認或忽略後的條目會出現在這裡", "Confirmed or ignored items show up here"),
    "检索到的条目会实时出现在这里。":
        ("檢索到的條目會即時出現在這裡。", "Matched items appear here in real time."),
    "本轮风险分布": ("本輪風險分佈", "Risk breakdown"),
    "本 轮 风 险 分 布": ("本 輪 風 險 分 佈", "RISK BREAKDOWN"),
    "本轮配额": ("本輪配額", "Quota"),
    "本 轮 配 额": ("本 輪 配 額", "QUOTA"),
    "配额只限制打扰次数，不限制记录；超出的变更照常记入变更流。":
        ("配額只限制打擾次數，不限制記錄；超出的變更照常記入變更流。",
         "Quota only limits interruptions; extra changes still land in the stream."),
    "每轮打扰上限": ("每輪打擾上限", "Interrupt cap per round"),
    "第一次要把它看一遍": ("第一次要把它看一遍", "review it once first"),
    "近 14 天 复 核": ("近 14 天 複 核", "REVIEWED IN 14 DAYS"),
    "近 7 天": ("近 7 天", "last 7 d"),
    "选择范围": ("選擇範圍", "Select scope"),

    # ══════════════════ 六、设置页 ══════════════════
    "改动即时生效，无需重启": ("改動即時生效，無需重啟", "Applies immediately"),
    "修改后立即生效，无需重启": ("修改後立即生效，無需重啟", "Applies immediately"),
    "搜索设置项，如「间隔…": ("搜尋設定項，如「間隔…", 'Search settings, e.g. "interval"'),
    "扫描与频率": ("掃描與頻率", "Scan & frequency"),
    "名单管理": ("名單管理", "Lists"),
    "判定与复核": ("判定與複核", "Verdicts & review"),
    "哈希与索引": ("雜湊與索引", "Hash & index"),
    "占用与清理": ("佔用與清理", "Storage"),
    "主题与界面": ("主題與介面", "Theme & UI"),
    "通知": ("通知", "Notifications"),
    "当 前 配 置": ("當 前 設 定", "CURRENT CONFIG"),
    "当前配置": ("目前設定", "Current config"),
    "扫描间隔": ("掃描間隔", "Scan interval"),
    "扫描模式": ("掃描模式", "Scan mode"),
    "分级扫描": ("分級掃描", "Tiered scan"),
    "扫描内存软上限": ("掃描記憶體軟上限", "Memory soft cap"),
    "深度上限": ("深度上限", "Max depth"),
    "单轮上限": ("單輪上限", "Max round"),
    "CPU 上限": ("CPU 上限", "CPU cap"),
    "校验模式": ("校驗模式", "Verify mode"),
    "哈希算法": ("雜湊演算法", "Hash algorithm"),
    "哈希覆盖": ("雜湊覆蓋", "Hash coverage"),
    "未知项处理": ("未知項處理", "Unknown items"),
    "未知项": ("未知項", "Unknown"),
    "容量单位": ("容量單位", "Size unit"),
    "日志容量上限": ("日誌容量上限", "Log size cap"),
    "写日志": ("寫日誌", "Write log"),
    "历史记录": ("歷史記錄", "History"),
    "桌面通知": ("桌面通知", "Desktop notifications"),
    "主题": ("主題", "Theme"),
    "跟随系统": ("跟隨系統", "System"),
    "浅色": ("淺色", "Light"),
    "深色": ("深色", "Dark"),
    "明亮": ("明亮", "Bright"),
    "暗黑": ("暗黑", "Dark"),
    "深蓝": ("深藍", "Navy"),
    "暖沙": ("暖沙", "Sand"),
    "配色": ("配色", "Palette"),
    "界面缩放": ("介面縮放", "UI scale"),
    "高 DPI 支持": ("高 DPI 支援", "HiDPI"),
    "分组默认展开": ("分組預設展開", "Groups expanded"),
    "折叠预览条数": ("摺疊預覽條數", "Preview rows"),
    "界面字体": ("介面字體", "UI font"),
    "语言": ("語言", "Language"),
    "系统默认": ("系統預設", "System default"),
    "系统": ("系統", "System"),
    "（系统默认）": ("（系統預設）", "(system default)"),
    "(系统默认)": ("(系統預設)", "(system default)"),
    "（该字体不可用，已回退到系统默认）":
        ("（該字體不可用，已回退到系統預設）", "(font unavailable, using system default)"),
    "使用系统设置": ("使用系統設定", "Use system setting"),
    "简体中文": ("简体中文", "简体中文"),
    "繁體中文": ("繁體中文", "繁體中文"),
    "待译": ("待譯", "todo"),
    " 界面尚未翻译，当前仍按简体中文显示（选择已保存）":
        (" 介面尚未翻譯，目前仍按简体中文顯示（選擇已儲存）",
         " UI not translated yet; still showing Simplified Chinese (choice saved)"),
    "浏览…": ("瀏覽…", "Browse…"),
    "盘符…": ("磁碟…", "Drive…"),
    "选择目录": ("選擇目錄", "Pick folder"),
    "扫描根": ("掃描根", "Scan roots"),
    "没有匹配的设置项": ("沒有符合的設定項", "No matching settings"),
    "清空搜索框（×）可恢复全部条目。":
        ("清空搜尋框（×）可恢復全部條目。", "Clear the search box (×) to see all items."),
    "没有读到系统字体": ("沒有讀到系統字體", "No system fonts found"),
    "没读到系统字体列表，请检查系统字体库":
        ("沒讀到系統字體清單，請檢查系統字體庫", "Could not list system fonts"),
    "关闭": ("關閉", "Off"),
    "仅变化": ("僅變化", "Changed"),
    "全量": ("全量", "Full"),
    "灰名单": ("灰名單", "Grey"),
    "黑名单": ("黑名單", "Blocklist"),
    "忽略": ("忽略", "Ignore"),
    "按风险": ("按風險", "By risk"),
    "按时间": ("按時間", "By time"),
    "自动": ("自動", "Auto"),
    "手动": ("手動", "Manual"),
    "推荐": ("推薦", "Recommended"),
    "已启用": ("已啟用", "Enabled"),
    "已停用": ("已停用", "Disabled"),
    "无效": ("無效", "Invalid"),
    "值非法": ("值非法", "Value invalid"),
    "高危阈值": ("高危閾值", "High-risk threshold"),
    "预计剩余": ("預計剩餘", "ETA"),
    "已用时长": ("已用時長", "Elapsed"),
    "预估单轮耗时": ("預估單輪耗時", "Est. round time"),
    "已扫描文件": ("已掃描檔案", "Files scanned"),
    "初始化": ("初始化", "Init"),
    "其余": ("其餘", "Other"),
    "其它": ("其它", "Other"),
    "一致": ("一致", "Match"),
    "不一致": ("不一致", "Mismatch"),
    "尚未扫描": ("尚未掃描", "Not scanned"),
    "20 层": ("20 層", "20 levels"),
    "300 秒": ("300 秒", "300 s"),
    "10 分钟": ("10 分鐘", "10 min"),
    "0.1 秒": ("0.1 秒", "0.1 s"),

    # ══════════════════ 七、扫描页 ══════════════════
    "定时扫描已关闭": ("定時掃描已關閉", "Scheduled scan is off"),
    "已取消本轮扫描": ("已取消本輪掃描", "Scan cancelled"),
    "取消本轮": ("取消本輪", "Cancel round"),
    "后端未就绪": ("後端未就緒", "Backend not ready"),
    "取消": ("取消", "Cancel"),
    "暂停": ("暫停", "Pause"),

    # ══════════════════ 八、列表页 ══════════════════
    "没有匹配的条目": ("沒有符合的條目", "No matching items"),
    "搜索作用于全库（不是只搜当前这一页）。":
        ("搜尋作用於全庫（不是只搜目前這一頁）。",
         "Search covers the whole database, not just this page."),

    # ══════════════════ 九、报表页 ══════════════════
    "7 天": ("7 天", "7 d"),
    "14 天": ("14 天", "14 d"),
    "30 天": ("30 天", "30 d"),
    "变更趋势": ("變更趨勢", "Trend"),
    "判定分布": ("判定分佈", "Verdicts"),
    "总判定": ("總判定", "total"),
    "命中规则后会自动归类": ("命中規則後會自動歸類", "Grouped after rule match"),
    "跑一次扫描即可看到分层": ("跑一次掃描即可看到分層", "Run a scan to see the layers"),
    "去复核": ("去複核", "Review"),
    "判定来自规则命中与人工复核，可在「判定与复核」里调整":
        ("判定來自規則命中與人工複核，可在「判定與複核」裡調整",
         "Verdicts come from rules and manual review"),
    "热点目录": ("熱點目錄", "Top folders"),
    "近 7 天变更最多": ("近 7 天變更最多", "most changes in 7 d"),
    "按父目录前 4 段聚合 · 最多 5 项":
        ("按父目錄前 4 段聚合 · 最多 5 項", "Grouped by first 4 path segments, top 5"),
    "文件类型": ("檔案類型", "File types"),
    "按扩展名聚合 · 最多 6 项":
        ("按副檔名聚合 · 最多 6 項", "Grouped by extension, top 6"),
    "索引与存储": ("索引與儲存", "Index & storage"),
    "基线条目": ("基線條目", "Baseline rows"),
    "变更记录": ("變更記錄", "Change rows"),
    "已算哈希": ("已算雜湊", "Hashed"),
    "哈希总量": ("雜湊總量", "Hash bytes"),
    "报表数据来自本地索引的实时聚合，不上传任何内容。":
        ("報表資料來自本機索引的即時聚合，不上傳任何內容。",
         "Reports come from the local index; nothing is uploaded."),
    "暂无判定数据": ("暫無判定資料", "No verdict data"),
    "暂无目录数据": ("暫無目錄資料", "No folder data"),
    "暂无类型数据": ("暫無類型資料", "No type data"),
    "该时段没有变更记录": ("該時段沒有變更記錄", "No changes in this period"),

    # ══════════════════ 十、提示 / Toast ══════════════════
    "未命名": ("未命名", "Untitled"),
    "操作失败": ("操作失敗", "Operation failed"),
    "操作失败：": ("操作失敗：", "Operation failed: "),
    "导入失败": ("匯入失敗", "Import failed"),
    "导出失败": ("匯出失敗", "Export failed"),
    "导出失败：": ("匯出失敗：", "Export failed: "),
    "读取配置失败": ("讀取設定失敗", "Failed to read config"),
    "写入失败": ("寫入失敗", "Write failed"),
    "已保存：": ("已儲存：", "Saved: "),
    "未保存：": ("未儲存：", "Not saved: "),
    "已导出到 ": ("已匯出到 ", "Exported to "),
    "设置已导出：": ("設定已匯出：", "Settings exported: "),
    "文件已不存在：": ("檔案已不存在：", "File no longer exists: "),
    "扫描根已切换到 ": ("掃描根已切換到 ", "Scan root switched to "),
    "，下一轮扫描生效": ("，下一輪掃描生效", ", applies next scan"),
    "，原有 ": ("，原有 ", ", kept "),
    "（白名单/规则列表已刷新）":
        ("（白名單/規則清單已刷新）", " (whitelist and rules refreshed)"),
    "界面字体已切换为 ": ("介面字體已切換為 ", "UI font switched to "),
    "系统里没有「": ("系統裡沒有「", "System has no \""),
    "」，已回退到 ": ("」，已回退到 ", "\", fell back to "),
    "」以处理 ": ("」以處理 ", "\" for "),
    "」的设置。": ("」的設定。", "\" settings."),
    "界面语言：简体中文": ("介面語言：简体中文", "Language: Simplified Chinese"),
    "界面语言：跟随系统（当前 ": ("介面語言：跟隨系統（目前 ", "Language: system ("),
    "报表时间窗：": ("報表時間窗：", "Report window: "),
    "筛选目录：": ("篩選目錄：", "Filter folder: "),
    "筛选类型：": ("篩選類型：", "Filter type: "),
    "占 ": ("佔 ", ""),
    "▼ 还有 ": ("▼ 還有 ", "▼ "),
    "项，滚轮继续": ("項，滾輪繼續", " more, scroll"),
    "已确认 ": ("已確認 ", "Confirmed "),
    "已忽略 ": ("已忽略 ", "Ignored "),
    "已暂缓 ": ("已暫緩 ", "Deferred "),
    "项暂缓的待复核": ("項暫緩的待複核", " deferred"),
    "已恢复 ": ("已恢復 ", "Restored "),
    "已追加 ": ("已追加 ", "Added "),
    "已为 ": ("已為 ", "Already "),
    "再点一次「": ("再點一次「", "Click again: \""),
    "已单独显示该条目（其余白名单项仍折叠）":
        ("已單獨顯示該條目（其餘白名單項仍摺疊）", "Showing this row only"),
    "已重新折叠该条目": ("已重新摺疊該條目", "Collapsed again"),
    "已折叠白名单命中项": ("已摺疊白名單命中項", "Whitelisted rows collapsed"),
    "已显示全部变更（含白名单）":
        ("已顯示全部變更（含白名單）", "Showing all changes, including whitelisted"),
    "再点一次该 chip 可取消筛选。":
        ("再點一次該 chip 可取消篩選。", "Click the chip again to clear the filter."),
    "下次扫描 %02lld:%02lld": ("下次掃描 %02lld:%02lld", "Next scan %02lld:%02lld"),
    "下次扫描 %lld时%02lld分":
        ("下次掃描 %lld時%02lld分", "Next scan in %lldh %02lldm"),
    "数据全部落在软件根，卸载 = 删目录；回收只压缩内存与缓存，不删记录。":
        ("資料全部落在軟體根，卸載 = 刪目錄；回收只壓縮記憶體與快取，不刪記錄。",
         "All data stays in the app folder; freeing memory never deletes records."),
    "路径不存在": ("路徑不存在", "path missing"),
    "扩展名不符": ("副檔名不符", "extension mismatch"),
    "未提供原因": ("未提供原因", "no reason given"),
    "新/可执行": ("新/可執行", "new/executable"),

    # ══════════════════ 十一、碎片（前/后缀） ══════════════════
    " 天": (" 天", " d"),
    " 项": (" 項", " items"),
    " 项）": (" 項）", " items)"),
    " 项失败）": (" 項失敗）", " failed)"),
    " 个）": (" 個）", " folders)"),
    " 个目录": (" 個目錄", " folders"),
    " 个目录保留": (" 個目錄保留", " folders kept"),
    "0 项": ("0 項", "0 items"),
    "白名单 0 项": ("白名單 0 項", "Whitelist 0"),
    "白名单 ": ("白名單 ", "Whitelist "),
    "白名单折叠 ": ("白名單摺疊 ", "Whitelist collapsed "),
    "、": ("、", ", "),
    "\n源文件：": ("\n源檔案：", "\nSource: "),
    "---- 跳过明细 ----\n": ("---- 跳過明細 ----\n", "---- skipped detail ----\n"),
    " 个文件建立基线。之后每轮只比对差异，不再整盘重扫。":
        (" 個檔案建立基線。之後每輪只比對差異，不再整盤重掃。",
         " files into the baseline. Later rounds only diff, no full rescan."),
    " 个文件建立基线快照。这一遍只读不写，不会改动任何文件。":
        (" 個檔案建立基線快照。這一遍只讀不寫，不會改動任何檔案。",
         " files into a baseline snapshot. This pass only reads."),
    " MB（上限 1.5 GB）": (" MB（上限 1.5 GB）", " MB (cap 1.5 GB)"),
    " 项（10 秒内有效）": (" 項（10 秒內有效）", " items (valid 10 s)"),
    " 项（本次运行内不显示，可点「已暂缓」恢复）":
        (" 項（本次執行內不顯示，可點「已暫緩」恢復）",
         " items (hidden this session; click Deferred to restore)"),

    # ══════════════════ 十二、参数化模板（fmtf / snprintf） ══════════════════
    "近 %d 天变更分布 · 本地索引实时聚合":
        ("近 %d 天變更分佈 · 本機索引即時聚合", "%d-day distribution · live local index"),
    "统计口径：changes 表 · 最近 %d 天 · %s 条":
        ("統計口徑：changes 表 · 最近 %d 天 · %s 條",
         "Scope: changes table · last %d days · %s rows"),
    "%d 天前": ("%d 天前", "%d d ago"),
    "%d 项待处理 · 其中 %d 项高危":
        ("%d 項待處理 · 其中 %d 項高危", "%d pending · %d high risk"),
    "确认全部 %d 项？": ("確認全部 %d 項？", "Confirm all %d items?"),
    "确认忽略 %d 项？": ("確認忽略 %d 項？", "Ignore %d items?"),
    "显示更多 %d 项": ("顯示更多 %d 項", "Show %d more"),
    "  … +%d 条": ("  … +%d 條", "  … +%d more"),
    "判定:%s": ("判定:%s", "Verdict: %s"),
    "%d 月 %d 日": ("%d 月 %d 日", "%d/%d"),
    "最近 %02d:%02d": ("最近 %02d:%02d", "recent %02d:%02d"),
    "%.1f秒": ("%.1f秒", "%.1fs"),
    "剩余 %s / 共 %s": ("剩餘 %s / 共 %s", "%s left / %s total"),
    "容量未知": ("容量未知", "capacity unknown"),
    "已暂缓 %d ↺": ("已暫緩 %d ↺", "%d deferred ↺"),
    "/ 每轮上限 %d 条": ("/ 每輪上限 %d 條", "/ cap %d per round"),
    "为 什 么 是 这 %d 条": ("為 什 麼 是 這 %d 條", "WHY THESE %d"),
    "最早一条已堆积 %d 小时": ("最早一條已堆積 %d 小時", "oldest pending %d h"),
    "共 %lld 条 · 第 %lld-%lld 条": ("共 %lld 條 · 第 %lld-%lld 條", "%lld rows · %lld-%lld"),
    "第 %d / %d 步": ("第 %d / %d 步", "Step %d / %d"),
    "正在计算文件哈希… 已算 %lld 个":
        ("正在計算檔案雜湊… 已算 %lld 個", "Hashing… %lld done"),
    "%d 天柱状合计 %s 条（不含改名）· 峰值 %s":
        ("%d 天柱狀合計 %s 條（不含改名）· 峰值 %s",
         "%d-day total %s (excl. renames) · peak %s"),
    "共 %s 条": ("共 %s 條", "%s total"),
    "占 %s": ("佔 %s", "%s"),
    "较上期 —": ("較上期 —", "vs prev —"),
    "较上期 %+.0f%%": ("較上期 %+.0f%%", "vs prev %+.0f%%"),

    # ══════════════════ 十三、设置项说明（长句） ══════════════════
    "两次全量扫描之间的等待时间（秒）":
        ("兩次全量掃描之間的等待時間（秒）", "Seconds between full scans"),
    "常用目录高频扫描，其余低频":
        ("常用目錄高頻掃描，其餘低頻", "Hot folders scanned more often"),
    "扫描期间允许突破的私有提交上限":
        ("掃描期間允許突破的私有提交上限", "Private-commit cap allowed during scans"),
    "目录递归最大深度": ("目錄遞迴最大深度", "Max recursion depth"),
    "单轮扫描最长耗时（秒），超时提前结束遍历但已扫内容仍落库":
        ("單輪掃描最長耗時（秒），逾時提前結束遍歷但已掃內容仍落庫",
         "Max seconds per round; scanned items are still saved on timeout"),
    "扫描线程占用上限（百分比）":
        ("掃描執行緒佔用上限（百分比）", "CPU cap for the scan thread (%)"),
    "点「浏览…」选择目录（多行用 Ctrl+Enter）":
        ("點「瀏覽…」選擇目錄（多行用 Ctrl+Enter）", "Click Browse… to pick folders (Ctrl+Enter for more)"),
    "配置目录出现新的 .ini 文件":
        ("設定目錄出現新的 .ini 檔案", "New .ini file in a config folder"),
    "命中白名单的变更不再进入复核队列":
        ("命中白名單的變更不再進入複核佇列", "Whitelisted changes skip the review queue"),
    "命中即进入复核队列。": ("命中即進入複核佇列。", "Match goes to the review queue."),
    "命中即折叠，不进复核。": ("命中即摺疊，不進複核。", "Match is collapsed, not reviewed."),
    "按匹配模式给变更打风险级别；停用的规则不参与判定":
        ("按匹配模式給變更打風險級別；停用的規則不參與判定",
         "Score changes by match pattern; disabled rules are skipped"),
    "阈值 ≥80 高危 · 60-79 提醒 · <60 记录":
        ("閾值 ≥80 高危 · 60-79 提醒 · <60 記錄", "≥80 high · 60-79 warning · <60 logged"),
    "目录敏感度 × 变更类型 × 签名状态 打分":
        ("目錄敏感度 × 變更類型 × 簽章狀態 打分", "Folder sensitivity × change type × signature"),
    "打分 ≥ 该值判定为高危。": ("打分 ≥ 該值判定為高危。", "Scores at or above this are high risk."),
    "高危变更弹系统通知。": ("高危變更彈系統通知。", "Notify on high-risk changes."),
    "每轮最多推多少条。": ("每輪最多推多少條。", "Max items pushed per round."),
    "跟随系统缩放；关闭则强制 100%（界面变小、显示更多内容）。":
        ("跟隨系統縮放；關閉則強制 100%（介面變小、顯示更多內容）。",
         "Follow system scaling; off forces 100%."),
    "关闭则列表按分组收起（推荐，一屏能看到更多组）":
        ("關閉則列表按分組收起（推薦，一屏能看到更多組）",
         "Off collapses groups (recommended, fits more on screen)"),
    "折叠时每组先露几行（0 = 完全收起，只剩「显示更多」）":
        ("摺疊時每組先露幾行（0 = 完全收起，只剩「顯示更多」）",
         "Rows shown per collapsed group (0 = fully collapsed)"),
    "整体缩放（文字与控件同比例），100 为原始大小":
        ("整體縮放（文字與控件同比例），100 為原始大小",
         "Overall scale, 100 = original size"),
    "超过上限时按日期删最旧文件，当天文件永不删。":
        ("超過上限時按日期刪最舊檔案，當天檔案永不刪。",
         "Oldest logs are deleted past the cap; today's is kept"),
    "关闭后一条都不写（包括错误日志）。":
        ("關閉後一條都不寫（包括錯誤日誌）。", "Off writes nothing, including errors."),
    "SHA-256 与 xxHash 双档。": ("SHA-256 與 xxHash 雙檔。", "SHA-256 or xxHash."),
    "本地 SQLite 索引的实时统计，全部数据在软件根 data\\ 下":
        ("本機 SQLite 索引的即時統計，全部資料在軟體根 data\\ 下",
         "Live local SQLite stats; all data lives under data\\\\"),
    "索引尚未建立。": ("索引尚未建立。", "Index not built yet."),
    "扫描范围未设置": ("掃描範圍未設定", "No scan scope set"),
    "正在枚举根目录…": ("正在列舉根目錄…", "Enumerating roots…"),
    "正在为 ": ("正在為 ", "Indexing "),
    "正在建立基线快照。这一遍只读不写，不会改动任何文件。":
        ("正在建立基線快照。這一遍只讀不寫，不會改動任何檔案。",
         "Building the baseline snapshot. Read-only pass."),
    "往后每轮只需比对差异，通常 11 秒完成。":
        ("往後每輪只需比對差異，通常 11 秒完成。",
         "Later rounds only diff; usually ~11 s"),
    "点右上角「收起」回到概览，或直接关掉这个页面。":
        ("點右上角「收起」回到概覽，或直接關掉這個頁面。",
         "Click Collapse at top-right or close this page."),
    "还没有建立基线。建立基线后，高危与提醒级变更会出现在这里。":
        ("還沒有建立基線。建立基線後，高危與提醒級變更會出現在這裡。",
         "No baseline yet. High and warning changes will appear here."),
    "还没有判定规则。规则由黑名单/学习生成，也可以在设置里手动调整。":
        ("還沒有判定規則。規則由黑名單/學習生成，也可以在設定裡手動調整。",
         "No rules yet. They come from the blocklist/learning, or edit in Settings."),
    "归档为空：暂时没有已处理的历史变更。":
        ("歸檔為空：暫時沒有已處理的歷史變更。", "Archive is empty."),
    "名单为空：在待复核页点「加入白名单」会出现在这里。":
        ("名單為空：在待複核頁點「加入白名單」會出現在這裡。",
         "Empty. Click Add to whitelist in Review."),
    "已确认、已忽略或判定为噪声的变更记录":
        ("已確認、已忽略或判定為雜訊的變更記錄",
         "Changes you confirmed, ignored, or marked as noise"),
    "本轮变更都在白名单内，或未触及高危/提醒规则。":
        ("本輪變更都在白名單內，或未觸及高危/提醒規則。",
         "All changes are whitelisted or matched no high/warning rule."),
    "本轮 4 条全部来自监控名单或首见类型":
        ("本輪 4 條全部來自監控名單或首見類型",
         "All 4 this round come from the watchlist or first-seen types"),
    "同类已折叠 1,088 项": ("同類已摺疊 1,088 項", "1,088 similar collapsed"),
    "今日 377 项": ("今日 377 項", "377 today"),
    "导出设置（全版本兼容）": ("匯出設定（全版本相容）", "Export settings (all versions)"),
    "导入设置（按 key 合并，未知/无效项自动跳过）":
        ("匯入設定（按 key 合併，未知/無效項自動跳過）",
         "Import settings (merged by key, unknown items skipped)"),
    "文件里没有可导入的设置项": ("檔案裡沒有可匯入的設定項", "No importable settings in the file"),
    "不是合法的设置文件（JSON 解析失败或根节点不是对象）":
        ("不是合法的設定檔（JSON 解析失敗或根節點不是物件）",
         "Not a valid settings file (bad JSON or root is not an object)"),
    "保存失败（值不合法？）": ("儲存失敗（值不合法？）", "Save failed (invalid value?)"),
    "后端返回的配置为空": ("後端傳回的設定為空", "Backend returned empty settings"),
    "后端未就绪，无法读取配置": ("後端未就緒，無法讀取設定", "Backend not ready, cannot read settings"),
    "后端初始化失败（错误码 ": ("後端初始化失敗（錯誤碼 ", "Backend init failed (code "),
    "无法打开文件：": ("無法開啟檔案：", "Cannot open file: "),
    "无法写入文件（路径不可写？）：":
        ("無法寫入檔案（路徑不可寫？）：", "Cannot write file (path not writable?): "),
    "文件过大（>4MB），已中止": ("檔案過大（>4MB），已中止", "File too large (>4MB), aborted"),
    "尚未计算 · 当前哈希策略未覆盖该文件":
        ("尚未計算 · 目前雜湊策略未覆蓋該檔案", "Not computed · hash policy skips this file"),
    "哈希重算 · 三元组同时更新":
        ("雜湊重算 · 三元組同時更新", "Hash recomputed · triple updated"),
    "三元组校验通过：size / mtime / hash 与哈希库记录一致，内容未被替换。\n":
        ("三元組校驗通過：size / mtime / hash 與雜湊庫記錄一致，內容未被替換。\n",
         "Triple check passed: size/mtime/hash match; content not swapped.\n"),
    "命中黑名单。该目录被标记为「重点资产」，任何写入都会进入复核队列。\n":
        ("命中黑名單。該目錄被標記為「重點資產」，任何寫入都會進入複核佇列。\n",
         "Blocklisted. This folder is a key asset; any write goes to review.\n"),
    "签名与官方一致，建议加白名单避免重复打扰。":
        ("簽章與官方一致，建議加白名單避免重複打擾。",
         "Signature matches the vendor; whitelist it to stop repeat alerts."),
    "无签名 + 出现在驱动目录，建议先确认来源再决定。":
        ("無簽章 + 出現在驅動目錄，建議先確認來源再決定。",
         "Unsigned and in a driver folder; verify the source first."),
    "可执行文件新增 · 名称与已知安装包相似":
        ("可執行檔新增 · 名稱與已知安裝包相似",
         "New executable · name resembles a known installer"),
    "系统驱动目录出现未签名文件":
        ("系統驅動目錄出現未簽章檔案", "Unsigned file in a system driver folder"),
    "重点文件在非工作时间被改写":
        ("重點檔案在非工作時間被改寫", "Key file rewritten outside working hours"),
    "配置目录出现新的 .ini 文件":
        ("設定目錄出現新的 .ini 檔案", "New .ini file in a config folder"),
    "按风险排序 ⌄": ("按風險排序 ⌄", "By risk ⌄"),
    "按时间排序 ⌄": ("按時間排序 ⌄", "By time ⌄"),
    "已修改 / 黑名单命中": ("已修改 / 黑名單命中", "Modified / blocklisted"),
    "修改 · 内容被改写，大小 +48 KB": ("修改 · 內容被改寫，大小 +48 KB", "Modified · content rewritten, +48 KB"),
    "加入监控名单 · 强制免校验": ("加入監控名單 · 強制免校驗", "Add to watchlist · skip verification"),
    "进程内存（工作集）": ("處理程序記憶體（工作集）", "Working set"),
    "进程内存（提交）": ("處理程序記憶體（提交）", "Private commit"),
    "搜索设置项，如「间隔」「哈希」":
        ("搜尋設定項，如「間隔」「雜湊」", 'Search settings, e.g. "interval" "hash"'),
    "使用系统设置（": ("使用系統設定（", "Use system setting ("),
    " 基线": (" 基線", " baseline"),
    "基线": ("基線", "Baseline"),
    " 项，滚轮继续": (" 項，滾輪繼續", " more, scroll"),
    " 项暂缓的待复核": (" 項暫緩的待複核", " deferred"),
    "（已单独显示 ": ("（已單獨顯示 ", "(showing only "),
    "」的待复核项。": ("」的待複核項。", "\" review items."),
    "当前分组里没有包含「": ("目前分組裡沒有包含「", "No item in this group matches \""),
    "没有路径包含「": ("沒有路徑包含「", "No path contains \""),
    "白名单已展开": ("白名單已展開", "Whitelist expanded"),
    " 白": (" 白", " whitelisted"),
    " 黑": (" 黑", " blocklisted"),
    " 灰": (" 灰", " grey"),
    " 新": (" 新", " new"),
    " 改": (" 改", " modified"),
    " 加": (" 加", " added"),
    " 中": (" 中", " mid"),
    " 高": (" 高", " high"),
    " 低": (" 低", " low"),
    " 轻": (" 輕", " low"),
    " 确": (" 確", " confirmed"),
    " 扫": (" 掃", " scanned"),
    " 略": (" 略", " skipped"),
    " 变": (" 變", " changed"),
    " 噪": (" 噪", " noise"),
    " 基": (" 基", " base"),
    " 黑名单": (" 黑名單", " blocklist"),
    "按 key 合并：未知项跳过 / 文件缺失项保持当前值 / 路径不存在跳过；":
        ("按 key 合併：未知項跳過 / 檔案缺失項保持目前值 / 路徑不存在跳過；",
         "Merge by key: unknown skipped / missing kept / bad path skipped;"),

    # ══════════════════ 十四、收尾（单字碎片 + 真实文案） ══════════════════
    # 单字碎片：源码里是按字符逐字画的（如"白/黑/灰"风险标记），
    # 这里给单字映射，繁体/英文都能对上
    "白": ("白", "W"),
    "黑": ("黑", "B"),
    "灰": ("灰", "G"),
    "新": ("新", "N"),
    "改": ("改", "M"),
    "加": ("加", "A"),
    "中": ("中", "M"),
    "高": ("高", "H"),
    "轻": ("輕", "L"),
    "确": ("確", "C"),
    "扫": ("掃", "S"),
    "略": ("略", "-"),
    "变": ("變", "C"),
    "噪": ("噪", "N"),
    "基": ("基", "B"),

    # 类型标签（"exe 类型" 这类，是给用户看的分类名）
    "exe 类型": ("exe 類型", "exe"),
    "sys 类型": ("sys 類型", "sys"),
    "ini 类型": ("ini 類型", "ini"),
    "xlsx 类型": ("xlsx 類型", "xlsx"),

    # 真实文案
    "−6.7% 对比昨日": ("−6.7% 對比昨日", "−6.7% vs yesterday"),
    "−2.2% 对比昨日": ("−2.2% 對比昨日", "−2.2% vs yesterday"),
    "明亮 / 暗黑 / 跟随系统。": ("明亮 / 暗黑 / 跟隨系統。", "Bright / Dark / System."),
    "写进程 EXCEL.EXE": ("寫入程序 EXCEL.EXE", "Writer EXCEL.EXE"),
    "Windows Update 缓存写入": ("Windows Update 快取寫入", "Windows Update cache write"),
    "同轮进入导出 · 来自 Excel 写入": ("同輪進入匯出 · 來自 Excel 寫入", "Same round · written by Excel"),
    "哈希一致、由 Excel 写入，可确认正确。":
        ("雜湊一致、由 Excel 寫入，可確認正確。", "Hash matches, written by Excel — looks right."),
    "门店SI定稿.ai": ("門店SI定稿.ai", "store-SI-final.ai"),
    "门店SI定稿_v2.ai": ("門店SI定稿_v2.ai", "store-SI-final_v2.ai"),
    "历史报价单.pdf": ("歷史報價單.pdf", "quote-history.pdf"),
    "示例科技_季度复盘.pptx": ("示例科技_季度復盤.pptx", "sample-qbr.pptx"),
    "会议纪要-02月第4周.docx": ("會議紀要-02月第4週.docx", "minutes-02w4.docx"),
    "会议纪要-03月第1周.docx": ("會議紀要-03月第1週.docx", "minutes-03w1.docx"),
    "合同_终版_v3.pdf → 合同_终版_v4.pdf":
        ("合約_終版_v3.pdf → 合約_終版_v4.pdf", "contract_v3.pdf → contract_v4.pdf"),
    "导入完成：应用 %d 项；跳过 %d 项（未知 %d / 非法 %d / 路径不存在 %d）":
        ("匯入完成：套用 %d 項；跳過 %d 項（未知 %d / 非法 %d / 路徑不存在 %d）",
         "Import done: %d applied, %d skipped (%d unknown / %d invalid / %d missing path)"),
    "哈希库 %s        索引 %lld MB · WAL":
        ("雜湊庫 %s        索引 %lld MB · WAL", "Hash DB %s        Index %lld MB · WAL"),
    "基线 %s 条        上轮 %.1f s        跳过 %lld 轮        待复核 %lld        ":
        ("基線 %s 條        上輪 %.1f s        跳過 %lld 輪        待複核 %lld        ",
         "Baseline %s        last %.1f s        skipped %lld        review %lld        "),

    # ══════════════════ 十五、含反斜杠/换行的字面量（用 raw 字符串） ══════════════════
    # 这些键在源码里带 `\n` `\\` `\0` 转义，必须用 r"" 原样写，否则 Python 会再转义一层、对不上。
    r"\n源文件：": (r"\n源檔案：", r"\nSource: "),
    r"---- 跳过明细 ----\n": (r"---- 跳過明細 ----\n", r"---- skipped ----\n"),
    r"三元组校验通过：size / mtime / hash 与哈希库记录一致，内容未被替换。\n":
        (r"三元組校驗通過：size / mtime / hash 與雜湊庫記錄一致，內容未被替換。\n",
         r"Triple check passed: size/mtime/hash match.\n"),
    r"命中黑名单。该目录被标记为「重点资产」，任何写入都会进入复核队列。\n":
        (r"命中黑名單。該目錄被標記為「重點資產」，任何寫入都會進入複核佇列。\n",
         r"Blocklisted. Any write goes to review.\n"),
    r"本地 SQLite 索引的实时统计，全部数据在软件根 data\\ 下":
        (r"本機 SQLite 索引的即時統計，全部資料在軟體根 data\\ 下",
         r"Live local SQLite stats; data lives under data\\"),
    r"<软件根>\\…": (r"<軟體根>\\…", r"<app folder>\\…"),
    "CSV 文件\0*.csv\0JSON 文件\0*.json\0":
        ("CSV 檔案\0*.csv\0JSON 檔案\0*.json\0", "CSV files\0*.csv\0JSON files\0*.json\0"),
    "PanTrace 设置文件\0*.json\0所有文件\0*.*\0":
        ("PanTrace 設定檔\0*.json\0所有檔案\0*.*\0", "PanTrace settings\0*.json\0All files\0*.*\0"),

    # ══════════════════ 十六、补充（截图复查发现的漏译） ══════════════════
    "（无扩展名）": ("（無副檔名）", "(no extension)"),
    "其他": ("其他", "Other"),
    "未判定": ("未判定", "Unjudged"),
    "已判定": ("已判定", "Judged"),
    "判定中": ("判定中", "Judging"),
    "高危项": ("高危項", "high"),
    "提醒项": ("提醒項", "warnings"),
    "白名单项": ("白名單項", "whitelisted"),
    "噪声项": ("雜訊項", "noise"),
    # ══════════════ 二十二、检查器「判定依据」的 demo 兜底文案 ══════════════
    # 来自 cpp/screen_overview.cpp 04 段：detail.reason 为空时的演示文本。
    "命中黑名单。该目录被标记为「重点资产」，任何写入都会进入复核队列。":
        ("命中黑名單。該目錄被標記為「重點資產」，任何寫入都會進入複核佇列。",
         "Blocklisted. This folder is a key asset; any write goes to the review queue."),
    "三元组校验通过：size / mtime / hash 与哈希库记录一致，内容未被替换。":
        ("三元組校驗通過：size / mtime / hash 與雜湊庫記錄一致，內容未被替換。",
         "Triple check passed: size / mtime / hash match; content was not swapped."),
    "同一进程写入，与 09:18 的「供应商_华南区.xlsx」来自同一 Excel 实例。":
        ("同一行程寫入，與 09:18 的「供應商_華南區.xlsx」來自同一 Excel 實例。",
         "Same process wrote it, same Excel instance as supplier_south_0903.xlsx at 09:18."),
}

# 有意不翻译的：纯语言名（自身就是那个语言写法）、纯符号、字体名
KEEP_AS_IS = {
    "简体中文", "繁體中文", "English",
    "PanTrace", "Noto Sans CJK (内置)",
    "—", "·", "/", "%",
}
