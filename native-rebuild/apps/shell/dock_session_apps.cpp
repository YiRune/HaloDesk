#include "apps/shell/dock_session_impl.h"

namespace lume::shell {
using namespace platform::windows;
using namespace dock_session_internal;

namespace {
bool HasPath(const std::vector<std::string>& paths, std::string_view path, const dock::TextKey& key) {
    const auto wanted = key(path);
    return !wanted.empty() && std::any_of(paths.begin(), paths.end(), [&](const auto& item) { return key(item) == wanted; });
}
}

// Only build this union on explicit user actions. A folder in the grid is a
// single entry; we never enumerate subdirectories or the Start menu.
std::vector<dock::Entry> DockSession::Impl::ApplicationEntries() {
    EnsureDesktopPaths();
    auto grid = dock::LaunchpadItems(launchpadDesktop, prefs.added, prefs.order, pathKey, searchKey,
                                     prefs.collections, prefs.removed);
    std::set<std::string> seen;
    std::vector<dock::Entry> result;
    auto append = [&](dock::Entry& entry) {
        if (entry.kind != dock::EntryKind::File || entry.path.empty()) return;
        const auto key = pathKey(entry.path);
        if (!key.empty() && seen.insert(key).second) result.push_back(std::move(entry));
    };
    for (auto& entry : grid) {
        if (!entry.collection) append(entry);
        else if (const auto* group = dock::FindCollection(prefs, entry.collectionId))
            for (auto& member : dock::CollectionItems(*group, pathKey)) append(member);
    }
    return result;
}
dock::Change DockSession::Impl::SeedCategories(dock::Preferences& next) {
    if (!next.categoriesEnabled || next.categoriesInitialized || !next.categories.empty())
        return dock::Change::Unchanged;
    return dock::SeedLaunchpadCategories(next, ApplicationEntries(), pathKey);
}
std::vector<dock::Entry> DockSession::Impl::CategoryEntries(const std::string& id) {
    const auto* group = dock::FindCategory(prefs, id);
    if (!prefs.categoriesEnabled || !group || group->paths.empty()) return {};
    std::set<std::string> members;
    for (const auto& path : group->paths) members.insert(pathKey(path));
    auto entries = ApplicationEntries();
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const auto& e) {
        return !members.count(pathKey(e.path));
    }), entries.end());
    return entries;
}

// Edits to the app catalogue must not restart the tray, discard window
// previews or resolve all pinned links. Save before changing the visible view.
bool DockSession::Impl::SaveCategories(dock::Preferences next, dock::Change change) {
    if (stopped || applying || change == dock::Change::Invalid || change == dock::Change::Limit ||
        !dock::Valid(next, pathKey)) {
        error = change == dock::Change::Limit ? "limit" : "category";
        return false;
    }
    if (change == dock::Change::Unchanged) { error.clear(); return true; }
    if (!Save(next)) { error = "save"; return false; }
    prefs = std::move(next);
    load = "loaded";
    error.clear();
    firstPage.reset();
    if (!prefs.categoriesEnabled || !dock::FindCategory(prefs, categoryEditorId)) {
        categoryEditorId.clear();
        categoryEditorPaths.clear();
    }
    launchpad.Refresh();
    UpdateIcons();
    return true;
}
std::wstring DockSession::Impl::CategoryEditor(const std::string& id, bool saved) {
    const auto* category = dock::FindCategory(prefs, id);
    if (!prefs.categoriesEnabled || !category) { error = "category"; return State(false, false); }
    std::set<std::string> members;
    for (const auto& path : category->paths) members.insert(pathKey(path));
    auto entries = ApplicationEntries();
    std::set<std::string> visible;
    for (const auto& entry : entries) visible.insert(pathKey(entry.path));
    // Detached desktop links are not shown in the grid, but remain removable
    // here. A transiently unavailable desktop must never erase a user's groups.
    for (const auto& path : category->paths)
        if (!visible.count(pathKey(path))) entries.push_back({path, dock::EntryName(path) + u8"（不在应用中）"});
    const std::string prefix = std::to_string(++categoryEditorGeneration) + "_";
    categoryEditorId = id;
    categoryEditorPaths.clear();
    auto rows = nlohmann::json::array();
    const auto add = [&](const dock::Entry& entry, bool member) {
        if (rows.size() >= 2048) return;
        const auto token = prefix + std::to_string(rows.size());
        categoryEditorPaths.emplace(token, entry.path);
        auto label = OrganizerWide(entry.name);
        if (label.size() > 1024) {
            label.resize(1023);
            if (IS_HIGH_SURROGATE(label.back())) label.pop_back();
            label += L"…";
        }
        if (label.empty()) label = L"—";
        rows.push_back({{"token",token},{"name",OrganizerUtf8(label)},{"member",member}});
    };
    // Keep the row under the pointer on every edit. Only reserve space for
    // existing members first when the catalogue exceeds the wire limit.
    if (entries.size() <= 2048) {
        for (const auto& entry : entries) add(entry, members.count(pathKey(entry.path)) != 0);
    } else {
        for (const auto& entry : entries) if (members.count(pathKey(entry.path))) add(entry, true);
        for (const auto& entry : entries) if (!members.count(pathKey(entry.path))) add(entry, false);
    }
    auto result = nlohmann::json::parse(OrganizerUtf8(State(saved, saved)));
    result["categoryEditor"] = {{"id", id}, {"items", std::move(rows)}};
    return OrganizerWide(result.dump());
}

