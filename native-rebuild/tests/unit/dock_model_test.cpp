#include "core/dock/dock_model.h"
#include "core/dock/dock_launch.h"
#include "core/dock/launchpad_category_rules.h"
#include "core/ui/page_bridge.h"
#include "core/ui/smooth_motion.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iostream>

using namespace lume::dock;
namespace {
int failures = 0;
void Check(bool ok, const char* text) { if (!ok) { std::cerr << "FAIL: " << text << '\n'; ++failures; } }
std::string Lower(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}
const TextKey key = [](std::string_view text) { return Lower(text); };
}  // namespace
int main() {
    {
        Preferences p;
        const std::vector<Entry> entries{
            {"C:\\Apps\\Code.exe", "Visual Studio Code"}, {"c:\\apps\\CODE.exe", "Code"},
            {"C:\\Apps\\weixin.lnk", u8"微信"}, {"C:\\Apps\\unknown.exe", "Unrecognised"},
            {"C:\\Apps\\notes.txt", "notes.txt"}, {"", "Collection", false, true, "group"}
        };
        Check(SeedLaunchpadCategories(p, entries, key)==Change::Unchanged && !p.categoriesInitialized,
              "disabled categories do no work");
        p.categoriesEnabled=true;
        Check(SeedLaunchpadCategories(p, {}, key)==Change::Unchanged && !p.categoriesInitialized,
              "an empty desktop is not a completed first run");
        Check(SeedLaunchpadCategories(p, entries, key)==Change::Changed && p.categories.size()==4 &&
              p.categoriesInitialized && p.pinned.empty() && p.order.empty() && p.added.empty(),
              "first run groups only eligible catalog files without modifying pins or order");
        const auto* dev=FindCategory(p,"auto_dev");
        Check(dev && dev->paths==std::vector<std::string>{entries[0].path} &&
              FindCategory(p,"auto_chat") && FindCategory(p,"auto_other") && FindCategory(p,"auto_files"),
              "automatic groups deduplicate aliases and keep unknowns editable");
        Check(RenameCategory(p,"auto_dev","Custom")==Change::Changed &&
              SetCategoryItem(p,"auto_dev",entries[0].path,false,key)==Change::Changed &&
              SeedLaunchpadCategories(p,entries,key)==Change::Unchanged && FindCategory(p,"auto_dev")->paths.empty(),
              "user rename and removal cannot be undone by another open");
        while(!p.categories.empty()) {
            const auto id=p.categories.back().id;
            if(DeleteCategory(p,id)!=Change::Changed){Check(false,"auto groups are deletable");break;}
        }
        std::string saved;
        Preferences loaded;
        Check(SetCategoriesEnabled(p,false)==Change::Changed && Encode(p,saved) && Decode(saved,loaded,key) &&
              SetCategoriesEnabled(loaded,true)==Change::Changed && loaded.categoriesInitialized &&
              SeedLaunchpadCategories(loaded,entries,key)==Change::Unchanged && loaded.categories.empty(),
              "an intentionally empty catalog survives save, reopen and a toggle");
        Preferences manual;
        manual.categoriesEnabled=true;
        manual.categories={{"chosen","Chosen",{entries[0].path}}};
        Check(SeedLaunchpadCategories(manual,entries,key)==Change::Unchanged && manual.categories.size()==1,
              "pre-existing categories are never replaced during upgrade");
        Preferences crowded;
        crowded.categoriesEnabled=true;
        std::vector<Entry> many;
        for(std::size_t i=0;i<MaxCategoryPaths+1;++i)
            many.push_back({"C:\\Apps\\Doc"+std::to_string(i)+".txt", "Doc"});
        Check(SeedLaunchpadCategories(crowded,many,key)==Change::Changed && Valid(crowded,key) &&
              crowded.categories.size()==1 && crowded.categories[0].paths.size()==MaxCategoryPaths &&
              crowded.removed.empty(), "category cap never removes excess entries from All");

        Preferences large;
        large.categoriesEnabled=true;
        for(std::size_t i=0;i<250;++i)
            large.startPins.push_back(std::to_wstring(i)+std::wstring(2040,L'x'));
        std::string before;
        Check(Valid(large,key) && Encode(large,before) && before.size()<MaxPreferencesBytes,
              "large but valid pre-existing preferences fit before auto grouping");
        const auto oldPins=large.startPins;
        std::vector<Entry> longPaths{{"relative.lnk","Not a local application"}};
        for(std::size_t i=0;i<MaxCategoryPaths;++i)
            longPaths.push_back({"C:\\Apps\\"+std::string(145,'a')+std::to_string(i)+u8"资料.txt","Document"});
        Check(SeedLaunchpadCategories(large,longPaths,key)==Change::Changed && large.categoriesInitialized &&
              large.categories.size()==1 && !large.categories.front().paths.empty() &&
              large.categories.front().paths.size()<MaxCategoryPaths &&
              large.categories.front().paths.front()==longPaths[1].path && large.removed.empty(),
              "first grouping skips invalid entries and only spends the remaining JSON budget");
        Preferences reloaded;
        std::string reduced;
        Check(Encode(large,reduced) && reduced.size()<=MaxPreferencesBytes && Decode(reduced,reloaded,key) &&
              reloaded.startPins==oldPins && reloaded.categoriesEnabled && reloaded.categoriesInitialized &&
              SeedLaunchpadCategories(reloaded,longPaths,key)==Change::Unchanged,
              "budgeted categories survive a restart without touching existing pins or re-scanning");
    }
    {
        PendingDockLaunch request{"chat.lnk", "chat.exe", 100};
        Check(request.Repeat("chat.lnk", 160) && request.withdraw, "second pin click requests immediate withdrawal");
        Check(request.Repeat("chat.lnk", 180) && !request.withdraw, "third click leaves the app open");
        Check(request.Repeat("chat.lnk", 230) && request.withdraw, "fourth click withdraws without relaunch");
        Check(!request.Repeat("other.lnk", 275) && !request.Active(280), "another pin cancels the previous request");
        request = {"chat.lnk", "chat.exe", 100};
        Check(request.Repeat("chat.lnk", 3099) && !request.Repeat("chat.lnk", 3100) &&
              !request.withdraw, "rapid clicks cannot extend the launch deadline");
        request = {"chat.lnk", "chat.exe", 100};
        Check(!request.Arrived(160) && !request.Repeat("chat.lnk", 220) && !request.withdraw,
              "after arrival and Alt+Tab a click is a new activation");
        request = {"chat.lnk", "chat.exe", 100};
        Check(request.Repeat("chat.lnk", 130) && request.Arrived(140) && !request.Arrived(170),
              "only the first matching foreground task receives the pending minimize");
        request = {"chat.lnk", "chat.exe", 100};
        Check(request.Repeat("chat.lnk", 130) && !request.Arrived(3100), "a late window is never minimized");
    }
    {
        Preferences prefs, restored;
        std::string encoded;
        prefs.screen = 2;
        prefs.screenIdentity = "4361041199930947808";
        Check(Encode(prefs, encoded) && Decode(encoded, restored, key) && restored.screenIdentity == prefs.screenIdentity,
              "physical monitor identity round-trips without numeric conversion");
        const std::string prefix = R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"screen":2,"screenIdentity":)";
        for (const auto& bad : std::vector<std::string>{"42", R"("a\u0000b")", "\"" + std::string(1025, 'a') + "\""})
            Check(!Decode(prefix + bad + "}", restored, key), "invalid monitor identity rejected");
        prefs.screen = 0;
        Check(!Valid(prefs, key) && !Encode(prefs, encoded), "all screens cannot carry a single panel identity");
    }
    {
        const std::string legacy = R"({"version":1,"enabled":true,"frosted":false,
            "pinned":["C:\\Apps\\Pinned.exe"],"added":["C:\\Apps\\Added.exe"],
            "runningPreview":true,"iconScale":85,"launchpadScale":115,
            "animation":true,"animateRestore":false,"animateLaunch":true,"animateClose":false,
            "animationDuration":720})";
        Preferences prefs, reopened;
        Check(Decode(legacy, prefs, key) && prefs.enabled && prefs.runningPreview &&
              prefs.iconScale == 85 && prefs.launchpadScale == 115 &&
              prefs.pinned == std::vector<std::string>{"C:\\Apps\\Pinned.exe"} &&
              prefs.added == std::vector<std::string>{"C:\\Apps\\Added.exe"},
              "legacy Dock settings retain pinned apps, Launchpad additions and appearance");
        prefs.iconSpacing = 14;
        std::string rewritten;
        Check(Encode(prefs, rewritten) && Decode(rewritten, reopened, key) &&
              reopened.iconSpacing == 14 && reopened.enabled && reopened.runningPreview &&
              reopened.iconScale == 85 && reopened.launchpadScale == 115 &&
              reopened.pinned == prefs.pinned && reopened.added == prefs.added,
              "saving an unrelated preference preserves the migrated Dock settings");
        for (const auto* name : {"animation", "animateRestore", "animateLaunch", "animateClose", "animationDuration"})
            Check(rewritten.find(std::string("\"") + name + "\"") == std::string::npos,
                  "a normal save omits retired Dock keys");
        const std::string partial = R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"animation":false)";
        Check(Decode(partial + "}", prefs, key) &&
              !Decode(partial + R"(,"unknown":true})", prefs, key) &&
              !Decode(partial + R"(,"iconScale":141})", prefs, key),
              "legacy fields are optional and keep other validation strict");
    }
    Check(Preferences{}.reflectionTransparency == 50, "Dock reflection defaults to half opacity");
    Preferences defaultReflection, savedReflection;
    Check(Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[]})",
                 defaultReflection, key) && defaultReflection.reflectionTransparency == 50,
          "missing reflection transparency uses the new default");
    Check(Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"reflectionTransparency":18})",
                 savedReflection, key) && savedReflection.reflectionTransparency == 18,
          "explicitly saved reflection transparency remains unchanged");
    // Launchpad merge, de-duplication, ordering and "added" marking.
    const auto items = LaunchpadItems({"C:\\Users\\a\\Desktop\\Zed.lnk", "C:\\Users\\a\\Desktop\\notes.txt",
                                       "C:\\Users\\a\\Desktop\\Apps"},
                                      {"D:\\Tools\\calc.exe", "c:\\users\\a\\desktop\\NOTES.TXT"}, {}, key, key);
    Check(items.size() == 4, "duplicate added/desktop path appears once");
    Check(items[0].name == "Apps" && items[1].name == "calc.exe" && items[2].name == "notes.txt" && items[3].name == "Zed",
          "items are sorted by case-insensitive name; shortcuts drop .lnk");
    Check(items[2].added && items[1].added && !items[0].added, "user-added items are marked even when also on the desktop");

    // Removing from the launchpad: added items leave `added`, desktop items are
    // hidden (the file stays); adding the path again shows it once more.
    {
        const std::vector<std::string> desktop{"C:\\D\\a.txt", "C:\\D\\b.txt"};
        Preferences removal;
        removal.added = {"C:\\E\\tool.exe", "C:\\D\\b.txt"};
        removal.order = {"C:\\D\\a.txt", "C:\\D\\b.txt"};
        Check(RemoveFromLaunchpad(removal, "C:\\D\\a.txt", desktop, key) == Change::Changed &&
              removal.removed == std::vector<std::string>{"C:\\D\\a.txt"} &&
              removal.order == std::vector<std::string>{"C:\\D\\b.txt"}, "desktop item is hidden from the launchpad");
        Check(RemoveFromLaunchpad(removal, "C:\\E\\tool.exe", desktop, key) == Change::Changed &&
              removal.added == std::vector<std::string>{"C:\\D\\b.txt"} && removal.removed.size() == 1,
              "added-only item leaves the added list");
        Check(RemoveFromLaunchpad(removal, "C:\\D\\b.txt", desktop, key) == Change::Changed &&
              removal.added.empty() && removal.removed.size() == 2, "added desktop item is both unlisted and hidden");
        Check(RemoveFromLaunchpad(removal, "C:\\D\\b.txt", desktop, key) == Change::Unchanged, "removing twice is unchanged");
        Check(LaunchpadItems(desktop, removal.added, removal.order, key, key, {}, removal.removed).empty(),
              "removed desktop items are not listed");
        removal.launchpadMaximized = true;
        std::string encodedRemoval;
        Preferences decodedRemoval;
        Check(Valid(removal, key) && Encode(removal, encodedRemoval) && Decode(encodedRemoval, decodedRemoval, key) &&
              decodedRemoval.removed == removal.removed && decodedRemoval.launchpadMaximized,
              "removed paths and maximized launchpad round-trip");
        Check(Add(removal, {"C:\\D\\a.txt"}, key) == Change::Changed &&
              removal.removed == std::vector<std::string>{"C:\\D\\b.txt"} &&
              LaunchpadItems(desktop, removal.added, removal.order, key, key, {}, removal.removed).size() == 1,
              "adding a removed path shows it again");
    }

    // A saved arrangement comes first; unlisted items follow by name.
    const auto arranged = LaunchpadItems({"C:\\D\\b.txt", "C:\\D\\a.txt", "C:\\D\\c.txt"}, {},
                                         {"c:\\d\\C.TXT", "C:\\D\\gone.txt", "C:\\D\\b.txt"}, key, key);
    Check(arranged.size() == 3 && arranged[0].name == "c.txt" && arranged[1].name == "b.txt" && arranged[2].name == "a.txt",
          "arrangement order, stale entries ignored");
    const auto moved = Moved(arranged, 0, 2);
    Check(moved.size() == 3 && moved[0] == "C:\\D\\b.txt" && moved[2] == "C:\\D\\c.txt", "moved arrangement");
    // Search terms all must match.
    Check(Filter(items, "  ", key).size() == 4, "blank query keeps everything");
    Check(Filter(items, "ZE", key).size() == 1 && Filter(items, "ZE", key)[0].name == "Zed", "case-insensitive term");
    Check(Filter(items, "no txt", key).size() == 1 && Filter(items, "no exe", key).empty(), "every term must occur");

    // Launchpad collections hide their members from the flat grid, expose one
    // tile, and return the members when the collection is removed.
    Preferences folders;
    Check(CreateCollection(folders, "c1", "项目") == Change::Changed, "create launchpad collection");
    Check(AddToCollection(folders, "c1", {"C:\\D\\a.txt", "C:\\D\\b.txt"}, key) == Change::Changed,
          "add paths to launchpad collection");
    const auto collected = LaunchpadItems({"C:\\D\\a.txt", "C:\\D\\c.txt"}, folders.added, {}, key, key,
                                          folders.collections);
    Check(collected.size() == 2, "collection members are hidden from the flat grid");
    const auto tile = std::find_if(collected.begin(), collected.end(), [](const auto& item) { return item.collection; });
    Check(tile != collected.end() && tile->collectionId == "c1" && tile->name == "项目",
          "collection tile is exposed");
    Check(tile != collected.end() && tile->previewPaths == folders.collections[0].paths,
          "collection preview contains its members in saved order");
    Check(CollectionItems(folders.collections[0], key).size() == 2, "collection contents are readable");
    Check(RenameCollection(folders, "c1", "归档") == Change::Changed &&
          LaunchpadItems({}, {}, {}, key, key, folders.collections)[0].name == "归档", "rename collection");
    Check(ArrangeCollection(folders, "c1", {"C:\\D\\b.txt", "C:\\D\\a.txt"}, key) == Change::Changed &&
          CollectionItems(folders.collections[0], key)[0].path == "C:\\D\\b.txt", "collection arrangement");
    Check(LaunchpadItems({}, {}, {}, key, key, folders.collections)[0].previewPaths == folders.collections[0].paths,
          "collection preview follows member reorder");
    Check(RemoveFromCollection(folders, "c1", "C:\\D\\b.txt", key) == Change::Changed, "remove collection member");
    const auto ordered = LaunchpadItems({}, {}, {CollectionKey("c1")}, key, key, folders.collections);
    Check(!ordered.empty() && ordered.front().collection, "collection order key places the tile first");
    Preferences restoredPrefs;
    std::string folderText;
    Check(Encode(folders, folderText) && Decode(folderText, restoredPrefs, key) &&
          restoredPrefs.collections.size() == 1 && restoredPrefs.collections[0].title == "归档",
          "collection preferences round-trip");
    Check(LaunchpadItems({}, {}, {}, key, key, restoredPrefs.collections)[0].previewPaths == folders.collections[0].paths,
          "preview rebuilds from persisted members after removal and restart");
    const Collection preview{"preview", "Preview", {"C:\\D\\1.exe", "C:\\D\\2.exe", "C:\\D\\3.exe",
                                                   "C:\\D\\4.exe", "C:\\D\\5.exe"}};
    Check(LaunchpadItems({}, {}, {}, key, key, {preview})[0].previewPaths ==
          std::vector<std::string>(preview.paths.begin(), preview.paths.begin() + 4), "preview bounded to first four members");
    Check(LaunchpadItems({}, {}, {}, key, key, {{"empty", "Empty", {}}})[0].previewPaths.empty(),
          "empty collection has no member previews");
    Check(DeleteCollection(folders, "c1") == Change::Changed && folders.collections.empty(),
          "delete collection");
    const auto restored = LaunchpadItems({}, folders.added, {}, key, key, folders.collections);
    Check(restored.size() == 2, "deleted collection returns its members to the launchpad");

    // Paging: 7 x 3 per page, clamped.
    std::vector<Entry> many(45);
    for (std::size_t i = 0; i < many.size(); ++i) many[i].name = std::to_string(i);
    Check(PageCount(0) == 1 && PageCount(21) == 1 && PageCount(22) == 2 && PageCount(45) == 3, "page count");
    Check(PageItems(many, 0).size() == 21 && PageItems(many, 2).size() == 3 && PageItems(many, 2)[0].name == "42", "page slice");
    Check(PageItems(many, 9).size() == 3 && PageItems(many, -4).size() == 21, "out-of-range pages clamp");

    // Dock: launchpad, Lume, pinned (running dot via resolved target), separator, other running programs.
    const std::vector<std::string> pinned{"C:\\Users\\a\\Desktop\\Chrome.lnk", "C:\\Apps\\music.exe"};
    const std::vector<std::string> targets{"C:\\Program Files\\Chrome\\chrome.exe", "C:\\Apps\\music.exe"};
    const auto dockItems = DockItems(pinned, targets,
        {{"c:\\program files\\chrome\\CHROME.EXE", "Chrome"}, {"C:\\Apps\\editor.exe", "Editor"}, {"C:\\Apps\\editor.exe", "Editor"}}, key);
    Check(dockItems.size() == 7, "launchpad, Lume, 2 pinned, separator, 2 running");
    Check(dockItems[0].kind == Kind::Launchpad && dockItems[1].kind == Kind::Lume, "fixed first two items");
    Check(dockItems[2].kind == Kind::Pinned && dockItems[2].running && dockItems[2].name == "Chrome", "shortcut target matches running program");
    Check(dockItems[3].kind == Kind::Pinned && !dockItems[3].running, "idle pinned program has no dot");
    Check(dockItems[4].kind == Kind::Separator && dockItems[5].kind == Kind::Running && dockItems[5].name == "Chrome" &&
          dockItems[6].kind == Kind::Running && dockItems[6].name == "Editor" && dockItems[6].running,
          "pinned apps also appear on the right, with duplicate windows grouped once");
    Check(DockItems({}, {}, {}, key).size() == 2, "no separator without running extras");
    {   // A launcher whose UI runs from a subfolder under another name keeps one icon.
        const std::vector<std::string> launcher{"C:\\Users\\a\\Desktop\\WeGame.lnk"};
        const std::vector<std::string> launcherTarget{"C:\\Program Files (x86)\\WeGame\\wegame.exe"};
        const auto claimed = DockItems(launcher, launcherTarget,
            {{"C:\\Program Files (x86)\\WeGame\\x64\\wegameui.exe", "WeGame UI"}}, key);
        Check(claimed.size() == 5 && claimed[2].running && claimed[4].kind == Kind::Running &&
              claimed[2].runningProgram == "C:\\Program Files (x86)\\WeGame\\x64\\wegameui.exe",
              "pinned launcher claims its UI program from a subfolder");
        const auto sibling = DockItems(launcher, launcherTarget,
            {{"C:\\Program Files (x86)\\WeGame\\other.exe", "Other"}}, key);
        Check(sibling.size() == 5 && !sibling[2].running, "a program beside the target is a separate program");
        const auto shared = DockItems({"C:\\Apps\\music.exe"}, {"C:\\Apps\\music.exe"},
            {{"C:\\Apps\\tools\\editor.exe", "Editor"}}, key);
        Check(shared.size() == 5 && !shared[2].running, "a shallow shared folder does not claim programs");
        const auto downloads = DockItems({"C:\\Users\\a\\Downloads\\A.exe"}, {"C:\\Users\\a\\Downloads\\A.exe"},
            {{"C:\\Users\\a\\Downloads\\B\\B.exe", "Other"}}, key);
        Check(!downloads[2].running && downloads[2].runningProgram.empty(),
              "an unrelated program under Downloads cannot light a pin or receive its clicks");
        Check(!InstallSubfolder("c:\\apps\\acme\\acme.exe", "c:\\apps\\acme\\tools\\other.exe"),
              "unrelated tools do not own a launcher's button");
        const auto system = DockItems({"C:\\Windows\\System32\\cmd.exe"}, {"C:\\Windows\\System32\\cmd.exe"},
            {{"C:\\Windows\\System32\\wbem\\wmic.exe", "WMIC"}}, key);
        Check(system.size() == 5 && !system[2].running, "Windows folders never claim programs");
        const auto shallow = DockItems({"C:\\Desktop\\Orbit.lnk"}, {"D:\\Orbit\\Orbit.exe"},
            {{"D:\\Orbit\\bin\\ui\\OrbitWebHelper.exe", "Web UI"}}, key);
        Check(shallow[2].running && shallow[2].runningProgram == "D:\\Orbit\\bin\\ui\\OrbitWebHelper.exe",
              "a dedicated install folder directly on a drive can own a nested UI");
        Check(!InstallSubfolder("d:\\orbit.exe", "d:\\bin\\orbitui.exe") &&
              !InstallSubfolder("d:\\orbit\\orbit.exe", "d:\\orbit\\bin\\editor.exe"),
              "a drive root or an unrelated executable is not an install identity");
        const auto ambiguous = DockItems({"C:\\Desktop\\Orbit.lnk"}, {"D:\\Orbit\\Orbit.exe"},
            {{"D:\\Orbit\\bin\\OrbitUI.exe", "UI"}, {"D:\\Orbit\\tools\\OrbitEditor.exe", "Editor"}}, key);
        Check(!ambiguous[2].running && ambiguous[2].runningProgram.empty(),
              "different matching child programs do not let enumeration order decide who gets a click");
    }
    {   // A program whose windows are all minimized appears only as its window thumbnails,
        // but a pinned one still shows its running dot.
        RunningApp hidden{"C:\\Apps\\music.exe", "Music"}, other{"C:\\Apps\\editor.exe", "Editor"};
        hidden.asWindows = other.asWindows = true;
        const auto quiet = DockItems(pinned, targets, {hidden, other}, key);
        Check(quiet.size() == 4 && quiet[3].running, "minimized-only programs add no running icon; pinned keeps its dot");
    }
    const auto movedLume = DockItems(pinned, targets, {}, key, true, 1);
    Check(movedLume.size() == 4 && movedLume[0].kind == Kind::Launchpad &&
          movedLume[1].kind == Kind::Pinned && movedLume[2].kind == Kind::Lume &&
          movedLume[1].orderIndex == 0 && movedLume[2].orderIndex == 1,
          "Lume follows its saved insertion slot");
    Check(DockItems(pinned, targets, {}, key, false, 0).size() == 3 &&
          DockItems(pinned, targets, {}, key, false, 0)[1].kind == Kind::Pinned,
          "Lume can be hidden without removing pinned items");
    {
        Preferences manager;
        manager.showNotificationArea = false;
        manager.showStatusNetwork = false;
        manager.showStatusVolume = false;
        manager.showStatusBattery = false;
        manager.showImeIndicator = false;
        manager.showClock = false;
        manager.showStartMenu = false;
        manager.controlCenter = false;
        manager.lumeVisible = false;
        manager.pinned = pinned;
        manager.lumePosition = 1;
        const std::string executable = "C:\\Lume\\Lume.exe";
        const std::vector<RunningApp> other{{"C:\\Apps\\editor.exe", "Editor"}};
        const auto open = DockItemsFor(manager, targets, other, key, executable, true);
        Check(open.size() == 6 && open[3].kind == Kind::Separator && open[4].name == "Editor" &&
              open[5].kind == Kind::Running && open[5].path == executable && open[5].name == "HaloDesk" && open[5].running,
              "open manager appears after other running programs even when its pin is hidden");
        const auto closed = DockItemsFor(manager, targets, other, key, executable, false);
        Check(closed.size() == 5 && closed.back().name == "Editor", "closed manager leaves the running section");
        const auto quiet = DockItemsFor(manager, targets, {}, key, executable, false);
        Check(quiet.size() == 3 && quiet.back().kind == Kind::Pinned, "resident widgets alone add no running Lume or separator");
        manager.lumeVisible = true;
        const auto both = DockItemsFor(manager, targets, other, key, executable, true);
        Check(both.size() == 7 && both[2].kind == Kind::Lume && both.back().kind == Kind::Running &&
              MotionKey(both[2]) != MotionKey(both.back()), "fixed and running Lume have independent animation identities");
        auto duplicate = other;
        duplicate.push_back({"c:\\lume\\LUME.EXE", "Lume"});
        Check(DockItemsFor(manager, targets, duplicate, key, executable, true).size() == both.size(),
              "self entry is deduplicated by path key");
        Check(DockItemsFor(manager, targets, other, key, {}, true).size() == closed.size() + 1,
              "missing executable never creates a synthetic running entry");
        Check(manager.lumePosition == 1 && manager.pinned == pinned, "manager visibility never changes stored pin order");
    }
    {
        Preferences tray;
        Check(tray.controlCenter, "the control center is on by default");
        const auto withTray = DockItems({}, {}, {}, key, true, 0, {}, true);
        Check(withTray.size() == 4 && withTray[2].kind == Kind::Separator &&
              withTray[3].kind == Kind::SystemTray && withTray.back().name == "控制中心",
              "control center stays at the far right behind a separator");
        Check(!Movable(withTray.back()) && !Removable(withTray.back()),
              "system tray is fixed and cannot be removed by dragging");
        std::string encoded;
        Preferences reopened;
        tray.embedTrayInControlCenter = false;
        tray.controlCenter = false;
        Check(Encode(tray, encoded) && Decode(encoded, reopened, key) && !reopened.controlCenter,
              "control center visibility survives save and restart");
        const auto trayOnly = DockItemsFor(reopened, {}, {}, key);
        Check(trayOnly.size() == 10 && trayOnly[4].kind == Kind::NotificationArea &&
              trayOnly[5].kind == Kind::Network && trayOnly[6].kind == Kind::Volume &&
              trayOnly[7].kind == Kind::Battery && trayOnly[8].kind == Kind::ImeIndicator &&
              trayOnly.back().kind == Kind::Clock &&
              !Movable(trayOnly[4]) && !Movable(trayOnly[6]) && !Movable(trayOnly.back()),
              "disabling Control Center leaves independent fixed tray, status cluster, IME, and clock items");
        Preferences old;
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"systemTray":false})", old, key) && old.controlCenter &&
              old.showStatusNetwork && old.showStatusVolume && old.showStatusBattery &&
              old.showImeIndicator && old.showClock && !old.startMenuUsesLaunchpad &&
              DockItemsFor(old, {}, {}, key).back().kind == Kind::Clock,
              "files from before the new status bar items default them on with clock at far right and Windows Start default");
        Check(Preferences{}.embedTrayInControlCenter && old.embedTrayInControlCenter,
              "new and legacy preferences embed the tray by default");
        old.embedTrayInControlCenter = false;
        const auto both = DockItemsFor(old, {}, {}, key);
        Check(both.size() == 10 && both[3].kind == Kind::Separator && both[4].kind == Kind::NotificationArea &&
              both[5].kind == Kind::Network && both[6].kind == Kind::Volume && both[7].kind == Kind::Battery &&
              both[8].kind == Kind::ImeIndicator && both[9].kind == Kind::Clock,
              "unified Quick Settings cluster replaces standalone Control Center icon when Network/Volume/Battery is shown");
        old.showNotificationArea = false;
        Check(Encode(old, encoded) && Decode(encoded, reopened, key) && !reopened.showNotificationArea && reopened.controlCenter &&
              DockItemsFor(reopened, {}, {}, key).size() == 9, "the tray can be hidden across restarts while keeping Quick Settings");
        Check(!Preferences{}.nativeSystemPanel && !old.nativeSystemPanel,
              "nativeSystemPanel defaults to false for new and legacy Dock preferences");
        Check(Encode(old, encoded) && encoded.find("\"nativeSystemPanel\"") == std::string::npos,
              "default false nativeSystemPanel is omitted when encoded");
        old.nativeSystemPanel = true;
        Check(Encode(old, encoded) && encoded.find("\"nativeSystemPanel\":true") != std::string::npos &&
              Decode(encoded, reopened, key) && reopened.nativeSystemPanel,
              "enabled nativeSystemPanel is explicitly encoded and round-trips");
        reopened.nativeSystemPanel = false;
        for (const auto* invalid : {"0", "1", "\"true\"", "null", "[]", "{}"})
            Check(!Decode(std::string(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"nativeSystemPanel":)") +
                          invalid + "}", reopened, key) && !reopened.nativeSystemPanel,
                  "nativeSystemPanel rejects non-boolean values without mutating preferences");
        old.nativeSystemPanel = false;
        Check(Encode(old, encoded) && Decode(encoded, reopened, key) && !reopened.embedTrayInControlCenter,
              "explicit tray opt-out survives reopening");
        old.embedTrayInControlCenter = true;
        Check(Encode(old, encoded) && encoded.find("\"embedTrayInControlCenter\":true") != std::string::npos &&
              Decode(encoded, reopened, key) && reopened.embedTrayInControlCenter,
              "enabled embedTrayInControlCenter is explicitly encoded and round-trips");
        reopened.embedTrayInControlCenter = false;
        for (const auto* invalid : {"0", "1", "\"true\"", "null", "[]", "{}"})
            Check(!Decode(std::string(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"embedTrayInControlCenter":)") +
                          invalid + "}", reopened, key) && !reopened.embedTrayInControlCenter,
                  "embedTrayInControlCenter rejects non-boolean values without mutating preferences");
        old.embedTrayInControlCenter = true;
        old.nativeSystemPanel = false;
        old.showNotificationArea = true;
        const auto hasNotificationArea = [](const std::vector<Item>& list) {
            return std::any_of(list.begin(), list.end(), [](const Item& item) { return item.kind == Kind::NotificationArea; });
        };
        Check(!hasNotificationArea(DockItemsFor(old, {}, {}, key)) && old.showNotificationArea,
              "embedTrayInControlCenter hides NotificationArea without mutating showNotificationArea");
        old.nativeSystemPanel = true;
        Check(hasNotificationArea(DockItemsFor(old, {}, {}, key)),
              "nativeSystemPanel restores NotificationArea even when embedTrayInControlCenter is true");
        old.nativeSystemPanel = false;
        old.embedTrayInControlCenter = false;
        Check(hasNotificationArea(DockItemsFor(old, {}, {}, key)),
              "disabling embedTrayInControlCenter restores NotificationArea");
        old.showNotificationArea = false;
        old.showStatusNetwork = false;
        old.showStatusVolume = false;
        old.showStatusBattery = false;
        old.showImeIndicator = false;
        old.showClock = false;
        old.startMenuUsesLaunchpad = true;
        Check(Encode(old, encoded) && Decode(encoded, reopened, key) && !reopened.showStatusNetwork &&
              !reopened.showStatusVolume && !reopened.showStatusBattery && !reopened.showImeIndicator &&
              !reopened.showClock && reopened.startMenuUsesLaunchpad,
              "status utilities, IME, clock and start button action round-trip cleanly");
        Check(DockItemsFor(reopened, {}, {}, key).back().kind == Kind::SystemTray,
              "when all three Quick Settings indicators are disabled, standalone Control Center icon remains as fallback");
        // Minimized-window thumbnails are appended later; all right-end utilities stay at the far right in order.
        old.showImeIndicator = old.showClock = true;
        old.showStatusVolume = true;
        auto withWindows = DockItemsFor(old, {}, {}, key);
        withWindows.push_back({Kind::Window, "C:/Apps/a.exe", "A", false});
        KeepControlCenterLast(withWindows);
        Check(withWindows.back().kind == Kind::Clock &&
              withWindows[withWindows.size() - 2].kind == Kind::ImeIndicator &&
              withWindows[withWindows.size() - 3].kind == Kind::Volume &&
              withWindows[withWindows.size() - 4].kind == Kind::Separator,
              "status utilities, IME and clock stay last after window thumbnails without duplicate Control Center icon");
        const auto p1 = ParseTitleProgress(u8"已完成 42% - 正在复制文件");
        Check(std::abs(p1.value - 0.42f) < 0.001f && p1.state == ProgressState::Normal, "Explorer copy title parses progress");
        const auto p2 = ParseTitleProgress("[68.5%] Building HaloDesk");
        Check(std::abs(p2.value - 0.685f) < 0.001f && p2.state == ProgressState::Normal, "bracketed build title parses progress");
        const auto p3 = ParseTitleProgress(u8"下载已暂停 30%");
        Check(std::abs(p3.value - 0.30f) < 0.001f && p3.state == ProgressState::Paused, "paused download title sets paused state");
        const auto p4 = ParseTitleProgress(u8"解压失败 15%");
        Check(std::abs(p4.value - 0.15f) < 0.001f && p4.state == ProgressState::Error, "error title sets error state");
        Check(ParseTitleProgress("100% Free Coupons!").value < 0.f, "ignores marketing 100% title");
        Check(ParseTitleProgress("Save 50% today").value < 0.f, "ignores prose discount title");
        Check(ParseTitleProgress("file%20name.txt").value < 0.f, "ignores URL percent encoding");
    }
    {
        Preferences visibility;
        visibility.showNotificationArea = false;
        visibility.showStatusNetwork = false;
        visibility.showStatusVolume = false;
        visibility.showStatusBattery = false;
        visibility.showImeIndicator = false;
        visibility.showClock = false;
        visibility.showStartMenu = false;
        Check(visibility.showRunning, "the separate running section is on by default");
        std::string encoded;
        Preferences reopened;
        Check(Encode(visibility, encoded) && encoded.find("\"showRunning\":true") != std::string::npos &&
              Decode(encoded, reopened, key) && reopened.showRunning,
              "enabled running-section visibility is explicitly encoded and round-trips");
        visibility.showRunning = false;
        Check(Encode(visibility, encoded) && encoded.find("\"showRunning\":false") != std::string::npos &&
              Decode(encoded, reopened, key) && !reopened.showRunning,
              "hidden running-section visibility survives save and reopen");
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[]})", reopened, key) &&
              reopened.showRunning, "older preferences without showRunning restore its enabled default");
        reopened.showRunning = false;
        for (const auto* invalid : {"0", "1", "\"false\"", "null", "[]", "{}"})
            Check(!Decode(std::string(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"showRunning":)") +
                          invalid + "}", reopened, key) && !reopened.showRunning,
                  "showRunning rejects non-boolean values without changing the previous preferences");
    }
    {
        Preferences visibility;
        visibility.showNotificationArea = false;
        visibility.showStatusNetwork = false;
        visibility.showStatusVolume = false;
        visibility.showStatusBattery = false;
        visibility.showImeIndicator = false;
        visibility.showClock = false;
        visibility.controlCenter = false;
        visibility.showStartMenu = false;
        visibility.pinned = {pinned[0], "C:\\Users\\a\\Desktop\\WeGame.lnk", pinned[1]};
        visibility.lumePosition = 1;
        const std::vector<std::string> resolved{targets[0], "C:\\Program Files (x86)\\WeGame\\wegame.exe", targets[1]};
        const std::string launcherUi = "C:\\Program Files (x86)\\WeGame\\x64\\wegameui.exe";
        const std::string executable = "C:\\Lume\\Lume.exe";
        const std::vector<RunningApp> active{{"c:\\program files\\chrome\\CHROME.EXE", "Chrome"},
            {launcherUi, "WeGame UI", false, 12}, {"C:\\Apps\\editor.exe", "Editor"},
            {"C:\\Apps\\editor.exe", "Editor duplicate"}, {targets[1], "Music", true}};
        const auto before = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(before.size() == 10 && before[5].kind == Kind::Separator &&
              before[6].name == "Chrome" && before[7].name == "WeGame UI" &&
              before[8].name == "Editor" && before[9].path == executable,
              "enabled running section preserves first-seen app order and the open manager");
        visibility.runningPreview = true;
        const auto previews = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(previews.size() == before.size() && previews[7].window == 12 && !before[7].window &&
              previews[3].running && !previews[3].window && MotionKey(previews[7]) == MotionKey(before[7]) &&
              Movable(previews[7]), "preview style keeps pinned icons, app grouping and drag identity");
        const auto savedPins = visibility.pinned;
        visibility.showRunning = false;
        const auto hidden = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(hidden.size() == 5 && hidden[0].kind == Kind::Launchpad && hidden[2].kind == Kind::Lume &&
              std::none_of(hidden.begin(), hidden.end(), [](const auto& item) {
                  return item.kind == Kind::Running || item.kind == Kind::Separator;
              }), "hiding running apps removes every running entry and its separator but keeps fixed Lume");
        Check(hidden.size() == 5 && hidden[1].kind == Kind::Pinned && hidden[1].running &&
              hidden[1].target == resolved[0] && hidden[1].orderIndex == 0 &&
              hidden[3].kind == Kind::Pinned && hidden[3].running && hidden[3].target == resolved[1] &&
              hidden[3].runningProgram == launcherUi && hidden[3].orderIndex == 1 &&
              hidden[4].kind == Kind::Pinned && hidden[4].running && hidden[4].target == resolved[2] &&
              hidden[4].orderIndex == 2,
              "hidden running section preserves pinned dots, shortcut targets, launcher association and minimized state");
        visibility.controlCenter = true;
        const auto centered = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(centered.size() == 7 && centered[5].kind == Kind::Separator && centered[6].kind == Kind::SystemTray &&
              std::count_if(centered.begin(), centered.end(), [](const auto& item) { return item.kind == Kind::Separator; }) == 1,
              "hidden running section retains only the control center's own separator");
        visibility.controlCenter = false;
        visibility.lumeVisible = false;
        const auto noLume = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(noLume.size() == 4 && std::none_of(noLume.begin(), noLume.end(), [](const auto& item) {
                  return item.kind == Kind::Lume || item.kind == Kind::Running || item.kind == Kind::Separator;
              }), "an open manager cannot recreate the hidden running section when its fixed icon is also hidden");
        visibility.lumeVisible = true;
        visibility.showRunning = true;
        const auto restoredRunning = DockItemsFor(visibility, resolved, active, key, executable, true);
        Check(restoredRunning.size() == before.size() && std::equal(before.begin(), before.end(), restoredRunning.begin(),
              [](const auto& a, const auto& b) {
                  return a.kind == b.kind && a.path == b.path && a.name == b.name && a.running == b.running &&
                         a.orderIndex == b.orderIndex && a.target == b.target && a.runningProgram == b.runningProgram;
              }) && visibility.pinned == savedPins && visibility.lumePosition == 1,
              "reenabling the running section restores its original order without changing pinned preferences");
    }

    // Pin, unpin, add, remove and validation.
    Preferences prefs;
    Check(Pin(prefs, "C:\\Apps\\a.exe", key) == Change::Changed && Pin(prefs, "c:\\apps\\A.EXE", key) == Change::Unchanged,
          "pin once per path key");
    Check(Pin(prefs, "relative\\a.exe", key) == Change::Invalid, "relative paths rejected");
    Check(IsPinned(prefs, "C:\\APPS\\a.exe", key) && Unpin(prefs, "c:\\apps\\a.exe", key) == Change::Changed &&
          prefs.pinned.empty(), "unpin by path key");
    for (std::size_t i = 0; i < MaxPinned; ++i) Pin(prefs, "C:\\Apps\\" + std::to_string(i) + ".exe", key);
    Check(Pin(prefs, "C:\\Apps\\extra.exe", key) == Change::Limit, "pin limit");
    Check(Add(prefs, {"C:\\Docs", "C:\\Docs\\a.txt", "c:\\docs"}, key) == Change::Changed && prefs.added.size() == 2,
          "add de-duplicates");
    Check(Add(prefs, {"C:\\Docs"}, key) == Change::Unchanged, "re-adding is unchanged");
    Check(Add(prefs, {"C:\\Docs\\b.txt", "bad"}, key) == Change::Invalid && prefs.added.size() == 2, "invalid batch is atomic");
    Check(RemoveAdded(prefs, "c:\\docs\\A.TXT", key) == Change::Changed && prefs.added.size() == 1, "remove added");

    // Pinned reordering and arrangement.
    Preferences order;
    for (const auto* path : {"C:\\A\\1.exe", "C:\\A\\2.exe", "C:\\A\\3.exe"}) Pin(order, path, key);
    Check(MovePinned(order, 0, 2) == Change::Changed && order.pinned[2] == "C:\\A\\1.exe" && order.pinned[0] == "C:\\A\\2.exe",
          "move pinned item");
    Check(MovePinned(order, 1, 1) == Change::Unchanged && MovePinned(order, 3, 0) == Change::Invalid, "move bounds");
    Check(Arrange(order, {"C:\\X\\b", "C:\\X\\a"}, key) == Change::Changed && order.order.size() == 2, "arrange");
    Check(Arrange(order, {"C:\\X\\a", "c:\\x\\A"}, key) == Change::Invalid, "duplicate arrangement rejected");
    Check(PinAt(order, "C:\\A\\4.exe", 1, key) == Change::Changed && order.pinned.size() == 4 && order.pinned[1] == "C:\\A\\4.exe",
          "pin at a position");
    Check(PinAt(order, "c:\\a\\4.EXE", 9, key) == Change::Changed && order.pinned[3] == "C:\\A\\4.exe" && order.pinned.size() == 4,
          "pinning an already pinned path moves it");
    order.lumePosition = 2;
    Check(Unpin(order, "C:\\A\\2.exe", key) == Change::Changed && order.lumePosition == 1,
          "removing a pinned item before Lume shifts its slot");
    Check(PinAt(order, "C:\\A\\5.exe", 1, key) == Change::Changed && order.lumePosition == 2,
          "inserting before Lume shifts its slot");
    // Encoding round trip and strict decoding.
    prefs.enabled = true;
    prefs.frosted = true;
    prefs.order = {"C:\\X\\b", "C:\\X\\a"};
    std::string text;
    Preferences decoded;
    Check(Encode(prefs, text) && Decode(text, decoded, key) && decoded.enabled && decoded.frosted &&
          decoded.pinned == prefs.pinned && decoded.added == prefs.added && decoded.order == prefs.order, "round trip");
    Check(Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[]}", decoded, key) &&
          decoded.order.empty(), "files saved before the arrangement still load");
    const std::string previousRelease = R"({
        "version":1,"enabled":true,"frosted":true,"iconScale":83,"position":72,"bottomOffset":21,
        "summonEnabled":true,"pinned":["C:\\Apps\\Zeta.lnk","C:\\Apps\\Alpha.lnk"],
        "added":["C:\\Apps\\Gamma.lnk"],"order":["C:\\Apps\\Gamma.lnk","C:\\Apps\\Alpha.lnk"]
    })";
    const auto preservedPreviousLayout = [&](const Preferences& value) {
        return value.enabled && value.frosted && value.iconScale == 83 && value.position == 72 &&
            value.bottomOffset == 21 && value.summonEnabled &&
            value.pinned == std::vector<std::string>{R"(C:\Apps\Zeta.lnk)", R"(C:\Apps\Alpha.lnk)"} &&
            value.added == std::vector<std::string>{R"(C:\Apps\Gamma.lnk)"} &&
            value.order == std::vector<std::string>{R"(C:\Apps\Gamma.lnk)", R"(C:\Apps\Alpha.lnk)"};
    };
    Check(Decode(previousRelease, decoded, key) && preservedPreviousLayout(decoded) &&
          decoded.summonMode == SummonMode::Shortcut, "1.1.5 keeps the Dock layout and uses its existing shortcut mode");
    decoded.summonMode = SummonMode::Edge;
    Check(Encode(decoded, text) && Decode(text, decoded, key) && preservedPreviousLayout(decoded) &&
          decoded.summonMode == SummonMode::Edge, "saving the new Dock mode preserves the old layout and pin order");
    Check(!Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[\"C:\\\\a\",\"c:\\\\A\"],\"added\":[]}", decoded, key),
          "duplicate pinned paths rejected");
    Check(!Decode("{\"version\":2,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[]}", decoded, key), "unknown version");
    Check(!Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[]}", decoded, key), "missing field");
    Check(!Decode(std::string("{\"version\":1}\0", 14), decoded, key) && !Decode("not json", decoded, key), "malformed input");

    Preferences appearance;
    appearance.position = 0; appearance.bottomOffset = 160; appearance.iconSpacing = 24;
    Check(Encode(appearance, text) && Decode(text, decoded, key) && decoded.position == 0 &&
          decoded.bottomOffset == 160 && decoded.iconSpacing == 24, "Dock position and spacing survive save/reopen");
    {
        using namespace lume::smooth;
        Check(Preferences{}.bounce == 1 && WithBounce(Panel, 0).zeta == 1.f &&
              WithBounce(Panel, 1).zeta > Panel.zeta && WithBounce(Panel, 1).zeta < 1.f &&
              WithBounce(Panel, 2).zeta == Panel.zeta && WithBounce(Retreat, 1).zeta == 1.f,
              "no, small and large bounce preserve the closing curve");
        for (int level = 0; level <= 2; ++level) {
            Preferences value; value.bounce = level;
            Check(Encode(value,text) && Decode(text,decoded,key) && decoded.bounce == level, "bounce round trip");
        }
        Check(lume::ui::ParsePageCommand(L"v1|dock|bounce|0") == lume::ui::PageCommand::DockBounceFirst &&
              lume::ui::ParsePageCommand(L"v1|dock|bounce|2") == lume::ui::PageCommand::DockBounceLast &&
              lume::ui::ParsePageCommand(L"v1|dock|bounce|3") == lume::ui::PageCommand::Invalid, "bounded bounce commands");
        Preferences invalid; invalid.bounce = 3;
        Check(!Encode(invalid,text), "invalid bounce cannot be saved");
    }
    appearance.launchpadScale=83;appearance.launchpadIconScale=50;
    Check(Encode(appearance,text)&&Decode(text,decoded,key)&&decoded.launchpadScale==83&&decoded.launchpadIconScale==50,"launchpad size and icons persist independently");
    for(const auto* invalid:{"\"launchpadScale\":59","\"launchpadScale\":141","\"launchpadIconScale\":49","\"launchpadIconScale\":121","\"launchpadScale\":4294967396"})
        Check(!Decode(std::string("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[],")+invalid+"}",decoded,key),"launchpad scale rejects out of bounds and integer overflow");
    Check(Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[],\"iconScale\":140}",decoded,key)&&decoded.iconScale==120,"old Dock icon scale migrates without losing preferences");
    appearance.pinned = {"C:\\A\\1.exe", "C:\\A\\2.exe"};
    appearance.lumeVisible = false;
    appearance.lumePosition = 2;
    Check(Encode(appearance, text) && Decode(text, decoded, key) && !decoded.lumeVisible &&
          decoded.lumePosition == 2, "Lume visibility and position survive save/reopen");
        Check(Decode("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[]}", decoded, key) &&
          decoded.position == 50 && decoded.positionMode == lume::dock::PositionCenter && decoded.positionOffset == 0 &&
          decoded.bottomOffset == 0 && decoded.iconSpacing == 10,
          "older preferences preserve the original Dock layout");
    for (const auto* invalid : {"\"position\":101", "\"position\":-1", "\"positionMode\":3", "\"positionOffset\":51", "\"bottomOffset\":-20",
                               "\"bottomOffset\":180", "\"iconSpacing\":3", "\"iconSpacing\":25",
                               "\"iconSpacing\":\"10\"",
                               "\"lumePosition\":33", "\"lumeVisible\":\"false\""})
        Check(!Decode(std::string("{\"version\":1,\"enabled\":true,\"frosted\":false,\"pinned\":[],\"added\":[],") +
                      invalid + "}", decoded, key), "invalid layout preference is rejected");
    using lume::ui::PageCommand;
        appearance.positionMode = lume::dock::PositionRight;
        appearance.positionOffset = 25;
        Check(Encode(appearance, text) && Decode(text, decoded, key) &&
              decoded.positionMode == lume::dock::PositionRight && decoded.positionOffset == 25,
              "Dock position mode and offset survive save/reopen");
        Check(lume::ui::ParsePageCommand(L"v1|dock|position|75") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockPositionFirst) + 75) &&
          lume::ui::ParsePageCommand(L"v1|dock|positionMode|center") == PageCommand::DockPositionModeCenter &&
          lume::ui::ParsePageCommand(L"v1|dock|positionMode|left") == PageCommand::DockPositionModeLeft &&
          lume::ui::ParsePageCommand(L"v1|dock|positionMode|right") == PageCommand::DockPositionModeRight &&
          lume::ui::ParsePageCommand(L"v1|dock|positionOffset|50") == PageCommand::DockPositionOffsetLast &&
          lume::ui::ParsePageCommand(L"v1|dock|positionOffset|51") == PageCommand::Invalid &&
          lume::ui::ParsePageCommand(L"v1|dock|bottomOffset|160") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockBottomOffsetFirst) + 160) &&
          lume::ui::ParsePageCommand(L"v1|dock|iconSpacing|24") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockIconSpacingFirst) + 20) &&
          lume::ui::ParsePageCommand(L"v1|dock|iconScale|51") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::DockIconScaleFirst) + 1) &&
          lume::ui::ParsePageCommand(L"v1|dock|position|075") == PageCommand::Invalid &&
          lume::ui::ParsePageCommand(L"v1|dock|iconSpacing|25") == PageCommand::Invalid &&
          lume::ui::ParsePageCommand(L"v1|dock|bottomOffset|161") == PageCommand::Invalid,
          "native layout commands accept every integer in range");
    Check(lume::ui::ParsePageCommand(L"v1|dock|launchpadScale|60")==PageCommand::DockLaunchpadScaleFirst&&
        lume::ui::ParsePageCommand(L"v1|dock|launchpadIconScale|120")==PageCommand::DockLaunchpadIconScaleLast&&
        lume::ui::ParsePageCommand(L"v1|dock|launchpadIconScale|121")==PageCommand::Invalid,"launchpad numeric commands enforce separate bounds");
    Check(lume::ui::ParsePageCommand(L"v1|dock|systemTray|true")==PageCommand::DockSystemTrayOn&&
          lume::ui::ParsePageCommand(L"v1|dock|systemTray|false")==PageCommand::DockSystemTrayOff&&
          lume::ui::ParsePageCommand(L"v1|dock|systemTray|True")==PageCommand::Invalid&&
          lume::ui::ParsePageCommand(L"v1|dock|showImeIndicator|true")==PageCommand::DockImeIndicatorOn&&
          lume::ui::ParsePageCommand(L"v1|dock|showImeIndicator|false")==PageCommand::DockImeIndicatorOff&&
          lume::ui::ParsePageCommand(L"v1|dock|showClock|true")==PageCommand::DockClockOn&&
          lume::ui::ParsePageCommand(L"v1|dock|showClock|false")==PageCommand::DockClockOff&&
          lume::ui::ParsePageCommand(L"v1|dock|showStatusNetwork|true")==PageCommand::DockStatusNetworkOn&&
          lume::ui::ParsePageCommand(L"v1|dock|showStatusNetwork|false")==PageCommand::DockStatusNetworkOff&&
          lume::ui::ParsePageCommand(L"v1|dock|showStatusVolume|true")==PageCommand::DockStatusVolumeOn&&
          lume::ui::ParsePageCommand(L"v1|dock|showStatusVolume|false")==PageCommand::DockStatusVolumeOff&&
          lume::ui::ParsePageCommand(L"v1|dock|showStatusBattery|true")==PageCommand::DockStatusBatteryOn&&
          lume::ui::ParsePageCommand(L"v1|dock|showStatusBattery|false")==PageCommand::DockStatusBatteryOff&&
          lume::ui::ParsePageCommand(L"v1|dock|nativeSystemPanel|true")==PageCommand::DockNativeSystemPanelOn&&
          lume::ui::ParsePageCommand(L"v1|dock|nativeSystemPanel|false")==PageCommand::DockNativeSystemPanelOff&&
          lume::ui::ParsePageCommand(L"v1|dock|nativeSystemPanel|True")==PageCommand::Invalid&&
          lume::ui::ParsePageCommand(L"v1|dock|nativeSystemPanel|true|extra")==PageCommand::Invalid&&
          lume::ui::ParsePageCommand(L"v1|dock|startMenuAction|launchpad")==PageCommand::DockStartMenuLaunchpad&&
          lume::ui::ParsePageCommand(L"v1|dock|startMenuAction|windows")==PageCommand::DockStartMenuWindows&&
          lume::ui::ParsePageCommand(L"v1|dock|startMenuAction|smooth")==PageCommand::DockStartMenuSmooth&&
          lume::ui::ParsePageCommand(L"v1|dock|startMenuAction|Smooth")==PageCommand::Invalid&&
          lume::ui::ParsePageCommand(L"v1|dock|startMenuAction|other")==PageCommand::Invalid,
          "system tray, IME, clock and start button settings use exact persisted preference protocol");

    {
        Preferences grouped;
        const std::string a = "C:\\CollectionTest\\a.exe", b = "C:\\CollectionTest\\b.exe";
        grouped.pinned = {a, b};
        Check(CreateCollection(grouped, "dock1", "Dock group") == Change::Changed &&
              AddToCollection(grouped, "dock1", {a}, key) == Change::Changed &&
              PinCollection(grouped, "dock1", key) == Change::Changed && grouped.pinned == std::vector<std::string>{b},
              "pinning a launchpad collection moves its pinned members atomically");
        auto visible = DockItemsFor(grouped, grouped.pinned, {}, key);
        Check(visible[0].kind == Kind::Launchpad && visible[1].kind == Kind::StartMenu && visible[2].kind == Kind::Collection &&
              visible[2].path == CollectionKey("dock1") && visible[2].previewPaths == std::vector<std::string>{a},
              "Start follows launchpad before the collection preview");
        Check(MoveToDockCollection(grouped, "dock1", {b}, key) == Change::Changed && grouped.pinned.empty() &&
              FindCollection(grouped, "dock1")->paths == std::vector<std::string>{a, b}, "Dock icon moves into collection");
        const auto groupedApps = DockItemsFor(grouped, {}, {{a, "A", false, 41}}, key);
        Check(groupedApps.size() > 2 && groupedApps[2].kind == Kind::Collection &&
              groupedApps[2].previewPaths == std::vector<std::string>{a, b},
              "collection preview retains both members while one is running");
        Check(MoveFromDockCollection(grouped, "dock1", a, 0, key) == Change::Changed &&
              grouped.pinned == std::vector<std::string>{a} && FindCollection(grouped, "dock1")->paths == std::vector<std::string>{b},
              "member moves back to Dock without losing its original path");
        Check(RenameCollection(grouped, "dock1", "Renamed") == Change::Changed &&
              DockItemsFor(grouped, grouped.pinned, {}, key)[3].name == "Renamed", "Dock label follows shared collection title");
        std::string saved;
        Preferences reopened;
        Check(Encode(grouped, saved) && Decode(saved, reopened, key) && reopened.dockCollections == grouped.dockCollections &&
              FindCollection(reopened, "dock1")->paths == std::vector<std::string>{b}, "Dock collection persists across restart");
        const auto unchanged = saved;
        Check(MoveToDockCollection(grouped, "dock1", {a, "https://invalid"}, key) == Change::Invalid &&
              Encode(grouped, saved) && saved == unchanged, "failed mixed drop changes neither pinned icons nor members");
        grouped.dockCollections.push_back("dock1");
        Check(!Valid(grouped, key), "duplicate Dock binding rejected");
        grouped.dockCollections = {"missing"};
        Check(!Valid(grouped, key), "orphaned Dock binding rejected");
        grouped = reopened;
        for (std::size_t i = grouped.pinned.size(); i < MaxPinned; ++i)
            grouped.pinned.push_back("C:\\CollectionTest\\full" + std::to_string(i) + ".exe");
        Check(Encode(grouped, saved), "encode full Dock fixture");
        const auto full = saved;
        Check(MoveFromDockCollection(grouped, "dock1", b, 0, key) == Change::Limit &&
              Encode(grouped, saved) && saved == full, "full Dock rejects drag-out without removing member");
        grouped = reopened;
        Check(DeleteCollection(grouped, "dock1") == Change::Changed && grouped.dockCollections.empty() &&
              std::find(grouped.added.begin(), grouped.added.end(), b) != grouped.added.end(),
              "deleting collection removes binding while keeping its files in launchpad");
        Preferences capacity;
        CreateCollection(capacity, "full", "Full");
        PinCollection(capacity, "full", key);
        capacity.pinned = {a};
        for (std::size_t i = 0; i < MaxAdded; ++i) capacity.added.push_back("C:\\CollectionTest\\member" + std::to_string(i));
        Check(MoveToDockCollection(capacity, "full", {a}, key) == Change::Limit && capacity.pinned == std::vector<std::string>{a} &&
              FindCollection(capacity, "full")->paths.empty(), "full collection preserves source Dock icon");
    }
    {
        Item lume{Kind::Lume}, pinnedItem{Kind::Pinned}, runningItem{Kind::Running}, separator{Kind::Separator},
            launchpad{Kind::Launchpad}, collection{Kind::Collection}, windowItem{Kind::Window};
        Check(Movable(lume) && Movable(pinnedItem) && Movable(runningItem) && !Movable(separator) && !Movable(launchpad) &&
              Movable(collection) && !Movable(windowItem), "movable kinds");
        Check(Removable(lume) && Removable(pinnedItem) && Removable(runningItem) && !Removable(separator) &&
              !Removable(launchpad) && !Removable(collection) && !Removable(windowItem), "removable kinds");
        pinnedItem.path = "C:\\A.exe"; windowItem.path = "C:\\A.exe"; windowItem.window = 42;
        Item other = windowItem; other.window = 43;
        Check(MotionKey(pinnedItem) == "2|C:\\A.exe" && MotionKey(windowItem) == "6|C:\\A.exe#42" &&
              MotionKey(windowItem) != MotionKey(other), "motion keys");
    }
    {
        auto cleanPrefs = []() {
            Preferences value;
            value.launchpadEnabled = false;
            value.showStartMenu = false;
            value.controlCenter = false;
            value.showNotificationArea = false;
            value.showStatusNetwork = false;
            value.showStatusVolume = false;
            value.showStatusBattery = false;
            value.showImeIndicator = false;
            value.showClock = false;
            value.showRunning = false;
            return value;
        };
        auto visibleKeys = [&](const Preferences& value) {
            std::vector<std::string> keys;
            for (const auto& item : DockItemsFor(value, value.pinned, {}, key)) {
                if (item.kind == Kind::Lume) keys.emplace_back("lume");
                else if (item.kind == Kind::Collection || item.kind == Kind::Pinned) keys.push_back(item.path);
            }
            return keys;
        };
        const std::string a = "C:\\SortTest\\a.exe", b = "C:\\SortTest\\b.exe",
                          c = "C:\\SortTest\\c.exe", d = "C:\\SortTest\\d.exe",
                          m1 = "C:\\SortTest\\m1.exe", m2 = "C:\\SortTest\\m2.exe",
                          lumeExe = "C:\\SortTest\\Lume.exe";
        const std::string k1 = CollectionKey("g1"), k2 = CollectionKey("g2");

        // Interleaving collections with pinned apps and Lume.
        Preferences p = cleanPrefs();
        p.pinned = {a, b, c};
        p.lumeVisible = true;
        p.lumePosition = 1;
        Check(CreateCollection(p, "g1", "One") == Change::Changed &&
              AddToCollection(p, "g1", {m1}, key) == Change::Changed &&
              CreateCollection(p, "g2", "Two") == Change::Changed &&
              AddToCollection(p, "g2", {m2}, key) == Change::Changed, "create collections for ordering tests");
        Check(PinCollection(p, "g1", key, 3) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{a, "lume", b, k1, c} &&
              p.dockCollectionSlots == std::vector<std::size_t>{3}, "PinCollection inserts g1 between pinned items");
        Check(PinCollection(p, "g2", key, 1) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{a, k2, "lume", b, k1, c} &&
              p.dockCollections == std::vector<std::string>{"g2", "g1"} &&
              p.dockCollectionSlots == std::vector<std::size_t>{1, 3}, "PinCollection interleaves g2 before Lume");
        const auto interleaved = DockItemsFor(p, p.pinned, {}, key);
        Check(interleaved.size() == 6 && interleaved[0].orderIndex == 0 && interleaved[1].orderIndex == 0 &&
              interleaved[2].orderIndex == 1 && interleaved[3].orderIndex == 1 &&
              interleaved[4].orderIndex == 1 && interleaved[5].orderIndex == 2,
              "interleaved Dock items retain independent orderIndex values");

        // MoveDockItem across Lume, pinned items, and collections; clamping at end.
        Check(MoveDockItem(p, Item{Kind::Lume}, 4, key) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{a, k2, b, k1, "lume", c} &&
              p.lumePosition == 2 && p.dockCollectionSlots == std::vector<std::size_t>{1, 2},
              "MoveDockItem moves Lume across collections and pinned apps");
        Check(MoveDockItem(p, Item{Kind::Pinned, a}, 99, key) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{k2, b, k1, "lume", c, a} &&
              p.dockCollectionSlots == std::vector<std::size_t>{0, 1},
              "MoveDockItem clamps pinned move to end and shifts collection slots");
        Check(MoveDockItem(p, Item{Kind::Collection, k1}, 0, key) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{k1, k2, b, "lume", c, a} &&
              p.dockCollections == std::vector<std::string>{"g1", "g2"} && p.dockCollectionSlots.empty(),
              "moving all collections to leading edge clears dockCollectionSlots");

        // Serialization round-trip: non-empty slots preserved, empty slots omitted.
        std::string encoded;
        Preferences reloaded;
        Check(Encode(p, encoded) && encoded.find("\"dockCollectionSlots\"") == std::string::npos &&
              Decode(encoded, reloaded, key) && reloaded.dockCollectionSlots.empty() &&
              reloaded.dockCollections == p.dockCollections,
              "leading collections omit dockCollectionSlots when encoded");

        // MovePinned, PinAt, Unpin preserve interleaved collection positions.
        p = cleanPrefs();
        p.pinned = {a, b, c};
        p.lumeVisible = true;
        p.lumePosition = 1;
        CreateCollection(p, "g1", "One");
        AddToCollection(p, "g1", {m1}, key);
        CreateCollection(p, "g2", "Two");
        AddToCollection(p, "g2", {m2}, key);
        p.dockCollections = {"g2", "g1"};
        p.dockCollectionSlots = {1, 3};
        Check(Encode(p, encoded) && encoded.find("\"dockCollectionSlots\"") != std::string::npos &&
              Decode(encoded, reloaded, key) && reloaded.dockCollections == p.dockCollections &&
              reloaded.dockCollectionSlots == p.dockCollectionSlots &&
              reloaded.lumePosition == p.lumePosition && reloaded.lumeVisible == p.lumeVisible &&
              visibleKeys(reloaded) == visibleKeys(p),
              "interleaved collection slots and Lume position round-trip");
        Check(MovePinned(p, 0, 2) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{k2, "lume", b, k1, c, a},
              "MovePinned preserves collection positions");
        Check(PinAt(p, d, 0, key) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{k2, d, "lume", b, k1, c, a} &&
              p.dockCollectionSlots == std::vector<std::size_t>{0, 3},
              "PinAt shifts collection slots after insertion");
        Check(Unpin(p, b, key) == Change::Changed &&
              visibleKeys(p) == std::vector<std::string>{k2, d, "lume", k1, c, a} &&
              p.dockCollectionSlots == std::vector<std::size_t>{0, 2},
              "Unpin shifts collection slots after removal");

        // Hidden Lume keeps its side of each collection; explicit move unhides it.
        Preferences hidden = cleanPrefs();
        hidden.pinned = {a, b};
        hidden.lumePosition = 1;
        hidden.lumeVisible = false;
        CreateCollection(hidden, "g1", "One");
        CreateCollection(hidden, "g2", "Two");
        hidden.dockCollections = {"g1", "g2"};
        hidden.dockCollectionSlots = {1, 2};
        Check(visibleKeys(hidden) == std::vector<std::string>{a, k1, k2, b},
              "hidden Lume skips its visible slot while keeping collections ordered");
        Check(MoveDockItem(hidden, Item{Kind::Collection, k1}, 3, key) == Change::Changed &&
              !hidden.lumeVisible && visibleKeys(hidden) == std::vector<std::string>{a, k2, b, k1},
              "moving a collection past hidden Lume keeps Lume hidden");
        hidden.lumeVisible = true;
        Check(visibleKeys(hidden) == std::vector<std::string>{a, "lume", k2, b, k1},
              "restoring Lume visibility keeps collections on their saved side");
        hidden.lumeVisible = false;
        Check(MoveDockItem(hidden, Item{Kind::Lume}, 1, key) == Change::Changed &&
              hidden.lumeVisible && visibleKeys(hidden) == std::vector<std::string>{a, "lume", k2, b, k1},
              "moving hidden Lume explicitly makes it visible again");

        // DropDockPaths deduplicates paths, respects collection slots, and unhides Lume.
        Preferences drop = cleanPrefs();
        drop.pinned = {a, b};
        drop.lumePosition = 1;
        drop.lumeVisible = false;
        CreateCollection(drop, "g1", "One");
        drop.dockCollections = {"g1"};
        drop.dockCollectionSlots = {1};
        Check(DropDockPaths(drop, {b, Lower(b), lumeExe}, 1, key, lumeExe) == Change::Changed &&
              drop.lumeVisible && visibleKeys(drop) == std::vector<std::string>{a, b, "lume", k1},
              "DropDockPaths deduplicates paths, respects collection slots, and unhides Lume");

        // Repeated moves of the same collection and invalid MoveDockItem inputs.
        Preferences repeat = cleanPrefs();
        repeat.pinned = {a, b};
        repeat.lumePosition = 1;
        CreateCollection(repeat, "g1", "One");
        CreateCollection(repeat, "g2", "Two");
        repeat.dockCollections = {"g1", "g2"};
        repeat.dockCollectionSlots = {1, 2};
        Check(MoveDockItem(repeat, Item{Kind::Collection, k1}, 1, key) == Change::Unchanged,
              "moving a collection to its current slot is unchanged");
        Check(MoveDockItem(repeat, Item{Kind::Collection, k1}, 4, key) == Change::Changed &&
              visibleKeys(repeat) == std::vector<std::string>{a, "lume", k2, b, k1} &&
              MoveDockItem(repeat, Item{Kind::Collection, k1}, 4, key) == Change::Unchanged &&
              MoveDockItem(repeat, Item{Kind::Collection, k1}, 0, key) == Change::Changed &&
              visibleKeys(repeat) == std::vector<std::string>{k1, a, "lume", k2, b} &&
              MoveDockItem(repeat, Item{Kind::Collection, k1}, 2, key) == Change::Changed &&
              visibleKeys(repeat) == std::vector<std::string>{a, "lume", k1, k2, b} &&
              MoveDockItem(repeat, Item{Kind::Collection, k1}, 1, key) == Change::Changed &&
              visibleKeys(repeat) == std::vector<std::string>{a, k1, "lume", k2, b} &&
              Valid(repeat, key),
              "repeated collection moves remain valid and converge cleanly");
        Check(PinCollection(repeat, "g1", key, 1) == Change::Unchanged &&
              PinCollection(repeat, "g1", key) == Change::Unchanged &&
              PinCollection(repeat, "g1", key, 4) == Change::Changed &&
              visibleKeys(repeat) == std::vector<std::string>{a, "lume", k2, k1, b} &&
              PinCollection(repeat, "g1", key, 0) == Change::Changed &&
              visibleKeys(repeat) == std::vector<std::string>{k1, a, "lume", k2, b},
              "repeated PinCollection uses pre-drop slot for already bound collections");
        const auto snapshot = visibleKeys(repeat);
        Check(MoveDockItem(repeat, Item{Kind::Running, a}, 0, key) == Change::Invalid &&
              MoveDockItem(repeat, Item{Kind::Separator}, 0, key) == Change::Invalid &&
              MoveDockItem(repeat, Item{Kind::Launchpad}, 0, key) == Change::Invalid &&
              MoveDockItem(repeat, Item{Kind::Collection, k1}, 0, TextKey{}) == Change::Invalid &&
              MoveDockItem(repeat, Item{Kind::Collection, "g1"}, 0, key) == Change::Invalid &&
              MoveDockItem(repeat, Item{Kind::Collection, CollectionKey("missing")}, 0, key) == Change::Invalid &&
              MoveDockItem(repeat, Item{Kind::Pinned, d}, 0, key) == Change::Invalid &&
              visibleKeys(repeat) == snapshot,
              "invalid MoveDockItem inputs fail without mutating order");

        // Invalid dockCollectionSlots and lumePosition rejected by Valid/Decode.
        const std::string baseCols = R"({"version":1,"enabled":true,"frosted":false,"pinned":["C:\\SortTest\\a.exe"],"added":[],"lumePosition":0,)"
            R"("collections":[{"id":"g1","title":"One","paths":[]},{"id":"g2","title":"Two","paths":[]}],)"
            R"("dockCollections":["g1","g2"],"dockCollectionSlots":)";
        for (const auto* badSlots : {"[2,1]", "[1]", "[0,3]", "[-1,0]", R"(["0",0])", "[0,34]"})
            Check(!Decode(baseCols + badSlots + "}", reloaded, key), "invalid dockCollectionSlots rejected");
        std::string tooManySlots = "[";
        for (std::size_t i = 0; i <= MaxCollections; ++i) {
            if (i) tooManySlots += ',';
            tooManySlots += '0';
        }
        tooManySlots += ']';
        Check(!Decode(baseCols + tooManySlots + "}", reloaded, key), "oversized dockCollectionSlots rejected");
        Check(!Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"lumePosition":-1})", reloaded, key) &&
              !Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"lumePosition":33})", reloaded, key),
              "out-of-range lumePosition rejected");
        Preferences badValid = p;
        badValid.dockCollectionSlots = {2, 1};
        Check(!Valid(badValid, key), "unsorted dockCollectionSlots fails Valid");
        badValid.dockCollectionSlots = {1};
        Check(!Valid(badValid, key), "mismatched dockCollectionSlots length fails Valid");
        badValid.dockCollectionSlots = {0, badValid.pinned.size() + 2};
        Check(!Valid(badValid, key), "out-of-range dockCollectionSlots fails Valid");

        // Legacy configs without dockCollectionSlots (and without dockCollections).
        const std::string legacySlots = R"({"version":1,"enabled":true,"frosted":false,
            "pinned":["C:\\SortTest\\a.exe","C:\\SortTest\\b.exe"],"added":["C:\\SortTest\\m1.exe"],
            "lumeVisible":true,"lumePosition":1,
            "collections":[{"id":"g1","title":"One","paths":["C:\\SortTest\\m1.exe"]},
                           {"id":"g2","title":"Two","paths":["C:\\SortTest\\m2.exe"]}],
            "dockCollections":["g1","g2"]})";
        Preferences old;
        Check(Decode(legacySlots, old, key) && old.dockCollectionSlots.empty() &&
              old.dockCollections == std::vector<std::string>{"g1", "g2"} &&
              visibleKeys(old) == std::vector<std::string>{k1, k2, a, "lume", b},
              "legacy config without dockCollectionSlots places collections at leading edge");
        Check(MoveDockItem(old, Item{Kind::Collection, k2}, 3, key) == Change::Changed &&
              visibleKeys(old) == std::vector<std::string>{k1, a, "lume", k2, b} &&
              old.dockCollectionSlots == std::vector<std::size_t>{0, 2} &&
              Encode(old, encoded) && Decode(encoded, reloaded, key) &&
              reloaded.dockCollectionSlots == std::vector<std::size_t>{0, 2} &&
              visibleKeys(reloaded) == std::vector<std::string>{k1, a, "lume", k2, b},
              "moving a collection in legacy config persists dockCollectionSlots cleanly");
        Preferences noCollections;
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[]})", noCollections, key) &&
              noCollections.dockCollections.empty() && noCollections.dockCollectionSlots.empty(),
              "legacy config without dockCollections or slots loads empty");

        // Unpinning or deleting a collection never drops its files.
        Check(UnpinCollection(old, "g1") == Change::Changed &&
              old.dockCollections == std::vector<std::string>{"g2"} &&
              old.dockCollectionSlots == std::vector<std::size_t>{2} &&
              visibleKeys(old) == std::vector<std::string>{a, "lume", k2, b} &&
              FindCollection(old, "g1") != nullptr &&
              FindCollection(old, "g1")->paths == std::vector<std::string>{m1} &&
              std::find(old.added.begin(), old.added.end(), m1) != old.added.end() &&
              !LaunchpadItems({}, old.added, {}, key, key, old.collections).empty(),
              "UnpinCollection keeps collection definition and member files intact");
        Check(UnpinCollection(old, "g1") == Change::Unchanged, "unpinning twice is unchanged");
        Preferences oldEmptySlots;
        Check(Decode(legacySlots, oldEmptySlots, key) && UnpinCollection(oldEmptySlots, "g1") == Change::Changed &&
              oldEmptySlots.dockCollections == std::vector<std::string>{"g2"} &&
              oldEmptySlots.dockCollectionSlots.empty() && FindCollection(oldEmptySlots, "g1") != nullptr,
              "UnpinCollection supports legacy config with empty dockCollectionSlots");
        Preferences corrupt = oldEmptySlots;
        corrupt.dockCollectionSlots = {99};
        Check(UnpinCollection(corrupt, "g2") == Change::Invalid &&
              corrupt.dockCollections == std::vector<std::string>{"g2"},
              "UnpinCollection rejects corrupt slots without dropping binding");
        Check(ArrangeCollection(old, "g1", {}, key) == Change::Invalid &&
              FindCollection(old, "g1")->paths == std::vector<std::string>{m1},
              "ArrangeCollection rejects incomplete membership without losing files");

        Preferences del = cleanPrefs();
        del.pinned = {a, b};
        del.lumePosition = 1;
        del.lumeVisible = false;
        CreateCollection(del, "g1", "One");
        Check(AddToCollection(del, "g1", {m1, lumeExe, a}, key) == Change::Changed,
              "populate collection before delete-restore test");
        del.dockCollections = {"g1"};
        del.dockCollectionSlots = {1};
        Check(DeleteCollection(del, "g1", key, lumeExe) == Change::Changed &&
              del.collections.empty() && del.dockCollections.empty() && del.dockCollectionSlots.empty() &&
              del.lumeVisible && visibleKeys(del) == std::vector<std::string>{a, m1, "lume", b} &&
              std::find(del.added.begin(), del.added.end(), m1) != del.added.end() &&
              std::find(del.added.begin(), del.added.end(), lumeExe) != del.added.end() &&
              std::find(del.added.begin(), del.added.end(), a) != del.added.end() &&
              LaunchpadItems({}, del.added, {}, key, key, del.collections).size() == 3,
              "DeleteCollection restores members and hidden Lume in place without deleting files");

        Preferences full = cleanPrefs();
        for (std::size_t i = 0; i < MaxPinned; ++i)
            full.pinned.push_back("C:\\SortTest\\p" + std::to_string(i) + ".exe");
        CreateCollection(full, "g1", "One");
        Check(AddToCollection(full, "g1", {m1, m2}, key) == Change::Changed,
              "populate collection before full-Dock delete test");
        full.dockCollections = {"g1"};
        full.dockCollectionSlots = {2};
        Check(DeleteCollection(full, "g1", key) == Change::Changed &&
              full.collections.empty() && full.dockCollections.empty() && full.dockCollectionSlots.empty() &&
              full.pinned.size() == MaxPinned &&
              std::find(full.added.begin(), full.added.end(), m1) != full.added.end() &&
              std::find(full.added.begin(), full.added.end(), m2) != full.added.end() &&
              LaunchpadItems({}, full.added, {}, key, key, full.collections).size() == 2,
              "DeleteCollection on a full Dock keeps overflow members in launchpad");
    }
    {
        const Preferences defaults;
        Check(!defaults.summonEnabled && defaults.summonMode == SummonMode::Shortcut &&
              defaults.summonShortcutCode == 2093, "Dock summon defaults off with Win+Insert selected");
        Check(ValidSummonShortcut(0) && ValidSummonShortcut(2093) && ValidSummonShortcut(544) && ValidSummonShortcut(800),
              "Win+Insert default and custom summon shortcuts are valid");
        Check(!ValidSummonShortcut(371) && !ValidSummonShortcut(2130) && !ValidSummonShortcut(123),
              "Alt+F4, Win+R and F12 are unavailable for Dock summon");
        Preferences summon;
        summon.summonEnabled = true;
        summon.summonShortcutCode = 544;
        for (const auto mode : {SummonMode::Shortcut, SummonMode::Edge}) {
            summon.summonMode = mode;
            std::string encoded;
            Preferences reopened;
            reopened.summonMode = mode == SummonMode::Shortcut ? SummonMode::Edge : SummonMode::Shortcut;
            Check(Encode(summon, encoded) && Decode(encoded, reopened, key) && reopened.summonEnabled &&
                  reopened.summonMode == mode && reopened.summonShortcutCode == 544,
                  "both Dock summon modes preserve the enabled setting and custom shortcut");
        }
        Preferences reopened;
        reopened.summonMode = SummonMode::Edge;
        Check(Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonEnabled":true,"summonShortcutCode":544})",
                     reopened, key) && reopened.summonEnabled && reopened.summonMode == SummonMode::Shortcut &&
              reopened.summonShortcutCode == 544, "old Dock preferences retain shortcut summon without a stored mode");
        Check(!Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonMode":"unknown"})", reopened, key) &&
              !Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonMode":true})", reopened, key),
              "unknown names and non-string Dock summon modes are rejected from preferences");
        Check(!Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"summonShortcutCode":371})", reopened, key),
              "reserved Dock summon shortcut is rejected from preferences");
    }
    {
        // Inline expression evaluator, quick commands, and hotkey parser tests.
        const auto c1 = EvaluateExpression("1920*1080");
        Check(c1.valid && c1.formatted == "2073600", "EvaluateExpression multiplies integers cleanly");
        const auto c2 = EvaluateExpression("(12 + 8) / 4");
        Check(c2.valid && c2.formatted == "5", "EvaluateExpression handles parentheses and division");
        const auto c3 = EvaluateExpression("0xff + 1");
        Check(c3.valid && c3.formatted == "256", "EvaluateExpression parses hex literals");
        Check(!EvaluateExpression("hello world").valid && !EvaluateExpression("1/0").valid,
              "EvaluateExpression rejects non-expressions and division by zero");

        const auto cmds = MatchQuickCommands(">锁屏", key);
        Check(!cmds.empty() && cmds[0].id == QuickCommandId::Lock, "MatchQuickCommands matches Chinese lock command");
        const auto allCmds = MatchQuickCommands(">", key);
        Check(allCmds.size() >= 4, "MatchQuickCommands lists commands on bare '>'");

        const auto hk = ParseHotkeyString("Alt+Space");
        Check(hk.valid && (hk.modifiers & 1u) != 0 && hk.vk == 0x20, "ParseHotkeyString parses Alt+Space");
        const auto hk2 = ParseHotkeyString("Ctrl+Shift+V");
        Check(hk2.valid && (hk2.modifiers & 2u) != 0 && (hk2.modifiers & 4u) != 0 && hk2.vk == 'V',
              "ParseHotkeyString parses Ctrl+Shift+V");
        Check(!ParseHotkeyString("").valid && !ParseHotkeyString("Space").valid,
              "ParseHotkeyString rejects empty or modifierless hotkeys");
    }
    {
        Preferences tilePrefs, restoredTiles;
        std::string tileJson;
        Check(Encode(tilePrefs, tileJson) && tileJson.find("\"quickTileOrder\"") == std::string::npos &&
              Decode(tileJson, restoredTiles, key) && restoredTiles.quickTileOrder.empty(),
              "existing preferences keep the built-in quick button order");
        tilePrefs.quickTileOrder = {"vpn", "quiet", "night"};
        Check(Valid(tilePrefs, key) && Encode(tilePrefs, tileJson) && Decode(tileJson, restoredTiles, key) &&
              restoredTiles.quickTileOrder == tilePrefs.quickTileOrder, "custom quick tiles round-trip by stable ID");
        tilePrefs.quickTileOrder = {"vpn", "vpn"};
        Check(!Valid(tilePrefs, key) && !Encode(tilePrefs, tileJson), "duplicate quick buttons are rejected");
        const std::string tilePrefix = R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"quickTileOrder":)";
        for (const char* badTiles : {R"(["vpn","vpn"])", R"(["invalid"])", R"([""])", R"([12])", R"("vpn")", "null"})
            Check(!Decode(tilePrefix + badTiles + "}", restoredTiles, key), "malformed quick tile order rejected");
        tilePrefs.quickTileOrder.clear();
        for (auto tileIt = QuickTileIds.rbegin(); tileIt != QuickTileIds.rend(); ++tileIt) tilePrefs.quickTileOrder.emplace_back(*tileIt);
        Check(Encode(tilePrefs, tileJson) && Decode(tileJson, restoredTiles, key) && restoredTiles.quickTileOrder == tilePrefs.quickTileOrder,
              "both shortcut pages persist as one permutation");
    }
    {
        auto makeTrayKey = [](unsigned index) {
            constexpr char hex[] = "0123456789abcdef";
            std::string id = "tray:v1:";
            id.append(29, '0');
            id.push_back(hex[(index >> 8) & 0xf]);
            id.push_back(hex[(index >> 4) & 0xf]);
            id.push_back(hex[index & 0xf]);
            return id;
        };
        const std::string t1 = makeTrayKey(1), t2 = makeTrayKey(2), t3 = makeTrayKey(3);
        Check(MaxTrayOrder == 512, "MaxTrayOrder is 512");
        Preferences tray;
        tray.enabled = true;
        tray.iconScale = 90;
        tray.pinned = {"C:\\Apps\\Keep.exe"};
        tray.trayOrder = {t2, t3, t1};
        std::string encoded;
        Preferences reopened;
        Check(Valid(tray, key) && Encode(tray, encoded) &&
              encoded.find("\"trayOrder\"") != std::string::npos &&
              encoded.find("\"trayPins\"") == std::string::npos &&
              Decode(encoded, reopened, key) && reopened.trayOrder == tray.trayOrder &&
              reopened.enabled && reopened.iconScale == 90 && reopened.pinned == tray.pinned,
              "trayOrder round-trips in saved order alongside normal preferences without writing trayPins");
        Preferences emptyOrder;
        Check(Encode(emptyOrder, encoded) &&
              encoded.find("\"trayOrder\"") == std::string::npos &&
              encoded.find("\"trayPins\"") == std::string::npos &&
              Decode(encoded, reopened, key) && reopened.trayOrder.empty(),
              "empty trayOrder omits both trayOrder and trayPins when encoded");
        const std::string legacy = R"({"version":1,"enabled":true,"frosted":false,"iconScale":88,
            "pinned":["C:\\Apps\\Legacy.exe"],"added":[],"trayPins":[")" + t3 + R"(",")" + t1 + R"("]})";
        Check(Decode(legacy, reopened, key) &&
              reopened.trayOrder == std::vector<std::string>{t3, t1} &&
              reopened.enabled && reopened.iconScale == 88 &&
              reopened.pinned == std::vector<std::string>{"C:\\Apps\\Legacy.exe"},
              "legacy trayPins initializes trayOrder while preserving other preferences");
        Check(Encode(reopened, encoded) &&
              encoded.find("\"trayOrder\"") != std::string::npos &&
              encoded.find("\"trayPins\"") == std::string::npos,
              "re-encoding migrated legacy trayPins writes only trayOrder");
        const std::string both = R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],
            "trayOrder":[")" + t1 + R"("],"trayPins":[")" + t2 + R"("]})";
        Check(!Decode(both, reopened, key), "Decode rejects JSON containing both trayOrder and trayPins");
        Check(Decode(R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[]})", reopened, key) &&
              reopened.trayOrder.empty(), "legacy preferences without trayOrder or trayPins load empty");
        for (const auto* badKey : {"", "WeChat", "C:\\Apps\\app.exe", "tray:v1:", "tray:v1:0123",
                                   "tray:v1:0000000000000000000000000000000A",
                                   "tray:v2:00000000000000000000000000000001"}) {
            Preferences rejected;
            rejected.trayOrder = {badKey};
            Check(!Valid(rejected, key) && !Encode(rejected, encoded),
                  "Valid and Encode reject empty, plaintext, path, and malformed trayOrder entries");
        }
        const std::string prefix = R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[],"trayOrder":)";
        Check(!Decode(prefix + R"("bad"})", reopened, key) &&
              !Decode(prefix + R"([123]})", reopened, key) &&
              !Decode(prefix + R"(["WeChat"]})", reopened, key) &&
              !Decode(prefix + R"(["C:\\Apps\\app.exe"]})", reopened, key) &&
              !Decode(prefix + "[\"" + t1 + "\",\"" + t1 + "\"]}", reopened, key),
              "Decode rejects non-array, non-string, plaintext, path, and duplicate trayOrder");
        Preferences limit;
        std::string exactMax = "[";
        for (unsigned i = 0; i < MaxTrayOrder; ++i) {
            const auto k = makeTrayKey(i);
            limit.trayOrder.push_back(k);
            if (i) exactMax += ',';
            exactMax += '"' + k + '"';
        }
        exactMax += ']';
        Check(Valid(limit, key) && Encode(limit, encoded) &&
              Decode(prefix + exactMax + "}", reopened, key) && reopened.trayOrder == limit.trayOrder,
              "trayOrder accepts MaxTrayOrder (512) unique keys");
        limit.trayOrder.push_back(makeTrayKey(MaxTrayOrder));
        Check(!Valid(limit, key) && !Encode(limit, encoded), "Valid and Encode reject more than MaxTrayOrder entries");
        const std::string tooMany = exactMax.substr(0, exactMax.size() - 1) + ",\"" + makeTrayKey(MaxTrayOrder) + "\"]";
        Check(!Decode(prefix + tooMany + "}", reopened, key), "Decode rejects more than MaxTrayOrder entries");
    }
    {
        Check(MaxStartPins == 512 && MaxStartPinIdLength == 2048, "Start pin limits match spec");
        Preferences defaults;
        Check(defaults.startMenuUsesSmooth && !defaults.startMenuUsesLaunchpad &&
              defaults.startPins.empty() && defaults.startHiddenPins.empty(),
              "Start defaults to Smooth with empty pin and hidden lists");
        std::string encoded;
        Preferences reopened;
        Check(Encode(defaults, encoded) &&
              encoded.find("\"startMenuUsesSmooth\"") == std::string::npos &&
              encoded.find("\"startPins\"") == std::string::npos &&
              encoded.find("\"startHiddenPins\"") == std::string::npos,
              "default Smooth mode and empty Start pin lists are omitted when encoded");

        // Legacy configs without new keys default to Smooth; launchpad remains readable.
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[]})", reopened, key) &&
              reopened.startMenuUsesSmooth && !reopened.startMenuUsesLaunchpad &&
              reopened.startPins.empty() && reopened.startHiddenPins.empty(),
              "legacy config without startMenuUsesSmooth defaults to Smooth");
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"startMenuUsesLaunchpad":true})",
                     reopened, key) &&
              reopened.startMenuUsesLaunchpad && reopened.startMenuUsesSmooth,
              "legacy launchpad flag remains preserved alongside default smooth flag");

        Preferences windowsMode;
        windowsMode.startMenuUsesSmooth = false;
        windowsMode.startPins = {L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", L"App:示例😀"};
        windowsMode.startHiddenPins = {L"Microsoft.WindowsStore_8wekyb3d8bbwe!App"};
        Check(Valid(windowsMode, key) && Encode(windowsMode, encoded) &&
              encoded.find("\"startMenuUsesSmooth\":false") != std::string::npos &&
              encoded.find("\"startPins\"") != std::string::npos &&
              encoded.find("\"startHiddenPins\"") != std::string::npos &&
              Decode(encoded, reopened, key) && !reopened.startMenuUsesSmooth &&
              reopened.startPins == windowsMode.startPins &&
              reopened.startHiddenPins == windowsMode.startHiddenPins,
              "explicit Windows Start mode and Unicode Start pin lists round-trip");

        for (const auto* badBool : {"0", "1", "\"false\"", "null", "[]", "{}"}) {
            Check(!Decode(std::string(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"startMenuUsesSmooth":)") +
                          badBool + "}", reopened, key),
                  "startMenuUsesSmooth rejects non-boolean values");
        }

        // Duplicate, overlapping, empty, control-char, and oversized Start pin IDs are rejected.
        Preferences dup;
        dup.startPins = {L"a", L"a"};
        Check(!Valid(dup, key) && !Encode(dup, encoded), "duplicate startPins rejected");
        Preferences overlap;
        overlap.startPins = {L"shared.app"};
        overlap.startHiddenPins = {L"shared.app"};
        Check(!Valid(overlap, key) && !Encode(overlap, encoded), "overlapping startPins and startHiddenPins rejected");
        Check(!Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"startPins":["x"],"startHiddenPins":["x"]})",
                      reopened, key),
              "Decode rejects overlapping Start pin lists");
        for (const std::wstring badId : {std::wstring{}, std::wstring(L"a\nb"), std::wstring(L"a\x7f" L"b"),
                                         std::wstring(MaxStartPinIdLength + 1, L'a')}) {
            Preferences invalidId;
            invalidId.startPins = {badId};
            Check(!Valid(invalidId, key) && !Encode(invalidId, encoded), "invalid Start pin ID rejected");
        }
        Preferences exactIdLen;
        exactIdLen.startPins = {std::wstring(MaxStartPinIdLength, L'a')};
        Check(Valid(exactIdLen, key) && Encode(exactIdLen, encoded) &&
              Decode(encoded, reopened, key) && reopened.startPins == exactIdLen.startPins,
              "max-length Start pin ID round-trips");

        Preferences exactCount;
        for (std::size_t i = 0; i < MaxStartPins; ++i)
            exactCount.startPins.push_back(L"app." + std::to_wstring(i));
        Check(Valid(exactCount, key) && Encode(exactCount, encoded) &&
              Decode(encoded, reopened, key) && reopened.startPins.size() == MaxStartPins,
              "startPins accepts MaxStartPins (512) unique IDs");
        exactCount.startPins.push_back(L"app.overflow");
        Check(!Valid(exactCount, key) && !Encode(exactCount, encoded),
              "startPins rejects more than MaxStartPins entries");
        Check(!Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"startPins":["ok\u0007bad"]})",
                      reopened, key) &&
              !Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"startPins":[""]})",
                      reopened, key) &&
              !Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"startPins":[123]})",
                      reopened, key),
              "Decode rejects empty, control-char, and non-string Start pin IDs");
    }
    {
        // AddToLaunchpad: desktop/added/collection dedup, restore removed desktop, atomicity, pinned untouched.
        const std::vector<std::string> desktop{"C:\\Desktop\\App.exe", "C:\\Desktop\\Hidden.exe"};
        Preferences lp;
        lp.pinned = {"C:\\Pinned\\DockOnly.exe"};
        lp.added = {"C:\\Extra\\Tool.exe"};
        lp.removed = {"C:\\Desktop\\Hidden.exe"};
        Check(CreateCollection(lp, "col1", "工具") == Change::Changed &&
              AddToCollection(lp, "col1", {"C:\\Col\\InFolder.exe"}, key) == Change::Changed,
              "AddToLaunchpad setup collection");
        const auto pinnedBefore = lp.pinned;
        Check(AddToLaunchpad(lp, {"c:/desktop/app.exe", "C:\\Extra\\tool.exe", "c:\\col\\infolder.exe"},
                             desktop, key) == Change::Unchanged &&
              lp.added.size() == 2 && lp.pinned == pinnedBefore,
              "AddToLaunchpad skips desktop, added, and collection members without consuming slots");
        Check(AddToLaunchpad(lp, {"C:\\Desktop\\App.exe"}, desktop, nullptr) == Change::Invalid,
              "AddToLaunchpad rejects null pathKey");
        // Original Add keeps its previous semantics (still records desktop path in added).
        Preferences legacyAdd;
        Check(Add(legacyAdd, {"C:\\Desktop\\App.exe"}, key) == Change::Changed &&
              legacyAdd.added == std::vector<std::string>{"C:\\Desktop\\App.exe"},
              "original Add semantics remain unchanged");
        // Restoring a removed desktop item works even when added is at MaxAdded.
        Preferences full;
        full.pinned = {"C:\\Pinned\\Keep.exe"};
        full.removed = {"C:\\Desktop\\Hidden.exe"};
        for (std::size_t i = 0; i < MaxAdded; ++i)
            full.added.push_back("C:\\Full\\" + std::to_string(i) + ".exe");
        Check(AddToLaunchpad(full, {"c:/desktop/hidden.exe"}, desktop, key) == Change::Changed &&
              full.removed.empty() && full.added.size() == MaxAdded &&
              full.pinned == std::vector<std::string>{"C:\\Pinned\\Keep.exe"},
              "AddToLaunchpad restores removed desktop item at MaxAdded without using a slot");
        // Atomic rollback on Limit or Invalid (even after an earlier restore or new path in the batch).
        Preferences atomic;
        atomic.removed = {"C:\\Desktop\\Hidden.exe"};
        for (std::size_t i = 0; i < MaxAdded - 1; ++i)
            atomic.added.push_back("C:\\Atom\\" + std::to_string(i) + ".exe");
        const auto atomicAdded = atomic.added;
        const auto atomicRemoved = atomic.removed;
        Check(AddToLaunchpad(atomic, {"C:\\Desktop\\Hidden.exe", "C:\\New\\One.exe", "C:\\New\\Two.exe"},
                             desktop, key) == Change::Limit &&
              atomic.added == atomicAdded && atomic.removed == atomicRemoved,
              "AddToLaunchpad is atomic on Limit");
        Check(AddToLaunchpad(atomic, {"C:\\Desktop\\Hidden.exe", "C:\\New\\One.exe", "relative\\bad.exe"},
                             desktop, key) == Change::Invalid &&
              atomic.added == atomicAdded && atomic.removed == atomicRemoved,
              "AddToLaunchpad is atomic on Invalid");
        // Batch deduplication and pinned path independence.
        Check(AddToLaunchpad(atomic, {"C:\\Pinned\\DockOnly.exe", "c:/pinned/dockonly.exe"},
                             desktop, key) == Change::Changed &&
              atomic.added.size() == MaxAdded && atomic.pinned.empty(),
              "AddToLaunchpad deduplicates batch and treats pinned items independently");
    }
    {
        // Custom categories: independent of collections, multi-category membership, strict persistence.
        Check(MaxCategories == 32 && MaxCategoryPaths == MaxAdded, "category limits match spec");
        Preferences defaults;
        std::string encoded;
        Preferences reopened;
        Check(!defaults.categoriesEnabled && defaults.categories.empty(),
              "categories default to disabled and empty");
        Check(Encode(defaults, encoded) &&
              encoded.find("\"categoriesEnabled\"") == std::string::npos &&
              encoded.find("\"categories\"") == std::string::npos,
              "default categories fields are omitted when encoded");
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[]})",
                     reopened, key) &&
              !reopened.categoriesEnabled && reopened.categories.empty(),
              "legacy config without categories defaults to disabled and empty");

        Preferences cats;
        cats.added = {"C:\\Apps\\Code.exe", "C:\\Apps\\Note.exe"};
        cats.pinned = {"C:\\Apps\\Code.exe"};
        Check(CreateCollection(cats, "dev", "收纳开发") == Change::Changed &&
              AddToCollection(cats, "dev", {"C:\\Apps\\InCol.exe"}, key) == Change::Changed,
              "category test setup collection");
        Check(SetCategoriesEnabled(cats, false) == Change::Unchanged &&
              SetCategoriesEnabled(cats, true) == Change::Changed && cats.categoriesEnabled &&
              SetCategoriesEnabled(cats, true) == Change::Unchanged,
              "SetCategoriesEnabled toggles cleanly");
        Check(CreateCategory(cats, "dev", "开发工具") == Change::Changed &&
              CreateCategory(cats, "office", "常用办公") == Change::Changed &&
              CreateCategory(cats, "empty", "空分类") == Change::Changed,
              "CreateCategory supports Chinese titles, empty categories, and collection-independent IDs");
        Check(CreateCategory(cats, "dev", "重复") == Change::Invalid &&
              CreateCategory(cats, "bad id", "标题") == Change::Invalid &&
              CreateCategory(cats, "blank", "   ") == Change::Invalid,
              "CreateCategory rejects duplicate ID, invalid ID, and blank title");
        Check(FindCategory(cats, "dev") != nullptr && FindCategory(cats, "dev")->title == "开发工具" &&
              FindCategory(cats, "missing") == nullptr,
              "FindCategory looks up by ID");
        Check(RenameCategory(cats, "office", "常用办公") == Change::Unchanged &&
              RenameCategory(cats, "office", "办公套件") == Change::Changed &&
              RenameCategory(cats, "office", "") == Change::Invalid &&
              RenameCategory(cats, "missing", "有效") == Change::Invalid,
              "RenameCategory validates title and ID");
        // Multi-category membership, dedup by pathKey, collection member allowed, non-local keys rejected.
        Check(SetCategoryItem(cats, "dev", "C:\\Apps\\Code.exe", true, key) == Change::Changed &&
              SetCategoryItem(cats, "dev", "c:/apps/code.exe", true, key) == Change::Unchanged &&
              SetCategoryItem(cats, "office", "C:\\Apps\\Code.exe", true, key) == Change::Changed &&
              SetCategoryItem(cats, "dev", "C:\\Apps\\InCol.exe", true, key) == Change::Changed &&
              FindCategory(cats, "dev")->paths.size() == 2 &&
              FindCategory(cats, "office")->paths.size() == 1,
              "SetCategoryItem allows multi-category and collection members with pathKey dedup");
        Check(SetCategoryItem(cats, "dev", "collection:dev", true, key) == Change::Invalid &&
              SetCategoryItem(cats, "dev", "command:lock", true, key) == Change::Invalid &&
              SetCategoryItem(cats, "dev", "relative\\a.exe", true, key) == Change::Invalid &&
              SetCategoryItem(cats, "missing", "C:\\Apps\\Code.exe", true, key) == Change::Invalid &&
              SetCategoryItem(cats, "dev", "C:\\Apps\\Code.exe", true, nullptr) == Change::Invalid,
              "SetCategoryItem rejects non-local keys, missing ID, and null pathKey");
        // Ordering by complete unique ID list.
        Check(ArrangeCategories(cats, {"dev", "office", "empty"}) == Change::Unchanged &&
              ArrangeCategories(cats, {"office", "empty", "dev"}) == Change::Changed &&
              cats.categories[0].id == "office" && cats.categories[2].id == "dev",
              "ArrangeCategories reorders by complete ID list");
        Check(ArrangeCategories(cats, {"office", "dev"}) == Change::Invalid &&
              ArrangeCategories(cats, {"office", "office", "dev"}) == Change::Invalid &&
              ArrangeCategories(cats, {"office", "unknown", "dev"}) == Change::Invalid &&
              cats.categories[0].id == "office",
              "ArrangeCategories rejects incomplete, duplicate, and unknown IDs atomically");
        // Round-trip enabled, and verify disabling preserves categories.
        Check(Valid(cats, key) && Encode(cats, encoded) &&
              encoded.find("\"categoriesEnabled\":true") != std::string::npos &&
              encoded.find("\"categories\"") != std::string::npos &&
              Decode(encoded, reopened, key) && reopened.categoriesEnabled &&
              reopened.categories.size() == 3 &&
              reopened.categories[0].id == "office" &&
              reopened.categories[0].title == "办公套件" &&
              reopened.categories[1].paths.empty() &&
              reopened.categories[2].paths.size() == 2,
              "enabled categories with Chinese titles, empty group, and shared path round-trip");
        Check(SetCategoriesEnabled(cats, false) == Change::Changed &&
              Encode(cats, encoded) &&
              encoded.find("\"categoriesEnabled\"") == std::string::npos &&
              encoded.find("\"categories\"") != std::string::npos &&
              Decode(encoded, reopened, key) && !reopened.categoriesEnabled &&
              reopened.categories.size() == 3 && reopened.categories[2].paths.size() == 2,
              "disabling categories omits flag while preserving configured categories");
        // Removing one item affects only that category; pruning drops stale refs across all categories.
        Check(SetCategoryItem(cats, "office", "c:\\apps\\CODE.EXE", false, key) == Change::Changed &&
              SetCategoryItem(cats, "office", "C:\\Apps\\Code.exe", false, key) == Change::Unchanged &&
              FindCategory(cats, "dev")->paths.size() == 2 &&
              FindCategory(cats, "office")->paths.empty(),
              "SetCategoryItem removes from target category only");
        Check(SetCategoryItem(cats, "office", "C:\\Apps\\Gone.exe", true, key) == Change::Changed &&
              PruneCategoryPaths(cats, {"c:\\apps\\code.exe", "collection:dev", "command:lock"}, key) == Change::Changed &&
              PruneCategoryPaths(cats, {"c:\\apps\\code.exe"}, key) == Change::Unchanged &&
              FindCategory(cats, "dev")->paths == std::vector<std::string>{"C:\\Apps\\Code.exe"} &&
              FindCategory(cats, "office")->paths.empty() &&
              FindCategory(cats, "empty") != nullptr,
              "PruneCategoryPaths removes stale refs, ignores non-local keys, and keeps empty categories");
        Check(PruneCategoryPaths(cats, {}, nullptr) == Change::Invalid,
              "PruneCategoryPaths rejects null pathKey");
        Preferences detached;
        detached.pinned = detached.added = {"C:\\Apps\\Code.exe"};
        detached.categories = {{"dev","Dev",detached.added},{"tools","Tools",detached.added}};
        Check(RemoveFromLaunchpad(detached, "c:\\apps\\code.exe", {}, key) == Change::Changed &&
              detached.categories[0].paths.empty() && detached.categories[1].paths.empty() &&
              detached.pinned.size() == 1 && detached.added.empty(),
              "explicit app removal leaves no dangling category rows and keeps pin");
        Check(CreateCategory(detached, "ctrl", "a\nb") == Change::Invalid &&
              RenameCategory(detached, "tools", "tools ") == Change::Invalid,
              "malformed category labels cannot poison the settings snapshot");
        // Deleting a category unbinds only and leaves collections/added/pinned intact.
        const auto savedAdded = cats.added;
        const auto savedPinned = cats.pinned;
        const auto savedCollections = cats.collections.size();
        Check(DeleteCategory(cats, "office") == Change::Changed &&
              DeleteCategory(cats, "office") == Change::Unchanged &&
              cats.categories.size() == 2 &&
              cats.added == savedAdded && cats.pinned == savedPinned &&
              cats.collections.size() == savedCollections,
              "DeleteCategory unbinds only without touching files, pins, or collections");
        // Limits and strict decoding checks.
        Preferences catLimit;
        for (std::size_t i = 0; i < MaxCategories; ++i)
            Check(CreateCategory(catLimit, "c" + std::to_string(i), "类" + std::to_string(i)) == Change::Changed,
                  "create category within MaxCategories");
        Check(CreateCategory(catLimit, "overflow", "超限") == Change::Limit &&
              Valid(catLimit, key) && Encode(catLimit, encoded),
              "MaxCategories limit enforced");
        catLimit.categories.push_back({"overflow", "超限", {}});
        Check(!Valid(catLimit, key) && !Encode(catLimit, encoded),
              "Valid and Encode reject more than MaxCategories");
        Preferences pathLimit;
        Check(CreateCategory(pathLimit, "many", "满") == Change::Changed, "create path-limit category");
        for (std::size_t i = 0; i < MaxCategoryPaths; ++i)
            Check(SetCategoryItem(pathLimit, "many", "C:\\Many\\" + std::to_string(i) + ".exe", true, key) == Change::Changed,
                  "add category item within MaxCategoryPaths");
        Check(SetCategoryItem(pathLimit, "many", "C:\\Many\\overflow.exe", true, key) == Change::Limit &&
              Valid(pathLimit, key) && Encode(pathLimit, encoded),
              "MaxCategoryPaths limit enforced");
        pathLimit.categories[0].paths.push_back("C:\\Many\\overflow.exe");
        Check(!Valid(pathLimit, key) && !Encode(pathLimit, encoded),
              "Valid and Encode reject more than MaxCategoryPaths");
        Check(!Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"categoriesEnabled":"yes"})",
                      reopened, key) &&
              !Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"categories":{}})",
                      reopened, key) &&
              !Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"categories":[{"id":"a","title":"甲","paths":["C:\\A.exe","c:\\a.exe"]}]})",
                      reopened, key) &&
              !Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"categories":[{"id":"a","title":"甲","paths":[]},{"id":"a","title":"乙","paths":[]}]})",
                      reopened, key) &&
              !Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"categories":[{"id":"a","title":"甲","paths":["C:/A.exe"]}]})",
                      reopened, key),
              "Decode rejects invalid categoriesEnabled type, shape, duplicate ID/pathKey, and unnormalized path");
    }
    {
        // Status capsule visibility switches: defaults, omission, legacy showStatusDate, validation, and DockItemsFor.
        Preferences defaults;
        std::string encoded;
        Preferences reopened;
        Check(defaults.showStatusCapsule && defaults.showStatusUsage && !defaults.showStatusDate.has_value() &&
              StatusDate(defaults) && defaults.showStatusBatteryPercent && defaults.showImeBadge &&
              defaults.showTrayBadge && defaults.showClockBadge,
              "status capsule switches default to enabled with unset showStatusDate");
        Check(Encode(defaults, encoded), "default status capsule prefs encode");
        for (const auto* field : {"\"showStatusCapsule\"", "\"showStatusUsage\"", "\"showStatusDate\"",
                                  "\"showStatusBatteryPercent\"", "\"showImeBadge\"", "\"showTrayBadge\"", "\"showClockBadge\""})
            Check(encoded.find(field) == std::string::npos, "default status capsule fields are omitted on encode");

        // Legacy config without showStatusDate inherits showClock.
        Check(Decode(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],"showClock":false})",
                     reopened, key) &&
              !reopened.showClock && !reopened.showStatusDate.has_value() && !StatusDate(reopened) &&
              reopened.showStatusCapsule && reopened.showStatusUsage && reopened.showStatusBatteryPercent &&
              reopened.showImeBadge && reopened.showTrayBadge && reopened.showClockBadge,
              "legacy config without showStatusDate follows showClock=false");
        const auto legacyItems = DockItemsFor(reopened, {}, {}, key);
        Check(std::none_of(legacyItems.begin(), legacyItems.end(), [](const Item& item) { return item.kind == Kind::Clock; }),
              "legacy showClock=false without showStatusDate emits no Clock item");

        // Round-trip explicit false flags and independent showStatusDate.
        Preferences custom;
        custom.showStatusCapsule = false;
        custom.showStatusUsage = false;
        custom.showClock = false;
        custom.showStatusDate = true;
        custom.showStatusBatteryPercent = false;
        custom.showImeBadge = false;
        custom.showTrayBadge = false;
        custom.showClockBadge = false;
        Check(Encode(custom, encoded) && Decode(encoded, reopened, key) &&
              !reopened.showStatusCapsule && !reopened.showStatusUsage && !reopened.showClock &&
              reopened.showStatusDate.has_value() && *reopened.showStatusDate && StatusDate(reopened) &&
              !reopened.showStatusBatteryPercent && !reopened.showImeBadge &&
              !reopened.showTrayBadge && !reopened.showClockBadge,
              "status capsule switches and explicit showStatusDate=true round-trip");
        custom.showClock = true;
        custom.showStatusDate = false;
        Check(Encode(custom, encoded) && Decode(encoded, reopened, key) &&
              reopened.showClock && reopened.showStatusDate.has_value() && !*reopened.showStatusDate && !StatusDate(reopened),
              "explicit showStatusDate=false round-trips independently of showClock=true");

        // Strict boolean rejection for all 7 keys.
        for (const auto* field : {"showStatusCapsule", "showStatusUsage", "showStatusDate",
                                  "showStatusBatteryPercent", "showImeBadge", "showTrayBadge", "showClockBadge"}) {
            for (const auto* bad : {"\"true\"", "\"false\"", "0", "1", "null", "[]", "{}"}) {
                Check(!Decode(std::string(R"({"version":1,"enabled":true,"frosted":false,"pinned":[],"added":[],")") +
                              field + "\":" + bad + "}", reopened, key),
                      "Decode rejects non-boolean status capsule switch values");
            }
        }

        // Master switch off: zero right-side items, zero trailing separator, sub-prefs & shortcut preserved.
        Preferences hidden;
        hidden.pinned = {"C:\\Apps\\One.exe"};
        hidden.summonEnabled = true;
        hidden.summonShortcutCode = 2093;
        hidden.controlCenter = true;
        hidden.showStatusCapsule = false;
        const auto hiddenItems = DockItemsFor(hidden, {}, {}, key);
        Check(std::none_of(hiddenItems.begin(), hiddenItems.end(), [](const Item& item) { return IsSystemRightItem(item.kind); }) &&
              (hiddenItems.empty() || hiddenItems.back().kind != Kind::Separator) &&
              hidden.summonEnabled && hidden.summonShortcutCode == 2093 && hidden.showStatusNetwork && hidden.showClock,
              "showStatusCapsule=false removes all right-side items and separator while keeping prefs and shortcut");

        // Independent date/time combinations.
        auto clockOnly = [] {
            Preferences p;
            p.controlCenter = false;
            p.showNotificationArea = false;
            p.showStatusNetwork = false;
            p.showStatusVolume = false;
            p.showStatusBattery = false;
            p.showImeIndicator = false;
            p.showStatusUsage = false;
            p.showClock = false;
            p.showStatusDate = false;
            return p;
        };
        auto hasClock = [&](const Preferences& p) {
            const auto out = DockItemsFor(p, {}, {}, key);
            return std::any_of(out.begin(), out.end(), [](const Item& item) { return item.kind == Kind::Clock; });
        };
        {
            auto dateOnly = clockOnly();
            dateOnly.showStatusDate = true;
            Check(hasClock(dateOnly), "showStatusDate=true alone emits Kind::Clock");
            auto timeOnly = clockOnly();
            timeOnly.showClock = true;
            timeOnly.showStatusDate = false;
            Check(hasClock(timeOnly), "showClock=true alone emits Kind::Clock");
            auto neither = clockOnly();
            Check(!hasClock(neither), "both showClock=false and showStatusDate=false omit Kind::Clock");
            // All indicators off with controlCenter=true keeps fallback gear.
            auto gearFallback = clockOnly();
            gearFallback.controlCenter = true;
            const auto gearItems = DockItemsFor(gearFallback, {}, {}, key);
            Check(std::count_if(gearItems.begin(), gearItems.end(), [](const Item& item) { return item.kind == Kind::SystemTray; }) == 1,
                  "controlCenter=true keeps SystemTray fallback gear when all indicators are off");
            // All indicators off, controlCenter=false, showStatusUsage=true emits no fake gear or trailing separator.
            auto usageOnly = clockOnly();
            usageOnly.showStatusUsage = true;
            const auto usageItems = DockItemsFor(usageOnly, {}, {}, key);
            Check(std::none_of(usageItems.begin(), usageItems.end(), [](const Item& item) { return IsSystemRightItem(item.kind); }) &&
                  (usageItems.empty() || usageItems.back().kind != Kind::Separator),
                  "usage-only prefs add no fake gear or trailing separator in dock model");
        }
    }
    {
        auto entry = [](std::string path, std::string name, EntryKind kind = EntryKind::File, bool collection = false) {
            Entry e;
            e.path = std::move(path);
            e.name = std::move(name);
            e.kind = kind;
            e.collection = collection;
            return e;
        };
        // Core tools & bilingual categories.
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Orca.lnk)", "Orca")) == AppGroup::Development,
              "Orca classifies as Development");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Antigravity.lnk)", "Antigravity")) == AppGroup::Development,
              "Antigravity classifies as Development");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Codex.lnk)", "Codex")) == AppGroup::Development,
              "Codex classifies as Development");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\VS Code.lnk)", "Visual Studio Code")) == AppGroup::Development,
              "VS Code classifies as Development");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Users\u\AppData\Local\Programs\Microsoft VS Code\Code.exe)", "Code")) == AppGroup::Development,
              "exact Code.exe inside Microsoft VS Code classifies as Development");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Notepad++.lnk)", "Notepad++")) == AppGroup::Development,
              "Notepad++ classifies as Development instead of Utilities");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Notepad.lnk)", u8"记事本")) == AppGroup::Utilities,
              "Notepad classifies as Utilities");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\WeChat.lnk)", u8"微信")) == AppGroup::Chat,
              "WeChat classifies as Chat");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QQ.lnk)", u8"腾讯QQ")) == AppGroup::Chat,
              "QQ with Chinese prefix classifies as Chat");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QQMusic.lnk)", u8"QQ音乐")) == AppGroup::Media,
              "QQMusic overrides Chat and classifies as Media");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QQBrowser.lnk)", u8"QQ浏览器")) == AppGroup::Browser,
              "QQBrowser overrides Chat and classifies as Browser");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QQMail.lnk)", u8"QQ邮箱")) == AppGroup::Office,
              "QQMail overrides Chat and classifies as Office");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QQLive.lnk)", u8"QQ影音")) == AppGroup::Media,
              "QQ影音 classifies as Media");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\CloudMusic.lnk)", u8"网易云音乐")) == AppGroup::Media,
              "网易云音乐 classifies as Media");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QQGame.lnk)", u8"QQ游戏")) == AppGroup::Games,
              "QQ游戏 overrides Chat and classifies as Games");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Steam.lnk)", "Steam")) == AppGroup::Games,
              "Steam classifies as Games");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Dota 2.url)", "Dota 2")) == AppGroup::Games,
              "Dota 2 .url shortcut classifies as Games");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Games\Steam\steamapps\common\Indie\launch.exe)", "Indie")) == AppGroup::Games,
              "explicit steamapps directory marker classifies as Games");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Microsoft Edge.lnk)", "Microsoft Edge")) == AppGroup::Browser,
              "Microsoft Edge classifies as Browser");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe)", "Work")) == AppGroup::Browser,
              "msedge explicit path classifies as Browser");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Edge.url)", "Edge")) == AppGroup::Browser,
              "exact Edge.url classifies as Browser");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Edge.exe)", "My Browser")) == AppGroup::Browser,
              "exact Edge.exe stem classifies as Browser");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Windows\explorer.exe)", "My Files")) == AppGroup::Files,
              "exact explorer.exe stem classifies as Files");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Microsoft Office.lnk)", "Office")) == AppGroup::Office,
              "Office classifies as Office");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Photoshop.lnk)", "Photoshop")) == AppGroup::Creative,
              "Photoshop classifies as Creative");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\CapCut.lnk)", u8"剪映专业版")) == AppGroup::Creative,
              "CapCut/剪映 classifies as Creative");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\7-Zip.lnk)", "7-Zip")) == AppGroup::Utilities,
              "7-Zip classifies as Utilities");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QuarkDrive.lnk)", u8"夸克网盘")) == AppGroup::Files,
              "夸克网盘 classifies as Files instead of Browser");

        // False-positive regressions: edge/qq/code/word/excel/steam/git/line/origin/everything.
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Knowledge.exe)", "Knowledge")) == AppGroup::Other,
              "Knowledge must not match edge");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Ledger.exe)", "Ledger")) == AppGroup::Other,
              "Ledger must not match edge");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Edgeworth.exe)", "Edgeworth")) == AppGroup::Other,
              "Edgeworth must not match edge");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Edge Case.lnk)", "Edge Case")) == AppGroup::Other,
              "Edge Case must not match edge");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\QQLookup.exe)", "QQLookup")) == AppGroup::Other,
              "QQLookup must not match qq");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\ABQQ.exe)", "ABQQ")) == AppGroup::Other,
              "ABQQ must not match qq");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Codec.exe)", "Codec")) == AppGroup::Other,
              "Codec must not match code");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Barcode.exe)", "Barcode Studio")) == AppGroup::Other,
              "Barcode must not match code");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\QR Code.lnk)", "QR Code Generator")) == AppGroup::Other,
              "QR Code Generator must not match code");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Unicode.exe)", "Unicode Helper")) == AppGroup::Other,
              "Unicode Helper must not match code");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Password.exe)", "Password")) == AppGroup::Other,
              "Password must not match word");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\WordPress.lnk)", "WordPress")) == AppGroup::Other,
              "WordPress must not match word");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Excellent.exe)", "Excellent")) == AppGroup::Other,
              "Excellent must not match excel");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Steamer.exe)", "Steamer")) == AppGroup::Other,
              "Steamer must not match steam");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\DigitalClock.exe)", "DigitalClock")) == AppGroup::Other,
              "DigitalClock must not match git");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Pipeline.exe)", "Pipeline")) == AppGroup::Other,
              "Pipeline must not match line");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\Original.exe)", "Original")) == AppGroup::Other,
              "Original must not match origin");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Tools\EverythingElse.exe)", "EverythingElse")) == AppGroup::Other,
              "EverythingElse must not match everything");

        // Documents/archives beat app keywords; non-file EntryKinds return Other.
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\VS Code Guide.pdf)", "VS Code Guide")) == AppGroup::Files,
              "PDF named after VS Code classifies as Files");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Edge Spec.docx)", "Edge Spec")) == AppGroup::Files,
              "DOCX named after Edge classifies as Files");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Steam Receipt.xlsx)", "Steam Receipt")) == AppGroup::Files,
              "XLSX named after Steam classifies as Files");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\QQ Backup.zip)", u8"QQ 备份")) == AppGroup::Files,
              "ZIP named after QQ classifies as Files");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\report.docx.lnk)", "report.docx")) == AppGroup::Files,
              ".lnk targeting a document classifies as Files");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\track.flac.lnk)", "track.flac")) == AppGroup::Files,
              ".lnk targeting a .flac media file classifies as Files");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\WeChat.txt)", u8"微信聊天记录.txt")) == AppGroup::Files,
              "TXT file named after WeChat classifies as Files");
        Check(ClassifyLaunchpadEntry(entry("", "")) == AppGroup::Other,
              "empty entry classifies as Other");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\Mystery.exe)", "Mystery")) == AppGroup::Other,
              "unknown app classifies as Other");
        Check(ClassifyLaunchpadEntry(entry(R"(C:\Desktop\UnknownSite.url)", "UnknownSite")) == AppGroup::Other,
              "unknown .url classifies as Other");
        Check(ClassifyLaunchpadEntry(entry("collection:c1", "Steam", EntryKind::Collection, true)) == AppGroup::Other,
              "Collection entry classifies as Other");
        Check(ClassifyLaunchpadEntry(entry("", "Edge", EntryKind::Window)) == AppGroup::Other,
              "Window entry classifies as Other");
        Check(ClassifyLaunchpadEntry(entry(">settings", "Settings", EntryKind::Command)) == AppGroup::Other,
              "Command entry classifies as Other");
    }
    if (failures) return 1;
    std::cout << "dock model passed\n";
    return 0;
}
