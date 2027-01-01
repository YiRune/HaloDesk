#include "platform/windows/dock/dock_minimize_target.h"
#include <array>
#include <cctype>
#include <iostream>
#include <stdexcept>

using namespace lume;
namespace target = platform::windows::dock_minimize;
namespace {
void Check(bool condition, const char* what) {
    if (!condition) throw std::runtime_error(what);
}
void CheckWire() {
    struct Packet {
        target::CompactRect rect;
        std::uint64_t guard;
    };
    static_assert(offsetof(Packet, guard) == sizeof(target::CompactRect));
    constexpr std::uint64_t sentinel = 0x13579bdf2468ace0ULL;
    const RECT icon{-1271, 860, -1218, 918};
    Packet packet{{1311, 1438, 1312, 1470}, sentinel};
    Check(target::ReplaceRect(&packet, icon) && packet.rect.left == icon.left &&
          packet.rect.top == icon.top && packet.rect.right == icon.right &&
          packet.rect.bottom == icon.bottom && packet.guard == sentinel, "packed signed native response");
    const auto saved = packet;
    Check(!target::ReplaceRect(&packet, {32761, 900, 32810, 947}) &&
          !target::ReplaceRect(&packet, {}) && std::memcmp(&packet, &saved, sizeof(packet)) == 0,
          "packed coordinates never wrap or overwrite padding");
    RECT normal{-1536, -218, -1499, -180};
    const auto original = normal;
    Check(!target::ReplaceRect(&normal, icon) && EqualRect(&normal, &original),
          "unverified standard layouts keep Explorer's rectangle");
    Packet ambiguous{{16, -1, 64, 0}, sentinel};
    const auto prior = ambiguous;
    Check(!target::ReplaceRect(&ambiguous, icon) && !std::memcmp(&ambiguous, &prior, sizeof(prior)),
          "ambiguous signed high words cannot touch adjacent fields");
    const RECT positive{700, 2, 740, 42};
    Check(target::ReplaceRect(&packet, positive) && packet.rect.top == 2 && packet.guard == sentinel, "top edge");
    RECT empty{};
    Check(!target::ReplaceRect(&empty, icon) && !target::ReplaceRect(nullptr, icon) && IsRectEmpty(&empty),
          "unknown request layout stays unchanged");
    Packet corrupt{{460, 120, 260, 180}, sentinel};
    Check(!target::ReplaceRect(&corrupt, icon) && corrupt.guard == sentinel, "malformed packed request");
    int reads = 0;
    const auto destination = [&](HWND) { ++reads; return icon; };
    Check(!target::Respond(0, destination) && !target::Respond(1, destination) &&
          !target::Respond(reinterpret_cast<LPARAM>(&packet), destination) && !reads,
          "no access to unsolicited message pointers outside a Shell send");
}
void CheckBinding() {
    const dock::TextKey key = [](std::string_view path) {
        std::string result(path);
        for (auto& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return result;
    };
    const std::vector<dock::RunningApp> apps{
        {"C:\\Web.exe","Browser",false,44,-1,dock::ProgressState::None,15,{{45,15},{46,18}}},
        {"C:\\Other.exe","Other",false,51,-1,dock::ProgressState::None,22}
    };
    Check(target::Group(apps,44,15)==&apps.front() && target::Group(apps,45,15)==&apps.front() &&
          target::Group(apps,46,18)==&apps.front() && target::Group(apps,51,22)==&apps.back(),
          "group owns background and separate-process windows");
    Check(!target::Group(apps,45,18) && !target::Group(apps,0,0) && !target::Group(apps,52,22),
          "stale HWND with different PID or unknown app has no target");
    std::vector<dock::Item> items{
        {dock::Kind::Launchpad,{},"Apps"},{dock::Kind::Pinned,"web.lnk","Web",true},
        {dock::Kind::Lume,"D:\\HaloDesk.exe","HaloDesk",true},{dock::Kind::Separator},
        {dock::Kind::Running,apps[0].executable,"Web",true},{dock::Kind::Running,apps[1].executable,"Other",true}
    };
    items[1].target="c:\\web.EXE";
    const auto& app=apps[0].executable;
    Check(target::ItemIndex(items,key,45,app,false)==4, "prefer running app for a title-bar minimize");
    Check(target::ItemIndex(items,key,45,app,false,1)==1, "prefer the clicked pinned shortcut");
    Check(target::ItemIndex(items,key,45,app,false,5)==4, "unrelated click cannot redirect another app");
    Check(target::ItemIndex(items,key,92,"D:\\HaloDesk.exe",true)==2, "manager icon");
    Check(!target::ItemIndex(items,key,92,"D:\\HaloDesk.exe",false), "manager is not a generic fallback");
    items.push_back({dock::Kind::Window,app,"Page",true});
    items.back().window=45;
    Check(target::ItemIndex(items,key,45,app,false)==6 && target::ItemIndex(items,key,46,app,false)==4,
          "exact window wins over its grouped icon");
    items.resize(3);
    Check(target::ItemIndex(items,key,46,app,false)==1, "running section disabled uses matching pin");
    items[1].target="D:\\launcher.exe";
    items[1].runningProgram=app;
    Check(target::ItemIndex(items,key,45,app,false)==1, "launcher aliases match the actual UI program");
    Check(!target::ItemIndex(items,key,51,apps[1].executable,false) &&
          !target::ItemIndex(items,key,0,app,false), "no program slot leaves the Windows destination alone");
}
} // namespace
int main() {
    try {
        CheckWire();
        CheckBinding();
        std::cout << "Native minimize destination and application ownership passed\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "FAIL: " << ex.what() << '\n';
        return 1;
    }
}
