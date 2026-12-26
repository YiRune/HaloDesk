#include "platform/windows/control_center/panel_usage_process.h"
#include <windows.h>
#include <combaseapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <string_view>
#include <utility>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {
constexpr auto PipePrefix = LR"(\\.\pipe\HaloDesk.Quota.)";
constexpr DWORD ConnectMs = 3500;
constexpr DWORD CliMs = 12000;
constexpr DWORD IoMs = 2000;
constexpr std::uint8_t AckByte = 0x06u;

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

bool CreateKillOnCloseJob(ScopedHandle& job) noexcept {
    ScopedHandle created(CreateJobObjectW(nullptr, nullptr));
    if (!created.Valid()) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(created.handle, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        return false;
    }
    job.Reset(created.handle);
    created.handle = nullptr;
    return true;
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

// Restrict the one-shot IPC pipe strictly to the current user's SID with only
// the read + 1-byte ACK write rights required (never Everyone / ANONYMOUS).
struct CurrentUserPipeSecurity {
    std::vector<BYTE> userBuffer;
    std::vector<BYTE> aclBuffer;
    SECURITY_DESCRIPTOR sd{};
    SECURITY_ATTRIBUTES sa{};

    bool Init(HANDLE token) {
        if (!ReadTokenUserSid(token, userBuffer)) return false;
        const PSID userSid = reinterpret_cast<const TOKEN_USER*>(userBuffer.data())->User.Sid;
        if (!userSid || !IsValidSid(userSid)) return false;
        const DWORD sidBytes = GetLengthSid(userSid);
        const DWORD aclBytes =
            (static_cast<DWORD>(sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD)) + sidBytes + 3u) & ~3u;
        aclBuffer.assign(aclBytes, 0);
        const auto acl = reinterpret_cast<PACL>(aclBuffer.data());
        if (!InitializeAcl(acl, aclBytes, ACL_REVISION)) return false;
        if (!AddAccessAllowedAce(acl, ACL_REVISION, FILE_GENERIC_READ | FILE_WRITE_DATA, userSid)) return false;
        if (!InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)) return false;
        if (!SetSecurityDescriptorDacl(&sd, TRUE, acl, FALSE)) return false;
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = &sd;
        sa.bInheritHandle = FALSE;
        return true;
    }
};

// An elevated shell must launch the user-installed CLI only in the verified
// interactive desktop user's ordinary context. Never run it as administrator.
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

bool WaitOverlapped(HANDLE pipe, OVERLAPPED& ov, DWORD timeoutMs, DWORD* transferred = nullptr) noexcept {
    const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
    DWORD done = 0;
    if (wait == WAIT_OBJECT_0) {
        if (!GetOverlappedResult(pipe, &ov, &done, FALSE)) return false;
        if (transferred) *transferred = done;
        return true;
    }
    CancelIoEx(pipe, &ov);
    GetOverlappedResult(pipe, &ov, &done, TRUE);
    return false;
}

bool WriteAllOverlapped(HANDLE pipe, HANDLE event, const void* data, std::size_t size, ULONGLONG deadline) noexcept {
    const auto* cursor = static_cast<const BYTE*>(data);
    std::size_t offset = 0;
    while (offset < size) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        if (!ResetEvent(event)) return false;
        OVERLAPPED ov{};
        ov.hEvent = event;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size - offset, 65536u));
        DWORD wrote = 0;
        if (WriteFile(pipe, cursor + offset, chunk, nullptr, &ov)) {
            if (!GetOverlappedResult(pipe, &ov, &wrote, FALSE)) return false;
        } else {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            const DWORD remaining = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, IoMs));
            if (!WaitOverlapped(pipe, ov, remaining, &wrote)) return false;
        }
        if (wrote == 0) return false;
        offset += wrote;
    }
    return true;
}

