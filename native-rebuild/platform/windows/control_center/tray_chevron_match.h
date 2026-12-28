#pragma once
#include <windows.h>
#include <cstddef>
#include <cwctype>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows::control_center::tray_chevron {

inline constexpr wchar_t kBridgeClass[] = L"Windows.UI.Composition.DesktopWindowContentBridge";
inline constexpr wchar_t kWin11OverflowClass[] = L"TopLevelWindowForOverflowXamlIsland";
inline constexpr wchar_t kWin10OverflowClass[] = L"NotifyIconOverflowWindow";
inline constexpr wchar_t kNotifyItemAutomationId[] = L"NotifyItemIcon";
inline constexpr wchar_t kSystemTrayIconAutomationId[] = L"SystemTrayIcon";
inline constexpr wchar_t kNormalButtonClass[] = L"SystemTray.NormalButton";
inline constexpr wchar_t kAccentButtonClass[] = L"SystemTray.AccentButton";
inline constexpr std::size_t kNoChevron = static_cast<std::size_t>(-1);

inline bool IsOuterSpace(wchar_t c) noexcept {
    return std::iswspace(c) || c == 0x00A0 || c == 0x3000 || c == 0x200B || c == 0xFEFF;
}

inline std::wstring_view Trim(std::wstring_view text) noexcept {
    while (!text.empty() && IsOuterSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && IsOuterSpace(text.back())) text.remove_suffix(1);
    return text;
}

inline std::wstring Lower(std::wstring_view text) {
    std::wstring out(text);
    if (!out.empty()) CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}

inline bool IsBridgeClass(std::wstring_view cls) noexcept {
    return cls == kBridgeClass;
}

inline bool IsOverflowClass(std::wstring_view cls) noexcept {
    return cls == kWin11OverflowClass || cls == kWin10OverflowClass;
}

inline bool IsNotifyItemAutomationId(std::wstring_view automationId) noexcept {
    return automationId == kNotifyItemAutomationId;
}

inline bool IsSystemTrayIconAutomationId(std::wstring_view automationId) noexcept {
    return automationId == kSystemTrayIconAutomationId;
}

inline bool IsChevronButtonClass(std::wstring_view cls) noexcept {
    return cls == kNormalButtonClass || cls == kAccentButtonClass;
}

inline bool IsChevronCandidate(std::wstring_view cls, std::wstring_view automationId) noexcept {
    if (IsNotifyItemAutomationId(automationId)) return false;
    return IsChevronButtonClass(cls) || IsSystemTrayIconAutomationId(automationId);
}

inline bool IsChevronGlyphChar(wchar_t ch) noexcept {
    switch (ch) {
    case 0xE70D: case 0xE70E: case 0xE76B: case 0xE76C:
    case 0xE96D: case 0xE96E: case 0xE96F: case 0xE970:
    case 0xE971: case 0xE972: case 0xE973: case 0xE974:
    case 0xE010: case 0xE011: case 0xE0E4: case 0xE0E5:
        return true;
    default:
        return false;
    }
}

inline bool IsChevronGlyphText(std::wstring_view text) noexcept {
    const auto trimmed = Trim(text);
    return trimmed.size() == 1 && IsChevronGlyphChar(trimmed[0]);
}

inline bool IsShowHiddenIconsLabel(std::wstring_view text) {
    const auto trimmed = Trim(text);
    if (trimmed.empty()) return false;
    const auto lower = Lower(trimmed);
    constexpr const wchar_t* kLabels[] = {
        L"显示隐藏的图标",
        L"顯示隱藏的圖示",
        L"隐藏的图标",
        L"隱藏的圖示",
        L"show hidden icons",
        L"hide hidden icons",
        L"notification chevron",
        L"隠れているインジケーターを表示",
        L"숨겨진 아이콘 표시",
        L"ausgeblendete symbole einblenden",
        L"afficher les icônes cachées",
        L"mostrar iconos ocultos",
        L"mostra icone nascoste",
        L"mostrar ícones ocultos",
        L"показать скрытые значки",
    };
    for (const wchar_t* label : kLabels) {
        if (lower.find(label) != std::wstring::npos) return true;
    }
    return false;
}

struct ChevronEvidence {
    std::wstring className;
    std::wstring automationId;
    std::wstring name;
    std::wstring helpText;
    bool hasChevronGlyph = false;
    bool hasImageChild = false;
    bool imageCheckKnown = true;
    bool hasRect = false;
    long left = 0;
};

