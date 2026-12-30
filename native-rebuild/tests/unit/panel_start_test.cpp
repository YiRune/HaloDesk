#include "platform/windows/control_center/start_page.h"
#include "platform/windows/control_center/panel_start_identity.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
using lume::platform::windows::WidgetBitmap;
using lume::platform::windows::control_center::Command;
using lume::platform::windows::control_center::Page;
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

void TestShortcutIdentity() {
    using namespace lume::platform::windows::control_center::start_identity;
    const Identity registered{L"Vendor.Tool", {}, LR"(C:\Apps\Tool.exe)", {}, true};
    Identity link{L"vendor.tool", LR"(C:\Links\Shortcut.lnk)", {}, {}};
    Check(Matches(link, L"app", registered), "virtual link matches its registered app without an EXE path");
    link.modelId.clear();
    Check(!Matches(link, L"app", registered), "no path and no model cannot identify an application");
    link.target = LR"(c:\apps\tool.exe)";
    Check(Matches(link, L"app", registered), "unambiguous local target and arguments are sufficient");
    link.modelId = L"Other.Model";
    Check(!Matches(link, L"app", registered), "mismatched model cannot reuse a shared executable");
    link.modelId = L"Vendor.Tool";
    link.arguments = L"--profile=other";
    Check(!Matches(link, L"app", registered), "profile arguments remain distinct");
    link.target.clear();
    Check(!Matches(link, L"app", registered), "virtual links also preserve argument identity");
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
        {L"id.native1", L"Native One", L"Tools", {}, {}, 1},
        {L"id.native0", L"Native Zero", L"Tools", {}, {}, 0},
        {L"id.localA", L"Local A", L"Dev", {}, {}, -1},
        {L"id.localB", L"Local B", L"Dev", {}, {}, -1},
        {L"id.other", L"Other", L"Dev", {}, {}, -1},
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
        {L"pkg.terminal.stable", L"Terminal", L"Tools", {}, {}, 0},
        {L"pkg.terminal.preview", L"Terminal", L"Tools", {}, {}, -1},
        {L"pkg.editor", L"Editor", L"Tools", {}, {}, 1},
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
        {L"app.item10", L"Item 10", L"B组", {}, {}, -1},
        {L"app.item2", L"Item 2", L"B组", {}, {}, -1},
        {L"app.item1", L"Item 1", L"B组", {}, {}, -1},
        {L"app.calc", L"计算器", L"系统工具", {}, {}, 0},
        {L"app.note", L"Note Pad", L"A组", {}, {}, -1},
        {L"app.code", L"VS Code", L"开发工具", {}, {}, -1},
        {L"app.git", L"Git Bash", L"开发工具", {}, {}, -1},
    };
    PanelAnchor anchor;
    PanelView view;

    // Category overview: no legacy prefix, exact category name, <3 categories merge into 其他应用.
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"B组") ==
              std::vector<std::wstring>{L"app.item1", L"app.item2", L"app.item10"},
          "group sorting orders Item 1, Item 2 before Item 10 using natural digit order");
    bool sawLegacyPrefix = false;
    bool sawExactGroup = false;
    bool sawSmallStandalone = false;
    bool sawOther = false;
    for (const auto& tile : view.start) {
        if (!tile.header) continue;
        if (tile.name.rfind(L"全部应用   /   ", 0) == 0) sawLegacyPrefix = true;
        if (tile.name == L"B组") sawExactGroup = true;
        if (tile.name == L"A组" || tile.name == L"开发工具" || tile.name == L"系统工具") sawSmallStandalone = true;
        if (tile.name == L"其他应用") sawOther = true;
    }
    Check(!sawLegacyPrefix && sawExactGroup,
          "first category header uses category name directly without legacy all-apps prefix");
    Check(!sawSmallStandalone && sawOther &&
              SectionIds(view, page, L"其他应用").size() == 4,
          "categories with fewer than 3 apps merge into 其他应用");

    // Opening a folder keeps the same immutable slots and the underlying overview.
    view.page = Page::Start;
    const auto categoryHeader = std::find_if(view.start.begin(), view.start.end(), [](const auto& tile) {
        return tile.header && tile.name == L"B组";
    });
    const auto header = static_cast<std::uint32_t>(categoryHeader - view.start.begin());
    Check(!page.OpenCategory(view, 0) && !page.OpenCategory(view, header),
          "pinned and off-screen headers cannot be activated");
    view.spots.push_back({{Command::CategoryTitle, header}, {}});
    const auto before = view.start.size();
    view.scroll = 83.f;
    Check(page.OpenCategory(view, header) && view.category == L"B组" && !page.OpenCategory(view, header) &&
          view.start.size() == before && view.scroll == 83.f, "title opens a single overlay without reprojecting");
    page.Project(anchor, view);
    Check(view.category == L"B组" && PinnedIds(view, page) == std::vector<std::wstring>{L"app.calc"} &&
          SectionIds(view, page, L"B组") == std::vector<std::wstring>{L"app.item1", L"app.item2", L"app.item10"} &&
          SectionIds(view, page, L"其他应用").size() == 4, "refresh keeps the overview behind the selected group");
    view.category = L"其他应用";
    page.Project(anchor, view);
    Check(view.category == L"其他应用" && view.start.size() == before,
          "merged groups share the same folder projection");

    // Search takes priority over view.category and matches original raw app.group.
    view.category = L"B组";
    view.search = L"开发";
    page.Project(anchor, view);
    Check(view.category.empty() && SectionIds(view, page, L"应用") ==
              std::vector<std::wstring>{L"app.git", L"app.code"} &&
              PinnedIds(view, page).empty(),
          "search overrides category and matches original merged group name");

    // Chinese name search.
    view.category.clear();
    view.search = L"计算";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"应用") == std::vector<std::wstring>{L"app.calc"} &&
              PinnedIds(view, page).empty(),
          "Chinese query matches app name under search results without pinned section");

    // English case-insensitive and full-width search.
    view.search = L"ｎｏｔｅ";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"应用") == std::vector<std::wstring>{L"app.note"},
          "full-width case-insensitive query matches English app name");

    // Unmatched search.
    view.search = L"nonexistent-xyz";
    page.Project(anchor, view);
    Check(view.start.empty(), "unmatched search projects no tiles");

    // Return to overview by clearing search and category.
    view.search.clear();
    view.category.clear();
    page.Project(anchor, view);
    Check(!PinnedIds(view, page).empty() &&
              SectionIds(view, page, L"B组").size() == 3 &&
              SectionIds(view, page, L"其他应用").size() == 4,
          "clearing category and search restores overview with pinned and grouped sections");
}

