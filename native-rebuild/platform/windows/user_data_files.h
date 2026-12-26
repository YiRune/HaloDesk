#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows::user_data {
namespace fs = std::filesystem;

// Users can select an existing folder. Only the files owned by these stores
// travel with the profile. In particular, never recurse through an arbitrary
// folder, the WebView2 profile, shell shortcuts, or a wallpaper library.
inline bool Digits(std::wstring_view value) {
    return !value.empty() && value.find_first_not_of(L"0123456789") == value.npos;
}
inline bool Strip(std::wstring_view& name, std::wstring_view suffix) {
    if (name.size() < suffix.size() || name.substr(name.size() - suffix.size()) != suffix) return false;
    name.remove_suffix(suffix.size());
    return true;
}
inline bool OwnedFile(std::wstring_view name, std::wstring_view folder) {
    // A quarantined to-do store is also a durable "do not create a blank
    // replacement" marker, even when no main file survived.
    const auto corrupt = name.rfind(L".corrupt.");
    if (corrupt != name.npos && Digits(name.substr(corrupt + 9))) name = name.substr(0, corrupt);
    else Strip(name, L".corrupt");
    Strip(name, L".bak");
    if (folder == L"todo-data\\local")
        return name == L"todo-data.json" || name == L"todo-outbox.json" || name == L"reminder-ledger.json";
    if (folder == L"dynamic-island-preferences.json.tools.images")
        return Strip(name, L".bin") && Digits(name);

    static constexpr std::wstring_view files[]{
        L"application-settings.json", L"diagnostics.json", L"glass-settings.json", L"update-notification.json",
        L"dock-preferences.json", L"organizer-preferences.json", L"radial-preferences.json",
        L"desktop-icons-preferences.json", L"taskbar-state.json", L"minimize-animation-preferences.json",
        L"dynamic-island-preferences.json", L"dynamic-island-preferences.json.tools",
        L"dynamic-island-preferences.json.tools-settings", L"dynamic-island-preferences-notifications.json",
        L"dynamic-island-preferences-reminder-history.json", L"dynamic-island-preferences-island-message.json",
        L"dynamic-island-preferences-display.json", L"weather-display.json", L"weather-location.json",
        L"weather-providers.json", L"notes.json", L"notes-widget.json", L"music-preferences.json",
        L"device-battery-settings.json", L"display-layouts.json"
    };
    if (std::find(std::begin(files), std::end(files), name) != std::end(files)) return true;
    static constexpr std::wstring_view widgets[]{
        L"ui-preferences.json", L"calendar-preferences.json", L"performance-preferences.json",
        L"pomodoro-preferences.json", L"countdown-preferences.json", L"moments-preferences.json",
        L"spectrum-preferences.json", L"almanac-preferences.json", L"today-todo-preferences.json",
        L"weather-preferences.json", L"music-widget.json", L"device-battery-preferences.json"
    };
    for (const auto suffix : {L".paused", L".timer", L".event", L".media", L".look"})
        if (Strip(name, suffix)) break;
    constexpr std::wstring_view instance = L".instance-";
    const auto at = name.find(instance);
    if (at != name.npos) {
        if (!Strip(name, L".json") || !Digits(name.substr(at + instance.size()))) return false;
        name = name.substr(0, at);
    }
    return std::find(std::begin(widgets), std::end(widgets), name) != std::end(widgets);
}

inline bool Inventory(const fs::path& root, std::vector<fs::path>& files) {
    for (const auto* folder : {L"", L"todo-data\\local", L"dynamic-island-preferences.json.tools.images"}) {
        fs::path directory = root;
        bool missing = false;
        for (const auto& part : fs::path(folder)) {
            directory /= part;
            const auto attributes = GetFileAttributesW(directory.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) {
                if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) return false;
                missing = true;
                break;
            }
            if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        }
        if (missing) continue;
        std::error_code ec;
        for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
            const auto leaf = it->path().filename();
            auto name = leaf.wstring();
            CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
            if (!OwnedFile(name, folder)) continue;
            const auto attributes = GetFileAttributesW(it->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                return false;
            files.push_back(fs::path(folder) / leaf);
        }
        if (ec) return false;
    }
    return true;
}

struct ConfigBackupResult {
    bool ok = false;
    std::size_t fileCount = 0;
    std::string error;
};

