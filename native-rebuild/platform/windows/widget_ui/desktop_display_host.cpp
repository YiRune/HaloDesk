#include "platform/windows/widget_ui/desktop_display_host.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>

namespace lume::platform::windows {
UINT DesktopDisplayHost::ReadyMessage() {
    static const UINT message = RegisterWindowMessageW(L"Lume.DesktopDisplayReady.v1");
    return message;
}
namespace {
using namespace lume::window_ids;
constexpr auto& SurfaceClass = DesktopDisplayClass;
constexpr UINT_PTR InputSubclass = 0x4c445350;
constexpr UINT PlaceFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;

struct Group {
    std::uint64_t epoch = 0;
    DisplayMode mode = DisplayMode::Desktop;
    HWND anchor = nullptr;
    bool initialized = false;
};
struct Slot {
    DisplayToken token;
    HWND input = nullptr;
    DisplayBand band = DisplayBand::Widget;
    std::uint64_t groupId = 0;
    int role = 0;
    Group group;
    std::uint64_t seq = 0, revision = 0, dirtyBase = 0;
    POINT origin{};
    SIZE size{};
    std::shared_ptr<const WidgetBitmap> bitmap;
    BYTE opacity = 255;
    RECT dirty{};
    bool visible = false, partial = false, pending = false, moved = false;
};

// Only immutable frames and small commands cross this lock. Window creation,
// placement, rendering and destruction all run outside it on the pump thread.
struct Mailbox {
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HDESK desktop = GetThreadDesktop(GetCurrentThreadId());
    DPI_AWARENESS_CONTEXT dpi = GetThreadDpiAwarenessContext();
    std::mutex lock;
    std::map<std::uint64_t, Slot> slots;
    std::uint64_t next = 0;
    bool layout = true, hostChanged = true;
    std::atomic<bool> stopping{false}, healthy{true};
    ~Mailbox() { if (wake) CloseHandle(wake); }
    Slot* Find(DisplayToken token) {
        const auto it = slots.find(token.id);
        return it != slots.end() && it->second.token.generation == token.generation ? &it->second : nullptr;
    }
    bool Current(const Slot& snapshot, bool checkFrame = true) {
        std::lock_guard guard(lock);
        const auto* slot = Find(snapshot.token);
        return slot && !stopping && slot->visible == snapshot.visible &&
            slot->group.mode == snapshot.group.mode && slot->group.anchor == snapshot.group.anchor &&
            (!checkFrame || slot->revision == snapshot.revision);
    }
    void Signal(bool reorder = false) {
        layout |= reorder;
        SetEvent(wake);
    }
};

LRESULT CALLBACK VisualProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_PRINTCLIENT) {
        const auto* surface = reinterpret_cast<LayeredSurface*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (surface && surface->Pixels()) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = static_cast<LONG>(surface->Width());
            info.bmiHeader.biHeight = -static_cast<LONG>(surface->Height());
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            SetDIBitsToDevice(reinterpret_cast<HDC>(w), 0, 0, surface->Width(), surface->Height(),
                0, 0, 0, surface->Height(), surface->Pixels(), &info, DIB_RGB_COLORS);
        }
        return 0;
    }
    if (message == WM_CLOSE || (message == WM_SYSCOMMAND &&
        ((w & 0xfff0) == SC_CLOSE || (w & 0xfff0) == SC_MINIMIZE))) return 0;
    if (message == WM_NCDESTROY) {
        const auto input = static_cast<HWND>(GetPropW(window, DesktopCompanionOwnerProp));
        if (DisplayForInput(input) == window) RemovePropW(input, OwnerDisplaySurfaceProp);
        RemovePropW(window, DesktopCompanionOwnerProp);
        RemovePropW(window, DisplayHostThreadProp);
        desktop_peek::Forget(window);
    }
    return DefWindowProcW(window, message, w, l);
}

