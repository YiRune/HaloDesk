#include "apps/shell/dock_session_impl.h"

namespace lume::shell {
using namespace platform::windows;
using namespace dock_session_internal;
namespace {
std::vector<std::string> Choose(HWND owner, bool folders) {
    std::vector<std::string> paths;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return paths;
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_PATHMUSTEXIST | (folders ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST);
    dialog->SetOptions(options);
    dialog->SetTitle(folders ? L"添加文件夹到应用" : L"添加文件到应用");
    IShellItemArray* results = nullptr;
    if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResults(&results))) {
        DWORD count = 0;
        results->GetCount(&count);
        for (DWORD i = 0; i < count; ++i) {
            IShellItem* item = nullptr;
            PWSTR name = nullptr;
            if (SUCCEEDED(results->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) && name) {
                if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(name))) paths.push_back(*normalized);
            }
            CoTaskMemFree(name);
            if (item) item->Release();
        }
        results->Release();
    }
    dialog->Release();
    return paths;
}
}  // namespace

// A Dock icon dropped on the Recycle Bin leaves the Dock, like Unpin.
void DockSession::Impl::Discard(const dock::Item& item) {
    if (stopped || !ready) return;
    auto next = prefs;
    if (item.kind == dock::Kind::StartMenu) { next.showStartMenu = false; Update(next); }
    else if (item.kind == dock::Kind::Lume) { next.lumeVisible = false; Update(next); }
    else if (item.kind == dock::Kind::Pinned && !item.path.empty() &&
             dock::Unpin(next, item.path, pathKey) == dock::Change::Changed) Update(next);
    else if (item.kind == dock::Kind::Running && !item.path.empty()) {
        if (IsLumePath(item.path)) {
            if (const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
                managerHwnd && IsWindow(managerHwnd))
                PostMessageW(managerHwnd, WM_CLOSE, 0, 0);
        } else {
            dock_sources::CloseProgram(item.path);
        }
    }
}
// Answered on every drag movement, so the shortcut lookup is cached per path.
bool DockSession::Impl::RecycleBinItem(const std::string& path) {
    const auto found = recycleBins.find(path);
    if (found != recycleBins.end()) return found->second;
    if (recycleBins.size() > 64) recycleBins.clear();
    return recycleBins[path] = dock_sources::IsRecycleBin(path);
}
bool DockSession::Impl::IsLumePath(std::string_view path) const {
    return !lumePath.empty() && pathKey(path) == pathKey(lumePath);
}
// Running Explorer locations do not have a filesystem path of their own.
// Store the same shortcut type used for direct drops.
std::optional<std::string> DockSession::Impl::PinPath(const std::string& path) {
    if (RecycleBinItem(path)) return {};
    const auto* location = DockShellLocation(OrganizerWide(path));
    if (!location) return path;
    const auto key = pathKey(path);
    for (std::size_t slot = 0; slot < targets.size(); ++slot)
        if (pathKey(targets[slot]) == key) return prefs.pinned[slot];
    return ShellLocationShortcut(location);
}
bool DockSession::Impl::RequestMenuMaterial(UINT command) {
    const auto request = materialSelection;
    if (!request || (command != Liquid && command != Frosted && command != NoMaterial && command != LumeWidgetMenu::AcrylicCommand)) return false;
    request(command == Liquid ? ui::PageCommand::DockLiquidGlass : command == Frosted ?
        ui::PageCommand::DockFrostedGlass : command == LumeWidgetMenu::AcrylicCommand ? ui::PageCommand::DockAcrylic : ui::PageCommand::DockNoMaterial, ActiveDock().Handle());
    return true;
}
std::wstring DockSession::Impl::ContextPath(const dock::Item& item) const {
    using K = dock::Kind;
    if (item.kind != K::Pinned && item.kind != K::Running && item.kind != K::Window) return {};
    const auto original = OrganizerWide(item.path);
    if (const auto* location = DockShellLocation(original)) return location;
    // System locations have no file. Send the namespace item itself,
    // not the private shortcut Lume stores to keep it on the Dock.
    if (item.kind == K::Pinned && IsManagedShellLocationShortcut(item.path)) {
        const auto target = OrganizerWide(item.target.empty() ? dock_sources::ShortcutTarget(item.path) : item.target);
        if (const auto* location = DockShellLocation(target)) return location;
        if (target.rfind(L"shell:AppsFolder\\", 0) == 0) return target;
        PIDLIST_ABSOLUTE pidl = nullptr;
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        Microsoft::WRL::ComPtr<IPersistFile> file;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
            SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Load(original.c_str(), STGM_READ)) &&
            SUCCEEDED(link->GetIDList(&pidl)) && pidl) {
            PWSTR raw = nullptr;
            if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_DESKTOPABSOLUTEPARSING, &raw)) && raw) {
                std::wstring parsing(raw);
                CoTaskMemFree(raw);
                CoTaskMemFree(pidl);
                return parsing;
            }
            CoTaskMemFree(raw);
        }
        CoTaskMemFree(pidl);
        return {};
    }
    // A real shortcut's Explorer verbs belong to the shortcut itself.
    return organizer::NormalizeLocalPath(item.path) ? original : std::wstring{};
}
DockShellMenuOptions DockSession::Impl::IconMenuOptions(const dock::Item& item, bool shellItem) const {
    using K = dock::Kind;
    using A = MenuAction;
    DockShellMenuOptions menu;
    const auto add = [&](A action) { menu.actions |= DockShellMenuBit(action); };
    if (item.kind == K::Collection) {
        add(A::Open); add(A::RenameCollection); add(A::DeleteCollection);
        return menu;
    }
    menu.actions = DockShellMenuMaterialBits;
    menu.material = prefs.transparent ? A::NoneMaterial : prefs.acrylic ? A::Acrylic :
                    prefs.frosted ? A::Frosted : A::Liquid;
    add(A::Settings); add(A::NewCollection); add(A::CloseDock);
    if (!prefs.showStartMenu) add(A::AddStartMenu);
    if (!shellItem) add(A::Open);
    const bool pinned = item.kind == K::Pinned || item.kind == K::Lume;
    if (pinned) add(A::Unpin);
    else if (item.kind == K::Running && !item.path.empty()) {
        add(A::Pin);
        if (!IsLumePath(item.path) || options.managerWindow) add(A::CloseWindow);
    }
    return menu;
}
bool DockSession::Impl::UseMenuOwner(HWND owner) {
    const auto found = std::find_if(docks.begin(), docks.begin() + projected.size(), [&](const auto& dock) {
        return dock->Handle() == owner && dock->Visible();
    });
    if (found == docks.begin() + projected.size()) return false;
    activeSlot = static_cast<std::size_t>(found - docks.begin());
    return true;
}
void DockSession::Impl::ExecuteIconMenu(const PendingMenu& menu, MenuAction action) {
    using A = MenuAction;
    if (stopped || !ready || !(menu.options.actions & DockShellMenuBit(action)) || !UseMenuOwner(menu.owner)) return;
    const auto& item = menu.item;
    if (action == A::Open) {
        const auto key = dock::MotionKey(item);
        const auto found = std::find_if(items.begin(), items.end(), [&](const auto& entry) { return dock::MotionKey(entry) == key; });
        if (found != items.end()) Activate(static_cast<std::size_t>(found - items.begin()));
        return;
    }
    if (item.kind == dock::Kind::Collection && dock::IsCollectionKey(item.path)) {
        const auto id = item.path.substr(11);
        if (const auto* group = dock::FindCollection(prefs, id)) {
            if (action == A::RenameCollection) {
                const auto title = group->title;
                if (!collectionPopup.Visible() || popupId != id) ShowCollection(id);
                collectionPopup.BeginRename(id, title);
            } else if (action == A::DeleteCollection) DeleteCollection(id);
        }
        return;
    }
    UINT command = 0;
    switch (action) {
    case A::Pin: command = Pin; break;
    case A::Unpin: command = Unpin; break;
    case A::CloseWindow: command = CloseWindow; break;
    case A::Settings: command = Settings; break;
    case A::NewCollection: command = NewCollectionCommand; break;
    case A::CloseDock: command = Close; break;
    case A::NoneMaterial: command = NoMaterial; break;
    case A::Liquid: command = Liquid; break;
    case A::Frosted: command = Frosted; break;
    case A::Acrylic: command = LumeWidgetMenu::AcrylicCommand; break;
    case A::AddStartMenu: command = LumeWidgetMenu::AddStartMenu; break;
    case A::Reveal: RevealPath(item.path); return;
    default: return;
    }
    ApplyDockMenuCommand(command, item);
}
bool DockSession::Impl::LocalIconMenu(PendingMenu menu, bool shell) {
    if (stopped || !ready || !UseMenuOwner(menu.owner)) return false;
    const auto has = [&](MenuAction a) { return (menu.options.actions & DockShellMenuBit(a)) != 0; };
    menu.options.actions |= DockShellMenuBit(MenuAction::Open);
    const bool collection = menu.item.kind == dock::Kind::Collection;
    const UINT apps = AppsCommand(menu.item);
    UINT command;
    {
        MenuHoverGuard guard(this);
        command = Menu([&] {
            if (collection) return LumeWidgetMenu::ShowItems(menu.owner, menu.point, {
                {L"打开", dock_menu::OpenIcon}, {L"重命名收纳", 41}, {L"删除收纳", 42}},
                true, LumeWidgetMenu::Scope::Application);
            return dock_menu::ShowIcon(menu.owner, menu.point, prefs.frosted, prefs.transparent,
                prefs.showStartMenu, has(MenuAction::Pin), has(MenuAction::Unpin),
                has(MenuAction::CloseWindow), prefs.acrylic, shell, apps,
                apps && prefs.categoriesEnabled && !prefs.categories.empty());
        });
    }
    if (!command || stopped || !ready || !UseMenuOwner(menu.owner)) return false;
    if (RunAppsCommand(command, menu.item, menu.owner, menu.point)) return false;
    if (command == dock_menu::ShellOptions) return shell;
    if (command == dock_menu::OpenIcon) ExecuteIconMenu(menu, MenuAction::Open);
    else if (collection) {
        if (command == 41) ExecuteIconMenu(menu, MenuAction::RenameCollection);
        if (command == 42) ExecuteIconMenu(menu, MenuAction::DeleteCollection);
    } else ApplyDockMenuCommand(command, menu.item);
    return false;
}
void DockSession::Impl::FinishDockShellMenu(UINT_PTR token, MenuAction action) {
    if (!pendingMenu || pendingMenu->token != token) return;
    auto menu = std::move(*pendingMenu);
    pendingMenu.reset();
    if (action == MenuAction::Unavailable) {
        menu.options.actions |= DockShellMenuBit(MenuAction::Open);
        LocalIconMenu(std::move(menu));
    } else {
        ReleaseMenuHover();
        ExecuteIconMenu(menu, action);
    }
}
void DockSession::Impl::ExecuteStartQuickCommand(UINT command) {
    auto launch = [](const wchar_t* verb, const wchar_t* file, const wchar_t* params = nullptr) -> bool {
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, verb, file, params, nullptr, SW_SHOWNORMAL)) > 32;
    };
    auto sendWinChord = [](WORD vk) {
        INPUT input[4]{};
        input[0].type = INPUT_KEYBOARD; input[0].ki.wVk = VK_LWIN; input[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
        input[1].type = INPUT_KEYBOARD; input[1].ki.wVk = vk;
        input[2].type = INPUT_KEYBOARD; input[2].ki.wVk = vk; input[2].ki.dwFlags = KEYEVENTF_KEYUP;
        input[3].type = INPUT_KEYBOARD; input[3].ki.wVk = VK_LWIN; input[3].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
        SendInput(4, input, sizeof(INPUT));
    };
    switch (command) {
    case 101: launch(L"open", L"ms-settings:appsfeatures"); break;
    case 102: launch(L"open", L"ms-settings:powersleep"); break;
    case 103: launch(L"open", L"eventvwr.msc"); break;
    case 104: launch(L"open", L"ms-settings:about"); break;
    case 105: launch(L"open", L"devmgmt.msc"); break;
    case 106: launch(L"open", L"ms-settings:network"); break;
    case 107: launch(L"open", L"diskmgmt.msc"); break;
    case 108: launch(L"open", L"compmgmt.msc"); break;
    case 109:
        if (!launch(L"open", L"wt.exe")) launch(L"open", L"powershell.exe");
        break;
    case 110:
        if (!launch(L"runas", L"wt.exe")) launch(L"runas", L"powershell.exe");
        break;
    case 111: launch(L"open", L"taskmgr.exe"); break;
    case 112: launch(L"open", L"ms-settings:"); break;
    case 113: launch(L"open", L"explorer.exe"); break;
    case 114: sendWinChord('S'); break;
    case 115: launch(L"open", L"explorer.exe", L"shell:::{2559a1f3-21d7-11d4-bdaf-00c04f60b9f0}"); break;
    case 116: LockWorkStation(); break;
    case 117: {
        using SetSuspendStateFn = BOOLEAN (WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);
        bool suspended = false;
        if (HMODULE powr = LoadLibraryW(L"powrprof.dll")) {
            if (auto fn = reinterpret_cast<SetSuspendStateFn>(GetProcAddress(powr, "SetSuspendState"))) {
                suspended = fn(FALSE, FALSE, FALSE) != FALSE;
            }
            FreeLibrary(powr);
        }
        if (!suspended) launch(L"open", L"rundll32.exe", L"powrprof.dll,SetSuspendState 0,1,0");
        break;
    }
    case 118: launch(L"open", L"shutdown.exe", L"/r /t 0"); break;
    case 119: launch(L"open", L"shutdown.exe", L"/s /t 0"); break;
    case 120: sendWinChord('D'); break;
    default: break;
    }
}
void DockSession::Impl::OpenStartQuickMenu(std::size_t index, POINT point) {
    collectionPopup.Hide();
    launchpad.Hide();
    quickPanel.Hide();
    if (options.verification && options.verifyNativeQuickLinks && options.sendStartInput) {
        OpenWindowsStart(true);
        return;
    }
    const RECT iconRect = ActiveDock().IconBounds(index);
    const RECT dockRect = ActiveDock().ScreenBounds();
    POINT anchor = point;
    if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
        anchor.x = (iconRect.left + iconRect.right) / 2;
        anchor.y = prefs.edge == dock::Edge::Bottom
            ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
            : iconRect.top;
    }
    UINT command = 0;
    {
        MenuHoverGuard guard(this);
        command = Menu([&] {
            return LumeWidgetMenu::ShowStartQuickMenu(ActiveDock().Handle(), anchor);
        });
    }
    if (stopped || !ready || !command) return;
    EndSummon();
    ExecuteStartQuickCommand(command);
}
void DockSession::Impl::DockMenu(std::size_t index, POINT point) {
    if (stopped || !ready) return;
    // The modal menu pumps timers/settings updates, which may replace items.
    // Keep the clicked item's value alive until its command is handled.
    const auto item = index < items.size() ? std::optional<dock::Item>{items[index]} : std::nullopt;
    if (pendingMenu) {
        pendingMenu.reset();
        ReleaseMenuHover();
    }
    if (item && item->kind == dock::Kind::StartMenu) {
        OpenStartQuickMenu(index, point);
        return;
    }
    if (item && item->kind == dock::Kind::ImeIndicator) {
        OpenImeMenu(index, point);
        return;
    }
    if (item && item->kind == dock::Kind::NotificationArea && trayStatus.trayHasAttention) {
        const RECT iconRect = ActiveDock().IconBounds(index);
        const RECT dockRect = ActiveDock().ScreenBounds();
        POINT anchor = point;
        if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
            anchor.x = (iconRect.left + iconRect.right) / 2;
            anchor.y = prefs.edge == dock::Edge::Bottom
                ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                : iconRect.top;
        }
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, {
                    {L"打开后台应用", 1},
                    {L"清除托盘提醒红点", 2},
                    {L"Dock 设置", 3},
                }, true, LumeWidgetMenu::Scope::Application, true);
            });
        }
        if (stopped || !ready || !command) return;
        if (command == 1) OpenNotificationArea(index);
        else if (command == 2) ClearAllTrayAttention();
        else if (command == 3 && openSettings) openSettings();
        return;
    }
    if (item && (item->kind == dock::Kind::Network || item->kind == dock::Kind::Volume || item->kind == dock::Kind::Battery)) {
        const RECT iconRect = ActiveDock().IconBounds(index);
        const RECT dockRect = ActiveDock().ScreenBounds();
        POINT anchor = point;
        if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
            anchor.x = (iconRect.left + iconRect.right) / 2;
            anchor.y = prefs.edge == dock::Edge::Bottom
                ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                : iconRect.top;
        }
        std::vector<LumeWidgetMenu::Action> actions;
        if (item->kind == dock::Kind::Network) {
            actions = {{L"切换 Wi-Fi 网络", 1}, {L"网络和 Internet 设置", 2}, {L"Dock 设置", 4}};
        } else if (item->kind == dock::Kind::Volume) {
            actions = {{liveAudio.muted ? L"取消静音" : L"静音", 1}, {L"声音设置", 2}, {L"音量合成器", 3}, {L"Dock 设置", 4}};
        } else {
            actions = {
                {keepAwake ? L"✓ 保持唤醒 (防息屏)" : L"保持唤醒 (防息屏)", 5},
                {doNotDisturb ? L"✓ 灵动岛勿扰 (DND)" : L"灵动岛勿扰 (DND)", 6},
                {L"", 0},
                {L"电源和电池设置", 2},
                {L"打开控制中心", 1},
                {L"Dock 设置", 4}
            };
        }
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, actions, true,
                                                 LumeWidgetMenu::Scope::Application, true);
            });
        }
        if (stopped || !ready || !command) return;
        if (command == 4 && openSettings) { openSettings(); return; }
        if (command == 5) { ToggleKeepAwake(); return; }
        if (command == 6) { ToggleDoNotDisturb(); return; }
        if (item->kind == dock::Kind::Network) {
            if (command == 1) Activate(index);
            else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:network", nullptr, nullptr, SW_SHOWNORMAL);
        } else if (item->kind == dock::Kind::Volume) {
            if (command == 1) MiddleActivate(index);
            else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
            else if (command == 3) ShellExecuteW(nullptr, L"open", L"ms-settings:apps-volume", nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            if (command == 1) Activate(index);
            else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:powersleep", nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    if (item && item->kind == dock::Kind::Clock) {
        const RECT iconRect = ActiveDock().IconBounds(index);
        const RECT dockRect = ActiveDock().ScreenBounds();
        POINT anchor = point;
        if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
            anchor.x = (iconRect.left + iconRect.right) / 2;
            anchor.y = prefs.edge == dock::Edge::Bottom
                ? (dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top)
                : iconRect.top;
        }
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), anchor, {
                    {L"打开通知中心 (Win+N)", 1},
                    {L"显示桌面 (Win+D)", 3},
                    {L"", 0},
                    {keepAwake ? L"✓ 保持唤醒 (防息屏)" : L"保持唤醒 (防息屏)", 5},
                    {doNotDisturb ? L"✓ 灵动岛勿扰 (DND)" : L"灵动岛勿扰 (DND)", 6},
                    {L"", 0},
                    {L"日期和时间设置", 2},
                    {L"Dock 设置", 4},
                }, true, LumeWidgetMenu::Scope::Application, true);
            });
        }
        if (stopped || !ready || !command) return;
        EndSummon();
        if (command == 1) dock_sources::SendWinChord('N');
        else if (command == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:dateandtime", nullptr, nullptr, SW_SHOWNORMAL);
        else if (command == 3) dock_sources::SendWinChord('D');
        else if (command == 4 && openSettings) openSettings();
        else if (command == 5) ToggleKeepAwake();
        else if (command == 6) ToggleDoNotDisturb();
        return;
    }
    if (!item && !options.verification) {
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), point, {
                    {L"任务管理器", 101},
                    {L"显示桌面 (Win+D)", 102},
                    {L"显示/隐藏系统任务栏", 103},
                    {L"", 0},
                    {L"新建收纳", NewCollectionCommand},
                    {L"Dock 设置", Settings},
                    {L"关闭 Dock", Close},
                }, true, LumeWidgetMenu::Scope::Application, true);
            });
        }
        if (stopped || !ready || !command) return;
        if (command == 101) { EndSummon(); ExecuteStartQuickCommand(111); return; }
        if (command == 102) { EndSummon(); dock_sources::SendWinChord('D'); return; }
        if (command == 103) {
            if (options.toggleSystemTaskbar) options.toggleSystemTaskbar();
            else { EndSummon(); dock_sources::SendWinChord('T'); }
            return;
        }
        ApplyDockMenuCommand(command, std::nullopt);
        return;
    }
    if (!item || item->kind == dock::Kind::Separator || item->kind == dock::Kind::Launchpad ||
        item->kind == dock::Kind::SystemTray || item->kind == dock::Kind::NotificationArea) {
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowDock(ActiveDock().Handle(), point, prefs.frosted, prefs.transparent,
                                                prefs.showStartMenu, true, prefs.acrylic);
            });
        }
        ApplyDockMenuCommand(command, std::nullopt);
        return;
    }
    if (item->kind == dock::Kind::Running || item->kind == dock::Kind::Window) {
        std::wstring appName = OrganizerWide(item->name);
        if (appName.empty() && !item->path.empty()) appName = OrganizerWide(dock::EntryName(item->path));
        const bool isLume = !item->path.empty() && IsLumePath(item->path);
        const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
        const bool canClose = (item->kind == dock::Kind::Running && !item->path.empty() &&
                               (!isLume || (managerHwnd && IsWindow(managerHwnd)))) ||
                              (item->kind == dock::Kind::Window && item->window != 0);
        const auto apps = AppsCommand(*item);
        const bool canPin = !item->path.empty() && !RecycleBinItem(item->path) &&
            (isLume ? !prefs.lumeVisible : !dock::IsPinned(prefs, item->path, pathKey));
        const auto iconBitmap = !item->path.empty() ? icons.Find(OrganizerWide(item->path)) : nullptr;
        const RECT iconRect = ActiveDock().IconBounds(index);
        const RECT dockRect = ActiveDock().ScreenBounds();
        POINT anchor = point;
        if (iconRect.right > iconRect.left && iconRect.bottom > iconRect.top) {
            anchor.x = (iconRect.left + iconRect.right) / 2;
            anchor.y = dockRect.bottom > dockRect.top ? std::min(iconRect.top, dockRect.top) : iconRect.top;
        }
        UINT command = 0;
        {
            MenuHoverGuard guard(this);
            command = Menu([&] {
                return LumeWidgetMenu::ShowDockRunningItem(
                    ActiveDock().Handle(), anchor, appName, canClose,
                    iconBitmap ? iconBitmap->pixels.data() : nullptr,
                    iconBitmap ? iconBitmap->width : 0,
                    iconBitmap ? iconBitmap->height : 0, apps,
                    apps && prefs.categoriesEnabled && !prefs.categories.empty(), canPin);
            });
        }
        if (RunAppsCommand(command, *item, ActiveDock().Handle(), anchor)) return;
        if (command == LumeWidgetMenu::ActivateRunningItem) {
            if (isLume && options.presentManager && managerVisible && managerVisible()) {
                options.presentManager();
            } else {
                const auto key = dock::MotionKey(*item);
                const auto found = std::find_if(items.begin(), items.end(), [&](const auto& entry) {
                    return dock::MotionKey(entry) == key;
                });
                if (found != items.end()) Activate(static_cast<std::size_t>(found - items.begin()));
            }
        } else {
            ApplyDockMenuCommand(command, item);
        }
        return;
    }
    if (!options.verification || options.shellContextMenu) {
        const auto owner = ActiveDock().Handle();
        const auto path = ContextPath(*item);
        if (++nextMenuToken == 0) ++nextMenuToken;
        PendingMenu menu{nextMenuToken, owner, point, *item, IconMenuOptions(*item, !path.empty())};
        if (!path.empty() && helper) {
            // Keep Explorer extensions available via the native secondary menu.
            if (!LocalIconMenu(menu, true)) return;
            pendingMenu = menu;
            ActiveDock().SetContextMenuOpen(true);
            const auto submit = options.shellContextMenu ? options.shellContextMenu : ShowDockShellContextMenu;
            if (submit(owner, point, path, menu.options, helper, menu.token)) return;
            FinishDockShellMenu(menu.token, MenuAction::Unavailable);
        } else {
            LocalIconMenu(std::move(menu));
        }
        return;
    }
    if (item->kind == dock::Kind::Collection) {
        MenuHoverGuard guard(this);
        CollectionMenu(item->path.substr(11), ActiveDock().Handle(), point);
        return;
    }
    const bool onDock = item->kind == dock::Kind::Pinned || item->kind == dock::Kind::Lume;
    UINT command = 0;
    {
        MenuHoverGuard guard(this);
        command = Menu([&] {
            return LumeWidgetMenu::ShowDockItem(ActiveDock().Handle(), point, onDock, false, false,
                                                true, prefs.frosted, prefs.transparent,
                                                item->kind == dock::Kind::Running && !IsLumePath(item->path),
                                                prefs.showStartMenu, true, prefs.acrylic);
        });
    }
    ApplyDockMenuCommand(command, item);
}
void DockSession::Impl::ApplyDockMenuCommand(UINT command, const std::optional<dock::Item>& item) {
    if (stopped || !ready) return;
    if (RequestMenuMaterial(command)) return;
    auto next = prefs;
    switch (command) {
    case NewCollectionCommand: CreateNewCollection(true); break;
    case LumeWidgetMenu::AddStartMenu:
        if (!next.showStartMenu) { next.showStartMenu = true; Update(next); }
        break;
    case Pin:
        if (item && IsLumePath(item->path)) { next.lumeVisible = true; Update(next); }
        else if (item && !item->path.empty()) {
            const auto path = PinPath(item->path);
            if (path && dock::Pin(next, *path, pathKey) == dock::Change::Changed) Update(next);
        }
        break;
    case Unpin:
        if (item && item->kind == dock::Kind::Lume) {
            next.lumeVisible = false;
            Update(next);
        } else if (item && !item->path.empty() &&
                   dock::Unpin(next, item->path, pathKey) == dock::Change::Changed) {
            Update(next);
        }
        break;
    case CloseWindow:
        if (item && item->kind == dock::Kind::Running) {
            if (IsLumePath(item->path)) {
                if (const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
                    managerHwnd && IsWindow(managerHwnd))
                    PostMessageW(managerHwnd, WM_CLOSE, 0, 0);
            } else {
                dock_sources::CloseProgram(item->path);
            }
        } else if (item && item->kind == dock::Kind::Window && item->window) {
            PostMessageW(reinterpret_cast<HWND>(item->window), WM_CLOSE, 0, 0);
        }
        SetTimer(helper, SettleTimer, 600, nullptr);
        break;
    case Liquid: next.acrylic = false; next.frosted = false; next.transparent = false; Update(next); break;
    case Frosted: next.acrylic = false; next.frosted = true; next.transparent = false; Update(next); break;
    case LumeWidgetMenu::AcrylicCommand: next.acrylic = true; next.frosted = next.transparent = false; Update(next); break;
    case NoMaterial: next.acrylic = false; next.transparent = true; Update(next); break;
    case Settings: if (openSettings) openSettings(); break;
    case Close: next.enabled = false; Update(next); break;
    default: break;
    }
}
void DockSession::Impl::EntryMenu(const dock::Entry& source, POINT point) {
    const auto entry = source; // menus pump messages and may refresh the grid
    if (entry.kind == dock::EntryKind::Command || entry.kind == dock::EntryKind::Window) return;
    if (entry.collection) {
        const UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadCollection(launchpad.Handle(), point, true, OnDock(entry.collectionId)); });
        if (command == 44) { auto next = prefs; if (dock::PinCollection(next, entry.collectionId, pathKey) == dock::Change::Changed) Update(next); }
        else if (command == 45) {
            auto next = prefs;
            if (dock::UnpinCollection(next, entry.collectionId) == dock::Change::Changed) Update(next);
        }
        if (command == RenameCollectionCommand) {
            launchpad.BeginRename(entry.collectionId, entry.name);
        } else if (command == DeleteCollectionCommand) {
            DeleteCollection(entry.collectionId);
        }
        return;
    }
    const bool pinned = dock::IsPinned(prefs, entry.path, pathKey);
    const auto sourceGroup = collectionId;
    const bool inCollection = !sourceGroup.empty();
    const UINT command = Menu([&] {
        // Every launchpad item can be removed: added items leave the list,
        // desktop items are hidden from the launchpad (the file stays).
        return LumeWidgetMenu::ShowDockItem(launchpad.Handle(), point, pinned, true, inCollection,
            false, false, false, false, true, false, false, !IsManagedShellLocationShortcut(entry.path),
            0, prefs.categoriesEnabled && !prefs.categories.empty());
    });
    auto next = prefs;
    if (command == dock_menu::EditCategories) {
        MembershipMenu(launchpad.Handle(), point, entry.path);
        return;
    }
    const auto change = command == Pin ? dock::Pin(next, entry.path, pathKey)
                      : command == Unpin ? dock::Unpin(next, entry.path, pathKey)
                      : command == RemoveAdded ? dock::RemoveFromLaunchpad(next, entry.path, dock_sources::DesktopPaths(), pathKey)
                      : command == RemoveFromCollectionCommand
                          ? dock::RemoveFromCollection(next, sourceGroup, entry.path, pathKey)
                      : dock::Change::Unchanged;
    if (command == Reveal) { launchpad.Hide(); RevealPath(entry.path); return; }
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
    if (change != dock::Change::Changed) return;
    Update(next);
    launchpad.Refresh();
}
void DockSession::Impl::OpenEntry(const dock::Entry& entry) {
    if (entry.kind == dock::EntryKind::Window && entry.windowHandle) {
        launchpad.Hide();
        dock_sources::FocusWindow(entry.windowHandle);
        return;
    }
    if (entry.kind == dock::EntryKind::Command) {
        ExecuteQuickCommand(entry.quickCommand);
        return;
    }
    if (!entry.collection) {
        OpenOrganizerTarget(OrganizerWide(entry.path));
        return;
    }
    if (const auto* collection = dock::FindCollection(prefs, entry.collectionId)) {
        collectionId = entry.collectionId;
        launchpad.SetCollection(collectionId, collection->title);
    }
}
void DockSession::Impl::BackCollection() {
    if (collectionId.empty()) return;
    collectionId.clear();
    launchpad.SetCollection("", "");
}
void DockSession::Impl::CreateNewCollection(bool onDock) {
    static unsigned sequence = 0;
    const std::string id = "c" + std::to_string(GetTickCount64()) + "_" + std::to_string(++sequence);
    auto next = prefs;
    const auto change = dock::CreateCollection(next, id, "新建收纳");
    if (change != dock::Change::Changed) { error = "limit"; Changed(false); return; }
    // A new collection is the user's current organizing target; put it at
    // the front instead of sorting its title after every existing item.
    next.order.insert(next.order.begin(), dock::CollectionKey(id));
    if (onDock && dock::PinCollection(next, id, pathKey) != dock::Change::Changed) return;
    if (!Apply(std::move(next))) { Changed(false); return; }
    Changed(true);
    launchpad.Refresh();
}
void DockSession::Impl::DeleteCollection(const std::string& id) {
    auto next = prefs;
    const auto change = dock::DeleteCollection(next, id, pathKey, lumePath);
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
    if (change != dock::Change::Changed) return;
    if (!Apply(std::move(next))) { Changed(false); return; }
    Changed(true);
    if (collectionId == id) {
        collectionId.clear();
        launchpad.SetCollection("", "");
    }
    launchpad.Refresh();
}
void DockSession::Impl::RenameCollectionEntry(const std::string& id, const std::string& title) {
    if (id.empty() || title.empty()) return;
    auto next = prefs;
    if (dock::RenameCollection(next, id, title) != dock::Change::Changed) return;
    if (!Apply(std::move(next))) { Changed(false); return; }
    Changed(true);
    if (collectionId == id) {
        if (const auto* collection = dock::FindCollection(prefs, id))
            launchpad.SetCollection(id, collection->title);
    }
    launchpad.Refresh();
}
void DockSession::Impl::ArrangeLaunchpad(std::vector<std::string> order) {
    auto next = prefs;
    const auto change = collectionId.empty()
        ? dock::Arrange(next, std::move(order), pathKey)
        : dock::ArrangeCollection(next, collectionId, std::move(order), pathKey);
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
    if (change != dock::Change::Changed) return;
    if (!Apply(std::move(next))) { Changed(false); return; }
    Changed(true);
    launchpad.Refresh();
}
bool DockSession::Impl::MoveIntoCollection(const dock::Entry& entry, const std::string& id) {
    if (entry.collection || id.empty()) return false;
    return DropIntoCollection({entry.path}, id);
}
bool DockSession::Impl::RemoveCollectionMember(const dock::Entry& entry) {
    if (collectionId.empty()) return false;
    auto next = prefs;
    if (dock::RemoveFromCollection(next, collectionId, entry.path, pathKey) != dock::Change::Changed) return false;
    if (!Apply(std::move(next))) { Changed(false); return false; }
    Changed(true);
    BackCollection();
    launchpad.Refresh();
    return true;
}
bool DockSession::Impl::DropIntoCollection(const std::vector<std::string>& paths, const std::string& id) {
    auto next = prefs;
    const auto isLumePath = [this](const std::string& path) {
        return !lumePath.empty() && pathKey(path) == pathKey(lumePath);
    };
    const bool containsLume = std::any_of(paths.begin(), paths.end(), isLumePath);
    const auto change = OnDock(id) ? dock::MoveToDockCollection(next, id, paths, pathKey)
                                  : dock::AddToCollection(next, id, paths, pathKey);
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
    if (change != dock::Change::Changed) return false;
    if (containsLume) {
        next.lumeVisible = false;
        next.added.erase(std::remove_if(next.added.begin(), next.added.end(), isLumePath), next.added.end());
    }
    if (!Apply(std::move(next))) { Changed(false); return false; }
    Changed(true);
    launchpad.Refresh();
    UpdateIcons();
    return true;
}
// The two preview indices count pins and groups. Convert to the same
// visible gap used by outside drops, including Lume when it precedes us.
void DockSession::Impl::Place(std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition) {
    if (index >= items.size()) { Refresh(true); return; }
    const auto& item = items[index];
    const auto slot = item.kind == dock::Kind::Lume ? lumePosition :
        pinnedSlot + (lumePosition != DockWindow::None && lumePosition <= pinnedSlot ? 1u : 0u);
    if (slot == DockWindow::None) { Refresh(true); return; }
    auto next = prefs;
    dock::Change change;
    if (item.kind == dock::Kind::Running) {
        const auto program = pathKey(item.path);
        const auto existing = std::find_if(items.begin(), items.end(), [&](const auto& pin) {
            return pin.kind == dock::Kind::Pinned && (pathKey(pin.path) == program ||
                (!pin.target.empty() && pathKey(pin.target) == program) ||
                (!pin.runningProgram.empty() && pathKey(pin.runningProgram) == program));
        });
        const auto path = PinPath(existing != items.end() ? existing->path : item.path);
        if (!path) { Refresh(true); return; }
        change = dock::DropDockPaths(next, {*path}, slot, pathKey, lumePath);
    } else {
        change = dock::MoveDockItem(next, item, slot, pathKey);
    }
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); }
    if (change != dock::Change::Changed) { Refresh(true); return; }
    const bool saved = Apply(std::move(next));
    if (!saved) Refresh(true);
    Changed(saved);
}
bool DockSession::Impl::DropPaths(const std::vector<std::string>& paths, std::size_t slot) {
    auto next = prefs;
    std::vector<std::string> pins;
    for (const auto& path : paths) if (!RecycleBinItem(path)) pins.push_back(path);
    const auto change = dock::DropDockPaths(next, pins, slot, pathKey, lumePath);
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
    if (change != dock::Change::Changed) return false;
    const bool saved = Apply(std::move(next));
    Changed(saved);
    return saved;
}
void DockSession::Impl::Arrange(std::vector<std::string> order) {
    auto next = prefs;
    // An over-long arrangement keeps its first MaxOrder entries.
    if (dock::Arrange(next, std::move(order), pathKey) == dock::Change::Changed) Update(next);
}
void DockSession::Impl::AddMenu(POINT point) {
    UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadAdd(launchpad.Handle(), point); });
    if (command == NewCollectionCommand) { CreateNewCollection(); return; }
    if (command != AddFiles) return;
    command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadAddKind(launchpad.Handle(), point); });
    if (command != AddFiles && command != AddFolders) return;
    const auto paths = Choose(launchpad.Handle(), command == AddFolders);
    if (!paths.empty()) DropPathsToLaunchpad(paths);
}
std::optional<std::wstring> DockSession::Impl::HandlePage(ui::PageCommand command) {
    if (stopped || applying) return {};
    using ui::PageCommand;
    if (command == PageCommand::Ready) {
        if (!ready) {
            screens = ReadScreens();
            BindLegacyScreen();
        }
        return State();
    }
    if (command == PageCommand::DockSummonCaptureBegin || command == PageCommand::DockSummonCaptureEnd) {
        summonCapturing = command == PageCommand::DockSummonCaptureBegin;
        if (summonCapturing && prefs.summonMode == dock::SummonMode::Edge) EndSummon();
        UpdateSummonTriggers(true);
        return State();
    }
    auto next = prefs;
    if (command == PageCommand::DockMinimizeToDockOn || command == PageCommand::DockMinimizeToDockOff) {
        // A routing preference only. Do not restart the Dock or write Windows' animation setting.
        next.minimizeToDock = command == PageCommand::DockMinimizeToDockOn;
        const bool saved = next.minimizeToDock == prefs.minimizeToDock || Save(next);
        if (saved) {
            prefs.minimizeToDock = next.minimizeToDock;
            minimizeClick = {};
            minimizeApps = !gameIdle && prefs.minimizeToDock ? cachedRunningApps : nullptr;
            if (prefs.minimizeToDock && !minimizeApps) QueueRunningRefresh();
            load = "loaded";
            error.clear();
        } else error = "save";
        return State(saved, saved);
    }
    if (command == PageCommand::DockMinimizeAnimationOn || command == PageCommand::DockMinimizeAnimationOff) {
        const bool enabled = command == PageCommand::DockMinimizeAnimationOn;
        const auto result = WindowAnimations(enabled);
        const bool saved = result && *result == enabled;
        error = saved ? "" : "animation";
        return State(true, saved);
    }
    if (command == PageCommand::DockCategoriesOn || command == PageCommand::DockCategoriesOff) {
        auto change = dock::SetCategoriesEnabled(next, command == PageCommand::DockCategoriesOn);
        // Automatic grouping is optional. An unencodable suggestion must not
        // veto a valid request to enable manual categories.
        if (SeedCategories(next) == dock::Change::Changed) change = dock::Change::Changed;
        const bool saved = SaveCategories(std::move(next), change);
        return State(saved, saved);
    }
    const int numeric = static_cast<int>(command);
    if (command >= PageCommand::DockScreenFirst && command <= PageCommand::DockScreenLast) {
        next.screen = numeric - static_cast<int>(PageCommand::DockScreenFirst);
        auto inventory = ReadScreens();
        next.screenIdentity = ScreenIdentity(inventory, next.screen);
        if (next.screen > static_cast<int>(inventory.size()) || next.screen > static_cast<int>(screens.size()) ||
            next.screenIdentity != ScreenIdentity(screens, next.screen)) {
            if (ready) Refresh(true);
            else screens = std::move(inventory);
            error = "screen";
            return State(true, false);
        }
        const bool saved = Apply(next); return State(saved, saved);
    }
    if (command >= PageCommand::DockSummonShortcutFirst && command <= PageCommand::DockSummonShortcutLast) {
        next.summonShortcutCode = static_cast<unsigned>(numeric - static_cast<int>(PageCommand::DockSummonShortcutFirst));
        const bool saved = Apply(next); return State(saved, saved);
    }
    if(command>=PageCommand::DockLaunchpadScaleFirst&&command<=PageCommand::DockLaunchpadScaleLast){
        next.launchpadScale=60+numeric-static_cast<int>(PageCommand::DockLaunchpadScaleFirst);
        const bool saved=Apply(next);return State(saved,saved);
    }
    if(command>=PageCommand::DockLaunchpadIconScaleFirst&&command<=PageCommand::DockLaunchpadIconScaleLast){
        next.launchpadIconScale=50+numeric-static_cast<int>(PageCommand::DockLaunchpadIconScaleFirst);
        const bool saved=Apply(next);return State(saved,saved);
    }
    if (command >= PageCommand::DockPositionOffsetFirst && command <= PageCommand::DockPositionOffsetLast) {
        next.positionOffset = numeric - static_cast<int>(PageCommand::DockPositionOffsetFirst);
        const bool saved = Apply(next); return State(saved, saved);
    }
    if (command >= PageCommand::DockBounceFirst && command <= PageCommand::DockBounceLast) {
        next.bounce = numeric - static_cast<int>(PageCommand::DockBounceFirst);
        const bool saved = Apply(next); return State(saved, saved);
    }
    if (command >= PageCommand::DockReflectionRatioFirst && command <= PageCommand::DockReflectionRatioLast) {
        next.reflectionRatio = numeric - static_cast<int>(PageCommand::DockReflectionRatioFirst);
        const bool saved = Apply(next); return State(saved, saved);
    }
    if (command >= PageCommand::DockReflectionTransparencyFirst && command <= PageCommand::DockReflectionTransparencyLast) {
        next.reflectionTransparency = numeric - static_cast<int>(PageCommand::DockReflectionTransparencyFirst);
        const bool saved = Apply(next); return State(saved, saved);
    }
    const bool isNumeric = (numeric >= static_cast<int>(PageCommand::DockIconScaleFirst) &&
                            numeric <= static_cast<int>(PageCommand::DockIconScaleLast)) ||
                           (numeric >= static_cast<int>(PageCommand::DockPositionFirst) &&
                            numeric <= static_cast<int>(PageCommand::DockPositionLast)) ||
                           (numeric >= static_cast<int>(PageCommand::DockBottomOffsetFirst) &&
                            numeric <= static_cast<int>(PageCommand::DockBottomOffsetLast)) ||
                           (numeric >= static_cast<int>(PageCommand::DockIconSpacingFirst) &&
                            numeric <= static_cast<int>(PageCommand::DockIconSpacingLast));
    if (isNumeric) {
        if (numeric >= static_cast<int>(PageCommand::DockIconScaleFirst) &&
            numeric <= static_cast<int>(PageCommand::DockIconScaleLast))
            next.iconScale = 50 + numeric - static_cast<int>(PageCommand::DockIconScaleFirst);
        else if (numeric >= static_cast<int>(PageCommand::DockPositionFirst) &&
                 numeric <= static_cast<int>(PageCommand::DockPositionLast))
            next.position = numeric - static_cast<int>(PageCommand::DockPositionFirst);
        else if (numeric >= static_cast<int>(PageCommand::DockBottomOffsetFirst) &&
                 numeric <= static_cast<int>(PageCommand::DockBottomOffsetLast))
            next.bottomOffset = numeric - static_cast<int>(PageCommand::DockBottomOffsetFirst);
        else
            next.iconSpacing = 4 + numeric - static_cast<int>(PageCommand::DockIconSpacingFirst);
    } else {
        switch (command) {
        case PageCommand::DockEnable: next.enabled = true; break;
        case PageCommand::DockDisable: next.enabled = false; break;
        case PageCommand::DockLiquidGlass: next.acrylic = false; next.frosted = false; next.transparent = false; break;
        case PageCommand::DockFrostedGlass: next.acrylic = false; next.frosted = true; next.transparent = false; break;
        case PageCommand::DockAcrylic: next.acrylic = true; next.frosted = next.transparent = false; break;
        case PageCommand::DockNoMaterial: next.acrylic = false; next.transparent = true; break;
        case PageCommand::DockReflectionOn: next.reflection = true; break;
        case PageCommand::DockReflectionOff: next.reflection = false; break;
        case PageCommand::DockRunningIcons: next.runningPreview = false; break;
        case PageCommand::DockRunningPreviews: next.runningPreview = true; break;
        case PageCommand::DockShowRunningOn: next.showRunning = true; break;
        case PageCommand::DockShowRunningOff: next.showRunning = false; break;
        case PageCommand::DockSystemTrayOn:
            if constexpr (dock::SystemTrayAvailable) next.controlCenter = true;
            else return State(false, false);
            break;
        case PageCommand::DockSystemTrayOff: next.controlCenter = false; break;
        case PageCommand::DockNativeSystemPanelOn: next.nativeSystemPanel = true; break;
        case PageCommand::DockNativeSystemPanelOff: next.nativeSystemPanel = false; break;
        case PageCommand::DockEmbedTrayInControlCenterOn: next.embedTrayInControlCenter = true; break;
        case PageCommand::DockEmbedTrayInControlCenterOff: next.embedTrayInControlCenter = false; break;
        case PageCommand::DockNativeSystemTrayOn:
        case PageCommand::DockNativeSystemTrayOff: {
            const bool saved = Apply(next, command == PageCommand::DockNativeSystemTrayOn);
            return State(saved, saved);
        }
        case PageCommand::DockNotificationAreaOn: next.showNotificationArea = true; break;
        case PageCommand::DockNotificationAreaOff: next.showNotificationArea = false; break;
        case PageCommand::DockStatusNetworkOn: next.showStatusNetwork = true; break;
        case PageCommand::DockStatusNetworkOff: next.showStatusNetwork = false; break;
        case PageCommand::DockStatusVolumeOn: next.showStatusVolume = true; break;
        case PageCommand::DockStatusVolumeOff: next.showStatusVolume = false; break;
        case PageCommand::DockStatusBatteryOn: next.showStatusBattery = true; break;
        case PageCommand::DockStatusBatteryOff: next.showStatusBattery = false; break;
        case PageCommand::DockImeIndicatorOn: next.showImeIndicator = true; break;
        case PageCommand::DockImeIndicatorOff: next.showImeIndicator = false; break;
        case PageCommand::DockStatusCapsuleOn: next.showStatusCapsule = true; break;
        case PageCommand::DockStatusCapsuleOff: next.showStatusCapsule = false; break;
        case PageCommand::DockStatusUsageOn: next.showStatusUsage = true; break;
        case PageCommand::DockStatusUsageOff: next.showStatusUsage = false; break;
        case PageCommand::DockStatusDateOn: next.showStatusDate = true; break;
        case PageCommand::DockStatusDateOff: next.showStatusDate = false; break;
        case PageCommand::DockStatusBatteryPercentOn: next.showStatusBatteryPercent = true; break;
        case PageCommand::DockStatusBatteryPercentOff: next.showStatusBatteryPercent = false; break;
        case PageCommand::DockImeBadgeOn: next.showImeBadge = true; break;
        case PageCommand::DockImeBadgeOff: next.showImeBadge = false; break;
        case PageCommand::DockTrayBadgeOn: next.showTrayBadge = true; break;
        case PageCommand::DockTrayBadgeOff: next.showTrayBadge = false; break;
        case PageCommand::DockClockBadgeOn: next.showClockBadge = true; break;
        case PageCommand::DockClockBadgeOff: next.showClockBadge = false; break;
        case PageCommand::DockClockOn:
        case PageCommand::DockClockOff:
            next.showStatusDate = dock::StatusDate(prefs);
            next.showClock = command == PageCommand::DockClockOn;
            break;
        case PageCommand::DockStartMenuLaunchpad:
        case PageCommand::DockStartMenuWindows:
        case PageCommand::DockStartMenuSmooth:
            next.startMenuUsesLaunchpad = command == PageCommand::DockStartMenuLaunchpad;
            next.startMenuUsesSmooth = command == PageCommand::DockStartMenuSmooth;
            break;
        case PageCommand::DockTopmostOn: next.topmost = true; break;
        case PageCommand::DockTopmostOff: next.topmost = false; break;
        case PageCommand::DockSummonEnable: next.summonEnabled = true; break;
        case PageCommand::DockSummonDisable: next.summonEnabled = false; break;
        case PageCommand::DockSummonShortcutMode: next.summonMode = dock::SummonMode::Shortcut; break;
        case PageCommand::DockSummonEdgeMode: next.summonMode = dock::SummonMode::Edge; break;
        case PageCommand::DockPositionModeCenter: next.positionMode = dock::PositionCenter; break;
        case PageCommand::DockPositionModeLeft: next.positionMode = dock::PositionLeft; break;
        case PageCommand::DockPositionModeRight: next.positionMode = dock::PositionRight; break;
        case PageCommand::DockEdgeBottom: next.edge = dock::Edge::Bottom; break;
        case PageCommand::DockEdgeTop: next.edge = dock::Edge::Top; break;
        case PageCommand::DockEdgeLeft: next.edge = dock::Edge::Left; break;
        case PageCommand::DockEdgeRight: next.edge = dock::Edge::Right; break;
        case PageCommand::DockLaunchpadEnable: next.launchpadEnabled = true; break;
        case PageCommand::DockLaunchpadDisable: next.launchpadEnabled = false; break;
        case PageCommand::DockLaunchpadThemeDark: next.launchpadTransparent = false; break;
        case PageCommand::DockLaunchpadThemeTransparent: next.launchpadTransparent = true; break;
        case PageCommand::DockStartMenuOn: next.showStartMenu = true; break;
        case PageCommand::DockStartMenuOff: next.showStartMenu = false; break;
        case PageCommand::DockReset: {
            volumeWheel = {};
            ResetLook(next);
            const bool saved = Apply(next, false);
            return State(saved, saved);
        }
        default: return {};
        }
    }
    const bool saved = Apply(next);
    return State(saved, saved);
}
}  // namespace lume::shell
