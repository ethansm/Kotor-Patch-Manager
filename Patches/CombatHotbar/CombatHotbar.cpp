// Combat Action Hotbar (Mod 31, 0.13.0-dev: probe + CH2 invoke keys + CH3b arrow hide + CH4c own buttons replacing the vanilla target boxes + CH4d per-group pill containers + CH4e content-sized pills + CH5 profile pin/hide/sort + CH7a rich tooltips + CH7b count badges + CH7c per-section scrolling; consumer of hud-host)
// Diagnostic probe for CSWGuiTargetActionMenu (hud + 0xCC).
// Safely reads and logs target action groups when an enemy is targeted.
// 0.2.0: no own hook any more. hud-host owns the PopulateMenus hook (0x00743540) and calls onTargetMenu through k2.hud@1
// (K2HUD_TARGET_MENU_PRE). Connects once in KPatchInit, so hud-host must be listed before combat-hotbar in the config:
// there is no hook of ours to retry g_hud.poll() from.
// 0.3.0-dev: CH2 invoke keys (INI [Invoke]: Ctrl/Shift-masked F9..F11 -> select the last usable entry of group g and call the engine invoke
// wrapper 0x00751710 (thiscall hud, g, 0)) inside TARGET_MENU_PRE; CH3b (INI [Arrows] Hide=1) clears bit1 of the carousel arrow controls
// (menu+0x43C / +0x60C, stride 0x750, 3 each) in TARGET_MENU_POST (priority 100).
// 0.4.0-dev: CH4b clickable icon buttons (INI [Buttons] Enabled/Cols/MaxRows/Gap). K2HUD_BUILD (hud-host 0.3.0+) creates 3*Cols*MaxRows hidden
// labels from LBL_QUEUE1 while the HUD layout is open; TARGET_MENU_POST lays them out under the three vanilla group boxes (ch::layoutGroupGrid,
// 2 columns per group, row-major), fills icon/alpha/tooltip from the group entries and invokes the clicked entry (same path as the CH2 keys).
// 0.5.0-dev: CH4c replaces the three vanilla target-menu group boxes (BTN/LBL/UP/DOWN, bit1 cleared every POST) with our own vanilla-styled buttons
// (lbl_miscroll_f frame, lbl_miscroll_hi on hover, entry icon inset on top = 2 labels per slot). TARGET_MENU_POST now runs at the PopulateMenus tail
// (hud-host 0.4.0), after the engine wrote the menu origin and before anything is drawn, so origin reads are zero-lag. ch::layoutBannerGrid puts three
// columns under the banner (LBL_NAME + PB_HEALTH); while the cursor is over the grid the origin menu+0x1648/+0x164C is frozen (written back) so the banner
// stops following the target. INI [Buttons] Replace/Cols/MaxRows/BtnPx/Pad/GroupGap/Inset/ClickSound (Gap is gone); hover plays GUI sound 1, a click ClickSound.
// 0.6.0-dev: CH4d draws one vanilla pill container per target-menu group behind the buttons (3 labels from LBL_QUEUE1 created in BUILD before the slot labels, so they
// draw underneath; lbl_miscroll_f art). ch::layoutBannerGroups sizes the pills (INI [Buttons] CapPad = top/bottom padding, SidePad = left/right padding) and puts the
// buttons inside; empty groups keep their pill. Tint and alpha of each pill (and of that group's button frames) are copied live every POST from the hidden vanilla
// BTN_TARGETn (getBorderTint/getAlpha), so the pills keep the vanilla look; the hover highlight keeps the copied tint. The pills are clickable but carry no action,
// so a click in a gap between buttons is swallowed instead of reaching the world. The hover-freeze area is the union of last frame's three pills.
// 0.7.0-dev: CH4e hides the pill of an empty group and draws no pills at all when every group is empty (matches the vanilla row collapse in 00743850). [Buttons] ColsTotal
// (default 6) is split across the visible pills (3x2, 2x3, 1x6); every pill gets the same content-sized width and height and the set is centred under the banner
// (ch::layoutBannerPills). Reflow click guard: a click, or a hover sound, on the frame the group counts change is ignored (the buttons moved under the cursor).
// [Buttons] HideEmpty=0 restores the CH4d three-equal-pill layout (ch::layoutBannerGroups).
// 0.8.0-dev: CH5 [Profile] Pin0..2/Hide0..2 (comma lists; a token matches an entry's name exactly, or as a " "-suffix when no entry has that exact name, or a 0x engine key)
// and Sort0..2=count|engine (default count for grenades g2, by stack size +0x34); tiers are native (doc 31 sec 2H). combat_hotbar.ini hot-reloads within 1 s (FileWatch); [General] Verbose=1 (default 0) enables the per-frame/probe log lines
// 0.10.0-dev: every [Buttons] key now applies live (no reload): BUILD always creates all MaxBtn slots, Cols/MaxRows only change the per-group stride (g_per),
// and Enabled=0 just hides everything. The reflow guard also compares an order signature.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include <vector>
#include <cstdlib>
#include <string>

#include "../Common/KpLog.h"
#include "../Common/SafeRead.h"
#include "../Common/CombatTraceRead.h"
#include "../Common/HudHost.h"
#include "../Common/GuiInput.h"
#include "../Common/GameAddr.h"
#include "../Common/GuiKit.h"
#include "../Common/GuiTip.h"
#include "CombatLogic.h"
#include "../Common/TwoDA.h"
#include "../Common/Tlk.h"
#include "../Common/KeyBif.h"
#include "CombatTip.h"
#include "../Common/FileWatch.h"
#define INIW_FILE_API 1   // ModConfigDecl.h ini-bound rows write through IniWrite.h's file API (doc 46)
#define MCDECL_FILE_API 1
#include "../Common/ProviderClient.h"
#include "../Common/ModConfigDecl.h"
#include "../Common/PreviewCanvas.h"
#include "CombatPage.h"

KP_LOG_PATCH("combat-hotbar");