struct Surface {
    HWND window = nullptr;
    HANDLE marker = nullptr;
    LayeredSurface pixels;
    std::uint64_t seq = 0;
    POINT origin{};
    bool presented = false;
    bool Alive() const {
        return window && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId() &&
               GetPropW(window, DisplayHostThreadProp) == marker;
    }
    ~Surface() { if (Alive()) DestroyWindow(window); }
    bool Create(const Slot& slot) {
        presented = false;
        pixels.Release();
        window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            SurfaceClass, L"", WS_POPUP, slot.origin.x, slot.origin.y, 1, 1,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) return false;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&pixels));
        desktop_peek::SetExcluded(window, true);
        marker = reinterpret_cast<HANDLE>(slot.token.id);
        if (!SetPropW(window, DisplayHostThreadProp, marker) ||
            !SetPropW(window, DesktopCompanionOwnerProp, slot.input) ||
            !PostMessageW(slot.input, DesktopDisplayHost::ReadyMessage(), static_cast<WPARAM>(slot.token.id), reinterpret_cast<LPARAM>(window))) {
            DestroyWindow(window);
            window = nullptr;
            return false;
        }
        return true;
    }
    bool Present(Mailbox& mail, const Slot& slot) {
        if (!presented || seq != slot.seq) {
            if (!pixels.Upload(*slot.bitmap, slot.size.cx, slot.size.cy) || !mail.Current(slot)) return false;
            const RECT* dirty = presented && slot.partial && seq == slot.dirtyBase ? &slot.dirty : nullptr;
            if (!pixels.Compose(window, slot.origin, slot.size, {}, slot.opacity, dirty)) return false;
            seq = slot.seq;
            presented = true;
        } else if (origin.x != slot.origin.x || origin.y != slot.origin.y) {
            if (!mail.Current(slot) || !SetWindowPos(window, nullptr, slot.origin.x, slot.origin.y, 0, 0,
                SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER)) return false;
        }
        origin = slot.origin;
        return true;
    }
};

void WakeGlass(HWND input) {
    const auto glass = static_cast<HWND>(GetPropW(input, window_layer::OwnerGlassSurfaceProp));
    if (LocalWindow(glass) && GetPropW(glass, GlassSurfaceOwnerProp) == input &&
        !GetPropW(glass, GlassRestackPendingProp)) {
        SetPropW(glass, GlassRestackPendingProp, reinterpret_cast<HANDLE>(1));
        if (!PostMessageW(glass, GlassRestackMessage, 0, 0)) RemovePropW(glass, GlassRestackPendingProp);
    }
}

