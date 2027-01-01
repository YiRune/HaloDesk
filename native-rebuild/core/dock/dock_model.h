#pragma once
#include "core/organizer/organizer_model.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lume::dock {
// Persist stable names independently of translated labels and command numbers.
inline constexpr std::array<std::string_view, 16> QuickTileIds{
    "quiet", "focus", "appearance", "screenshot", "picker", "night", "cast", "accessibility",
    "airplane", "hotspot", "vpn", "energySaver", "nearby", "captions", "project", "rotation"};
// The control center at the Dock's right end (Kind::SystemTray), shown while
// Preferences::controlCenter is on. Paired with systemTrayAvailable in ui/dock.js.
inline constexpr bool SystemTrayAvailable = true;
inline constexpr std::size_t MaxPinned = 32, MaxAdded = 200, MaxOrder = 1000,
                                 MaxPreferencesBytes = 512 * 1024, MaxCollections = 32,
                                 MaxCategories = 32, MaxCategoryPaths = MaxAdded, MaxTrayOrder = 512,
                                 MaxStartPins = 512, MaxStartPinIdLength = 2048;
inline constexpr int Columns = 7, Rows = 3, PageSize = Columns * Rows;

// Paths are normalized UTF-8 local paths (organizer::NormalizeLocalPath).
// Appearance values are integer DIPs/percentages so the settings page can
// adjust them one unit at a time.
inline constexpr int MinIconScale = 50, MaxIconScale = 120, DefaultIconScale = 100;
inline constexpr int DefaultReflectionRatio = 50, DefaultReflectionTransparency = 50;
inline constexpr int MinPosition = 0, MaxPosition = 100, DefaultPosition = 50;
inline constexpr int MinBottomOffset = 0, MaxBottomOffset = 160, DefaultBottomOffset = 0;
inline constexpr int MinIconSpacing = 4, MaxIconSpacing = 24, DefaultIconSpacing = 10;
inline constexpr int MinLaunchpadScale=60,MaxLaunchpadScale=140,DefaultLaunchpadScale=100;
inline constexpr int MinLaunchpadIconScale=50,MaxLaunchpadIconScale=120,DefaultLaunchpadIconScale=100;
inline constexpr unsigned DefaultSummonShortcutCode=2093; // Win+Insert
inline constexpr int PositionCenter=0,PositionLeft=1,PositionRight=2;
enum class Edge { Bottom, Top, Left, Right };
enum class SummonMode { Shortcut, Edge };
constexpr const char* SummonModeName(SummonMode mode) {
    return mode == SummonMode::Edge ? "edge" : "shortcut";
}
constexpr bool Vertical(Edge edge) { return edge == Edge::Left || edge == Edge::Right; }
constexpr bool ValidEdge(Edge edge) { return edge >= Edge::Bottom && edge <= Edge::Right; }
inline constexpr const char* EdgeName(Edge edge) {
    switch (edge) {
    case Edge::Top: return "top";
    case Edge::Left: return "left";
    case Edge::Right: return "right";
    default: return "bottom";
    }
}
inline constexpr int MinPositionOffset=0,MaxPositionOffset=50,DefaultPositionOffset=0;
bool ValidPosition(int);
bool ValidPositionMode(int);
bool ValidPositionOffset(int);
bool ValidBottomOffset(int);
bool ValidIconSpacing(int);
bool ValidSummonShortcut(unsigned) noexcept;
bool ValidLumePosition(int, std::size_t pinnedCount);
struct Collection {
    std::string id, title;
    std::vector<std::string> paths;  // normalized local paths; hidden from the flat launchpad
};
struct Preferences {
    bool enabled = false;
    bool frosted = false;
    bool acrylic = false;
    bool transparent = false;  // no material: a fully transparent bar ("无")
    bool reflection = false;   // mirrored icons below the row
    int reflectionRatio = DefaultReflectionRatio;
    int reflectionTransparency = DefaultReflectionTransparency;
    bool systemTray = false;   // retired status strip; kept only so old files round-trip
    bool controlCenter = true; // Lume control center at the right edge
    bool showNotificationArea = true;
    bool nativeSystemPanel = false;
    bool embedTrayInControlCenter = true;
    bool showStatusNetwork = true;
    bool showStatusVolume = true;
    bool showStatusBattery = true;
    bool showImeIndicator = true;
    bool showClock = true;
    bool topmost = false;       // float above normal windows; step back for fullscreen/maximized
    bool showRunning = true;   // separate running-app section; pinned running state is retained
    bool runningPreview = false;
    bool showStartMenu = true;
    bool startMenuUsesLaunchpad = false;  // takes priority over startMenuUsesSmooth when true
    bool startMenuUsesSmooth = true;      // default Start action when launchpad is false
    bool launchpadEnabled = true;
    Edge edge = Edge::Bottom;
    int screen = -1;
    std::string screenIdentity;
    bool summonEnabled = false;
    SummonMode summonMode = SummonMode::Shortcut;
    unsigned summonShortcutCode = DefaultSummonShortcutCode;
    int iconScale = DefaultIconScale;
    int position = DefaultPosition;  // horizontal percentage of available desktop space
    int positionMode = PositionCenter; // center, left or right
    int positionOffset = DefaultPositionOffset; // percentage of the half-width toward center
    int bottomOffset = DefaultBottomOffset;  // extra distance above the default bottom margin, in DIPs
    int iconSpacing = DefaultIconSpacing;  // DIPs before iconScale is applied
    int launchpadScale=DefaultLaunchpadScale;
    int launchpadIconScale=DefaultLaunchpadIconScale;
    int bounce = 1; // 0 critical damping, 1 gentle, 2 original Smooth springs
    bool launchpadMaximized = false;      // the launchpad fills the work area above the Dock
    bool launchpadTransparent = false;    // keep original fully transparent Launchpad without dark backdrop
    bool lumeVisible = true;              // whether the Lume manager icon is shown
    int lumePosition = 0;                 // insertion slot among pinned items (0 = first)
    std::vector<std::string> pinned;  // Dock order around the optional Lume item.
    std::vector<std::string> added;   // Launchpad items besides the desktop.
    std::vector<std::string> order;   // Launchpad arrangement; unlisted items follow by name.
    std::vector<std::string> removed; // Desktop paths the user removed from the launchpad.
    std::vector<Collection> collections;  // launchpad folders; their paths are hidden from the flat grid
    std::vector<std::string> dockCollections;  // collection ids in display order
    // For each id, the number of apps + Lume before it, counting Lume even
    // while hidden. Empty means all zero (the original v1 leading groups).
    std::vector<std::size_t> dockCollectionSlots;
    std::vector<std::string> trayOrder;  // opaque tray-item order keys (no titles/paths)
    std::vector<std::wstring> startPins;        // manually pinned Start stable app IDs
    std::vector<std::wstring> startHiddenPins;  // hidden native Start pinned stable app IDs (mutually exclusive)
    std::vector<std::string> quickTileOrder;
    bool categoriesEnabled = false;
    bool categoriesInitialized = false; // An explicit empty list means the user cleared their groups.
    std::vector<Collection> categories;  // custom categories, independent of collections; paths may repeat across categories
    bool showStatusCapsule = true;
    bool showStatusUsage = true;
    // Unset inherits showClock for legacy callers/configs; set explicitly for independent date visibility.
    std::optional<bool> showStatusDate;
    bool showStatusBatteryPercent = true;
    bool showImeBadge = true;
    bool showTrayBadge = true;
    bool showClockBadge = true;
    bool minimizeToDock = true; // Only choose a native animation destination, never change SPI on restore.
};
constexpr bool StatusDate(const Preferences& value) noexcept {
    return value.showStatusDate.value_or(value.showClock);
}
using TextKey = organizer::TextKey;
bool Valid(const Preferences&, const TextKey& pathKey);
bool Encode(const Preferences&, std::string& output);
bool Decode(const std::string& input, Preferences& output, const TextKey& pathKey);

