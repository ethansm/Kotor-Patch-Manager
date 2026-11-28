#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include "ActivationLogic.h"
#include "GameAddr.h"

namespace {

// The four stdcall arguments (hwnd, msg, wParam, lParam), in stack order. Used for all three hooks:
//   synthetic post site: the game pushed them for PostMessageA (hook sees esp+0 = first arg).
//   MainWndProc / MovieWndProc entries: esp+0 is the return address, args follow (WndProcFrame below).
struct MsgArgs {
    HWND hwnd;
    UINT msg;
    WPARAM wParam;
    LPARAM lParam;
};

// Foreground window's process id: 0 when there is no foreground window.
DWORD foregroundPid() {
    HWND foreground = GetForegroundWindow();
    if (foreground == nullptr) {
        return 0;
    }
    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    return processId;
}

// The engine's own latch condition (WndProc 0x40A750 case 0x1c): client DAT_00a1b4a4 exists with a non-null +4
// (CClientExoApp*), and CClientExoApp::IsMoviePlaying (0x740160, thiscall ECX=CClientExoApp*, RET 0) returns 1.
bool moviePlaying() {
    const uintptr_t client = *reinterpret_cast<volatile uintptr_t*>(gameaddr::AppGlobal);
    if (client == 0) {
        return false;
    }
    const uintptr_t clientApp = *reinterpret_cast<volatile uintptr_t*>(client + 4);
    if (clientApp == 0) {
        return false;
    }
    return reinterpret_cast<int(__thiscall*)(void*)>(gameaddr::IsMoviePlaying)(
        reinterpret_cast<void*>(clientApp)) == 1;
}

// WndProc entry frame as the hook delivers it: [esp+0] return address, then the stdcall arguments.
struct WndProcFrame {
    uintptr_t ret;
    MsgArgs args;
};

constexpr LONG kMaxLogged = 50;
constexpr LONG kMaxResumeLogged = 20;
volatile LONG g_dropped = 0;
volatile LONG g_resumed = 0;
volatile LONG g_resumeSoundPending = 0;
volatile LONG g_resumeRetries = 0;

void armSoundResume() {
    InterlockedExchange(&g_resumeRetries, 0);
    InterlockedExchange(&g_resumeSoundPending, 1);
}

void logDrop(const char* site, const MsgArgs* a, DWORD fgPid) {
    LONG n = InterlockedIncrement(&g_dropped);
    if (n > kMaxLogged) {
        return;
    }
    FILE* f = fopen("k2-activation-fix_drops.txt", "a");
    if (!f) {
        return;
    }
    fprintf(f, "ACTIVATE-DROP #%ld site=%s lp=%08x fgPid=%lu tid=%lu\n", n, site, static_cast<unsigned>(a->lParam),
            static_cast<unsigned long>(fgPid), static_cast<unsigned long>(GetCurrentThreadId()));
    fclose(f);
}

void logSoundResume(uint32_t appActive, uint32_t appPaused) {
    LONG n = InterlockedIncrement(&g_resumed);
    if (n > kMaxResumeLogged) {
        return;
    }
    FILE* f = fopen("k2-activation-fix_drops.txt", "a");
    if (!f) {
        return;
    }
    fprintf(f, "SOUND-RESUME #%ld active=%u paused=%u tid=%lu\n", n, static_cast<unsigned>(appActive),
            static_cast<unsigned>(appPaused), static_cast<unsigned long>(GetCurrentThreadId()));
    fclose(f);
}

// Run on the main window thread: clears CExoSoundInternal+0x120 (m_bAppPaused) via CExoSound::SetSoundMode(6, 0) if a
// movie-window deactivate paused audio while AppActiveFlag stayed non-zero. Keeps pending across up to kMaxResumeRetries
// main-window messages if appPaused is still 0 so a race with MovieWindowDeactivated (0x741250) is never lost.
void maybeResumeStuckSound() {
    if (InterlockedCompareExchange(&g_resumeSoundPending, 0, 0) == 0) {
        return;
    }
    const uint32_t appActive = *reinterpret_cast<volatile uint32_t*>(gameaddr::AppActiveFlag);
    const uintptr_t soundObj = *reinterpret_cast<volatile uintptr_t*>(gameaddr::SoundGlobal);
    const uintptr_t soundInternal = (soundObj != 0) ? *reinterpret_cast<volatile uintptr_t*>(soundObj) : 0;
    const uint32_t appPaused = (soundInternal != 0)
        ? *reinterpret_cast<volatile uint32_t*>(soundInternal + actfix::kSoundInternalPausedOff)
        : 0;
    const uint32_t retries = static_cast<uint32_t>(InterlockedCompareExchange(&g_resumeRetries, 0, 0));
    const actfix::ResumeAction action = actfix::nextResumeAction(
        appActive, soundObj, soundInternal, appPaused, retries, actfix::kMaxResumeRetries);
    if (action == actfix::ResumeAction::KeepPending) {
        InterlockedIncrement(&g_resumeRetries);
        return;
    }
    InterlockedExchange(&g_resumeSoundPending, 0);
    InterlockedExchange(&g_resumeRetries, 0);
    if (action == actfix::ResumeAction::Resume) {
        using SetSoundModeFn = void(__thiscall*)(void*, uint32_t, uint32_t);
        reinterpret_cast<SetSoundModeFn>(gameaddr::SoundSetMode)(
            reinterpret_cast<void*>(soundObj), actfix::kSoundModeActivate, 0);
        logSoundResume(appActive, appPaused);
    }
}

}