std::wstring DockSession::Impl::HandleCategory(const ui::DockCategoryCommand& command) {
    using Action = ui::DockCategoryCommand::Action;
    auto fail = [&] { error = "category"; return State(false, false); };
    const auto& id = command.id;
    if (stopped || applying || !prefs.categoriesEnabled ||
        (command.action != Action::Create && !dock::FindCategory(prefs, id))) return fail();
    if (command.action == Action::Edit) { error.clear(); return CategoryEditor(id, true); }
    auto next = prefs;
    auto change = dock::Change::Invalid;
    switch (command.action) {
    case Action::Create:
    case Action::Rename: {
        const auto wide = OrganizerWide(command.title);
        if (wide.empty() || OrganizerUtf8(wide) != command.title || iswspace(wide.front()) || iswspace(wide.back()) ||
            std::any_of(wide.begin(), wide.end(), [](wchar_t ch) { return ch < 32 || (ch >= 127 && ch <= 159); }))
            return fail();
        const auto titleKey = searchKey(command.title);
        if (titleKey.empty() || titleKey == searchKey(u8"全部") || titleKey == searchKey("All")) return fail();
        for (const auto& category : prefs.categories)
            if (category.id != id && searchKey(category.title) == titleKey) return fail();
        if (command.action == Action::Create) {
            std::string newId;
            do {
                newId = "a" + std::to_string(GetTickCount64()) + "_" + std::to_string(++categoryEditorGeneration);
            } while (dock::FindCategory(prefs, newId));
            change = dock::CreateCategory(next, std::move(newId), command.title);
        } else change = dock::RenameCategory(next, id, command.title);
        break;
    }
    case Action::Delete: change = dock::DeleteCategory(next, id); break;
    case Action::Up:
    case Action::Down: {
        std::vector<std::string> ids;
        for (const auto& category : prefs.categories) ids.push_back(category.id);
        const auto it = std::find(ids.begin(), ids.end(), id);
        if (it == ids.end() || (command.action == Action::Up ? it == ids.begin() : it + 1 == ids.end())) return fail();
        std::iter_swap(it, command.action == Action::Up ? it - 1 : it + 1);
        change = dock::ArrangeCategories(next, std::move(ids));
        break;
    }
    case Action::Add:
    case Action::Remove: {
        const auto it = categoryEditorPaths.find(command.token);
        if (id != categoryEditorId || it == categoryEditorPaths.end()) return fail();
        const auto path = it->second;
        if (command.action == Action::Add) {
            const auto entries = ApplicationEntries();
            if (std::none_of(entries.begin(), entries.end(), [&](const auto& e) { return e.path == path; })) return fail();
        }
        change = dock::SetCategoryItem(next, id, path, command.action == Action::Add, pathKey);
        return CategoryEditor(id, SaveCategories(std::move(next), change));
    }
    default: return fail();
    }
    const bool saved = SaveCategories(std::move(next), change);
    return State(saved, saved);
}
std::wstring DockSession::HandleCategory(const ui::DockCategoryCommand& command) {
    return impl_->HandleCategory(command);
}

bool DockSession::Impl::DropPathsToLaunchpad(const std::vector<std::string>& paths, const std::string& category) {
    if (!prefs.launchpadEnabled || paths.empty() || stopped || applying) return false;
    if (!category.empty() && (!prefs.categoriesEnabled || !dock::FindCategory(prefs, category))) return false;
    EnsureDesktopPaths();
    auto next = prefs;
    auto change = dock::AddToLaunchpad(next, paths, launchpadDesktop, pathKey);
    if (!category.empty() && (change == dock::Change::Changed || change == dock::Change::Unchanged)) {
        for (const auto& path : paths) {
            const auto added = dock::SetCategoryItem(next, category, path, true, pathKey);
            if (added == dock::Change::Unchanged) continue;
            change = added;
            if (change != dock::Change::Changed) break;
        }
    }
    const bool saved = SaveCategories(std::move(next), change);
    if (change != dock::Change::Unchanged) Changed(saved);
    return saved;
}
bool DockSession::Impl::SetMembership(const std::string& path, const std::string& id, bool include) {
    if (!prefs.categoriesEnabled || !prefs.launchpadEnabled || !dock::FindCategory(prefs, id)) return false;
    if (include) return DropPathsToLaunchpad({path}, id);
    auto next = prefs;
    const auto change = dock::SetCategoryItem(next, id, path, false, pathKey);
    const bool saved = SaveCategories(std::move(next), change);
    Changed(saved);
    return saved;
}
void DockSession::Impl::MembershipMenu(HWND owner, POINT point, const std::string& path) {
    if (!prefs.categoriesEnabled || !prefs.launchpadEnabled || path.empty() || prefs.categories.empty()) return;
    const std::string target = path;
    std::vector<LumeWidgetMenu::Action> rows;
    std::vector<std::pair<std::string, bool>> choices;
    for (const auto& category : prefs.categories) {
        const bool member = HasPath(category.paths, target, pathKey);
        auto label = OrganizerWide(category.title);
        rows.push_back({(member ? L"✓  " : L"＋  ") + label, static_cast<UINT>(rows.size() + 1)});
        choices.emplace_back(category.id, !member);
    }
    const auto choice = Menu([&] {
        return LumeWidgetMenu::ShowItems(owner, point, rows, true, LumeWidgetMenu::Scope::Application);
    });
    if (choice && choice <= choices.size()) {
        const auto& [id, include] = choices[choice - 1];
        SetMembership(target, id, include);
    }
}