enum class EntryKind { File, Collection, Window, Command };
enum class QuickCommandId { Lock, Sleep, RestartExplorer, Settings, TaskManager };
struct QuickCommand {
    QuickCommandId id = QuickCommandId::Lock;
    std::string command;
    std::string title;
    std::string subtitle;
    std::string keywords;
};
struct CalcResult {
    bool valid = false;
    double value = 0.0;
    std::string formatted;
    std::string expression;
};
struct HotkeySpec {
    unsigned modifiers = 0;  // bit0=Alt, bit1=Ctrl, bit2=Shift, bit3=Win
    unsigned vk = 0;
    bool valid = false;
};
CalcResult EvaluateExpression(std::string_view input);
const std::vector<QuickCommand>& AllQuickCommands();
std::vector<QuickCommand> MatchQuickCommands(std::string_view query, const TextKey& searchKey);
HotkeySpec ParseHotkeyString(std::string_view text);

struct Entry {
    std::string path, name;
    bool added = false;
    bool collection = false;
    std::string collectionId;
    std::vector<std::string> previewPaths;  // Display only: first four members in saved order.
    EntryKind kind = EntryKind::File;
    std::uint64_t windowHandle = 0;
    std::string subtitle;
    QuickCommandId quickCommand = QuickCommandId::Lock;
};
std::string EntryName(std::string_view normalizedPath);
std::string CollectionKey(std::string_view id);
bool IsCollectionKey(std::string_view value);
const Collection* FindCollection(const Preferences&, std::string_view id);
const Collection* FindCategory(const Preferences&, std::string_view id);
// Desktop and user-added paths merged, de-duplicated by path key and ordered
// by display name; an added path that is also on the desktop stays "added".
// Paths contained in a collection are replaced by one collection entry.
std::vector<Entry> LaunchpadItems(const std::vector<std::string>& desktop, const std::vector<std::string>& added,
                                  const std::vector<std::string>& order, const TextKey& pathKey, const TextKey& searchKey,
                                  const std::vector<Collection>& collections = {},
                                  const std::vector<std::string>& removed = {});