namespace {

constexpr unsigned SiteBase = 0x6F00;
constexpr unsigned S_Menu   = SiteBase + 0x10;
constexpr unsigned S_Group  = SiteBase + 0x20;
constexpr unsigned S_Entry  = SiteBase + 0x30;
constexpr unsigned S_Menu2  = SiteBase + 0x40;
constexpr unsigned S_InvRd  = SiteBase + 0x50;   // CH2 reads (target type, group header, entries, selection slot)
constexpr unsigned S_InvWr  = SiteBase + 0x60;   // CH2 selection slot write probe
constexpr unsigned S_ArrWr  = SiteBase + 0x70;   // CH3b arrow flag write probe
constexpr unsigned S_BtnRd  = SiteBase + 0x80;   // CH4b reads (menu origin, 1BAC flag, screen size, entry name)
constexpr unsigned S_ProjRd = SiteBase + 0x90;   // CH4b BUILD projection flag read / write / restore
constexpr unsigned S_ProjWr = SiteBase + 0x91;
constexpr unsigned S_ProjRs = SiteBase + 0x92;
constexpr unsigned S_OrgWr  = SiteBase + 0xA0;   // CH4c menu origin (+0x1648/+0x164C) freeze write probe
constexpr unsigned S_VanWr  = SiteBase + 0xA1;   // CH4c vanilla group control flag write probe (hide / restore)
constexpr unsigned SiteCState = SiteBase + 0xB0; // CSTATE HUD combat flag read (CombatTraceRead.h)

constexpr uintptr_t HudTargetInvoke = 0x00751710;   // thiscall (hud, group, 0), RET 8; reads the selected key (fallback entry[0])

constexpr int EntryStride = 0x3C;
constexpr int MaxEntriesToLog = 8;

KP_CHANNEL(chMain, "main");
KP_CHANNEL(chTarget, "target");
KP_CHANNEL(chTip, "tip");

// CSTATE: change-gated combat edge line (CombatTrace.h). Read-only; VIS lines carry the same state as a " [c=.. p=.. m=..]" suffix.
ctrace::Tracker g_ctrace;
ctrace::CombatState g_cstate;
void cstateSink(const char* line) { KP_LOGV(chMain, KPLOG_INFO, "%s", line); }

// Only stores the path and the level (no I/O): safe from a static initialiser.
const bool g_fallbackSet = (KpLog_SetFallbackFile("combat-hotbar_log.txt"), KpLog_SetFallbackLevel(KPLOG_INFO), true);

struct TargetState {
    uintptr_t targetObj = 0;
    int8_t targetType = -1;
    int counts[3] = { -1, -1, -1 };
    int32_t selKeys[3] = { -1, -1, -1 };
    DWORD lastLogTick = 0;
};

TargetState g_state;
k2hud::Client g_hud;

struct Config {
    bool invokeEnabled = true;
    int mod = 3;                 // bit0 Ctrl, bit1 Shift (must match exactly)
    int keys[ch::kNumCats] = { 0x78, 0x79, 0x7A, 0x7B };   // VK_F9..VK_F12
    bool keepSelection = false;
    bool hideArrows = false;
    bool btnEnabled = true;      // CH4b [Buttons]
    int cols = 2;                // 1..4
    int maxRows = 4;             // 1..8
    bool replace = true;         // CH4c: hide the vanilla group controls
    int btnPx = 0;               // 0 = auto (vanilla BTN width / 2, capped by fit), else 8..256
    int pad = ch::kDefaultPad;                 // was 4: 0..32 px between buttons / rows
    int groupGap = ch::kDefaultGroupGap;       // was 8: 0..64 px between the group columns
    int inset = 3;                             // 0..16 px icon inset inside the frame
    int clickSound = 0;                        // GUI sound idx on click, -1 off
    int capPad = ch::kDefaultCapPad;           // was 10: 0..64 px above/below the buttons inside a group pill
    int sidePad = ch::kDefaultSidePad;         // was 6: 0..64 px left/right of the buttons inside a group pill
    int hideEmpty = 1;                         // CH4e 0/1: hide the pill of an empty group, content-sized centred pills (0 = CH4d equal pills)
    int colsTotal = 6;                         // CH4e 1..12: button columns split across the visible pills (6 = 3x2, 2x3, 1x6)
    bool verbose = false;                      // CH6 [General] Verbose: per-frame / probe logging (default off)
    int tipDetail = 2;                         // CH7a [Tips] Detail 0 = name only, 1 = + kind line, 2 = + description / "Not usable right now"
    bool badges = true;                        // CH7b [Badges] Count 0/1: stack-count number bottom-right of each item icon
    int badgeMin = 2;                          // CH7b [Badges] MinCount 1..99: smallest stack that gets a number
    bool scrollOn = true;                      // CH7c [Scroll] Enabled 0/1: wheel over an overflowing pill + "+N" clicks scroll that category
    int scrollStep = 0;                        // CH7c [Scroll] Step 0..8: entries per scroll step, 0 = one row (the pill's column count)
} g_cfg;

// CH7c wheel state shared with the gui-input window-thread callback (Interlocked writes; the callback only reads the pill rects and the mask).
volatile LONG g_scrollOn = 1;                  // = g_cfg.scrollOn
volatile LONG g_wheelAcc[ch::kNumCats] = {};   // wheel delta not yet applied, per category (drained each POST)
volatile LONG g_pillPub[ch::kNumCats][4] = {}; // last drawn pill rects in engine px (w = 0: no pill)
volatile LONG g_pubSize[2] = {};               // engine screen size the rects were laid out in
volatile LONG g_pillScrollable = 0;            // bit g: category g overflows its window
volatile LONG g_pubTick = 0;                   // GetTickCount of the last publish (stale > 250 ms -> the wheel passes through)
k2input::Client g_input;

// CH6: high-volume and probe log lines only when [General] Verbose=1. Lines the log analyzers parse (profile:, config: reloaded, pills: visible=, click g=) and warnings stay on KP_LOGV.
#define CH_VLOG(ch, lvl, ...) do { if (g_cfg.verbose) KP_LOGV(ch, lvl, __VA_ARGS__); } while (0)
ch::KeyEdge g_edge[ch::kNumCats];
int g_arrowState = -1;   // -1 never applied, 0 failed, 1 applied (log on change only)

const char* const IniPath = ".\\combat_hotbar.ini";   // ".\\" prefix: GetPrivateProfile*A with a bare name looks in the Windows dir

int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

void loadIni() {
    g_cfg.invokeEnabled = GetPrivateProfileIntA("Invoke", "Enabled", 1, IniPath) != 0;
    g_cfg.mod = GetPrivateProfileIntA("Invoke", "Mod", 3, IniPath) & 3;
    const int defKeys[ch::kNumCats] = { 0x78, 0x79, 0x7A, 0x7B };
    const char* const names[ch::kNumCats] = { "Key0", "Key1", "Key2", "Key3" };
    for (int i = 0; i < ch::kNumCats; ++i) {
        int k = GetPrivateProfileIntA("Invoke", names[i], defKeys[i], IniPath);
        g_cfg.keys[i] = (k > 0 && k <= 0xFF) ? k : defKeys[i];
    }
    g_cfg.keepSelection = GetPrivateProfileIntA("Invoke", "KeepSelection", 0, IniPath) != 0;
    g_cfg.hideArrows = GetPrivateProfileIntA("Arrows", "Hide", 0, IniPath) != 0;
    g_cfg.btnEnabled = GetPrivateProfileIntA("Buttons", "Enabled", 1, IniPath) != 0;
    g_cfg.cols = clampInt(GetPrivateProfileIntA("Buttons", "Cols", 2, IniPath), 1, 4);
    g_cfg.maxRows = clampInt(GetPrivateProfileIntA("Buttons", "MaxRows", 4, IniPath), 1, 8);
    g_cfg.replace = GetPrivateProfileIntA("Buttons", "Replace", 1, IniPath) != 0;
    const int bp = GetPrivateProfileIntA("Buttons", "BtnPx", 0, IniPath);
    g_cfg.btnPx = bp <= 0 ? 0 : clampInt(bp, 8, 256);
    g_cfg.pad = clampInt(GetPrivateProfileIntA("Buttons", "Pad", ch::kDefaultPad, IniPath), 0, 32);
    g_cfg.groupGap = clampInt(GetPrivateProfileIntA("Buttons", "GroupGap", ch::kDefaultGroupGap, IniPath), 0, 64);
    g_cfg.inset = clampInt(GetPrivateProfileIntA("Buttons", "Inset", 3, IniPath), 0, 16);
    g_cfg.clickSound = clampInt(GetPrivateProfileIntA("Buttons", "ClickSound", 0, IniPath), -1, 18);
    g_cfg.capPad = clampInt(GetPrivateProfileIntA("Buttons", "CapPad", ch::kDefaultCapPad, IniPath), 0, 64);
    g_cfg.sidePad = clampInt(GetPrivateProfileIntA("Buttons", "SidePad", ch::kDefaultSidePad, IniPath), 0, 64);
    g_cfg.hideEmpty = GetPrivateProfileIntA("Buttons", "HideEmpty", 1, IniPath) != 0 ? 1 : 0;
    g_cfg.colsTotal = clampInt(GetPrivateProfileIntA("Buttons", "ColsTotal", 6, IniPath), 1, 12);
    g_cfg.verbose = GetPrivateProfileIntA("General", "Verbose", 0, IniPath) != 0;
    g_cfg.tipDetail = clampInt(GetPrivateProfileIntA("Tips", "Detail", 2, IniPath), 0, 2);
    g_cfg.badges = GetPrivateProfileIntA("Badges", "Count", 1, IniPath) != 0;
    g_cfg.badgeMin = clampInt(GetPrivateProfileIntA("Badges", "MinCount", 2, IniPath), 1, 99);
    g_cfg.scrollOn = GetPrivateProfileIntA("Scroll", "Enabled", 1, IniPath) != 0;
    g_cfg.scrollStep = clampInt(GetPrivateProfileIntA("Scroll", "Step", 0, IniPath), 0, 8);
    InterlockedExchange(&g_scrollOn, g_cfg.scrollOn ? 1 : 0);
    KP_LOGV(chMain, KPLOG_INFO, "config: invoke=%d mod=%d keys=[%02x,%02x,%02x,%02x] keepSelection=%d arrowsHide=%d buttons=%d replace=%d cols=%d maxRows=%d btnPx=%d pad=%d groupGap=%d inset=%d clickSound=%d capPad=%d sidePad=%d hideEmpty=%d colsTotal=%d tipDetail=%d badges=%d badgeMin=%d scroll=%d step=%d",
            (int)g_cfg.invokeEnabled, g_cfg.mod, g_cfg.keys[0], g_cfg.keys[1], g_cfg.keys[2], g_cfg.keys[3], (int)g_cfg.keepSelection, (int)g_cfg.hideArrows,
            (int)g_cfg.btnEnabled, (int)g_cfg.replace, g_cfg.cols, g_cfg.maxRows, g_cfg.btnPx, g_cfg.pad, g_cfg.groupGap, g_cfg.inset, g_cfg.clickSound, g_cfg.capPad, g_cfg.sidePad, g_cfg.hideEmpty, g_cfg.colsTotal, g_cfg.tipDetail, (int)g_cfg.badges, g_cfg.badgeMin, (int)g_cfg.scrollOn, g_cfg.scrollStep);
}

ch::Profile g_prof;
ch::Category3Profile g_prof3;
filewatch::ReloadPoll g_iniPoll;
static char g_names[2][ch::kMaxGroup][64];                    // CH5 entry names for engine groups 0..1 (engine order)
static char g_rawItemNames[ch::kMaxRawItems][64]; // entry names for engine group 2 (scanned up to 32 before Cat 2/3 split)
static uint32_t g_nameSig[3];
static bool g_nameValid[3];

void loadProfile() {
    ch::defaultProfile(g_prof);
    ch::defaultCategory3Profile(g_prof3);
    static const char* const keys[9] = { "Pin0", "Pin1", "Pin2", "Hide0", "Hide1", "Hide2", "Sort0", "Sort1", "Sort2" };
    for (int i = 0; i < 9; ++i) {
        char buf[512] = { 0 };
        GetPrivateProfileStringA("Profile", keys[i], "", buf, sizeof(buf), IniPath);
        if (!buf[0]) continue;   // empty: default (Sort keeps the default mode)
        if (!ch::parseProfileLine(g_prof, keys[i], buf)) KP_LOGV(chMain, KPLOG_WARN, "profile: %s=%s not understood", keys[i], buf);
    }
    static const char* const keys3[3] = { "Pin3", "Hide3", "Sort3" };
    for (int i = 0; i < 3; ++i) {
        char buf[512] = { 0 };
        GetPrivateProfileStringA("Profile", keys3[i], "", buf, sizeof(buf), IniPath);
        if (!buf[0]) continue;
        if (!ch::parseCategory3ProfileLine(g_prof3, keys3[i], buf)) KP_LOGV(chMain, KPLOG_WARN, "profile: %s=%s not understood", keys3[i], buf);
    }
    char raw[1024] = { 0 }, raw3[512] = { 0 }, line[1600] = { 0 };
    const int n = ch::formatProfile(g_prof, raw, sizeof(raw));
    const int n3 = ch::formatCategory3Profile(g_prof3, raw3, sizeof(raw3));
    int o = 0;
    auto appendFlat = [&](const char* src, int slen) {
        for (int i = 0; slen > 0 && i < slen && o < (int)sizeof(line) - 3; ++i) {
            if (src[i] == '\n') { line[o++] = ';'; line[o++] = ' '; } else line[o++] = src[i];
        }
    };
    appendFlat(raw, n);
    if (n3 > 0 && o < (int)sizeof(line) - 5) {
        if (o > 0) { line[o++] = ';'; line[o++] = ' '; }
        appendFlat(raw3, n3);
    }
    line[o] = 0;
    KP_LOGV(chMain, KPLOG_INFO, "profile: %s", line);
}

bool modifiersMatch() {
    const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    return ctrl == ((g_cfg.mod & 1) != 0) && shift == ((g_cfg.mod & 2) != 0);
}

// Read up to maxEntries from engine group g (0..2) into out[]. Returns the count read; *baseOut = entry array base (0 = none).
int readRawEntries(uintptr_t menu, int g, ch::EntryView* out, int maxEntries, uintptr_t* baseOut) {
    if (baseOut) *baseOut = 0;
    if (!out || maxEntries <= 0) return 0;
    memset(out, 0, sizeof(ch::EntryView) * (size_t)maxEntries);
    int count = 0; uintptr_t base = 0;
    saferead::readAt(S_InvRd, menu, g * 12 + 4, &count);
    saferead::readAt(S_InvRd, menu, g * 12, &base);
    if (baseOut) *baseOut = base;
    const int cap = (!base || count < 0) ? 0 : (count > maxEntries ? maxEntries : count);
    int n = 0;
    for (; n < cap; ++n) {
        uintptr_t e = base + (uintptr_t)n * EntryStride;
        uint32_t flags = 0;
        if (!saferead::readAt(S_InvRd, e, 0x08, &out[n].key) || !saferead::readAt(S_InvRd, e, 0x1C, &out[n].owner) || !saferead::readAt(S_InvRd, e, 0x30, &flags)) break;
        out[n].usable = (flags & 1) != 0;
        saferead::readResRef16(S_InvRd, e + 0x20, out[n].icon, 0);
        if (!saferead::readAt(S_InvRd, e, 0x34, &out[n].count)) out[n].count = 0;
    }
    return n;
}

// Snapshot of group g (count clamped to ch::kMaxGroup, entries read until the first unreadable one). *baseOut = the entry array base (0 = none).
void readGroup(uintptr_t menu, int g, ch::GroupView* gv, uintptr_t* baseOut) {
    memset(gv, 0, sizeof(*gv));
    gv->count = readRawEntries(menu, g, gv->e, ch::kMaxGroup, baseOut);
}

// Returns true when the engine invoke ran. Select entry ev of group g for target type `type` (selection slot menu+0x24+type*12+g*4 := key), call the engine invoke wrapper, restore the slot.
bool invokeEntry(uintptr_t hud, uintptr_t menu, int g, int type, int idx, const ch::EntryView& ev) {
    int32_t* slot = reinterpret_cast<int32_t*>(menu + 0x24 + (uintptr_t)type * 12 + (uintptr_t)g * 4);
    int32_t oldSel = 0;
    if (!saferead::readAt(S_InvRd, reinterpret_cast<uintptr_t>(slot), 0, &oldSel)) { KP_LOGV(chTarget, KPLOG_WARN, "invoke g%d: skip, selection slot unreadable", g); return false; }
    if (!saferead::probeWrite(S_InvWr, slot, 4)) { KP_LOGV(chTarget, KPLOG_WARN, "invoke g%d: skip, not writable (slot=%p)", g, (void*)slot); return false; }
    KP_LOGV(chTarget, KPLOG_INFO, "invoke g%d: pre idx=%d key=%08x oldSel=%08x owner=%08x usable=%d type=%d count=%u slot=%p",
            g, idx, (unsigned)ev.key, (unsigned)oldSel, (unsigned)ev.owner, (int)ev.usable, type, (unsigned)ev.count, (void*)slot);
    *slot = static_cast<int32_t>(ev.key);
    using Fn = void(__thiscall*)(void*, int, int);
    reinterpret_cast<Fn>(HudTargetInvoke)(reinterpret_cast<void*>(hud), g, 0);
    int32_t selAfter = 0;
    saferead::readAt(S_InvRd, reinterpret_cast<uintptr_t>(slot), 0, &selAfter);
    bool restored = false;
    if (!g_cfg.keepSelection && selAfter == static_cast<int32_t>(ev.key) && saferead::probeWrite(S_InvWr, slot, 4)) { *slot = oldSel; restored = true; }
    KP_LOGV(chTarget, KPLOG_INFO, "invoke g%d: returned selAfter=%08x restored=%d", g, (unsigned)selAfter, (int)restored);
    return true;
}

// CH2 key path: the last usable owned entry of display category g (0..3; categories 2 & 3 split engine group 2).
void invokeGroup(uintptr_t hud, uintptr_t menu, int g) {
    int8_t type = -1;
    if (!saferead::readAt(S_InvRd, menu, 0x1BAA, &type) || type < 0 || type > 3) { KP_LOGV(chTarget, KPLOG_INFO, "invoke g%d: skip, no target (type=%d)", g, (int)type); return; }
    const int engGroup = ch::engineGroupForCategory(g);
    ch::GroupView gv; uintptr_t base = 0;
    if (g < 2) {
        readGroup(menu, engGroup, &gv, &base);
    } else {
        ch::EntryView rawItems[ch::kMaxRawItems];
        const int nRaw = readRawEntries(menu, engGroup, rawItems, ch::kMaxRawItems, &base);
        char rawNames[ch::kMaxRawItems][64]; memset(rawNames, 0, sizeof(rawNames));
        if (base) {
            for (int i = 0; i < nRaw; ++i) {
                if (saferead::readExo(S_InvRd, base + (uintptr_t)i * EntryStride, rawNames[i], sizeof(rawNames[i])) <= 0) rawNames[i][0] = 0;
            }
        }
        ch::GroupView gre, roc;
        ch::splitItemEntries(rawItems, nRaw, rawNames, &gre, nullptr, &roc, nullptr);
        gv = (g == 3) ? roc : gre;
    }
    const int idx = ch::pickInvokeEntry(gv, type);
    if (idx < 0) { KP_LOGV(chTarget, KPLOG_INFO, "invoke g%d: skip, no entry (type=%d count=%d)", g, (int)type, gv.count); return; }
    invokeEntry(hud, menu, engGroup, type, idx, gv.e[idx]);
}

void pollInvokeKeys(const K2HudContext* ctx) {
    if (!g_cfg.invokeEnabled) return;
    const bool active = guikit::detail::winForeground() && modifiersMatch();
    for (int g = 0; g < ch::kNumCats; ++g) {
        const bool down = active && (GetAsyncKeyState(g_cfg.keys[g]) & 0x8000) != 0;
        if (!g_edge[g].update(down)) continue;
        KP_LOGV(chTarget, KPLOG_INFO, "key g%d pressed: vk=%02x hud=%d", g, (unsigned)g_cfg.keys[g], ctx->hud ? 1 : 0);
        if (ctx->hud) invokeGroup(static_cast<uintptr_t>(static_cast<uint32_t>(ctx->hud)), static_cast<uintptr_t>(static_cast<uint32_t>(ctx->menu)), g);
    }
}

// ---- CH4c: own vanilla-styled buttons replacing the three vanilla target-menu group boxes ----
constexpr int MaxBtn = ch::kNumCats * 4 * 8;   // 4 categories * Cols max * MaxRows max
constexpr const char* FrameResref = "lbl_miscroll_f";    // doc 31b Q: 64x128 pill, stretched into a square (accepted)
constexpr const char* HiResref = "lbl_miscroll_hi";

// One engine label with change-only setters (cache = last value written).
struct Wid {
    uintptr_t c = 0;
    int vis = -1;                 // -1 unknown, 0 hidden, 1 shown
    ch::Rect rect = { 0, 0, 0, 0 };
    bool rectSet = false;
    void* fill = nullptr;
    bool fillSet = false;
    float alpha = -1.f;
    float tint[3] = { 0.f, 0.f, 0.f };
    bool tintSet = false;
};

// CH7b: one engine text label with change-only setters (font/align/fill once, colour/text/rect on change).
struct Txt {
    uintptr_t c = 0;
    int vis = -1;                 // -1 unknown, 0 hidden, 1 shown
    bool styled = false;
    uint32_t textHash = 0;        // FNV-1a of the last text written (0 = none yet)
    float col[3] = { -1.f, -1.f, -1.f };
    ch::Rect rect = { 0, 0, 0, 0 };
    bool rectSet = false;
};
// CH7c per-section scrolling: one window offset per display category, and the "+N" indicators in each pill's top [0] / bottom [1] cap.
ch::ScrollState g_scroll{};
int g_wheelRem[ch::kNumCats] = {};           // wheel delta below one notch, carried to the next frame
Txt g_more[ch::kNumCats][2];
int g_moreN[ch::kNumCats][2] = {};           // last "+N" count drawn (change-only log), 0 = hidden
int g_scrollLogOff[ch::kNumCats] = { -1, -1, -1, -1 }, g_scrollLogN[ch::kNumCats] = { -1, -1, -1, -1 }, g_scrollLogs = 0;
bool g_textDead = false;          // CH7b: the template label has no text object; badges and CH7c "+N" indicators off for the session (never retried)

struct Btn {
    Wid bg, icon;
    Txt qty;                      // CH7b stack-count badge (created last in the slot: draws on top of the icon)
    char iconName[17] = { 0 };
    bool iconSet = false;
    uint32_t tipHash = 0;   // CH7a: FNV-1a of the last tip text set (a count/usable change on the same entry re-sets the tip)
    bool tipSet = false;
    bool tipClr = false;   // native tip cleared for an empty name (tipSet stays false); avoids a clearNative every tick
};
Btn g_btn[MaxBtn];
Wid g_cont[ch::kNumCats];                     // CH4d one pill container per category (created before the slot labels so they draw behind the buttons)
int g_nBtn = 0;                    // slots created in the last BUILD
int g_per = 0;                     // Cols*MaxRows used by that BUILD
guikit::ClickEdge g_click;
ch::Rect g_lastRect[MaxBtn];       // last frame's displayed button rects (zeroed when unused)
ch::Rect g_lastCont[ch::kNumCats];            // last frame's pill rects; their union is the hover-freeze area
int g_lastN[ch::kNumCats] = { 0, 0, 0, 0 };
uint32_t g_lastSig[ch::kNumCats] = { 0, 0, 0, 0 };   // CH5 order signature of last frame (reflow guard)
bool g_haveLast = false;
int g_pillMask = -1;               // CH4e last logged visible-pill bitmask (bit g = category g has a pill), -1 = nothing logged yet
ch::FreezeState g_freeze = { false, 0, 0 };
bool g_frozenLog = false;
int g_hover = -1;                  // flat slot under the cursor, -1 none
void* g_imgFrame = nullptr;        // guikit::imageForRetry results, cached once non-null (pooled, never released)
void* g_imgHi = nullptr;
bool g_imgWarned = false;
bool g_replaced = false;           // vanilla bit1 cleared by us (Replace=1), so Replace=0 must restore it
int g_replState = -1;              // -1 never applied, 0 failed, 1 applied (log on change only)
uintptr_t g_logObj = 0; int g_logType = -2;
int g_flagLast = -1;
int g_contState[ch::kNumCats] = { -1, -1, -1, -1 };          // -1 never logged, 1 logged (log on change only)
float g_contLog[ch::kNumCats][4] = { { 0 }, { 0 }, { 0 }, { 0 } };   // last logged tint rgb + alpha per category

// VIS diagnostics: one INFO line per visibility state CHANGE of an item (shown, why, rect), capped at 64 lines per kind and process
// (kind 0 = groups, 1 = buttons, 2 = pills/build); the 65th call of a kind emits one "VIS cap reached kind=" line, so one chatty kind cannot silence the others.
struct VisState { bool set; int shown; char why[24]; int r[4]; };
VisState g_visGroup[ch::kNumCats];
VisState g_visButtons;
VisState g_visPills;
int g_visCount[3] = { 0, 0, 0 }; bool g_visCapped[3] = { false, false, false };
bool visBudget(int kind) {
    if (g_visCount[kind] < 64) { ++g_visCount[kind]; return true; }
    if (!g_visCapped[kind]) { g_visCapped[kind] = true; KP_LOGV(chMain, KPLOG_INFO, "VIS cap reached kind=%s", kind == 0 ? "group" : kind == 1 ? "buttons" : "pills"); }
    return false;
}
void visReset() { memset(g_visGroup, 0, sizeof(g_visGroup)); memset(&g_visButtons, 0, sizeof(g_visButtons)); memset(&g_visPills, 0, sizeof(g_visPills)); }
void visLog(VisState& st, const char* what, int shown, const char* why, const ch::Rect& r) {
    if (st.set && st.shown == shown && st.r[0] == r.x && st.r[1] == r.y && st.r[2] == r.w && st.r[3] == r.h && strncmp(st.why, why, sizeof(st.why) - 1) == 0) return;
    st.set = true; st.shown = shown; st.r[0] = r.x; st.r[1] = r.y; st.r[2] = r.w; st.r[3] = r.h;
    strncpy(st.why, why, sizeof(st.why) - 1); st.why[sizeof(st.why) - 1] = 0;
    if (!visBudget(&st == &g_visButtons ? 1 : &st == &g_visPills ? 2 : 0)) return;
    char ctx[32]; ctrace::fmtCtx(ctx, sizeof ctx, g_cstate);
    KP_LOGV(chMain, KPLOG_INFO, "VIS %s shown=%d why=%s rect=[%d,%d,%d,%d]%s", what, shown, why, r.x, r.y, r.w, r.h, ctx);
}
void visGroup(int g, int shown, const char* why, const ch::Rect& r) { char nm[16]; snprintf(nm, sizeof(nm), "group%d", g); visLog(g_visGroup[g], nm, shown, why, r); }

// GUI sound by index (mirrors guikit::playHoverSound, which is idx 1): idx < 0 = off. False when the manager is null.
bool playGuiSound(int idx) {
    if (idx < 0) return false;
    uint32_t mgr = 0;
    if (!guikit::g_gk.playSound || !guikit::g_gk.guiSoundMgrAddr || !guikit::detail::rd32(guikit::g_gk.guiSoundMgrAddr, 0, &mgr) || !mgr) return false;
    guikit::g_gk.playSound(reinterpret_cast<void*>(static_cast<uintptr_t>(mgr)), static_cast<char>(idx));
    return true;
}

void widHide(Wid& w) {
    if (!w.c || w.vis == 0) return;
    guikit::setVisible(w.c, false); guikit::setClickable(w.c, false);
    w.vis = 0;
}
void widShow(Wid& w, bool clickable) {
    if (!w.c || w.vis == 1) return;
    guikit::setVisible(w.c, true); guikit::setClickable(w.c, clickable);
    w.vis = 1;
}
void widRect(Wid& w, const ch::Rect& r) {
    if (!w.c) return;
    if (!w.rectSet || w.rect.x != r.x || w.rect.y != r.y || w.rect.w != r.w || w.rect.h != r.h) { guikit::setRect(w.c, r.x, r.y, r.w, r.h); w.rect = r; w.rectSet = true; }
}
void widFill(Wid& w, void* img) {
    if (!w.c) return;
    if (!w.fillSet || w.fill != img) { guikit::setFill(w.c, img); w.fill = img; w.fillSet = true; }
}
void widAlpha(Wid& w, float a) {
    if (!w.c) return;
    if (w.alpha != a) { guikit::setAlpha(w.c, a); w.alpha = a; }
}

void widTint(Wid& w, const float* rgb) {
    if (!w.c) return;
    if (!w.tintSet || w.tint[0] != rgb[0] || w.tint[1] != rgb[1] || w.tint[2] != rgb[2]) {
        guikit::setBorderTint(w.c, rgb);
        w.tint[0] = rgb[0]; w.tint[1] = rgb[1]; w.tint[2] = rgb[2]; w.tintSet = true;
    }
}

void txtHide(Txt& t) {
    if (!t.c || t.vis == 0) return;
    guikit::setVisible(t.c, false); guikit::setClickable(t.c, false);
    t.vis = 0;
}
void hideMore() { for (auto& pr : g_more) for (Txt& t : pr) txtHide(t); memset(g_moreN, 0, sizeof g_moreN); }
uint32_t txtHash(const char* t) {   // FNV-1a, never 0 (0 = "no text set yet")
    uint32_t h = 2166136261u;
    for (; *t; ++t) { h ^= static_cast<unsigned char>(*t); h *= 16777619u; }
    return h ? h : 1u;
}
// CH7b lblDrawText pattern (quick_loot): style once, colour / text / rect / visibility change-only. A failed first style or text write means the
// LBL_QUEUE1 clone has no text object: one WARN, g_textDead, label hidden, never retried. align: 36 = right|bottom (badge), 18 = centred (CH7c "+N").
bool txtDraw(Txt& t, const char* text, const ch::Rect& r, const float* col, int align) {
    if (!t.c || g_textDead) return false;
    if (!t.styled) {
        if (!guikit::setFont(t.c, "dialogfont10x10") || !guikit::setText(t.c, text)) {
            g_textDead = true;
            KP_LOGV(chMain, KPLOG_WARN, "text object missing on LBL_QUEUE1, badges/indicators off");
            txtHide(t);
            return false;
        }
        t.textHash = txtHash(text);
        guikit::setAlign(t.c, align);       // 36 = right | bottom (action hotbar LBL_HOTBARQTY), 18 = centred
        guikit::setFill(t.c, nullptr);      // no template image behind the number
        t.styled = true;
    }
    if (t.col[0] != col[0] || t.col[1] != col[1] || t.col[2] != col[2]) {
        guikit::setTextColor(t.c, col[0], col[1], col[2]);
        t.col[0] = col[0]; t.col[1] = col[1]; t.col[2] = col[2];
    }
    const uint32_t th = txtHash(text);
    if (t.textHash != th) { guikit::setText(t.c, text); t.textHash = th; }
    if (!t.rectSet || t.rect.x != r.x || t.rect.y != r.y || t.rect.w != r.w || t.rect.h != r.h) { guikit::setRect(t.c, r.x, r.y, r.w, r.h); t.rect = r; t.rectSet = true; }
    if (t.vis != 1) { guikit::setVisible(t.c, true); guikit::setClickable(t.c, false); t.vis = 1; }   // badges stay click-through
    return true;
}

ch::Rect unionRect(const ch::Rect& a, const ch::Rect& b) {
    const int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
    const int x1 = (a.x + a.w) > (b.x + b.w) ? (a.x + a.w) : (b.x + b.w), y1 = (a.y + a.h) > (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    ch::Rect r = { x0, y0, x1 - x0, y1 - y0 };
    return r;
}

// RAII: ProjectionFlag cleared for the label binds, restored on EVERY path (same recipe as companion-selfheal / hotbar BUILD).
struct ProjGuard {
    int* flag; int saved = 0; bool cleared = false;
    ProjGuard() : flag(reinterpret_cast<int*>(gameaddr::ProjectionFlag)) {
        bool readOk = saferead::probeRead(S_ProjRd, flag, 4);
        saved = readOk ? *flag : 0;
        if (saved) { if (saferead::probeWrite(S_ProjWr, flag, 4)) { *flag = 0; cleared = true; } else KP_LOGV(chMain, KPLOG_WARN, "BUILD: projection flag not writable, labels bind with the aspect projection"); }
    }
    ~ProjGuard() { if (cleared) { if (saferead::probeWrite(S_ProjRs, flag, 4)) *flag = saved; else KP_LOGV(chMain, KPLOG_WARN, "BUILD: projection flag restore failed (saved=%d)", saved); } }
};

// BUILD phase (hud-host 0.3.0+): the HUD layout is open, so labels can be created from the LBL_QUEUE1 template. A new HUD = new controls.
// Per slot: bg first, then icon (later in the panel list draws on top).
void KPATCH_CALL onHudBuild(const K2HudContext* ctx, void*) {
    for (Btn& b : g_btn) b = Btn();
    for (Wid& w : g_cont) w = Wid();
    for (auto& pr : g_more) for (Txt& t : pr) t = Txt();
    memset(g_moreN, 0, sizeof g_moreN);
    InterlockedExchange(&g_pillScrollable, 0);
    visReset();
    for (int g = 0; g < ch::kNumCats; ++g) { g_contState[g] = -1; for (int k = 0; k < 4; ++k) g_contLog[g][k] = 0.f; }
    memset(g_lastCont, 0, sizeof(g_lastCont));
    memset(g_lastSig, 0, sizeof(g_lastSig));
    g_nBtn = 0; g_per = 0; g_click = guikit::ClickEdge(); g_haveLast = false; g_pillMask = -1; g_freeze = { false, 0, 0 }; g_frozenLog = false; g_hover = -1; g_logObj = 0; g_logType = -2;
    if (!ctx || ctx->struct_size < offsetof(K2HudContext, panel) + sizeof(ctx->panel) || !ctx->panel) { KP_LOGV(chMain, KPLOG_WARN, "BUILD: no panel in the context"); return; }
    saferead::beginScope();
    const uintptr_t panel = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->panel));
    const int per = g_cfg.cols * g_cfg.maxRows, total = MaxBtn;   // all slots always: Cols/MaxRows/Enabled change live, only the stride g_per follows them
    ProjGuard pg;
    int n = 0, failAlloc = 0, failVt = 0, failTpl = 0, failOther = 0, failAppend = 0, failAppendCont = 0, failQty = 0, nQty = 0;
    uint32_t badVt = 0;
    int nCont = 0;
    for (int g = 0; g < ch::kNumCats; ++g) {   // pill containers first: the panel list is the draw order, so they sit behind every button label
        int why = guikit::CF_None; uint32_t bv = 0;
        uintptr_t c = guikit::createLabelFromTemplate(panel, "LBL_QUEUE1", &why, &bv);
        if (!c) { visGroup(g, 0, "create-failed", ch::Rect{ 0, 0, 0, 0 }); KP_LOGV(chMain, KPLOG_WARN, "BUILD: container g%d create failed (why=%d vtable=%08x)", g, why, (unsigned)bv); continue; }
        guikit::setVisible(c, false);
        guikit::setClickable(c, false);
        if (!guikit::appendToPanel(panel, c)) { ++failAppendCont; visGroup(g, 0, "append-failed", ch::Rect{ 0, 0, 0, 0 }); KP_LOGV(chMain, KPLOG_WARN, "BUILD: container g%d append failed, control %08x left hidden + click-through", g, (unsigned)c); continue; }
        g_cont[g].c = c; g_cont[g].vis = 0;
        ++nCont;
    }
    KP_LOGV(chMain, nCont == ch::kNumCats ? KPLOG_INFO : KPLOG_WARN, "BUILD: containers=%d/%d", nCont, ch::kNumCats);
    int nMore = 0;
    for (int g = 0; g < ch::kNumCats; ++g)   // CH7c "+N" indicators: after the pills (draw on them), before the buttons; a failure only loses that indicator
        for (int d = 0; d < 2; ++d) {
            int why = guikit::CF_None; uint32_t bv = 0;
            uintptr_t c = guikit::createLabelFromTemplate(panel, "LBL_QUEUE1", &why, &bv);
            if (!c) continue;
            guikit::setVisible(c, false);
            guikit::setClickable(c, false);
            if (!guikit::appendToPanel(panel, c)) continue;   // left hidden + click-through
            g_more[g][d].c = c; g_more[g][d].vis = 0;
            ++nMore;
        }
    KP_LOGV(chMain, nMore == 2 * ch::kNumCats ? KPLOG_INFO : KPLOG_WARN, "BUILD: more=%d/%d", nMore, 2 * ch::kNumCats);
    for (int i = 0; i < total && i < MaxBtn; ++i) {
        uintptr_t cs[3] = { 0, 0, 0 };
        bool okSlot = true;
        for (int k = 0; k < 3 && okSlot; ++k) {   // 0 = bg, 1 = icon, 2 = qty (created last: draws on top)
            int why = guikit::CF_None; uint32_t bv = 0;
            uintptr_t c = guikit::createLabelFromTemplate(panel, "LBL_QUEUE1", &why, &bv);
            if (!c && k == 2) { ++failQty; break; }   // CH7b: a missing badge is not fatal to the slot
            if (!c) {
                switch (why) { case guikit::CF_Alloc: ++failAlloc; break; case guikit::CF_Vtable: ++failVt; badVt = bv; break; case guikit::CF_Template: ++failTpl; break; default: ++failOther; break; }
                okSlot = false; break;
            }
            guikit::setVisible(c, false);
            guikit::setClickable(c, false);
            const bool appended = guikit::appendToPanel(panel, c);
            if (!appended && k == 2) { ++failQty; break; }   // left hidden + click-through
            if (!appended) { ++failAppend; KP_LOGV(chMain, KPLOG_WARN, "BUILD: append failed, control %08x left hidden + click-through", (unsigned)c); okSlot = false; break; }
            cs[k] = c;
        }
        if (!okSlot) continue;   // slot stays unused (a half-built slot's appended bg stays hidden + click-through)
        g_btn[i].bg.c = cs[0]; g_btn[i].bg.vis = 0;
        g_btn[i].icon.c = cs[1]; g_btn[i].icon.vis = 0;
        g_btn[i].qty.c = cs[2]; g_btn[i].qty.vis = cs[2] ? 0 : -1;
        if (cs[2]) ++nQty;
        ++n;
    }
    g_nBtn = total; g_per = per;
    if (n == total) KP_LOGV(chMain, KPLOG_INFO, "BUILD buttons created=%d/%d slots x3 labels badges=%d (panel=%08x cols=%d rows=%d)", n, total, nQty, (unsigned)panel, g_cfg.cols, g_cfg.maxRows);
    else KP_LOGV(chMain, KPLOG_WARN, "BUILD buttons created=%d/%d alloc=%d vtable=%d(%08x) template=%d append=%d other=%d badgeFail=%d", n, total, failAlloc, failVt, (unsigned)badVt, failTpl, failAppend, failOther, failQty);
    if (failQty) KP_LOGV(chMain, KPLOG_WARN, "BUILD: %d badge labels failed (those slots draw without a count)", failQty);
    if (visBudget(2)) KP_LOGV(chMain, KPLOG_INFO, "VIS build controls=%d failAppend=%d", nCont + 2 * n + nQty, failAppend + failAppendCont);
}

