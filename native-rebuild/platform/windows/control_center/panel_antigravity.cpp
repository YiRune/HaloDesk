#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "platform/windows/control_center/panel_antigravity.h"
#include "vendor/nlohmann/json.hpp"

#include <windows.h>
#include <combaseapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxOutputBytes = 256u * 1024u;
constexpr std::size_t kMaxGroups = 64u;
constexpr std::size_t kMaxWindows = 128u;
constexpr std::size_t kMaxTextBytes = 256u;
constexpr ULONGLONG kCommandTimeoutMs = 12000u;
constexpr DWORD kPollSliceMs = 20u;

struct ScopedHandle {
    HANDLE handle = nullptr;
    explicit ScopedHandle(HANDLE value = nullptr) noexcept : handle(value) {}
    ~ScopedHandle() noexcept { Reset(); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    bool Valid() const noexcept { return handle && handle != INVALID_HANDLE_VALUE; }
    void Reset(HANDLE value = nullptr) noexcept {
        if (Valid()) CloseHandle(handle);
        handle = value;
    }
};

struct ScopedCoTaskMem {
    PWSTR ptr = nullptr;
    ~ScopedCoTaskMem() noexcept {
        if (ptr) CoTaskMemFree(ptr);
    }
};

struct ScopedSid {
    PSID sid = nullptr;
    ~ScopedSid() noexcept {
        if (sid) FreeSid(sid);
    }
    ScopedSid() = default;
    ScopedSid(const ScopedSid&) = delete;
    ScopedSid& operator=(const ScopedSid&) = delete;
};

struct ScopedAttributeList {
    PPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    bool initialized = false;
    ~ScopedAttributeList() noexcept {
        if (initialized && list) DeleteProcThreadAttributeList(list);
        if (list) HeapFree(GetProcessHeap(), 0, list);
    }
    ScopedAttributeList() = default;
    ScopedAttributeList(const ScopedAttributeList&) = delete;
    ScopedAttributeList& operator=(const ScopedAttributeList&) = delete;

    bool InitHandleWhitelist(HANDLE* handles, std::size_t count) noexcept {
        if (!handles || count == 0) return false;
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0) return false;
        list = static_cast<PPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, bytes));
        if (!list) return false;
        if (!InitializeProcThreadAttributeList(list, 1, 0, &bytes)) return false;
        initialized = true;
        return UpdateProcThreadAttribute(
            list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            handles, count * sizeof(HANDLE), nullptr, nullptr) != FALSE;
    }
};

std::wstring Utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                            static_cast<int>(text.size()), out.data(), needed);
    if (written <= 0) return {};
    return out;
}

bool ReadStringField(const Json& obj, const char* key, std::string& out) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return false;
    out = it->get<std::string>();
    return true;
}

bool ParseUnsignedDigits(std::string_view text, std::int64_t& value) noexcept {
    if (text.empty()) return false;
    std::int64_t result = 0;
    for (unsigned char ch : text) {
        if (ch < '0' || ch > '9') return false;
        if (result > (std::numeric_limits<std::int64_t>::max() - 9) / 10) return false;
        result = result * 10 + (ch - '0');
    }
    value = result;
    return true;
}

bool IsLeapYear(std::int64_t year) noexcept {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

unsigned DaysInMonth(std::int64_t year, unsigned month) noexcept {
    constexpr unsigned kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && IsLeapYear(year)) return 29;
    return kDays[month - 1];
}

// Howard Hinnant civil-to-days algorithm (UTC, proleptic Gregorian calendar).
std::int64_t DaysFromCivil(std::int64_t y, unsigned m, unsigned d) noexcept {
    y -= m <= 2 ? 1 : 0;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m > 2 ? m - 3u : m + 9u) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