struct Member {
    const Slot* slot;
    HWND window;
    unsigned rank;
    unsigned visualRank = UINT_MAX;
    HWND firstRemaining = nullptr;
};
bool Topmost(HWND window) { return (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }
void Bind(HWND window, HWND host) {
    if (GetWindow(window, GW_OWNER) != host)
        SetWindowLongPtrW(window, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(host));
}
void Stack(Mailbox& mail, std::vector<Member>& members, HWND host) {
    if (members.empty()) return;
    // Take one z-order snapshot. A live comparison during sort would not
    // be transitive if Explorer or the UI moved an input concurrently.
    unsigned rank = 0;
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        for (auto& member : members) {
            if (member.slot->input == w) member.rank = rank;
            if (member.window == w && member.slot->group.mode == DisplayMode::Desktop &&
                IsWindowVisible(w) && !Topmost(w)) member.visualRank = rank;
        }
        ++rank;
    }
    for (auto& member : members) for (const auto& other : members)
        if (member.slot->groupId == other.slot->groupId) member.rank = std::min(member.rank, other.rank);
    std::sort(members.begin(), members.end(), [](const Member& a, const Member& b) {
        if (a.slot->band != b.slot->band) return a.slot->band > b.slot->band;
        if (a.rank != b.rank) return a.rank < b.rank;
        if (a.slot->groupId != b.slot->groupId) return a.slot->groupId < b.slot->groupId;
        return a.slot->role > b.slot->role;
    });

    // Order the visible desktop members by lifting a new leader, never by
    // dropping a display through the glass its render thread still owns.
    // A suffix minimum identifies the frontmost not-yet-placed visual using
    // the same snapshot as the sort, even if its input is trailing Progman.
    HWND first = nullptr;
    unsigned firstRank = UINT_MAX;
    for (auto it = members.rbegin(); it != members.rend(); ++it) {
        if (it->visualRank < firstRank) {
            firstRank = it->visualRank;
            first = it->window;
        }
        it->firstRemaining = first;
    }
    // Explorer may already have crossed an app. Keep the last real ceiling
    // above the host instead of discarding it together with the covered apps.
    HWND ceiling = desktop_level::ApplicationCeiling(host, host != nullptr);
    // During activation an app may already be in front while its separate
    // background is still at the old depth. Ask that worker to catch up.
    // Keeping all real application windows as ceilings, do not demote a
    // composed widget through its own material to chase that moving canvas.
    if (first && ceiling && IsClass(ceiling, GlassSurfaceClass)) {
        const auto owner = static_cast<HWND>(GetPropW(ceiling, GlassSurfaceOwnerProp));
        if (LocalWindow(owner) && desktop_level::Above(owner, first) && desktop_level::Above(first, ceiling)) {
            WakeGlass(owner);
            ceiling = desktop_level::ApplicationCeiling(host, host != nullptr, ceiling);
        }
    }
    HWND previous = nullptr;
    std::map<std::uint64_t, HWND> groupTail;
    for (const auto& member : members) {
        const auto& slot = *member.slot;
        const HWND w = member.window;
        if (!mail.Current(slot, false) || DisplayForInput(slot.input) != w || window_layer::Suppressed(slot.input)) continue;
        const bool desktop = slot.group.mode == DisplayMode::Desktop;
        const bool summoned = slot.group.mode == DisplayMode::Summoned;
        HWND after = groupTail[slot.groupId];
        if (desktop) {
            // Follow a correctly placed input, never one still trailing
            // Progman in Win+D. Higher visual bands are a hard upper bound.
            if (!after) after = IsWindow(slot.group.anchor) ? slot.group.anchor : slot.input;
            if ((host && !desktop_level::Above(after, host)) || Topmost(after)) {
                after = host ? GetWindow(host, GW_HWNDPREV) : nullptr;
                while (after && (after == w || GetPropW(after, DisplayHostThreadProp) ||
                                 !IsWindowVisible(after) || IsClass(after, GlassSurfaceClass)))
                    after = GetWindow(after, GW_HWNDPREV);
            }
            if (!after || Topmost(after)) after = ceiling;
            const auto head = member.firstRemaining;
            if (head && (after == head || desktop_level::Above(head, after))) {
                // Only an application ceiling may force a downward crossing.
                // The input exists solely for hit testing. Its reordering cannot
                // take precedence over the already composed display/glass pair.
                after = GetWindow(head, GW_HWNDPREV);
                // Never use another asynchronous material as the insertion
                // anchor. Its worker can move it below our own glass between
                // the snapshot and SetWindowPos. Reapply the app ceiling below.
                while (after && (!IsWindowVisible(after) || IsClass(after, GlassSurfaceClass)))
                    after = GetWindow(after, GW_HWNDPREV);
                if (after && Topmost(after)) after = nullptr;
            }
            if (ceiling && (!after || desktop_level::Above(after, ceiling))) after = ceiling;
            if (previous && (!after || desktop_level::Above(after, previous))) after = previous;
            if (!after) after = host ? HWND_TOP : HWND_BOTTOM;
            // A visible topmost HWND must go directly below its final normal
            // anchor. HWND_NOTOPMOST would expose it over apps for one frame.
            if (GetWindow(w, GW_OWNER) != host || Topmost(w)) {
                Bind(w, nullptr);
                if (!SetWindowPos(w, after ? after : HWND_BOTTOM, 0, 0, 0, 0, PlaceFlags) || Topmost(w))
                    SetWindowPos(w, HWND_BOTTOM, 0, 0, 0, 0, PlaceFlags);
                Bind(w, host);
            }
        } else {
            Bind(w, nullptr);
            // Dock's already promoted input pair is a stable ceiling. A tray
            // menu can open between Summon and this asynchronous frame.
            if (summoned && slot.group.anchor && !Topmost(slot.group.anchor)) continue;
            if (!after) after = summoned && !slot.group.anchor ? HWND_TOPMOST : slot.group.anchor;
            if (summoned && slot.band == DisplayBand::Dock && slot.group.anchor && !Topmost(w)) {
                // Insertion after the *last* topmost HWND can keep a normal
                // window in the normal band. Enter between the two topmost
                // inputs first, still below any newer tray menu, then tuck
                // the visual under its final sibling in the same band.
                const HWND upper = GetWindow(slot.group.anchor, GW_HWNDPREV);
                if (!upper || !Topmost(upper) || !SetWindowPos(w, upper, 0, 0, 0, 0, PlaceFlags)) continue;
            }
            if (!summoned && !IsWindow(after)) {
                ShowWindow(w, SW_HIDE);
                continue;
            }
        }
        if (!mail.Current(slot, false) || window_layer::Suppressed(slot.input)) continue;
        const bool visible = IsWindowVisible(w) != FALSE;
        const bool inPlace = after == HWND_TOPMOST ? Topmost(w) :
            (after == HWND_BOTTOM ? !GetWindow(w, GW_HWNDNEXT) : GetWindow(w, GW_HWNDPREV) == after);
        if (!visible || !inPlace) {
            if (!SetWindowPos(w, after, 0, 0, 0, 0, PlaceFlags | (visible ? 0 : SWP_SHOWWINDOW) |
                              (inPlace ? SWP_NOZORDER : 0))) {
                ShowWindow(w, SW_HIDE);
                continue;
            }
        }
        if (desktop) previous = w;
        groupTail[slot.groupId] = w;
        WakeGlass(slot.input);
    }
}

