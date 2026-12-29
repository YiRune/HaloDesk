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
enum class RowKind : unsigned {
    Tray, Network, Paired, Output, Session, Plan, Option, Toggle, Usage, Limit, Reset, Search, Group, App,
    Preedit, Display, UsageCard = 16, MainTrayEmbed = 17, PowerMenu = 20, AppMenu, PendingUpdate, TraySummary,
    Calendar = 40, Greeting, LongDate, Summary, Cell, Task, TaskTime, Notes, Sender, Subject, Body, Timestamp,
    Track, Artist, Timer, Upcoming, TrackSource, QuickTile = 70
};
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
    unsigned displays, adjusting;
};
struct Counts {
    unsigned page, tray, outputs, sessions, plans, brightness, battery, mode, embedTray;
};
struct Hits {
    Spot* data;
    std::size_t capacity, count = 0;
    WidgetRect body{};
    float scroll = 0, limit = 0;
    explicit Hits(PanelView& v) {
        // Only visible controls are exported, including at most 1 target per tray item.
        v.spots.resize(96 + 2 * v.start.size() + v.devices.tray.size() + v.devices.power.plans.size() +
                       v.devices.outputs.size() + 2 * v.devices.mixer.size() + v.options.size() + v.displayNames.size() +
                       (v.usage.cards ? v.usage.cards->size() : 0));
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
static_assert(sizeof(Row) == 48 && sizeof(Snapshot) == 240 && sizeof(Counts) == 36);
static_assert(sizeof(DockStatusLayout) == 144 && sizeof(PanelGeometry) == 60);
static_assert(std::is_trivially_copyable_v<Spot> && sizeof(Spot) == 32 && sizeof(Hits) == 48);

extern "C" {
HRESULT hd_panel_create(HWND, void**);
void hd_panel_destroy(void*);
HRESULT hd_panel_reset(void*);
float hd_panel_width(unsigned page);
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
                 d.outputs.size() + d.mixer.size() + d.power.plans.size() + v.options.size() + v.toggles.size() +
                 PanelView::TilesPerPage + v.usage.rings.size());
    static const std::wstring empty;
    if (v.embedTray || v.backgroundFromMain) {
        const bool dragging = v.embedTrayDrag >= 0 &&
                              static_cast<std::size_t>(v.embedTrayDrag) < v.devices.tray.size();
        const unsigned active = (v.embedTray ? 1u : 0u) | (dragging ? 2u : 0u);
        const unsigned secondary = (v.backgroundFromMain ? 1u : 0u) |
                                   (dragging ? (static_cast<unsigned>(v.embedTrayDrag) << 1) : 0u);
        rows.push_back({empty, nullptr, 0, 0, RowKind::MainTrayEmbed,
                        static_cast<int>(std::min(v.embedTrayRow, v.EmbedTrayMaxRow())),
                        active, secondary});
    }
    const bool includeTray = v.page == Page::Background || (v.page == Page::Main && v.embedTray);
    if (includeTray && !v.traySummary.empty())
        rows.push_back({v.traySummary, nullptr, 0, 0, RowKind::TraySummary, 0, 0, 0});
    if (includeTray) for (const auto& item : d.tray) {
        const auto reg = item.registration;
        Row r{item.hoverText.empty() ? item.label : item.hoverText, nullptr, 0, 0, RowKind::Tray, item.alert ? 1 : 0,
              static_cast<unsigned>(reg & 0xffffffffu), static_cast<unsigned>(reg >> 32)};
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
    for (std::size_t i = 0; i < v.displayNames.size(); ++i)
        rows.push_back({v.displayNames[i], nullptr, 0, 0, RowKind::Display, 0, v.displayIndex == i, 0});
    for (const auto& app : d.mixer)
        rows.push_back({app.title, nullptr, 0, 0, RowKind::Session, app.volume, app.muted, 0});
    for (const auto& plan : d.power.plans)
        rows.push_back({plan.name, nullptr, 0, 0, RowKind::Plan, 0, plan.active, 0});
    auto radio = [](std::optional<bool> state) { return state ? static_cast<int>(*state) : -1; };
    for (const auto& option : v.options)
        rows.push_back({option.label, nullptr, 0, 0, RowKind::Option, radio(option.enabled), 0, 0});
    const auto visibleTiles = v.CurrentTiles();
    if (v.ShowingTiles()) {
        for (unsigned i = 0; i < visibleTiles.size(); ++i) {
            const unsigned slot = v.tilePage * PanelView::TilesPerPage + i;
            const auto preview = slot == v.tileTo ? v.tileFrom : slot == v.tileFrom ? v.tileTo : slot;
            const auto image = preview < v.tileOrder.size() ? v.tileOrder[preview] : visibleTiles[i];
            rows.push_back({empty, nullptr, 0, 0, RowKind::QuickTile, static_cast<int>(visibleTiles[i]),
                            v.MovingTile() ? (slot == v.tileTo ? 2u : slot == v.tileFrom ? 1u : 3u) : 0u,
                            static_cast<unsigned>(image)});
        }
    }
    if (v.page == Page::Main || v.page == Page::Sound) {
        for (std::size_t i = 0; i < v.toggles.size(); ++i) {
            if (v.toggles[i] && std::find(visibleTiles.begin(), visibleTiles.end(), PanelView::Toggles[i]) != visibleTiles.end())
                rows.push_back({empty, nullptr, 0, 0, RowKind::Toggle,
                static_cast<int>(PanelView::Toggles[i]), *v.toggles[i], 0});
        }
    }
    static const std::wstring caps = L"A", english = L"EN", emptyName;
    for (unsigned i = 0; i < v.usage.rings.size(); ++i)
        rows.push_back({emptyName, nullptr, 0, 0, RowKind::Usage, v.usage.rings[i], (v.usage.refreshing ? 1u : 0u) | (v.usage.cliUnavailable ? 2u : 0u), i});
    if (v.page == Page::Usage && v.usage.cards && !v.usage.cards->empty()) {
        for (std::size_t idx = 0; idx < v.usage.cards->size(); ++idx) {
            const auto& card = (*v.usage.cards)[idx];
            const bool isExpanded = std::find(v.expandedUsageCards.begin(), v.expandedUsageCards.end(), card.id) !=
                                    v.expandedUsageCards.end();
            const bool hasDetails = !card.details.empty();
            const unsigned flags = (card.activeAccount ? 1u : 0u) | (isExpanded ? 2u : 0u) |
                                   (hasDetails ? 4u : 0u) | (card.multiAccount ? 8u : 0u);
            rows.push_back({card.title, nullptr, 0, 0, RowKind::UsageCard, card.peakUsed, flags,
                            static_cast<unsigned>(idx)});
            for (const auto& m : card.summary) {
                rows.push_back({m.label, nullptr, 0, 0, RowKind::Limit, m.used, m.expired ? 2u : 0u, 0});
                rows.push_back({m.reset, nullptr, 0, 0, RowKind::Reset, 0, 0, 0});
            }
            if (isExpanded) {
                for (const auto& m : card.details) {
                    rows.push_back({m.label, nullptr, 0, 0, RowKind::Limit, m.used,
                                    1u | (m.expired ? 2u : 0u), 0});
                    rows.push_back({m.reset, nullptr, 0, 0, RowKind::Reset, 0, 0, 0});
                }
            }
        }
    } else if (v.page == Page::Usage && v.usage.lines) {
        for (const auto& line : *v.usage.lines) {
            rows.push_back({line.title, nullptr, 0, 0, RowKind::Limit, line.used, 0, 0});
            rows.push_back({line.reset, nullptr, 0, 0, RowKind::Reset, 0, 0, 0});
        }
    }
    if (v.page == Page::Clock) {
        const auto& clock = v.clock;
        const auto add = [&](RowKind kind, const std::wstring& text, int value = 0, unsigned flags = 0, unsigned key = 0) {
            rows.push_back({text, nullptr, 0, 0, kind, value, flags, key});
        };
        add(RowKind::Calendar, clock.title, static_cast<int>(clock.level),
            (clock.expanded ? 1u : 0u) | (clock.agenda ? 2u : 0u) | (clock.writable ? 4u : 0u),
            static_cast<unsigned>(clock.weekStart));
        add(RowKind::Greeting, clock.greeting, clock.minutes);
        add(RowKind::LongDate, clock.date);
        add(RowKind::Summary, clock.summary, clock.selected.year * 12 + clock.selected.month - 1);
        add(RowKind::Timer, emptyName, clock.remaining, clock.timerTotal);
        if (clock.upcomingIndex >= 0) add(RowKind::Upcoming, clock.upcoming, clock.upcomingIndex);
        const auto& track = clock.track;
        if (!track.id.empty()) {
            const auto& c = track.controls;
            const auto flags = (track.playing ? 1u : 0u) | (c.previous ? 2u : 0u) |
                               (c.next ? 4u : 0u) | (track.canOpen ? 8u : 0u) |
                               (track.canSeek ? 16u : 0u);
            Row row{track.title, nullptr, 0, 0, RowKind::Track, track.position, flags, static_cast<unsigned>(track.duration)};
            if (HasPixels(track.cover)) {
                row.pixels = track.cover->pixels.data();
                row.width = track.cover->width;
                row.height = track.cover->height;
            }
            rows.push_back(row);
            add(RowKind::Artist, track.artist);
            if (!track.sourceName.empty() || track.sourceCount > 1)
                add(RowKind::TrackSource, track.sourceName, static_cast<int>(track.sourceCount));
        }
        if (clock.expanded) for (const auto& cell : clock.cells) {
            add(RowKind::Cell, cell.label, calendar::IsValidDate(cell.date) ? cell.date.day : 0,
                (cell.current ? 1u : 0u) | (cell.today ? 2u : 0u) | (cell.selected ? 4u : 0u) | (cell.scheduled ? 8u : 0u));
        }
        for (const auto& task : clock.tasks) {
            add(RowKind::Task, task.title, 0, task.completed);
            add(RowKind::TaskTime, task.time);
        }
        if (clock.notes) {
            static const std::wstring unavailable = L"暂时无法打开此应用，点击重试";
            add(RowKind::Notes, emptyName, static_cast<int>(clock.notes->access));
            for (const auto& item : clock.notes->items) {
                Row sender{item.app, nullptr, 0, 0, RowKind::Sender, 0, 0, item.id};
                if (HasPixels(item.icon)) {
                    sender.pixels = item.icon->pixels.data();
                    sender.width = item.icon->width;
                    sender.height = item.icon->height;
                }
                rows.push_back(sender);
                add(RowKind::Subject, item.title);
                add(RowKind::Body, clock.failedNote == item.id ? unavailable : item.body);
                add(RowKind::Timestamp, item.time);
            }
        }
    }
    if (v.page == Page::Start) {
        rows.reserve(rows.size() + v.start.size() + 2);
        rows.push_back({v.search, nullptr, 0, 0, RowKind::Search, 0, v.fileReads, 0});
        if (!v.preedit.empty())
            rows.push_back({v.preedit, nullptr, 0, 0, RowKind::Preedit, 0, 0, v.preeditCursor});
        for (const auto& tile : v.start) {
            const bool selected = tile.header && &tile != &v.start.front() && v.search.empty() &&
                                  !v.category.empty() && tile.name == v.category;
            Row row{tile.name, nullptr, 0, 0, tile.header ? RowKind::Group : RowKind::App,
                    tile.header ? 0 : static_cast<int>(tile.menuFlags), tile.pinned, selected};
            if (HasPixels(tile.image)) {
                row.pixels = tile.image->pixels.data();
                row.width = tile.image->width;
                row.height = tile.image->height;
            }
            rows.push_back(row);
        }
    }
    if (v.updatePending && (v.page == Page::Main || v.page == Page::Start))
        rows.push_back({emptyName, nullptr, 0, 0, RowKind::PendingUpdate, 0, 0, 0});
    if (v.menu.owner.command == Command::SessionMenu && (v.page == Page::Main || v.page == Page::Start))
        rows.push_back({emptyName, nullptr, 0, 0, RowKind::PowerMenu, 0, v.menu.x, v.menu.y});
    if (v.menu.owner.command == Command::LaunchApp && v.page == Page::Start && v.menu.owner.index < v.start.size())
        rows.push_back({emptyName, nullptr, 0, 0, RowKind::AppMenu, static_cast<int>(v.menu.owner.index), v.menu.x, v.menu.y});
    return {v.networkName, s.date, s.time, s.imeBadge, s.capsLock ? caps : s.input.empty() ? english : s.input,
            v.message, s.batteryLabel, &v.layout,
            rows.data(), rows.size(), static_cast<unsigned>(v.page), v.theme.accent, v.theme.dark,
            v.theme.transparency, v.quiet, v.focus, v.mixer, s.audioAvailable ? s.audioVolume : -1,
            s.audioMuted, s.networkConnected, s.networkWifi, static_cast<unsigned>(std::clamp(s.networkSignal / 25, 0, 4)),
            d.wireless.blocked, radio(d.wifi), radio(d.bluetooth), d.brightness.value_or(-1),
            d.power.mode ? static_cast<int>(*d.power.mode) : -1, s.batteryAvailable ? s.batteryPercent : -1,
            s.batteryAc, s.batteryCharging, s.batteryPowerSaver, v.tilePage, v.readingBrightness,
            v.passwordLength ? static_cast<int>(*v.passwordLength) : -1, v.displays, static_cast<unsigned>(v.adjusting)};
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
bool SmoothSurface::ShowTip(const PanelView& v, Target target) {
    if (!host_) return false;
    const auto place = v.Place(target);
    return place && SUCCEEDED(hd_panel_input(host_, Feedback::Hover, place, 1.f, 0.f, nullptr));
}
bool SmoothSurface::Focus(PanelView& v, Target t) {
    if (!host_) return false;
    const auto place = v.Place(t);
    const bool seek = !place && !v.menu.Open() && !v.category.empty() && t.command == Command::LaunchApp;
    if (!place && !seek) return false;
    // Smooth may bring a keyboard target into view. Export its updated scroll and hit map together.
    Hits hits(v);
    const auto result = hd_panel_input(host_, seek ? Feedback::FocusApp : Feedback::Focus,
                                       seek ? t.index : place, 0, 0, &hits);
    hits.Apply(v);
    return SUCCEEDED(result) && v.Find(t);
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

bool SmoothSurface::ScrollEmbedded(PanelView& v) {
    if (!host_ || !v.ShowingTiles() || !v.embedTray) return false;
    Hits hits(v);
    const auto result = hd_panel_input(host_, Feedback::EmbedScroll, v.embedTrayRow, 0, 0, &hits);
    hits.Apply(v);
    return SUCCEEDED(result);
}

RECT Spot::ScreenRect(const RECT& panel, unsigned dpi) const {
    const auto px = [dpi](float dip) { return std::lround(dip * dpi / 96.f); };
    return {panel.left + px(bounds.x), panel.top + px(bounds.y),
            panel.left + px(bounds.x + bounds.width), panel.top + px(bounds.y + bounds.height)};
}

void PanelView::RestoreTiles(const std::vector<std::string>& ids) {
    static_assert(dock::QuickTileIds.size() == DefaultTiles.size());
    auto out = tileOrder.begin();
    const auto append = [&](Command cmd) {
        if (std::find(tileOrder.begin(), out, cmd) == out) *out++ = cmd;
    };
    for (const auto& id : ids) {
        const auto& names = dock::QuickTileIds;
        const auto it = std::find(names.begin(), names.end(), std::string_view(id));
        if (it != names.end()) append(DefaultTiles[static_cast<std::size_t>(it - names.begin())]);
    }
    for (const auto cmd : DefaultTiles) append(cmd);
    CancelTile();
}
PanelView::VisibleTiles PanelView::CurrentTiles() const {
    VisibleTiles result{};
    if (page == Page::Sound) result[0] = Command::Microphone;
    else if (ShowingTiles() && tilePage < 2)
        std::copy_n(tileOrder.begin() + tilePage * TilesPerPage, TilesPerPage, result.begin());
    return result;
}
unsigned PanelView::TileSlot(Target t) const {
    if (!ShowingTiles() || menu.Open() || t.index != 0 || !Find(t)) return NoTile;
    const auto it = std::find(tileOrder.begin(), tileOrder.end(), t.command);
    const auto i = static_cast<unsigned>(it - tileOrder.begin());
    return i / TilesPerPage == tilePage ? i : NoTile;
}
bool PanelView::DropTile(unsigned slot, const std::function<bool(const std::vector<std::string>&)>& save) {
    const auto from = tileFrom;
    CancelTile();
    if (from >= NoTile || slot >= NoTile || from == slot) return true;
    auto next = tileOrder;
    std::swap(next[from], next[slot]);
    std::vector<std::string> ids;
    for (const auto cmd : next) {
        const auto it = std::find(DefaultTiles.begin(), DefaultTiles.end(), cmd);
        if (it == DefaultTiles.end()) return false;
        ids.emplace_back(dock::QuickTileIds[static_cast<std::size_t>(it - DefaultTiles.begin())]);
    }
    if (!save || !save(ids)) return false;
    tileOrder = next;
    return true;
}
bool PanelView::InTiles(float x, float y) const {
    if (!ShowingTiles() || menu.Open()) return false;
    return x >= body.x && x < body.x + body.width && y >= body.y && y < body.y + body.height;
}
unsigned PanelView::EmbedTrayMaxRow() const {
    if (!embedTray || devices.tray.empty()) return 0;
    const auto totalRows = static_cast<unsigned>((devices.tray.size() + EmbedTrayCols - 1) / EmbedTrayCols);
    return totalRows > EmbedTrayMaxRows ? totalRows - EmbedTrayMaxRows : 0;
}
bool PanelView::ScrollEmbedTray(int wheelDelta) {
    if (!ShowingTiles() || !embedTray || !wheelDelta) return false;
    const unsigned maxRow = EmbedTrayMaxRow();
    const unsigned clamped = std::min(embedTrayRow, maxRow);
    if (!maxRow) {
        const bool changed = embedTrayRow != 0;
        embedTrayRow = 0;
        return changed;
    }
    int notches = wheelDelta / WHEEL_DELTA;
    if (notches == 0) notches = wheelDelta > 0 ? 1 : -1;
    const int next = std::clamp(static_cast<int>(clamped) - notches, 0, static_cast<int>(maxRow));
    if (static_cast<unsigned>(next) == embedTrayRow) return false;
    embedTrayRow = static_cast<unsigned>(next);
    return true;
}
bool PanelView::InEmbedTray(float x, float y, Target hit) const {
    if (!ShowingTiles() || !embedTray || menu.Open()) return false;
    if (hit.command == Command::Tray) return true;
    const float contentH = devices.tray.empty()
                               ? 28.f
                               : static_cast<float>(std::min<std::size_t>(
                                     (devices.tray.size() + EmbedTrayCols - 1) / EmbedTrayCols, EmbedTrayMaxRows)) *
                                     40.f;
    const float cardH = 8.f + 24.f + contentH + 8.f;
    const float tilesBottom = body.y + body.height;
    const float cardTop = tilesBottom + 10.f;
    const float cardBottom = cardTop + cardH;
    return x >= 16.f && x < Width - 16.f && y >= cardTop && y < cardBottom;
}
bool PanelView::ChangeTiles(int direction) {
    if (!ShowingTiles() || menu.Open() || !direction) return false;
    const auto next = static_cast<unsigned>(std::clamp(static_cast<int>(tilePage) + direction, 0, 1));
    if (tilePage == next) return false;
    tilePage = next;
    return true;
}
float PanelView::PanelWidth() const { return hd_panel_width(static_cast<unsigned>(page)); }
float PanelView::Height() const {
    const auto& d = devices;
    const Counts n{static_cast<unsigned>(page),
                   static_cast<unsigned>(d.tray.size()), static_cast<unsigned>(d.outputs.size()),
                   static_cast<unsigned>(d.mixer.size()), static_cast<unsigned>(d.power.plans.size()),
                   d.brightness.has_value(), status.batteryAvailable, d.power.mode.has_value(),
                   embedTray ? 1u : 0u};
    return hd_panel_height(&n) + (page == Page::Clock && !clock.track.id.empty() ? 126.f : 0.f);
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
bool PanelView::MenuDivider(float x, float y) const {
    // Keep the last highlight across a separator. Hit-testing for clicks
    // stays empty in the gap, including between power actions.
    if (!menu.Open()) return false;
    for (std::size_t i = 1; i < spots.size(); ++i) {
        const auto& a = spots[i - 1].bounds;
        const auto& b = spots[i].bounds;
        if (y >= a.y + a.height && y < b.y && x >= b.x && x < b.x + b.width) return true;
    }
    return false;
}
Target PanelView::CategoryFocus(Target from, WPARAM key, bool shift) const {
    if (menu.Open() || category.empty()) return {};
    const Target close{Command::CloseCategory};
    auto app = [](const Spot& s) { return s.target.command == Command::LaunchApp; };
    const auto first = std::find_if(spots.begin(), spots.end(), app);
    if (first == spots.end() || first->target.index >= start.size()) return close;
    std::size_t begin = first->target.index, end = begin + 1;
    while (begin && !start[begin - 1].header) --begin;
    while (end < start.size() && !start[end].header) ++end;
    if (key == VK_HOME) return {Command::LaunchApp, static_cast<unsigned>(begin)};
    if (key == VK_END) return {Command::LaunchApp, static_cast<unsigned>(end - 1)};
    const bool prev = key == VK_UP || key == VK_LEFT || (key == VK_TAB && shift);
    if (from == close) return {Command::LaunchApp, static_cast<unsigned>(prev ? end - 1 : begin)};
    if (from.command != Command::LaunchApp || from.index < begin || from.index >= end)
        return prev ? std::find_if(spots.rbegin(), spots.rend(), app)->target : first->target;
    // Read the column count from the painted row so keyboard and pointer geometry agree.
    std::size_t step = 1;
    if (key == VK_UP || key == VK_DOWN) {
        step = static_cast<std::size_t>(std::count_if(first, spots.end(), [&](const Spot& s) {
            return app(s) && s.bounds.y == first->bounds.y;
        }));
    }
    if (prev ? from.index - begin < step : end - from.index <= step) return close;
    return {Command::LaunchApp, static_cast<unsigned>(prev ? from.index - step : from.index + step)};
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
