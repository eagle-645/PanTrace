#include "anim.h"

#include <cmath>
#include <cstring>
#include "diag.h"

namespace pt {
namespace anim {

namespace {

float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

/// 一个动画槽。40 B，全部 POD —— 池用静态数组，不进堆。
struct Slot {
    uint32_t key;      // 唯一标识（0 = 空槽）
    int64_t startMs;   // 起始时刻
    int32_t durMs;     // 时长
    uint8_t curve;     // Curve
    uint8_t used;      // 1 = 占用
    float from;
    float to;
};

constexpr int kSlots = 64;
Slot g_slots[kSlots];
int64_t g_now = 0;
bool g_enabled = true;

// 脏区：32 条，超出就退化为整窗（不做动态扩容）
constexpr int kDirty = 32;
struct Rect {
    float x, y, w, h;
};
Rect g_dirty[kDirty];
int g_dirtyN = 0;
bool g_dirtyOverflow = false;

Slot* find(uint32_t key) {
    for (int i = 0; i < kSlots; i++) {
        if (g_slots[i].used && g_slots[i].key == key) return &g_slots[i];
    }
    return nullptr;
}

Slot* alloc() {
    for (int i = 0; i < kSlots; i++) {
        if (!g_slots[i].used) return &g_slots[i];
    }
    // 满了：复用最老的那个（开始时间最小）。宁可丢动画也不扩容。
    int oldest = 0;
    for (int i = 1; i < kSlots; i++) {
        if (g_slots[i].startMs < g_slots[oldest].startMs) oldest = i;
    }
    return &g_slots[oldest];
}

float evalCurve(uint8_t c, float x) {
    x = clamp01(x);
    switch (c) {
        case (uint8_t)Curve::OutQuint: {
            const float f = 1.0f - x;
            return 1.0f - f * f * f * f * f;
        }
        case (uint8_t)Curve::InOutCubic:
            return x < 0.5f ? 4.0f * x * x * x : 1.0f - powf(-2.0f * x + 2.0f, 3.0f) * 0.5f;
        case (uint8_t)Curve::Linear:
            return x;
        case (uint8_t)Curve::OutCubic:
        default: {
            const float f = 1.0f - x;
            return 1.0f - f * f * f;
        }
    }
}

} // namespace

void setEnabled(bool on) {
    g_enabled = on;
    if (!on) {
        // 关掉时把所有动画直接结算到终点，避免停在中间值
        for (int i = 0; i < kSlots; i++) g_slots[i].used = 0;
    }
}
bool enabled() { return g_enabled; }

void tick(int64_t nowMs) {
    g_now = nowMs;
    // 到期的槽标记为空（保留最后一帧的 to，交给调用方的 fallback 逻辑）
    for (int i = 0; i < kSlots; i++) {
        Slot& s = g_slots[i];
        if (!s.used) continue;
        if (g_now - s.startMs >= (int64_t)s.durMs) s.used = 0;
    }
}

void start(uint32_t key, float from, float to, int durMs, Curve c) {
    if (key == 0x52495000u) {
        char d[128];
        snprintf(d, sizeof d, "STARTrip from=%.2f to=%.2f dur=%d g_now=%lld", (double)from,
                 (double)to, durMs, (long long)g_now);
        diag::stage(d);
    }
    if (!g_enabled || key == 0 || durMs <= 0 || from == to) {
        // 不需要动画：直接清掉该 key，让 value() 返回目标值
        if (Slot* s = find(key)) s->used = 0;
        if (from == to) return;
        if (!g_enabled) return;
    }
    Slot* s = find(key);
    if (!s) s = alloc();
    s->used = 1;
    s->key = key;
    s->from = from;
    s->to = to;
    s->durMs = durMs;
    s->curve = (uint8_t)c;
    s->startMs = g_now;
}

float value(uint32_t key, float fallback) {
    if (!g_enabled) return fallback;
    Slot* s = find(key);
    if (!s) return fallback;
    const int64_t el = g_now - s->startMs;
    if (el < 0) return s->from;
    if (el >= (int64_t)s->durMs) return s->to;
    const float x = (float)el / (float)s->durMs;
    const float e = evalCurve(s->curve, x);
    return s->from + (s->to - s->from) * e;
}

bool running(uint32_t key) {
    if (!g_enabled) return false;
    return find(key) != nullptr;
}

int activeCount() {
    int n = 0;
    for (int i = 0; i < kSlots; i++) n += g_slots[i].used ? 1 : 0;
    return n;
}

uint32_t lerpColor(uint32_t a, uint32_t b, float t) {
    t = clamp01(t);
    auto ch = [&](int shift) {
        const int ca = (int)((a >> shift) & 0xFF);
        const int cb = (int)((b >> shift) & 0xFF);
        return (uint32_t)(ca + (int)lroundf((float)(cb - ca) * t));
    };
    return (ch(24) << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

float ease(Curve c, float x) { return evalCurve((uint8_t)c, x); }

// ── 脏区 ────────────────────────────────────────────────────────
void clearDirty() {
    g_dirtyN = 0;
    g_dirtyOverflow = false;
}

void addDirty(float x, float y, float w, float h) {
    if (w <= 0 || h <= 0) return;
    // 先尝试与已有矩形合并：能合并就不新增，避免很快撑爆 32 条
    for (int i = 0; i < g_dirtyN; i++) {
        Rect& r = g_dirty[i];
        const float x2 = (x > r.x ? x : r.x);
        const float y2 = (y > r.y ? y : r.y);
        const float x3 = ((x + w) < (r.x + r.w) ? (x + w) : (r.x + r.w));
        const float y3 = ((y + h) < (r.y + r.h) ? (y + h) : (r.y + r.h));
        const float iw = x3 - x2, ih = y3 - y2;
        // 重叠或紧邻（<16px）就并成一个外接矩形
        if (iw > -16.0f && ih > -16.0f) {
            const float ux = (x < r.x ? x : r.x);
            const float uy = (y < r.y ? y : r.y);
            const float ux2 = ((x + w) > (r.x + r.w) ? (x + w) : (r.x + r.w));
            const float uy2 = ((y + h) > (r.y + r.h) ? (y + h) : (r.y + r.h));
            r.x = ux;
            r.y = uy;
            r.w = ux2 - ux;
            r.h = uy2 - uy;
            return;
        }
    }
    if (g_dirtyN >= kDirty) {
        g_dirtyOverflow = true;
        return;
    }
    g_dirty[g_dirtyN++] = Rect{x, y, w, h};
}

int dirtyCount() { return g_dirtyOverflow ? -1 : g_dirtyN; }

bool dirtyBounds(float* x, float* y, float* w, float* h) {
    if (g_dirtyOverflow) return false;   // 溢出 = 整窗重绘
    if (g_dirtyN == 0) return false;
    float x0 = g_dirty[0].x, y0 = g_dirty[0].y;
    float x1 = g_dirty[0].x + g_dirty[0].w, y1 = g_dirty[0].y + g_dirty[0].h;
    for (int i = 1; i < g_dirtyN; i++) {
        if (g_dirty[i].x < x0) x0 = g_dirty[i].x;
        if (g_dirty[i].y < y0) y0 = g_dirty[i].y;
        if (g_dirty[i].x + g_dirty[i].w > x1) x1 = g_dirty[i].x + g_dirty[i].w;
        if (g_dirty[i].y + g_dirty[i].h > y1) y1 = g_dirty[i].y + g_dirty[i].h;
    }
    *x = x0;
    *y = y0;
    *w = x1 - x0;
    *h = y1 - y0;
    return true;
}

} // namespace anim
} // namespace pt