void Run(Mailbox& mail) {
    if (!SetThreadDesktop(mail.desktop)) return;
    if (mail.dpi) SetThreadDpiAwarenessContext(mail.dpi);
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = VisualProc;
    cls.lpszClassName = SurfaceClass;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    std::map<std::uint64_t, Surface> surfaces;
    std::vector<Slot> slots;
    std::vector<Member> members;
    HWND host = nullptr;
    bool retry = false;
    while (!mail.stopping) {
        const DWORD result = MsgWaitForMultipleObjectsEx(1, &mail.wake, retry ? 1000 : INFINITE,
                                                        QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result == WAIT_FAILED) return;
        MSG message{};
        for (int n = 0; n < 64 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++n) {
            if (message.message == WM_QUIT) return;
            DispatchMessageW(&message);
        }
        if (mail.stopping) break;
        if (result != WAIT_OBJECT_0 && result != WAIT_TIMEOUT) continue;
        slots.clear();
        members.clear();
        bool layout, hostChanged;
        const bool lostHost = host && !IsWindow(host);
        {
            std::lock_guard guard(mail.lock);
            hostChanged = std::exchange(mail.hostChanged, false) || retry || lostHost;
            layout = std::exchange(mail.layout, false) || hostChanged;
            for (auto& item : mail.slots) {
                if (!layout && !item.second.pending && !item.second.moved) continue;
                slots.push_back(item.second);
                item.second.pending = item.second.moved = false;
                item.second.partial = false;
            }
        }
        retry = false;
        if (layout) for (auto it = surfaces.begin(); it != surfaces.end();) {
            if (std::none_of(slots.begin(), slots.end(), [&](const Slot& s) { return s.token.id == it->first; }))
                it = surfaces.erase(it);
            else ++it;
        }
        if (slots.empty()) continue;
        if (hostChanged) {
            desktop_level::InvalidateHostCache();
            host = desktop_level::Host();
            if (host && IsHungAppWindow(host)) host = nullptr;
        }
        for (const auto& slot : slots) {
            if (!LocalWindow(slot.input)) continue;
            auto& surface = surfaces[slot.token.id];
            if (!surface.Alive()) {
                if (mail.Current(slot, false) && !surface.Create(slot)) retry = true;
                continue;
            }
            const HWND w = surface.window;
            if (DisplayForInput(slot.input) != w) continue; // UI hasn't acknowledged creation yet.
            if (!slot.visible || slot.group.mode == DisplayMode::Hidden || window_layer::Suppressed(slot.input)) {
                if (IsWindowVisible(w)) {
                    ShowWindow(w, SW_HIDE);
                    WakeGlass(slot.input);
                }
                Bind(w, nullptr);
                continue;
            }
            if (!slot.bitmap) continue;
            if (!surface.Present(mail, slot)) {
                if (mail.Current(slot)) retry = true;
                // A canceled reveal must not reshow the opaque frame cached
                // before SmartHide. The next successful frame requests layout.
                if (!surface.presented || !IsWindowVisible(w)) continue;
            }
            if (layout) members.push_back({&slot, w, UINT_MAX});
            else if (!IsWindowVisible(w)) {
                // The first frame may arrive after the registration batch.
                std::lock_guard guard(mail.lock);
                mail.Signal(true);
            }
        }
        if (layout) Stack(mail, members, host);
    }
}

