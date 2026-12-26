// Windows / Smooth tray ABI. Neither the UI nor the preferences hold HWNDs or callback messages.
#include "platform/windows/control_center/tray_catalog.h"
#include "platform/windows/control_center/tray_explorer.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include <atomic>
#include <cwctype>
#include <mutex>
#include <objbase.h>
#include <thread>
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
            const auto raw = row.tip.Read();
            std::wstring label(explorer_tray::TrimLabel(raw));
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

// Preserve normal Smooth registrations, including native mouse callbacks,
// whenever available. The high bit reserves a disjoint range for UIA actions.
namespace explorer_tray {
namespace {
std::wstring Title(std::wstring_view text) {
    text = TrimLabel(text);
    return LowerText(TrimLabel(text.substr(0, text.find_first_of(L"\r\n"))));
}
}
void Prepare(Inventory& current, const Inventory& previous) {
    static std::atomic<std::uint64_t> next{1};
    std::unordered_map<std::string, unsigned> occurrences;
    for (auto& entry : current) {
        auto& item = entry.item;
        const auto trimmed = TrimLabel(item.label);
        // Explorer can prefix the application caption with a space when
        // there is no tooltip. Preserve that evidence before trimming it.
        entry.inferredName = entry.inferredName || trimmed.data() != item.label.data();
        item.label = std::wstring(trimmed);
        const auto old = std::find_if(previous.begin(), previous.end(),
            [&](const auto& row) { return entry.SameTarget(row); });
        const bool same = old != previous.end() && (
            (!old->source.empty() && !entry.source.empty()) ? old->source == entry.source :
            Title(item.label) == Title(old->item.label));
        if (same) {
            entry.directImage = old->directImage;
            entry.directToken = old->directToken;
            if (!item.image) item.image = old->item.image;
        }
        item.registration = same ? old->item.registration : TokenFlag | next.fetch_add(1);
        const auto key = entry.source.empty() ? L"explorer|" + Title(item.label) : entry.source;
        item.orderKey = OrderKey(key);
        const auto ordinal = occurrences[item.orderKey]++;
        if (ordinal) item.orderKey = OrderKey(key + L"|" + std::to_wstring(ordinal));
    }
}

void Merge(std::vector<TrayItem>& registrations, Inventory& inventory) {
    if (inventory.empty()) return;
    // Match one-to-one in decreasing order of confidence. Identical labels
    // may belong to distinct windows. Never consume two for one registration.
    std::vector<bool> matched(registrations.size()), present(inventory.size());
    const auto bind = [&](std::size_t i, std::size_t index) {
        matched[index] = present[i] = true;
        const auto& direct = registrations[index];
        inventory[i].directToken = direct.registration;
        if (direct.image) inventory[i].directImage = direct.image;
    };
    // A tooltip can change independently on the two sides of a refresh.
    // A still-live pair has a stronger identity than the displayed text.
    std::unordered_map<std::uint64_t, std::size_t> byToken;
    for (std::size_t i = 0; i < registrations.size(); ++i)
        byToken.emplace(registrations[i].registration, i);
    for (std::size_t i = 0; i < inventory.size(); ++i) {
        if (!inventory[i].directToken) continue;
        const auto it = byToken.find(inventory[i].directToken);
        if (it != byToken.end() && !matched[it->second]) bind(i, it->second);
    }
    const auto match = [&](auto key) {
        std::unordered_map<std::string, std::vector<std::size_t>> available;
        for (std::size_t i = 0; i < registrations.size(); ++i) {
            if (!matched[i]) available[key(registrations[i])].push_back(i);
        }
        for (std::size_t i = 0; i < inventory.size(); ++i) {
            if (present[i]) continue;
            auto id = key(inventory[i].item);
            if (id.empty()) continue;
            const auto found = available.find(id);
            if (found == available.end() || found->second.empty()) continue;
            bind(i, found->second.back());
            found->second.pop_back();
        }
    };
    match([](const auto& row) { return row.orderKey; });
    match([](const auto& row) { return OrderKey(LowerText(TrimLabel(row.label))); });
    match([](const auto& row) { return OrderKey(Title(row.label)); });
    // Explorer can synthesize a friendly name while the original message
    // only supplied an executable. A text-only node then cannot prove that
    // another icon exists. Keep the actionable original and wait for evidence.
    const bool ambiguous = std::find(matched.begin(), matched.end(), false) != matched.end();

    for (std::size_t i = 0; i < inventory.size(); ++i) {
        if (present[i]) continue;
        const auto& entry = inventory[i];
        auto item = entry.item;
        if (entry.directImage) item.image = entry.directImage;
        if (!item.image && (item.label.empty() || (ambiguous && entry.inferredName && entry.source.empty()))) continue;
        registrations.push_back(std::move(item));
    }
}
}  // namespace explorer_tray

