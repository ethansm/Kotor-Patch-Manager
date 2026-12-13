// CompareBand.h - pure, engine-free decision helpers for the inventory compare band (S10-b).
#pragma once
#include <string.h>
#include <stdio.h>

namespace cband {

struct Key {
    unsigned panel = 0, rawId = 0, creature = 0;
    unsigned slot[7] = {0, 0, 0, 0, 0, 0, 0};   // right, left, armor, head, gauntlet, implant, belt item ids (no stack count)
    bool operator==(const Key& o) const {
        if (panel != o.panel || rawId != o.rawId || creature != o.creature) return false;
        for (int i = 0; i < 7; ++i) if (slot[i] != o.slot[i]) return false;
        return true;
    }
};

inline bool shouldShow(bool cfgOn, unsigned creature, unsigned rawId, bool factsOk, unsigned nBand) {
    return cfgOn && creature != 0 && rawId != 0 && rawId != 0x7F000000u && factsOk && nBand > 0;
}

inline bool changed(const Key& last, bool lastValid, const Key& now) { return !lastValid || !(last == now); }

// Copies band[idx] when idx < nBand, else writes "". dst is always null-terminated within dstSize.
inline void lineOrEmpty(char* dst, unsigned dstSize, const char (*band)[32], unsigned nBand, unsigned idx) {
    if (!dst || dstSize == 0) return;
    dst[0] = 0;
    if (!band || idx >= nBand) return;
    unsigned i = 0;
    for (; i + 1 < dstSize && i < 32 && band[idx][i]; ++i) dst[i] = band[idx][i];
    dst[i] = 0;
}

inline unsigned labelsToShow(bool show, unsigned nBand) { return !show ? 0u : (nBand < 2u ? nBand : 2u); }


// ---- compare box (replaces the two band labels): row text -> name | value split and colour kind (pure, host-tested) ----
enum RowKind { RK_Plain = 0, RK_Header = 1, RK_Up = 2, RK_Down = 3, RK_Dim = 4 };

// Index where the value column starts for a "<name> <from> -> <to> (...)" row (the space after the name is skipped), or 0 = no split
// (single label). The value starts at the first space-separated token that begins with a digit, "none" or "--" and lies before " -> ".
// Two-cell line "<left>\x1f<right>" (ItemCompare.h kPairSep, pinned equal by a static_assert in InventorySortFilter.cpp): index of the
// separator, or 0 = not a pair. Left cell is drawn left-aligned, right cell right-aligned.
constexpr char kPairSep = '\x1f';
inline unsigned pairAt(const char* t) {
    if (!t) return 0;
    const char* p = strchr(t, kPairSep);
    return p && p != t ? static_cast<unsigned>(p - t) : 0;
}

// Cells of a packed line: fills start[c]/len[c] (up to maxCells), returns the count (1 = a plain line, 0 = null/empty).
inline unsigned splitCells(const char* t, unsigned* start, unsigned* len, unsigned maxCells) {
    if (!t || !t[0] || !maxCells) return 0;
    unsigned n = 0, b = 0;
    for (unsigned i = 0;; ++i) {
        if (t[i] == kPairSep || t[i] == 0) {
            if (n < maxCells) { start[n] = b; len[n] = i - b; ++n; }
            if (t[i] == 0) break;
            b = i + 1;
        }
    }
    return n;
}

// Even spacing for n cells of draw widths d[], across span: the first cell flush left, the last flush right, equal gaps between (the leftover
// pixels of the integer division go to the last gap). Returns the gap. Cells that do not fit are laid end to end with gap 0 (the caller cuts).
inline int flowOffsets(const int* d, unsigned n, int span, int* off) {
    if (!n) return 0;
    off[0] = 0;
    if (n == 1) return 0;
    int total = 0; for (unsigned i = 0; i < n; ++i) total += d[i];
    int gap = (span - total) / static_cast<int>(n - 1); if (gap < 0) gap = 0;
    for (unsigned i = 1; i < n; ++i) off[i] = off[i - 1] + d[i - 1] + gap;
    const int lastFlush = span - d[n - 1];
    if (lastFlush > off[n - 1]) off[n - 1] = lastFlush;
    return gap;
}

inline unsigned splitName(const char* t) {
    if (!t || pairAt(t)) return 0;
    const char* arrow = strstr(t, " -> ");
    if (!arrow) return 0;
    const char* to = arrow + 4;
    if (*to == '+' || *to == '-') ++to;
    const bool toNum = *to >= '0' && *to <= '9';   // "Save: Fort 1 -> 2 (+1)": a bare-number "to" value splits even after a colon
    for (const char* p = t; p < arrow; ++p) {
        if (*p != ' ' || p == t) continue;
        const char c = p[1];
        if (!toNum && memchr(t, ':', static_cast<size_t>(p - t))) return 0;   // "Changed: Regen 1 -> Regen 2": prop rows carry a kind prefix and are one label (review r03 F1)
        if ((c >= '0' && c <= '9') || !strncmp(p + 1, "none", 4) || !strncmp(p + 1, "--", 2)) return static_cast<unsigned>(p + 1 - t);
    }
    return 0;
}

inline RowKind rowKind(const char* t, bool isHeader) {
    if (!t || !t[0]) return RK_Plain;
    if (isHeader) return RK_Header;
    if (strstr(t, "(changed)")) return RK_Plain;   // direction unknown (penalty/magnitude rows): never red or gold
    if (strstr(t, "(up") || strstr(t, "(+")) return RK_Up;
    if (strstr(t, "(down") || strstr(t, "(-")) return RK_Down;
    if (t[0] == '+' && t[1] == ' ') return RK_Up;     // "+ Damage Immunity: Cold 30%" (gained prop)
    if (t[0] == '-' && t[1] == ' ') return RK_Down;
    if (!strncmp(t, "Also unequips", 13)) return RK_Down;   // a two-hander displaces the left-hand item
    if (!strncmp(t, "Cannot equip", 12) || !strncmp(t, "Can't equip", 11)) return RK_Down;   // production text: "Can't equip this" (ItemCompare.h)
    if (!strncmp(t, "Not compared", 12) || strstr(t, " not compared") || strstr(t, " more")) return RK_Dim;   // production: "N props not compared"
    if ((t[0] == '+' || t[0] == '-') && t[1] >= '0' && t[1] <= '9') return t[0] == '+' ? RK_Up : RK_Down;   // net stat rows: "+2 Attack", "-1 Deflection"   // "- Damage Bonus: Bludgeoning 2" (lost prop)
    return RK_Plain;
}

// ---- block display lines: a title row "<Equipped> vs <Viewed>" on top ----
// itemcmp block = ["vs Gloves: Name", row1, row2, ...] (single target) or ["vs Right Hand: A", "vs Left Hand: B", rows...] (multi).
// Single target: the header line is replaced by one title row "<equipped name> vs <viewed name>" (empty slot: "Empty vs <viewed>"), then the
// body rows follow, so the row count is unchanged. Each name is cut with "..." to share kTitleChars (a name that fits keeps its full length).
// Multi target: every "vs " is dropped and the slot kept ("Right Hand: A"), no title. hdr stays empty (the right-hand label is unused).
constexpr unsigned kTitleChars = 48;
inline bool startsVs(const char* t) { return t && t[0] == 'v' && t[1] == 's' && t[2] == ' '; }
inline void cutDots(char* dst, unsigned n, const char* src, unsigned maxChars) {
    const unsigned len = static_cast<unsigned>(strlen(src));
    if (len <= maxChars) { snprintf(dst, n, "%s", src); return; }
    unsigned c = maxChars > 3 ? maxChars - 3 : 0; while (c > 0 && src[c - 1] == ' ') --c;
    snprintf(dst, n, "%.*s...", static_cast<int>(c), src);
}
inline void titleOf(const char* viewed, const char* header, char* out, unsigned n) {
    char eq[64];
    const char* p = startsVs(header) ? header + 3 : header;
    const char* colon = strstr(p, ": ");
    const char* name = colon ? colon + 2 : p;
    snprintf(eq, sizeof eq, "%s", !strcmp(name, "empty") ? "Empty" : name);
    const unsigned avail = kTitleChars - 4;   // " vs "
    const unsigned vl = static_cast<unsigned>(strlen(viewed)), el = static_cast<unsigned>(strlen(eq));
    unsigned vmax = vl, emax = el;
    if (vl + el > avail) {   // the shorter name keeps up to half, the other gets the rest
        const unsigned half = avail / 2;
        if (vl <= half) emax = avail - vl; else if (el <= half) vmax = avail - el; else { vmax = half; emax = avail - half; }
    }
    char a[64], b[64];
    cutDots(a, sizeof a, viewed, vmax); cutDots(b, sizeof b, eq, emax);
    snprintf(out, n, "%s vs %s", b, a);   // equipped -> selected, the order of the stat arrows
}
inline unsigned displayLines(const char (*in)[64], unsigned n, char (*out)[64], unsigned maxOut, char* hdr, const char* viewed) {
    hdr[0] = 0;
    if (!n || !maxOut) return 0;
    unsigned no = 0;
    const bool single = n >= 2 && startsVs(in[0]) && !startsVs(in[1]);
    if (single && viewed && viewed[0]) {
        titleOf(viewed, in[0], out[no++], 64);
        for (unsigned i = 1; i < n && no < maxOut; ++i) snprintf(out[no++], 64, "%s", in[i]);
        return no;
    }
    for (unsigned i = 0; i < n && no < maxOut; ++i) snprintf(out[no++], 64, "%s", startsVs(in[i]) ? in[i] + 3 : in[i]);
    return no;
}

// Scroll view of the compare box. The condensed block is the resting view; the wheel over the box enters the full view (every row on its own
// line, `window` body rows at a time) and walks it. Up past the first row leaves it. steps: + = wheel up (toward the top), - = wheel down.
struct Scroll { bool full = false; int off = 0; };
inline int scrollMaxOff(unsigned nBody, unsigned window) { return nBody > window ? static_cast<int>(nBody - window) : 0; }
// True when the state changed (the box must be redrawn).
inline bool scrollStep(Scroll* s, int steps, unsigned nBody, unsigned window) {
    const Scroll before = *s;
    const int mx = scrollMaxOff(nBody, window);
    for (; steps < 0; ++steps) { if (!s->full) { s->full = true; s->off = 0; } else if (s->off < mx) ++s->off; }
    for (; steps > 0; --steps) { if (s->full) { if (s->off > 0) --s->off; else s->full = false; } }
    if (s->off > mx) s->off = mx;
    return s->full != before.full || s->off != before.off;
}
// A select is scrollable when the full view shows something the resting block does not: more lines, or any packed line.
inline bool scrollable(unsigned nFull, unsigned nBlock, bool anyPacked) { return nFull > 0 && (nFull != nBlock || anyPacked); }

// Name column width: widest split name (px, already padded) capped at cap; none measured -> cap.
inline int nameColumnW(const int* w, unsigned n, int cap) {
    int m = 0;
    for (unsigned i = 0; i < n; ++i) if (w && w[i] > m) m = w[i];
    return (m == 0 || m > cap) ? cap : m;
}

}  // namespace cband