struct Worker {
    std::shared_ptr<Mailbox> mail = std::make_shared<Mailbox>();
    std::thread thread;
    Worker() {
        if (!mail->wake) { mail->healthy = false; return; }
        try {
            thread = std::thread([queue = mail] {
                try { Run(*queue); } catch (...) { /* release HWNDs on their creating thread */ }
                queue->healthy = false;
            });
        } catch (...) { mail->healthy = false; }
    }
    ~Worker() {
        if (!thread.joinable()) return;
        mail->stopping = true;
        SetEvent(mail->wake);
        // Process teardown only. A hung Explorer must never strand process
        // exit. The thread keeps its own reference to the mailbox on timeout.
        if (WaitForSingleObject(thread.native_handle(), 500) == WAIT_OBJECT_0) thread.join();
        else thread.detach();
    }
};
Mailbox& Queue() {
    static Worker worker;
    return *worker.mail;
}

void InputChanged(HWND input, const WINDOWPOS* pos = nullptr) {
    auto& mail = Queue();
    // Explorer may temporarily hide the input during Show Desktop. A genuine
    // lifecycle hide clears wanted, while policy suppression always wins.
    const bool retained = window_layer::WantsDesktop(input) && window_layer::desktopForeground &&
        (!IsWindowVisible(input) || IsIconic(input)) && window_layer::desktopForeground();
    const bool suppressed = window_layer::Suppressed(input);
    const bool shown = IsWindowVisible(input) && !IsIconic(input);
    std::lock_guard guard(mail.lock);
    for (auto& item : mail.slots) {
        auto& slot = item.second;
        if (slot.input != input) continue;
        const bool visible = (shown || (slot.band != DisplayBand::Dock && retained)) && !suppressed;
        // On fullscreen exit only DockDesktopLayer::Place knows if SmartHide
        // still applies. Keep both members hidden until its next decision.
        if (slot.band == DisplayBand::Dock && suppressed) {
            for (auto& other : mail.slots) if (other.second.groupId == slot.groupId) {
                other.second.group.mode = DisplayMode::Hidden;
                ++other.second.revision;
            }
        }
        const bool reorder = !pos || !(pos->flags & SWP_NOZORDER) || slot.visible != visible;
        const bool move = pos && !(pos->flags & SWP_NOMOVE) && slot.band != DisplayBand::Dock;
        if (!move && !reorder) return;
        if (move) { slot.origin = {pos->x, pos->y}; slot.moved = true; }
        slot.visible = visible;
        ++slot.revision;
        mail.Signal(reorder);
        return;
    }
}
LRESULT CALLBACK InputProc(HWND input, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR id) {
    if (message == DesktopDisplayHost::ReadyMessage()) {
        const auto display = reinterpret_cast<HWND>(l);
        if (id == w && LocalWindow(display) && GetPropW(display, DisplayHostThreadProp) == reinterpret_cast<HANDLE>(id) &&
            GetPropW(display, DesktopCompanionOwnerProp) == input) {
            window_layer::RegisterDisplayCompanion(input, display);
            InputChanged(input);
            return DefSubclassProc(input, message, w, l);
        }
        return 0;
    }
    if (message == WM_WINDOWPOSCHANGED && l) InputChanged(input, reinterpret_cast<WINDOWPOS*>(l));
    if (message == WM_NCDESTROY) DesktopDisplayHost::Retire({id, 1});
    return DefSubclassProc(input, message, w, l);
}
} // namespace

