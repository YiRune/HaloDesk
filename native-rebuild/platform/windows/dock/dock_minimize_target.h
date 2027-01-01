#pragma once
#include "core/dock/dock_model.h"
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <optional>

namespace lume::platform::windows::dock_minimize {

// Use the task list already collected for the Dock. Do not open processes,
// resolve links, enumerate windows or wait for another thread in a Shell query.
inline const dock::RunningApp* Group(const std::vector<dock::RunningApp>& apps,
                                     std::uint64_t window, std::uint32_t pid) noexcept {
    if (!window || !pid) return nullptr;
    for (const auto& app : apps) {
        if (app.frontWindow == window && app.frontProcess == pid) return &app;
        for (const auto& other : app.otherWindows)
            if (other.first == window && other.second == pid) return &app;
    }
    return nullptr;
}

inline std::optional<std::size_t> ItemIndex(const std::vector<dock::Item>& items,
        const dock::TextKey& key, std::uint64_t window, const std::string& program, bool manager,
        std::optional<std::size_t> clicked = {}) {
    if (!window || program.empty() || !key) return {};
    const auto target = key(program);
    if (target.empty()) return {};
    std::optional<std::size_t> best;
    int priority = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        int score = 0;
        if (item.kind == dock::Kind::Lume && manager) score = 4;
        else if (item.kind == dock::Kind::Window && item.window == window) score = 3;
        else if (item.kind == dock::Kind::Running || item.kind == dock::Kind::Pinned) {
            const auto& path = !item.runningProgram.empty() ? item.runningProgram :
                               !item.target.empty() ? item.target : item.path;
            if (path.empty() || (path != program && key(path) != target)) continue;
            score = item.kind == dock::Kind::Running ? 2 : 1;
        }
        if (!score) continue;
        if (clicked == i) return i;
        if (score > priority) { priority = score; best = i; }
    }
    return best;
}

// RegisterShellHookWindow delivers an in/out SHELLHOOKINFO. On Windows 11 the
// marshalled desktop notification can carry four signed 16-bit coordinates
// immediately after the HWND, not the four LONGs in the public SDK declaration.
// Only replace a recognisable rectangle, and write exactly its original width.
struct CompactRect { SHORT left, top, right, bottom; };
static_assert(sizeof(CompactRect) == 8 && offsetof(SHELLHOOKINFO, rc) == sizeof(HWND));
inline bool Fits(LONG value) noexcept {
    return value >= (std::numeric_limits<SHORT>::min)() && value <= (std::numeric_limits<SHORT>::max)();
}
inline bool Plausible(const RECT& r) noexcept {
    return r.left < r.right && r.top < r.bottom &&
        static_cast<std::int64_t>(r.right) - r.left <= 4096 &&
        static_cast<std::int64_t>(r.bottom) - r.top <= 4096;
}
inline bool ReplaceRect(void* data, const RECT& icon) noexcept {
    if (!data || !Plausible(icon)) return false;
    CompactRect old{};
    std::memcpy(&old, data, sizeof(old));
    // Only handle the observed compact layout. If both apparent vertical
    // coordinates could instead be sign words of LONGs, the message is
    // ambiguous. Keep the original destination and never touch trailing bytes.
    if ((old.top == 0 || old.top == -1) && (old.bottom == 0 || old.bottom == -1)) return false;
    if (!Plausible({old.left, old.top, old.right, old.bottom}) ||
        !Fits(icon.left) || !Fits(icon.top) || !Fits(icon.right) || !Fits(icon.bottom)) return false;
    const CompactRect result{static_cast<SHORT>(icon.left), static_cast<SHORT>(icon.top),
                             static_cast<SHORT>(icon.right), static_cast<SHORT>(icon.bottom)};
    std::memcpy(data, &result, sizeof(result));
    return true;
}

template<class Destination>
LRESULT Respond(LPARAM argument, const Destination& destination) noexcept {
    // A registered window message can also be posted by an unrelated client.
    // Accept only the synchronous, locally marshalled callback, never an
    // arbitrary app pointer, a posted value or a cross-thread heap allocation.
    if (!argument || InSendMessageEx(nullptr) != ISMEX_SEND) return 0;
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    const auto address = static_cast<ULONG_PTR>(argument);
    const auto here = reinterpret_cast<ULONG_PTR>(&low);
    if (address < low || address <= here || address - here > 64 * 1024 ||
        address > high - sizeof(HWND) - sizeof(CompactRect) || address % alignof(HWND)) return 0;
    auto* data = reinterpret_cast<unsigned char*>(argument);
    HWND source = nullptr;
    std::memcpy(&source, data, sizeof(source));
    if (!source || !IsWindow(source) || GetAncestor(source, GA_ROOT) != source) return 0;
    try {
        const auto bounds = destination(source);
        return ReplaceRect(data + offsetof(SHELLHOOKINFO, rc), bounds) ? TRUE : FALSE;
    } catch (...) {
        // If the catalog or layout cannot be read, leave Explorer's answer alone.
        return 0;
    }
}

}  // namespace lume::platform::windows::dock_minimize