std::int64_t ParseRfc3339(std::string_view text) noexcept {
    if (text.size() < 20) return 0;
    if (text[4] != '-' || text[7] != '-' || (text[10] != 'T' && text[10] != 't' && text[10] != ' ') ||
        text[13] != ':' || text[16] != ':') {
        return 0;
    }
    std::int64_t year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!ParseUnsignedDigits(text.substr(0, 4), year) ||
        !ParseUnsignedDigits(text.substr(5, 2), month) ||
        !ParseUnsignedDigits(text.substr(8, 2), day) ||
        !ParseUnsignedDigits(text.substr(11, 2), hour) ||
        !ParseUnsignedDigits(text.substr(14, 2), minute) ||
        !ParseUnsignedDigits(text.substr(17, 2), second)) {
        return 0;
    }
    if (year < 1970 || year > 9999 || month < 1 || month > 12) return 0;
    const unsigned maxDay = DaysInMonth(year, static_cast<unsigned>(month));
    if (day < 1 || day > maxDay || hour > 23 || minute > 59 || second > 60) return 0;

    std::size_t pos = 19;
    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        const std::size_t fracStart = pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        if (pos == fracStart) return 0;
    }

    std::int64_t offsetSeconds = 0;
    if (pos >= text.size()) return 0;
    if (text[pos] == 'Z' || text[pos] == 'z') {
        if (pos + 1 != text.size()) return 0;
    } else if (text[pos] == '+' || text[pos] == '-') {
        const std::int64_t sign = text[pos] == '-' ? -1 : 1;
        if (pos + 6 != text.size() || text[pos + 3] != ':') return 0;
        std::int64_t offHour = 0, offMin = 0;
        if (!ParseUnsignedDigits(text.substr(pos + 1, 2), offHour) ||
            !ParseUnsignedDigits(text.substr(pos + 4, 2), offMin) ||
            offHour > 23 || offMin > 59) {
            return 0;
        }
        offsetSeconds = sign * (offHour * 3600 + offMin * 60);
    } else {
        return 0;
    }

    const std::int64_t clampedSec = second == 60 ? 59 : second;
    const std::int64_t days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    const std::int64_t utc = days * 86400 + hour * 3600 + minute * 60 + clampedSec - offsetSeconds;
    return utc > 0 ? utc : 0;
}

std::int64_t ParseWindowDuration(std::string_view text) noexcept {
    if (text.empty()) return 0;
    std::int64_t total = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
        const std::size_t numStart = pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        if (pos == numStart || pos >= text.size()) return 0;
        std::int64_t value = 0;
        if (!ParseUnsignedDigits(text.substr(numStart, pos - numStart), value)) return 0;
        std::int64_t mult = 0;
        switch (text[pos]) {
            case 's': case 'S': mult = 1; break;
            case 'm': case 'M': mult = 60; break;
            case 'h': case 'H': mult = 3600; break;
            case 'd': case 'D': mult = 86400; break;
            case 'w': case 'W': mult = 7 * 86400; break;
            default: return 0;
        }
        ++pos;
        if (value > (std::numeric_limits<std::int64_t>::max() - total) / mult) return 0;
        total += value * mult;
    }
    return total > 0 ? total : 0;
}

bool QueryTokenElevation(HANDLE token, bool& elevated) noexcept {
    TOKEN_ELEVATION info{};
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenElevation, &info, sizeof(info), &size)) return false;
    elevated = info.TokenIsElevated != 0;
    return true;
}

bool QueryTokenIntegrityRid(HANDLE token, DWORD& rid) {
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(TOKEN_MANDATORY_LABEL)) return false;
    std::vector<BYTE> buffer(size);
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &size)) return false;
    const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.data());
    if (!label->Label.Sid || !IsValidSid(label->Label.Sid)) return false;
    const PUCHAR subAuthCount = GetSidSubAuthorityCount(label->Label.Sid);
    if (!subAuthCount || *subAuthCount == 0) return false;
    const PDWORD lastSubAuth = GetSidSubAuthority(label->Label.Sid, static_cast<DWORD>(*subAuthCount - 1u));
    if (!lastSubAuth) return false;
    rid = *lastSubAuth;
    return true;
}

bool ReadTokenUserSid(HANDLE token, std::vector<BYTE>& buffer) {
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return false;
    buffer.resize(size);
    return GetTokenInformation(token, TokenUser, buffer.data(), size, &size) != FALSE;
}