// Movie thread's synthetic PostMessageA(WM_ACTIVATEAPP, 0, 0).
extern "C" void __cdecl dropSyntheticDeactivate(MsgArgs* args) {
    if (args == nullptr) {
        return;
    }
    DWORD fg = foregroundPid();
    if (!actfix::shouldDropSyntheticPost(args->msg, args->wParam, static_cast<intptr_t>(args->lParam), fg, GetCurrentProcessId())) {
        return;
    }
    // Keep args->hwnd (DAT_00a1b484 = Render Window) so PostMessageA(hwnd, WM_NULL, 0, 0) wakes MainWndProc on the main thread.
    armSoundResume();
    args->msg = WM_NULL;
    logDrop("post", args, fg);
}

// Main WndProc entry: WM_ACTIVATEAPP(wParam==0) from the movie thread while our process owns the foreground.
extern "C" void __cdecl dropForeignDeactivate(WndProcFrame* frame) {
    if (InterlockedCompareExchange(&g_resumeSoundPending, 0, 0) != 0) {
        maybeResumeStuckSound();
    }
    if (frame == nullptr) {
        return;
    }
    MsgArgs* args = &frame->args;
    if (args->msg != WM_ACTIVATEAPP || args->wParam != 0) {
        return;   // cheap early out: this runs for every window message
    }
    DWORD fg = foregroundPid();
    if (fg == 0 || fg != GetCurrentProcessId() || !actfix::shouldDropDeactivate(args->msg, args->wParam, fg, GetCurrentProcessId(), moviePlaying())) {
        return;
    }
    armSoundResume();
    args->msg = WM_NULL;   // WndProc falls through to DefWindowProc: no latch, no minimize, no AppDeactivated
    logDrop("wndproc", args, fg);
}

// MovieWndProc entry: prevent spurious WM_ACTIVATEAPP(wParam==0) from aborting the movie and setting CExoSoundInternal+0x120=1.
extern "C" void __cdecl dropMovieDeactivate(WndProcFrame* frame) {
    if (frame == nullptr) {
        return;
    }
    MsgArgs* args = &frame->args;
    if (args->msg != WM_ACTIVATEAPP) {
        return;
    }
    if (args->wParam != 0) {
        armSoundResume();
        return;
    }
    DWORD fg = foregroundPid();
    if (!actfix::shouldDropMovieDeactivate(args->msg, args->wParam, fg, GetCurrentProcessId())) {
        return;
    }
    args->msg = WM_NULL;
    logDrop("moviewnd", args, fg);
}