void hideAllButtons(const char* why) {
    const ch::Rect zero = { 0, 0, 0, 0 };
    for (int g = 0; g < ch::kNumCats; ++g) if (g_cont[g].c) visGroup(g, 0, why, zero);
    if (g_nBtn > 0) visLog(g_visButtons, "buttons", 0, why, zero);
    for (Wid& w : g_cont) widHide(w);
    for (int i = 0; i < g_nBtn; ++i) {
        Btn& b = g_btn[i];
        if (!b.bg.c) continue;
        widHide(b.bg); widHide(b.icon); txtHide(b.qty);
        b.tipSet = false; b.tipClr = false;
    }
    hideMore();
    InterlockedExchange(&g_pillScrollable, 0);
    for (int g = 0; g < ch::kNumCats; ++g) InterlockedExchange(&g_pillPub[g][2], 0);
    g_haveLast = false; g_pillMask = -1; g_freeze = { false, 0, 0 }; g_frozenLog = false; g_hover = -1; g_logObj = 0; g_logType = -2;
    memset(g_lastRect, 0, sizeof(g_lastRect)); memset(g_lastCont, 0, sizeof(g_lastCont)); memset(g_lastN, 0, sizeof(g_lastN)); memset(g_lastSig, 0, sizeof(g_lastSig));
}