namespace backup_detail {
inline constexpr std::uint32_t kZipLocalHeader = 0x04034b50u;
inline constexpr std::uint32_t kZipCentralHeader = 0x02014b50u;
inline constexpr std::uint32_t kZipEndCentral = 0x06054b50u;
inline constexpr std::size_t kMaxBackupFileBytes = 16u * 1024u * 1024u;
inline constexpr std::size_t kMaxBackupZipBytes = 32u * 1024u * 1024u;
inline constexpr std::size_t kMaxBackupEntries = 512u;
inline constexpr std::string_view kManifestName = "backup-manifest.json";
inline constexpr std::string_view kManifestBody = "{\"version\":1,\"app\":\"HaloDesk\",\"format\":\"config-backup\"}\n";

inline std::uint32_t Crc32(std::string_view data) noexcept {
    std::uint32_t crc = 0xffffffffu;
    for (unsigned char byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
inline void Put16(std::string& out, std::uint16_t v) {
    out.push_back(static_cast<char>(v & 0xffu));
    out.push_back(static_cast<char>((v >> 8) & 0xffu));
}
inline void Put32(std::string& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (i * 8)) & 0xffu));
}
inline std::uint16_t Get16(const std::string& in, std::size_t off) noexcept {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(in[off]) |
        (static_cast<unsigned char>(in[off + 1]) << 8));
}
inline std::uint32_t Get32(const std::string& in, std::size_t off) noexcept {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(in[off])) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(in[off + 1])) << 8) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(in[off + 2])) << 16) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(in[off + 3])) << 24);
}
inline std::pair<std::uint16_t, std::uint16_t> DosTimeNow() noexcept {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    const std::uint16_t y = t.wYear < 1980 ? 0 : static_cast<std::uint16_t>(t.wYear - 1980);
    return {static_cast<std::uint16_t>((t.wHour << 11) | (t.wMinute << 5) | (t.wSecond / 2)),
            static_cast<std::uint16_t>((y << 9) | (t.wMonth << 5) | t.wDay)};
}
inline std::wstring LowerWide(std::wstring value) {
    if (!value.empty()) CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    return value;
}
inline bool IsPortableBackupFile(const fs::path& relative) {
    const auto rel = LowerWide(relative.wstring());
    if (rel.empty()) return false;
    // Exclude machine/user DPAPI-encrypted clipboard stores, backups, quarantine and diagnostics.
    if (rel.find(L".tools") != std::wstring::npos ||
        rel.find(L".corrupt") != std::wstring::npos ||
        rel.find(L".bak") != std::wstring::npos) return false;
    const auto leaf = LowerWide(relative.filename().wstring());
    if (leaf == L"diagnostics.json" || leaf == L"update-notification.json") return false;
    const auto folder = LowerWide(relative.parent_path().wstring());
    return OwnedFile(leaf, folder);
}
inline bool WriteFileAtomically(const fs::path& target, std::string_view bytes) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    const auto temp = fs::path(target.wstring() + L".tmp." + std::to_wstring(GetCurrentProcessId()));
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        if (!bytes.empty()) out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) {
            out.close();
            DeleteFileW(temp.c_str());
            return false;
        }
    }
    if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}
}  // namespace backup_detail

