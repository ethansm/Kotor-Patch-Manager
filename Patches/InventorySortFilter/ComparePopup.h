// ComparePopup.h -- pure logic for the equip-compare debug popup (gear button + a window listing every compare row). No engine calls.
// The window overlays the equip panel's description area; each row is one label showing one CompareOut.full line ('\x1f' cells joined by " | ").
#pragma once
#include <cstring>
#include <cstdio>

namespace cpop {

constexpr int kRows = 16;   // label rows built per panel: row 0 = title/position, rows 1.. = content
struct Rect { int x, y, w, h; };
inline bool contains(const Rect& r, int x, int y) { return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

struct Layout { Rect frame; Rect gear; Rect row[kRows]; int nRows; bool ok; };

// Scrollbar gutter px of the description list: original width minus the client width (CSWGuiListBox::SetExtent 0x41D710 always reserves it).
// Implausible reads (client unread/0, negative, wider than a third of the list) -> 0.
inline int gutter(int lbW, int clientW) { const int g = lbW - clientW; return (clientW <= 0 || g < 0 || g * 3 > lbW) ? 0 : g; }

// lb* = the description list's ORIGINAL extent (the window covers it), box* = the compare box rect (the gear sits just above its top-right
// corner, left of the list's scrollbar gutter sbW so a gear click never also hits the scrollbar's down arrow), sh = screen height px,
// rowH = row pitch px (0 = derive from sh). Rows that do not fit are dropped (nRows < kRows); fewer than 3 rows -> !ok.
inline Layout compute(int lbX, int lbY, int lbW, int lbH, int boxX, int boxY, int boxW, int sh, int rowH, int sbW = 0) {
    Layout L = {};
    const int scale = sh > 0 ? sh : 600;
    const int pad = 6 * scale / 600;
    const int pitch = rowH > 0 ? rowH : 19 * scale / 600;
    const int side = 20 * scale / 600;
    if (lbW <= 2 * pad || lbH <= 2 * pad + 3 * pitch || pitch <= 0) return L;
    L.frame = Rect{lbX, lbY, lbW, lbH};
    int n = (lbH - 2 * pad) / pitch;
    if (n > kRows) n = kRows;
    L.nRows = n;
    for (int i = 0; i < n; ++i) L.row[i] = Rect{lbX + pad, lbY + pad + i * pitch, lbW - 2 * pad, pitch};
    const int sb = (sbW > 0 && sbW + side < boxW) ? sbW : 0;
    L.gear = Rect{boxX + boxW - sb - side, boxY - side, side, side};
    L.ok = n >= 3;
    return L;
}

// Content rows available for `total` lines in a window of nRows (row 0 is the title).
inline int window(int nRows) { return nRows > 1 ? nRows - 1 : 0; }
// Clamp a scroll offset to [0, total - window].
inline int clampOff(int off, int total, int win) { const int mx = total > win ? total - win : 0; return off < 0 ? 0 : off > mx ? mx : off; }
// Wheel steps (positive = up) applied to the offset; true when it changed.
inline bool scroll(int* off, int steps, int total, int win) { const int n = clampOff(*off - steps, total, win); const bool ch = n != *off; *off = n; return ch; }

// "a\x1fb\x1fc" -> "a | b | c" (truncated to sz-1).
inline void flatten(const char* in, char* out, unsigned sz) {
    if (!out || sz == 0) return;
    unsigned o = 0;
    for (const char* p = in ? in : ""; *p && o + 1 < sz; ++p) {
        if (*p == '\x1f') { for (const char* s = " | "; *s && o + 1 < sz; ++s) out[o++] = *s; }
        else out[o++] = *p;
    }
    out[o] = 0;
}

// Title row: "Compare debug  3-12/40" (1-based first..last of the visible content lines), "Compare debug  empty" with no lines.
inline void title(char* out, unsigned sz, int off, int total, int win) {
    if (total <= 0) { snprintf(out, sz, "Compare debug  empty"); return; }
    const int last = off + win < total ? off + win : total;
    snprintf(out, sz, "Compare debug  %d-%d/%d", off + 1, last, total);
}

// One frame of the gear: a press on the gear toggles the window; any other press leaves it as it is (the gear is the only close).
// Returns the new open state.
inline bool step(bool open, bool pressEdge, bool foreground, int cx, int cy, const Layout& L) {
    if (!pressEdge || !foreground || !L.ok) return open;
    if (contains(L.gear, cx, cy)) return !open;
    return open;
}

}  // namespace cpop
