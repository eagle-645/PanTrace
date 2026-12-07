// 渲染与字体层
#pragma once
#include <windows.h>
#include <string>
#include <vector>

#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkGraphics.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTypeface.h"

#include "theme.h"

namespace pt {

enum class FW { Regular = 400, Medium = 500, Bold = 700 };
enum class Align { Left, Center, Right };

// ────────────────────────────────────────────────
// 字体
// ────────────────────────────────────────────────
class FontBank {
public:
    /// 加载字体。
    ///
    /// `family` = 系统字体族名（如 "Microsoft YaHei UI" / "SimSun"）。
    /// 空 = 用系统默认；找不到该族名时按 `fallbackChain` 依次回退，
    /// 最后才用软件根 `fonts/` 里的内置字体（历史上优先内置，现在改为兜底）。
    void init(const std::wstring& root, const std::string& family);
    /// **系统已安装**的字体族名（UTF-8，按字母序去重）。
    /// 设置页的字体选择器用它填充列表；进程内只枚举一次。
    static std::vector<std::string> systemFamilies();
    sk_sp<SkTypeface> face(FW w) const;
    /// 逐字回退用的"缺字兜底"字体（始终是含中文的系统字体）
    sk_sp<SkTypeface> fallbackFace() const { return fallback_ ? fallback_ : reg_; }
    // 图标字体：Segoe Fluent Icons（Win11）/ Segoe MDL2 Assets（Win10）
    sk_sp<SkTypeface> iconFace() const { return icon_ ? icon_ : reg_; }
    bool hasIconFont() const { return icon_ != nullptr; }
    bool usingEmbedded() const { return embedded_; }
    /// 实际生效的字体族名（可能因为回退而与请求的不同）
    const std::string& family() const { return family_; }
    /// 是否发生了回退（请求的字体没找到 / 用了内置字体）
    bool usedFallback() const { return usedFallback_; }

private:
    sk_sp<SkTypeface> reg_, med_, bold_, icon_;
    /// 缺字回退字体：永远指向一个含中文的系统字体（微软雅黑 UI / 微软雅黑 /
    /// Segoe UI）。用户在设置里选了不含中文的字体时，中文靠它逐字渲染。
    sk_sp<SkTypeface> fallback_;
    bool embedded_ = false;
    std::string family_;
    bool usedFallback_ = false;
};

// ────────────────────────────────────────────────
// 渲染器
// ────────────────────────────────────────────────
class Renderer {
public:
    bool init(HWND hwnd, int logicalW, int logicalH, const std::wstring& root);
    void shutdown();
    bool resize(int pxW, int pxH);
    /// DPI 变化后重新取比例并重建画布（保持当前像素尺寸）
    void setDpiScale(float s);
    /// 模拟显示器 DPI（`--dpi` 验收用，0 = 用窗口真实 DPI）。
    /// 注意这只是"假装显示器是这么多 DPI"，是否真的跟随还要看 hidpi 开关。
    void forceDpiScale(float s);
    /// `ui.hidpi` 开关：false 时强制按 100% 绘制（逻辑单位 = 设备像素）
    void setHiDpiEnabled(bool on);
    bool hiDpiEnabled() const { return hiDpi_; }
    float dpiScale() const { return scale_; }
    /// 当前逻辑尺寸（= 客户区像素 ÷ DPI 比例），布局就按这个排
    float logicalW() const { return layout::W; }
    float logicalH() const { return layout::H; }

    void beginFrame();
    void endFrame(HDC hdc);

    void setDark(bool dark);
    void setSkin(Skin s);
    /// 系统高对比度：为 true 时把分隔线/次要文字推向主色。
    void setHighContrast(bool on);
    Skin skin() const { return skin_; }
    bool dark() const { return theme_.dark; }
    const Theme& t() const { return theme_; }
    FontBank& fonts() { return fonts_; }

    /// 字体缩放（`ui.font_scale`，0.8–1.5）。
    ///
    /// **实现方式是"整体缩放"而不是"只放大字号"**：它和 DPI 缩放走同一条
    /// 路径（一起乘进 `fit_`），所以字号、控件、间距、行高同步放大，逻辑
    /// 画布相应变小（布局按更小的逻辑尺寸重排）。
    ///
    /// 【为什么不能只放大字号】以前 `fontScale_` 只乘在 SkFont 上：文字变大、
    /// 而所有坐标和控件尺寸不变。设成 150% 时实测侧栏品牌名被截成
    /// 「盘迹 PanT…」、顶栏"上次扫描"被搜索框压住、检查器 chips 互相重叠。
    /// 文字和布局必须用同一个缩放系数，否则必然会撞。
    void setFontScale(float scale);
    float fontScale() const { return fontScale_; }