bool ReadAckOverlapped(HANDLE pipe, HANDLE event, ULONGLONG deadline) noexcept {
    const ULONGLONG now = GetTickCount64();
    if (now >= deadline) return false;
    if (!ResetEvent(event)) return false;
    std::uint8_t ack = 0;
    OVERLAPPED ov{};
    ov.hEvent = event;
    DWORD got = 0;
    if (ReadFile(pipe, &ack, 1, nullptr, &ov)) {
        if (!GetOverlappedResult(pipe, &ov, &got, FALSE)) return false;
    } else {
        if (GetLastError() != ERROR_IO_PENDING) return false;
        const DWORD remaining = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, IoMs));
        if (!WaitOverlapped(pipe, ov, remaining, &got)) return false;
    }
    return got == 1 && ack == AckByte;
}

// Bounded reader for the local CLI anonymous stdout pipe.
std::optional<std::string> ReadReply(HANDLE child, HANDLE pipe, DWORD timeout) {
    std::string bytes;
    const ULONGLONG deadline = GetTickCount64() + timeout;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        const DWORD result = WaitForSingleObject(child, 0);
        DWORD pending = 0;
        if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &pending, nullptr) && pending) {
            char block[4096];
            DWORD got = 0;
            if (!ReadFile(pipe, block, std::min<DWORD>(pending, static_cast<DWORD>(sizeof(block))), &got, nullptr) ||
                !got || bytes.size() + got > MaxUsageBytes) break;
            bytes.append(block, got);
        } else if (result == WAIT_OBJECT_0) {
            DWORD code = 1;
            if (bytes.empty() || !GetExitCodeProcess(child, &code) || code != 0) return std::nullopt;
            return bytes;
        } else if (result == WAIT_TIMEOUT) {
            const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 25u));
            WaitForSingleObject(child, slice);
        } else {
            break;
        }
    }
    TerminateProcess(child, ERROR_TIMEOUT);
    return std::nullopt;
}

// Bounded framed reader for the one-shot desktop helper pipe: reads a 4-byte
// payload length + exact body, replies with a 1-byte ACK, and confirms exit 0.
std::optional<std::string> ReadPipeReply(HANDLE child, HANDLE pipe, DWORD timeout) {
    std::string raw;
    std::size_t expected = 0;
    const ULONGLONG deadline = GetTickCount64() + timeout;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        const DWORD result = WaitForSingleObject(child, 0);
        DWORD pending = 0;
        if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &pending, nullptr) && pending) {
            const std::size_t limit = expected
                ? (sizeof(std::uint32_t) + expected)
                : (sizeof(std::uint32_t) + MaxUsageBytes);
            if (raw.size() >= limit) break;
            char block[4096];
            const DWORD toRead = static_cast<DWORD>(std::min<std::size_t>(
                pending, std::min<std::size_t>(sizeof(block), limit - raw.size())));
            DWORD got = 0;
            if (!ReadFile(pipe, block, toRead, &got, nullptr) || !got) break;
            raw.append(block, got);
            if (expected == 0 && raw.size() >= sizeof(std::uint32_t)) {
                std::uint32_t length = 0;
                std::memcpy(&length, raw.data(), sizeof(length));
                if (length == 0 || length > MaxUsageBytes) break;
                expected = length;
                if (raw.size() > sizeof(std::uint32_t) + expected) break;
            }
            if (expected != 0 && raw.size() == sizeof(std::uint32_t) + expected) {
                const std::uint8_t ack = AckByte;
                DWORD wrote = 0;
                if (!WriteFile(pipe, &ack, 1, &wrote, nullptr) || wrote != 1) break;
                const ULONGLONG afterAck = GetTickCount64();
                const DWORD waitMs = afterAck < deadline
                    ? static_cast<DWORD>(std::min<ULONGLONG>(deadline - afterAck, IoMs))
                    : 0u;
                if (WaitForSingleObject(child, waitMs) != WAIT_OBJECT_0) break;
                DWORD code = 1;
                if (!GetExitCodeProcess(child, &code) || code != 0) return std::nullopt;
                return raw.substr(sizeof(std::uint32_t));
            }
        } else if (result == WAIT_OBJECT_0) {
            return std::nullopt;
        } else if (result == WAIT_TIMEOUT) {
            const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 25u));
            WaitForSingleObject(child, slice);
        } else {
            break;
        }
    }
    TerminateProcess(child, ERROR_TIMEOUT);
    return std::nullopt;
}