DisplayToken DesktopDisplayHost::Register(HWND input, DisplayBand band, std::uint64_t groupId, int roleOrder) {
    if (!input || GetWindowThreadProcessId(input, nullptr) != GetCurrentThreadId() || !IsHealthy()) return {};
    auto& mail = Queue();
    Slot slot;
    slot.input = input;
    slot.band = band;
    slot.groupId = groupId;
    slot.role = roleOrder;
    slot.visible = IsWindowVisible(input) && !IsIconic(input) && !window_layer::Suppressed(input);
    {
        std::lock_guard guard(mail.lock);
        for (const auto& item : mail.slots) if (item.second.input == input) return {};
        slot.token = {++mail.next, 1}; // IDs never reused, including across HWND reuse.
    }
    if (!SetWindowSubclass(input, InputProc, InputSubclass, static_cast<DWORD_PTR>(slot.token.id))) return {};
    desktop_level::notifyDisplayHost = &DesktopDisplayHost::NotifyHostChanged;
    window_layer::displayPolicyChanged = [](HWND window) { InputChanged(window); };
    std::lock_guard guard(mail.lock);
    for (const auto& item : mail.slots) if (item.second.groupId == groupId) slot.group = item.second.group;
    mail.slots.emplace(slot.token.id, slot);
    mail.hostChanged = true;
    mail.Signal(true);
    return slot.token;
}

