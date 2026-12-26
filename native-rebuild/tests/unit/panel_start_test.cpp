#include "platform/windows/control_center/start_page.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
using lume::platform::windows::WidgetBitmap;
using lume::platform::windows::control_center::Command;
using lume::platform::windows::control_center::PanelAnchor;
using lume::platform::windows::control_center::PanelView;
using lume::platform::windows::control_center::StartApp;
using lume::platform::windows::control_center::StartCatalog;
using lume::platform::windows::control_center::StartPage;

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

std::shared_ptr<WidgetBitmap> MakeBitmap(std::uint32_t color) {
    auto bmp = std::make_shared<WidgetBitmap>();
    bmp->width = 1;
    bmp->height = 1;
    bmp->pixels.push_back(color);
    return bmp;
}

std::size_t FindTile(const PanelView& view, const StartPage& page, const std::wstring& id,
                     bool wantPinnedSection) {
    bool inPinned = false;
    for (std::size_t i = 0; i < view.start.size(); ++i) {
        const auto& tile = view.start[i];
        if (tile.header) {
            inPinned = tile.name.rfind(L"已固定", 0) == 0;
            continue;
        }
        if (inPinned != wantPinnedSection) continue;
        const auto* app = page.Resolve(view, i);
        if (app && app->id == id) return i;
    }
    return static_cast<std::size_t>(-1);
}

std::vector<std::wstring> PinnedIds(const PanelView& view, const StartPage& page) {
    std::vector<std::wstring> ids;
    bool inPinned = false;
    for (std::size_t i = 0; i < view.start.size(); ++i) {
        const auto& tile = view.start[i];
        if (tile.header) {
            inPinned = tile.name.rfind(L"已固定", 0) == 0;
            continue;
        }
        if (!inPinned) break;
        const auto* app = page.Resolve(view, i);
        if (app) ids.push_back(app->id);
    }
    return ids;
}

std::vector<std::wstring> SectionIds(const PanelView& view, const StartPage& page,
                                     const std::wstring& headerNeedle) {
    std::vector<std::wstring> ids;
    bool inSection = false;
    for (std::size_t i = 0; i < view.start.size(); ++i) {
        const auto& tile = view.start[i];
        if (tile.header) {
            inSection = tile.name.find(headerNeedle) != std::wstring::npos;
            continue;
        }
        if (!inSection) continue;
        const auto* app = page.Resolve(view, i);
        if (app) ids.push_back(app->id);
    }
    return ids;
}

void TestEmptyAndOrder() {
    StartPage page;
    PanelAnchor anchor;
    PanelView view;

    page.catalog.synced = false;
    page.Project(anchor, view);
    Check(view.start.empty() && !view.synced, "empty catalog projects no tiles and keeps synced=false");

    page.catalog.synced = true;
    page.catalog.apps = {
        {L"id.native1", L"Native One", L"Tools", 1},
        {L"id.native0", L"Native Zero", L"Tools", 0},
        {L"id.localA", L"Local A", L"Dev", -1},
        {L"id.localB", L"Local B", L"Dev", -1},
        {L"id.other", L"Other", L"Dev", -1},
    };
    anchor.pins = {L"id.localB", L"id.localA"};
    page.Project(anchor, view);
    Check(view.synced, "synced flag propagates to PanelView");
    Check(!view.start.empty() && view.start[0].header && view.start[0].name == L"已固定",
          "non-empty pinned section uses plain header");
    Check(PinnedIds(view, page) ==
              std::vector<std::wstring>{L"id.native0", L"id.native1", L"id.localB", L"id.localA"},
          "native pins appear first in pin order followed by local pins in saved order");

    // Empty pin hint when all native pins are hidden and no local pins remain.
    anchor.pins.clear();
    anchor.hidden = {L"id.native0", L"id.native1"};
    page.Project(anchor, view);
    Check(!view.start.empty() && view.start[0].header &&
              view.start[0].name.find(L"右键应用可固定到这里") != std::wstring::npos &&
              PinnedIds(view, page).empty(),
          "empty pinned section shows right-click pin hint");
}