namespace {
struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
// A blocked provider must never stall the panel or the WM_COPYDATA relay.
// Only value snapshots cross threads. Stop revokes callbacks before teardown.
struct InventoryState {
    std::mutex mutex;
    HWND target = nullptr;
    UINT message = 0;
    bool reading = false, invoking = false;
    ULONGLONG checked = 0;
    explorer_tray::Inventory rows;
};

void Refresh(const std::shared_ptr<InventoryState>& state) {
    if (!state || !FindExplorerTaskbar()) return;
    {
        std::lock_guard lock(state->mutex);
        if (!state->target || state->reading ||
            (state->checked && GetTickCount64() - state->checked < 750)) return;
        state->reading = true;
    }
    try {
        std::thread([state] {
            Apartment apartment;
            explorer_tray::Inventory rows;
            try {
                const bool valid = SUCCEEDED(apartment.result) && explorer_tray::Read(rows);
                std::lock_guard lock(state->mutex);
                if (state->target && valid) {
                    explorer_tray::Prepare(rows, state->rows);
                    auto same = [](const auto& a, const auto& b) {
                        const auto& left = a.item.image;
                        const auto& right = b.item.image;
                        return a.item.SameIdentity(b.item) && a.item.label == b.item.label &&
                            a.item.orderKey == b.item.orderKey &&
                            (left == right || (left && right && left->width == right->width &&
                             left->height == right->height && left->pixels == right->pixels));
                    };
                    if (!std::equal(rows.begin(), rows.end(), state->rows.begin(), state->rows.end(), same)) {
                        state->rows = std::move(rows);
                        PostMessageW(state->target, state->message, 0, 0);
                    }
                }
            } catch (...) { /* Keep the last complete snapshot on provider failure. */ }
            std::lock_guard lock(state->mutex);
            state->checked = GetTickCount64();
            state->reading = false;
        }).detach();
    } catch (...) {
        std::lock_guard lock(state->mutex);
        state->reading = false;
    }
}

bool InvokeExplorer(const std::shared_ptr<InventoryState>& state, std::uint64_t token, TrayClick click) {
    if (!state || click == TrayClick::Middle) return false;
    std::lock_guard lock(state->mutex);
    const auto found = std::find_if(state->rows.begin(), state->rows.end(),
        [token](const auto& entry) { return entry.item.registration == token; });
    if (!state->target || found == state->rows.end()) return false;
    // InvokePattern already performs the default action on the first click.
    if (click == TrayClick::Double) return true;
    if (state->invoking) return false;
    state->invoking = true;
    try {
        std::thread([state, entry = *found, context = click == TrayClick::Right] {
            Apartment apartment;
            bool ok = false;
            try {
                {
                    std::lock_guard guard(state->mutex);
                    if (!state->target) return;
                }
                ok = SUCCEEDED(apartment.result) && explorer_tray::Invoke(entry, context);
            } catch (...) {}
            std::lock_guard guard(state->mutex);
            state->invoking = false;
            if (state->target && !ok) {
                state->checked = 0;
                PostMessageW(state->target, state->message, 0, 0);
            }
        }).detach();
        return true;
    } catch (...) {
        state->invoking = false;
        return false;
    }
}

}  // namespace

struct TrayCatalog::Host : InventoryState {
    void* smooth = nullptr;
};

bool TrayCatalog::Start(HWND target, UINT message) {
    if (!host_ && target && message) {
        auto host = std::make_shared<Host>();
        host->smooth = hd_tray_start(target, message);
        if (!host->smooth) return false;
        host->target = target;
        host->message = message;
        host_ = std::move(host);
        RefreshExplorer();
    }
    return host_ != nullptr;
}

void TrayCatalog::Stop() {
    auto host = std::move(host_);
    if (!host) return;
    {
        std::lock_guard lock(host->mutex);
        host->target = nullptr;
        host->rows.clear();
    }
    hd_tray_stop(host->smooth);
}

void TrayCatalog::RefreshExplorer() const {
    if (!host_) return;
    DWORD shell = 0;
    if (const HWND desktop = GetShellWindow()) GetWindowThreadProcessId(desktop, &shell);
    {
        std::lock_guard lock(host_->mutex);
        if (!host_->rows.empty() && host_->rows.front().explorer != shell) {
            host_->rows.clear();
            host_->checked = 0;
            PostMessageW(host_->target, host_->message, 0, 0);
        }
    }
    if (shell) Refresh(host_);
}

bool TrayCatalog::Invoke(const TrayItem& item, TrayClick click, POINT screen) const {
    if (!host_ || !item.registration) return false;
    if (item.registration & explorer_tray::TokenFlag)
        return InvokeExplorer(host_, item.registration, click);
    return hd_tray_invoke(host_->smooth, item.registration, click, screen.x, screen.y);
}

std::vector<TrayItem> TrayCatalog::Read(const TrayOrder& order) const {
    if (!host_) return {};
    Snapshot snapshot(!order.empty());
    hd_tray_read(host_->smooth, &snapshot, Snapshot::Visit);
    auto& items = snapshot.items;
    {
        std::lock_guard lock(host_->mutex);
        explorer_tray::Merge(items, host_->rows);
    }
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