void DesktopDisplayHost::Publish(DisplayToken token, std::uint64_t seq, POINT origin, SIZE size,
                                 std::shared_ptr<const WidgetBitmap> bitmap, BYTE opacity, const RECT* dirty) {
    if (!token.id || !bitmap || size.cx <= 0 || size.cy <= 0 || bitmap->width > LONG_MAX || bitmap->height > LONG_MAX ||
        static_cast<unsigned>(size.cx) > bitmap->width || static_cast<unsigned>(size.cy) > bitmap->height ||
        bitmap->pixels.size() != static_cast<std::size_t>(bitmap->width) * bitmap->height) return;
    auto& mail = Queue();
    std::shared_ptr<const WidgetBitmap> previous;
    std::lock_guard guard(mail.lock);
    auto* slot = mail.Find(token);
    if (!slot || (slot->bitmap && seq <= slot->seq)) return;
    const RECT bounds{0, 0, size.cx, size.cy};
    RECT clipped{};
    // Dock rotates immutable snapshots of one logical stage. Damage describes
    // the delta from the preceding publication, including the vacated area.
    const bool sameStage = slot->bitmap == bitmap || (slot->band == DisplayBand::Dock && slot->bitmap &&
        slot->bitmap->width == bitmap->width && slot->bitmap->height == bitmap->height);
    const bool partial = dirty && sameStage && slot->seq + 1 == seq &&
        slot->size.cx == size.cx && slot->size.cy == size.cy &&
        slot->opacity == opacity && IntersectRect(&clipped, &bounds, dirty);
    if (!slot->pending) slot->dirtyBase = slot->seq;
    if (partial && slot->pending && slot->partial) UnionRect(&clipped, &clipped, &slot->dirty);
    slot->partial = partial && (!slot->pending || slot->partial);
    slot->dirty = clipped;
    slot->pending = true;
    previous = std::exchange(slot->bitmap, std::move(bitmap));
    slot->seq = seq;
    slot->origin = origin;
    slot->size = size;
    slot->opacity = opacity;
    ++slot->revision;
    mail.Signal();
}
void DesktopDisplayHost::Move(DisplayToken token, POINT origin) {
    if (!token.id) return;
    auto& mail = Queue();
    std::lock_guard guard(mail.lock);
    if (auto* slot = mail.Find(token)) {
        if (slot->origin.x == origin.x && slot->origin.y == origin.y) return;
        slot->origin = origin;
        slot->moved = true;
        ++slot->revision;
        mail.Signal();
    }
}
void DesktopDisplayHost::SetGroupState(std::uint64_t groupId, std::uint64_t epoch, DisplayMode mode, HWND anchor) {
    auto& mail = Queue();
    std::lock_guard guard(mail.lock);
    bool changed = false;
    for (auto& item : mail.slots) {
        auto& slot = item.second;
        if (slot.groupId != groupId || (slot.group.initialized && epoch <= slot.group.epoch)) continue;
        if (slot.group.initialized && slot.group.mode == mode && slot.group.anchor == anchor) {
            slot.group.epoch = epoch;
            continue;
        }
        slot.group = {epoch, mode, anchor, true};
        ++slot.revision;
        changed = true;
    }
    if (changed) mail.Signal(true);
}
void DesktopDisplayHost::NotifyHostChanged() {
    auto& mail = Queue();
    std::lock_guard guard(mail.lock);
    mail.hostChanged = true;
    mail.Signal(true);
}
void DesktopDisplayHost::Retire(DisplayToken token) {
    if (!token.id) return;
    auto& mail = Queue();
    Slot retired;
    {
        std::lock_guard guard(mail.lock);
        auto* slot = mail.Find(token);
        if (!slot) return;
        retired = std::move(*slot);
        mail.slots.erase(token.id);
        mail.layout = true;
    }
    RemoveWindowSubclass(retired.input, InputProc, InputSubclass);
    const auto display = static_cast<HWND>(GetPropW(retired.input, OwnerDisplaySurfaceProp));
    window_layer::UnregisterDisplayCompanion(retired.input, display);
    SetEvent(mail.wake);
}
bool DesktopDisplayHost::IsHealthy() { return Queue().healthy; }

