// Pure decision logic for k2-activation-fix (no windows.h, host-testable).
#pragma once
#include <stdint.h>

namespace actfix {

constexpr uint32_t kWmActivateApp = 0x001C;
constexpr uint32_t kSoundModeActivate = 6;
constexpr uintptr_t kSoundInternalPausedOff = 0x120;
constexpr uint32_t kMaxResumeRetries = 100;

enum class ResumeAction {
    Resume,
    KeepPending,
    Clear,
};

// A WM_ACTIVATEAPP(wParam==0) means "your app lost activation". Wine also sends it from the movie thread while
// focus stays inside our own process (observed: lParam = movie thread id, e.g. 0x1ac), which latches the engine's
// DAT_00a1b4e0 to 0 and strands the load screen. Drop it only when the foreground window belongs to our process.
// A null foreground (transient) or another process's window is a real deactivate and passes through.
// moviePlaying: the engine's own latch condition (client exists and IsMoviePlaying()==1). Outside a movie the engine's
// wParam==0 handling (alt-tab, Alt+Enter, pause) is left exactly as it was.
inline bool shouldDropDeactivate(uint32_t msg, uintptr_t wParam, uint32_t fgPid, uint32_t ourPid, bool moviePlaying) {
    if (msg != kWmActivateApp || wParam != 0 || !moviePlaying) return false;
    return fgPid != 0 && fgPid == ourPid;
}

// The 0x40D69E synthetic PostMessageA(hwnd, WM_ACTIVATEAPP, 0, 0): same rule, plus lParam must be 0.
inline bool shouldDropSyntheticPost(uint32_t msg, uintptr_t wParam, intptr_t lParam, uint32_t fgPid, uint32_t ourPid) {
    return lParam == 0 && shouldDropDeactivate(msg, wParam, fgPid, ourPid, true);   // the post only happens at a movie end
}

// MovieWndProc (0x40C4A0) only exists while a movie is active: drop spurious WM_ACTIVATEAPP(wParam==0) when our
// process still owns the foreground so it does not abort the movie or latch CExoSoundInternal+0x120 = 1.
inline bool shouldDropMovieDeactivate(uint32_t msg, uintptr_t wParam, uint32_t fgPid, uint32_t ourPid) {
    return shouldDropDeactivate(msg, wParam, fgPid, ourPid, true);
}

// Main-thread backstop: if a dropped movie/main-window deactivate left CExoSoundInternal+0x120 (m_bAppPaused) == 1
// while the engine app-active flag (0xA1B4E0) is still non-zero, CExoSound::SetSoundMode(6, 0) must clear it.
inline bool shouldResumeStuckSound(uint32_t appActive, uintptr_t soundObj, uintptr_t soundInternal, uint32_t appPaused) {
    return appActive != 0 && soundObj != 0 && soundInternal != 0 && appPaused != 0;
}

// Main-thread retry state machine for the sound-pause backstop:
// - appActive == 0 (real deactivate; AppActivated 0x40BCF0 recovers) or null sound pointers -> Clear at once.
// - appPaused != 0 -> Resume (call CExoSound::SetSoundMode(6, 0) and clear pending).
// - appPaused == 0 with retriesSoFar < maxRetries -> KeepPending (movie thread may not have written +0x120 yet);
//   once retriesSoFar >= maxRetries -> Clear.
inline ResumeAction nextResumeAction(uint32_t appActive, uintptr_t soundObj, uintptr_t soundInternal,
                                     uint32_t appPaused, uint32_t retriesSoFar, uint32_t maxRetries) {
    if (appActive == 0 || soundObj == 0 || soundInternal == 0) {
        return ResumeAction::Clear;
    }
    if (appPaused != 0) {
        return ResumeAction::Resume;
    }
    return (retriesSoFar < maxRetries) ? ResumeAction::KeepPending : ResumeAction::Clear;
}

}  // namespace actfix
