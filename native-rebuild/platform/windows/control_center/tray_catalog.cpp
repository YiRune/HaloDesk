// Windows / Smooth tray ABI. Neither the UI nor the preferences hold HWNDs or callback messages.
#include "platform/windows/control_center/tray_catalog.h"
#include "core/dock/dock_model.h"
#include <algorithm>
#include <cstring>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace lume::platform::windows::control_center {
namespace {
struct Text {
    const wchar_t* data;
    std::size_t count;
    std::wstring Read() const { return count ? std::wstring(data, count) : std::wstring{}; }
};
struct Row {
    std::uint64_t registration;
    Text tip, key, path;
    const void* pixels;
    unsigned width, height;
};
static_assert(sizeof(Row) == 72);
extern "C" {
void* hd_tray_start(HWND target, UINT message);
void hd_tray_stop(void*);
void hd_tray_read(void*, void*, void (*)(void*, const Row&));
bool hd_tray_invoke(void*, std::uint64_t, TrayClick, int, int);
}

std::wstring LowerText(std::wstring_view text) {
    std::wstring out(text);
    if (!out.empty()) CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}
// Non-cryptographic opaque 128-bit digest (two domain-separated FNV-1a passes)
// encoded as "tray:v1:<32 lowercase hex>". Matches dock::ValidTrayOrderKey without
// persisting titles, paths, or adding a new link dependency.
std::string OrderKey(std::wstring_view source) {
    if (source.empty()) return {};
    auto hash = [source](std::uint64_t seed, std::uint8_t domain) {
        constexpr std::uint64_t prime = 1099511628211ull;
        std::uint64_t value = seed;
        value ^= domain;
        value *= prime;
        for (wchar_t ch : source) {
            const auto unit = static_cast<std::uint16_t>(ch);
            value ^= static_cast<std::uint8_t>(unit & 0xffu);
            value *= prime;
            value ^= static_cast<std::uint8_t>((unit >> 8) & 0xffu);
            value *= prime;
        }
        return value;
    };
    const std::uint64_t hi = hash(14695981039346656037ull, 0x01u);
    const std::uint64_t lo = hash(1099511628211ull ^ 0x9e3779b97f4a7c15ull, 0x02u);
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "tray:v1:";
    out.reserve(8 + 32);
    for (const auto part : {hi, lo}) {
        for (int shift = 60; shift >= 0; shift -= 4) {
            out.push_back(digits[(part >> shift) & 0xfu]);
        }
    }
    return out;
}

struct Snapshot {
    std::vector<TrayItem> items;
    std::unordered_map<std::string, std::size_t> aliases;
    std::unordered_map<std::string, unsigned> occurrences;
    bool migrating;
    explicit Snapshot(bool legacy) : migrating(legacy) {}
    // The old UIA-based catalog stored digests of application paths and
    // tooltips. Resolve only unambiguous matches, without consulting Explorer.
    void Legacy(const Row& row, const std::wstring& tip) {
        auto remember = [&](const std::wstring& source) {
            auto [at, inserted] = aliases.emplace(OrderKey(source), items.size());
            if (!inserted && at->second != items.size()) at->second = SIZE_MAX;
        };
        const auto label = LowerText(tip.substr(0, tip.find_first_of(L"\r\n")));
        if (!label.empty()) remember(L"t|" + label);
        const auto path = LowerText(row.path.Read());
        if (path.empty()) return;
        remember(L"p|" + path + L"|" + label);
        auto name = path.substr(path.find_last_of(L"\\/") + 1);
        name = name.substr(0, name.rfind(L'.'));
        if (!name.empty() && label.compare(0, name.size(), name) == 0)
            remember(L"a|" + path + L"|" + name);
    }
    static void Visit(void* ctx, const Row& row) noexcept {
        if (!row.registration || !row.pixels || !row.width || !row.height || row.width > 512 || row.height > 512) return;
        try {
            auto& self = *static_cast<Snapshot*>(ctx);
            auto bitmap = std::make_shared<WidgetBitmap>();
            bitmap->width = row.width;
            bitmap->height = row.height;
            bitmap->pixels.resize(row.width * row.height);
            std::memcpy(bitmap->pixels.data(), row.pixels, bitmap->pixels.size() * sizeof(std::uint32_t));
            auto source = row.key.Read();
            auto key = OrderKey(source);
            const auto ordinal = self.occurrences[key]++;
            if (ordinal) key = OrderKey(source + L"|" + std::to_wstring(ordinal));
            auto label = row.tip.Read();
            if (self.migrating) self.Legacy(row, label);
            if (label.empty()) {
                const auto path = row.path.Read();
                label = path.substr(path.find_last_of(L"\\/") + 1);
            }
            self.items.push_back({row.registration, std::move(label), std::move(bitmap), std::move(key)});
        } catch (...) { /* An allocation failure must not unwind across the Rust ABI. */ }
    }
};
}  // namespace

