#pragma once
#include <windows.h>
#include <cwchar>

// Names Lume's windows use to recognise each other: window properties and
// class names shared by the shell, material DLL and installer shutdown helper. Changing a
// value here changes it for every user at once; the values are a contract
// with already-running older processes and tests, so do not rename them.
// Classes used only inside one file stay private to that file.
namespace lume::window_ids {

// Window properties.
// A desktop widget: takes part in desktop-level stacking and snapping.
inline constexpr wchar_t DesktopWidgetProp[] = L"LumeDesktopWidget";
// A desktop widget that always stays at the bottom of that layer, under the
// Dock and every other widget, and is never raised by a click.
inline constexpr wchar_t DesktopBottomProp[] = L"LumeDesktopBottom";
// A desktop widget that holds desktop icons (the icon organizer): it stays
// above every ordinary widget and below the Dock, whatever was clicked last.
inline constexpr wchar_t DesktopShelfProp[] = L"LumeDesktopShelf";
// A Lume window that takes dropped files (the island's file tray, the 时光
// widget, the Dock icon layer): an icon dragged out of the organizer is handed to it as a file,
// as to another program, instead of being kept back as over the desktop.
inline constexpr wchar_t FileDropProp[] = L"LumeFileDrop";
// On a click-through display window: the desktop widget it draws for. It
// shares that widget's place in the desktop layer, directly below it.
inline constexpr wchar_t DesktopCompanionOwnerProp[] = L"LumeDesktopCompanionOwner";
inline constexpr wchar_t OwnerDisplaySurfaceProp[] = L"LumeOwnerDisplaySurface";
inline constexpr wchar_t DisplayHostThreadProp[] = L"LumeDisplayHostActive";
inline bool LocalWindow(HWND window) {
    DWORD pid = 0;
    return window && IsWindow(window) && GetWindowThreadProcessId(window, &pid) && pid == GetCurrentProcessId();
}
inline HWND DisplayForInput(HWND input) {
    if (!LocalWindow(input)) return nullptr;
    const auto display = static_cast<HWND>(GetPropW(input, OwnerDisplaySurfaceProp));
    return LocalWindow(display) && GetPropW(display, DesktopCompanionOwnerProp) == input ? display : nullptr;
}
// A window that owns a glass material instance.
inline constexpr wchar_t GlassOwnerProp[] = L"LumeGlassOwner";
// On a glass surface window: the HWND it renders glass for.
inline constexpr wchar_t GlassSurfaceOwnerProp[] = L"LumeGlassSurfaceOwner";
// Coalesces UI requests while the material's own thread is busy rendering.
inline constexpr wchar_t GlassRestackPendingProp[] = L"LumeGlassRestackPending";
// The icon HWND supplies the stable length of the Dock's frosted canvas.
inline constexpr wchar_t DockHorizontalStageProp[] = L"LumeDockHorizontalStage";
inline constexpr wchar_t DockVerticalStageProp[] = L"LumeDockVerticalStage";
// Runtime-only display policy; never changes the persisted enabled preference.
inline constexpr wchar_t LayerSuppressedProp[] = L"LumeLayerSuppressed";
inline constexpr wchar_t LayerRoleProp[] = L"LumeLayerRole";
// Fully covered desktop content; independent of layer suppression/visibility.
inline constexpr wchar_t ContentOccludedProp[] = L"LumeContentOccluded";

// Class names.
// Every native desktop surface (Dock, clock, calendar, widgets) starts with this.
inline constexpr wchar_t DesktopClassPrefix[] = L"LumeNativeDesktop";
inline constexpr wchar_t DockIconsClass[] = L"LumeNativeDesktopDock";
inline constexpr wchar_t DockBarClass[] = L"LumeNativeDesktopDockBar";
inline constexpr wchar_t LaunchpadClass[] = L"LumeDockLaunchpad";
inline constexpr wchar_t CollectionPopupClass[] = L"LumeDockCollectionPopup";
inline constexpr wchar_t QuickPanelClass[] = L"HaloDesk.QuickPanel";
inline constexpr wchar_t WidgetMenuClass[] = L"LumeWidgetMenuWindow";
inline constexpr wchar_t ManagerClass[] = L"LumeOriginalPageWindow";
inline constexpr wchar_t TrayClass[] = L"LumeNativeApplicationTray";
inline constexpr wchar_t GlassSurfaceClass[] = L"LumeSharedMaterialSurfaceV1";
inline constexpr wchar_t DesktopDisplayClass[] = L"LumeWidgetDisplaySurface";

// Private messages that cross a window or process boundary. A receiver must
// never reuse one of these numbers for its own private message. Values are
// unchanged from before they were collected here.
// Posted by a second LumeShell to the running tray window: open the manager.
inline constexpr UINT TrayOpenMessage = WM_APP + 42;
// Posted to the shell's UI thread (no window): drain queued music work.
inline constexpr UINT ShellWakeMessage = WM_APP + 43;
// Ask a material worker to recheck its current owner and desktop companions.
inline constexpr UINT GlassRestackMessage = WM_APP + 1;
// Also cross-window, defined beside their protocols and checked below:
// widget_snap::Message/CancelMessage (WM_APP+0x6a4/0x6a5, sent between
// desktop widgets) and LumeMaterialStatusChangedMessage (WM_APP+0x5a0, posted
// by LumeGlass.dll to the window owning the glass).

inline bool HasDesktopClassPrefix(const wchar_t* name) {
    return name && wcsncmp(name, DesktopClassPrefix, sizeof(DesktopClassPrefix) / sizeof(wchar_t) - 1) == 0;
}
inline bool IsClass(HWND window, const wchar_t* name) {
    wchar_t actual[64]{};
    return GetClassNameW(window, actual, 64) && wcscmp(actual, name) == 0;
}
// These independent popup roots may take focus without leaving Show Desktop.
// Callers check the process before following a popup's owner chain.
inline bool IsDockPanel(HWND window) {
    wchar_t name[64]{};
    return GetClassNameW(window, name, 64) &&
           (!wcscmp(name, LaunchpadClass) || !wcscmp(name, CollectionPopupClass) ||
            !wcscmp(name, QuickPanelClass));
}

}  // namespace lume::window_ids