// Returns 0 for any candidate that must not be clicked: tray app icons,
// image-bearing buttons, unrelated classes/IDs, or unlabeled buttons.
inline int ScoreChevronCandidate(const ChevronEvidence& c) {
    if (IsNotifyItemAutomationId(c.automationId)) return 0;
    if (c.hasImageChild) return 0;
    if (!IsChevronCandidate(c.className, c.automationId)) return 0;
    const bool glyph = c.hasChevronGlyph || IsChevronGlyphText(c.name);
    const bool label = IsShowHiddenIconsLabel(c.name) || IsShowHiddenIconsLabel(c.helpText);
    const int classBonus = c.className == kNormalButtonClass ? 2 : (c.className == kAccentButtonClass ? 1 : 0);
    const int aidBonus = IsSystemTrayIconAutomationId(c.automationId) ? 1 : 0;
    if (glyph && label) return 100 + classBonus + aidBonus;
    if (label) return 80 + classBonus + aidBonus;
    if (glyph && c.imageCheckKnown) return 60 + classBonus + aidBonus;
    if (glyph) return 40 + classBonus + aidBonus;
    return 0;
}

// Selects the highest-confidence chevron candidate, or kNoChevron if none has
// positive chevron evidence. Never guesses an unlabeled button.
inline std::size_t SelectChevronCandidate(const std::vector<ChevronEvidence>& candidates) {
    std::size_t best = kNoChevron;
    int bestScore = 0;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& c = candidates[i];
        const int score = ScoreChevronCandidate(c);
        if (score <= 0) continue;
        bool better = false;
        if (best == kNoChevron || score > bestScore) {
            better = true;
        } else if (score == bestScore) {
            const auto& prev = candidates[best];
            if (c.hasRect != prev.hasRect) {
                better = c.hasRect;
            } else if (c.hasRect && c.left != prev.left) {
                better = c.left < prev.left;
            }
        }
        if (better) {
            best = i;
            bestScore = score;
        }
    }
    return best;
}

inline DWORD WindowOwnerPid(HWND window) noexcept {
    DWORD pid = 0;
    return window && GetWindowThreadProcessId(window, &pid) ? pid : 0;
}

// Finds all descendant DesktopWindowContentBridge windows (including nested
// and hidden ones), optionally restricted to expectedPid.
inline std::vector<HWND> FindChildBridges(HWND root, DWORD expectedPid = 0) {
    std::vector<HWND> bridges;
    if (!root || !IsWindow(root)) return bridges;
    struct Context {
        std::vector<HWND>* out;
        DWORD pid;
    } ctx{&bridges, expectedPid};
    EnumChildWindows(root, [](HWND child, LPARAM data) -> BOOL {
        auto* c = reinterpret_cast<Context*>(data);
        if (c->pid && WindowOwnerPid(child) != c->pid) return TRUE;
        wchar_t cls[96]{};
        if (GetClassNameW(child, cls, static_cast<int>(std::size(cls))) > 0 &&
            IsBridgeClass(cls)) {
            c->out->push_back(child);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return bridges;
}

// Enumerates all Explorer overflow windows across Win11/Win10 classes,
// optionally restricted to explorerPid.
inline std::vector<HWND> FindExplorerOverflowWindows(DWORD explorerPid = 0) {
    std::vector<HWND> result;
    for (const wchar_t* cls : {kWin11OverflowClass, kWin10OverflowClass}) {
        for (HWND w = FindWindowExW(nullptr, nullptr, cls, nullptr); w;
             w = FindWindowExW(nullptr, w, cls, nullptr)) {
            if (!explorerPid || WindowOwnerPid(w) == explorerPid) {
                result.push_back(w);
            }
        }
    }
    return result;
}

inline HWND FindLegacyWin10Chevron(HWND tray) noexcept {
    if (!tray) return nullptr;
    const HWND notify = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr);
    const HWND button = notify ? FindWindowExW(notify, nullptr, L"Button", nullptr) : nullptr;
    // IsWindowVisible also tests the parent, which HaloDesk may have hidden.
    return button && (GetWindowLongPtrW(button, GWL_STYLE) & WS_VISIBLE) ? button : nullptr;
}

}  // namespace lume::platform::windows::control_center::tray_chevron