// Current contents of one collection, in stored order.
std::vector<Entry> CollectionItems(const Collection&, const TextKey& pathKey);
// The arrangement after moving items[from] to index `to` (paths, at most MaxOrder).
std::vector<std::string> Moved(const std::vector<Entry>& items, std::size_t from, std::size_t to);
// Every whitespace-separated term must occur in the name (NFKC lowercase keys).
std::vector<Entry> Filter(const std::vector<Entry>&, std::string_view query, const TextKey& searchKey);
int PageCount(std::size_t items);
std::vector<Entry> PageItems(const std::vector<Entry>&, int page);

enum class Kind { Launchpad, Lume, Pinned, Running, Separator, Collection, Window, SystemTray, StartMenu, NotificationArea, Network, Volume, Battery, ImeIndicator, Clock };
constexpr bool IsDockPin(Kind kind) {
    return kind == Kind::Pinned || kind == Kind::Collection || kind == Kind::Lume;
}
enum class ProgressState { None, Normal, Paused, Error };
struct TitleProgress {
    float value = -1.f;  // -1 = none, 0..1 = determinate
    ProgressState state = ProgressState::None;
};
// Zero-injection progress parser for window titles (browsers, Explorer copy/move,
// archivers, installers, IDM, launchers, build terminals).
TitleProgress ParseTitleProgress(std::string_view title);
constexpr bool IsSystemRightItem(Kind kind) {
    return kind == Kind::NotificationArea ||
           kind == Kind::Network || kind == Kind::Volume ||
           kind == Kind::Battery || kind == Kind::SystemTray ||
           kind == Kind::ImeIndicator || kind == Kind::Clock;
}
struct RunningApp {
    std::string executable, name;
    bool asWindows = false;  // shown as its window thumbnails instead of a running icon
    std::uint64_t frontWindow = 0;
    float progress = -1.f;
    ProgressState progressState = ProgressState::None;
    // Captured by the existing enumeration. A single-window group needs no allocation.
    std::uint32_t frontProcess = 0;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> otherWindows;
};
// A program window shown at the end of the Dock as a live thumbnail: every
// window of a program that is not pinned, and minimized windows of pinned ones.
struct ProgramWindow {
    std::string executable, title;
    std::uint64_t handle = 0;
    bool minimized = false;
};
struct Item {
    Kind kind = Kind::Pinned;
    std::string path, name;
    bool running = false;
    // Pinned items carry their index in Preferences::pinned. The Lume item
    // carries its insertion slot among those pinned items. This keeps
    // activation and drag commits independent of the visible item index.
    std::size_t orderIndex = static_cast<std::size_t>(-1);
    std::vector<std::string> previewPaths;
    std::uint64_t window = 0;  // Window item or representative window in running-app preview mode.
    std::string target;        // the program a pinned shortcut starts; empty when path is the program
    // Pinned: a running program from the pinned program's install folder that
    // stands for it (a launcher whose UI runs as another executable).
    std::string runningProgram;
    // Runtime-only attention/progress indicators (never persisted).
    bool attention = false;
    float progress = -1.f;
    ProgressState progressState = ProgressState::None;
};
// Items the user can drag to a new place, and those that can be dragged off.
bool Movable(const Item&);
bool Removable(const Item&);
// Stable identity of an item across rebuilds, for its animation state.
// Several minimized windows can share one program.
std::string MotionKey(const Item&);
// Program windows follow everything else, after a separator, in the order given.
// Moves the control center back to the right end after windows were appended.
void KeepControlCenterLast(std::vector<Item>& items);
void AppendWindows(std::vector<Item>&, const std::vector<ProgramWindow>&);
// targets[i] is pinned[i] with a shortcut resolved to its program (or the
// pinned path itself). Running programs follow a separator in first-seen order
// when showRunning is on; pinned running dots and activation targets are always kept.
std::vector<Item> DockItems(const std::vector<std::string>& pinned, const std::vector<std::string>& targets,
                            const std::vector<RunningApp>& running, const TextKey& pathKey,
                            bool lumeVisible = true, int lumePosition = 0,
                            std::string_view lumePath = {}, bool systemTray = false, bool showRunning = true,
                            bool runningPreview = false);
