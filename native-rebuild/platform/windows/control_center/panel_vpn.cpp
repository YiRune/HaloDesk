#include "platform/windows/control_center/panel_vpn.h"

#include <windows.h>
#include <ras.h>
#include <raserror.h>

#include <algorithm>
#include <cwchar>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {

constexpr DWORD kDialTimeoutMs = 8000;
constexpr DWORD kHangUpTimeoutMs = 2000;
constexpr DWORD kHangUpPollMs = 10;
constexpr std::size_t kMaxEnumAttempts = 4;
constexpr DWORD kMaxRasBufferBytes = 4u * 1024u * 1024u;
constexpr DWORD kMaxEntryPropsBytes = 1024u * 1024u;

struct DefaultVpnEntry {
    std::wstring name;
    std::wstring phonebookPath;
};

struct ScopedHandle {
    HANDLE handle = nullptr;
    explicit ScopedHandle(HANDLE value = nullptr) noexcept : handle(value) {}
    ~ScopedHandle() noexcept {
        if (handle) CloseHandle(handle);
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
};

struct ScopedDialParams {
    RASDIALPARAMSW value{};
    ScopedDialParams() noexcept { value.dwSize = sizeof(value); }
    ~ScopedDialParams() noexcept { SecureZeroMemory(&value, sizeof(value)); }
    ScopedDialParams(const ScopedDialParams&) = delete;
    ScopedDialParams& operator=(const ScopedDialParams&) = delete;
};

struct DialState {
    std::mutex mutex;
    bool finished = false;
    bool succeeded = false;
    ScopedHandle event;