bool TrayCatalog::Start(HWND target, UINT message) {
    if (!host_ && target && message) host_ = hd_tray_start(target, message);
    return host_ != nullptr;
}

void TrayCatalog::Stop() {
    if (host_) hd_tray_stop(host_);
    host_ = nullptr;
}

bool TrayCatalog::Invoke(const TrayItem& item, TrayClick click, POINT screen) const {
    return host_ && item.registration && hd_tray_invoke(host_, item.registration, click, screen.x, screen.y);
}

std::vector<TrayItem> TrayCatalog::Read(const TrayOrder& order) const {
    if (!host_) return {};
    Snapshot snapshot(!order.empty());
    hd_tray_read(host_, &snapshot, Snapshot::Visit);
    auto& items = snapshot.items;
    if (order.empty()) return std::move(items);
    std::unordered_map<std::string, std::size_t> ranks;
    for (std::size_t i = 0; i < order.size(); ++i) ranks.emplace(order[i], i);
    // Old tooltip digests can inform the first display order only. A new
    // preference always records the application's stable registration key.
    for (const auto& old : order) {
        const auto alias = snapshot.aliases.find(old);
        if (alias != snapshot.aliases.end() && alias->second < items.size())
            ranks.emplace(items[alias->second].orderKey, ranks.at(old));
    }
    auto rank = [&](const auto& item) {
        const auto at = ranks.find(item.orderKey);
        return at == ranks.end() ? order.size() : at->second;
    };
    std::stable_sort(items.begin(), items.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    return std::move(items);
}

void TrayDrag::Begin(const std::vector<TrayItem>& items, std::size_t index) {
    if (index >= items.size() || Started()) return;
    original_ = items;
    current_ = index;
}

bool TrayDrag::Preview(std::vector<TrayItem>& items, std::size_t index) {
    if (!Started() || items.size() != original_.size() || index >= items.size() || index == current_) return false;
    auto from = items.begin() + current_, to = items.begin() + index;
    if (from < to) std::rotate(from, from + 1, to + 1);
    else std::rotate(to, from, from + 1);
    current_ = index;
    return true;
}

void TrayDrag::Finish(std::vector<TrayItem>& items, bool commit) {
    if (!Started()) return;
    if (!commit) items.swap(original_);
    original_.clear();
}

TrayOrder MergeTrayOrder(const TrayOrder& previous, const std::vector<TrayItem>& visible) {
    const std::unordered_set<std::string> known(previous.begin(), previous.end());
    std::unordered_set<std::string> live;
    for (const auto& item : visible) live.insert(item.orderKey);
    TrayOrder result;
    auto next = visible.begin();
    for (const auto& key : previous) {
        if (!live.count(key)) {
            if (result.size() + static_cast<std::size_t>(visible.end() - next) < dock::MaxTrayOrder)
                result.push_back(key);
        } else {
            // Newcomers inserted ahead of an existing item do not consume
            // that item's slot or move it past an offline neighbour.
            while (next != visible.end() && !known.count(next->orderKey)) result.push_back(next++->orderKey);
            if (next != visible.end()) result.push_back(next++->orderKey);
        }
    }
    for (; next != visible.end(); ++next) result.push_back(next->orderKey);
    return result;
}
}  // namespace lume::platform::windows::control_center
