#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows {

inline constexpr float kIslandNoticeBaseWidth = 340.f;
inline constexpr float kIslandNoticeBaseHeight = 62.f;
inline constexpr float kIslandNoticeMaxWidthCap = 680.f;
inline constexpr float kIslandNoticeMaxHeightCap = 176.f;
inline constexpr std::size_t kIslandNoticeMaxBodyUnits = 512u;

inline bool IsHighSurrogate(wchar_t ch) noexcept {
    return ch >= 0xD800 && ch <= 0xDBFF;
}

inline bool IsLowSurrogate(wchar_t ch) noexcept {
    return ch >= 0xDC00 && ch <= 0xDFFF;
}

inline bool IsCombiningOrVariation(wchar_t ch) noexcept {
    return (ch >= 0x0300 && ch <= 0x036F) ||
           (ch >= 0xFE00 && ch <= 0xFE0F) ||
           ch == 0x200D;  // zero-width joiner
}

inline bool IsSkinToneModifier(std::wstring_view text, std::size_t index) noexcept {
    return index + 1 < text.size() &&
           text[index] == 0xD83C &&
           text[index + 1] >= 0xDFFB &&
           text[index + 1] <= 0xDFFF;
}

inline bool IsWideGlyph(wchar_t ch) noexcept {
    const std::uint32_t c = static_cast<std::uint32_t>(ch);
    return (c >= 0x1100 && c <= 0x115F) ||
           (c >= 0x2E80 && c <= 0xA4CF) ||
           (c >= 0xAC00 && c <= 0xD7A3) ||
           (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFE10 && c <= 0xFE6F) ||
           (c >= 0xFF00 && c <= 0xFF60) ||
           (c >= 0xFFE0 && c <= 0xFFE6);
}

// Truncates UTF-16 text without splitting a surrogate pair.
inline std::wstring TrimNoticeUtf16(std::wstring_view text, std::size_t maxUnits) {
    if (text.size() <= maxUnits) return std::wstring(text);
    std::size_t end = maxUnits;
    if (end > 0 && IsHighSurrogate(text[end - 1])) --end;
    return std::wstring(text.substr(0, end));
}

// Advances past one complete UTF-16 grapheme cluster (surrogate pairs, ZWJ
// emoji sequences, variation selectors, skin-tone modifiers, combining marks).
inline std::size_t NextNoticeCluster(std::wstring_view text, std::size_t pos) noexcept {
    if (pos >= text.size()) return text.size();
    const auto advanceCodePoint = [&](std::size_t i) -> std::size_t {
        if (i >= text.size()) return text.size();
        if (IsHighSurrogate(text[i]) && i + 1 < text.size() && IsLowSurrogate(text[i + 1])) return i + 2;
        return i + 1;
    };
    pos = advanceCodePoint(pos);
    while (pos < text.size()) {
        if (text[pos] == 0x200D) {
            pos = advanceCodePoint(pos + 1);
            continue;
        }
        if (IsCombiningOrVariation(text[pos])) {
            ++pos;
            continue;
        }
        if (IsSkinToneModifier(text, pos)) {
            pos += 2;
            continue;
        }
        break;
    }
    return pos;
}

inline std::size_t SnapClusterBoundaryBack(std::wstring_view text, std::size_t pos) noexcept {
    if (pos >= text.size()) return text.size();
    std::size_t prev = 0;
    while (prev < text.size()) {
        const std::size_t next = NextNoticeCluster(text, prev);
        if (next > pos) return prev;
        if (next == pos) return pos;
        prev = next;
    }
    return text.size();
}

// Deterministic cluster-aware fallback width estimator used before a live
// DirectWrite canvas is open (and in pure layout unit tests).
inline float EstimateNoticeTextWidth(std::wstring_view text, float fontSize) noexcept {
    if (text.empty() || fontSize <= 0.f) return 0.f;
    float width = 0.f;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t next = NextNoticeCluster(text, pos);
        const wchar_t lead = text[pos];
        if (IsHighSurrogate(lead) || next - pos > 1 || IsWideGlyph(lead)) {
            width += fontSize * 1.04f;
        } else if (lead == L' ' || lead == L'\t') {
            width += fontSize * 0.30f;
        } else if (lead >= L'A' && lead <= L'Z') {
            width += fontSize * 0.66f;
        } else if (lead >= 0x20 && lead <= 0x7E) {
            width += fontSize * 0.56f;
        } else {
            width += fontSize * 0.85f;
        }
        pos = next;
    }
    return width;
}