    /// 切换界面字体（系统字体族名；空 = 系统默认）。
    ///
    /// 会重建 typeface、清空字形缓存并重排——文字宽度变了，所有布局都要重算，
    /// 所以调用方随后必须整窗重绘。族名不变时直接返回，避免每帧重建。
    void setFontFamily(const std::string& family);
    const std::string& fontFamily() const { return fonts_.family(); }
    /// 系统已安装字体列表（转发给 FontBank，内部有缓存）
    std::vector<std::string> fontFamilies();
    /// 按族名取 typeface（字体下拉"每行用自身字体预览"用；取不到回退当前字体）
    sk_sp<SkTypeface> faceForFamily(const std::string& family);
    bool fontUsedFallback() const { return fonts_.usedFallback(); }

    float scale() const { return fit_; }
    // 设备像素 → 逻辑坐标（窗口小于 1440×900 时会整体缩放并居中）
    void toLogical(float px, float py, float* lx, float* ly) const;
    // 裁剪（成对使用，必须 save/restore，避免逐段判断影响性能）
    void saveClip(float x, float y, float w, float h);
    void restoreClip();
    /// 临时平移（逻辑坐标），成对使用：页面切换动画用
    void pushTranslate(float dx, float dy);
    void popTranslate();
    // 发丝线半像素对齐（§3.2.1）
    float hairX(float x) const;
    float hairY(float y) const;

    void purgeCaches();

    // 把当前帧存成 BMP / JPEG（自检/对比基准图用，--shot 参数调用）
    bool saveBmp(const std::wstring& path) const;
    bool saveJpg(const std::wstring& path, int quality = 88) const;

    // ── 基础几何（逻辑坐标）
    void fill(float x, float y, float w, float h, SkColor c, float r = 0);
    void stroke(float x, float y, float w, float h, SkColor c, float r = 0, float sw = 1);
    void fillStroke(float x, float y, float w, float h, SkColor fill, SkColor line, float r = 0,
                    float sw = 1);
    void hline(float x, float y, float w, SkColor c);
    void vline(float x, float y, float h, SkColor c);
    void circle(float cx, float cy, float r, SkColor c);
    void ring(float cx, float cy, float r, SkColor c, float sw);
    void dashes(float x, float y, float w, float h, SkColor c, float r = 0);
    // 圆弧（进度环），pct 0..1，从 12 点方向顺时针
    void arc(float cx, float cy, float r, float sw, float pct, SkColor c, bool roundCap = true);
    /// 任意起点的圆弧：`startPct` / `sweepPct` 都是 0..1 的比例，从 12 点顺时针。
    /// 环形图的各段用它逐段叠画（`arc()` 永远从 12 点起，多段会重叠）。
    void arcSeg(float cx, float cy, float r, float sw, float startPct, float sweepPct, SkColor c,
                bool roundCap = false);
    // 折线，pts 为逻辑坐标
    void polyline(const std::vector<SkPoint>& pts, SkColor c, float sw);
    void line(float x1, float y1, float x2, float y2, SkColor c, float sw);