    explicit DialState(HANDLE eventHandle) noexcept : event(eventHandle) {}
};

std::mutex g_dialRegistryMutex;
std::map<ULONG_PTR, std::shared_ptr<DialState>> g_activeDials;
ULONG_PTR g_nextDialId = 1;

template <std::size_t N>
std::wstring ReadBounded(const wchar_t (&buffer)[N]) {
    return std::wstring(buffer, wcsnlen(buffer, N));
}

bool SameTextInsensitive(const std::wstring& left, const std::wstring& right) noexcept {
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool ValidEntryName(const std::wstring& name) noexcept {
    return !name.empty() && name.size() <= static_cast<std::size_t>(RAS_MaxEntryName) &&
           name.find(L'\0') == std::wstring::npos;
}

bool IsDefaultVpnEntry(const std::wstring& name) {
    if (!ValidEntryName(name)) return false;
    DWORD size = 0;
    const DWORD probe = RasGetEntryPropertiesW(nullptr, name.c_str(), nullptr, &size, nullptr, nullptr);
    if (probe != ERROR_BUFFER_TOO_SMALL && probe != ERROR_SUCCESS) return false;
    if (size < sizeof(RASENTRYW) || size > kMaxEntryPropsBytes) return false;

    std::vector<BYTE> buffer(size, 0);
    auto* entry = reinterpret_cast<RASENTRYW*>(buffer.data());
    entry->dwSize = sizeof(RASENTRYW);
    DWORD actual = size;
    if (RasGetEntryPropertiesW(nullptr, name.c_str(), entry, &actual, nullptr, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    return entry->dwType == RASET_Vpn;
}

std::vector<DefaultVpnEntry> EnumDefaultVpnEntries() {
    DWORD bytes = 0;
    DWORD count = 0;
    const DWORD probe = RasEnumEntriesW(nullptr, nullptr, nullptr, &bytes, &count);
    if (probe != ERROR_BUFFER_TOO_SMALL || bytes == 0 || bytes > kMaxRasBufferBytes) {
        return {};
    }

    std::vector<RASENTRYNAMEW> raw;
    for (std::size_t attempt = 0; attempt < kMaxEnumAttempts; ++attempt) {
        if (bytes == 0 || bytes > kMaxRasBufferBytes) return {};
        const std::size_t slots =
            (static_cast<std::size_t>(bytes) + sizeof(RASENTRYNAMEW) - 1) / sizeof(RASENTRYNAMEW);
        if (slots == 0) return {};
        raw.assign(slots, RASENTRYNAMEW{});
        raw[0].dwSize = sizeof(RASENTRYNAMEW);
        DWORD actualBytes = static_cast<DWORD>(raw.size() * sizeof(RASENTRYNAMEW));
        DWORD actualCount = 0;
        const DWORD status = RasEnumEntriesW(nullptr, nullptr, raw.data(), &actualBytes, &actualCount);
        if (status == ERROR_SUCCESS) {
            count = std::min<DWORD>(actualCount, static_cast<DWORD>(raw.size()));
            break;
        }
        if (status != ERROR_BUFFER_TOO_SMALL || attempt + 1 == kMaxEnumAttempts) {
            return {};
        }
        bytes = actualBytes;
    }

    std::vector<DefaultVpnEntry> entries;
    for (DWORD i = 0; i < count; ++i) {
        std::wstring name = ReadBounded(raw[i].szEntryName);
        if (!ValidEntryName(name)) continue;
        const bool duplicate = std::any_of(entries.begin(), entries.end(), [&](const DefaultVpnEntry& existing) {
            return SameTextInsensitive(existing.name, name);
        });
        if (duplicate || !IsDefaultVpnEntry(name)) continue;
        entries.push_back(DefaultVpnEntry{std::move(name), ReadBounded(raw[i].szPhonebookPath)});
    }
    return entries;
}

std::vector<RASCONNW> EnumActiveConnections() {
    DWORD bytes = 0;
    DWORD count = 0;
    const DWORD probe = RasEnumConnectionsW(nullptr, &bytes, &count);
    if (probe != ERROR_BUFFER_TOO_SMALL || bytes == 0 || bytes > kMaxRasBufferBytes) {
        return {};
    }

    std::vector<RASCONNW> raw;
    for (std::size_t attempt = 0; attempt < kMaxEnumAttempts; ++attempt) {
        if (bytes == 0 || bytes > kMaxRasBufferBytes) return {};
        const std::size_t slots =
            (static_cast<std::size_t>(bytes) + sizeof(RASCONNW) - 1) / sizeof(RASCONNW);
        if (slots == 0) return {};
        raw.assign(slots, RASCONNW{});
        raw[0].dwSize = sizeof(RASCONNW);
        DWORD actualBytes = static_cast<DWORD>(raw.size() * sizeof(RASCONNW));
        DWORD actualCount = 0;
        const DWORD status = RasEnumConnectionsW(raw.data(), &actualBytes, &actualCount);
        if (status == ERROR_SUCCESS) {
            raw.resize(std::min<DWORD>(actualCount, static_cast<DWORD>(raw.size())));
            return raw;
        }
        if (status != ERROR_BUFFER_TOO_SMALL || attempt + 1 == kMaxEnumAttempts) {
            return {};
        }
        bytes = actualBytes;
    }
    return {};
}

bool ConnectionMatchesEntry(const RASCONNW& conn, const DefaultVpnEntry& entry) {
    if (!SameTextInsensitive(ReadBounded(conn.szEntryName), entry.name)) return false;
    const std::wstring connPhonebook = ReadBounded(conn.szPhonebook);
    if (!connPhonebook.empty() && !entry.phonebookPath.empty()) {
        return SameTextInsensitive(connPhonebook, entry.phonebookPath);
    }
    return _wcsicmp(ReadBounded(conn.szDeviceType).c_str(), L"vpn") == 0;
}

HRASCONN FindConnectionHandle(const std::vector<RASCONNW>& connections, const DefaultVpnEntry& entry) {
    for (const auto& conn : connections) {
        if (conn.hrasconn && ConnectionMatchesEntry(conn, entry)) return conn.hrasconn;
    }
    return nullptr;
}

bool HangUpBounded(HRASCONN conn, DWORD timeoutMs) noexcept {
    if (!conn) return false;
    const DWORD hangStatus = RasHangUpW(conn);
    if (hangStatus == ERROR_INVALID_HANDLE) return true;
    if (hangStatus != ERROR_SUCCESS) return false;

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        RASCONNSTATUSW status{};
        status.dwSize = sizeof(status);
        const DWORD query = RasGetConnectStatusW(conn, &status);
        if (query == ERROR_INVALID_HANDLE) return true;
        if (query != ERROR_SUCCESS) return false;
        if (status.rasconnstate == RASCS_Disconnected) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(kHangUpPollMs);
    }
}

void RemoveActiveDial(ULONG_PTR dialId) noexcept {
    try {
        std::lock_guard<std::mutex> lock(g_dialRegistryMutex);
        g_activeDials.erase(dialId);
    } catch (...) {
    }
}

DWORD WINAPI DialCallback(ULONG_PTR callbackId, DWORD, HRASCONN, UINT,
                          RASCONNSTATE connState, DWORD error, DWORD) noexcept {
    try {
        std::shared_ptr<DialState> state;
        {
            std::lock_guard<std::mutex> lock(g_dialRegistryMutex);
            const auto found = g_activeDials.find(callbackId);
            if (found == g_activeDials.end()) return FALSE;
            state = found->second;
        }

        bool done = false;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->finished) return FALSE;
            if (connState == RASCS_Connected) {
                state->succeeded = (error == ERROR_SUCCESS);
                state->finished = true;
                done = true;
            } else if (error != ERROR_SUCCESS || connState == RASCS_Disconnected ||
                       (connState >= RASCS_PAUSED && connState < RASCS_DONE)) {
                state->succeeded = false;
                state->finished = true;
                done = true;
            }
        }
        if (done) {
            SetEvent(state->event.handle);
            return FALSE;
        }
        return TRUE;
    } catch (...) {
        return FALSE;
    }
}

bool DialSavedCredentialsNoUi(const std::wstring& entryName) {
    if (!ValidEntryName(entryName)) return false;

    ScopedDialParams params;
    for (std::size_t i = 0; i < entryName.size(); ++i) {
        params.value.szEntryName[i] = entryName[i];
    }

    // RasGetEntryDialParamsW does not return a plaintext password; Microsoft documents
    // szPassword receives only an opaque handle required by RasDialW to use system-saved
    // credentials. It is never inspected, copied, or logged, and is scrubbed on scope exit.
    BOOL hasPassword = FALSE;
    if (RasGetEntryDialParamsW(nullptr, &params.value, &hasPassword) != ERROR_SUCCESS) {
        return false;
    }
    (void)hasPassword;

    HANDLE rawEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!rawEvent) return false;
    auto state = std::make_shared<DialState>(rawEvent);