// Exports portable HaloDesk configuration JSONs (excluding DPAPI clipboard blobs) into a stored ZIP.
inline ConfigBackupResult ExportConfigBackupZip(const fs::path& dataRoot, const fs::path& outputZipPath) {
    using namespace backup_detail;
    if (dataRoot.empty() || outputZipPath.empty()) return {false, 0, "backup-invalid-path"};
    std::vector<fs::path> inventory;
    if (!Inventory(dataRoot, inventory)) return {false, 0, "backup-read"};
    struct Entry { std::string name; std::string data; };
    std::vector<Entry> entries;
    entries.push_back({std::string(kManifestName), std::string(kManifestBody)});
    std::size_t exported = 0;
    for (const auto& relative : inventory) {
        if (!IsPortableBackupFile(relative)) continue;
        const auto full = dataRoot / relative;
        std::error_code ec;
        const auto fileSize = fs::file_size(full, ec);
        if (ec || fileSize > kMaxBackupFileBytes) continue;
        std::ifstream in(full, std::ios::binary);
        if (!in) return {false, 0, "backup-read"};
        std::string content(static_cast<std::size_t>(fileSize), '\0');
        if (fileSize > 0 && !in.read(content.data(), static_cast<std::streamsize>(fileSize)))
            return {false, 0, "backup-read"};
        std::string zipName = relative.generic_u8string();
        if (zipName.empty() || zipName.size() > 512) continue;
        entries.push_back({std::move(zipName), std::move(content)});
        ++exported;
        if (entries.size() >= kMaxBackupEntries) break;
    }
    if (exported == 0) return {false, 0, "backup-empty"};
    const auto [dosTime, dosDate] = DosTimeNow();
    struct Central { std::string name; std::uint32_t crc, size, offset; };
    std::vector<Central> central;
    std::string zip;
    for (const auto& entry : entries) {
        const auto crc = Crc32(entry.data);
        const auto size = static_cast<std::uint32_t>(entry.data.size());
        const auto offset = static_cast<std::uint32_t>(zip.size());
        Put32(zip, kZipLocalHeader); Put16(zip, 20); Put16(zip, 0x0800u); Put16(zip, 0);
        Put16(zip, dosTime); Put16(zip, dosDate); Put32(zip, crc); Put32(zip, size); Put32(zip, size);
        Put16(zip, static_cast<std::uint16_t>(entry.name.size())); Put16(zip, 0);
        zip += entry.name;
        zip += entry.data;
        central.push_back({entry.name, crc, size, offset});
    }
    const auto centralStart = static_cast<std::uint32_t>(zip.size());
    for (const auto& c : central) {
        Put32(zip, kZipCentralHeader); Put16(zip, 20); Put16(zip, 20); Put16(zip, 0x0800u); Put16(zip, 0);
        Put16(zip, dosTime); Put16(zip, dosDate); Put32(zip, c.crc); Put32(zip, c.size); Put32(zip, c.size);
        Put16(zip, static_cast<std::uint16_t>(c.name.size())); Put16(zip, 0); Put16(zip, 0);
        Put16(zip, 0); Put16(zip, 0); Put32(zip, 0); Put32(zip, c.offset);
        zip += c.name;
    }
    const auto centralSize = static_cast<std::uint32_t>(zip.size()) - centralStart;
    Put32(zip, kZipEndCentral); Put16(zip, 0); Put16(zip, 0);
    Put16(zip, static_cast<std::uint16_t>(central.size()));
    Put16(zip, static_cast<std::uint16_t>(central.size()));
    Put32(zip, centralSize); Put32(zip, centralStart); Put16(zip, 0);
    if (!WriteFileAtomically(outputZipPath, zip)) return {false, 0, "backup-write"};
    return {true, exported, {}};
}