    // ── 文字
    float textWidth(const char* s, float size, FW w, float tracking = 0) const;
    /// 不翻译的宽度度量（配合 textEllipsisRaw / text(raw=true) 用）
    float textWidthRaw(const char* s, float size, FW w, float tracking = 0) const;
    // 绘制（y 为基线）
    /// 用**指定 typeface** 绘制一段文字（字体下拉里"每行用自身字体预览"用）。
    /// 缺字仍然逐字回退，不会画成方框。
    void textWithFace(const char* s, float x, float y, float size, SkColor c,
                      sk_sp<SkTypeface> tf, Align a = Align::Left);
    /// 绘制文字。**默认会按当前语言翻译**（i18n 层整串查表）。
    ///
    /// 注意：如果这个字符串是用作**逻辑键**（例如 `uiGroup` 分组名、"通知" 这类
    /// 要拿去和别处的值比较），必须传 `raw = true` 关掉翻译，否则一翻就匹配不上，
    /// 界面会整片空白 —— 2026-12-01 实测踩过这个坑。
    void text(const char* s, float x, float y, float size, SkColor c, FW w = FW::Regular,
              Align a = Align::Left, float tracking = 0, bool raw = false);
    /// 同上，带省略号截断。`raw = true` 时不翻译。
    void textEllipsisRaw(const char* s, float x, float y, float maxW, float size, SkColor c,
                         FW w, Align a = Align::Left, float tracking = 0);
    // 图标字形（Segoe Fluent Icons / MDL2），cx,cy 是图标中心
    void icon(unsigned int codepoint, float cx, float cy, float size, SkColor c);
    // 单行，超宽截断加省略号
    void textEllipsis(const char* s, float x, float y, float maxW, float size, SkColor c, FW w,
                      Align a = Align::Left, float tracking = 0);
    // 多行（按 \n 或按宽度折行），返回占用高度
    float textBlock(const char* s, float x, float y, float maxW, float lineH, float size, SkColor c,
                    FW w = FW::Regular);

private:
    HWND hwnd_ = nullptr;
    HDC memDC_ = nullptr;
    HBITMAP dib_ = nullptr;
    void* pixels_ = nullptr;
    int pxW_ = 0, pxH_ = 0;
    /// 软件根目录（重新加载字体时要用它找 `fonts/` 里的兜底字体）
    std::wstring root_;
    /// 上次请求的字体族名（空串 = 系统默认）。用于跳过重复的 typeface 重建
    std::string requestedFamily_;
    bool fontsLoaded_ = false;
    float scale_ = 1.0f;   // DPI 比例（最终生效值 = hidpi_ ? nativeScale_ : 1.0）
    /// 显示器真实比例；`--dpi` 时用模拟值替代
    float nativeScale_ = 1.0f;
    /// `--dpi` 模拟值；0 = 跟随窗口真实 DPI
    float forcedScale_ = 0.0f;
    /// `ui.hidpi`：关掉后强制按 100% 绘制
    bool hiDpi_ = true;
    // 1 逻辑单位 = fit_ 个设备像素。以前这里是 min(pxW/1440, pxH/900)，
    // 等于把整个界面等比缩小/放大并居中，窗口拉大只会多出留白。
    // 现在恒等于 DPI 比例，界面按窗口真实尺寸重新排布。
    float fit_ = 1.0f;
    float fontScale_ = 1.0f; // 字体缩放（ui.font_scale / 100）
    float offX_ = 0, offY_ = 0;
    bool dark_ = false;
    Theme theme_{};
    Skin skin_ = Skin::Light;
    bool highContrast_ = false;   // setHighContrast 维护
    FontBank fonts_;

    SkImageInfo info_{};
    sk_sp<SkSurface> surf_;
    SkCanvas* canvas_ = nullptr;

    void releaseSurface();
    /// 按 nativeScale_ / hiDpi_ 算出最终 scale_ 并重排（内部用）
    void applyScale();
};

// ────────────────────────────────────────────────
// 常用控件（全部按《原生实现规格》尺寸）
// ────────────────────────────────────────────────

struct Hit {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

// 开关 34×19
void drawSwitch(Renderer& r, float x, float y, bool on, bool disabled = false);
// 三段控件（每段宽 w/3）
void drawSeg3(Renderer& r, float x, float y, float w, float h, const char* const* labels, int n,
              int sel, bool disabled);

/// 按各段文字宽度算出分段控件应占的总宽（不再用 w/n 平均分）。
/// minW: 最小宽度托底，避免段数少时控件太窄。
float measureSegWidth(Renderer& r, const char* const* labels, int n, float minW);
// 主按钮 / 次按钮 / 文字按钮
void drawBtnPrimary(Renderer& r, float x, float y, float w, float h, const char* label,
                    bool hover);
void drawBtnSecondary(Renderer& r, float x, float y, float w, float h, const char* label,
                      bool hover);
void drawBtnQuiet(Renderer& r, float x, float y, float w, float h, const char* label,
                  bool hover);
// 输入框
void drawField(Renderer& r, float x, float y, float w, float h, const char* text,
               const char* placeholder, bool focused, bool error, Align a = Align::Left);
// 小标签（变化类型 / 判定）
void drawTag(Renderer& r, float x, float y, const char* text, SkColor bg, SkColor fg,
             float minW = 38);

// 图标码位自检（--iconcheck）
bool renderIconSheet(Renderer& r, const std::wstring& out);
bool renderIconRange(Renderer& r, const std::wstring& out, unsigned int start, unsigned int count);

} // namespace pt