void TestAppMenuIdentity() {
    StartPage page;
    page.catalog.apps = {{L"one", L"同名", L"工具", {}, {}, -1}, {L"two", L"同名", L"工具", {}, {}, -1}};
    PanelAnchor anchor;
    int saves = 0;
    anchor.savePins = [&](const auto&, const auto&) { ++saves; return true; };
    PanelView view;
    view.page = Page::Start;
    page.Project(anchor, view);
    const auto one = static_cast<std::uint32_t>(FindTile(view, page, L"one", false));
    const auto two = static_cast<std::uint32_t>(FindTile(view, page, L"two", false));
    Check(!page.OpenAppMenu(view, one), "a covered or invisible app cannot open a menu");
    view.spots = {{{Command::LaunchApp, one}, {}}, {{Command::LaunchApp, two}, {}}};
    Check(page.OpenAppMenu(view, one) && !page.OpenAppMenu(view, two) && page.MatchesAppMenu(view, one) &&
          !page.MatchesAppMenu(view, two) && saves == 0, "right click only opens a menu bound to one app");
    view.start[one].pinned = true;
    Check(!page.MatchesAppMenu(view, one), "a changed pin state invalidates the offered action");
    view.start[one].pinned = false;
    std::swap(view.start[one], view.start[two]);
    Check(!page.MatchesAppMenu(view, one), "slot reuse with an identical caption cannot redirect a menu choice");
    page.Project(anchor, view);
    Check(!view.HasPopup() && view.spots.empty() && !page.MatchesAppMenu(view, one) && saves == 0 && anchor.pins.empty(),
          "refresh cancels stale menu actions without pinning");
    view.menu.owner = {Command::SessionMenu};
    page.Project(anchor, view);
    Check(view.menu.Open() && !page.MatchesAppMenu(view, one), "catalog completion preserves the power submenu");
}