inline float EstimateNoticeWrappedHeight(std::wstring_view text, float wrapWidth, float fontSize) noexcept {
    if (text.empty() || wrapWidth <= 0.f || fontSize <= 0.f) return 0.f;
    const float lineHeight = fontSize * 1.38f;
    int lines = 1;
    float current = 0.f;
    std::size_t pos = 0;
    while (pos < text.size()) {
        if (text[pos] == L'\n') {
            ++lines;
            current = 0.f;
            ++pos;
            continue;
        }
        if (text[pos] == L'\r') {
            ++pos;
            continue;
        }
        const std::size_t next = NextNoticeCluster(text, pos);
        const float glyphW = EstimateNoticeTextWidth(text.substr(pos, next - pos), fontSize);
        if (current > 0.f && current + glyphW > wrapWidth) {
            ++lines;
            current = glyphW;
        } else {
            current += glyphW;
        }
        pos = next;
    }
    return static_cast<float>(lines) * lineHeight;
}

// Splits a title into full, non-overlapping pages that fit within maxWidth x
// maxHeight without dropping any character or splitting emoji clusters.
inline std::vector<std::wstring> SplitNoticeTitlePages(
    std::wstring_view title,
    float maxHeight,
    const std::function<float(std::wstring_view)>& measureHeight) {
    std::vector<std::wstring> pages;
    if (title.empty()) return pages;
    const float safeHeight = std::max(1.f, maxHeight);
    if (measureHeight(title) <= safeHeight + 0.5f) {
        pages.emplace_back(title);
        return pages;
    }

    // Collect valid cluster end boundaries once so binary search never splits a cluster.
    std::vector<std::size_t> boundaries;
    boundaries.reserve(title.size() / 2 + 2);
    for (std::size_t p = 0; p < title.size();) {
        p = NextNoticeCluster(title, p);
        boundaries.push_back(p);
    }

    const auto isSoftBreak = [](wchar_t ch) noexcept {
        return ch == L' ' || ch == L'\t' || ch == L'-' || ch == L'/' || ch == L'_' || ch == L'·' ||
               ch == L'，' || ch == L'。' || ch == L'；' || ch == L'：' || ch == L'、';
    };

    std::size_t start = 0;
    std::size_t startIdx = 0;
    while (start < title.size()) {
        std::size_t lo = startIdx;
        // Probe at most one page at a time. Measuring the entire remaining
        // message for each page would be quadratic on very long titles.
        std::size_t hi = std::min(boundaries.size(), startIdx + 64);
        while (hi < boundaries.size() && measureHeight(title.substr(start, boundaries[hi - 1] - start)) <= safeHeight + .5f)
            hi = std::min(boundaries.size(), hi + (hi - startIdx));
        std::size_t bestIdx = startIdx;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            const std::size_t endPos = boundaries[mid];
            const std::wstring_view candidate = title.substr(start, endPos - start);
            if (measureHeight(candidate) <= safeHeight + 0.5f) {
                bestIdx = mid;
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        std::size_t endIdx = bestIdx;
        std::size_t endPos = boundaries[endIdx];
        // Always advance at least one cluster.
        if (endPos <= start) {
            endPos = boundaries[startIdx];
            endIdx = startIdx;
        }
        // Prefer a nearby clean break if we would otherwise cut inside an ASCII word.
        if (endPos < title.size() && endIdx > startIdx) {
            const auto isAsciiWord = [](wchar_t ch) noexcept {
                return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                       (ch >= L'0' && ch <= L'9');
            };
            if (isAsciiWord(title[endPos - 1]) && isAsciiWord(title[endPos])) {
                const std::size_t floorIdx = startIdx + (endIdx - startIdx) / 2;
                for (std::size_t k = endIdx; k > floorIdx; --k) {
                    const std::size_t candidateEnd = boundaries[k - 1];
                    if (candidateEnd > start && isSoftBreak(title[candidateEnd - 1])) {
                        endIdx = k - 1;
                        endPos = candidateEnd;
                        break;
                    }
                }
            }
        }
        pages.emplace_back(title.substr(start, endPos - start));
        start = endPos;
        startIdx = endIdx + 1;
    }
    return pages;
}

struct IslandNoticeLayoutInput {
    std::wstring_view title;
    std::wstring_view body;
    float availableWidth = kIslandNoticeMaxWidthCap;
    float availableHeight = kIslandNoticeMaxHeightCap;
    bool transient = true;
    bool voice = false;
    bool voiceCaption = false;
    bool update = false;
    unsigned burstCount = 1;
    unsigned baseDurationMs = 10000;
};

struct IslandNoticeLayout {
    float capsuleWidth = kIslandNoticeBaseWidth;
    float capsuleHeight = kIslandNoticeBaseHeight;
    float textLeft = 62.f;
    float textWidth = kIslandNoticeBaseWidth - 82.f;
    float reserveRight = 0.f;
    float titleY = 10.f;
    float titleHeight = 16.f;
    float bodyY = 27.f;
    float bodyHeight = 22.f;
    float titleFontSize = 11.5f;
    bool showBody = true;
    bool extended = false;
    std::vector<std::wstring> pages;
    unsigned pageDwellMs = 0;
    unsigned recommendedDurationMs = 10000;
};

inline IslandNoticeLayout ComputeIslandNoticeLayout(
    const IslandNoticeLayoutInput& in,
    const std::function<float(std::wstring_view, float, bool)>& measureWidth,
    const std::function<float(std::wstring_view, float, float, bool)>& measureWrappedHeight) {
    IslandNoticeLayout out;
    out.recommendedDurationMs = std::clamp(in.baseDurationMs, 1000u, 60000u);

    const float left = in.voiceCaption ? 76.f : in.voice ? 90.f : 62.f;
    const float rightPad = in.voiceCaption ? 74.f : in.update ? 42.f : 20.f;
    const float badgeReserve = (in.transient && in.burstCount > 1)
        ? ((in.burstCount >= 10u ? 26.f : 19.f) + 6.f)
        : 0.f;
    const bool titleSemibold = !in.transient;
    const float titleFont = titleSemibold ? 14.5f : 11.5f;
    const float bodyRowHeight = titleSemibold ? 16.f : 22.f;
    const float singleTitleHeight = titleSemibold ? 20.f : 16.f;

    out.textLeft = left;
    out.reserveRight = badgeReserve;
    out.titleFontSize = titleFont;

    const float baseTextWidth = std::max(1.f, kIslandNoticeBaseWidth - left - rightPad - badgeReserve);
    const float maxCapsuleWidth = std::clamp(in.availableWidth, left + rightPad + badgeReserve + 68.f, kIslandNoticeMaxWidthCap);
    const float maxCapsuleHeight = std::max(kIslandNoticeBaseHeight, std::min(kIslandNoticeMaxHeightCap, in.availableHeight));
    const bool hasNewline = in.title.find(L'\n') != std::wstring_view::npos;
    const float measuredTitleWidth = in.title.empty() ? 0.f : measureWidth(in.title, titleFont, titleSemibold);

    // Fast path: short single-line titles preserve the exact legacy 340x62 capsule verbatim.
    if (maxCapsuleWidth >= kIslandNoticeBaseWidth && !hasNewline && measuredTitleWidth <= baseTextWidth - 1.f) {
        out.capsuleWidth = kIslandNoticeBaseWidth;
        out.capsuleHeight = kIslandNoticeBaseHeight;
        out.textWidth = std::max(1.f, kIslandNoticeBaseWidth - left - rightPad);
        out.extended = false;
        out.showBody = !in.body.empty();
        out.pages.emplace_back(in.title);
        return out;
    }

    // Long title path: widen inside the current screen work area first, then wrap
    // onto multiple lines (letting body yield when space is needed), and page
    // extreme titles with zero ellipsis and zero dropped characters.
    out.extended = true;
    const float minEdgeOverhead = left + rightPad + badgeReserve;
    const float desiredWidth = std::ceil(measuredTitleWidth + minEdgeOverhead + 4.f);
    float capsuleW = std::clamp(desiredWidth, std::min(kIslandNoticeBaseWidth, maxCapsuleWidth), maxCapsuleWidth);
    float textW = std::max(24.f, capsuleW - left - rightPad - badgeReserve);

    const float topPad = 12.f;
    const float bottomPad = 12.f;
    const float bodyGap = 4.f;
    const float singleLineH = std::max(singleTitleHeight, titleFont * 1.38f);
    const float maxTitleOnlyH = std::max(singleLineH, maxCapsuleHeight - topPad - bottomPad);
    const float maxTitleWithBodyH = std::max(singleLineH, maxTitleOnlyH - bodyGap - bodyRowHeight);

    const auto wrapMeasure = [&](std::wstring_view segment, float w) -> float {
        return std::max(singleLineH, measureWrappedHeight(segment, w, titleFont, titleSemibold));
    };

    float wrappedTitleH = wrapMeasure(in.title, textW);
    bool showBody = !in.body.empty() && !in.voiceCaption;
    // Let body yield when the title needs more than two lines or exceeds budget with body.
    if (showBody && (wrappedTitleH > singleLineH * 2.25f || wrappedTitleH > maxTitleWithBodyH)) {
        showBody = false;
    }
    if (in.voiceCaption) showBody = true;  // Voice caption always keeps its live caption lane below.

    const float allowedTitleH = showBody ? maxTitleWithBodyH : maxTitleOnlyH;
    std::vector<std::wstring> pages;
    if (wrappedTitleH > allowedTitleH + 0.5f) {
        // Reserve room for the compact "1/2" page indicator at top-right so paged text never collides.
        constexpr float kPageBadgeReserve = 44.f;
        const float pagedReserve = std::max(badgeReserve, kPageBadgeReserve);
        if (pagedReserve > out.reserveRight) {
            out.reserveRight = pagedReserve;
            capsuleW = maxCapsuleWidth;
            textW = std::max(24.f, capsuleW - left - rightPad - out.reserveRight);
        }
        pages = SplitNoticeTitlePages(in.title, allowedTitleH, [&](std::wstring_view seg) {
            return wrapMeasure(seg, textW);
        });
        wrappedTitleH = 0.f;
        for (const auto& p : pages) {
            wrappedTitleH = std::max(wrappedTitleH, wrapMeasure(p, textW));
        }
    } else {
        pages.emplace_back(in.title);
    }

    wrappedTitleH = std::min(wrappedTitleH, allowedTitleH);
    const float contentH = wrappedTitleH + (showBody ? (bodyGap + bodyRowHeight) : 0.f);
    const float capsuleH = std::clamp(std::ceil(topPad + contentH + bottomPad), kIslandNoticeBaseHeight, maxCapsuleHeight);
    const float contentTop = std::max(topPad * 0.75f, (capsuleH - contentH) * 0.5f);

    out.capsuleWidth = capsuleW;
    out.capsuleHeight = capsuleH;
    out.textWidth = textW;
    out.titleY = contentTop;
    out.titleHeight = wrappedTitleH;
    out.showBody = showBody;
    out.bodyY = contentTop + wrappedTitleH + bodyGap;
    out.bodyHeight = bodyRowHeight;
    out.pages = std::move(pages);

    if (out.pages.size() > 1) {
        std::size_t maxPageChars = 0;
        for (const auto& p : out.pages) maxPageChars = std::max(maxPageChars, p.size());
        const unsigned perPage = std::clamp<unsigned>(
            static_cast<unsigned>(2600u + maxPageChars * 45u), 2800u, 4500u);
        out.pageDwellMs = perPage;
        const unsigned totalNeeded = static_cast<unsigned>(std::min<std::size_t>(
            0x7fffffffu, out.pages.size() * static_cast<std::size_t>(perPage)));
        out.recommendedDurationMs = std::max(out.recommendedDurationMs, totalNeeded);
    } else {
        out.pageDwellMs = 0;
        const auto readMs = static_cast<unsigned>(std::min<std::size_t>(18000u, 2800u + in.title.size() * 45u));
        out.recommendedDurationMs = std::max(out.recommendedDurationMs, readMs);
    }
    return out;
}

}  // namespace lume::platform::windows
