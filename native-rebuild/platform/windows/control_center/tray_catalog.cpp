// Windows / Smooth tray ABI. Neither the UI nor the preferences hold HWNDs or callback messages.
#include "platform/windows/control_center/tray_catalog.h"
#include "platform/windows/control_center/qq_tray_wake.h"
#include "platform/windows/control_center/tray_explorer.h"
#include "platform/windows/control_center/tray_hover_preview.h"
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
    DWORD pid;
};
static_assert(sizeof(Row) == 80);
extern "C" {
void* hd_tray_start(HWND target, UINT message);
void hd_tray_stop(void*);
qq_wake::Result hd_tray_wake_qq(void*, DWORD, int, int);
void hd_tray_read(void*, void*, void (*)(void*, const Row&));
void hd_tray_programs(void*, void*, void (*)(void*, const wchar_t*, std::size_t));
void hd_tray_describe(void*, std::uint64_t, void*, void (*)(void*, const Row&));
bool hd_tray_invoke(void*, std::uint64_t, unsigned, int, int);
bool hd_tray_hover(void*, std::uint64_t, TrayHover, int, int);
void hd_tray_set_anchor(void*, std::uint64_t, int, int, int, int);
void hd_tray_clear_anchor(void*);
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
            self.items.push_back({row.registration, std::move(label), std::move(bitmap), std::move(key),
                                  row.pid, row.path.Read()});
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
        if (entry.source.rfind(L"app:", 0) == 0 && entry.source.rfind(L':') > 4) {
            item.program = entry.source.substr(4, entry.source.rfind(L':') - 4);
            // Explorer supplies a stem. Recover the chat owner for routing
            // UIA's default action without ever opening a registry path.
            auto name = item.program + L".exe";
            if (tray_preview::OwnerOf(name) != tray_preview::Owner::Other) item.program = std::move(name);
        }
        const auto trimmed = TrimLabel(item.label);
        // Explorer can prefix the application caption with a space when
        // there is no tooltip. Preserve that evidence before trimming it.
        entry.inferredName = entry.inferredName || trimmed.data() != item.label.data();
        item.label = std::wstring(trimmed);
        const auto old = std::find_if(previous.begin(), previous.end(),
            [&](const auto& row) { return entry.SameTarget(row); });
        const auto base = StatusBase(item.label);
        const bool same = old != previous.end() && (
            (!old->source.empty() && !entry.source.empty()) ? old->source == entry.source :
            Title(item.label) == Title(old->item.label) ||
            (!base.empty() && base == StatusBase(old->item.label)));
        if (same) {
            if (entry.source.empty()) entry.source = old->source;
            entry.directImage = old->directImage;
            entry.directToken = old->directToken;
            if (item.program.empty()) item.program = old->item.program;
            // UIA only has an IconSnapshot. Keep its first artwork on the
            // same QQ node; Merge prefers the live executable icon if known.
            if (!item.image || (old->item.image && tray_preview::OwnerOf(item.program) == tray_preview::Owner::QQ))
                item.image = old->item.image;
        }
        item.registration = same ? old->item.registration : TokenFlag | next.fetch_add(1);
        const auto key = entry.source.empty() ? L"explorer|" + (base.empty() ? Title(item.label) : base) : entry.source;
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
        inventory[i].item.program = direct.program;
        inventory[i].item.pid = direct.pid;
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
    // When two refreshes straddle an unread count/status change, match
    // only if the base identifies exactly one row on each side.
    const auto uniqueBases = [](const auto& rows, auto label) {
        std::unordered_map<std::wstring, std::size_t> unique;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            auto base = StatusBase(label(rows[i]));
            if (base.empty()) continue;
            auto [at, inserted] = unique.emplace(std::move(base), i);
            if (!inserted) at->second = SIZE_MAX;
        }
        return unique;
    };
    const auto direct = uniqueBases(registrations, [](const auto& row) -> const auto& { return row.label; });
    const auto native = uniqueBases(inventory, [](const auto& row) -> const auto& { return row.item.label; });
    for (const auto& [base, i] : native) {
        if (i == SIZE_MAX || present[i] || !inventory[i].source.empty()) continue;
        const auto it = direct.find(base);
        if (it != direct.end() && it->second != SIZE_MAX && !matched[it->second]) bind(i, it->second);
    }
    // Explorer can synthesize a friendly name while the original message
    // only supplied an executable. A text-only node then cannot prove that
    // another icon exists. Keep the actionable original and wait for evidence.
    std::size_t aliases = 0;
    for (std::size_t i = 0; i < registrations.size(); ++i) {
        if (matched[i]) continue;
        const auto title = Title(registrations[i].label);
        if (title.size() > 4 && title.compare(title.size() - 4, 4, L".exe") == 0) ++aliases;
    }

    for (std::size_t i = 0; i < inventory.size(); ++i) {
        if (present[i]) continue;
        const auto& entry = inventory[i];
        auto item = entry.item;
        if (entry.directImage) item.image = entry.directImage;
        if (!item.image && item.label.empty()) continue;
        if (!item.image && aliases && entry.inferredName && entry.source.empty()) {
            --aliases;
            continue;
        }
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
            (state->checked && GetTickCount64() - state->checked < 250)) return;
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
        qq_wake::hosts.Add(host_->smooth, hd_tray_wake_qq);
        RefreshExplorer();
    }
    return host_ != nullptr;
}