bool anyButtonVisible() { for (int i = 0; i < g_nBtn; ++i) if (g_btn[i].bg.c && g_btn[i].bg.vis == 1) return true; return false; }
bool anyContVisible() { for (int g = 0; g < ch::kNumCats; ++g) if (g_cont[g].vis == 1) return true; return false; }

// Vanilla group controls: block g at menu+0x54+g*0x750, sub-controls BTN +0, LBL +0x1D0, UP +0x3A0, DOWN +0x570; flags dword at control +0x48 (bit1 = visible + hit-testable).
constexpr uintptr_t GroupBase = 0x54, GroupStride = 0x750, CtlFlags = 0x48;
constexpr uintptr_t VanillaOffs[4] = { 0, 0x1D0, 0x3A0, 0x570 };

// Replace=1: clear bit1 on all four sub-controls of the three vanilla groups (the engine rewrites the arrow bits every populate, so every POST).
void hideVanilla(uintptr_t menu) {
    bool ok = true;
    for (int g = 0; g < 3; ++g)
        for (int k = 0; k < 4; ++k) {
            uint32_t* p = reinterpret_cast<uint32_t*>(menu + GroupBase + (uintptr_t)g * GroupStride + VanillaOffs[k] + CtlFlags);
            if (!saferead::probeWrite(S_VanWr, p, 4)) { ok = false; continue; }
            *p &= ~2u;
        }
    g_replaced = true;
    const int st = ok ? 1 : 0;
    if (st != g_replState) { g_replState = st; KP_LOGV(chMain, ok ? KPLOG_INFO : KPLOG_WARN, "buttons: vanilla group controls hide %s (menu=%08x)", ok ? "applied" : "FAILED (not writable)", (unsigned)menu); }
}

// Replace turned off after it was applied: give the vanilla box (BTN) and label back once; the engine owns the arrows again.
void restoreVanilla(uintptr_t menu) {
    for (int g = 0; g < 3; ++g)
        for (int k = 0; k < 2; ++k) {
            uint32_t* p = reinterpret_cast<uint32_t*>(menu + GroupBase + (uintptr_t)g * GroupStride + VanillaOffs[k] + CtlFlags);
            if (saferead::probeWrite(S_VanWr, p, 4)) *p |= 2u;
        }
    g_replaced = false; g_replState = -1;
    KP_LOGV(chMain, KPLOG_INFO, "buttons: vanilla group boxes restored (menu=%08x)", (unsigned)menu);
}

// ---- CH7a tip tables (lazy, once per process; same recipe as ActionHotbar.cpp ensureLookups). Missing tables only drop the description lines. ----
hb::TwoDA g_tipSpells, g_tipFeat; bool g_tipSpellsOk = false, g_tipFeatOk = false;
hb::Tlk g_tipTlk; bool g_tipTlkOk = false; bool g_tipTried = false;

bool loadTipTable(hb::TwoDA& t, const char* overridePath, const char* resref) {
    if (t.Load(overridePath)) {
        KP_LOGV(chTip, KPLOG_INFO, "tip: %s.2da -> ok source=override (cols=%d rows=%d)", resref, (int)t.cols.size(), (int)t.rows.size());
        return true;
    }
    std::string bytes, err;   // no override copy: the stock table lives in chitin.key -> data/2da.bif (cwd is the game dir)
    bool ok = hb::ReadKeyBifResource("chitin.key", ".", resref, hb::ResType2DA, bytes, err);
    if (ok && !t.Parse(bytes)) { ok = false; err = "parse failed"; }
    if (ok) KP_LOGV(chTip, KPLOG_INFO, "tip: %s.2da -> ok source=chitin (cols=%d rows=%d)", resref, (int)t.cols.size(), (int)t.rows.size());
    else KP_LOGV(chTip, KPLOG_WARN, "tip: %s.2da missing (override + chitin: %.100s); descriptions off", resref, err.c_str());
    return ok;
}

void ensureTipTables() {
    if (g_tipTried) return;
    g_tipTried = true;
    g_tipSpellsOk = loadTipTable(g_tipSpells, "override/spells.2da", "spells");
    g_tipFeatOk = loadTipTable(g_tipFeat, "override/feat.2da", "feat");
    g_tipTlkOk = g_tipTlk.Open("dialog.tlk");
    KP_LOGV(chTip, g_tipTlkOk ? KPLOG_INFO : KPLOG_WARN, "tip: dialog.tlk -> %s (strings=%u%s%.100s)", g_tipTlkOk ? "ok" : "FAILED; descriptions off",
            (unsigned)g_tipTlk.count, g_tipTlkOk ? "" : " err=", g_tipTlkOk ? "" : g_tipTlk.error.c_str());
}

std::string tipCell(const std::string& v) { return v == "****" ? std::string() : v; }

// Per (category, entry index) description cache, rebuilt only when the entry key in that index changes (never a per-frame 2DA/TLK read).
std::string g_tipDesc[ch::kNumCats][ch::kMaxGroup], g_tipFp[ch::kNumCats][ch::kMaxGroup];
uint32_t g_tipDescKey[ch::kNumCats][ch::kMaxGroup]; bool g_tipDescValid[ch::kNumCats][ch::kMaxGroup];

void tipLookup(int g, int i, uint32_t key, chtip::Kind kind, const std::string*& fp, const std::string*& desc) {
    if (!g_tipDescValid[g][i] || g_tipDescKey[g][i] != key) {
        g_tipDescValid[g][i] = true; g_tipDescKey[g][i] = key;
        g_tipFp[g][i].clear(); g_tipDesc[g][i].clear();
        if (kind == chtip::K_Power || kind == chtip::K_Feat) {
            ensureTipTables();
            const int row = (int)(key & 0xFFFFu);
            const bool pow = kind == chtip::K_Power;
            const hb::TwoDA& t = pow ? g_tipSpells : g_tipFeat;
            if (pow ? g_tipSpellsOk : g_tipFeatOk) {
                if (pow) g_tipFp[g][i] = tipCell(t.Get(row, "forcepoints"));
                const std::string ref = tipCell(t.Get(row, pow ? "spelldesc" : "description"));
                if (g_tipTlkOk && !ref.empty()) g_tipDesc[g][i] = g_tipTlk.Get((uint32_t)atoi(ref.c_str()));
            }
            CH_VLOG(chTip, KPLOG_DEBUG, "tip: lookup g%d key=%08x row=%d fp='%s' desc=%u chars", g, (unsigned)key, row, g_tipFp[g][i].c_str(), (unsigned)g_tipDesc[g][i].size());
        }
    }
    fp = &g_tipFp[g][i]; desc = &g_tipDesc[g][i];
}

void refreshGroupNames(int g, uintptr_t base, const ch::EntryView* entries, int count, int maxNames, char (*namesOut)[64]) {
    const int c = count < 0 ? 0 : (count > maxNames ? maxNames : count);
    const uint32_t ns = ch::orderSigEntries(entries, c);
    if (g_nameValid[g] && ns == g_nameSig[g]) return;
    for (int i = 0; i < maxNames; ++i) {
        namesOut[i][0] = 0;
        if (i < c && (!base || saferead::readExo(S_BtnRd, base + (uintptr_t)i * EntryStride, namesOut[i], sizeof(namesOut[i])) <= 0)) namesOut[i][0] = 0;
    }
    g_nameSig[g] = ns; g_nameValid[g] = true;
    char nb[512]; int no = 0;
    nb[0] = 0;
    for (int i = 0; i < c && no < (int)sizeof(nb) - 80; ++i) no += snprintf(nb + no, sizeof(nb) - no, "%s%s", i ? " | " : "", namesOut[i]);
    CH_VLOG(chTarget, KPLOG_DEBUG, "names g%d: %s", g, nb);
}