bool SameUserToken(HANDLE a, HANDLE b) {
    std::vector<BYTE> userA;
    std::vector<BYTE> userB;
    if (!ReadTokenUserSid(a, userA) || !ReadTokenUserSid(b, userB)) return false;
    const PSID sidA = reinterpret_cast<const TOKEN_USER*>(userA.data())->User.Sid;
    const PSID sidB = reinterpret_cast<const TOKEN_USER*>(userB.data())->User.Sid;
    return IsValidSid(sidA) && IsValidSid(sidB) && EqualSid(sidA, sidB) != FALSE;
}

bool VerifyDeElevatedSameUserToken(HANDLE selfToken, HANDLE candidateToken) {
    bool candidateElevated = true;
    if (!QueryTokenElevation(candidateToken, candidateElevated) || candidateElevated) return false;
    DWORD integrityRid = SECURITY_MANDATORY_HIGH_RID;
    if (!QueryTokenIntegrityRid(candidateToken, integrityRid) ||
        integrityRid > SECURITY_MANDATORY_MEDIUM_RID) {
        return false;
    }
    return SameUserToken(selfToken, candidateToken);
}

// Step 1: Try the current process's UAC TokenLinkedToken (same user, unelevated).
// Note: Without SeTcbPrivilege, TokenLinkedToken returns an Identification-level
// token that DuplicateTokenEx(TokenPrimary) rejects; Step 2 handles that case.
bool AcquireLinkedUnelevatedPrimaryToken(HANDLE selfToken, ScopedHandle& primaryToken) {
    TOKEN_LINKED_TOKEN linked{};
    DWORD size = 0;
    if (!GetTokenInformation(selfToken, TokenLinkedToken, &linked, sizeof(linked), &size) ||
        !linked.LinkedToken) {
        return false;
    }
    ScopedHandle linkedToken(linked.LinkedToken);
    if (!VerifyDeElevatedSameUserToken(selfToken, linkedToken.handle)) return false;

    HANDLE rawPrimary = nullptr;
    const BOOL ok = DuplicateTokenEx(
        linkedToken.handle,
        TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
        nullptr, SecurityImpersonation, TokenPrimary, &rawPrimary);
    if (!ok || !rawPrimary) return false;
    ScopedHandle dupPrimary(rawPrimary);
    if (!VerifyDeElevatedSameUserToken(selfToken, dupPrimary.handle)) return false;
    primaryToken.Reset(dupPrimary.handle);
    dupPrimary.handle = nullptr;
    return true;
}

// Step 2: Create a same-user restricted LUA primary token from selfToken and
// lower its mandatory integrity level to Medium. Windows exempts restricted
// tokens derived from the caller's own primary token from SeAssignPrimaryTokenPrivilege
// in CreateProcessAsUserW, without modifying privileges or bypassing UAC.
bool AcquireSelfRestrictedLuaPrimaryToken(HANDLE selfToken, ScopedHandle& primaryToken) {
    HANDLE rawRestricted = nullptr;
    if (!CreateRestrictedToken(selfToken, LUA_TOKEN, 0, nullptr, 0, nullptr, 0, nullptr, &rawRestricted) ||
        !rawRestricted) {
        return false;
    }
    ScopedHandle restricted(rawRestricted);

    ScopedSid mediumSid;
    SID_IDENTIFIER_AUTHORITY mandatoryAuthority = SECURITY_MANDATORY_LABEL_AUTHORITY;
    if (!AllocateAndInitializeSid(&mandatoryAuthority, 1, SECURITY_MANDATORY_MEDIUM_RID,
                                  0, 0, 0, 0, 0, 0, 0, &mediumSid.sid) ||
        !mediumSid.sid) {
        return false;
    }
    TOKEN_MANDATORY_LABEL label{};
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = mediumSid.sid;
    const DWORD labelBytes = static_cast<DWORD>(sizeof(label) + GetLengthSid(mediumSid.sid));
    if (!SetTokenInformation(restricted.handle, TokenIntegrityLevel, &label, labelBytes)) {
        return false;
    }

    if (!VerifyDeElevatedSameUserToken(selfToken, restricted.handle)) return false;
    primaryToken.Reset(restricted.handle);
    restricted.handle = nullptr;
    return true;
}