void TrayCatalog::Stop() {
    auto host = std::move(host_);
    if (!host) return;
    qq_wake::hosts.Remove(host->smooth);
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
    // Chat activation is a single panel gesture; ordinary Double callbacks
    // follow an already delivered Left. Keep the two wire actions distinct.
    constexpr unsigned openChat = 4; // hd_tray_invoke -> Click::Open
    const auto action = click == TrayClick::Double && tray_preview::OwnerOf(item.program) != tray_preview::Owner::Other
        ? openChat : static_cast<unsigned>(click);
    return hd_tray_invoke(host_->smooth, item.registration, action, screen.x, screen.y);
}

bool TrayCatalog::Hover(std::uint64_t registration, TrayHover event, POINT screen) const {
    // UIA-only buttons do not expose a notification callback.
    return host_ && registration && !(registration & explorer_tray::TokenFlag) &&
        hd_tray_hover(host_->smooth, registration, event, screen.x, screen.y);
}

void TrayCatalog::SetAnchor(const TrayItem& item, RECT screen) const {
    if (!host_) return;
    if (!item.registration || (item.registration & explorer_tray::TokenFlag) ||
        screen.right <= screen.left || screen.bottom <= screen.top) {
        hd_tray_clear_anchor(host_->smooth);
        return;
    }
    hd_tray_set_anchor(host_->smooth, item.registration, screen.left, screen.top, screen.right, screen.bottom);
}

void TrayCatalog::ClearAnchor() const {
    if (!host_) return;
    hd_tray_clear_anchor(host_->smooth);
}

TrayItem TrayCatalog::Describe(std::uint64_t registration) const {
    TrayItem item;
    if (host_ && registration) hd_tray_describe(host_->smooth, registration, &item, [](void* context, const Row& row) noexcept {
        try {
            auto& out = *static_cast<TrayItem*>(context);
            const auto text = row.tip.Read();
            out.label = explorer_tray::TrimLabel(text);
            out.program = row.path.Read();
            out.pid = row.pid;
            out.registration = row.registration;
        } catch (...) {}
    });
    return item;
}