namespace {
bool ApplyRegion(HWND input, HRGN region) {
    if (!region) return false;
    if (SetWindowRgn(input, region, FALSE)) return true; // system takes ownership
    DeleteObject(region);
    return false;
}
HRGN PixelRegion(const std::vector<RECT>& runs, LONG width, LONG height) {
    if (runs.empty()) return CreateRectRgn(0, 0, 0, 0);
    const auto bytes = runs.size() * sizeof(RECT);
    if (bytes > MAXDWORD - sizeof(RGNDATAHEADER)) return nullptr;
    std::vector<BYTE> storage(sizeof(RGNDATAHEADER) + bytes);
    auto* data = reinterpret_cast<RGNDATA*>(storage.data());
    data->rdh = {sizeof(RGNDATAHEADER), RDH_RECTANGLES, static_cast<DWORD>(runs.size()),
                 static_cast<DWORD>(bytes), {0, 0, width, height}};
    std::memcpy(data->Buffer, runs.data(), bytes);
    return ExtCreateRegion(nullptr, static_cast<DWORD>(storage.size()), data);
}
} // namespace
bool DesktopWidgetDisplay::Start(HWND input, DisplayBand band) {
    token_ = DesktopDisplayHost::Register(input, band, reinterpret_cast<std::uintptr_t>(input), 0);
    return token_.id != 0;
}
void DesktopWidgetDisplay::Stop() {
    DesktopDisplayHost::Retire(std::exchange(token_, {}));
    for (auto& buffer : buffers_) buffer.reset();
    mask_.clear();
    masked_ = false;
}
bool DesktopWidgetDisplay::SetShape(HWND input, const std::vector<WidgetRect>& rects, unsigned dpi) {
    const float scale = dpi / 96.f;
    const HRGN mask = CreateRectRgn(0, 0, 0, 0);
    if (!mask) return false;
    for (const auto& rect : rects) {
        if (rect.width <= 0 || rect.height <= 0) continue;
        const HRGN part = CreateRectRgn(static_cast<int>(std::floor(rect.x * scale)),
            static_cast<int>(std::floor(rect.y * scale)), static_cast<int>(std::ceil((rect.x + rect.width) * scale)),
            static_cast<int>(std::ceil((rect.y + rect.height) * scale)));
        const bool ok = part && CombineRgn(mask, mask, part, RGN_OR) != ERROR;
        if (part) DeleteObject(part);
        if (!ok) { DeleteObject(mask); return false; }
    }
    return ApplyRegion(input, mask);
}
bool DesktopWidgetDisplay::Present(HWND input, unsigned width, unsigned height,
                                   const std::vector<std::uint32_t>& pixels, const POINT* position, bool fixedShape) {
    RECT bounds{};
    if (!token_.id || !width || !height || pixels.size() != static_cast<std::size_t>(width) * height ||
        !GetWindowRect(input, &bounds) || !DesktopDisplayHost::IsHealthy()) return false;
    const POINT at = position ? *position : POINT{bounds.left, bounds.top};
    const SIZE size{static_cast<LONG>(width), static_cast<LONG>(height)};
    if (position && (at.x != bounds.left || at.y != bounds.top || bounds.right - bounds.left != size.cx ||
        bounds.bottom - bounds.top != size.cy) && !SetWindowPos(input, nullptr, at.x, at.y, size.cx, size.cy,
        SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER)) return false;

    // The slot and one in-flight upload can each retain a frame. Reuse only
    // exclusively owned storage, including during a long stall in the shell.
    std::shared_ptr<WidgetBitmap> frame;
    for (auto& buffer : buffers_) {
        if (buffer && buffer.use_count() != 1) continue;
        if (!buffer) buffer = std::make_shared<WidgetBitmap>();
        frame = buffer;
        break;
    }
    if (!frame) frame = std::make_shared<WidgetBitmap>();
    frame->width = width;
    frame->height = height;
    if (fixedShape) frame->pixels = pixels;
    else if (!ExtractMask(input, size, pixels, frame->pixels)) return false;
    DesktopDisplayHost::Publish(token_, ++sequence_, at, size, std::move(frame));
    return true;
}
bool DesktopWidgetDisplay::PrepareAcrylic(HWND input, unsigned width, unsigned height,
                                          std::vector<std::uint32_t>& pixels) {
    if (!width || !height || pixels.size() != static_cast<std::size_t>(width) * height) return false;
    return ExtractMask(input, {static_cast<LONG>(width), static_cast<LONG>(height)}, pixels, pixels);
}
bool DesktopWidgetDisplay::ExtractMask(HWND input, SIZE size, const std::vector<std::uint32_t>& pixels,
                                       std::vector<std::uint32_t>& visual) {
    // A scanline mask also handles annular widgets, clipped organizer
    // reveals, empty glyphs and transparent margins outside the pane.
    std::vector<RECT> runs;
    runs.reserve(size.cy);
    visual.resize(pixels.size());
    std::size_t index = 0;
    for (LONG y = 0; y < size.cy; ++y) {
        LONG start = -1;
        for (LONG x = 0; x < size.cx; ++x, ++index) {
            const auto pixel = pixels[index];
            const auto alpha = pixel >> 24;
            visual[index] = alpha == 1 ? 0 : pixel;
            if (alpha && start < 0) start = x;
            if (!alpha && start >= 0) {
                runs.push_back({start, y, x, y + 1});
                start = -1;
            }
        }
        if (start >= 0) runs.push_back({start, y, size.cx, y + 1});
    }
    if (!masked_ || runs.size() != mask_.size() ||
        (!runs.empty() && std::memcmp(runs.data(), mask_.data(), runs.size() * sizeof(RECT)))) {
        if (!ApplyRegion(input, PixelRegion(runs, size.cx, size.cy))) return false;
        mask_.swap(runs);
        masked_ = true;
    }
    return true;
}
} // namespace lume::platform::windows