// Step 3: Fallback to a primary token from the unelevated desktop shell belonging
// to the same user. Uses GetShellWindow() only (never FindWindowW(L"Shell_TrayWnd"),
// because HaloDesk's Smooth tray host shares that class name).
bool AcquireUnelevatedShellPrimaryToken(HANDLE selfToken, ScopedHandle& primaryToken) {
    const HWND shellWindow = GetShellWindow();
    if (!shellWindow) return false;
    DWORD shellPid = 0;
    GetWindowThreadProcessId(shellWindow, &shellPid);
    if (!shellPid) return false;

    ScopedHandle shellProcess(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellPid));
    if (!shellProcess.Valid()) return false;

    HANDLE rawShellToken = nullptr;
    if (!OpenProcessToken(shellProcess.handle, TOKEN_QUERY | TOKEN_DUPLICATE, &rawShellToken)) {
        return false;
    }
    ScopedHandle shellToken(rawShellToken);
    if (!VerifyDeElevatedSameUserToken(selfToken, shellToken.handle)) return false;

    HANDLE rawPrimary = nullptr;
    const BOOL ok = DuplicateTokenEx(
        shellToken.handle,
        TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
        nullptr, SecurityImpersonation, TokenPrimary, &rawPrimary);
    if (!ok || !rawPrimary) return false;
    ScopedHandle dupPrimary(rawPrimary);
    if (!VerifyDeElevatedSameUserToken(selfToken, dupPrimary.handle)) return false;
    primaryToken.Reset(dupPrimary.handle);
    dupPrimary.handle = nullptr;
    return true;
}

std::optional<std::pair<std::wstring, std::wstring>> ResolveAgyExecutable() {
    ScopedCoTaskMem localAppData;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData.ptr)) ||
        !localAppData.ptr || !localAppData.ptr[0]) {
        return std::nullopt;
    }
    std::wstring dir = localAppData.ptr;
    if (dir.size() < 3 || dir[1] != L':' || (dir[2] != L'\\' && dir[2] != L'/')) {
        return std::nullopt;
    }
    if (dir.back() != L'\\' && dir.back() != L'/') dir.push_back(L'\\');
    dir += L"agy\\bin";

    std::wstring exe = dir;
    exe += L"\\agy.exe";
    const DWORD attrs = GetFileAttributesW(exe.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return std::nullopt;
    }
    return std::make_pair(std::move(exe), std::move(dir));
}

bool LaunchWithToken(HANDLE token, const std::wstring& exePath, const std::wstring& cmdTemplate,
                     const std::wstring& workDir, STARTUPINFOEXW& siEx, PROCESS_INFORMATION& pi) {
    std::wstring cmdLine = cmdTemplate;
    const DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT;
    if (token) {
        return CreateProcessAsUserW(token, exePath.c_str(), cmdLine.data(),
                                    nullptr, nullptr, TRUE, flags, nullptr, workDir.c_str(),
                                    &siEx.StartupInfo, &pi) != FALSE;
    }
    return CreateProcessW(exePath.c_str(), cmdLine.data(),
                          nullptr, nullptr, TRUE, flags, nullptr, workDir.c_str(),
                          &siEx.StartupInfo, &pi) != FALSE;
}