void TestAppMenuFlags() {
    using namespace lume::platform::windows::control_center::AppMenuFlags;
    StartPage page;
    page.catalog.synced = true;

    StartApp win32;
    win32.id = L"app.win32";
    win32.name = L"Win32 App";
    win32.group = L"Tools";
    win32.filePath = LR"(C:\Apps\Tool.lnk)";
    win32.shellPath = win32.filePath;
    win32.pin = -1;
    win32.canRunAsAdmin = true;
    win32.canOpenLocation = true;

    StartApp packaged;
    packaged.id = L"Vendor.Packaged_abc!App";
    packaged.name = L"Packaged App";
    packaged.group = L"Tools";
    packaged.shellPath = L"shell:AppsFolder\\" + packaged.id;
    packaged.pin = -1;
    packaged.canRunAsAdmin = false;
    packaged.canOpenLocation = false;

    page.catalog.apps = {win32, packaged};

    bool dockPinned = false;
    PanelAnchor anchor;
    anchor.isDockPinned = [&](const std::wstring& path) {
        return dockPinned && (path == win32.filePath || path == packaged.shellPath);
    };
    anchor.setDockPin = [](const std::wstring&, bool) { return true; };
    anchor.showShellMenu = [](HWND, POINT, const std::wstring&) { return true; };

    PanelView view;
    view.page = Page::Start;
    page.Project(anchor, view);

    const auto win32Slot = static_cast<std::uint32_t>(FindTile(view, page, win32.id, false));
    const auto pkgSlot = static_cast<std::uint32_t>(FindTile(view, page, packaged.id, false));
    Check(win32Slot != static_cast<std::uint32_t>(-1) && pkgSlot != static_cast<std::uint32_t>(-1),
          "both win32 and packaged apps exist in projection");

    const unsigned expectedWin32 = RunAsAdmin | DockPin | OpenLocation | Uninstall | MoreOptions;
    const unsigned expectedPackaged = DockPin | Uninstall | MoreOptions;
    Check(view.start[win32Slot].menuFlags == expectedWin32,
          "Project sets all Win32 menuFlags when unpinned on Dock");
    Check(view.start[pkgSlot].menuFlags == expectedPackaged,
          "AppsFolder applications can be pinned without exposing file-only actions");

    // OpenAppMenu refreshes menuFlags dynamically from anchor without re-projecting.
    dockPinned = true;
    view.spots = {{{Command::LaunchApp, win32Slot}, {}}, {{Command::LaunchApp, pkgSlot}, {}}};
    Check(page.OpenAppMenu(view, win32Slot, &anchor) &&
              view.start[win32Slot].menuFlags == (expectedWin32 | DockPinned),
          "OpenAppMenu refreshes DockPinned flag for Win32 app");
    view.menu = {};
    Check(page.OpenAppMenu(view, pkgSlot, &anchor) &&
              view.start[pkgSlot].menuFlags == (expectedPackaged | DockPinned),
          "packaged app unpins by its Shell identity");

    // Without Dock pin and shell menu callbacks, those actions are omitted.
    view.menu = {};
    anchor.setDockPin = nullptr;
    anchor.showShellMenu = nullptr;
    Check(page.OpenAppMenu(view, win32Slot, &anchor) &&
              view.start[win32Slot].menuFlags == (RunAsAdmin | OpenLocation | Uninstall),
          "OpenAppMenu omits DockPin and MoreOptions when callbacks are absent");
    view.menu = {};
    Check(page.OpenAppMenu(view, pkgSlot, &anchor) &&
              view.start[pkgSlot].menuFlags == Uninstall,
          "OpenAppMenu keeps only Uninstall for packaged app without showShellMenu");

    // Re-project with showShellMenu restored and setDockPin still absent.
    view.menu = {};
    anchor.showShellMenu = [](HWND, POINT, const std::wstring&) { return true; };
    page.Project(anchor, view);
    Check(view.start[pkgSlot].menuFlags == (Uninstall | MoreOptions) &&
              (view.start[win32Slot].menuFlags & (DockPin | DockPinned)) == 0 &&
              (view.start[win32Slot].menuFlags & MoreOptions) != 0,
          "Project reflects current setDockPin and showShellMenu callbacks");
}