void TestUnpinRestoreAndSameNameIdentity() {
    StartPage page;
    page.catalog.synced = true;
    page.catalog.apps = {
        {L"pkg.terminal.stable", L"Terminal", L"Tools", 0},
        {L"pkg.terminal.preview", L"Terminal", L"Tools", -1},
        {L"pkg.editor", L"Editor", L"Tools", 1},
    };

    PanelAnchor anchor;
    bool allowSave = true;
    int saveCalls = 0;
    anchor.savePins = [&](const PanelAnchor::Pins& pins, const PanelAnchor::Pins& hidden) {
        ++saveCalls;
        if (!allowSave) return false;
        (void)pins;
        (void)hidden;
        return true;
    };

    PanelView view;
    page.Project(anchor, view);

    const std::size_t stableSlot = FindTile(view, page, L"pkg.terminal.stable", false);
    const std::size_t previewSlot = FindTile(view, page, L"pkg.terminal.preview", false);
    Check(stableSlot != static_cast<std::size_t>(-1) && previewSlot != static_cast<std::size_t>(-1) &&
              stableSlot != previewSlot,
          "same-name apps remain distinct slots");
    Check(page.Resolve(view, 0) == nullptr && page.Resolve(view, view.start.size()) == nullptr,
          "Resolve rejects headers and out-of-range slots");
    Check(!page.TogglePin(anchor, view, 0) && !page.TogglePin(anchor, view, view.start.size()),
          "TogglePin rejects headers and out-of-range slots");

    // Pin preview Terminal only; stable Terminal must remain untouched.
    Check(page.TogglePin(anchor, view, previewSlot), "pinning preview Terminal succeeds");
    Check(anchor.pins == std::vector<std::wstring>{L"pkg.terminal.preview"} && anchor.hidden.empty(),
          "pinning unpinned same-name app updates only its own id in pins");
    page.Project(anchor, view);
    Check(PinnedIds(view, page) ==
              std::vector<std::wstring>{L"pkg.terminal.stable", L"pkg.editor", L"pkg.terminal.preview"},
          "local pin appends after native pins while preserving identity");

    // Unpin native stable Terminal -> moves to hidden only.
    const std::size_t nativePinSlot = FindTile(view, page, L"pkg.terminal.stable", true);
    Check(nativePinSlot != static_cast<std::size_t>(-1) && page.TogglePin(anchor, view, nativePinSlot),
          "unpinning native Terminal succeeds");
    Check(anchor.hidden == std::vector<std::wstring>{L"pkg.terminal.stable"} &&
              anchor.pins == std::vector<std::wstring>{L"pkg.terminal.preview"},
          "unpinning native app records id in hidden without touching other same-name pin");
    page.Project(anchor, view);
    Check(PinnedIds(view, page) == std::vector<std::wstring>{L"pkg.editor", L"pkg.terminal.preview"},
          "hidden native app disappears from pinned section");

    // Restore native stable Terminal from all-apps -> removed from hidden, NOT added to local pins.
    const std::size_t hiddenSlot = FindTile(view, page, L"pkg.terminal.stable", false);
    Check(hiddenSlot != static_cast<std::size_t>(-1) && !view.start[hiddenSlot].pinned &&
              page.TogglePin(anchor, view, hiddenSlot),
          "restoring hidden native app succeeds");
    Check(anchor.hidden.empty() && anchor.pins == std::vector<std::wstring>{L"pkg.terminal.preview"},
          "restoring native app clears hidden without duplicating into local pins");
    page.Project(anchor, view);
    Check(PinnedIds(view, page) ==
              std::vector<std::wstring>{L"pkg.terminal.stable", L"pkg.editor", L"pkg.terminal.preview"},
          "restored native app returns to its original native slot");

    // Unpin local preview Terminal -> removed from pins, NOT added to hidden.
    const std::size_t localPinSlot = FindTile(view, page, L"pkg.terminal.preview", true);
    Check(localPinSlot != static_cast<std::size_t>(-1) && page.TogglePin(anchor, view, localPinSlot),
          "unpinning local preview Terminal succeeds");
    Check(anchor.pins.empty() && anchor.hidden.empty(),
          "unpinning local app leaves hidden empty");

    // Mutual exclusivity cleanup when pre-existing state had an id in both lists.
    page.Project(anchor, view);
    anchor.pins = {L"pkg.editor"};
    anchor.hidden = {L"pkg.editor"};
    const std::size_t editorAllSlot = FindTile(view, page, L"pkg.editor", false);
    Check(editorAllSlot != static_cast<std::size_t>(-1) && page.TogglePin(anchor, view, editorAllSlot),
          "toggling dirty overlapping pin state succeeds");
    Check(anchor.pins.empty() && anchor.hidden == std::vector<std::wstring>{L"pkg.editor"},
          "TogglePin removes target id from both lists so pins and hidden stay mutually exclusive");

    // Save failure preserves both lists untouched.
    const auto savedPins = anchor.pins;
    const auto savedHidden = anchor.hidden;
    allowSave = false;
    const int callsBefore = saveCalls;
    Check(!page.TogglePin(anchor, view, editorAllSlot) && saveCalls == callsBefore + 1 &&
              anchor.pins == savedPins && anchor.hidden == savedHidden,
          "savePins failure rolls back and preserves pins and hidden");

    // Missing savePins callback fails safely without mutating lists.
    anchor.savePins = nullptr;
    Check(!page.TogglePin(anchor, view, editorAllSlot) &&
              anchor.pins == savedPins && anchor.hidden == savedHidden,
          "missing savePins callback returns false without mutation");
}