    ULONG_PTR dialId = 0;
    {
        std::lock_guard<std::mutex> lock(g_dialRegistryMutex);
        dialId = g_nextDialId++;
        if (dialId == 0) dialId = g_nextDialId++;
        g_activeDials.emplace(dialId, state);
    }
    params.value.dwCallbackId = dialId;

    RASDIALEXTENSIONS extensions{};
    extensions.dwSize = sizeof(extensions);
    // Suppress connected/reconnect UI and omit RDEOPT_PausedStates and
    // RDEOPT_InvokeAutoTriggerCredentialUI so interactive prompts fail immediately.
    extensions.dwfOptions =
        RDEOPT_DisableConnectedUI | RDEOPT_DisableReconnectUI | RDEOPT_DisableReconnect;

    HRASCONN conn = nullptr;
    const DWORD dialStatus =
        RasDialW(&extensions, nullptr, &params.value, 2, reinterpret_cast<LPVOID>(&DialCallback), &conn);
    SecureZeroMemory(&params.value, sizeof(params.value));

    if (dialStatus != ERROR_SUCCESS) {
        RemoveActiveDial(dialId);
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->finished = true;
            state->succeeded = false;
        }
        if (conn) HangUpBounded(conn, kHangUpTimeoutMs);
        return false;
    }

    (void)WaitForSingleObject(state->event.handle, kDialTimeoutMs);
    RemoveActiveDial(dialId);

    bool succeeded = false;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->finished) {
            succeeded = state->succeeded;
        } else {
            state->finished = true;
            state->succeeded = false;
        }
    }

    if (!succeeded && conn) {
        HangUpBounded(conn, kHangUpTimeoutMs);
    }
    return succeeded;
}

}  // namespace

std::vector<VpnEntry> ReadVpn() {
    const auto entries = EnumDefaultVpnEntries();
    if (entries.empty()) return {};

    const auto connections = EnumActiveConnections();
    std::vector<VpnEntry> result;
    result.reserve(entries.size());
    for (const auto& entry : entries) {
        result.push_back(VpnEntry{entry.name, FindConnectionHandle(connections, entry) != nullptr});
    }
    return result;
}

bool ToggleVpn(const VpnEntry& entry) {
    if (!ValidEntryName(entry.name)) return false;

    const auto entries = EnumDefaultVpnEntries();
    const auto found = std::find_if(entries.begin(), entries.end(), [&](const DefaultVpnEntry& item) {
        return SameTextInsensitive(item.name, entry.name);
    });
    if (found == entries.end()) return false;

    const auto connections = EnumActiveConnections();
    const HRASCONN active = FindConnectionHandle(connections, *found);

    if (entry.connected) {
        if (!active) return false;
        return HangUpBounded(active, kHangUpTimeoutMs);
    }
    if (active) return false;
    return DialSavedCredentialsNoUi(found->name);
}

}  // namespace lume::platform::windows::control_center