void TestLocalFileSearch() {
    using namespace lume::platform::windows::control_center;
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / (L"start-search-" + std::to_wstring(GetCurrentProcessId()));
    const auto deep = root / L"one" / L"two" / L"three";
    const auto report = deep / L"年报 Draft_01.txt";
    if (!fs::create_directory(root)) { Check(false, "unique search fixture"); return; }
    fs::create_directories(deep);
    std::ofstream(report) << "test";
    std::ofstream(root / L"年报 Draft_01.tmp") << "test";
    auto files = SearchStartFolders(L"draft_01 年报", {root.wstring(), deep.wstring()});
    Check(files.size() == 1 && files.front().path == report.wstring(), "nested, multi-word, deduplicated file search");
    auto direct = SearchStartFiles(L"\"" + report.wstring() + L"\"", FileSource::Folders);
    Check(direct.size() == 1 && direct.front().name == report.filename().wstring(), "pasted absolute path");
    MergeStartFiles(files, std::move(direct));
    Check(files.size() == 1, "same file from multiple sources appears once");
    FileSearchCancel cancelled;
    cancelled.Cancel();
    Check(SearchStartFolders(L"年报", {root.wstring()}, cancelled).empty(), "cancel stale queries");
    StartPage page;
    page.files = std::move(files);
    page.filesQuery = L"年报";
    for (int i = 0; i < 50; ++i)
        page.catalog.apps.push_back({std::to_wstring(i), L"年报应用", L"工具"});
    PanelView view;
    view.page = Page::Start;
    view.search = page.filesQuery;
    page.Project({}, view);
    Check(page.ResolveFile(view, 8) && view.start.size() == 54, "files stay visible without dropping other apps");
    fs::remove_all(root);
}

void TestEnhancedSearchAndFileResults() {
    using namespace lume::platform::windows::control_center::AppMenuFlags;
    StartPage page;
    page.catalog.apps = {
        {L"app.vscode", L"Visual Studio Code", L"开发工具", LR"(C:\Apps\Code.exe)", LR"(C:\Apps\Code.exe)", -1, true, true},
        {L"app.wechat", L"微信", L"社交与通讯", LR"(C:\Apps\WeChat.exe)", LR"(C:\Apps\WeChat.exe)", -1, true, true},
        {L"app.calc", L"计算器", L"系统工具", {}, L"shell:AppsFolder\\app.calc", -1, false, false},
        {L"app.mycode", L"My Code Helper", L"工具", {}, L"shell:AppsFolder\\app.mycode", -1, false, false},
        {L"app.codeprefix", L"Code Runner", L"工具", {}, L"shell:AppsFolder\\app.codeprefix", -1, false, false},
    };
    PanelAnchor anchor;
    anchor.showShellMenu = [](HWND, POINT, const std::wstring&) { return true; };
    PanelView view;
    view.page = Page::Start;

    view.search = L"vs code";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"应用") == std::vector<std::wstring>{L"app.vscode"},
          "multi-word query matches Visual Studio Code");

    view.search = L"vsc";
    page.Project(anchor, view);
    Check(!SectionIds(view, page, L"应用").empty() && SectionIds(view, page, L"应用").front() == L"app.vscode",
          "acronym query matches Visual Studio Code");

    view.search = L"wechat";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"应用") == std::vector<std::wstring>{L"app.wechat"},
          "executable stem query matches localized app name");

    view.search = L"wx";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"应用") == std::vector<std::wstring>{L"app.wechat"},
          "Chinese Pinyin initials match WeChat");

    view.search = L"jsq";
    page.Project(anchor, view);
    Check(SectionIds(view, page, L"应用") == std::vector<std::wstring>{L"app.calc"},
          "Chinese Pinyin initials match Calculator");

    view.search = L"code";
    page.Project(anchor, view);
    const auto ranked = SectionIds(view, page, L"应用");
    const auto pos = [&](const std::wstring& id) {
        const auto it = std::find(ranked.begin(), ranked.end(), id);
        return it == ranked.end() ? ranked.size() : static_cast<std::size_t>(it - ranked.begin());
    };
    Check(ranked.size() == 3 && pos(L"app.vscode") < pos(L"app.mycode") &&
              pos(L"app.codeprefix") < pos(L"app.mycode"),
          "exact exe stem and name prefix rank ahead of mid-string match");

    // File search section projects under L"文件" with IsFile flags and file context menu support.
    page.files = {{L"start:file-search:C:\\Docs\\notes.txt", L"notes.txt", LR"(C:\Docs\notes.txt)"}};
    page.filesQuery = L"notes";
    view.search = L"notes";
    page.Project(anchor, view);
    std::uint32_t fileSlot = static_cast<std::uint32_t>(-1);
    for (std::size_t i = 0; i < view.start.size(); ++i) {
        if (!view.start[i].header && view.start[i].isFile) {
            fileSlot = static_cast<std::uint32_t>(i);
            break;
        }
    }
    Check(fileSlot != static_cast<std::uint32_t>(-1) && page.Resolve(view, fileSlot) == nullptr &&
              page.ResolveFile(view, fileSlot) != nullptr &&
              page.ResolveFile(view, fileSlot)->path == LR"(C:\Docs\notes.txt)" &&
              view.start[fileSlot].menuFlags == (IsFile | OpenLocation | MoreOptions),
          "file search results project with IsFile flags and ResolveFile");
    view.spots = {{{Command::LaunchApp, fileSlot}, {}}};
    Check(page.OpenAppMenu(view, fileSlot, &anchor) && page.MatchesAppMenu(view, fileSlot),
          "file search tile supports OpenAppMenu and MatchesAppMenu");
}