std::vector<Item> DockItemsFor(const Preferences&, const std::vector<std::string>& targets,
                            const std::vector<RunningApp>& running, const TextKey& pathKey,
                            std::string_view lumePath = {}, bool managerOpen = false);

enum class Change { Invalid, Unchanged, Changed, Limit };
Change Pin(Preferences&, std::string_view path, const TextKey& pathKey);
Change Unpin(Preferences&, std::string_view path, const TextKey& pathKey);
bool IsPinned(const Preferences&, std::string_view path, const TextKey& pathKey);
Change Add(Preferences&, const std::vector<std::string>& paths, const TextKey& pathKey);
// Launchpad-aware add: skips paths already on the desktop, in `added`, or inside
// collections so they never consume a MaxAdded slot; restores removed desktop items;
// atomic on Invalid or Limit; leaves pinned items and original Add() unchanged.
Change AddToLaunchpad(Preferences&, const std::vector<std::string>& paths,
                      const std::vector<std::string>& desktop, const TextKey& pathKey);
Change RemoveAdded(Preferences&, std::string_view path, const TextKey& pathKey);
// Removes an item from the flat launchpad: drops it from `added` and, when it
// is on the desktop, hides it there (the file itself is untouched). Adding the
// path again shows it once more.
Change RemoveFromLaunchpad(Preferences&, std::string_view path, const std::vector<std::string>& desktop,
                           const TextKey& pathKey);
Change MovePinned(Preferences&, std::size_t from, std::size_t to);
// Pins at `index` (clamped), or moves an already pinned path there.
Change PinAt(Preferences&, std::string_view path, std::size_t index, const TextKey& pathKey);
// Visible fixed section only (apps, collections and visible Lume). Internal
// moves exclude the dragged icon. Outside drops count all icons at the gap.
Change MoveDockItem(Preferences&, const Item&, std::size_t slot, const TextKey& pathKey);
Change DropDockPaths(Preferences&, const std::vector<std::string>& paths, std::size_t slot,
                     const TextKey& pathKey, std::string_view lumePath = {});
Change Arrange(Preferences&, std::vector<std::string> order, const TextKey& pathKey);
Change CreateCollection(Preferences&, std::string id, std::string title);
Change RenameCollection(Preferences&, std::string_view id, std::string_view title);
// Removes only the collection; its paths stay alive in `added` and become
// visible in the flat launchpad again.
Change DeleteCollection(Preferences&, std::string_view id, const TextKey& pathKey = {},
                        std::string_view lumePath = {});
Change AddToCollection(Preferences&, std::string_view id, const std::vector<std::string>& paths, const TextKey& pathKey);
Change RemoveFromCollection(Preferences&, std::string_view id, std::string_view path, const TextKey& pathKey);
Change ArrangeCollection(Preferences&, std::string_view id, std::vector<std::string> paths, const TextKey& pathKey);
Change PinCollection(Preferences&, std::string_view id, const TextKey& pathKey,
                     std::optional<std::size_t> slot = std::nullopt);
Change UnpinCollection(Preferences&, std::string_view id);
// Transactional moves: failure leaves both the group and pinned list intact.
Change MoveToDockCollection(Preferences&, std::string_view id, const std::vector<std::string>& paths, const TextKey& pathKey);
Change MoveFromDockCollection(Preferences&, std::string_view id, std::string_view path,
                              std::size_t slot, const TextKey& pathKey, std::string_view lumePath = {});
// Independent custom categories (paths may belong to multiple categories).
// Disabling preserves configured categories; deleting unbinds only.
Change SetCategoriesEnabled(Preferences&, bool enabled);
Change SeedLaunchpadCategories(Preferences&, const std::vector<Entry>& visible, const TextKey& pathKey);
Change CreateCategory(Preferences&, std::string id, std::string title);
Change RenameCategory(Preferences&, std::string_view id, std::string_view title);
Change DeleteCategory(Preferences&, std::string_view id);
Change ArrangeCategories(Preferences&, std::vector<std::string> ids);
Change SetCategoryItem(Preferences&, std::string_view id, std::string_view path, bool included,
                       const TextKey& pathKey);
Change PruneCategoryPaths(Preferences&, const std::vector<std::string>& validPaths, const TextKey& pathKey);
}  // namespace lume::dock
