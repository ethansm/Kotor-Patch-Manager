# K2 Activation Fix

> **STATUS** Track: SHIPPABLE. Version 1.2.2 (matches manifest.toml).
> **What it does / explores:** Stops false app-deactivate messages under Proton from stranding the post-movie load screen or leaving engine audio permanently paused after a movie, and prevents multi-movie playlist teardown races.
> **Requires:** Steam/Aspyr KOTOR II (hooks file `kotor2-steam-aspyr.hooks.toml` only), Patch Manager. No other patches (`requires = []`).
> **Known limits:** Steam/Aspyr only; GOG and other builds have no hooks file. Hook sites are byte-checked at install. **Testing:** the post-movie load-screen, movie audio-pause, and multi-movie transition cases need an in-game check.
> **Install:** Install through Patch Manager like any patch. Safe for normal play.

## Features
- Detour at `0x0040D69E` (before `CALL [PostMessageA]` in the movie thread). If the post is `WM_ACTIVATEAPP(0, 0)` while the foreground window belongs to this process, it keeps `hwnd` (`DAT_00a1b484`, Render Window), rewrites `msg` to `WM_NULL` (a no-op that still wakes `MainWndProc`), and arms the main-thread sound-pause recovery check. Real alt-tabs are left alone.
- Detour at the main `WndProc` entry `0x0040A750` (`dropForeignDeactivate`). It drops `WM_ACTIVATEAPP(wParam == 0, any lParam)` while the foreground is ours and `IsMoviePlaying()` (`0x00740160`, `__thiscall(CClientExoApp*)`) returns `1` (`lParam = 0x1ac` case), and runs the main-thread `CExoSound::SetSoundMode(6, 0)` recovery if `AppActiveFlag != 0` while `CExoSoundInternal+0x120 != 0` (retried up to `100` main-window messages if `+0x120` is not set yet).
- Detour at `MovieWndProc` entry `0x0040C4A0` (`dropMovieDeactivate`). It drops spurious `WM_ACTIVATEAPP(wParam == 0)` on `SWMovieWindow` while this process owns the foreground, preventing premature movie abort (`BinkPause`) and preventing `MovieWindowDeactivated` (`0x00741250`) from setting `CExoSoundInternal+0x120 = 1`.
- Simple 7-byte NOP patch at `0x0040DA32` inside `CExoMoviePlayerInternal::StopMovie` (`0x0040DA20`). Keeps `*(movie + 0x30)` (`IsMoviePlaying()`) at `1` between consecutive movies in a multi-movie playlist until `0x0040D623` clears it unconditionally on playlist exit, preventing `RestoreAfterMovie` (`0x0040BF40`) -> `ReCreateWindow` (`0x00409750`) from running concurrently with the next movie.

## Configuration
- None. No ini keys.

## Logging
- Writes `k2-activation-fix_drops.txt` in the game folder with separate caps: up to `50` `ACTIVATE-DROP ... site=post|wndproc|moviewnd` lines and up to `20` `SOUND-RESUME ...` lines.

## Hooks
- Detours at `0x0040D69E` (movie-thread post site), `0x0040A750` (`MainWndProc` entry), and `0x0040C4A0` (`MovieWndProc` entry), plus a `simple` 7-byte NOP at `0x0040DA32` (`StopMovie`), all in `kotor2-steam-aspyr.hooks.toml`. Not DB-backed.

## Build
- From this folder run `python3 ../create-patch.py`.
- Host unit tests (Common contract and drop decision logic) live in the author's development workspace and are not shipped here.

## What was learned
- The load-screen hang is intermittent (about 1 launch in 8 before the fix): the false deactivate leaves the window minimised so no `WM_ACTIVATEAPP(TRUE)` ever arrives.
- Under Proton, a spurious `WM_ACTIVATEAPP(0)` arriving on `SWMovieWindow` (`MovieWndProc` `0x0040C4A0`) also sets `CExoSoundInternal+0x120 = 1` via `SetSoundMode(5, 0)`. Once the follow-up `0x0040D69E` deactivate post is dropped, `DAT_00a1b4e0` stays `1` and `RestoreAfterMovie` skips re-activation (`DAT_00a1b76c == 1`), so nothing ever calls `SetSoundMode(6, 0)` to clear `+0x120`; every newly opened Miles stream then pauses immediately inside `StreamingSource::StartStream` (`0x0070C0C0`), silencing Korriban dialog/music and auto-skipping `Delay = -1` lines.
- Calling `CClientExoApp::IsMoviePlaying` (`0x00740160`) as `__cdecl()` without passing `CClientExoApp*` in `ECX` caused `c0000005` AVs at `0x0093B57A` (`CExoMoviePlayer::IsMoviePlaying`) inside `MainWndProc`. Fixing the `__thiscall(CClientExoApp*)` ABI eliminates all `0x0093B57A` AVs; NOPing `0x0040DA32` eliminates the inter-movie `+0x30 = 0` window that let `RestoreAfterMovie` -> `ReCreateWindow` (`0x00409750`) race multi-movie transitions and fail `wglChoosePixelFormat` (error 6 -> `0x004BE437` null `glGetString` crash).

## Changelog pointer
- Version history is in the git log for this directory (1.0.0 upstream detour port, 1.1.0 `MainWndProc` second hook, 1.2.0 `MovieWndProc` third hook and sound-pause recovery, 1.2.1 retry budget and separate `SOUND-RESUME` log cap, 1.2.2 `IsMoviePlaying` `__thiscall` fix and `StopMovie` `0x0040DA32` multi-movie playlist race fix).