void TestGroupingAndBilingualSearch() {
    StartPage page;
    page.catalog.apps = {
        {L"app.item10", L"Item 10", L"B组", -1},
        {L"app.item2", L"Item 2", L"B组", -1},
        {L"app.calc", L"计算器", L"系统工具", 0},
        {L"app.note", L"Note Pad", L"A组", -1},
        {L"app.code", L"VS Code", L"开发工具", -1},
    };
    PanelAnchor anchor;
    PanelView view;

    // Default grouping: first group header prefixed with 全部应用   /   , numeric sort inside group.
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"B组") == std::vector<std::wstring>{L"app.item2", L"app.item10"},
          "group sorting orders Item 2 before Item 10 using natural digit order");
    bool sawAllPrefix = false;
    for (const auto& tile : view.start) {
        if (tile.header && tile.name.rfind(L"全部应用   /   ", 0) == 0) sawAllPrefix = true;
    }
    Check(sawAllPrefix, "first group header carries the all-apps prefix");

    // Chinese name search.
    view.search = L"计算";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"搜索结果") == std::vector<std::wstring>{L"app.calc"} &&
              PinnedIds(view, page).empty(),
          "Chinese query matches app name under search results without pinned section");

    // Group name search.
    view.search = L"开发";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"搜索结果") == std::vector<std::wstring>{L"app.code"},
          "Chinese query matches group name");

    // English case-insensitive and full-width search.
    view.search = L"ｎｏｔｅ";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"搜索结果") == std::vector<std::wstring>{L"app.note"},
          "full-width case-insensitive query matches English app name");

    // Unmatched search.
    view.search = L"nonexistent-xyz";
    page.Project(anchor, view);
    Check(view.start.empty(), "unmatched search projects no tiles");
}