std::optional<std::string> RunAgyUsageJson() {
    const auto paths = ResolveAgyExecutable();
    if (!paths) return std::nullopt;
    const auto& [exePath, workDir] = *paths;

    HANDLE rawSelfToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &rawSelfToken)) {
        return std::nullopt;
    }
    ScopedHandle selfToken(rawSelfToken);
    bool elevated = true;
    if (!QueryTokenElevation(selfToken.handle, elevated)) return std::nullopt;

    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;

    HANDLE rawRead = nullptr;
    HANDLE rawWrite = nullptr;
    if (!CreatePipe(&rawRead, &rawWrite, &inheritable, 0)) return std::nullopt;
    ScopedHandle readPipe(rawRead);
    ScopedHandle writePipe(rawWrite);
    SetHandleInformation(readPipe.handle, HANDLE_FLAG_INHERIT, 0);

    ScopedHandle nulIn(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    ScopedHandle nulOut(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!nulIn.Valid() || !nulOut.Valid()) return std::nullopt;

    // Restrict handle inheritance strictly to stdin (NUL), stdout (pipe), and stderr (NUL).
    HANDLE inheritedHandles[3] = {nulIn.handle, writePipe.handle, nulOut.handle};
    ScopedAttributeList attrList;
    if (!attrList.InitHandleWhitelist(inheritedHandles, 3)) return std::nullopt;

    STARTUPINFOEXW siEx{};
    siEx.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    siEx.StartupInfo.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    siEx.StartupInfo.wShowWindow = SW_HIDE;
    siEx.StartupInfo.hStdInput = nulIn.handle;
    siEx.StartupInfo.hStdOutput = writePipe.handle;
    siEx.StartupInfo.hStdError = nulOut.handle;
    siEx.lpAttributeList = attrList.list;

    std::wstring cmdTemplate;
    cmdTemplate.reserve(exePath.size() + 16);
    cmdTemplate.push_back(L'"');
    cmdTemplate += exePath;
    cmdTemplate += L"\" usage --json";

    PROCESS_INFORMATION pi{};
    bool started = false;
    if (elevated) {
        // Never execute user-directory agy.exe elevated. Try de-elevated
        // same-user primary tokens in order and fail closed if all fail.
        ScopedHandle token;
        if (AcquireLinkedUnelevatedPrimaryToken(selfToken.handle, token)) {
            started = LaunchWithToken(token.handle, exePath, cmdTemplate, workDir, siEx, pi);
        }
        if (!started && AcquireSelfRestrictedLuaPrimaryToken(selfToken.handle, token)) {
            started = LaunchWithToken(token.handle, exePath, cmdTemplate, workDir, siEx, pi);
        }
        if (!started && AcquireUnelevatedShellPrimaryToken(selfToken.handle, token)) {
            started = LaunchWithToken(token.handle, exePath, cmdTemplate, workDir, siEx, pi);
        }
    } else {
        started = LaunchWithToken(nullptr, exePath, cmdTemplate, workDir, siEx, pi);
    }

    // Close parent-side inheritable handles right away so EOF reflects the child only.
    writePipe.Reset();
    nulIn.Reset();
    nulOut.Reset();

    if (!started) return std::nullopt;
    ScopedHandle childProcess(pi.hProcess);
    ScopedHandle childThread(pi.hThread);

    std::string output;
    output.reserve(4096);
    const ULONGLONG deadline = GetTickCount64() + kCommandTimeoutMs;
    bool failed = false;
    bool exited = false;

    for (;;) {
        DWORD available = 0;
        if (PeekNamedPipe(readPipe.handle, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
            char chunk[4096];
            const DWORD toRead = std::min<DWORD>(available, static_cast<DWORD>(sizeof(chunk)));
            DWORD got = 0;
            if (!ReadFile(readPipe.handle, chunk, toRead, &got, nullptr)) {
                if (GetLastError() == ERROR_BROKEN_PIPE) break;
                failed = true;
                break;
            }
            if (got > 0) {
                if (output.size() + got > kMaxOutputBytes) {
                    failed = true;
                    break;
                }
                output.append(chunk, got);
            }
            if (GetTickCount64() >= deadline) {
                failed = true;
                break;
            }
            continue;
        }

        const DWORD wait = WaitForSingleObject(childProcess.handle, 0);
        if (wait == WAIT_OBJECT_0) {
            exited = true;
            // Drain any bytes written right before exit within the deadline.
            for (;;) {
                if (GetTickCount64() >= deadline) {
                    failed = true;
                    break;
                }
                DWORD finalAvail = 0;
                if (!PeekNamedPipe(readPipe.handle, nullptr, 0, nullptr, &finalAvail, nullptr) || finalAvail == 0) {
                    break;
                }
                char chunk[4096];
                const DWORD toRead = std::min<DWORD>(finalAvail, static_cast<DWORD>(sizeof(chunk)));
                DWORD got = 0;
                if (!ReadFile(readPipe.handle, chunk, toRead, &got, nullptr) || got == 0) break;
                if (output.size() + got > kMaxOutputBytes) {
                    failed = true;
                    break;
                }
                output.append(chunk, got);
            }
            break;
        }

        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            failed = true;
            break;
        }
        const DWORD remaining = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, kPollSliceMs));
        WaitForSingleObject(childProcess.handle, remaining);
    }

    if (failed || !exited) {
        TerminateProcess(childProcess.handle, 1);
        WaitForSingleObject(childProcess.handle, 1000);
        return std::nullopt;
    }

    DWORD exitCode = 1;
    if (!GetExitCodeProcess(childProcess.handle, &exitCode) || exitCode != 0) {
        return std::nullopt;
    }
    return output;
}

}  // namespace