void updateButtons(const K2HudContext* ctx) {
    const uintptr_t menu = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->menu));
    const bool replace = g_cfg.btnEnabled && g_cfg.replace;
    if (!replace && g_replaced) restoreVanilla(menu);
    if (!g_cfg.btnEnabled || g_nBtn == 0 || g_per == 0) {
        // Enabled turned off live: the controls exist (BUILD always creates them), so hide whatever is still shown, once.
        if (g_nBtn > 0 && (anyButtonVisible() || anyContVisible())) hideAllButtons("disabled");
        if (g_nBtn > 0) (void)guikit::clickEdge(g_click);   // keep sampling: a press held while disabled must not fire on re-enable
        visLog(g_visButtons, "buttons", 0, !g_cfg.btnEnabled ? "disabled" : "not-built", ch::Rect{ 0, 0, 0, 0 });
        return;
    }
    const uintptr_t hud = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->hud));
    const int8_t type = static_cast<int8_t>(ctx->targetType);
    // Click edge is sampled every frame so a press that started while the buttons were hidden never fires when they appear.
    const bool click = guikit::clickEdge(g_click);
    if (!ctx->target || type < 0 || type > 3) { hideAllButtons(!ctx->target ? "no-target" : "bad-type"); return; }

    if (replace) hideVanilla(menu);

    uint8_t hoverFlag = 0;
    if (saferead::readAt(S_BtnRd, menu, 0x1BAC, &hoverFlag) && (int)hoverFlag != g_flagLast) { CH_VLOG(chTarget, KPLOG_DEBUG, "menu+0x1BAC = %02x (bit1=%d)", (unsigned)hoverFlag, (hoverFlag >> 1) & 1); g_flagLast = hoverFlag; }

    int sw = 0, sh = 0;
    if (guikit::g_gk.screenWAddr) saferead::readAt(S_BtnRd, guikit::g_gk.screenWAddr, 0, &sw);
    if (guikit::g_gk.screenHAddr) saferead::readAt(S_BtnRd, guikit::g_gk.screenHAddr, 0, &sh);
    int ox = 0, oy = 0, ow = 0, oh = 0;
    bool ok = sw >= 320 && sh >= 200 && saferead::readAt(S_BtnRd, menu, 0x1648, &ox) && saferead::readAt(S_BtnRd, menu, 0x164C, &oy) &&
              saferead::readAt(S_BtnRd, menu, 0x1650, &ow) && saferead::readAt(S_BtnRd, menu, 0x1654, &oh);
    const char* failWhy = !ok ? (sw >= 320 && sh >= 200 ? "rect-fail-origin" : "rect-fail-screen") : "rect-fail-extent";

    ch::GroupView rawGv[2]; uintptr_t base[3] = { 0, 0, 0 };
    for (int g = 0; g < 2; ++g) readGroup(menu, g, &rawGv[g], &base[g]);
    ch::EntryView rawItems2[ch::kMaxRawItems];
    const int nRaw2 = readRawEntries(menu, 2, rawItems2, ch::kMaxRawItems, &base[2]);
    const int per = g_per;
    // CH5 names: re-read per engine group only when its identity signature (count + keys) changes.
    for (int g = 0; g < 2; ++g) refreshGroupNames(g, base[g], rawGv[g].e, rawGv[g].count, ch::kMaxGroup, g_names[g]);
    refreshGroupNames(2, base[2], rawItems2, nRaw2, ch::kMaxRawItems, g_rawItemNames);

    // Split engine group 2 (up to kMaxRawItems) into Grenades (cat 2) and Wrist-Launcher Darts/Rockets (cat 3).
    ch::GroupView gv[ch::kNumCats];
    static char catNames[ch::kNumCats][ch::kMaxGroup][64];
    gv[0] = rawGv[0]; memcpy(catNames[0], g_names[0], sizeof(catNames[0]));
    gv[1] = rawGv[1]; memcpy(catNames[1], g_names[1], sizeof(catNames[1]));
    ch::splitItemEntries(rawItems2, nRaw2, g_rawItemNames, &gv[2], catNames[2], &gv[3], catNames[3]);

    int ord[ch::kNumCats][ch::kMaxGroup]; int nShow[ch::kNumCats];
    uint32_t sig[ch::kNumCats];
    int pre[ch::kNumCats];   // displayed counts = what layoutBannerPillsN (HideEmpty=1) or layoutBannerGroupsN (HideEmpty=0) will report in outN
    for (int g = 0; g < ch::kNumCats; ++g) {
        const int maxOut = ch::kMaxGroup;   // CH7c: order the whole category; the scroll window is applied below
        nShow[g] = (g == 3)
            ? ch::orderCategory3(gv[g], catNames[g], g_prof, g_prof3, ord[g], maxOut)
            : ch::orderGroup(gv[g], catNames[g], g_prof, g, ord[g], maxOut);
        if (nShow[g] < 0) nShow[g] = 0;
    }
    // CH7c scroll window: drain the wheel, move/clamp the per-category offset, then show entries ord[g][off .. off+per).
    int nAll[ch::kNumCats], offA[ch::kNumCats], stepA[ch::kNumCats], nVisCat = 0;
    for (int g = 0; g < ch::kNumCats; ++g) { nAll[g] = nShow[g]; if (nAll[g] > 0) ++nVisCat; }
    const int stepCols = g_cfg.hideEmpty ? ch::pillCols(g_cfg.colsTotal, nVisCat, per) : g_cfg.cols;
    for (int g = 0; g < ch::kNumCats; ++g) {
        stepA[g] = ch::scrollStep(g_cfg.scrollStep, stepCols);
        const LONG acc = InterlockedExchange(&g_wheelAcc[g], 0) + g_wheelRem[g];
        const int notches = (int)(acc / 120);
        g_wheelRem[g] = (int)(acc % 120);
        int off = g_cfg.scrollOn ? ch::wheelScroll(g_scroll.off[g], notches, nAll[g], per, stepA[g]) : 0;
        off = ch::clampScroll(off, nAll[g], per, stepA[g]);
        g_scroll.off[g] = off; offA[g] = off;
        pre[g] = ch::windowCount(off, nAll[g], per);
        sig[g] = ch::windowSig(ch::orderSig(gv[g], ord[g] + off, pre[g]), off);
        if ((off != g_scrollLogOff[g] || nAll[g] != g_scrollLogN[g]) && (nAll[g] > per || g_scrollLogOff[g] > 0)) {
            if (g_scrollLogs < 64) { ++g_scrollLogs; KP_LOGV(chTarget, KPLOG_INFO, "scroll g%d off=%d n=%d per=%d step=%d", g, off, nAll[g], per, stepA[g]); }
        }
        g_scrollLogOff[g] = off; g_scrollLogN[g] = nAll[g];
    }

    // Hover freeze: while the cursor is over last frame's pill containers (and the counts/signatures did not change) the menu origin is held, so the whole banner and
    // the buttons under the cursor stop following the target. Written back before the engine draws (POST runs at the PopulateMenus tail).
    const uintptr_t obj = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->target));
    const bool retarget = obj != g_logObj || type != g_logType;
    int cx = 0, cy = 0;
    const bool haveCursor = guikit::cursorEngine(&cx, &cy);
    bool sameOrder = g_haveLast;
    for (int g = 0; g < ch::kNumCats && sameOrder; ++g) {
        if (pre[g] != g_lastN[g] || sig[g] != g_lastSig[g]) sameOrder = false;
    }
    bool inGrid = false;
    if (ok && !retarget && sameOrder && haveCursor) {
        // Union only the visible pills: a hidden pill's zero rect would stretch the union to the screen origin.
        ch::Rect gb = { 0, 0, 0, 0 };
        bool anyPill = false;
        for (int g = 0; g < ch::kNumCats; ++g) {
            if (g_lastCont[g].w <= 0 || g_lastCont[g].h <= 0) continue;
            gb = anyPill ? unionRect(gb, g_lastCont[g]) : g_lastCont[g];
            anyPill = true;
        }
        inGrid = anyPill && gb.w > 0 && gb.h > 0 && cx >= gb.x && cx < gb.x + gb.w && cy >= gb.y && cy < gb.y + gb.h;
    }
    int fx = ox, fy = oy;
    bool frozen = false;
    if (ok) {
        frozen = ch::freezeOrigin(g_freeze, inGrid, ox, oy, &fx, &fy);
        if (frozen && (fx != ox || fy != oy)) {
            int* px = reinterpret_cast<int*>(menu + 0x1648); int* py = reinterpret_cast<int*>(menu + 0x164C);
            if (saferead::probeWrite(S_OrgWr, px, 4) && saferead::probeWrite(S_OrgWr, py, 4)) { *px = fx; *py = fy; }
            else { fx = ox; fy = oy; KP_LOGV(chTarget, KPLOG_WARN, "buttons: freeze origin write failed (menu=%08x), following the live origin", (unsigned)menu); }
        }
        if (frozen != g_frozenLog) { g_frozenLog = frozen; CH_VLOG(chTarget, KPLOG_DEBUG, "buttons: hover freeze %s (cursor %d,%d origin %d,%d live %d,%d)", frozen ? "on" : "off", cx, cy, fx, fy, ox, oy); }
    }

    // Screen rects: banner = LBL_NAME + PB_HEALTH, boxesUnion = the three vanilla BTN extents (menu-local extent + origin).
    ch::Rect banner = { 0, 0, 0, 0 }, boxes[3], boxesUnion = { 0, 0, 0, 0 };
    for (int g = 0; ok && g < 3; ++g) {
        int ex = 0, ey = 0, ew = 0, eh = 0;
        if (!guikit::getExtent(menu + GroupBase + (uintptr_t)g * GroupStride, &ex, &ey, &ew, &eh)) { ok = false; break; }
        boxes[g].x = fx + ex; boxes[g].y = fy + ey; boxes[g].w = ew; boxes[g].h = eh;
        boxesUnion = g == 0 ? boxes[0] : unionRect(boxesUnion, boxes[g]);
    }
    if (ok) {
        int nx = 0, ny = 0, nw = 0, nh = 0, hx = 0, hy = 0, hw = 0, hh = 0;
        if (!guikit::getExtent(menu + 0x1668, &nx, &ny, &nw, &nh) || !guikit::getExtent(menu + 0x1A40, &hx, &hy, &hw, &hh)) { ok = false; failWhy = "rect-fail-banner"; }
        else { const ch::Rect a = { fx + nx, fy + ny, nw, nh }, b = { fx + hx, fy + hy, hw, hh }; banner = unionRect(a, b); }
    }
    if (!ok) { hideAllButtons(failWhy); return; }

    ch::Rect rects[MaxBtn]; int outN[ch::kNumCats] = { 0, 0, 0, 0 }; ch::Rect cont[ch::kNumCats];
    const int btnPx = g_cfg.btnPx > 0 ? g_cfg.btnPx : boxes[0].w / 2;
    if (g_cfg.hideEmpty) {
        ch::layoutBannerPillsN(banner, boxesUnion, pre, ch::kNumCats, per, g_cfg.colsTotal, btnPx, g_cfg.pad, g_cfg.groupGap, g_cfg.capPad, g_cfg.sidePad, sw, sh, rects, outN, cont);
    } else {
        const int nGrp = pre[3] > 0 ? ch::kNumCats : 3;
        if (nGrp < ch::kNumCats) {
            memset(rects + nGrp * per, 0, sizeof(ch::Rect) * (size_t)(ch::kNumCats - nGrp) * (size_t)per);
            for (int g = nGrp; g < ch::kNumCats; ++g) { outN[g] = 0; cont[g] = ch::Rect{ 0, 0, 0, 0 }; }
        }
        ch::layoutBannerGroupsN(banner, boxesUnion, pre, nGrp, g_cfg.cols, g_cfg.maxRows, btnPx, g_cfg.pad, g_cfg.groupGap, g_cfg.capPad, g_cfg.sidePad, sw, sh, rects, outN, cont);
    }
    // Reflow: the counts or order changed since last frame, so the buttons moved under a possibly stationary cursor; hover sound and click are ignored this frame.
    const bool reflow = g_haveLast && !sameOrder;
    memcpy(g_lastRect, rects, sizeof(ch::Rect) * ch::kNumCats * per);
    memcpy(g_lastCont, cont, sizeof(cont));
    memcpy(g_lastN, outN, sizeof(outN)); memcpy(g_lastSig, sig, sizeof(sig)); g_haveLast = true;
    {   // CH7c: publish the drawn pill rects + the overflow mask for the wheel callback (a pill not drawn by us publishes w = 0)
        LONG sm = 0;
        for (int g = 0; g < ch::kNumCats; ++g) {
            const bool drawn = replace && g_cont[g].c && cont[g].w > 0 && cont[g].h > 0;
            InterlockedExchange(&g_pillPub[g][0], drawn ? cont[g].x : 0); InterlockedExchange(&g_pillPub[g][1], drawn ? cont[g].y : 0);
            InterlockedExchange(&g_pillPub[g][3], drawn ? cont[g].h : 0); InterlockedExchange(&g_pillPub[g][2], drawn ? cont[g].w : 0);
            if (drawn && g_cfg.scrollOn && ch::maxScroll(nAll[g], per, stepA[g]) > 0) sm |= 1 << g;
        }
        InterlockedExchange(&g_pubSize[0], sw); InterlockedExchange(&g_pubSize[1], sh);
        InterlockedExchange(&g_pillScrollable, sm);
        InterlockedExchange(&g_pubTick, (LONG)GetTickCount());
    }

    int mask = 0, firstVis = -1;
    for (int g = 0; g < ch::kNumCats; ++g) if (cont[g].w > 0 && cont[g].h > 0) { mask |= 1 << g; if (firstVis < 0) firstVis = g; }
    if (mask != g_pillMask) {
        int nVis = 0, maxN = 0, rowsU = 0, colsU = 0, usedCols = 0, pw = 0, ph = 0, bw = 0;
        if (firstVis >= 0) {
            for (int g = 0; g < ch::kNumCats; ++g) if (mask & (1 << g)) { ++nVis; if (outN[g] > maxN) maxN = outN[g]; }
            colsU = g_cfg.hideEmpty ? ch::pillCols(g_cfg.colsTotal, nVis, per) : g_cfg.cols;
            usedCols = colsU < maxN ? colsU : maxN;
            for (int g = 0; g < ch::kNumCats; ++g) if (mask & (1 << g)) { const int r = (outN[g] + colsU - 1) / colsU; if (r > rowsU) rowsU = r; }
            pw = cont[firstVis].w; ph = cont[firstVis].h; bw = rects[firstVis * per].w;
        }
        KP_LOGV(chTarget, KPLOG_INFO, "pills: visible=%d%d%d%d cols=%d usedCols=%d rows=%d pill=[%d,%d] btn=%d", mask & 1, (mask >> 1) & 1, (mask >> 2) & 1, (mask >> 3) & 1, colsU, usedCols, rowsU, pw, ph, bw);
        visLog(g_visPills, "pills", mask ? 1 : 0, mask ? "ok" : "none", ch::Rect{ 0, 0, pw, ph });
        g_pillMask = mask;
    }

    if (retarget) {
        g_logObj = obj; g_logType = type;
        int firstW = 0;
        for (int g = 0; g < ch::kNumCats && !firstW; ++g) if (outN[g] > 0) firstW = rects[g * per].w;
        CH_VLOG(chTarget, KPLOG_INFO, "buttons: first draw obj=%p type=%d origin=[%d,%d,%d,%d]%s banner=[%d,%d,%d,%d] boxesUnion=[%d,%d,%d,%d] outN=[%d,%d,%d,%d] first=[%d,%d,%d,%d][%d,%d,%d,%d][%d,%d,%d,%d][%d,%d,%d,%d] cont=[%d,%d,%d,%d][%d,%d,%d,%d][%d,%d,%d,%d][%d,%d,%d,%d] btn=%d screen=%dx%d",
                (void*)obj, (int)type, fx, fy, ow, oh, frozen ? " frozen" : "",
                banner.x, banner.y, banner.w, banner.h, boxesUnion.x, boxesUnion.y, boxesUnion.w, boxesUnion.h,
                outN[0], outN[1], outN[2], outN[3],
                rects[0].x, rects[0].y, rects[0].w, rects[0].h, rects[per].x, rects[per].y, rects[per].w, rects[per].h, rects[2 * per].x, rects[2 * per].y, rects[2 * per].w, rects[2 * per].h, rects[3 * per].x, rects[3 * per].y, rects[3 * per].w, rects[3 * per].h,
                cont[0].x, cont[0].y, cont[0].w, cont[0].h, cont[1].x, cont[1].y, cont[1].w, cont[1].h, cont[2].x, cont[2].y, cont[2].w, cont[2].h, cont[3].x, cont[3].y, cont[3].w, cont[3].h,
                firstW, sw, sh);
    }

    // Art (cached once resolved). imageForRetry does not pool a null (SH-3a-05); at most 10 tries, 500 ms apart (as resolveArrows),
    // so a permanently absent resref costs 10 engine loads, not one per frame. A refused gate spends no try.
    if (!g_imgFrame || !g_imgHi) {
        static DWORD artLast = 0; static int artTries = 0;
        const DWORD artNow = GetTickCount();
        if (artTries < 10 && (artTries == 0 || artNow - artLast >= 500)) {
            artLast = artNow; ++artTries;
            if (!g_imgFrame) g_imgFrame = guikit::imageForRetry(FrameResref);
            if (!g_imgHi) g_imgHi = guikit::imageForRetry(HiResref);
        }
    }
    if ((!g_imgFrame || !g_imgHi) && !g_imgWarned) { g_imgWarned = true; KP_LOGV(chMain, KPLOG_WARN, "buttons: art not resolved yet (frame=%p hi=%p)", g_imgFrame, g_imgHi); }
    else if (g_imgFrame && g_imgHi && g_imgWarned) { g_imgWarned = false; KP_LOGV(chMain, KPLOG_INFO, "buttons: art resolved (frame=%p hi=%p)", g_imgFrame, g_imgHi); }

    // Hover: the visible button under the cursor (unused slots have zeroed rects, which never hit).
    int over = -1;
    if (haveCursor) {
        const int hit = ch::hitSlot(rects, ch::kNumCats * per, cx, cy);
        int hg = -1;
        const int hidx = ch::slotEntryN(hit, g_cfg.cols, g_cfg.maxRows, ch::kNumCats, &hg);
        if (hidx >= 0 && hg >= 0 && hidx < outN[hg] && hit < g_nBtn && g_btn[hit].bg.c) over = hit;
    }
    if (over != g_hover) {
        const int prev = g_hover;
        g_hover = over;
        CH_VLOG(chTarget, KPLOG_DEBUG, "buttons: hover slot %d -> %d cursor=(%d,%d)", prev, over, cx, cy);
        if (over >= 0) {
            int hg = -1;
            const int hidx = ch::slotEntryN(over, g_cfg.cols, g_cfg.maxRows, ch::kNumCats, &hg);
            if (hidx >= 0 && hg >= 0 && hidx < pre[hg] && gv[hg].e[ord[hg][offA[hg] + hidx]].usable && !reflow) playGuiSound(1);
        }
    }

    // Per category: force the combat red border tint, read the vanilla BTN_TARGETn alpha, then show the pill behind the buttons.
    // pillAlpha keeps the 0.95 default on a failed or out-of-range read. The vanilla border-tint read was dead (HB-1c-06) and is removed.
    // The pill is clickable (swallows gap clicks) but has no action: the click handler below only acts on button hits.
    float tint[ch::kNumCats][3], alp[ch::kNumCats];
    for (int g = 0; g < ch::kNumCats; ++g) {
        const uintptr_t btnCtl = menu + GroupBase + (uintptr_t)ch::engineGroupForCategory(g) * GroupStride;
        // Force combat red theme for container & button border tint (matching native combat UI)
        tint[g][0] = 0.85f; tint[g][1] = 0.15f; tint[g][2] = 0.15f;
        float rawAlpha = 0.95f;
        const bool aRead = guikit::getAlpha(btnCtl, &rawAlpha);
        alp[g] = ch::pillAlpha(aRead, rawAlpha);
        if (g_contState[g] != 1 || g_contLog[g][0] != tint[g][0] || g_contLog[g][1] != tint[g][1] || g_contLog[g][2] != tint[g][2] || g_contLog[g][3] != alp[g]) {
            g_contState[g] = 1;
            for (int k = 0; k < 3; ++k) g_contLog[g][k] = tint[g][k];
            g_contLog[g][3] = alp[g];
            CH_VLOG(chTarget, KPLOG_INFO, "container g%d tint=(%.2f,%.2f,%.2f) alpha=%.2f", g, tint[g][0], tint[g][1], tint[g][2], alp[g]);
        }
        Wid& c = g_cont[g];
        if (!c.c) { visGroup(g, 0, "no-container", ch::Rect{ 0, 0, 0, 0 }); continue; }
        if (!replace) { widHide(c); visGroup(g, 0, "replace-off", ch::Rect{ 0, 0, 0, 0 }); continue; }   // Replace=0: the vanilla pills are still drawn, never stack ours on them
        if (cont[g].w == 0 || cont[g].h == 0) { widHide(c); visGroup(g, 0, "empty-group", ch::Rect{ 0, 0, 0, 0 }); continue; }   // CH4e: empty group, no pill
        widRect(c, cont[g]);
        // Use g_imgHi (cream border in lbl_miscroll_hi) so red tint produces vibrant red (lbl_miscroll_f has teal baked in)
        void* contImg = g_imgHi ? g_imgHi : g_imgFrame;
        if (contImg) widFill(c, contImg);
        widTint(c, tint[g]);
        widAlpha(c, alp[g]);
        widShow(c, true);
        visGroup(g, 1, "ok", cont[g]);
    }

    int visBtn = 0, noCtl = 0;
    for (int g = 0; g < ch::kNumCats; ++g) {
        for (int k = 0; k < per; ++k) {
            const int s = g * per + k;
            if (s >= g_nBtn) break;
            Btn& b = g_btn[s];
            if (!b.bg.c) { if (k < outN[g]) ++noCtl; continue; }
            if (k >= outN[g]) {
                if (b.bg.vis != 0 || b.icon.vis != 0 || b.qty.vis == 1) { widHide(b.bg); widHide(b.icon); txtHide(b.qty); b.tipSet = false; b.tipClr = false; }
                continue;
            }
            const ch::EntryView& e = gv[g].e[ord[g][offA[g] + k]];
            const ch::Rect& r = rects[s];
            int in = g_cfg.inset;
            if (r.w - 2 * in < 1 || r.h - 2 * in < 1) in = 0;
            const ch::Rect ir = { r.x + in, r.y + in, r.w - 2 * in < 1 ? 1 : r.w - 2 * in, r.h - 2 * in < 1 ? 1 : r.h - 2 * in };
            widRect(b.bg, r); widRect(b.icon, ir);
            void* want = g_imgHi ? g_imgHi : g_imgFrame;
            if (want) widFill(b.bg, want);
            if (!b.iconSet || strncmp(b.iconName, e.icon, 16) != 0) {
                widFill(b.icon, e.icon[0] ? guikit::imageFor(e.icon) : nullptr);
                memcpy(b.iconName, e.icon, 16); b.iconName[16] = 0; b.iconSet = true;
            }
            float bTint[3] = { tint[g][0], tint[g][1], tint[g][2] };
            float bAlpha = (s == g_hover) ? 1.0f : alp[g];
            if (!e.usable) {   // CH7b: unusable = grey frame, dimmer, never the red hover highlight (clicks unchanged)
                bTint[0] = bTint[1] = bTint[2] = 0.45f;
                bAlpha = alp[g] * 0.7f;
            } else if (s == g_hover) { bTint[0] = 1.0f; bTint[1] = 0.35f; bTint[2] = 0.35f; }
            widTint(b.bg, bTint);
            widAlpha(b.bg, bAlpha);
            widAlpha(b.icon, e.usable ? 1.0f : 0.35f);
            widShow(b.bg, true); widShow(b.icon, false);
            {   // CH7b stack-count badge (re-evaluated each frame, so a [Badges] hot-reload needs no extra code)
                static const float kCream[3] = { 0.95f, 0.90f, 0.75f }, kGrey[3] = { 0.55f, 0.55f, 0.55f };
                char qb[8];
                const bool showQ = g_cfg.badges && !g_textDead && b.qty.c && ch::badgeText(e.count, g_cfg.badgeMin, qb, sizeof qb);
                if (showQ) { ch::Rect qr; ch::badgeRect(ir, &qr); txtDraw(b.qty, qb, qr, e.usable ? kCream : kGrey, 36); }
                else txtHide(b.qty);
            }
            ++visBtn;

            const int ei = ord[g][offA[g] + k];
            const chtip::Kind kind = chtip::kindOf(g, e.key);
            const std::string* fp = nullptr; const std::string* desc = nullptr;
            tipLookup(g, ei, e.key, kind, fp, desc);
            chtip::TipIn tin; tin.name = catNames[g][ei]; tin.kind = kind; tin.count = e.count; tin.usable = e.usable; tin.fp = *fp; tin.desc = *desc;
            const std::string tip = chtip::format(tin, g_cfg.tipDetail);   // empty name -> "" -> Clear path
            switch (ch::tooltipStep(b.tipSet, b.tipClr, b.tipHash, chtip::hash(tip), tip.c_str())) {
                case ch::TipAction::Set:   guitip::setNative(b.bg.c, tip.c_str()); break;
                case ch::TipAction::Clear: guitip::clearNative(b.bg.c); break;
                case ch::TipAction::Keep:  break;
            }
        }
    }

    // CH7c "+N" indicators in the pill caps: top = entries above the window, bottom = entries below it.
    ch::Rect moreR[ch::kNumCats][2];
    int moreCnt[ch::kNumCats][2];
    for (int g = 0; g < ch::kNumCats; ++g) {
        static const float kCreamM[3] = { 0.95f, 0.90f, 0.75f };
        const bool drawn = replace && g_cont[g].c && g_cont[g].vis == 1 && cont[g].w > 0 && cont[g].h > 0;
        ch::Rect top = { 0, 0, 0, 0 }, bot = { 0, 0, 0, 0 };
        if (drawn) ch::moreRects(cont[g], g_cfg.capPad, &top, &bot);
        moreR[g][0] = top; moreR[g][1] = bot;
        moreCnt[g][0] = offA[g];
        moreCnt[g][1] = nAll[g] - offA[g] - pre[g];
        for (int d = 0; d < 2; ++d) {
            const int nm = moreCnt[g][d];
            char mb[8];
            bool shown = false;
            if (nm > 0 && moreR[g][d].w > 0 && moreR[g][d].h > 0) { snprintf(mb, sizeof mb, "+%d", nm); shown = txtDraw(g_more[g][d], mb, moreR[g][d], kCreamM, 18); }
            if (!shown) txtHide(g_more[g][d]);
            const int logN = shown ? nm : 0;
            if (logN != g_moreN[g][d]) { g_moreN[g][d] = logN; CH_VLOG(chTarget, KPLOG_DEBUG, "more g%d %s=%d", g, d ? "below" : "above", logN); }
        }
    }

    {
        ch::Rect u = { 0, 0, 0, 0 }; bool anyU = false;
        for (int g = 0; g < ch::kNumCats; ++g) if (cont[g].w > 0 && cont[g].h > 0) { u = anyU ? unionRect(u, cont[g]) : cont[g]; anyU = true; }
        visLog(g_visButtons, "buttons", visBtn > 0 ? 1 : 0, visBtn > 0 ? "ok" : (noCtl > 0 ? "append-failed" : "empty-groups"), u);
    }

    if (click && reflow) KP_LOGV(chTarget, KPLOG_INFO, "click ignored: layout reflow");
    else if (click && anyButtonVisible() && haveCursor && over >= 0) {
        int g = -1;
        const int idx = ch::slotEntryN(over, g_cfg.cols, g_cfg.maxRows, ch::kNumCats, &g);
        if (idx >= 0 && g >= 0 && idx < outN[g] && idx < pre[g] && g_btn[over].bg.vis == 1 && hud) {
            const int src = ord[g][offA[g] + idx];
            const int engGroup = ch::engineGroupForCategory(g);
            KP_LOGV(chTarget, KPLOG_INFO, "click g=%d idx=%d off=%d src=%d key=%08x", g, idx, offA[g], src, (unsigned)gv[g].e[src].key);
            if (invokeEntry(hud, menu, engGroup, type, src, gv[g].e[src])) playGuiSound(g_cfg.clickSound);
        }
        else KP_LOGV(chTarget, KPLOG_INFO, "click ignored: no entry or button hidden (g=%d idx=%d vis=%d hud=%d)", g, idx, (int)g_btn[over].bg.vis, hud ? 1 : 0);
    }
    else if (click && g_cfg.scrollOn && over < 0 && haveCursor) {
        // CH7c: a click on a shown "+N" indicator scrolls that category one step (the pill under it already swallows the click).
        for (int g = 0; g < ch::kNumCats; ++g)
            for (int d = 0; d < 2; ++d) {
                const ch::Rect& mr = moreR[g][d];
                if (moreCnt[g][d] <= 0 || g_more[g][d].vis != 1 || mr.w <= 0 || mr.h <= 0) continue;
                if (cx < mr.x || cx >= mr.x + mr.w || cy < mr.y || cy >= mr.y + mr.h) continue;
                const int want = g_scroll.off[g] + (d ? stepA[g] : -stepA[g]);
                g_scroll.off[g] = ch::clampScroll(want, nAll[g], per, stepA[g]);
                KP_LOGV(chTarget, KPLOG_INFO, "scroll click g%d dir=%d off=%d", g, d ? 1 : -1, g_scroll.off[g]);
                playGuiSound(1);
                g = ch::kNumCats; break;
            }
    }
}

