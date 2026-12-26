"""Interactive opt-in test. Run with the live HaloDesk PID and the Dock hidden.

Bare Win deliberately ignores injected keys. Exercise the posted shortcut at
the DockSession boundary and leave low-level key handling to panel_shortcut_test.
"""
import ctypes as ct
from ctypes import wintypes as wt
import sys
import time


user = ct.WinDLL("user32", use_last_error=True)
user.FindWindowExW.restype = user.MonitorFromPoint.restype = user.MonitorFromWindow.restype = wt.HANDLE
user.FindWindowExW.argtypes = [wt.HWND, wt.HWND, wt.LPCWSTR, wt.LPCWSTR]
user.GetWindowThreadProcessId.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
user.MonitorFromPoint.argtypes = [wt.POINT, wt.DWORD]
user.MonitorFromWindow.argtypes = [wt.HWND, wt.DWORD]
user.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
OPEN_START = 0x8000 + 0x7BE  # OpenSmoothStart in dock_session.cpp
DOCK = {"LumeNativeDesktopDock", "LumeNativeDesktopDockBar"}
PANEL = "HaloDesk.QuickPanel"


def owner(hwnd):
    pid = wt.DWORD()
    user.GetWindowThreadProcessId(hwnd, ct.byref(pid))
    return pid.value


def wait_until(check, error):
    deadline = time.monotonic() + 3
    while not check():
        if time.monotonic() >= deadline:
            raise RuntimeError(error)
        time.sleep(.03)


def check_reveal(pid):
    helper = user.FindWindowExW(-3, None, "LumeDockSession", None)
    while helper and owner(helper) != pid:
        helper = user.FindWindowExW(-3, helper, "LumeDockSession", None)
    if not helper:
        raise RuntimeError("No live HaloDesk Dock session for this PID")
    cursor = wt.POINT()
    if not user.GetCursorPos(ct.byref(cursor)):
        raise ct.WinError(ct.get_last_error())
    monitor = user.MonitorFromPoint(cursor, 2)

    def visible():
        classes = set()

        @ct.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
        def visit(hwnd, _):
            if owner(hwnd) == pid and user.IsWindowVisible(hwnd):
                name = ct.create_unicode_buffer(64)
                user.GetClassNameW(hwnd, name, len(name))
                if name.value == PANEL or user.MonitorFromWindow(hwnd, 2) == monitor:
                    classes.add(name.value)
            return True

        user.EnumWindows(visit, 0)
        return classes

    def toggle():
        if owner(helper) != pid or not user.PostMessageW(helper, OPEN_START, 0, 0):
            raise ct.WinError(ct.get_last_error())

    if visible() & (DOCK | {PANEL, "LumeDockLaunchpad", "LumeWidgetMenuWindow"}):
        raise RuntimeError("Start with the Dock hidden and all HaloDesk popups closed")
    toggle()
    try:
        wait_until(lambda: PANEL in visible(), "Start did not open")
        wait_until(lambda: DOCK <= visible(), "The full Dock pair did not appear")
        time.sleep(.85)  # Longer than the smart-hide dwell and leave delay.
        if not (DOCK | {PANEL}).issubset(visible()):
            raise RuntimeError("Dock or Start disappeared while Start was open")
    finally:
        if PANEL in visible():
            toggle()
    wait_until(lambda: PANEL not in visible(), "Second shortcut did not close Start")
    wait_until(lambda: DOCK.isdisjoint(visible()), "Dock did not return to smart hide")
    print("PASS hidden Dock -> Start and both Dock layers -> hidden Dock")


if __name__ == "__main__":
    if len(sys.argv) != 2 or not sys.argv[1].isdigit():
        raise SystemExit("Usage: python test-start-reveal.py <HaloDesk PID>")
    check_reveal(int(sys.argv[1]))