std::vector<std::wstring> TrayCatalog::Programs() const {
    if (!host_) return {};
    std::vector<std::wstring> programs;
    hd_tray_programs(host_->smooth, &programs, [](void* ctx, const wchar_t* data, std::size_t count) noexcept {
        if (!data || !count) return;
        try {
            static_cast<std::vector<std::wstring>*>(ctx)->emplace_back(data, count);
        } catch (...) { /* An allocation failure must not unwind across the Rust ABI. */ }
    });
    return programs;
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

namespace {
std::wstring ProgramName(std::wstring_view path) {
    auto name = path.substr(path.find_last_of(L"\\/") + 1);
    if (name.size() > 4 && LowerText(name.substr(name.size() - 4)) == L".exe") name.remove_suffix(4);
    return std::wstring(name);
}
std::wstring SingleLine(std::wstring_view text) {
    std::wstring out;
    for (const auto c : text) {
        if (out.size() >= 120) break;
        if (c <= L' ') {
            if (!out.empty() && out.back() != L' ') out += L' ';
        } else out += c;
    }
    if (!out.empty() && (out.back() == L' ' || IS_HIGH_SURROGATE(out.back()))) out.pop_back();
    return out;
}
std::wstring StatusWithoutTitle(std::wstring_view title, std::wstring_view status) {
    // Native tooltips frequently start with the app name on its own line.
    if (!title.empty() && status.size() >= title.size() &&
        LowerText(status.substr(0, title.size())) == LowerText(title)) {
        if (status.size() == title.size()) return {};
        if (status[title.size()] == L' ') status.remove_prefix(title.size() + 1);
    }
    return std::wstring(status);
}
int MatchNotice(const TrayNotice& notice, const TrayItem& item) {
    if (notice.registration && notice.registration == item.registration) return 5;
    // Don't move a blink to another icon of the same process. Explorer's
    // fallback entries can still stand in for the original registration.
    if (notice.registration && !(item.registration & explorer_tray::TokenFlag)) return 0;
    if (notice.pid && item.pid) return notice.pid == item.pid ? 4 : 0;
    if (!notice.program.empty() && !item.program.empty() &&
        _wcsicmp(notice.program.c_str(), item.program.c_str()) == 0) return 3;
    const auto program = LowerText(ProgramName(item.program));
    if (!program.empty() && program == LowerText(ProgramName(notice.program))) return 2;
    if (notice.source == "wechat" && (program == L"wechat" || program == L"weixin")) return 2;
    if (notice.source == "qq" && (program == L"qq" || program == L"ntqq")) return 2;
    if (!program.empty()) return 0;
    const auto label = LowerText(explorer_tray::TrimLabel(std::wstring_view(item.label).substr(0, item.label.find_first_of(L"\r\n"))));
    if (notice.source == "wechat" && (label == L"wechat" || label == L"weixin")) return 1;
    return label == LowerText(notice.title) ? 1 : 0;
}
}

static std::atomic<std::uint64_t> nextNotice{1};
bool ForgetTrayPreviews(TrayNotices& notices) {
    bool changed = false;
    for (auto& n : notices) if (n.preview) {
        n.detail.clear();
        n.preview = false;
        n.id = nextNotice.fetch_add(1);
        changed = true;
    }
    return changed;
}
void RecordTrayNotice(TrayNotices& notices, TrayNotice notice) {
    notice.id = nextNotice.fetch_add(1);
    notice.title = notice.source == "wechat" ? L"微信" : notice.source == "qq" ? L"QQ" : ProgramName(notice.program);
    notice.detail = SingleLine(notice.detail);
    if (notice.title.empty()) notice.title = notice.detail.empty() ? L"后台应用" : notice.detail;
    if (!notice.preview) notice.detail = StatusWithoutTitle(notice.title, notice.detail);
    const auto found = std::find_if(notices.begin(), notices.end(), [&](const auto& old) {
        if (old.registration && notice.registration) return old.registration == notice.registration;
        if (old.pid && notice.pid) return old.pid == notice.pid;
        return !notice.source.empty() && old.source == notice.source;
    });
    if (found != notices.end()) {
        if (!notice.registration) notice.registration = found->registration;
        if (!notice.pid) notice.pid = found->pid;
        if (notice.program.empty()) notice.program = found->program;
        if (!notice.preview && (notice.detail.empty() || found->preview)) {
            notice.detail = found->detail;
            notice.preview = found->preview;
        }
        notices.erase(found);
    }
    notices.insert(notices.begin(), std::move(notice));
}

std::wstring TrayNoticeSummary(const TrayNotices& notices, bool details) {
    if (notices.empty()) return {};
    std::wstring result;
    for (std::size_t i = 0; i < notices.size() && i < 3; ++i) {
        if (i) result += L" / ";
        result += notices[i].title;
    }
    if (notices.size() > 3) result += L" 等 " + std::to_wstring(notices.size()) + L" 项";
    if (details && notices.size() == 1 && !notices.front().detail.empty())
        return result + L" · " + notices.front().detail;
    return result + L" 有新消息";
}

void ProjectTrayNotices(std::vector<TrayItem>& items, const TrayNotices& notices) {
    for (auto& item : items) {
        item.alert = 0;
        item.hoverText.clear();
    }
    for (const auto& notice : notices) {
        TrayItem* owner = nullptr;
        int best = 0;
        for (auto& item : items) {
            const int rank = MatchNotice(notice, item);
            if (rank > best) { owner = &item; best = rank; }
            else if (rank == best) owner = nullptr;
        }
        if (!owner || owner->alert) continue; // Ambiguous registrations stay unmarked.
        owner->alert = notice.id;
        owner->hoverText = notice.title + L" · 有新消息";
        const auto tip = StatusWithoutTitle(notice.title, SingleLine(owner->label));
        if (notice.preview && !notice.detail.empty()) owner->hoverText += L" · " + notice.detail;
        if (!tip.empty() && (!notice.preview || tip != notice.detail)) owner->hoverText += L" · " + tip;
        if (tip.empty() && !notice.preview && !notice.detail.empty()) owner->hoverText += L" · " + notice.detail;
    }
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
