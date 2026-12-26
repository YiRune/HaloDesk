# HaloDesk (`D:\lume_se`) — Agent Collaboration & Engineering Guide

This file is the shared handbook for all coding agents (OpenAI Codex / ChatGPT, Antigravity `agy`, etc.) working on **HaloDesk** in Orca or standalone sessions.

## 1. Project Overview & Key Paths

- **Product**: HaloDesk — native Windows 10/11 x64 C++20 Win32 / Direct2D / WebView2 desktop shell (Dock, Launchpad, Dynamic Island, Desktop Widgets & Organizer, Taskbar Runtime, Wireless Battery).
- **Current Released Version**: `v2.2.0` (`main`, GitHub repo `https://github.com/YiRune/HaloDesk`).
- **Repository Root**: `D:\lume_se`
  - C++ & UI source: `D:\lume_se\native-rebuild\`
  - Release build output: `D:\lume_se\build-artifacts\native-rebuild\release\`
  - Local hot-deploy script (requires elevated PowerShell 7): `D:\lume_se\build-artifacts\deploy-v104.ps1`
  - Installer packaging: `D:\lume_se\native-rebuild\packaging\HaloDeskSetup.iss` & `native-rebuild\tools\build-installer.ps1`
- **Live Installed Directory (User's Machine)**: `D:\Program Files\HaloDesk\`
  - Live log: `D:\Program Files\HaloDesk\Diagnostics\lume.log`

---

## 2. Hard Red Lines (NEVER Violate)

1. **NEVER touch live user data**: Never overwrite, clear, or reset `*.json` configs, `Data\`, or `Diagnostics\lume.log` under `D:\Program Files\HaloDesk\`.
2. **NEVER bypass UAC**: For local deployment to `D:\Program Files\HaloDesk\`, give the user the elevated PowerShell 7 command:
   ```powershell
   pwsh -NoProfile -File 'D:\lume_se\build-artifacts\deploy-v104.ps1'
   ```
3. **NEVER package installers, `git push`, or create/update GitHub Releases unless explicitly requested by the user**:
   - Daily bug fixes and feature iterations are **local build + test + local deploy command ONLY**.
   - When the user *does* explicitly ask to push or publish a release, note that direct `github.com:443` fails on this machine and requires the local proxy:
     ```powershell
     $env:HTTPS_PROXY='http://127.0.0.1:7897'; $env:HTTP_PROXY='http://127.0.0.1:7897'
     ```
4. **What's New Guide (`native-rebuild/ui/whats-new.js`) Rule**:
   - Every **feature** release MUST update `WHATS_NEW_VERSION` and list **only** that release's new features / experience upgrades (**omit bug fixes**). It displays once on the first Settings open after updating.
   - Pure **bug-fix** patch releases (like `v2.1.2`) keep `WHATS_NEW_VERSION` unchanged.
5. **Product Scope — Do NOT Re-add Rejected Features**:
   - With Dock enabled, default to the localized Smooth control center for the status capsule and `Win+A`. When `nativeSystemPanel` is enabled, stop the Smooth tray host and shortcut interceptor and use the Windows tray and Quick Settings together. Keep a direct Dock entry to Background Apps and the IME controls in the capsule. Reorder tray icons inside the panel only. Keep the real taskbar independent. The Smooth tray host shares the `Shell_TrayWnd` class, so use `FindExplorerTaskbar()` to locate the real Explorer bar.
   - Launchpad indexes **Desktop + user-added items/folders ONLY** (NO Start Menu indexing).
   - **Do NOT add**: native screenshot/annotation/pin tool, Dynamic Island clipboard history, Dynamic Island file stash, Dock single-window wheel minimize/restore, wireless mouse battery appended to Dock battery tooltip, or `interfaceScale` zoom slider.
   - **Do NOT proactively modify** (pending user decision):
     - MLOONG MX302 Pro cold-start wireless battery polling delay (`vendor/wireless-battery/drivers/rapoo.cpp`, user asked for explanation only).
     - Dock blank-area actions (wheel virtual-desktop switch / right-click quick menu — user has not yet decided whether to keep or remove).

---

## 3. Build, Test & Verification Rules

- **Root causes for fixes and ports**: Trace the shared path from the data source through state, rendering, and interaction. For a port, compare with the upstream implementation and the platform behavior. Fix the cause at the shared boundary and verify representative cases across configurations. Treat a reported example as a regression case. Avoid special cases for one device, adapter name, screen size, or a single failing assertion.

- **Toolchain**: Windows 11 x64, VS 2022 MSVC (`/W4 /WX` — warnings are errors), Ninja, Windows SDK `10.0.26100.0`, PowerShell 7 (`pwsh`), Node.js (for UI tests).
- **Chinese Windows + Ninja Header Cache Pitfall (CRITICAL)**:
  - Always run `chcp 65001` before `cmake --build`.
  - Whenever **any `.h` file is modified**, delete affected `.obj` files in **BOTH** `build-artifacts\native-rebuild\release\CMakeFiles\` **AND** `build-artifacts\native-rebuild\release\tests\` (or rebuild with `--clean-first`) — otherwise Ninja on Chinese MSVC may skip recompiling test `.obj`s and cause silent ABI crashes.
- **Release Build**:
  ```bat
  chcp 65001
  cmake --build build-artifacts/native-rebuild/release --target LumeShell LumeIconHost LumeSetupShutdown lume-material-dll
  ```
  - **UI Integrity Rule**: After editing *any* file under `native-rebuild/ui/`, you MUST rebuild `LumeShell` so `generated/ui_integrity_manifest.h` is regenerated with updated SHA-256 hashes (otherwise runtime UI integrity check fails).
- **Tests**:
  - For routine verification use `pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1` from the workspace root. Add `-Suite All` for the reviewed private-desktop and headless motion cases. Use `-List` to see the selected tests. Keep the user's mouse, keyboard and foreground window undisturbed.
  - The full C++ suite includes live pointer and focus tests. Reserve it for an explicitly requested interactive test run. After building test targets run `ctest --test-dir build-artifacts/native-rebuild/release --output-on-failure -j 1`. Run `lume-island-notification-receiver-test` 3x to verify stability.
  - Frontend UI tests: run `node --test tests/` inside `native-rebuild/ui/`.
- **Avoid Concurrent Builds in Orca**: If running multiple Orca worktrees in parallel, do **not** run C++ builds simultaneously against the same `build-artifacts/native-rebuild/release` directory (file lock conflicts).

---

## 4. Architecture Invariants & Past Pitfalls (Do Not Regress)

1. **Window Layering (`window_layer_policy.h`)**:
   - `Kind::Popup` defaults to `aboveApplications = false` and intercepts `HWND_TOPMOST` inside `WM_WINDOWPOSCHANGING`.
   - Any popup that must stay above normal windows (e.g. `launchpad_window.cpp`) MUST call `window_layer::SetAboveApplications(hwnd, true)` in addition to `WS_EX_TOPMOST` / `HWND_TOPMOST`.
   - Launchpad hotkey (`Alt+Space`) must remain blocked during fullscreen, maximized foreground windows, and games (`LaunchpadHotkeyBlocked()` in `apps/shell/dock_session.cpp`).
2. **Process-Global Raw Input Ownership**:
   - Keyboard Raw Input `(usagePage=1, usage=6)` is **process-global** and exclusively owned by `DesktopIconsRuntime`.
   - **Never** register keyboard `RegisterRawInputDevices` in other modules (e.g. `dynamic_island_session.cpp` uses lightweight `150ms` `GetKeyState` polling for Caps/NumLock), otherwise desktop icon hiding fails with `DesktopIconsError::InputBusy`.
3. **Taskbar Bridge Allowlist (`ui/bridge.js`)**:
   - `taskbarType` allowlist MUST include `'hidden'` so `FullyHidden` mode renders and toggles properly in Settings.
4. **Dock Smart-Hide & Z-Order**:
   - `ScanDesktop()` (`platform/windows/dock/dock_desktop_layer.cpp`) hides Dock when **any** visible non-minimized normal window overlaps it (fullscreen protection stays foreground-only).
   - Keep `locationHook_` bound process-wide `(pid, 0)`, never unhook on own overlays/desktop, keep the `16ms` `DragPollTimer` across `MOVESIZESTART..MOVESIZEEND`, and preserve `Place(bool allowHide)` so hide animations are never skipped.
   - Keep summoned Dock visible while hovering native tray overflow (`IsTrayOverflowOpen()` / `TrayOverflowRect()`) or transient 3rd-party tray menus (`IsTransientTopmostMenu()`), and do not re-push an already-topmost Dock above newer tray menus.
   - In Smooth mode the status capsule and Background Apps share one panel. Keep wireless and device management in the panel, with OS consent when required. Preserve fast switching, the original IME target, and fullscreen protection. Verification mode must leave system hotkeys and global input hooks alone.
5. **Desktop Widgets & Organizer**:
   - All persistent desktop widget windows (`native_widget_window.cpp`, `native_calendar_window.cpp`, `native_clock_window.cpp`, `island_window.cpp`, `dock_window.cpp`) intercept `Alt+F4` (`WM_SYSCOMMAND` `SC_CLOSE`) so shutting down Windows via `Alt+F4` does not close widgets. External `WM_CLOSE` must never disable widgets in settings.
   - Organizer `F2` inline rename (`organizer_session.cpp`, `organizer_view.{h,cpp}`) must hide the original label via `editingItem` while editing and preserve `.lnk`/`.url` extensions.
   - Overview page (`ui/pages.js`) must display all enabled desktop widgets (`Math.max(8, widEnabled)`).
6. **Dynamic Island Canvas**:
   - `island_window.cpp::Draw()` only shrinks canvas to idle width when truly idle; expand dynamically to `max(w, width.target) + 4` for notifications/active states so notifications are never clipped.
7. **Admin Persistence Across Updates**:
   - `HaloDeskSetup.iss` grants `{app}` `users-modify`, writes `HKCU\...\AppCompatFlags\Layers` = `~ RUNASADMIN`, and omits `runasoriginaluser`.
   - `startup_task.cpp` must NOT clear the `RUNASADMIN` compatibility layer.
8. **Performance & Memory Baseline**:
   - Gate `LumeTaskbarCore.exe` off when taskbar is `FullyHidden`; keep 240Hz `FrameClock` VBlank pacing, off-UI-thread `WH_MOUSE_LL`, `IDWriteTextLayout` LRU cache, `DWRITE_FACTORY_TYPE_SHARED`, `SharedOrganizerIconCache`, 7 `/DELAYLOAD` DLLs, and `HeapCompact` instead of periodic working-set thrashing.

---

## 5. Multi-Agent Workflow (Orca: Codex Primary + Antigravity Collaborator)

- **Preferred Split**:
  - **Codex (Primary)**: Feature implementation, refactoring, local Release build & C++ / UI test execution.
  - **Antigravity (Reviewer / Polish)**: Diff review against the invariants above, Win32 edge-case debugging, `ui/whats-new.js` updates, and release verification when requested.
- **Communication**: Keep updates concise, factual, and verified against actual builds/tests; use PowerShell 7 (`pwsh`) syntax for user-facing commands.