// Validates and atomically restores a HaloDesk config backup ZIP into dataRoot.
inline ConfigBackupResult ImportConfigBackupZip(const fs::path& dataRoot, const fs::path& inputZipPath) {
    using namespace backup_detail;
    if (dataRoot.empty() || inputZipPath.empty()) return {false, 0, "backup-invalid-path"};
    std::error_code ec;
    const auto zipSize = fs::file_size(inputZipPath, ec);
    if (ec || zipSize < 22 || zipSize > kMaxBackupZipBytes) return {false, 0, "backup-read"};
    std::string zip(static_cast<std::size_t>(zipSize), '\0');
    {
        std::ifstream in(inputZipPath, std::ios::binary);
        if (!in || !in.read(zip.data(), static_cast<std::streamsize>(zipSize))) return {false, 0, "backup-read"};
    }
    std::size_t eocd = std::string::npos;
    const std::size_t minEocd = zip.size() > 65557 ? zip.size() - 65557 : 0;
    for (std::size_t pos = zip.size() - 22; ; --pos) {
        if (Get32(zip, pos) == kZipEndCentral) {
            const std::uint16_t commentLen = Get16(zip, pos + 20);
            if (pos + 22u + commentLen == zip.size()) { eocd = pos; break; }
        }
        if (pos == minEocd) break;
    }
    if (eocd == std::string::npos) return {false, 0, "backup-invalid"};
    const std::uint16_t entryCount = Get16(zip, eocd + 10);
    const std::uint32_t centralSize = Get32(zip, eocd + 12);
    const std::uint32_t centralOff = Get32(zip, eocd + 16);
    if (entryCount == 0 || entryCount > kMaxBackupEntries ||
        static_cast<std::uint64_t>(centralOff) + centralSize > eocd)
        return {false, 0, "backup-invalid"};

    struct RestoredFile { fs::path relative; std::string bytes; };
    std::vector<RestoredFile> files;
    bool hasManifest = false;
    std::size_t cursor = centralOff;
    for (std::uint16_t i = 0; i < entryCount; ++i) {
        if (cursor + 46u > centralOff + centralSize || Get32(zip, cursor) != kZipCentralHeader)
            return {false, 0, "backup-corrupt"};
        const std::uint16_t method = Get16(zip, cursor + 10);
        const std::uint32_t crc = Get32(zip, cursor + 16);
        const std::uint32_t compSize = Get32(zip, cursor + 20);
        const std::uint32_t uncompSize = Get32(zip, cursor + 24);
        const std::uint16_t nameLen = Get16(zip, cursor + 28);
        const std::uint16_t extraLen = Get16(zip, cursor + 30);
        const std::uint16_t commentLen = Get16(zip, cursor + 32);
        const std::uint32_t localOff = Get32(zip, cursor + 42);
        if (method != 0 || compSize != uncompSize || compSize > kMaxBackupFileBytes ||
            nameLen == 0 || nameLen > 512 ||
            cursor + 46u + nameLen + extraLen + commentLen > centralOff + centralSize)
            return {false, 0, "backup-invalid"};
        const std::string name(zip.data() + cursor + 46, nameLen);
        cursor += 46u + nameLen + extraLen + commentLen;

        if (static_cast<std::uint64_t>(localOff) + 30u > centralOff || Get32(zip, localOff) != kZipLocalHeader)
            return {false, 0, "backup-corrupt"};
        const std::uint16_t localNameLen = Get16(zip, localOff + 26);
        const std::uint16_t localExtraLen = Get16(zip, localOff + 28);
        const std::uint64_t dataOff = static_cast<std::uint64_t>(localOff) + 30u + localNameLen + localExtraLen;
        if (dataOff + uncompSize > centralOff) return {false, 0, "backup-corrupt"};
        const std::string_view payload(zip.data() + static_cast<std::size_t>(dataOff), uncompSize);
        if (Crc32(payload) != crc) return {false, 0, "backup-corrupt"};

        if (name == kManifestName) {
            if (payload.find("\"HaloDesk\"") == std::string_view::npos ||
                payload.find("\"config-backup\"") == std::string_view::npos)
                return {false, 0, "backup-invalid"};
            hasManifest = true;
            continue;
        }
        // Reject path traversal, absolute paths, drive letters, backslashes, or control characters.
        if (name.front() == '/' || name.back() == '/' || name.find('\\') != std::string::npos ||
            name.find(':') != std::string::npos || name.find("..") != std::string::npos)
            return {false, 0, "backup-invalid"};
        for (unsigned char c : name) if (c < 32) return {false, 0, "backup-invalid"};
        // ZIP uses '/', whereas OwnedFile compares native Windows directory names.
        fs::path relative = fs::u8path(name);
        relative.make_preferred();
        if (relative.is_absolute() || !IsPortableBackupFile(relative))
            return {false, 0, "backup-invalid"};
        files.push_back({std::move(relative), std::string(payload)});
    }
    if (!hasManifest || files.empty()) return {false, 0, "backup-invalid"};

    // Check target root is not a reparse point before writing.
    const DWORD rootAttr = GetFileAttributesW(dataRoot.c_str());
    if (rootAttr != INVALID_FILE_ATTRIBUTES &&
        (!(rootAttr & FILE_ATTRIBUTE_DIRECTORY) || (rootAttr & FILE_ATTRIBUTE_REPARSE_POINT)))
        return {false, 0, "backup-write"};
    fs::create_directories(dataRoot, ec);
    if (ec) return {false, 0, "backup-write"};

    for (const auto& entry : files) {
        const auto target = dataRoot / entry.relative;
        const DWORD existingAttr = GetFileAttributesW(target.c_str());
        if (existingAttr != INVALID_FILE_ATTRIBUTES) {
            if (existingAttr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
                return {false, 0, "backup-write"};
            const auto bak = fs::path(target.wstring() + L".bak");
            CopyFileW(target.c_str(), bak.c_str(), FALSE);
        }
        if (!WriteFileAtomically(target, entry.bytes)) return {false, 0, "backup-write"};
    }
    return {true, files.size(), {}};
}
}  // namespace lume::platform::windows::user_data