// CH7c wheel (gui-input window thread): consume a notch only when the cursor is over a pill that overflows its window and the rects are fresh.
// Engine px: the event's engine_x/engine_y are in its screen_w x screen_h space, rescaled to the space the pills were laid out in.
int32_t KPATCH_CALL wheelCb(const K2WheelEvent* ev, void*) {
    if (!ev || !g_scrollOn) return 0;
    if (GetTickCount() - (DWORD)g_pubTick > 250) return 0;
    const LONG mask = g_pillScrollable;
    if (!mask) return 0;
    float x = ev->engine_x, y = ev->engine_y;
    guikit::wheelIniScaleF(ev->engine_x, ev->engine_y, ev->screen_w, ev->screen_h, (float)g_pubSize[0], (float)g_pubSize[1], &x, &y);
    if (g_pubSize[0] < 1 || g_pubSize[1] < 1) { x = ev->engine_x; y = ev->engine_y; }
    for (int g = 0; g < ch::kNumCats; ++g) {
        const int rw = (int)g_pillPub[g][2], rh = (int)g_pillPub[g][3];
        if (rw <= 0 || rh <= 0) continue;
        if (!guikit::rectContainsF(x, y, (int)g_pillPub[g][0], (int)g_pillPub[g][1], rw, rh)) continue;
        if (!(mask & (1 << g))) return 0;   // over a pill that fits: the camera zooms as usual
        InterlockedExchangeAdd(&g_wheelAcc[g], (LONG)(short)ev->delta);
        return 1;
    }
    return 0;
}

// Subscribe once gui-input is up (retry every 60 frames, one WARN); afterwards game_hwnd() each frame lets the provider re-subclass a recreated window.
void wheelEnsure() {
    static bool subscribed = false, infoLogged = false;
    static long frame = 0, nextTry = 0; static int fails = 0;
    ++frame;
    g_input.poll();
    if (!g_input.connected) {
        if (!infoLogged) { infoLogged = true; KP_LOGV(chMain, KPLOG_INFO, "wheel: gui-input not connected yet, wheel scrolling off until it is"); }
        return;
    }
    if (subscribed) { (void)g_input.game_hwnd(); return; }
    if (frame < nextTry) return;
    const int32_t tok = g_input.wheel_subscribe(wheelCb, nullptr);
    if (tok > 0) { subscribed = true; KP_LOGV(chMain, KPLOG_INFO, "wheel: subscribed token=%d (after %d failed attempts)", (int)tok, fails); }
    else { ++fails; nextTry = frame + 60; if (fails == 1) KP_LOGV(chMain, KPLOG_WARN, "wheel: wheel_subscribe returned %d, retrying every 60 frames (wheel scrolling off until it succeeds)", (int)tok); }
}

