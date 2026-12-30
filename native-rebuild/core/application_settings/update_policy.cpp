#include "core/application_settings/application_settings.h"
#include "core/application_settings/json_codec.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
namespace lume::application_settings {
namespace {
std::optional<std::array<std::uint32_t, 4>> Version(std::string_view text) {
    if (text.empty() || text.size() > 43) return {};
    std::array<std::uint32_t, 4> parts{};
    unsigned count = 0;
    std::size_t start = 0;
    while (start < text.size()) {
        if (count == 4) return {};
        const auto end = text.find('.', start);
        const auto piece = text.substr(start, end == text.npos ? text.size() - start : end - start);
        if (piece.empty() || !std::all_of(piece.begin(), piece.end(), [](char c) { return c >= '0' && c <= '9'; })) return {};
        const auto result = std::from_chars(piece.data(), piece.data() + piece.size(), parts[count++]);
        if (result.ec != std::errc{} || result.ptr != piece.data() + piece.size()) return {};
        if (end == text.npos) break;
        start = end + 1;
        if (start == text.size()) return {};
    }
    if (count < 2) return {};
    return parts;
}
bool IsHex64(std::string_view text) noexcept {
    return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}
std::string ExtractSha256(std::string_view value) {
    if (value.size() >= 7 &&
        (value.substr(0, 7) == "sha256:" || value.substr(0, 7) == "SHA256:")) {
        value.remove_prefix(7);
    }
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    if (value.size() >= 64) {
        const auto candidate = value.substr(0, 64);
        if (IsHex64(candidate)) return std::string(candidate);
    }
    return {};
}
std::string ExtractSha256FromReleaseBody(std::string_view body) {
    auto asciiLower = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (std::size_t pos = 0; pos < body.size();) {
        const auto found = body.find("256", pos);
        if (found == std::string_view::npos) break;
        bool hasShaPrefix = false;
        if (found >= 3 &&
            asciiLower(body[found - 3]) == 's' &&
            asciiLower(body[found - 2]) == 'h' &&
            asciiLower(body[found - 1]) == 'a') {
            hasShaPrefix = true;
        } else if (found >= 4 &&
                   asciiLower(body[found - 4]) == 's' &&
                   asciiLower(body[found - 3]) == 'h' &&
                   asciiLower(body[found - 2]) == 'a' &&
                   (body[found - 1] == '-' || body[found - 1] == '_')) {
            hasShaPrefix = true;
        }
        if (hasShaPrefix) {
            std::size_t i = found + 3;
            while (i < body.size() && (body[i] == ':' || body[i] == '=' || body[i] == ' ' || body[i] == '`' || body[i] == '\t')) ++i;
            if (i + 64 <= body.size() && IsHex64(body.substr(i, 64)))
                return std::string(body.substr(i, 64));
        }
        pos = found + 3;
    }
    return {};
}
bool EndsWithExe(std::string_view value) noexcept {
    const auto q = value.find('?');
    const auto path = q == std::string_view::npos ? value : value.substr(0, q);
    if (path.size() < 4) return false;
    const auto ext = path.substr(path.size() - 4);
    return (ext[0] == '.') &&
           (ext[1] == 'e' || ext[1] == 'E') &&
           (ext[2] == 'x' || ext[2] == 'X') &&
           (ext[3] == 'e' || ext[3] == 'E');
}
}
std::optional<int> CompareVersions(std::string_view left, std::string_view right) noexcept {
    const auto a = Version(left), b = Version(right);
    if (!a || !b) return {};
    return *a == *b ? 0 : *a < *b ? -1 : 1;
}
bool IsOfficialUpdateUrl(std::string_view url) noexcept {
    constexpr std::string_view prefix = "https://";
    if (url.size() > 4096 || url.substr(0, prefix.size()) != prefix) return false;
    for (const unsigned char c : url) if (c <= 32 || c >= 127 || c == '\\' || c == '#') return false;
    const auto end = url.find('/', prefix.size());
    if (end == url.npos) return false;
    const auto host = url.substr(prefix.size(), end - prefix.size());
    const auto path = url.substr(end);
    if (host == "github.com") {
        constexpr std::string_view repoPrefix = "/YiRune/HaloDesk/releases/download/";
        return path.size() > repoPrefix.size() && path.substr(0, repoPrefix.size()) == repoPrefix;
    }
    if (host == "api.github.com") {
        constexpr std::string_view apiPrefix = "/repos/YiRune/HaloDesk/releases";
        return path.size() >= apiPrefix.size() && path.substr(0, apiPrefix.size()) == apiPrefix;
    }
    return host == "objects.githubusercontent.com" ||
           host == "release-assets.githubusercontent.com" ||
           host == "github-releases.githubusercontent.com";
}
bool IsOfficialManifestUrl(std::string_view url) noexcept {
    constexpr std::string_view prefix = "https://";
    if (url.empty() || url.size() > 4096 || url.substr(0, prefix.size()) != prefix) return false;
    for (const unsigned char c : url) {
        if (c <= 32 || c >= 127 || c == '\\' || c == '#') return false;
    }
    const auto end = url.find('/', prefix.size());
    if (end == url.npos) return false;
    const auto authority = url.substr(prefix.size(), end - prefix.size());
    if (authority.empty() || authority.find('@') != authority.npos || authority.find('?') != authority.npos)
        return false;
    const auto path = url.substr(end);
    const auto query = path.find('?');
    const auto pathOnly = query == path.npos ? path : path.substr(0, query);
    // Reject any ".." segment in the path before the query string.
    std::size_t pos = 0;
    while (pos < pathOnly.size()) {
        const auto next = pathOnly.find('/', pos);
        const auto seg = pathOnly.substr(pos, next == pathOnly.npos ? pathOnly.size() - pos : next - pos);
        if (seg == "..") return false;
        if (next == pathOnly.npos) break;
        pos = next + 1;
    }
    if (authority == "github.com") {
        constexpr std::string_view latest = "/YiRune/HaloDesk/releases/latest/download/updates.json";
        if (path == latest) return true;
        constexpr std::string_view tagPrefix = "/YiRune/HaloDesk/releases/download/";
        constexpr std::string_view fileSuffix = "/updates.json";
        if (path.size() <= tagPrefix.size() + fileSuffix.size()) return false;
        if (path.substr(0, tagPrefix.size()) != tagPrefix) return false;
        if (path.substr(path.size() - fileSuffix.size()) != fileSuffix) return false;
        const auto tag = path.substr(tagPrefix.size(), path.size() - tagPrefix.size() - fileSuffix.size());
        return !tag.empty() && tag.find('/') == tag.npos && tag.find('?') == tag.npos && tag.find("..") == tag.npos;
    }
    if (authority == "objects.githubusercontent.com" ||
        authority == "release-assets.githubusercontent.com" ||
        authority == "github-releases.githubusercontent.com") {
        return path.size() > 1 && path.front() == '/';
    }
    return false;
}
std::string SanitizeHttpEtag(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
    if (value.empty() || value.size() > 256) return {};
    for (const unsigned char c : value) {
        if (c < 0x21 || c >= 0x7F) return {};
    }
    return std::string(value);
}
ManifestResult EvaluateManifest(std::string_view body, std::string_view current) noexcept {
    if (body.size() > 262144) return {{"error", {}, 0}, "update-too-large"};
    try {
        const auto json = nlohmann::json::parse(body);
        if (!json.is_object()) return {{"error", {}, 0}, "update-manifest"};

        // Format 1: GitHub Releases API (/repos/YiRune/HaloDesk/releases/latest)
        if (json.contains("tag_name") && json["tag_name"].is_string() &&
            json.contains("assets") && json["assets"].is_array()) {
            std::string version = json["tag_name"].get<std::string>();
            if (!version.empty() && (version.front() == 'v' || version.front() == 'V'))
                version.erase(version.begin());
            const auto comparison = CompareVersions(version, current);
            if (!comparison) return {{"error", {}, 0}, "update-version"};
            if (*comparison <= 0) return {{"current", version, 0}, {}};

            const std::string releaseBody = json.contains("body") && json["body"].is_string()
                ? json["body"].get<std::string>() : std::string{};
            const std::string bodyChecksum = ExtractSha256FromReleaseBody(releaseBody);

            struct Candidate { std::string url, sha256; std::uint64_t size = 0; bool preferred = false; };
            std::optional<Candidate> chosen;
            for (const auto& asset : json["assets"]) {
                if (!asset.is_object()) continue;
                if (!asset.contains("name") || !asset["name"].is_string() ||
                    !asset.contains("browser_download_url") || !asset["browser_download_url"].is_string() ||
                    !asset.contains("size") || !asset["size"].is_number_integer()) continue;
                const auto name = asset["name"].get<std::string>();
                const auto url = asset["browser_download_url"].get<std::string>();
                const auto rawSize = asset["size"].get<std::int64_t>();
                if (!EndsWithExe(name) || !EndsWithExe(url) || !IsOfficialUpdateUrl(url) ||
                    rawSize < 2 || rawSize > 1073741824) continue;
                std::string checksum;
                if (asset.contains("digest") && asset["digest"].is_string())
                    checksum = ExtractSha256(asset["digest"].get<std::string>());
                if (checksum.empty()) checksum = bodyChecksum;
                if (!IsHex64(checksum)) continue;
                const bool preferred = name.rfind("HaloDesk-Setup-", 0) == 0;
                if (!chosen || (preferred && !chosen->preferred))
                    chosen = Candidate{url, std::move(checksum), static_cast<std::uint64_t>(rawSize), preferred};
            }
            if (!chosen) return {{"error", version, 0}, "update-manifest"};
            return {{"available", version, 0}, {}, {chosen->url, chosen->sha256, chosen->size}};
        }

        // Format 2: Explicit static manifest JSON (updates.json)
        if (body.size() > 65536) return {{"error", {}, 0}, "update-manifest"};
        const auto strict = detail::ParseObject(body);
        const auto version = strict.at("version").get<std::string>();
        const auto comparison = CompareVersions(version, current);
        if (!comparison) return {{"error", {}, 0}, "update-version"};
        if (*comparison <= 0) return {{"current", version, 0}, {}};
        if (!strict.contains("runtime") || !strict["runtime"].is_string() || strict["runtime"] != NativeRuntime ||
            !strict.contains("channel") || !strict["channel"].is_string() || strict["channel"] != NativeChannel)
            return {{"incompatible", version, 0}, "update-incompatible"};
        const auto url = strict.at("downloadUrl").get<std::string>();
        const auto checksum = strict.at("sha256").get<std::string>();
        if (!IsOfficialUpdateUrl(url) || !EndsWithExe(url) || !IsHex64(checksum))
            return {{"error", version, 0}, "update-manifest"};
        if (!strict.contains("size") || !strict["size"].is_number_integer() || strict["size"] < 2 ||
            strict["size"] > 1073741824) return {{"error", version, 0}, "update-manifest"};
        return {{"available", version, 0}, {}, {url, checksum, strict["size"].get<std::uint64_t>()}};
    } catch (...) { return {{"error", {}, 0}, "update-manifest"}; }
}
}
