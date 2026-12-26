#include "platform/windows/control_center/start_page.h"
#include <map>
#include <unordered_set>

namespace lume::platform::windows::control_center {
namespace {
bool Matches(const std::wstring& value, const std::wstring& query) {
    return FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,
        FIND_FROMSTART | NORM_IGNORECASE | NORM_IGNOREWIDTH | NORM_IGNORENONSPACE,
        value.c_str(), -1, query.c_str(), -1, nullptr, nullptr, nullptr, 0) >= 0;
}
}

void StartPage::Project(const PanelAnchor& anchor, PanelView& view) const {
    view.start.clear();
    view.synced = catalog.synced;
    const auto& apps = catalog.apps;
    if (apps.empty()) return;
    std::map<std::wstring, std::vector<std::size_t>> groups;
    std::unordered_set<std::wstring> hidden(anchor.hidden.begin(), anchor.hidden.end());
    std::unordered_map<std::wstring, std::size_t> local;
    for (std::size_t i = 0; i < anchor.pins.size(); ++i) local.emplace(anchor.pins[i], i);
    std::vector<std::pair<std::size_t, std::size_t>> pins;
    std::vector<bool> pinned(apps.size());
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
        else if (Matches(app.name, view.search) || Matches(app.group, view.search))
            groups[L"搜索结果"].push_back(i);
    }
    auto header = [&](const std::wstring& name) {
        view.start.push_back({name, {}, true, false, 0});
    };
    auto add = [&](std::size_t i) {
        const auto it = cache_.find(i);
        view.start.push_back({apps[i].name, it == cache_.end() ? Image{} : it->second, false, pinned[i], i});
    };
    if (view.search.empty()) {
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
    }
    if (view.search.empty() && view.category.empty()) {
        header(pins.empty() ? L"已固定   ·   右键应用可固定到这里" : L"已固定");
        std::sort(pins.begin(), pins.end());
        for (const auto& pin : pins) add(pin.second);
    }
    for (auto& group : groups) {
        if (view.search.empty() && !view.category.empty() && view.category != group.first) continue;
        header(view.category.empty() || !view.search.empty() ? group.first : L"全部应用   /   " + group.first);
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
    return !tile.header && tile.app < catalog.apps.size() ? &catalog.apps[tile.app] : nullptr;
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
        if (spot.target.command == Command::LaunchApp && !view.start[i].header) visit(view.start[i].app);
        if (spot.target.command != Command::OpenCategory || !view.start[i].header) continue;
        auto end = i + 1;
        while (end < view.start.size() && end < i + 8 && !view.start[end].header) ++end;
        if (end > i + 5) {
            for (auto j = i + 4; j < end; ++j) visit(view.start[j].app);
        }
    }
}
}
StartPage::Request StartPage::MissingIcons(PanelView& view) {
    Request request;
    if (fetching) return request;
    VisibleStartApps(view, [&](std::size_t index) {
        if (index < catalog.apps.size() && request.size() < 12 && cache_.try_emplace(index, nullptr).second)
            request.emplace_back(index, catalog.apps[index].id);
    });
    fetching = !request.empty();
    return request;
}

void StartPage::Supply(PanelView& view, Icons icons) {
    fetching = false;
    for (auto& entry : icons) cache_[entry.first] = std::move(entry.second);
    for (auto& tile : view.start) {
        if (tile.header) continue;
        if (const auto it = cache_.find(tile.app); it != cache_.end()) tile.image = it->second;
    }
    // A fast scroll through a large catalog must not retain every 96px bitmap.
    if (cache_.size() > 108) {
        std::unordered_set<std::size_t> visible;
        VisibleStartApps(view, [&](std::size_t i) { visible.insert(i); });
        for (auto it = cache_.begin(); it != cache_.end() && cache_.size() > 84; )
            if (!visible.count(it->first)) it = cache_.erase(it);
            else ++it;
        for (auto& tile : view.start) if (!cache_.count(tile.app)) tile.image.reset();
    }
}
} // namespace lume::platform::windows::control_center