// CH3b: clear bit1 (visible) of the 6 carousel arrow controls after the stock population; log only when the outcome changes. Then CH4c buttons.
void KPATCH_CALL onTargetMenuPost(const K2HudContext* ctx, void*) {
    if (!ctx || !ctx->menu) return;
    wheelEnsure();
    saferead::beginScope();
    const uintptr_t menu = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->menu));
    if (g_cfg.hideArrows) {
        bool ok = true;
        for (int i = 0; i < 3; ++i) {
            const uintptr_t addrs[2] = { menu + 0x43C + (uintptr_t)i * 0x750, menu + 0x60C + (uintptr_t)i * 0x750 };
            for (uintptr_t a : addrs) {
                uint32_t* p = reinterpret_cast<uint32_t*>(a);
                if (!saferead::probeWrite(S_ArrWr, p, 4)) { ok = false; continue; }
                *p &= ~2u;
            }
        }
        const int st = ok ? 1 : 0;
        if (st != g_arrowState) { g_arrowState = st; KP_LOGV(chMain, ok ? KPLOG_INFO : KPLOG_WARN, "arrows: hide %s (menu=%08x)", ok ? "applied" : "FAILED (not writable)", (unsigned)menu); }
    }
    if (filewatch::changed(g_iniPoll, IniPath, GetTickCount())) {
        const int oc = g_cfg.cols, om = g_cfg.maxRows;
        loadIni(); loadProfile();
        KP_LOGV(chMain, KPLOG_INFO, "config: reloaded");
        if (g_nBtn > 0 && (oc != g_cfg.cols || om != g_cfg.maxRows)) {
            // The slot stride changed: slot s = g*per+k now means a different button, so hide every control once and let this frame redraw.
            g_per = g_cfg.cols * g_cfg.maxRows;
            hideAllButtons("cols-changed");
            KP_LOGV(chMain, KPLOG_INFO, "config: cols=%d maxRows=%d applied live (per=%d)", g_cfg.cols, g_cfg.maxRows, g_per);
        }
        g_pillMask = -1;
        for (int g = 0; g < 3; ++g) g_nameValid[g] = false;
        for (int s = 0; s < g_nBtn; ++s) g_btn[s].tipSet = false;   // CH7a: a new [Tips] Detail re-sets every visible tip
    }
    updateButtons(ctx);
}

void onConnect(bool ok, const char* why) {
    KP_LOGV(chMain, ok ? KPLOG_INFO : KPLOG_WARN, "k2.hud connect: %s (%s)", ok ? "ok" : "FAILED", why ? why : "?");
}

void logTargetGroup(uintptr_t menu, int g, int count) {
    if (count <= 0) return;
    uintptr_t base = 0;
    if (!saferead::readAt(S_Group, menu, g * 12, &base) || !base) return;

    int logCount = (count > MaxEntriesToLog) ? MaxEntriesToLog : count;
    for (int i = 0; i < logCount; ++i) {
        uintptr_t e = base + (uintptr_t)i * EntryStride;
        if (!saferead::probeRead(S_Entry, reinterpret_cast<const void*>(e), EntryStride)) break;

        uint32_t key = 0, flags = 0, strPtr = 0;
        int32_t strLen = 0;
        saferead::readAt(S_Entry, e, 0x08, &key);
        saferead::readAt(S_Entry, e, 0x30, &flags);
        saferead::readAt(S_Entry, e, 0x00, &strPtr);
        saferead::readAt(S_Entry, e, 0x04, &strLen);
        uint32_t fn = 0, owner = 0;
        saferead::readAt(S_Entry, e, 0x0C, &fn);
        saferead::readAt(S_Entry, e, 0x1C, &owner);

        char name[64] = {0};
        saferead::readExoLoose(S_Entry, strPtr, strLen, name, sizeof(name));

        char icon[17] = {0};
        saferead::readResRef16(S_Entry, e + 0x20, icon, 0);

        CH_VLOG(chTarget, KPLOG_DEBUG, "  g%d[%d]: key=%08x usable=%d fn=%08x owner=%08x icon=%.16s name=%s",
                g, i, (unsigned)key, (int)(flags & 1), (unsigned)fn, (unsigned)owner, icon, name);
    }
}

void KPATCH_CALL onTargetMenu(const K2HudContext* ctx, void*) {
    if (!ctx || ctx->struct_size < offsetof(K2HudContext, targetType) + sizeof(ctx->targetType)) return;
    if (!ctx->menu) return;
    saferead::beginScope();   // cheap; hud-host also scopes each PopulateMenus call
    g_cstate.combat = ctrace::readHudCombat(SiteCState, static_cast<uintptr_t>(static_cast<uint32_t>(ctx->hud)));
    ctrace::tick(g_ctrace, g_cstate, cstateSink);   // paused/menu stay -1 (unknown to this mod)
    pollInvokeKeys(ctx);
    uintptr_t menu = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->menu));
    uintptr_t leader = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->leader));
    uintptr_t targetObj = static_cast<uintptr_t>(static_cast<uint32_t>(ctx->target));
    const int forceUnusable = ctx->forceUnusable;

    // ctx->targetType (read from menu+0x1BAA by hud-host): target type 0..3, -1 = no target (engine 0xFF).
    const int8_t targetType = static_cast<int8_t>(ctx->targetType);
    int menuState = 0;
    saferead::readAt(S_Menu2, menu, 0x1644, &menuState);

    int counts[3] = {0, 0, 0};
    saferead::readAt(S_Menu, menu, 0x04, &counts[0]);
    saferead::readAt(S_Menu, menu, 0x10, &counts[1]);
    saferead::readAt(S_Menu, menu, 0x1C, &counts[2]);

    int32_t selKeys[3] = { -1, -1, -1 };
    if (targetType >= 0 && targetType <= 3) {
        uintptr_t selBase = menu + 0x24 + (uintptr_t)targetType * 12;
        saferead::readAt(S_Menu, selBase, 0, &selKeys[0]);
        saferead::readAt(S_Menu, selBase, 4, &selKeys[1]);
        saferead::readAt(S_Menu, selBase, 8, &selKeys[2]);
    }

    DWORD now = GetTickCount();
    bool changed = (targetObj != g_state.targetObj) ||
                   (targetType != g_state.targetType) ||
                   (counts[0] != g_state.counts[0]) ||
                   (counts[1] != g_state.counts[1]) ||
                   (counts[2] != g_state.counts[2]) ||
                   (selKeys[0] != g_state.selKeys[0]) ||
                   (selKeys[1] != g_state.selKeys[1]) ||
                   (selKeys[2] != g_state.selKeys[2]);

    if (changed || (targetObj != 0 && (now - g_state.lastLogTick >= 5000))) {
        g_state.targetObj = targetObj;
        g_state.targetType = targetType;
        g_state.counts[0] = counts[0];
        g_state.counts[1] = counts[1];
        g_state.counts[2] = counts[2];
        g_state.selKeys[0] = selKeys[0];
        g_state.selKeys[1] = selKeys[1];
        g_state.selKeys[2] = selKeys[2];
        g_state.lastLogTick = now;

        if (targetObj != 0 || counts[0] > 0 || counts[1] > 0 || counts[2] > 0) {
            char typeStr[16];
            if (targetType >= 0 && targetType <= 3) snprintf(typeStr, sizeof(typeStr), "%d", (int)targetType);
            else snprintf(typeStr, sizeof(typeStr), "none");
            CH_VLOG(chTarget, KPLOG_INFO, "target_menu: obj=%p leader=%p forceUnusable=%d state1644=%d type=%s counts=[%d,%d,%d] sel=[%08x,%08x,%08x]",
                   (void*)targetObj, (void*)leader, forceUnusable, menuState, typeStr,
                   counts[0], counts[1], counts[2],
                   (unsigned)selKeys[0], (unsigned)selKeys[1], (unsigned)selKeys[2]);

            if (g_cfg.verbose) {
                for (int g = 0; g < 3; ++g) {
                    logTargetGroup(menu, g, counts[g]);
                }
            }
        }
    }
}

// ---- Mod Configuration page (doc 46): four layout rows bound to combat_hotbar.ini [Buttons]; see CombatPage.h.
// The provider is optional: nothing here runs unless mod-config + menuui are loaded. Registration is polled from K2HUD_FRAME (every
// PopulateMenus call), so the entry appears once the HUD has run (i.e. after the first game load), not on the main menu.
k2mc::ConfigClient g_mcCfg;
k2mc::MenuClient g_mcMenu;
k2pc::RegisterOnce g_mcReg;
mcdecl::Page g_page;
K2ModConfigEntry g_mcEntry;
bool g_pageLoaded = false;

void mcLog(int level, const char* msg) { KP_LOGV(chMain, level, "%s", msg); }

// ---- options-page preview + test-state modal (doc 46 MCF9/MCF10, CH7). A mock of the target menu in the page's PREVIEW pane, laid out by the SAME
// ch:: functions as the live HUD (CombatPreview.h) from the page's rows and a memory-only DEMO target the gear's modal edits. It never touches the ini,
// the live HUD or any engine invoke path. Without hasModal() / hasDescSplit() (older mod-config) the page keeps its four rows only.
pvc::Canvas g_cv;                 // 54 labels, listed on the page with AddCustom(MUI_NOFREE); freed in pageDestroy once mod-config unlinked them
chprev::Demo g_demo;
uint32_t g_modalPage = 0;
int32_t g_gearItem = -1;
void* g_pagePanel = nullptr;
bool g_pvOn = false;              // canvas built, description split asked: the preview draws
unsigned g_pvFrame = 0;
bool g_pvLogged = false;
char g_pvCaption[48] = "";
char g_pvBadge[chprev::kBadgeMax][8] = {};   // CH7b last text per preview badge label (change-only setText)
char g_pvMore[3][8] = {};                    // CH7c last "+N" text per preview group (change-only setText)

constexpr const char* kPvSolid = "uibit_fill_2wt";     // solid WHITE: the tint is the colour (the black 2bt fill cannot be tinted, bars drawn on it stay black)
constexpr const char* kPvPill = "lbl_miscroll_hi";     // the live pills' art: the cream-bordered hi frame, so a red tint stays vibrant (lbl_miscroll_f has teal baked in)
// The preview mocks the ENEMY target menu, so every entry is offensive (all resrefs checked against the K2 texture packs). Group 0 is ONE weapon's
// attacks (melee here; the ranged set would be ib_ranged + blaster feats, never both at once), group 1 hostile force powers, group 2 grenades and
// mines. A miss falls back to a tinted fill.
constexpr const char* kPvIcons[3][4] = {
    {"i_attack", "if_flurry01", "if_crtstrk01", "if_dualstrk01"},
    {"ip_lightning", "ip_choke", "ip_drainlife", "ip_stun"},
    {"iw_fraggren_001", "iw_firegren_001", "iw_sonicgren_001", "i_fragmine"},
};
constexpr float kPvGroupTint[3][3] = {{0.80f, 0.30f, 0.25f}, {0.70f, 0.20f, 0.45f}, {0.75f, 0.50f, 0.20f}};   // fallback fills: attacks red, powers magenta, items amber
constexpr float kPvScreenTint[3] = {0.07f, 0.10f, 0.14f}, kPvNameTint[3] = {0.02f, 0.06f, 0.07f}, kPvHealth[3] = {1.00f, 0.20f, 0.20f}, kPvPillTint[3] = {0.85f, 0.15f, 0.15f};   // pill tint = the live HUD's combat red (CombatHotbar.cpp:675)
constexpr float kPvWhite[3] = {1.f, 1.f, 1.f};          // icons: an explicit white tint (a label keeps its last tint, so a fallback square's colour would stick)

// resref -> image, pooled by imageForRetry once non-null; a miss is retried every 30th frame, at most 20 times, then given up.
struct PvImg { const char* name; void* img; int tries; };
PvImg g_pvImgs[24];
int g_nPvImgs = 0;
void* pvImage(const char* name) {
    for (int i = 0; i < g_nPvImgs; ++i)
        if (g_pvImgs[i].name == name || !strcmp(g_pvImgs[i].name, name)) {
            PvImg& e = g_pvImgs[i];
            if (!e.img && e.tries < 20 && (g_pvFrame % 30) == 0) { ++e.tries; e.img = guikit::imageForRetry(name); }
            return e.img;
        }
    if (g_nPvImgs >= static_cast<int>(sizeof g_pvImgs / sizeof g_pvImgs[0])) return nullptr;
    PvImg& e = g_pvImgs[g_nPvImgs++];
    e.name = name; e.tries = 1; e.img = guikit::imageForRetry(name);
    return e.img;
}

void pvRefresh() {
    if (!g_mcMenu.ok() || !g_pagePanel) return;
    if (!g_pvOn) { g_cv.resync(); g_cv.hideAll(); return; }   // listed labels must stay hidden (mod-config shows every page item on entry)
    ++g_pvFrame;
    chprev::Settings s;
    s.cols = g_cfg.cols; s.maxRows = g_cfg.maxRows; s.capPad = g_cfg.capPad; s.sidePad = g_cfg.sidePad; s.hideEmpty = g_cfg.hideEmpty;
    s.btnPx = g_page.get(chpage::kRowSize); s.colsTotal = g_page.get(chpage::kRowCols); s.pad = g_page.get(chpage::kRowPad); s.groupGap = g_page.get(chpage::kRowGap);
    const chprev::Model m = chprev::build(g_demo, s);
    const chprev::View vw = chprev::viewOf(m);
    if (!g_cv.beginView(g_mcMenu.p, g_pagePanel, vw.x, vw.y, vw.w, vw.h)) { g_cv.hideAll(); return; }
    chprev::Prim pr[chprev::kMaxPrims];
    const int n = chprev::buildPrims(m, pr, chprev::kMaxPrims);
    int missing = 0;
    for (int i = 0; i < n; ++i) {
        const chprev::Prim& p = pr[i];
        const pvc::Rect r = {p.r.x, p.r.y, p.r.w, p.r.h};
        switch (p.kind) {
            case chprev::PK_SCREEN: g_cv.put(p.label, r, pvImage(kPvSolid), kPvScreenTint, 1.f); break;
            case chprev::PK_NAME: g_cv.put(p.label, r, pvImage(kPvSolid), kPvNameTint, 0.95f); break;
            case chprev::PK_HEALTH: g_cv.put(p.label, r, pvImage(kPvSolid), kPvHealth, 1.f); break;
            case chprev::PK_PILL: g_cv.put(p.label, r, pvImage(kPvPill), kPvPillTint, p.alpha); break;
            case chprev::PK_BADGE: {   // CH7b: text only (no fill); colour / align / font set once at build
                const int j = p.label - chprev::kLblBadge;
                char qb[8];
                if (j < 0 || j >= chprev::kBadgeMax || !ch::badgeText(p.count, chprev::kBadgeMinCount, qb, sizeof qb)) break;
                g_cv.put(p.label, r, nullptr, nullptr, 1.f);
                if (strcmp(qb, g_pvBadge[j]) != 0) { memcpy(g_pvBadge[j], qb, sizeof qb); g_cv.text(p.label, g_pvBadge[j]); }
                break;
            }
            case chprev::PK_MORE: {   // CH7c: "+N" text only (no fill); font / align / colour set once at build
                const int j = p.label - chprev::kLblMore;
                if (j < 0 || j >= 3) break;
                char mb[8]; snprintf(mb, sizeof mb, "+%u", (unsigned)(p.count > 999 ? 999 : p.count));
                g_cv.put(p.label, r, nullptr, nullptr, 1.f);
                if (strcmp(mb, g_pvMore[j]) != 0) { memcpy(g_pvMore[j], mb, sizeof mb); g_cv.text(p.label, g_pvMore[j]); }
                break;
            }
            default: {
                void* img = pvImage(kPvIcons[p.group][p.slot & 3]);
                if (img) g_cv.put(p.label, r, img, kPvWhite, p.alpha);
                else { ++missing; g_cv.put(p.label, r, pvImage(kPvSolid), kPvGroupTint[p.group], p.alpha); }
                break;
            }
        }
    }
    // a caption strip at the bottom of the pane says which screen and counts are drawn (the name bar carries no text: the 17 px bar cannot hold the font)
    char cap[48];
    snprintf(cap, sizeof cap, "%dx%d   %d / %d / %d shown", m.sw, m.sh, m.outN[0], m.outN[1], m.outN[2]);
    if (strcmp(cap, g_pvCaption) != 0) { snprintf(g_pvCaption, sizeof g_pvCaption, "%s", cap); g_cv.text(chprev::kLblCaption, g_pvCaption); }
    const int capH = 34, capPad = 6;
    g_cv.putPx(chprev::kLblCaption, pvc::Rect{g_cv.pane.x + capPad, g_cv.pane.y + g_cv.pane.h - capH - capPad, g_cv.pane.w - 2 * capPad, capH}, pvImage(kPvSolid), kPvNameTint, 0.85f);
    g_cv.end();
    if (!g_pvLogged && g_pvFrame > 60) {   // once, after the lookups had time to settle: which placeholder icons resolved
        g_pvLogged = true;
        KP_LOGV(chMain, KPLOG_INFO, "PREVIEW frame=%u prims=%d iconFallbacks=%d screen=%dx%d counts=[%d,%d,%d]", g_pvFrame, n, missing, m.sw, m.sh, m.outN[0], m.outN[1], m.outN[2]);
    }
}