std::optional<std::string> RunLocalQuery() {
    const auto paths = ResolveAgyExecutable();
    if (!paths) return std::nullopt;
    const auto& [exePath, workDir] = *paths;
    ScopedHandle job;
    if (!CreateKillOnCloseJob(job)) return std::nullopt;

    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;

    HANDLE rawRead = nullptr;
    HANDLE rawWrite = nullptr;
    if (!CreatePipe(&rawRead, &rawWrite, &inheritable, 0)) return std::nullopt;
    ScopedHandle readPipe(rawRead);
    ScopedHandle writePipe(rawWrite);
    if (!SetHandleInformation(readPipe.handle, HANDLE_FLAG_INHERIT, 0)) return std::nullopt;

    ScopedHandle nulIn(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    ScopedHandle nulOut(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!nulIn.Valid() || !nulOut.Valid()) return std::nullopt;

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = nulIn.handle;
    startup.hStdOutput = writePipe.handle;
    startup.hStdError = nulOut.handle;
    std::wstring command = L"\"" + exePath + L"\" usage --json";
    PROCESS_INFORMATION pi{};
    HANDLE stdHandles[]{nulIn.handle, writePipe.handle, nulOut.handle};
    ScopedAttributeList attrs;
    if (!attrs.InitHandleWhitelist(stdHandles, 3)) return std::nullopt;
    STARTUPINFOEXW extended{};
    extended.StartupInfo = startup;
    extended.StartupInfo.cb = sizeof(extended);
    extended.lpAttributeList = attrs.list;
    if (!CreateProcessW(exePath.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                        nullptr, workDir.c_str(), &extended.StartupInfo, &pi)) {
        return std::nullopt;
    }
    ScopedHandle process(pi.hProcess), thread(pi.hThread);
    writePipe.Reset();
    nulIn.Reset();
    nulOut.Reset();
    if (!AssignProcessToJobObject(job.handle, process.handle) ||
        ResumeThread(thread.handle) == static_cast<DWORD>(-1)) {
        TerminateProcess(process.handle, 1);
        return std::nullopt;
    }
    thread.Reset();
    return ReadReply(process.handle, readPipe.handle, CliMs);
}

bool OrdinaryUser(HANDLE token) {
    bool elevated = true;
    DWORD integrity = SECURITY_MANDATORY_HIGH_RID;
    return QueryTokenElevation(token, elevated) && !elevated &&
           QueryTokenIntegrityRid(token, integrity) && integrity <= SECURITY_MANDATORY_MEDIUM_RID;
}

// Launch our installed shell helper in the same desktop context as the taskbar
// core. No inherited handles cross the elevation boundary. Only the helper starts
// the user-installed executable, with the local anonymous pipe above.
std::optional<std::string> QueryViaDesktop(HANDLE self) {
    ScopedHandle token;
    if (!AcquireUnelevatedShellPrimaryToken(self, token)) return std::nullopt;
    ScopedHandle job;
    if (!CreateKillOnCloseJob(job)) return std::nullopt;

    wchar_t path[32768]{}, id[40]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, 32768);
    GUID guid{};
    if (!n || n >= 32768 || FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, id, 40)) return std::nullopt;
    const auto end = std::wstring_view(path, n).rfind(L'\\');
    if (end == std::wstring_view::npos) return std::nullopt;
    const std::wstring folder(path, end);
    const auto exe = folder + L"\\HaloDeskIconHost.exe";
    auto cmd = L"\"" + exe + L"\" --usage-antigravity " + id + L" " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessWithTokenW(token.handle, 0, exe.c_str(), cmd.data(),
                                 CREATE_SUSPENDED | CREATE_NO_WINDOW,
                                 nullptr, folder.c_str(), &si, &pi)) {
        return std::nullopt;
    }
    ScopedHandle process(pi.hProcess), thread(pi.hThread);
    if (!AssignProcessToJobObject(job.handle, process.handle) ||
        ResumeThread(thread.handle) == static_cast<DWORD>(-1)) {
        TerminateProcess(process.handle, 1);
        return std::nullopt;
    }
    thread.Reset();

    const auto pipeName = std::wstring(PipePrefix) + id;
    const ULONGLONG endAt = GetTickCount64() + ConnectMs;
    for (;;) {
        ScopedHandle input(CreateFileW(pipeName.c_str(), FILE_GENERIC_READ | FILE_WRITE_DATA, 0,
                                       nullptr, OPEN_EXISTING,
                                       SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr));
        if (input.Valid()) {
            ULONG server = 0;
            if (!GetNamedPipeServerProcessId(input.handle, &server) || server != pi.dwProcessId) {
                TerminateProcess(process.handle, ERROR_TIMEOUT);
                return std::nullopt;
            }
            return ReadPipeReply(process.handle, input.handle, CliMs + IoMs);
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= endAt) break;
        const DWORD slice = static_cast<DWORD>(std::min<ULONGLONG>(endAt - now, 20u));
        if (WaitForSingleObject(process.handle, slice) != WAIT_TIMEOUT) break;
    }
    TerminateProcess(process.handle, ERROR_TIMEOUT);
    return std::nullopt;
}
} // namespace