void TestCategoryPreviewIconsAndEviction() {
    StartPage page;
    // SmallGroup has 4 items, with its fourth app in the preview.
    // BigGroup has 8 items (0..7); OpenCategory should request preview indices 3..6 only.
    for (int i = 0; i < 4; ++i) {
        page.catalog.apps.push_back({L"small." + std::to_wstring(i), L"Small " + std::to_wstring(i), L"SmallGroup", {}, {}, -1});
    }
    for (int i = 0; i < 8; ++i) {
        page.catalog.apps.push_back({L"big." + std::to_wstring(i), L"Big " + std::to_wstring(i), L"BigGroup", {}, {}, -1});
    }

    PanelAnchor anchor;
    PanelView view;
    page.Project(anchor, view);

    auto findHeader = [&](const std::wstring& name) -> std::size_t {
        for (std::size_t i = 0; i < view.start.size(); ++i) {
            if (view.start[i].header && view.start[i].name == name) return i;
        }
        return static_cast<std::size_t>(-1);
    };
    const std::size_t smallHeader = findHeader(L"SmallGroup");
    const std::size_t bigHeader = findHeader(L"BigGroup");
    Check(smallHeader != static_cast<std::size_t>(-1) && bigHeader != static_cast<std::size_t>(-1),
          "both category headers exist in overview");

    view.spots.clear();
    view.spots.push_back({{Command::OpenCategory, static_cast<std::uint32_t>(smallHeader)}, {}});
    const auto smallBatch = page.MissingIcons(view);
    Check(smallBatch.size() == 1 && smallBatch.front().second == L"small.3",
          "the fourth app is loaded as a preview even in a four-item group");
    page.Supply(view, {});

    // BigGroup (>4 items): OpenCategory requests positions 3..6 only, deduplicated with duplicate spots & LaunchApp.
    const std::size_t bigSlot3 = FindTile(view, page, L"big.3", false);
    view.spots.clear();
    view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(bigSlot3)}, {}});
    view.spots.push_back({{Command::OpenCategory, static_cast<std::uint32_t>(bigHeader)}, {}});
    view.spots.push_back({{Command::OpenCategory, static_cast<std::uint32_t>(bigHeader)}, {}});

    const auto batch = page.MissingIcons(view);
    std::vector<std::wstring> requested;
    for (const auto& item : batch) requested.push_back(item.second);
    Check(requested.size() == 4 &&
              std::count(requested.begin(), requested.end(), L"big.3") == 1 &&
              std::count(requested.begin(), requested.end(), L"big.4") == 1 &&
              std::count(requested.begin(), requested.end(), L"big.5") == 1 &&
              std::count(requested.begin(), requested.end(), L"big.6") == 1,
          "OpenCategory requests deduplicated preview indices 3..6 only for groups with >4 items");

    StartPage::Icons delivered;
    for (const auto& item : batch) delivered.emplace_back(item.first, MakeBitmap(0xff336699u));
    page.Supply(view, std::move(delivered));

    // Eviction protection: grow cache past 108 entries while only BigGroup's OpenCategory header is in spots.
    for (int i = 0; i < 120; ++i) {
        page.catalog.apps.push_back({L"pad." + std::to_wstring(i), L"Pad " + std::to_wstring(i), L"PadGroup", {}, {}, -1});
    }
    page.Project(anchor, view);
    const std::size_t bigHeaderAfter = findHeader(L"BigGroup");
    Check(bigHeaderAfter != static_cast<std::size_t>(-1), "BigGroup header present after catalog expansion");
    std::vector<std::size_t> padSlots;
    for (int i = 0; i < 120; ++i) {
        padSlots.push_back(FindTile(view, page, L"pad." + std::to_wstring(i), false));
    }
    for (int round = 0; round < 9; ++round) {
        view.spots.clear();
        view.spots.push_back({{Command::OpenCategory, static_cast<std::uint32_t>(bigHeaderAfter)}, {}});
        for (int j = 0; j < 108; ++j) {
            view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(padSlots[static_cast<std::size_t>(j)])}, {}});
        }
        auto req = page.MissingIcons(view);
        if (req.empty()) break;
        StartPage::Icons next;
        for (const auto& item : req) next.emplace_back(item.first, MakeBitmap(0xff000001u));
        page.Supply(view, std::move(next));
    }
    // The parent grid is still painted, but only the folder owns input and visible spots.
    view.spots.clear();
    view.spots.push_back({{Command::OpenCategory, static_cast<std::uint32_t>(bigHeaderAfter)}, {}});
    view.page = Page::Start;
    const auto padHeader = static_cast<std::uint32_t>(findHeader(L"PadGroup"));
    view.spots.push_back({{Command::OpenCategory, padHeader}, {}});
    Check(page.OpenCategory(view, padHeader), "preview opens the scrolling group");
    view.spots.clear();
    view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(padSlots[119])}, {}});
    auto triggerReq = page.MissingIcons(view);
    Check(triggerReq.size() == 1, "one uncached pad app triggers eviction wave");
    StartPage::Icons triggerIcons;
    for (const auto& item : triggerReq) triggerIcons.emplace_back(item.first, MakeBitmap(0xff000002u));
    page.Supply(view, std::move(triggerIcons));
    std::size_t padPopulated = 0;
    for (const auto slot : padSlots) {
        if (view.start[slot].image) ++padPopulated;
    }
    bool allBigPreviewsKept = true;
    for (int i = 3; i <= 6; ++i) {
        const std::size_t slot = FindTile(view, page, L"big." + std::to_wstring(i), false);
        if (slot == static_cast<std::size_t>(-1) || !view.start[slot].image) allBigPreviewsKept = false;
    }
    Check(allBigPreviewsKept && padPopulated + 4 <= 84,
          "Supply eviction drops non-visible entries to <=84 while protecting OpenCategory previews 3..6");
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

