#include "apps/shell/dock_telemetry_demand.h"
#include "apps/shell/dock_refresh_policy.h"
#include <cstdio>
#include <cstdlib>

using namespace lume::shell;

namespace {
void Check(bool ok, const char* scenario) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", scenario);
        std::exit(EXIT_FAILURE);
    }
}
}

int main() {
    DockTelemetryDemand demand;
    Check(DockTelemetryDemand::IsShortcut(L"Icon.LnK") && !DockTelemetryDemand::IsShortcut(L"Icon.exe") &&
          !DockTelemetryDemand::IsShortcut(L".lnk"), "only real shortcut suffixes qualify");
    const auto native = DockTrayDemand(true, false, true, false);
    const auto smooth = DockTrayDemand(false, true, false, true);
    Check(native && smooth && native != smooth, "native marker and Smooth wake both require presence");
    Check(!DockTrayDemand(true, true, false, false) && !DockTrayDemand(false, false, true, true),
          "unrelated pins and absent consumers");
    Check(!demand.TakeTray(5000, 0, true), "force without matching pins");
    Check(demand.SelectTray(native) && demand.Pending() && demand.TakeTray(5010, 5000, false),
          "newly pinned WeChat bypasses the previous interval");
    Check(demand.PublishTray(false) && demand.trayReady, "first negative result is a real sample");
    Check(!demand.SelectTray(native) && !demand.Pending() && !demand.TakeTray(8009, 5010, false),
          "same projection does not retrigger");
    Check(demand.TakeTray(8010, 5010, false) && !demand.PublishTray(false), "three-second fallback");
    Check(demand.TakeTray(8020, 8010, true), "explicit refresh still works");
    demand.SelectTray(0);
    demand.SelectTray(native);
    Check(!demand.PublishTray(true) && !demand.trayReady, "discard stale result after remove and re-pin");
    demand.SelectTray(smooth);
    Check(demand.TakeTray(8030, 8020, false) && demand.PublishTray(true), "switch to QQ immediately");
    demand.SelectTray(0);
    Check(!demand.Pending() && !demand.TakeTray(12000, 8030, true), "last consumer removed");

    DockRecycleSample bin;
    Check(!demand.ReloadShortcuts() && !demand.Pending(), "desktop changes with no shortcuts need no work");
    demand.SelectIcons({L"::{645FF040-5081-101B-9F08-00AA002F954E}"}, false);
    demand.TakeIcons();
    Check(!demand.ReloadShortcuts() && !demand.Pending(), "a direct shell bin has no link to re-resolve");
    Check(!bin.Due(false, 0, true), "no resolved recycle icon, even on force");
    Check(demand.SelectIcons({L"bin.lnk"}, false) && demand.Pending(), "new icon wakes worker");
    const auto first = demand.TakeIcons();
    Check(first && first->size() == 1 && !demand.Pending(), "consume viewport once");
    Check(!demand.SelectIcons(*first, false) && !demand.TakeIcons(), "same viewport skips resolution");
    Check(demand.ReloadShortcuts() && !demand.ReloadShortcuts() && demand.Pending(),
          "a changed desktop link queues only one reload without a Launchpad scan");
    Check(std::exchange(demand.reloadLinks, false) && demand.TakeIcons() == first && !demand.Pending(),
          "reload uses the accepted viewport");
    Check(bin.Due(true, 0, false) && bin.Publish(0, false), "refresh cached icon on first sample");
    Check(!bin.Due(true, 2499, false) && bin.Due(true, 2500, false), "unchanged cadence");
    Check(!bin.Publish(2500, std::nullopt) && bin.empty == false && bin.Due(true, 2800, false),
          "failure preserves last value and retries on next wake");
    Check(!bin.Publish(2800, std::nullopt) && !bin.Due(true, 3100, false), "persistent error backs off");
    Check(bin.Due(true, 5300, false) && bin.Publish(5300, true), "recovery refreshes changed icon");
    Check(bin.Due(true, 5400, true) && !bin.Publish(5400, true), "unchanged status skips invalidation");
    Check(demand.SelectIcons(*first, true) && demand.recycleDirty, "desktop can retarget a shortcut");
    Check(demand.SelectIcons({}, false) && !demand.Pending(), "dropping icons needs no extra wake");
    const auto removed = demand.TakeIcons();
    Check(removed && removed->empty(), "worker clears previous resolved icons");
    Check(demand.SelectIcons(*first, false) && demand.Pending(), "returning page needs a fresh sample");
    Check(demand.SelectIcons({L"b.lnk", L"a.lnk"}, false) &&
          !demand.SelectIcons({L"a.lnk", L"b.lnk"}, false), "icon reorder needs no resolution");
    DockRecycleLinks links;
    unsigned calls = 0;
    bool retarget = false;
    auto resolve = [&](const std::wstring& path) -> std::optional<bool> {
        ++calls;
        if (path == L"broken.lnk" && calls < 4) return std::nullopt;
        return path == L"bin.lnk" && !retarget;
    };
    std::vector<std::wstring> page{L"bin.lnk", L"app.lnk"};
    Check(links.Update(10, page, false, resolve) && calls == 2 && links.icons.size() == 1,
          "initial viewport resolved");
    page.push_back(L"broken.lnk");
    Check(!links.Update(20, page, false, resolve) && calls == 3, "new link leaves existing results intact");
    Check(!links.Update(5000, std::nullopt, false, resolve) && calls == 3, "no per-tick resolution");
    Check(!links.Update(5020, std::nullopt, false, resolve) && calls == 4 && !links.retryAt,
          "transient failure retries only the unreadable shortcut");
    retarget = true;
    Check(links.Update(6000, page, true, resolve) && calls == 7 && links.icons.empty() &&
          links.retired == std::vector<std::wstring>{L"bin.lnk"},
          "retargeted shortcut invalidates its old icon even after the final bin is gone");
    Check(!links.Update(6010, std::nullopt, false, resolve) && links.retired.empty() && calls == 7,
          "retired bitmap is not invalidated repeatedly");
    links.Update(6100, std::vector<std::wstring>{}, false, resolve);
    Check(links.links.empty() && !links.retryAt, "viewport removal drops all cached links");

    DockRunningRefresh schedule;
    bool stable = true;
    unsigned probes = 0;
    auto probe = [&] { ++probes; return stable; };
    Check(schedule.Due(1, false, true, probe), "startup always populates the list");
    schedule.Published(true);
    Check(!schedule.Due(3000, false, true, probe) && schedule.Due(3001, false, true, probe),
          "wait for one repeat of the same snapshot before backing off");
    schedule.Published(false);
    Check(!schedule.Due(6001, false, true, probe) && !schedule.Due(9001, false, true, probe) &&
          schedule.Due(12001, false, true, probe) && probes == 2, "stable list still receives a bounded full scan");
    Check(schedule.Due(12002, true, true, probe) && probes == 2, "events bypass the timer");
    Check(schedule.Due(15002, false, false, probe) && probes == 2, "missing hooks keep normal scanning");
    stable = false;
    Check(schedule.Due(18002, false, true, probe) && probes == 3, "changed or invalid window refreshes immediately");
    Check(DockStatusDelay(false, 53000) == 1000 && DockStatusDelay(true, 53000) == 300 &&
          DockStatusDelay(false, 59987) == 13 && DockStatusDelay(true, 59984) == 16,
          "idle clock deadline and active panel cadence");
    Check(DockTelemetryDelay(true, true) == 300 && DockTelemetryDelay(true, false) == 1000 &&
          DockTelemetryDelay(false, true) == 1000, "only an actual IME target needs high cadence");
    return EXIT_SUCCESS;
}