UINT DockSession::Impl::AppsCommand(const dock::Item& item) {
    if (!prefs.launchpadEnabled || item.path.empty() || item.kind == dock::Kind::Collection ||
        dock::IsCollectionKey(item.path) || RecycleBinItem(item.path)) return 0;
    return ExistingApp(item).empty() ? dock_menu::AddToApps : dock_menu::ShowInApps;
}
bool DockSession::Impl::RunAppsCommand(UINT command, const dock::Item& item, HWND owner, POINT point) {
    if (command != dock_menu::ShowInApps && command != dock_menu::AddToApps && command != dock_menu::EditCategories)
        return false;
    if (stopped || !ready || !prefs.launchpadEnabled || item.path.empty()) return true;
    if (command == dock_menu::AddToApps) { AddDockApp(item, point, true); return true; }
    auto path = ExistingApp(item);
    if (command == dock_menu::ShowInApps) {
        if (!path.empty()) ShowApp(path);
        return true;
    }
    if (path.empty()) path = PinPath(item.path).value_or("");
    if (!path.empty()) MembershipMenu(owner, point, path);
    return true;
}
std::string DockSession::Impl::ExistingApp(const dock::Item& item) {
    if (!prefs.launchpadEnabled || item.path.empty()) return {};
    const auto key = pathKey(item.path);
    if (key.empty()) return {};
    const auto entries = ApplicationEntries();
    for (const auto& entry : entries) if (pathKey(entry.path) == key) return entry.path;
    // Use the already resolved pin identity. Never expand the user's entire
    // collection of shortcuts with shell COM calls just to open a menu.
    if (item.kind == dock::Kind::Running) {
        for (std::size_t i = 0; i < targets.size() && i < prefs.pinned.size(); ++i) {
            if (pathKey(targets[i]) != key) continue;
            for (const auto& entry : entries) if (pathKey(entry.path) == pathKey(prefs.pinned[i])) return entry.path;
        }
    }
    if (!item.target.empty()) {
        const auto target = pathKey(item.target);
        for (const auto& entry : entries) if (pathKey(entry.path) == target) return entry.path;
    }
    return {};
}
bool DockSession::Impl::AddDockApp(const dock::Item& item, POINT screen, bool toIcon) {
    if (!prefs.launchpadEnabled || (!toIcon && !launchpad.ContainsScreenPoint(screen))) return false;
    const auto category = toIcon ? std::string{} : launchpad.DropCategory(screen);
    auto path = ExistingApp(item);
    if (path.empty()) {
        const auto resolved = PinPath(item.path);
        if (!resolved || resolved->empty()) return false;
        path = *resolved;
    }
    if (!toIcon && !collectionId.empty()) {
        // A Dock-to-apps drop copies a shortcut. Even a group pinned on both
        // surfaces must not steal the source pin.
        auto next = prefs;
        const auto change = dock::AddToCollection(next, collectionId, {path}, pathKey);
        if (change == dock::Change::Unchanged) return true;
        if (change != dock::Change::Changed) { error = change == dock::Change::Limit ? "limit" : "category"; Changed(false); return false; }
        const bool saved = Apply(std::move(next));
        if (saved) launchpad.Refresh();
        Changed(saved);
        return saved;
    }
    const bool saved = DropPathsToLaunchpad({path}, category);
    if (saved && launchpad.Visible() && category.empty()) ShowApp(path);
    return saved;
}
void DockSession::Impl::ShowApp(const std::string& path) {
    if (!prefs.launchpadEnabled || path.empty()) return;
    const auto target = path;
    if (!launchpad.Visible() && !ToggleLaunchpad()) return;
    for (const auto& group : prefs.collections) {
        if (!HasPath(group.paths, target, pathKey)) continue;
        collectionId = group.id;
        launchpad.SetCollection(group.id, group.title);
        launchpad.RevealEntry(target);
        return;
    }
    BackCollection();
    launchpad.RevealEntry(target);
}
}  // namespace lume::shell