void TestStartCatalogEqualityAndLruHydration() {
    using lume::platform::windows::control_center::CachedStartApps;
    using lume::platform::windows::control_center::CachedStartIcon;
    using lume::platform::windows::control_center::kStartIconCacheLimit;
    using lume::platform::windows::control_center::SameStartCatalog;
    using lume::platform::windows::control_center::SharedStartIconCache;
    using lume::platform::windows::control_center::StartIconCache;

    // 1. SameStartCatalog checks synced and every StartApp field.
    StartCatalog a;
    a.synced = true;
    a.apps.push_back({L"app.a", L"Alpha", L"Tools", LR"(C:\A.exe)", LR"(C:\A.exe)", 0, true, true});
    a.apps.push_back({L"app.b", L"Beta", L"Tools", {}, LR"(shell:AppsFolder\app.b)", -1, false, false});
    StartCatalog b = a;
    Check(SameStartCatalog(a, b), "SameStartCatalog returns true for identical catalogs");
    b.synced = false;
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects synced change");
    b = a; b.apps[0].id = L"app.a2";
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects id change");
    b = a; b.apps[0].name = L"Alpha 2";
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects name change");
    b = a; b.apps[0].group = L"Other";
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects group change");
    b = a; b.apps[0].pin = 1;
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects pin change");
    b = a; b.apps[0].filePath = LR"(C:\A2.exe)";
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects filePath change");
    b = a; b.apps[0].shellPath = LR"(C:\A2.exe)";
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects shellPath change");
    b = a; b.apps[0].canRunAsAdmin = false;
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects canRunAsAdmin change");
    b = a; b.apps[0].canOpenLocation = false;
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects canOpenLocation change");
    b = a; b.apps.pop_back();
    Check(!SameStartCatalog(a, b), "SameStartCatalog detects size change");

    // 2. Bounded LRU icon cache stays within 96 items and evicts least-recently-used.
    StartIconCache lru;
    Check(lru.Capacity() == 96 && kStartIconCacheLimit == 96, "StartIconCache defaults to 96 entries");
    std::vector<std::shared_ptr<WidgetBitmap>> bitmaps;
    bitmaps.reserve(100);
    for (int i = 0; i < 96; ++i) {
        auto bmp = MakeBitmap(0xff000000u + static_cast<std::uint32_t>(i));
        bitmaps.push_back(bmp);
        lru.Put(L"lru." + std::to_wstring(i), bmp);
    }
    Check(lru.Size() == 96, "LRU holds exactly 96 entries at capacity");
    // Touch lru.0 so lru.1 becomes least-recently-used.
    Check(lru.Get(L"lru.0") == bitmaps[0], "LRU Get hits and promotes lru.0");
    auto extra = MakeBitmap(0xffabcdefu);
    lru.Put(L"lru.96", extra);
    Check(lru.Size() == 96, "LRU stays capped at 96 after overflow Put");
    Check(lru.Get(L"lru.0") == bitmaps[0], "LRU retains recently used lru.0");
    Check(!lru.Get(L"lru.1"), "LRU evicts least-recently-used lru.1");
    Check(lru.Get(L"lru.96") == extra, "LRU retains newly inserted lru.96");
    // Prune drops uninstalled app IDs while keeping live ones.
    std::vector<StartApp> liveApps;
    liveApps.push_back({L"lru.0", L"App 0", L"Tools", {}, {}, -1});
    liveApps.push_back({L"lru.96", L"App 96", L"Tools", {}, {}, -1});
    lru.Prune(liveApps);
    Check(lru.Size() == 2 && lru.Get(L"lru.0") == bitmaps[0] && lru.Get(L"lru.96") == extra,
          "LRU Prune removes uninstalled IDs and retains live apps");

    // 3. Cold CachedStartApps returns nullopt without Shell I/O.
    Check(!CachedStartApps().has_value(), "CachedStartApps is empty before first ReadStartApps");

    // 4. StartPage::Project hydrates cached icons immediately without queuing them in MissingIcons.
    auto& shared = SharedStartIconCache();
    shared.Clear();
    const auto warmBmp = MakeBitmap(0xff22aa44u);
    shared.Put(L"warm.0", warmBmp);
    Check(CachedStartIcon(L"warm.0") == warmBmp, "CachedStartIcon reads from shared LRU cache");

    StartPage page;
    page.catalog.synced = true;
    page.catalog.apps.push_back({L"warm.0", L"Warm App", L"Tools", {}, {}, 0});
    page.catalog.apps.push_back({L"cold.1", L"Cold App", L"Tools", {}, {}, -1});
    PanelAnchor anchor;
    PanelView view;
    view.page = Page::Start;
    page.Project(anchor, view);
    const std::size_t warmPinSlot = FindTile(view, page, L"warm.0", true);
    const std::size_t warmAllSlot = FindTile(view, page, L"warm.0", false);
    const std::size_t coldAllSlot = FindTile(view, page, L"cold.1", false);
    Check(warmPinSlot != static_cast<std::size_t>(-1) && view.start[warmPinSlot].image == warmBmp,
          "StartPage::Project hydrates cached icon on pinned tile immediately");
    Check(warmAllSlot != static_cast<std::size_t>(-1) && view.start[warmAllSlot].image == warmBmp,
          "StartPage::Project hydrates cached icon on all-apps tile immediately");
    Check(coldAllSlot != static_cast<std::size_t>(-1) && !view.start[coldAllSlot].image,
          "StartPage::Project leaves uncached icon empty for async load");
    view.spots.clear();
    view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(warmPinSlot)}, {}});
    view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(warmAllSlot)}, {}});
    view.spots.push_back({{Command::LaunchApp, static_cast<std::uint32_t>(coldAllSlot)}, {}});
    const auto missing = page.MissingIcons(view);
    Check(missing.size() == 1 && missing[0].second == L"cold.1",
          "MissingIcons skips hydrated cached icons and only queues uncached apps");

    // 5. ReplaceCatalog bumps generation, resets fetching, and re-hydrates by app ID across shifted indices.
    const auto genBefore = page.CatalogGeneration();
    StartCatalog shifted;
    shifted.synced = true;
    shifted.apps.push_back({L"new.0", L"New App", L"Tools", {}, {}, -1});
    shifted.apps.push_back({L"warm.0", L"Warm App", L"Tools", {}, {}, 0});
    page.ReplaceCatalog(std::move(shifted));
    Check(page.CatalogGeneration() == genBefore + 1 && !page.fetching,
          "ReplaceCatalog increments generation and clears fetching");
    page.Project(anchor, view);
    const std::size_t shiftedWarmSlot = FindTile(view, page, L"warm.0", false);
    const std::size_t shiftedNewSlot = FindTile(view, page, L"new.0", false);
    Check(shiftedWarmSlot != static_cast<std::size_t>(-1) && view.start[shiftedWarmSlot].image == warmBmp,
          "ReplaceCatalog re-hydrates warm app icon by ID after index shift");
    Check(shiftedNewSlot != static_cast<std::size_t>(-1) && !view.start[shiftedNewSlot].image,
          "ReplaceCatalog does not reuse stale index icon for newly inserted app");
    shared.Clear();
}
}  // namespace

