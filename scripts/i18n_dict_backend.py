# 后端（Rust）下发文案的翻译
#
# 为什么单独一个文件：
#   设置页每行的「标题 / 说明」不是 C++ 字面量，而是 Rust catalog 通过 FFI
#   以 JSON 下发的（见 rust/src/settings.rs 的 d!/de!/dr! 宏第 5、6 个参数）。
#   C++ 侧扫不到这些串，所以 gen_i18n.py 会合并本文件，把它们也编进词条表。
#
# 维护方式与 i18n_dict.py 完全一致：改这里 → 重跑 gen_i18n.py。
#
# 键必须与 Rust 里的中文**逐字节一致**（含全角括号、空格、反斜杠）。

DICT = {
    # ══════════════ 扫描与频率 ══════════════
    "扫描间隔": ("掃描間隔", "Scan interval"),
    "两次全量扫描之间的等待时间（秒）": ("兩次全量掃描之間的等待時間（秒）", "Seconds between full scans"),
    "分级扫描": ("分級掃描", "Tiered scan"),
    "常用目录高频扫描，其余低频": ("常用目錄高頻掃描，其餘低頻", "Hot folders scanned more often"),
    "并发扫描数": ("並發掃描數", "Concurrent scans"),
    "固定为 1（SQLite 单写者 + 全局互斥），不可改":
        ("固定為 1（SQLite 單寫者 + 全域互斥），不可改", "Fixed at 1 (single SQLite writer), not editable"),
    "跳过重解析点": ("跳過重解析點", "Skip reparse points"),
    "为 true 时不把目录联接收进基线，避免绕圈与假变更":
        ("為 true 時不把目錄聯結收進基線，避免繞圈與假變更",
         "When true, junctions are excluded from the baseline"),
    "扫描内存软上限": ("掃描記憶體軟上限", "Scan memory soft cap"),
    "扫描期间允许突破的私有提交上限":
        ("掃描期間允許突破的私有提交上限", "Private-commit cap allowed during scans"),
    "深度上限": ("深度上限", "Max depth"),
    "目录递归最大深度": ("目錄遞迴最大深度", "Max recursion depth"),
    "单轮上限": ("單輪上限", "Max round time"),
    "单轮扫描最长耗时（秒），超时提前结束遍历但已扫内容仍落库":
        ("單輪掃描最長耗時（秒），逾時提前結束遍歷但已掃內容仍落庫",
         "Max seconds per round; scanned items are still saved on timeout"),
    "CPU 上限": ("CPU 上限", "CPU cap"),
    "扫描线程占用上限（百分比）": ("掃描執行緒佔用上限（百分比）", "CPU cap for the scan thread (%)"),
    "扫描根": ("掃描根", "Scan roots"),
    "默认只扫常用目录（可多行）；填 C:\\\\ 可整盘扫描":
        ("預設只掃常用目錄（可多行）；填 C:\\\\ 可整盤掃描",
         "Defaults to common folders (one per line); use C:\\\\ for a full disk"),
    "跳过易变条目": ("跳過易變條目", "Skip unstable entries"),
    "本轮被修改的条目不参与上报": ("本輪被修改的條目不參與上報", "Entries changed this round are not reported"),
    "批次大小": ("批次大小", "Batch size"),
    "每批落库的条目数，越小内存峰值越低、事务次数越多":
        ("每批落庫的條目數，越小記憶體峰值越低、事務次數越多",
         "Rows per transaction; smaller lowers peak memory"),

    # ══════════════ 哈希与索引 ══════════════
    "校验模式": ("校驗模式", "Verify mode"),
    "关闭 / 仅变化文件 / 全量": ("關閉 / 僅變化檔案 / 全量", "Off / Changed only / Full"),
    "大文件阈值": ("大檔案閾值", "Large-file threshold"),
    "超过此大小只算首尾各 64MB（MB）":
        ("超過此大小只算首尾各 64MB（MB）", "Above this size only head/tail 64MB are hashed"),
    "哈希线程数": ("雜湊執行緒數", "Hash threads"),
    "线程池大小，改动需重启": ("執行緒池大小，改動需重啟", "Thread pool size; restart required"),
    "校验数字签名": ("校驗數位簽章", "Verify signatures"),
    "对可执行文件验证 Authenticode 签名":
        ("對可執行檔驗證 Authenticode 簽章", "Verify Authenticode signatures on executables"),
    "哈希算法": ("雜湊演算法", "Hash algorithm"),
    "固定 SHA-256（唯一实现，改此项无效）":
        ("固定 SHA-256（唯一實作，改此項無效）", "SHA-256 only (this field is ignored)"),
    "大文件取样": ("大檔案取樣", "Large-file sampling"),
    "首尾各取多少 MB": ("首尾各取多少 MB", "Head/tail sample size in MB"),
    "读取时校验": ("讀取時校驗", "Verify on open"),
    "打开文件时重新计算哈希": ("開啟檔案時重新計算雜湊", "Recompute the hash when a file is opened"),
    "哈希保留天数": ("雜湊保留天數", "Hash retention (days)"),
    "超过天数的哈希值清理": ("超過天數的雜湊值清理", "Hashes older than this are purged"),
    "重算策略": ("重算策略", "Recompute policy"),
    "自动 / 手动": ("自動 / 手動", "Auto / Manual"),
    "并发哈希数": ("並發雜湊數", "Concurrent hashes"),
    "同时进行的哈希任务数": ("同時進行的雜湊任務數", "Number of hashing jobs at once"),
    "未变化不重算": ("未變化不重算", "Skip unchanged"),
    "依赖 (size,mtime) 三元组判断": ("依賴 (size,mtime) 三元組判斷", "Uses the (size, mtime) triple"),

    # ══════════════ 判定与复核 ══════════════
    "信任系统目录": ("信任系統目錄", "Trust system folders"),
    "Windows 目录下默认信任": ("Windows 目錄下預設信任", "Trusted by default under Windows"),
    "启用黑名单": ("啟用黑名單", "Enable blocklist"),
    "命中黑名单的路径优先复核": ("命中黑名單的路徑優先複核", "Blocklisted paths are reviewed first"),
    "黑名单路径": ("黑名單路徑", "Blocklist paths"),
    "支持 * 通配，逗号分隔": ("支援 * 通配，逗號分隔", "Supports * wildcards, comma separated"),
    "黑名单扫描间隔": ("黑名單掃描間隔", "Blocklist scan interval"),
    "对黑名单目录的额外扫描频率（秒）":
        ("對黑名單目錄的額外掃描頻率（秒）", "Extra scan frequency for blocklisted folders (s)"),
    "强制哈希": ("強制雜湊", "Force hash"),
    "黑名单命中项必定算哈希": ("黑名單命中項必定算雜湊", "Blocklisted items are always hashed"),
    "新增即提醒": ("新增即提醒", "Alert on new"),
    "黑名单目录新增文件立即进待复核":
        ("黑名單目錄新增檔案立即進待複核", "New files in blocklisted folders go straight to review"),
    "规则上限": ("規則上限", "Rule cap"),
    "黑名单最多条目数": ("黑名單最多條目數", "Max blocklist entries"),
    "自动学习": ("自動學習", "Auto learn"),
    "从复核结果自动生成规则": ("從複核結果自動生成規則", "Generate rules from review results"),
    "启用学习": ("啟用學習", "Enable learning"),
    "从人工复核中学习判定": ("從人工複核中學習判定", "Learn verdicts from manual review"),
    "自动应用学习结果": ("自動套用學習結果", "Auto-apply learned rules"),
    "危险：学习结果直接生效，不再人工确认":
        ("危險：學習結果直接生效，不再人工確認",
         "Risky: learned rules take effect without confirmation"),
    "未知项处理": ("未知項處理", "Unknown items"),
    "灰名单 / 待复核 / 忽略": ("灰名單 / 待複核 / 忽略", "Grey / Review / Ignore"),
    "自动归档时长": ("自動歸檔時長", "Auto-archive after"),
    "复核完成后多少小时自动归档（小时）":
        ("複核完成後多少小時自動歸檔（小時）", "Hours after review before archiving"),
    "单轮配额": ("單輪配額", "Quota per round"),
    "每轮最多生成多少张待复核卡":
        ("每輪最多生成多少張待複核卡", "Max review cards generated per round"),
    "高危扩展名": ("高危副檔名", "High-risk extensions"),
    "逗号分隔": ("逗號分隔", "Comma separated"),
    "强制验签": ("強制驗簽", "Require signature"),
    "可执行文件必须有有效签名": ("可執行檔必須有有效簽章", "Executables must have a valid signature"),
    "默认排序": ("預設排序", "Default order"),
    "风险 / 时间": ("風險 / 時間", "Risk / Time"),

    # ══════════════ 存储与界面 ══════════════
    "数据库路径": ("資料庫路徑", "Database path"),
    "留空使用软件根 data 目录": ("留空使用軟體根 data 目錄", "Empty uses <app>\\data"),
    "记录保留天数": ("記錄保留天數", "Record retention (days)"),
    "墓碑与历史记录的保留时长": ("墓碑與歷史記錄的保留時長", "How long tombstones and history are kept"),
    "索引库上限": ("索引庫上限", "Index size cap"),
    "超过后自动清理最旧记录（MB）": ("超過後自動清理最舊記錄（MB）", "Oldest rows are purged above this (MB)"),
    "主题": ("主題", "Theme"),
    "跟随系统 / 明亮 / 深色": ("跟隨系統 / 明亮 / 深色", "System / Light / Dark"),
    "界面缩放": ("介面縮放", "UI scale"),
    "整体缩放（文字与控件同比例），100 为原始大小":
        ("整體縮放（文字與控件同比例），100 為原始大小",
         "Overall scale for text and controls; 100 = original"),
    "高 DPI 支持": ("高 DPI 支援", "HiDPI support"),
    "跟随系统缩放；关闭则强制 100%（界面变小、显示更多内容）":
        ("跟隨系統縮放；關閉則強制 100%（介面變小、顯示更多內容）",
         "Follow system scaling; off forces 100%"),
    "分组默认展开": ("分組預設展開", "Groups expanded"),
    "关闭则列表按分组收起（推荐，一屏能看到更多组）":
        ("關閉則列表按分組收起（推薦，一屏能看到更多組）",
         "Off collapses groups (recommended)"),
    "折叠预览条数": ("摺疊預覽條數", "Preview rows"),
    "折叠时每组先露几行（0 = 完全收起，只剩「显示更多」）":
        ("摺疊時每組先露幾行（0 = 完全收起，只剩「顯示更多」）",
         "Rows shown per collapsed group (0 = fully collapsed)"),
    "界面字体": ("介面字體", "UI font"),
    "从系统已安装字体中选择；留空 = 跟随系统默认（微软雅黑 UI）":
        ("從系統已安裝字體中選擇；留空 = 跟隨系統預設（微軟雅黑 UI）",
         "Pick an installed font; empty = system default"),
    "滚动条宽度": ("捲軸寬度", "Scrollbar width"),
    "像素": ("像素", "px"),
    "界面动效": ("介面動效", "UI animations"),
    "关闭可降低 CPU 占用": ("關閉可降低 CPU 佔用", "Off reduces CPU usage"),
    "语言": ("語言", "Language"),
    "跟随系统 / 简体中文 / 繁體中文 / English（后两者待译）":
        ("跟隨系統 / 简体中文 / 繁體中文 / English", "System / Simplified / Traditional / English"),

    # ══════════════ 通知 / 日志 / 同步 ══════════════
    "自动整理": ("自動整理", "Auto maintain"),
    "定期 VACUUM 压缩索引库": ("定期 VACUUM 壓縮索引庫", "Periodic VACUUM of the index"),
    "启用日志": ("啟用日誌", "Enable logging"),
    "记录运行日志，便于排查问题": ("記錄執行日誌，便於排查問題", "Write a runtime log for troubleshooting"),
    "日志目录": ("日誌目錄", "Log folder"),
    "留空则使用软件根下的 log 文件夹": ("留空則使用軟體根下的 log 資料夾", "Empty uses <app>\\log"),
    "容量上限": ("容量上限", "Size cap"),
    "超出后自动删除最旧的日志文件": ("超出後自動刪除最舊的日誌檔案", "Oldest log files are deleted past the cap"),
    "容量单位": ("容量單位", "Size unit"),
    "1M = 1024K，1G = 1024M": ("1M = 1024K，1G = 1024M", "1M = 1024K, 1G = 1024M"),
    "启用同步": ("啟用同步", "Enable sync"),
    "本版无网络功能，锁定为关闭且零网络":
        ("本版無網路功能，鎖定為關閉且零網路", "No networking in this build; locked off"),
    "同步地址": ("同步位址", "Sync endpoint"),
    "基线 %s 条        上轮 %.1f s        跳过 %lld 轮        待复核 %lld        哈希库 %s        索引 %lld MB · WAL": ("基線 %s 條        上輪 %.1f s        跳過 %lld 輪        待複核 %lld        雜湊庫 %s        索引 %lld MB · WAL",
     "Baseline %s        last %.1f s        skipped %lld        review %lld        Hash DB %s        Index %lld MB · WAL"),
    "命中黑名单路径优先": ("命中黑名單路徑優先", "Blocklisted paths first"),
    "签名缺失 + 可执行扩展名优先": ("簽章缺失 + 可執行副檔名優先", "Unsigned executables first"),
    "未被学习规则覆盖的变更优先": ("未被學習規則覆蓋的變更優先", "Changes without learned rules first"),
    "按风险排序 ▾": ("按風險排序 ▾", "By risk ▾"),
    "按时间排序 ▾": ("按時間排序 ▾", "By time ▾"),
    # ══════════════ 检查器 / 时间轴（来自 ffi.rs 演示与判定原因） ══════════════
    "签名校验已关闭（可在设置 › 哈希与索引中开启）": ("簽章校驗已關閉（可在設定 › 雜湊與索引中開啟）", "Signature check is off (Settings › Hash & index)"),
    "签名校验已关闭（设置 › 哈希与索引 › 校验数字签名）": ("簽章校驗已關閉（設定 › 雜湊與索引 › 校驗數位簽章）", "Signature check is off (Settings › Hash & index › Verify signatures)"),

    "新增 · 纳入基线": ("新增 · 納入基線", "Added · into baseline"),
    "未命中风险规则：本次变更只进入变更流，不进复核队列。":
        ("未命中風險規則：本次變更只進入變更流，不進複核佇列。",
         "No rule matched: this change only lands in the stream, not the review queue."),
    "目录不参与内容哈希：目录变更由子项哈希体现。":
        ("目錄不參與內容雜湊：目錄變更由子項雜湊體現。",
         "Directories are not hashed; child hashes reflect the change."),
    "签名校验已关闭（可在 设置 → 哈希与索引 中开启）":
        ("簽章校驗已關閉（可在 設定 → 雜湊與索引 中開啟）",
         "Signature check is off (Settings → Hash & index)"),
    "哈希校验关闭（可在 设置 → 哈希与索引 中开启）":
        ("雜湊校驗關閉（可在 設定 → 雜湊與索引 中開啟）",
         "Hash check is off (Settings → Hash & index)"),
    "界面语言：": ("介面語言：", "Language: "),
    "CSV 文件\0*.csv\0JSON 文件\0*.json\0":
        ("CSV 檔案\0*.csv\0JSON 檔案\0*.json\0", "CSV files\0*.csv\0JSON files\0*.json\0"),
    "PanTrace 设置文件\0*.json\0所有文件\0*.*\0":
        ("PanTrace 設定檔\0*.json\0所有檔案\0*.*\0", "PanTrace settings\0*.json\0All files\0*.*\0"),
    r"默认只扫常用目录（可多行）；填 C:\ 可整盘扫描": (r"預設只掃常用目錄（可多行）；填 C:\ 可整盤掃描",
     r"Common folders by default (one per line); C:\ for the whole disk"),
    "本版占位，不发起任何请求": ("本版佔位，不發起任何請求", "Placeholder; no requests are made"),
    "本版无网络功能，锁定为关闭且零网络":
        ("本版無網路功能，鎖定為關閉且零網路", "No networking in this build; locked off"),
    # ══════════════ 十七、Rust 侧界面文案（时间轴 / 索引页 / 状态） ══════════════
    # 来自 rust/src/ffi.rs：时间轴条目、索引页标签、扫描状态行。
    # 只收录会在界面上显示的；纯日志/错误码串（"写判定失败：{}" 这类）不在此列。
    "修改 · 内容或元数据变化": ("修改 · 內容或中繼資料變化", "Modified · content or metadata"),
    "删除 · 已转入墓碑": ("刪除 · 已轉入墓碑", "Deleted · moved to tombstone"),
    "新增 · 纳入基线": ("新增 · 納入基線", "Added · into baseline"),
    "首次入库 · 建立基线": ("首次入庫 · 建立基線", "First indexed · baseline built"),
    "改名 · 由「{}」迁入": ("改名 · 由「{}」遷入", "Renamed · from \"{}\""),
    "首次记录": ("首次記錄", "First seen"),
    "原路径": ("原路徑", "Original path"),
    "复核终态": ("複核終態", "Final verdict"),
    "此刻": ("此刻", "now"),
    "上次扫描": ("上次掃描", "Last scan"),

    # 索引页
    "索引文件大小": ("索引檔案大小", "Index file size"),
    "基线条目": ("基線條目", "Baseline rows"),
    "变更记录": ("變更記錄", "Change rows"),
    "已算哈希": ("已算雜湊", "Hashed"),
    "白名单条目": ("白名單條目", "Whitelist entries"),
    "私有提交": ("私有提交", "Private commit"),
    "工作集": ("工作集", "Working set"),
    "选中文件": ("選中檔案", "Selected file"),
    "判定规则": ("判定規則", "Rules"),
    "{} 个 / {} B": ("{} 個 / {} B", "{} / {} B"),
    "{} MB（WAL 模式）": ("{} MB（WAL 模式）", "{} MB (WAL mode)"),

    # 扫描状态
    "下次扫描": ("下次掃描", "Next scan"),
    "下次扫描 mm:ss": ("下次掃描 mm:ss", "Next scan mm:ss"),
    "扫描间隔": ("掃描間隔", "Scan interval"),
    "扫描模式": ("掃描模式", "Scan mode"),
    "深度上限": ("深度上限", "Max depth"),
    "单轮上限": ("單輪上限", "Max round"),
    "CPU 上限": ("CPU 上限", "CPU cap"),
    "预估单轮耗时": ("預估單輪耗時", "Est. round time"),
    "全量": ("全量", "Full"),
    "分级": ("分級", "Tiered"),
    "完成": ("完成", "Done"),
    "已暂停": ("已暫停", "Paused"),
    "已取消": ("已取消", "Cancelled"),
    "已删除": ("已刪除", "Deleted"),
    "待复核": ("待複核", "Review"),
    "校验已关闭": ("校驗已關閉", "Verification off"),
    "永远不计算": ("永遠不計算", "Never computed"),
    "监控已停止": ("監控已停止", "Monitoring stopped"),
    "开始关闭": ("開始關閉", "Shutting down"),
    "需要建一次基线": ("需要建一次基線", "Baseline required"),
    "{} 秒": ("{} 秒", "{} s"),
    "{} 分钟": ("{} 分鐘", "{} min"),
    "{} 层": ("{} 層", "{} levels"),
    "{} 条": ("{} 條", "{} rows"),
    "{:.1} 秒": ("{:.1} 秒", "{:.1} s"),

    # 提示语
    "该路径已在白名单中，本次变更不再提示。":
        ("該路徑已在白名單中，本次變更不再提示。", "Path is whitelisted; this change is muted."),
    "上一轮扫描尚未结束，已跳过": ("上一輪掃描尚未結束，已跳過", "Previous scan still running; skipped"),
    "缓冲区溢出，事件可能丢失，已安排重扫":
        ("緩衝區溢位，事件可能遺失，已安排重掃", "Buffer overflow; a rescan is scheduled"),
    "基线为空，启动后自动扫描一次": ("基線為空，啟動後自動掃描一次", "Empty baseline; scanning once on start"),
    "扫描尾段在批量算哈希": ("掃描尾段在批次算雜湊", "Hashing in batches at the end"),
    "扫描完成了但程序还卡着": ("掃描完成了但程式還卡著", "Scan finished but the app is still busy"),
    "扫描后维护完成，总耗时 {} ms":
        ("掃描後維護完成，總耗時 {} ms", "Post-scan maintenance done in {} ms"),
    "保留策略耗时 {} ms": ("保留策略耗時 {} ms", "Retention took {} ms"),
    "监控排除自身目录：{}": ("監控排除自身目錄：{}", "Excluding own folder: {}"),
    "自动扫描已启动（原因 {}）": ("自動掃描已啟動（原因 {}）", "Auto scan started ({})"),
    "自动扫描开始（{}）": ("自動掃描開始（{}）", "Auto scan starting ({})"),
    "启动完成，软件根 {}，数据库 {}": ("啟動完成，軟體根 {}，資料庫 {}", "Started; root {}, database {}"),
    "已导出 {}（{} 条）": ("已匯出 {}（{} 條）", "Exported {} ({} rows)"),
    "未找到该文件记录": ("未找到該檔案記錄", "No record for that file"),
    "该不该扫": ("該不該掃", "whether to scan"),
    "为什么还是显示的": ("為什麼還是顯示的", "why it still shows"),
    "改一下扫描根": ("改一下掃描根", "change the scan root"),
    "扫描范围内有哪些文件": ("掃描範圍內有哪些檔案", "which files are in scope"),
    "改了文件但界面不更新": ("改了檔案但介面不更新", "changed a file but UI did not update"),
    "扫描完为什么没响应": ("掃完為什麼沒回應", "why no response after a scan"),
    "任务管理器里内存立刻掉下来": ("工作管理員裡記憶體立刻掉下來", "memory drops right away in Task Manager"),
    "从历史数据里整理结论": ("從歷史資料裡整理結論", "summarize from history"),
    "不手动扫描，界面永远不更新": ("不手動掃描，介面永遠不更新", "without a manual scan the UI never updates"),
    "防止失控": ("防止失控", "guard against runaway"),
    "无限重启": ("無限重啟", "restart loop"),
    "重点监控": ("重點監控", "watched"),
    "应用自身目录": ("應用程式自身目錄", "app's own folder"),
    # ══════════════ 十八、检查器「判定依据」（直接上屏，最优先） ══════════════
    # 来自 ffi.rs 的 reasons[] 数组，会原样显示在右侧检查器的「04 判定依据」里。
    "命中高危规则：该路径属于重点资产，任何写入都会进入复核队列。":
        ("命中高危規則：該路徑屬於重點資產，任何寫入都會進入複核佇列。",
         "High-risk rule hit: key asset, any write goes to the review queue."),
    "命中中等风险规则：写入需人工确认后才会归档。":
        ("命中中等風險規則：寫入需人工確認後才會歸檔。",
         "Medium-risk rule hit: writes need manual confirmation before archiving."),
    "该路径已在白名单中，本次变更不再提示。":
        ("該路徑已在白名單中，本次變更不再提示。",
         "Path is whitelisted; this change is no longer reported."),
    "未命中风险规则：本次变更只进入变更流，不进复核队列。":
        ("未命中風險規則：本次變更只進入變更流，不進複核佇列。",
         "No rule matched: this change only lands in the stream, not the review queue."),
    "目录不参与内容哈希：目录变更由子项哈希体现。":
        ("目錄不參與內容雜湊：目錄變更由子項雜湊體現。",
         "Directories are not hashed; child hashes reflect the change."),
    "尚未计算哈希：当前策略未覆盖该文件，内容是否被替换无法判定。":
        ("尚未計算雜湊：目前策略未覆蓋該檔案，內容是否被替換無法判定。",
         "Hash not computed: current policy skips this file, so tampering can't be detected."),
    "哈希校验通过：size / mtime / hash 与索引库记录一致，内容未被替换。":
        ("雜湊校驗通過：size / mtime / hash 與索引庫記錄一致，內容未被替換。",
         "Hash OK: size / mtime / hash match the index; content was not swapped."),
    "哈希与索引库记录不一致：文件内容可能被替换，建议复核。":
        ("雜湊與索引庫記錄不一致：檔案內容可能被替換，建議複核。",
         "Hash mismatch: the file may have been replaced; review recommended."),
    "该文件已标记为重点：后续任何写入都会强制进入复核队列。":
        ("該檔案已標記為重點：後續任何寫入都會強制進入複核佇列。",
         "Marked as watched: any further write is forced into the review queue."),
    "哈希校验已关闭（设置 › 哈希与索引 › 校验模式）。":
        ("雜湊校驗已關閉（設定 › 雜湊與索引 › 校驗模式）。",
         "Hash verification is off (Settings › Hash & index › Verify mode)."),

    # ══════════════ 十九、索引页 / 时间线 的数值格式串 ══════════════
    "{} MB（WAL 模式）": ("{} MB（WAL 模式）", "{} MB (WAL mode)"),
    "{}（高危 {} · 提醒 {} · 轻微 {}）":
        ("{}（高危 {} · 提醒 {} · 輕微 {}）",
         "{} ({} high · {} warning · {} low)"),
    "{} 条": ("{} 條", "{} rules"),
    "{} 个 / {} B": ("{} 個 / {} B", "{} / {} B"),

    # ══════════════ 二十、扫描/回收 状态提示（会上屏的短句） ══════════════
    "监控已按当前扫描根重启（卷变化 / 扫描根调整）":
        ("監控已按目前掃描根重啟（磁碟區變化 / 掃描根調整）",
         "Monitoring restarted for the current scan root (volume or root change)"),
    "扫描结束已清空工作集（私有提交 {} MB / 工作集 {} MB）":
        ("掃描結束已清空工作集（私有提交 {} MB / 工作集 {} MB）",
         "Working set cleared after scan (private commit {} MB / working set {} MB)"),
    "手动回收完成（EmptyWorkingSet={}，私有提交 {} MB / 工作集 {} MB）":
        ("手動回收完成（EmptyWorkingSet={}，私有提交 {} MB / 工作集 {} MB）",
         "Manual reclaim done (EmptyWorkingSet={}, private {} MB / working set {} MB)"),
    # ══════════════ 二十一、错误消息（经 set_err → pt_last_error → Toast/MessageBox 上屏） ══════════════
    # 这些看起来像日志，实际会显示给用户：保存失败走 setToast("未保存：" + 消息)，
    # 初始化失败走 MessageBoxW。所以必须翻。
    "内部错误（panic），已捕获": ("內部錯誤（panic），已擷取", "Internal error (panic), caught"),
    "尚未初始化": ("尚未初始化", "Not initialized yet"),
    "不支持的动作": ("不支援的動作", "Unsupported action"),
    "路径为空": ("路徑為空", "Path is empty"),
    "导出路径为空": ("匯出路徑為空", "Export path is empty"),
    "key 为空": ("key 為空", "key is empty"),
    "非法记录 ID": ("非法記錄 ID", "Invalid record ID"),
    "非法判定值：{}": ("非法判定值：{}", "Invalid verdict: {}"),
    "未知配置项：{}": ("未知設定項：{}", "Unknown setting: {}"),
    "路径不存在，已跳过：{}": ("路徑不存在，已跳過：{}", "Path missing, skipped: {}"),
    "文件无法读取，未计算哈希：{}": ("檔案無法讀取，未計算雜湊：{}", "Cannot read file, hash skipped: {}"),
    "操作失败：{}": ("操作失敗：{}", "Operation failed: {}"),
    "写文件失败：{}": ("寫入檔案失敗：{}", "Write failed: {}"),
    "写配置失败：{}": ("寫入設定失敗：{}", "Failed to write settings: {}"),
    "写判定失败：{}": ("寫入判定失敗：{}", "Failed to write verdict: {}"),
    "回写 config.json 失败：{}": ("回寫 config.json 失敗：{}", "Failed to write config.json: {}"),
    "哈希落库失败：{}": ("雜湊落庫失敗：{}", "Failed to store hash: {}"),
    "查询变更失败：{}": ("查詢變更失敗：{}", "Failed to query changes: {}"),
    "清空基线失败（不影响继续使用）：{}":
        ("清空基線失敗（不影響繼續使用）：{}", "Failed to clear baseline (still usable): {}"),
    "规则学习失败：{}": ("規則學習失敗：{}", "Rule learning failed: {}"),
    "自动归档失败：{}": ("自動歸檔失敗：{}", "Auto-archive failed: {}"),
    "黑名单学习失败：{}": ("黑名單學習失敗：{}", "Blocklist learning failed: {}"),
    "打开独立连接做 VACUUM 失败：{}":
        ("開啟獨立連線做 VACUUM 失敗：{}", "Failed to open a separate connection for VACUUM: {}"),
    "VACUUM 未完成（库可能仍偏大）：{}":
        ("VACUUM 未完成（庫可能仍偏大）：{}", "VACUUM incomplete (db may still be large): {}"),
    "自动扫描未能启动（原因 {}，rc={}）":
        ("自動掃描未能啟動（原因 {}，rc={}）", "Auto scan could not start (reason {}, rc={})"),
    "扫描根已变更（{} → 首项 {}），清空旧基线以免误判删除":
        ("掃描根已變更（{} → 首項 {}），清空舊基線以免誤判刪除",
         "Scan root changed ({} → {}); old baseline cleared to avoid false deletions"),
    "旧基线已清空，索引库 {} MB → {} MB（VACUUM={}）；下一轮扫描将按新范围重建":
        ("舊基線已清空，索引庫 {} MB → {} MB（VACUUM={}）；下一輪掃描將按新範圍重建",
         "Old baseline cleared, index {} MB → {} MB (VACUUM={}); next scan rebuilds it"),
    "调度器未就绪，监控事件被丢弃":
        ("排程器未就緒，監控事件被丟棄", "Scheduler not ready; monitor events dropped"),
    "扫描调度已启动：{}；监控事件防抖 静默 {}s / 最长 {}s":
        ("掃描排程已啟動：{}；監控事件防抖 靜默 {}s / 最長 {}s",
         "Scan scheduler started: {}; debounce quiet {}s / max {}s"),
    "记录 {} 判定为 {}": ("記錄 {} 判定為 {}", "Record {} set to {}"),
    "加入白名单：{}（{}）": ("加入白名單：{}（{}）", "Whitelisted: {} ({})"),
    "列表动作：kind={} id={} action={}":
        ("清單動作：kind={} id={} action={}", "List action: kind={} id={} action={}"),
    "日志配置已更新：enabled={} dir={} max={}B":
        ("日誌設定已更新：enabled={} dir={} max={}B", "Log settings updated: enabled={} dir={} max={}B"),
}