void TestIconBatchDedupLimitAndEviction() {
    StartPage page;
    page.catalog.apps.reserve(125);
    for (int i = 0; i < 125; ++i) {
        StartApp app;
        app.id = L"id." + std::to_wstring(i);
        app.name = (i < 2) ? L"SameName" : (L"App " + std::to_wstring(i));
        app.group = L"Apps";
        app.pin = (i == 0) ? 0 : -1;
        page.catalog.apps.push_back(std::move(app));
    }

    PanelAnchor anchor;
    PanelView view;
    page.Project(anchor, view);

    // Put non-LaunchApp, header, out-of-range, duplicate pinned+all app 0, and >12 distinct apps into spots.
    view.spots.clear();
    view.spots.push_back({{Command::StartPin, 0}, {}});
    view.spots.push_back({{Command::LaunchApp, 0}, {}});  // header
    view.spots.push_back({{Command::LaunchApp, 99999}, {}});  // out of range
    const std::size_t pinZero = FindTile(view, page, L"id.0", true);
    const std::size_t allZero = FindTile(view, page, L"id.0", false);
    const std::size_t allOne = FindTile(view, page, L"id.1", false);
    view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(pinZero)}, {}});
    view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(allZero)}, {}});
    for (std::size_t i = 0; i < 20; ++i) {
        const std::size_t slot = FindTile(view, page, L"id." + std::to_wstring(i), false);
        view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(slot)}, {}});
    }

    const auto batch1 = page.MissingIcons(view);
    Check(batch1.size() == 12 && page.fetching, "MissingIcons caps first batch at 12 and marks fetching");
    Check(std::count_if(batch1.begin(), batch1.end(),
                        [](const auto& req) { return req.second == L"id.0"; }) == 1,
          "MissingIcons deduplicates pinned and all-apps references to the same catalog index");
    Check(page.MissingIcons(view).empty(), "MissingIcons returns empty while a batch is in flight");

    // Supply bitmap only for catalog index 0 (id.0), leave id.1 (same name) null.
    StartPage::Icons delivered;
    const auto zeroBmp = MakeBitmap(0xff112233u);
    for (const auto& req : batch1) {
        delivered.emplace_back(req.first, req.first == 0 ? zeroBmp : MakeBitmap(0xff445566u + static_cast<std::uint32_t>(req.first)));
    }
    delivered[1].second.reset();  // ensure id.1 stays without bitmap
    page.Supply(view, std::move(delivered));
    Check(!page.fetching, "Supply clears fetching flag");
    Check(view.start[pinZero].image == zeroBmp && view.start[allZero].image == zeroBmp,
          "Supply populates both pinned and all-apps tiles sharing catalog index 0");
    Check(!view.start[allOne].image, "same-name app id.1 does not inherit id.0 icon");

    // Drain remaining apps to exercise cache eviction (>108 -> <=84) keeping visible spots.
    std::vector<std::size_t> allSlots;
    for (int i = 0; i < 125; ++i) {
        allSlots.push_back(FindTile(view, page, L"id." + std::to_wstring(i), false));
    }
    view.spots.clear();
    for (int i = 0; i < 125; ++i) {
        view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(allSlots[static_cast<std::size_t>(i)])}, {}});
    }
    for (int round = 0; round < 12; ++round) {
        auto req = page.MissingIcons(view);
        if (req.empty()) break;
        // Shrink visible spots on the final wave so eviction can drop non-visible cached icons.
        if (round >= 9) {
            view.spots.clear();
            view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(allSlots[0])}, {}});
        }
        StartPage::Icons next;
        for (const auto& item : req) next.emplace_back(item.first, MakeBitmap(0xff000001u));
        page.Supply(view, std::move(next));
    }
    std::size_t populated = 0;
    for (std::size_t i = 0; i < 125; ++i) {
        if (view.start[allSlots[i]].image) ++populated;
    }
    Check(populated <= 84 && view.start[allSlots[0]].image != nullptr,
          "Supply evicts non-visible icons past 108 entries while retaining visible spot");
}
}  // namespace

int main() {
    TestEmptyAndOrder();
    TestUnpinRestoreAndSameNameIdentity();
    TestGroupingAndBilingualSearch();
    TestIconBatchDedupLimitAndEviction();
    if (failures) return 1;
    std::cout << "panel_start_test: passed\n";
    return 0;
}