int main() {
    PanelView ime;
    ime.page = Page::Start;
    Check(StartPage::CommitText(ime, L"中文") && ime.search == L"中文", "commit an entire IME result once");
    ime.search.assign(127, L'a');
    Check(!StartPage::CommitText(ime, L"𠮷") && ime.search.size() == 127, "UTF-16 capacity boundary");
    PanelAnchor anchor;
    anchor.capsule = {-800, 980, -760, 1020};
    anchor.bar = {-1400, 975, -300, 1030};
    const RECT screen{-1920, 0, 0, 1080};
    Check(StartPage::Available(anchor, screen).bottom == 975, "Start clears the Dock on a negative-origin display");
    anchor.edge = lume::dock::Edge::Top;
    anchor.capsule = {-800, 15, -760, 65};
    anchor.bar = {-1400, 12, -300, 60};
    Check(StartPage::Available(anchor, screen).top == 65, "top Dock opens inward past magnified icon");
    TestShortcutIdentity();
    TestEmptyAndOrder();
    TestUnpinRestoreAndSameNameIdentity();
    TestGroupingAndBilingualSearch();
    TestAppMenuIdentity();
    TestAppMenuFlags();
    TestEnhancedSearchAndFileResults();
    TestLocalFileSearch();
    TestCategoryPreviewIconsAndEviction();
    TestIconBatchDedupLimitAndEviction();
    TestStartCatalogEqualityAndLruHydration();
    if (failures) return 1;
    std::cout << "panel_start_test: passed\n";
    return 0;
}
