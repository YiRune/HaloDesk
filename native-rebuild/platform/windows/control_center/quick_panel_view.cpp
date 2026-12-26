// Windows snapshot and action bridge. Smooth owns all view layout, painting and motion.
#include "platform/windows/control_center/quick_panel_view.h"
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace lume::platform::windows::control_center {
namespace {
struct Text {
    const wchar_t* data;
    std::size_t size;
    Text(const std::wstring& text) : data(text.data()), size(text.size()) {}
};
enum class RowKind : unsigned { Tray, Network, Paired, Output, Session, Plan, Option, Toggle, Usage, Limit, Reset, Search, Group, App };
struct Row {
    Text name;
    const void* pixels = nullptr;
    unsigned width = 0, height = 0;
    RowKind kind;
    int value;
    unsigned active, secondary;
};
struct Snapshot {
    Text network, date, time, ime, input, message, batteryTime;
    const DockStatusLayout* layout;
    const Row* rows;
    std::size_t count;
    unsigned page, accent, dark, transparent, quiet, focus, mixer;
    int volume;
    unsigned muted, connected, wireless, bars, blocked;
    int wifi, bluetooth, brightness, mode, battery;
    unsigned ac, charging, saver, tilePage, readingBrightness;
    int passwordLength;
};
struct Counts {
    unsigned page, tray, outputs, sessions, plans, brightness, battery, mode;
};
struct Hits {
    Spot* data;
    std::size_t capacity, count = 0;
    WidgetRect body{};
    float scroll = 0, limit = 0;
    explicit Hits(PanelView& v) {
        // Only visible controls are exported, including at most 1 target per tray item.
        v.spots.resize(96 + 2 * v.start.size() + v.devices.tray.size() + v.devices.power.plans.size() +
                       v.devices.outputs.size() + 2 * v.devices.mixer.size() + v.options.size());
        data = v.spots.data();
        capacity = v.spots.size();
    }
    void Apply(PanelView& v) const {
        v.spots.resize(count);
        v.body = body;
        v.scroll = scroll;
        v.scrollLimit = limit;
    }
};
static_assert(sizeof(Row) == 48 && sizeof(Snapshot) == 232 && sizeof(Counts) == 32);
static_assert(sizeof(DockStatusLayout) == 144 && sizeof(PanelGeometry) == 56);
static_assert(std::is_trivially_copyable_v<Spot> && sizeof(Spot) == 32 && sizeof(Hits) == 48);

extern "C" {
HRESULT hd_panel_create(HWND, void**);
void hd_panel_destroy(void*);
HRESULT hd_panel_reset(void*);
float hd_panel_height(const Counts*);
HRESULT hd_status_image(const void*, const Snapshot*, unsigned, unsigned, std::uint32_t*);
HRESULT hd_panel_present(void*, const Snapshot*, const PanelGeometry*, unsigned, Hits*);
HRESULT hd_panel_input(void*, Feedback, unsigned, float, float, Hits*);
int hd_panel_tick(void*, WidgetRect*);
void hd_panel_hit(const void*, float*, float*, Target*);
}

bool HasPixels(const std::shared_ptr<const WidgetBitmap>& image) {
    return image && image->width && image->height && image->width <= 512 && image->height <= 512 &&
           image->pixels.size() == image->width * image->height;
}

// All text and pixels are borrowed only until the single synchronous Rust call returns.
Snapshot Capture(const PanelView& v, std::vector<Row>& rows) {
    const auto& d = v.devices;
    const auto& s = v.status;
    rows.reserve(d.tray.size() + d.wireless.networks.size() + d.paired.size() +
                 d.outputs.size() + d.mixer.size() + d.power.plans.size() + v.options.size() + v.toggles.size());
    if (v.page == Page::Background) for (const auto& item : d.tray) {
        Row r{item.label, nullptr, 0, 0, RowKind::Tray, 0, 0, 0};
        const auto& image = item.image;
        if (HasPixels(image)) {
            r.pixels = image->pixels.data();
            r.width = image->width;
            r.height = image->height;
        }
        rows.push_back(r);
    }
    for (const auto& net : d.wireless.networks)
        rows.push_back({net.displayName.empty() ? net.ssid : net.displayName, nullptr, 0, 0, RowKind::Network, net.signal, net.connected, net.secure});
    for (const auto& device : d.paired)
        rows.push_back({device.name, nullptr, 0, 0, RowKind::Paired, device.battery.value_or(-1), device.connected, device.paired});
    for (const auto& out : d.outputs)
        rows.push_back({out.name, nullptr, 0, 0, RowKind::Output, 0, out.active, out.headphones});
    for (const auto& app : d.mixer)
        rows.push_back({app.title, nullptr, 0, 0, RowKind::Session, app.volume, app.muted, 0});
    for (const auto& plan : d.power.plans)
        rows.push_back({plan.name, nullptr, 0, 0, RowKind::Plan, 0, plan.active, 0});
    auto radio = [](std::optional<bool> state) { return state ? static_cast<int>(*state) : -1; };
    for (const auto& option : v.options)
        rows.push_back({option.label, nullptr, 0, 0, RowKind::Option, radio(option.enabled), 0, 0});
    if (v.page == Page::Main || v.page == Page::Sound) {
        static const std::wstring empty;
        for (std::size_t i = 0; i < v.toggles.size(); ++i) {
            if (v.toggles[i]) rows.push_back({empty, nullptr, 0, 0, RowKind::Toggle,
                static_cast<int>(PanelView::Toggles[i]), *v.toggles[i], 0});
        }
    }
    static const std::wstring caps = L"A", english = L"EN", emptyName;
    for (unsigned i = 0; i < v.usage.rings.size(); ++i)
        rows.push_back({emptyName, nullptr, 0, 0, RowKind::Usage, v.usage.rings[i], (v.usage.refreshing ? 1u : 0u) | (v.usage.cliUnavailable ? 2u : 0u), i});
    if (v.page == Page::Usage && v.usage.lines) {
        for (const auto& line : *v.usage.lines) {
            rows.push_back({line.title, nullptr, 0, 0, RowKind::Limit, line.used, 0, 0});
            rows.push_back({line.reset, nullptr, 0, 0, RowKind::Reset, 0, 0, 0});
        }
    }
    if (v.page == Page::Start) {
        rows.reserve(rows.size() + v.start.size() + 1);
        rows.push_back({v.search, nullptr, 0, 0, RowKind::Search, 0, v.synced, !v.category.empty() && v.search.empty()});
        for (const auto& tile : v.start) {
            Row row{tile.name, nullptr, 0, 0, tile.header ? RowKind::Group : RowKind::App, 0, tile.pinned, 0};
            if (HasPixels(tile.image)) {
                row.pixels = tile.image->pixels.data();
                row.width = tile.image->width;
                row.height = tile.image->height;
            }
            rows.push_back(row);
        }
    }
    return {v.networkName, s.date, s.time, s.imeBadge, s.capsLock ? caps : s.input.empty() ? english : s.input,
            v.message, s.batteryLabel, &v.layout,
            rows.data(), rows.size(), static_cast<unsigned>(v.page), v.theme.accent, v.theme.dark,
            v.theme.transparency, v.quiet, v.focus, v.mixer, s.audioAvailable ? s.audioVolume : -1,
            s.audioMuted, s.networkConnected, s.networkWifi, static_cast<unsigned>(std::clamp(s.networkSignal / 25, 0, 4)),
            d.wireless.blocked, radio(d.wifi), radio(d.bluetooth), d.brightness.value_or(-1),
            d.power.mode ? static_cast<int>(*d.power.mode) : -1, s.batteryAvailable ? s.batteryPercent : -1,
            s.batteryAc, s.batteryCharging, s.batteryPowerSaver, v.tilePage, v.readingBrightness,
            v.passwordLength ? static_cast<int>(*v.passwordLength) : -1};
}
} // namespace

SmoothSurface::~SmoothSurface() { Detach(); }
bool SmoothSurface::Attach(HWND window) {
    return host_ || (window && SUCCEEDED(hd_panel_create(window, &host_)));
}
std::shared_ptr<const WidgetBitmap> SmoothSurface::StatusImage(const PanelView& v) {
    const auto& layout = v.layout;
    const float scale = layout.dpi / 96.f;
    const float w = std::ceil(layout.width * scale), h = std::ceil(layout.height * scale);
    if (!host_ || !(w > 0 && h > 0 && w <= 8192 && h <= 8192 && w * h <= 4194304)) return {};
    auto out = std::make_shared<WidgetBitmap>();
    out->width = static_cast<unsigned>(w);
    out->height = static_cast<unsigned>(h);
    out->pixels.resize(out->width * out->height);
    std::vector<Row> rows;
    const auto snapshot = Capture(v, rows);
    if (FAILED(hd_status_image(host_, &snapshot, out->width, out->height, out->pixels.data()))) return {};
    return out;
}
void SmoothSurface::Reset() {
    if (host_ && FAILED(hd_panel_reset(host_))) Detach();
}
void SmoothSurface::Detach() {
    if (host_) hd_panel_destroy(host_);
    host_ = nullptr;
}
Target SmoothSurface::Hit(float& x, float& y) const {
    Target hit{};
    if (host_) hd_panel_hit(host_, &x, &y, &hit);
    return hit;
}
int SmoothSurface::Tick(WidgetRect& bounds) { return host_ ? hd_panel_tick(host_, &bounds) : -1; }
bool SmoothSurface::Present(PanelView& v, const PanelGeometry& geometry, bool closing) {
    if (!host_) return false;
    std::vector<Row> rows;
    const auto snapshot = Capture(v, rows);
    Hits hits(v);
    const bool ok = SUCCEEDED(hd_panel_present(host_, &snapshot, &geometry, closing, &hits));
    hits.Apply(v);
    return ok;
}
void SmoothSurface::Input(Feedback op, std::uint32_t place, float x, float y) {
    if (host_) hd_panel_input(host_, op, place, x, y, nullptr);
}
bool SmoothSurface::Scroll(PanelView& v, float delta) {
    if (!host_ || delta == 0 || (delta < 0 ? v.scroll <= 0 : v.scroll >= v.scrollLimit)) return false;
    Hits hits(v);
    if (FAILED(hd_panel_input(host_, Feedback::Scroll, 0, 0, delta, &hits))) {
        v.spots.clear();
        return false;
    }
    hits.Apply(v);
    return true;
}

bool PanelView::InTiles(float x, float y) const {
    if (page != Page::Main || mixer) return false;
    return x >= body.x && x < body.x + body.width && y >= body.y && y < body.y + body.height;
}
bool PanelView::ChangeTiles(int direction) {
    if (page != Page::Main || mixer || !direction) return false;
    const auto next = static_cast<unsigned>(std::clamp(static_cast<int>(tilePage) + direction, 0, 1));
    if (tilePage == next) return false;
    tilePage = next;
    return true;
}
float PanelView::Height() const {
    const auto& d = devices;
    const Counts n{static_cast<unsigned>(page),
                   static_cast<unsigned>(d.tray.size()), static_cast<unsigned>(d.outputs.size()),
                   static_cast<unsigned>(d.mixer.size()), static_cast<unsigned>(d.power.plans.size()),
                   d.brightness.has_value(), status.batteryAvailable, d.power.mode.has_value()};
    return hd_panel_height(&n);
}
std::uint32_t PanelView::Place(Target t) const {
    const auto* s = Find(t);
    return s ? s->place : 0;
}
int Spot::Percentage(float x) const {
    const float inset = target.command == Command::Channel ? 6.f : bounds.height * .5f;
    const float p = std::clamp((x - bounds.x - inset) / std::max(1.f, bounds.width - 2.f * inset), 0.f, 1.f);
    return static_cast<int>(std::lround(p * 100.f));
}
const Spot* PanelView::Find(Target target) const {
    for (const auto& spot : spots) if (spot.target == target) return &spot;
    return nullptr;
}
Target PanelView::Hit(float x, float y) const {
    // Smooth adds smaller targets (e.g. a chevron) after their containing tile.
    for (auto it = spots.rbegin(); it != spots.rend(); ++it) {
        const auto& r = it->bounds;
        if (x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height) return it->target;
    }
    return {};
}
} // namespace lume::platform::windows::control_center