std::vector<UsageWindow> ParseAntigravityUsage(std::string_view json, std::int64_t seen) {
    std::vector<UsageWindow> windows;
    if (json.empty() || json.size() > kMaxOutputBytes) return windows;

    const Json root = Json::parse(json.begin(), json.end(), nullptr, false);
    if (!root.is_object()) return windows;
    const auto cmdIt = root.find("command");
    if (cmdIt == root.end() || !cmdIt->is_object()) return windows;
    const auto dataIt = cmdIt->find("data");
    if (dataIt == cmdIt->end() || !dataIt->is_object()) return windows;
    const auto groupsIt = dataIt->find("groups");
    if (groupsIt == dataIt->end() || !groupsIt->is_array()) return windows;

    std::size_t groupCount = 0;
    for (const auto& group : *groupsIt) {
        if (++groupCount > kMaxGroups || windows.size() >= kMaxWindows) break;
        if (!group.is_object()) continue;

        std::string groupName;
        ReadStringField(group, "name", groupName);
        if (groupName.size() > kMaxTextBytes) groupName.clear();

        const auto bucketsIt = group.find("buckets");
        if (bucketsIt == group.end() || !bucketsIt->is_array()) continue;

        for (const auto& bucket : *bucketsIt) {
            if (windows.size() >= kMaxWindows) break;
            if (!bucket.is_object()) continue;

            const auto remIt = bucket.find("remaining_fraction");
            if (remIt == bucket.end() || !remIt->is_number()) continue;
            const double remaining = remIt->get<double>();
            if (!std::isfinite(remaining)) continue;

            std::string bucketName;
            ReadStringField(bucket, "name", bucketName);
            if (bucketName.empty()) ReadStringField(bucket, "id", bucketName);
            if (bucketName.size() > kMaxTextBytes) bucketName.clear();

            std::string labelUtf8;
            if (!groupName.empty() && !bucketName.empty()) {
                labelUtf8 = groupName;
                labelUtf8 += " - ";
                labelUtf8 += bucketName;
            } else if (!groupName.empty()) {
                labelUtf8 = groupName;
            } else if (!bucketName.empty()) {
                labelUtf8 = bucketName;
            } else {
                continue;
            }

            std::string windowText;
            ReadStringField(bucket, "window", windowText);
            std::string resetText;
            ReadStringField(bucket, "reset_time", resetText);

            UsageWindow entry;
            entry.provider = L"Antigravity";
            entry.label = Utf8ToWide(labelUtf8);
            if (entry.label.empty()) continue;
            entry.used = std::clamp((1.0 - remaining) * 100.0, 0.0, 100.0);
            entry.resetsAt = ParseRfc3339(resetText);
            entry.seconds = ParseWindowDuration(windowText);
            entry.seen = seen;
            windows.push_back(std::move(entry));
        }
    }
    return windows;
}

std::vector<UsageWindow> ReadAntigravityUsage() {
    const auto output = RunAgyUsageJson();
    if (!output) return {};
    const std::time_t now = std::time(nullptr);
    const std::int64_t seen = now > 0 ? static_cast<std::int64_t>(now) : 0;
    return ParseAntigravityUsage(*output, seen);
}

}  // namespace lume::platform::windows::control_center
