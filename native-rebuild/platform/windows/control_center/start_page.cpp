#include "platform/windows/control_center/start_page.h"
#include <map>
#include <unordered_set>

namespace lume::platform::windows::control_center {
namespace {
unsigned ComputeMenuFlags(const PanelAnchor& anchor, const StartApp& app) {
    unsigned flags = AppMenuFlags::Uninstall;
    if (app.canRunAsAdmin) flags |= AppMenuFlags::RunAsAdmin;
    if (app.canOpenLocation) flags |= AppMenuFlags::OpenLocation;
    if (!app.DockTarget().empty() && anchor.setDockPin) {
        flags |= AppMenuFlags::DockPin;
        if (anchor.isDockPinned && anchor.isDockPinned(app.DockTarget())) flags |= AppMenuFlags::DockPinned;
    }
    if (!app.shellPath.empty() && anchor.showShellMenu) flags |= AppMenuFlags::MoreOptions;
    return flags;
}
unsigned ComputeFileMenuFlags(const PanelAnchor& anchor) {
    unsigned flags = AppMenuFlags::IsFile | AppMenuFlags::OpenLocation;
    if (anchor.showShellMenu) flags |= AppMenuFlags::MoreOptions;
    return flags;
}
}

RECT StartPage::Available(const PanelAnchor& anchor, RECT screen) {
    auto room = screen;
    const auto& icon = anchor.capsule;
    const auto& bar = IsRectEmpty(&anchor.bar) ? icon : anchor.bar;
    switch (anchor.edge) {
    case dock::Edge::Bottom: room.bottom = std::min({room.bottom, icon.top, bar.top}); break;
    case dock::Edge::Top: room.top = std::max({room.top, icon.bottom, bar.bottom}); break;
    case dock::Edge::Left: room.left = std::max({room.left, icon.right, bar.right}); break;
    case dock::Edge::Right: room.right = std::min({room.right, icon.left, bar.left}); break;
    }
    return room.right - room.left >= 180 && room.bottom - room.top >= 215 ? room : screen;
}

bool StartPage::CommitText(PanelView& view, std::wstring_view text) {
    if (view.page != Page::Start || view.HasPopup() || view.search.size() >= 128) return false;
    auto n = std::min(text.size(), 128 - view.search.size());
    if (n && IS_HIGH_SURROGATE(text[n - 1])) --n;
    if (!n) return false;
    view.search.append(text.data(), n);
    return true;
}

bool SameStartCatalog(const StartCatalog& a, const StartCatalog& b) {
    if (a.synced != b.synced || a.apps.size() != b.apps.size()) return false;
    for (std::size_t i = 0; i < a.apps.size(); ++i) {
        const auto& x = a.apps[i];
        const auto& y = b.apps[i];
        if (x.id != y.id || x.name != y.name || x.group != y.group || x.pin != y.pin ||
            x.filePath != y.filePath || x.shellPath != y.shellPath ||
            x.canRunAsAdmin != y.canRunAsAdmin || x.canOpenLocation != y.canOpenLocation) {
            return false;
        }
    }
    return true;
}

void StartPage::ReplaceCatalog(StartCatalog next) {
    catalog = std::move(next);
    cache_.clear();
    overviewIcons_.clear();
    fetching = false;
    ++catalogGeneration_;
}

void StartPage::Project(const PanelAnchor& anchor, PanelView& view) const {
    // A pending frame must never dispatch old hit indices against a new catalog or query.
    view.spots.clear();
    view.start.clear();
    view.synced = catalog.synced;
    const auto& apps = catalog.apps;
    if (apps.empty() || !view.search.empty()) view.category.clear();
    if (view.menu.owner.command == Command::LaunchApp) view.menu = {};
    if (view.search.empty() && apps.empty()) return;
    std::map<std::wstring, std::vector<std::size_t>> groups;
    std::unordered_set<std::wstring> hidden(anchor.hidden.begin(), anchor.hidden.end());
    std::unordered_map<std::wstring, std::size_t> local;
    for (std::size_t i = 0; i < anchor.pins.size(); ++i) local.emplace(anchor.pins[i], i);
    std::vector<std::pair<std::size_t, std::size_t>> pins;
    std::vector<bool> pinned(apps.size());
    std::vector<std::pair<int, std::size_t>> matched;
    for (std::size_t i = 0; i < apps.size(); ++i) {
        const auto& app = apps[i];
        if (app.pin >= 0 && !hidden.count(app.id)) {
            pins.emplace_back(static_cast<std::size_t>(app.pin), i);
            pinned[i] = true;
        } else if (const auto it = local.find(app.id); it != local.end()) {
            pins.emplace_back(apps.size() + it->second, i);
            pinned[i] = true;
        }
        if (view.search.empty()) groups[app.group].push_back(i);
        else if (const int score = ScoreStartAppMatch(view.search, app.name, app.group, app.filePath, app.id); score > 0)
            matched.emplace_back(score + (pinned[i] ? 40 : 0), i);
    }
    auto header = [&](const std::wstring& name) {
        view.start.push_back({name, {}, true, false, 0});
    };
    auto add = [&](std::size_t i) {
        Image image;
        if (const auto it = cache_.find(i); it != cache_.end()) {
            image = it->second;
        } else if (auto cached = CachedStartIcon(apps[i].id)) {
            image = cached;
            if (cache_.size() < 108) cache_.emplace(i, cached);
        }
        view.start.push_back({apps[i].name, std::move(image), false, pinned[i], i,
                              ComputeMenuFlags(anchor, apps[i])});
    };
    if (!view.search.empty()) {
        std::sort(matched.begin(), matched.end(), [&](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
                apps[a.second].name.c_str(), -1, apps[b.second].name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
        });
        // Broad application matches can fill several screens. Keep files
        // within the first viewport without dropping the remaining apps.
        const bool hasFiles = filesQuery == view.search && !files.empty();
        const auto first = hasFiles ? std::min<std::size_t>(6, matched.size()) : matched.size();
        if (first) {
            header(L"应用");
            for (std::size_t i = 0; i < first; ++i) add(matched[i].second);
        }
        if (hasFiles) {
            header(L"文件");
            const unsigned fileFlags = ComputeFileMenuFlags(anchor);
            for (std::size_t fi = 0; fi < files.size(); ++fi) {
                const auto it = fileCache_.find(files[fi].path);
                view.start.push_back({files[fi].name, it == fileCache_.end() ? Image{} : it->second,
                                      false, false, fi, fileFlags, true});
            }
        }
        if (matched.size() > first) {
            header(L"更多应用");
            for (std::size_t i = first; i < matched.size(); ++i) add(matched[i].second);
        }
        return;
    }
    // Windows creates a distinct category once it contains at least three apps.
    std::vector<std::size_t> other;
    for (auto it = groups.begin(); it != groups.end(); ) {
        if (it->first != L"其他应用" && it->second.size() < 3) {
            other.insert(other.end(), it->second.begin(), it->second.end());
            it = groups.erase(it);
        } else ++it;
    }
    if (!other.empty()) {
        auto& rest = groups[L"其他应用"];
        rest.insert(rest.end(), other.begin(), other.end());
    }
    if (!view.category.empty() && groups.find(view.category) == groups.end()) view.category.clear();
    // A category floats above this same projection. Keep the pins, group headers
    // and app identities available to both surfaces, including after a pin edit.
    header(pins.empty() ? L"已固定   ·   右键应用可固定到这里" : L"已固定");
    std::sort(pins.begin(), pins.end());
    for (const auto& pin : pins) add(pin.second);
    for (auto& group : groups) {
        header(group.first);
        auto& ids = group.second;
        std::stable_sort(ids.begin(), ids.end(), [&](std::size_t a, std::size_t b) {
            return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
                apps[a].name.c_str(), -1, apps[b].name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
        });
        for (const auto i : ids) add(i);
    }
}

const StartApp* StartPage::Resolve(const PanelView& view, std::size_t slot) const {
    if (slot >= view.start.size()) return nullptr;
    const auto& tile = view.start[slot];
    return !tile.header && !tile.isFile && tile.app < catalog.apps.size() ? &catalog.apps[tile.app] : nullptr;
}

const StartFileResult* StartPage::ResolveFile(const PanelView& view, std::size_t slot) const {
    if (slot >= view.start.size()) return nullptr;
    const auto& tile = view.start[slot];
    return !tile.header && tile.isFile && tile.app < files.size() ? &files[tile.app] : nullptr;
}

bool StartPage::OpenAppMenu(PanelView& view, std::uint32_t slot, const PanelAnchor* anchor) const {
    if (view.menu.Open() || view.page != Page::Start || !view.Find({Command::LaunchApp, slot})) return false;
    if (const auto* app = Resolve(view, slot)) {
        if (anchor) view.start[slot].menuFlags = ComputeMenuFlags(*anchor, *app);
        view.menu = {{Command::LaunchApp, slot}, 0, 0, app->id, view.start[slot].pinned};
        return true;
    }
    if (const auto* file = ResolveFile(view, slot)) {
        if (anchor) view.start[slot].menuFlags = ComputeFileMenuFlags(*anchor);
        view.menu = {{Command::LaunchApp, slot}, 0, 0, file->id, false};
        return true;
    }
    return false;
}

bool StartPage::MatchesAppMenu(const PanelView& view, std::uint32_t slot) const {
    if (view.page != Page::Start || !(view.menu.owner == Target{Command::LaunchApp, slot})) return false;
    if (const auto* app = Resolve(view, slot))
        return view.menu.appId == app->id && view.menu.pinned == view.start[slot].pinned;
    if (const auto* file = ResolveFile(view, slot))
        return view.menu.appId == file->id && !view.menu.pinned;
    return false;
}

bool StartPage::TogglePin(PanelAnchor& anchor, const PanelView& view, std::size_t slot) const {
    const auto* app = Resolve(view, slot);
    if (!app || !anchor.savePins) return false;
    auto pins = anchor.pins, hidden = anchor.hidden;
    for (auto* list : {&pins, &hidden})
        list->erase(std::remove(list->begin(), list->end(), app->id), list->end());
    if (view.start[slot].pinned) {
        if (app->pin >= 0) hidden.push_back(app->id);
    } else if (app->pin < 0) pins.push_back(app->id);
    if (!anchor.savePins(pins, hidden)) return false;
    anchor.pins.swap(pins);
    anchor.hidden.swap(hidden);
    return true;
}

namespace {
// The card exports one click target for the miniature group. Its preview
// also needs the next four icons, without four extra keyboard targets.
template<class Visit>
void VisibleStartApps(const PanelView& view, Visit visit) {
    for (const auto& spot : view.spots) {
        const auto i = static_cast<std::size_t>(spot.target.index);
        if (i >= view.start.size()) continue;
        if (spot.target.command == Command::LaunchApp && !view.start[i].header && !view.start[i].isFile)
            visit(view.start[i].app);
        if (spot.target.command != Command::OpenCategory || !view.start[i].header) continue;
        auto end = i + 1;
        while (end < view.start.size() && end < i + 8 && !view.start[end].header) ++end;
        for (auto j = i + 4; j < end; ++j)
            if (!view.start[j].isFile) visit(view.start[j].app);
    }
}
}
bool StartPage::OpenCategory(PanelView& view, std::uint32_t header) {
    if (view.page != Page::Start || view.HasPopup() || !view.search.empty() || !header ||
        header >= view.start.size() || !view.start[header].header ||
        (!view.Find({Command::OpenCategory, header}) && !view.Find({Command::CategoryTitle, header}))) return false;
    const auto next = static_cast<std::size_t>(header) + 1;
    if (next >= view.start.size() || view.start[next].header) return false;
    overviewIcons_.clear();
    VisibleStartApps(view, [&](std::size_t i) { overviewIcons_.push_back(i); });
    view.category = view.start[header].name;
    return true;
}
StartPage::Request StartPage::MissingIcons(PanelView& view) {
    Request request;
    if (fetching) return request;
    auto consider = [&](std::size_t slot) {
        if (slot >= view.start.size()) return;
        const auto& tile = view.start[slot];
        if (tile.header || tile.isFile || tile.image || tile.app >= catalog.apps.size()) return;
        if (request.size() < 12 && cache_.try_emplace(tile.app, nullptr).second)
            request.emplace_back(tile.app, catalog.apps[tile.app].id);
    };
    for (const auto& spot : view.spots) {
        const auto i = static_cast<std::size_t>(spot.target.index);
        if (i >= view.start.size()) continue;
        if (spot.target.command == Command::LaunchApp) consider(i);
        if (spot.target.command != Command::OpenCategory || !view.start[i].header) continue;
        auto end = i + 1;
        while (end < view.start.size() && end < i + 8 && !view.start[end].header) ++end;
        for (auto j = i + 4; j < end; ++j) consider(j);
    }
    fetching = !request.empty();
    return request;
}

void StartPage::Supply(PanelView& view, Icons icons) {
    fetching = false;
    for (auto& entry : icons) cache_[entry.first] = std::move(entry.second);
    for (auto& tile : view.start) {
        if (tile.header || tile.isFile) continue;
        if (const auto it = cache_.find(tile.app); it != cache_.end()) tile.image = it->second;
    }
    // A fast scroll through a large catalog must not retain every 96px bitmap.
    if (cache_.size() > 108) {
        std::unordered_set<std::size_t> visible;
        VisibleStartApps(view, [&](std::size_t i) { visible.insert(i); });
        if (!view.category.empty()) visible.insert(overviewIcons_.begin(), overviewIcons_.end());
        for (auto it = cache_.begin(); it != cache_.end() && cache_.size() > 84; )
            if (!visible.count(it->first)) it = cache_.erase(it);
            else ++it;
        for (auto& tile : view.start)
            if (!tile.header && !tile.isFile && !cache_.count(tile.app)) tile.image.reset();
    }
}

StartPage::FileRequest StartPage::MissingFileIcons(PanelView& view) {
    FileRequest request;
    if (fetchingFiles) return request;
    for (const auto& spot : view.spots) {
        if (spot.target.command != Command::LaunchApp) continue;
        const auto i = static_cast<std::size_t>(spot.target.index);
        if (i >= view.start.size()) continue;
        const auto& tile = view.start[i];
        if (tile.header || !tile.isFile || tile.app >= files.size()) continue;
        const auto& path = files[tile.app].path;
        if (!path.empty() && request.size() < 12 && fileCache_.try_emplace(path, nullptr).second)
            request.push_back(path);
    }
    fetchingFiles = !request.empty();
    return request;
}

void StartPage::SupplyFileIcons(PanelView& view, FileIcons icons) {
    fetchingFiles = false;
    for (auto& entry : icons) fileCache_[entry.first] = std::move(entry.second);
    for (auto& tile : view.start) {
        if (tile.header || !tile.isFile || tile.app >= files.size()) continue;
        if (const auto it = fileCache_.find(files[tile.app].path); it != fileCache_.end())
            tile.image = it->second;
    }
    if (fileCache_.size() > 96) {
        std::unordered_set<std::wstring> visible;
        for (const auto& spot : view.spots) {
            if (spot.target.command != Command::LaunchApp) continue;
            const auto i = static_cast<std::size_t>(spot.target.index);
            if (i < view.start.size() && !view.start[i].header && view.start[i].isFile &&
                view.start[i].app < files.size()) {
                visible.insert(files[view.start[i].app].path);
            }
        }
        for (auto it = fileCache_.begin(); it != fileCache_.end() && fileCache_.size() > 96; ) {
            if (!visible.count(it->first)) it = fileCache_.erase(it);
            else ++it;
        }
        for (auto& tile : view.start) {
            if (!tile.header && tile.isFile && tile.app < files.size() &&
                !fileCache_.count(files[tile.app].path)) {
                tile.image.reset();
            }
        }
    }
}
} // namespace lume::platform::windows::control_center