// The modal's change handler: a row edits the demo; "Reset demo" restores the starting target and pushes the values back into the rows.
int32_t KPATCH_CALL pvModalChange(uint32_t page, int32_t row, int32_t requested, int32_t, void*) {
    if (row == chpage::MR_RESET) {
        g_demo = chprev::Demo();
        if (g_mcMenu.ok() && g_mcMenu.hasRows())
            for (int r = 0; r < chpage::MR_RESET; ++r) g_mcMenu.p->SetValue(page, r, chpage::demoValue(g_demo, r));
        return 0;   // the toggle snaps back to Off
    }
    chpage::demoApply(g_demo, row, requested);
    return requested;
}

// The modal's frame: labels listed on the MODAL page (so the provider shows and hides them with the modal), made before the rows so the rows draw
// above them: 0 dark fill, 1..4 thin teal border strips (top, bottom, left, right), 5 divider under the heading, 6 the heading text. The frame hugs the
// heading and the rows (chpage::modalGeom) and the rows lay out in a padded box inside it (NewModal's box); the gear stays visible beside it.
pvc::Canvas g_mf;
constexpr int kMfLabels = 7, kMfHead = 6;
constexpr float kPvFrameFill[3] = {0.02f, 0.05f, 0.06f}, kPvFrameEdge[3] = {0.10f, 0.58f, 0.62f};
constexpr const char* kPvHeading = "Preview test state";

// Per tick while the modal is open (the provider shows the frame labels with it): follow the column pane. Never changes visibility.
void pvFramePlace() {
    if (!g_mf.ok() || !g_mcMenu.ok() || !g_pagePanel || !pvc::ops().isVisible(g_mf.w[0].c)) return;
    K2MuiRect col = {0, 0, 0, 0};
    if (!g_mcMenu.p->PaneRect(g_pagePanel, MUI_PANE_COLUMN, &col) || col.w <= 0 || col.h <= 0) return;
    const chpage::ModalGeom g = chpage::modalGeom(col.x, col.y, col.w, col.h, chpage::MR_COUNT);
    void* solid = pvImage(kPvSolid);
    if (solid) {
        g_mf.style(0, pvc::Rect{g.fx, g.fy, g.fw, g.fh}, solid, kPvFrameFill, 0.97f);
        g_mf.style(1, pvc::Rect{g.fx, g.fy, g.fw, g.edge}, solid, kPvFrameEdge, 1.f);
        g_mf.style(2, pvc::Rect{g.fx, g.fy + g.fh - g.edge, g.fw, g.edge}, solid, kPvFrameEdge, 1.f);
        g_mf.style(3, pvc::Rect{g.fx, g.fy, g.edge, g.fh}, solid, kPvFrameEdge, 1.f);
        g_mf.style(4, pvc::Rect{g.fx + g.fw - g.edge, g.fy, g.edge, g.fh}, solid, kPvFrameEdge, 1.f);
        g_mf.style(5, pvc::Rect{g.fx + g.edge, g.headY + g.headH, g.fw - 2 * g.edge, g.edge}, solid, kPvFrameEdge, 0.6f);
    }
    pvc::Wid& h = g_mf.w[kMfHead];   // the text label has no fill: a change-only rect only
    const pvc::Rect hr = {g.fx + g.edge, g.headY, g.fw - 2 * g.edge, g.headH};
    if (!h.rectSet || h.rect.x != hr.x || h.rect.y != hr.y || h.rect.w != hr.w || h.rect.h != hr.h) {
        pvc::ops().setRect(h.c, hr.x, hr.y, hr.w, hr.h);
        h.rect = hr; h.rectSet = true;
    }
    for (int i = 0; i < kMfLabels; ++i) pvc::ops().setClickable(g_mf.w[i].c, false);
}

void pvBuildModal(const K2MenuUiApi* ui, uint32_t page) {
    K2MuiRect col = {0, 0, 0, 0}, box = {0, 0, 0, 0};
    const bool haveCol = ui->PaneRect(g_pagePanel, MUI_PANE_COLUMN, &col) && col.w > 0 && col.h > 0;
    if (haveCol) {
        const chpage::ModalGeom g = chpage::modalGeom(col.x, col.y, col.w, col.h, chpage::MR_COUNT);
        box = K2MuiRect{g.bx, g.by, g.bw, g.bh};
    }
    g_modalPage = ui->NewModal(page, haveCol ? &box : nullptr, chpage::kModalTitle);
    if (!g_modalPage) { KP_LOGV(chMain, KPLOG_WARN, "PREVIEW: NewModal refused: no gear"); return; }
    if (g_mf.build(ui, g_pagePanel, g_modalPage, kMfLabels)) {
        pvc::ops().setText(g_mf.w[kMfHead].c, kPvHeading);
        guikit::setAlign(g_mf.w[kMfHead].c, 18);
    } else {
        KP_LOGV(chMain, KPLOG_WARN, "PREVIEW: modal frame labels not made (%d of %d): the modal has no frame", g_mf.n, kMfLabels);
    }
    KP_LOGV(chMain, KPLOG_INFO, "PREVIEW modal box=%d,%d,%d,%d col=%d,%d,%d,%d frame=%d", box.x, box.y, box.w, box.h, col.x, col.y, col.w, col.h, g_mf.ok() ? 1 : 0);
    bool all = true;
    for (int r = 0; r < chpage::MR_COUNT; ++r) {
        const chpage::ModalRowDef& d = chpage::kModalRows[r];
        K2MuiRowSpec sp = {};
        sp.struct_size = sizeof sp;
        sp.kind = d.kind == 0 ? MUI_ROW_TOGGLE : MUI_ROW_STEPPER;
        sp.label = d.label; sp.desc = d.desc;
        sp.min = d.minV; sp.max = d.maxV; sp.step = d.step;
        sp.value = r == chpage::MR_RESET ? 0 : chpage::demoValue(g_demo, r);
        sp.flags = d.wrap ? MUI_RF_WRAP : 0;
        sp.choices = d.choices; sp.nChoices = d.nChoices;
        if (ui->AddRow(g_modalPage, &sp) != r) all = false;
    }
    ui->SetChangeHandler(g_modalPage, &pvModalChange, nullptr);
    if (g_modalPage && all) ui->SetRowText(g_modalPage, chpage::MR_RESET, "Reset demo");   // a click, not an On / Off switch
    g_gearItem = all ? ui->AddGear(page, chpage::kGearDesc) : -1;
    KP_LOGV(chMain, KPLOG_INFO, "PREVIEW modal page=%u rows=%d gear item=%d", g_modalPage, all ? chpage::MR_COUNT : -1, g_gearItem);
}

// DeclHooks::onBuilt (the Options ctor window, after the rows): the preview labels, then the description split, then the modal and the gear.
void pvOnBuilt(void*, uint32_t page, void* panel) {
    g_pvOn = false; g_modalPage = 0; g_gearItem = -1; g_pagePanel = panel; g_pvFrame = 0; g_pvLogged = false; g_pvCaption[0] = 0; memset(g_pvBadge, 0, sizeof g_pvBadge); memset(g_pvMore, 0, sizeof g_pvMore);
    for (int i = 0; i < g_nPvImgs; ++i) if (!g_pvImgs[i].img) g_pvImgs[i].tries = 0;   // unresolved icons get a fresh 20 tries per Options open
    if (!g_mcMenu.hasModal() || !g_mcMenu.hasDescSplit()) { KP_LOGV(chMain, KPLOG_INFO, "PREVIEW skipped: provider has no modal / gear / description split (older mod-config); the four rows work as before"); return; }
    const K2MenuUiApi* ui = g_mcMenu.p;
    if (!g_cv.build(ui, panel, page, chprev::kPoolSize)) { KP_LOGV(chMain, KPLOG_WARN, "PREVIEW skipped: label pool not complete (%d of %d listed)", g_cv.n, chprev::kPoolSize); return; }
    guikit::setAlign(g_cv.w[chprev::kLblCaption].c, 18);
    for (int j = 0; j < chprev::kBadgeMax; ++j) {   // CH7b badges: right | bottom, small font, cream (failures only lose the badge look)
        const uintptr_t c = g_cv.w[chprev::kLblBadge + j].c;
        guikit::setFont(c, "dialogfont10x10"); guikit::setAlign(c, 36); guikit::setTextColor(c, 0.95f, 0.90f, 0.75f);
    }
    for (int j = 0; j < 3; ++j) {   // CH7c "+N": centred, small font, cream
        const uintptr_t c = g_cv.w[chprev::kLblMore + j].c;
        guikit::setFont(c, "dialogfont10x10"); guikit::setAlign(c, 18); guikit::setTextColor(c, 0.95f, 0.90f, 0.75f);
    }
    if (!ui->SetDescSplit(page, chpage::kPreviewPermille)) { KP_LOGV(chMain, KPLOG_WARN, "PREVIEW skipped: SetDescSplit(%u, %d) refused (listed labels stay hidden)", page, chpage::kPreviewPermille); return; }
    pvBuildModal(ui, page);
    g_pvOn = true;
    KP_LOGV(chMain, KPLOG_INFO, "PREVIEW BUILD ok: %d labels, split %d permille", chprev::kPoolSize, chpage::kPreviewPermille);
}

// Every Options draw while the page is shown: the gear opens the modal, then the preview redraws from the page's current rows and the demo.
void pvOnTick(void*) {
    if (g_pvOn && g_gearItem >= 0 && g_modalPage && g_mcMenu.ok() && g_mcMenu.p->Clicked(g_page.page, g_gearItem)) g_mcMenu.p->SetModalOpen(g_modalPage, 1);
    pvFramePlace();
    pvRefresh();
}

// Options dtor entry (mod-config has unlinked its controls by now): free the preview labels it listed MUI_NOFREE, then the declarative page's own teardown.
void KPATCH_CALL pvDestroy(void* panel, void* user) {
    if (g_mcMenu.ok()) {
        const int freedF = g_modalPage ? g_mf.destroy(g_mcMenu.p, g_modalPage) : 0;   // the modal page's frame labels
        const int freed = g_cv.destroy(g_mcMenu.p, g_page.page);
        if (freed || freedF) KP_LOGV(chMain, KPLOG_INFO, "PREVIEW DESTROY freed=%d frame=%d", freed, freedF);
    } else {
        g_cv.reset();
        g_mf.reset();
    }
    g_pvOn = false; g_modalPage = 0; g_gearItem = -1; g_pagePanel = nullptr;
    mcdecl::Page::cbDestroy(panel, user);
}

void pageInit(const KPatchApi* api) {
    g_mcCfg.init(api);
    g_mcMenu.init(api);
    char err[96] = {};
    g_pageLoaded = g_page.load(chpage::kPageSchema, strlen(chpage::kPageSchema), err, sizeof err);
    if (!g_pageLoaded) { KP_LOGV(chMain, KPLOG_WARN, "PAGE schema rejected: %s", err); return; }
    g_page.menu = &g_mcMenu;
    g_page.io = mcdecl::fileIo();
    g_page.hooks.onBuilt = pvOnBuilt;
    g_page.hooks.onTick = pvOnTick;
    g_mcEntry = g_page.entry(chpage::kEntryId);
    g_mcEntry.destroy = pvDestroy;   // frees the preview labels before the declarative layer's own teardown
}

void pagePoll() {
    if (!g_pageLoaded || g_mcReg.registered) return;
    g_mcCfg.poll();
    g_mcMenu.poll();
    if (!g_mcCfg.ok() || !g_mcMenu.ok() || !g_mcMenu.hasRows()) return;
    k2pc::registerOnce(g_mcReg, g_mcCfg, g_mcEntry, mcLog);
}

void KPATCH_CALL onHudFrame(const K2HudContext*, void*) { pagePoll(); }

} // namespace

extern "C" {

__declspec(dllexport) void __cdecl KPatchInit(const KPatchApi* api) {
    KpLog_Init(api);
    g_hud.init(api, "combat-hotbar");
    g_hud.onConnect = onConnect;
    loadIni();
    loadProfile();
    filewatch::accept(g_iniPoll, IniPath);
    pageInit(api);
    pagePoll();   // register now: mod-config binds its entry list once, when the Options panel is first built (a HUD frame can come later; live 10-19)
    g_hud.add(K2HUD_FRAME, 100, onHudFrame);
    g_hud.add(K2HUD_TARGET_MENU_PRE, 100, onTargetMenu);
    g_hud.add(K2HUD_TARGET_MENU_POST, 100, onTargetMenuPost);
    g_hud.add(K2HUD_BUILD, 300, onHudBuild);
    g_hud.connect();
    g_input.init(api, "combat-hotbar");   // CH7c wheel over the pills (k2.guiinput@1, optional: without it the wheel is never consumed)
    g_input.connect();
}

} // extern "C"