std::optional<std::string> QueryUsageJson() {
    ScopedHandle self;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self.handle)) return std::nullopt;
    if (OrdinaryUser(self.handle)) return RunLocalQuery();
    // Avoid launching a helper on desktops without the CLI. The ordinary
    // user process resolves the executable independently before running it.
    if (!ResolveAgyExecutable()) return std::nullopt;
    return QueryViaDesktop(self.handle);
}

int ServeUsageQuery(const wchar_t* id, const wchar_t* parent) {
    ScopedHandle self;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self.handle) || !OrdinaryUser(self.handle)) return 1;
    GUID guid{};
    wchar_t expected[40]{};
    if (!id || !parent || parent[0] < L'1' || parent[0] > L'9' ||
        wcslen(id) != 38 || FAILED(CLSIDFromString(id, &guid)) ||
        !StringFromGUID2(guid, expected, 40) || wcscmp(id, expected)) return 2;
    wchar_t* end = nullptr;
    const auto pid = wcstoul(parent, &end, 10);
    if (!pid || !end || *end) return 2;

    CurrentUserPipeSecurity pipeSecurity;
    if (!pipeSecurity.Init(self.handle)) return 3;
    const auto pipeName = std::wstring(PipePrefix) + expected;
    ScopedHandle output(CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 65536u, 64u, 0, &pipeSecurity.sa));
    if (!output.Valid()) return 3;
    ScopedHandle ioEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!ioEvent.Valid()) return 3;

    OVERLAPPED connectOv{};
    connectOv.hEvent = ioEvent.handle;
    if (!ConnectNamedPipe(output.handle, &connectOv)) {
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            if (!WaitOverlapped(output.handle, connectOv, ConnectMs)) return 4;
        } else if (err != ERROR_PIPE_CONNECTED) {
            return 4;
        }
    }
    ULONG client = 0;
    if (!GetNamedPipeClientProcessId(output.handle, &client) || client != pid) return 5;
    const auto result = RunLocalQuery();
    if (!result || result->empty() || result->size() > MaxUsageBytes) return 6;

    const auto length = static_cast<std::uint32_t>(result->size());
    const ULONGLONG ioDeadline = GetTickCount64() + IoMs;
    if (!WriteAllOverlapped(output.handle, ioEvent.handle, &length, sizeof(length), ioDeadline) ||
        !WriteAllOverlapped(output.handle, ioEvent.handle, result->data(), result->size(), ioDeadline)) {
        return 7;
    }
    return ReadAckOverlapped(output.handle, ioEvent.handle, ioDeadline) ? 0 : 8;
}
} // namespace lume::platform::windows::control_center
