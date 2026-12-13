// Combat Hotbar -- pure preview model (CH6, doc 46). Builds the button/pill rectangles of a DEMO target menu by calling the SAME ch:: layout and
// ordering functions the live HUD uses (CombatLogic.h), so the options-page preview cannot drift from the real layout. No Win32/engine types.
//
// Virtual screen: the live HUD reads the vanilla target-menu rects from the engine; here they are the 1920x1080 production values
// (banner {760,40,400,20}, three vanilla button boxes unioned {760,64,400,56}, auto button = box0.w/2 = 64) scaled by sh/1080 and re-centred on
// sw/2, which is how the vanilla menu sits on a wider screen. Demo state is memory-only: it never reaches the ini or the live HUD.
#pragma once
#include "CombatLogic.h"
#include <stdint.h>
#include <string.h>
#include <stdio.h>

namespace chprev {

constexpr int kMaxBtn = 96;         // = CombatHotbar.cpp MaxBtn: 3 groups * Cols max (4) * MaxRows max (8)
constexpr int kNumScreens = 4;
struct ScreenSize { int w, h; };
constexpr ScreenSize kScreens[kNumScreens] = { {1280, 720}, {1920, 1080}, {2560, 1080}, {3440, 1440} };
constexpr float kUnusableAlpha = 0.35f;   // CombatHotbar.cpp widAlpha(b.icon, e.usable ? 1.0f : 0.35f)
constexpr int kBannerUnits[4] = {760, 40, 400, 20}, kBoxesUnits[4] = {760, 64, 400, 56}, kBoxW = 128;   // 1080p production values

enum Unusable { UNUSABLE_NONE = 0, UNUSABLE_SOME = 1, UNUSABLE_ALL = 2 };

// What the gear modal edits (memory-only). count[g] 0..ch::kMaxGroup (32) = entries in group g (0 attacks, 1 force powers, 2 items).
struct Demo {
    int count[3] = {4, 3, 2};
    int unusable = UNUSABLE_NONE;
    int screen = 1;   // index into kScreens
};

// The page's live row values plus the mod's other settings (ini defaults = CombatHotbar.cpp g_cfg).
struct Settings {
    int cols = 2, maxRows = 4;
    int btnPx = 0;   // 0 = auto
    int pad = ch::kDefaultPad, groupGap = ch::kDefaultGroupGap, capPad = ch::kDefaultCapPad, sidePad = ch::kDefaultSidePad;
    int hideEmpty = 1, colsTotal = 6;
};

struct Model {
    int sw = 0, sh = 0;
    ch::Rect banner = {0, 0, 0, 0}, boxesUnion = {0, 0, 0, 0};
    int per = 0;                     // cols * maxRows
    int btnPx = 0;                   // the value passed to the layout (auto resolved)
    ch::Rect rects[kMaxBtn];         // group g's k-th button at rects[g*per + k]
    int outN[3] = {0, 0, 0};
    int total[3] = {0, 0, 0};        // CH7c entries per group after ordering (> outN: the rest are below the first scroll window)
    int capPad = 0;                  // the pill cap height the layout used (the "+N" indicator strip)
    ch::Rect cont[3];                // pill / column container per group (zero for a hidden group)
    bool usable[kMaxBtn];            // same indexing as rects
    uint32_t key[kMaxBtn];           // fake entry key (g*100 + original index), for stable per-slot icon picks
    float alpha[kMaxBtn];            // 1.0 usable, kUnusableAlpha not
    uint32_t count[kMaxBtn];         // CH7b stack size (items only, 0 = not a stack)
    Model() { memset(rects, 0, sizeof rects); memset(cont, 0, sizeof cont); memset(usable, 0, sizeof usable); memset(key, 0, sizeof key); memset(count, 0, sizeof count); for (float& a : alpha) a = 1.f; }
};

// CH7b demo item stack sizes by entry index (the "1"s show MinCount hiding a badge; 12 shows a two-digit badge).
constexpr uint32_t kDemoItemCounts[32] = {3, 1, 12, 2, 5, 1, 8, 4, 1, 6, 2, 9, 1, 3, 7, 1,
                                          2, 5, 1, 4, 3, 1, 6, 2, 1, 8, 3, 1, 2, 4, 1, 5};

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline int scaled(int u, int sh) { return (u * sh + 540) / 1080; }

// Whether entry i of a group of n is unusable for the demo mode: NONE never, ALL always, SOME every odd entry.
inline bool entryUnusable(int mode, int i) { return mode == UNUSABLE_ALL || (mode == UNUSABLE_SOME && (i & 1)); }

// The screen's banner and boxes-union rects (production 1080p values scaled by height, centred on the width).
inline void screenRects(int sw, int sh, ch::Rect* banner, ch::Rect* boxes) {
    const int cx = sw / 2;
    banner->w = scaled(kBannerUnits[2], sh); banner->h = scaled(kBannerUnits[3], sh); banner->y = scaled(kBannerUnits[1], sh); banner->x = cx - banner->w / 2;
    boxes->w = scaled(kBoxesUnits[2], sh); boxes->h = scaled(kBoxesUnits[3], sh); boxes->y = scaled(kBoxesUnits[1], sh); boxes->x = cx - boxes->w / 2;
}

inline Model build(const Demo& demo, const Settings& s) {
    Model m;
    const ScreenSize sc = kScreens[clampi(demo.screen, 0, kNumScreens - 1)];
    m.sw = sc.w; m.sh = sc.h;
    ch::Rect box = {0, 0, 0, 0};
    screenRects(m.sw, m.sh, &m.banner, &box);
    m.boxesUnion = box;
    const int cols = clampi(s.cols, 1, 4), maxRows = clampi(s.maxRows, 1, 8);
    m.per = cols * maxRows;
    m.btnPx = s.btnPx > 0 ? s.btnPx : scaled(kBoxW, m.sh) / 2;

    // Fake group views -> the live ordering (default profile: items by stack count, descending) -> displayed counts.
    ch::GroupView gv[3]; char names[3][ch::kMaxGroup][64]; ch::Profile prof; ch::defaultProfile(prof);
    int ord[3][ch::kMaxGroup]; int pre[3];
    for (int g = 0; g < 3; ++g) {
        memset(&gv[g], 0, sizeof gv[g]); memset(names[g], 0, sizeof names[g]);
        gv[g].count = ch::clampCount(demo.count[g]);
        for (int i = 0; i < gv[g].count; ++i) {
            ch::EntryView& e = gv[g].e[i];
            e.key = static_cast<uint32_t>(g * 100 + i); e.owner = 1; e.usable = !entryUnusable(demo.unusable, i);
            e.count = g == 2 ? kDemoItemCounts[i & 31] : 0;
            snprintf(names[g][i], 64, "Demo %d-%d", g, i);
        }
        const int nOrd = ch::orderGroup(gv[g], names[g], prof, g, ord[g], ch::kMaxGroup);   // the whole category, as the live HUD
        m.total[g] = nOrd < 0 ? 0 : nOrd;
        pre[g] = ch::windowCount(0, m.total[g], m.per);   // CH7c: the first scroll window
    }
    m.capPad = s.capPad;
    if (s.hideEmpty) ch::layoutBannerPills(m.banner, m.boxesUnion, pre, m.per, s.colsTotal, m.btnPx, s.pad, s.groupGap, s.capPad, s.sidePad, m.sw, m.sh, m.rects, m.outN, m.cont);
    else ch::layoutBannerGroups(m.banner, m.boxesUnion, pre, cols, maxRows, m.btnPx, s.pad, s.groupGap, s.capPad, s.sidePad, m.sw, m.sh, m.rects, m.outN, m.cont);
    for (int g = 0; g < 3; ++g)
        for (int k = 0; k < m.outN[g] && g * m.per + k < kMaxBtn; ++k) {
            const ch::EntryView& e = gv[g].e[ord[g][k]];
            const int idx = g * m.per + k;
            m.usable[idx] = e.usable; m.key[idx] = e.key; m.alpha[idx] = e.usable ? 1.f : kUnusableAlpha; m.count[idx] = e.count;
        }
    return m;
}

// ---- draw list (what the options-page preview puts on its label pool) ---------------------------------------------------------------------
// Each Prim is one label of the preview canvas (PreviewCanvas.h) in virtual-screen units. The label index is fixed per thing (so the z-order is stable):
// screen backdrop 0, name bar 1, health bar 2, pill of group g at 3+g, button k of group g at 6 + g*16 + k. One label per button (the entry icon; the
// live HUD adds a frame label under it, which the page's 80-item cap cannot afford). Entries are capped at 16 per group by the live ordering anyway.
// CH7b: up to kBadgeMax stack-count badges (text labels at 55+j, after the caption so they draw on top). CH7c: one "+N" per group (labels 59+g) in the
// pill's bottom cap when the group has more entries than its first window (the preview never scrolls, so no top indicator). The live HUD's grey unusable frame is not
// drawn here (no frame label per preview button); the icon alpha kUnusableAlpha already shows unusable.
enum PrimKind { PK_SCREEN = 0, PK_NAME, PK_HEALTH, PK_PILL, PK_BUTTON, PK_BADGE, PK_MORE };
constexpr int kLblScreen = 0, kLblName = 1, kLblHealth = 2, kLblPill = 3, kLblBtn = 6, kDrawPerGroup = 16;
constexpr int kLblCaption = kLblBtn + 3 * kDrawPerGroup;   // 54: a text caption under everything else's feet, put by the glue in pane px (not a Prim)
constexpr int kBadgeMax = 4;                               // CH7b: the page caps its label pool (~80 items)
constexpr int kLblBadge = kLblCaption + 1;                 // 55
constexpr int kLblMore = kLblBadge + kBadgeMax;            // 59: CH7c "+N" of group g at 59+g
constexpr int kPoolSize = kLblMore + 3;                    // 62 labels
constexpr int kBadgeMinCount = 2;                          // = [Badges] MinCount default

// The part of the virtual screen the preview shows: the top-centre area where the target menu lives, 760 x 420 units of a 1080p screen (scaled by
// height, clamped to the screen). Fixed per screen preset (it never depends on the counts), so the menu does not jump when entries come and go.
struct View { int x, y, w, h; };
inline View viewOf(const Model& m) {
    View v;
    v.w = scaled(760, m.sh); if (v.w > m.sw) v.w = m.sw;
    v.h = scaled(420, m.sh); if (v.h > m.sh) v.h = m.sh;
    v.x = m.sw / 2 - v.w / 2; v.y = 0;
    return v;
}
constexpr int kMaxPrims = kPoolSize;
struct Prim { int label; int kind; ch::Rect r; int group; int slot; float alpha; uint32_t count = 0; };

// Fills out[] (cap kMaxPrims) and returns the count. The name bar is the top 60 % of the banner and the health bar the rest (the banner is the union
// of LBL_NAME and PB_HEALTH). Pills are the model's containers (hidden groups have none); buttons are the model's rects, first 16 per group.
inline int buildPrims(const Model& m, Prim* out, int cap) {
    int n = 0;
    auto add = [&](int label, int kind, ch::Rect r, int g, int slot, float a) { if (n < cap && r.w > 0 && r.h > 0) out[n++] = Prim{label, kind, r, g, slot, a}; };
    add(kLblScreen, PK_SCREEN, ch::Rect{0, 0, m.sw, m.sh}, -1, -1, 1.f);
    const int nameH = (m.banner.h * 60 + 50) / 100;
    add(kLblName, PK_NAME, ch::Rect{m.banner.x, m.banner.y, m.banner.w, nameH}, -1, -1, 1.f);
    add(kLblHealth, PK_HEALTH, ch::Rect{m.banner.x, m.banner.y + nameH, m.banner.w, m.banner.h - nameH}, -1, -1, 1.f);
    for (int g = 0; g < 3; ++g) {
        if (m.cont[g].w > 0 && m.cont[g].h > 0) add(kLblPill + g, PK_PILL, m.cont[g], g, -1, 0.95f);
        for (int k = 0; k < m.outN[g] && k < kDrawPerGroup && g * m.per + k < kMaxBtn; ++k) {
            const int idx = g * m.per + k;
            add(kLblBtn + g * kDrawPerGroup + k, PK_BUTTON, m.rects[idx], g, k, m.alpha[idx]);
        }
    }
    int nb = 0;   // CH7b badges: item buttons whose count passes MinCount, first kBadgeMax, rect = the live badgeRect of the button rect
    for (int k = 0; k < m.outN[2] && k < kDrawPerGroup && 2 * m.per + k < kMaxBtn && nb < kBadgeMax; ++k) {
        const int idx = 2 * m.per + k;
        char qb[8];
        if (!ch::badgeText(m.count[idx], kBadgeMinCount, qb, sizeof qb)) continue;
        ch::Rect br; ch::badgeRect(m.rects[idx], &br);
        const int before = n;
        add(kLblBadge + nb, PK_BADGE, br, 2, k, 1.f);
        if (n > before) { out[n - 1].count = m.count[idx]; ++nb; }
    }
    for (int g = 0; g < 3; ++g) {   // CH7c "+N": entries below the first window, in the pill's bottom cap (zero rect = no room = no indicator)
        const int below = m.total[g] - m.outN[g];
        if (below <= 0) continue;
        ch::Rect bot; ch::moreRects(m.cont[g], m.capPad, nullptr, &bot);
        const int before = n;
        add(kLblMore + g, PK_MORE, bot, g, -1, 1.f);
        if (n > before) out[n - 1].count = static_cast<uint32_t>(below);
    }
    return n;
}

}  // namespace chprev
