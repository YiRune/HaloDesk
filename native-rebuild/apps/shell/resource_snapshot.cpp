#include "apps/shell/resource_snapshot.h"
#include "platform/windows/text_util.h"

#include "vendor/nlohmann/json.hpp"
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <queue>
#include <unordered_set>

namespace lume::shell::resources {
namespace {
using Json = nlohmann::json;

std::wstring Lower(std::wstring_view value) {
    std::wstring result(value);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return result;
}

bool Contains(std::wstring_view value, std::wstring_view needle) {
    return value.find(needle) != std::wstring_view::npos;
}

using lume::text::Utf8;

using lume::text::Wide;

void Add(ResourceGroup& group, const ProcessSample& process) {
    group.processes.push_back(process);
    ++group.processCount;
}

template <typename Value, typename Getter>
void SumOptional(const std::vector<ProcessSample>& processes,
                 std::optional<std::uint64_t>& output, Getter getter) {
    if (processes.empty()) {
        output.reset();
        return;
    }
    std::uint64_t sum = 0;
    for (const auto& process : processes) {
        const auto value = getter(process);
        if (!value) {
            output.reset();
            return;
        }
        if (*value > UINT64_MAX - sum) {
            output.reset();
            return;
        }
        sum += *value;
    }
    output = sum;
}

void Finalize(ResourceGroup& group) {
    if (group.processes.empty()) {
        group.coverage = Coverage::Unavailable;
        group.workingSetBytes.reset();
        group.privateWorkingSetBytes.reset();
        group.privateBytes.reset();
        group.handleCount.reset();
        group.threadCount.reset();
        group.gpuDedicatedBytes.reset();
        group.gpuSharedBytes.reset();
        return;
    }
    SumOptional<std::uint64_t>(group.processes, group.workingSetBytes,
                               [](const ProcessSample& process) { return process.workingSetBytes; });
    SumOptional<std::uint64_t>(group.processes, group.privateWorkingSetBytes,
                               [](const ProcessSample& process) { return process.privateWorkingSetBytes; });
    SumOptional<std::uint64_t>(group.processes, group.privateBytes,
                               [](const ProcessSample& process) { return process.privateBytes; });
    SumOptional<std::uint64_t>(group.processes, group.handleCount,
                               [](const ProcessSample& process) { return process.handleCount; });
    SumOptional<std::uint64_t>(group.processes, group.threadCount,
                               [](const ProcessSample& process) { return process.threadCount; });
    SumOptional<std::uint64_t>(group.processes, group.gpuDedicatedBytes,
                               [](const ProcessSample& process) { return process.gpuDedicatedBytes; });
    SumOptional<std::uint64_t>(group.processes, group.gpuSharedBytes,
                               [](const ProcessSample& process) { return process.gpuSharedBytes; });
    group.coverage = group.workingSetBytes ? Coverage::Complete : Coverage::Partial;
}

ResourceGroup& GroupForRole(ResourceSnapshot& snapshot, ResourceRole role) {
    switch (role) {
        case ResourceRole::Shell: return snapshot.shell;
        case ResourceRole::WebViewBrowser:
        case ResourceRole::WebViewRenderer:
        case ResourceRole::WebViewGpu:
        case ResourceRole::WebViewUtility:
        case ResourceRole::WebViewCrashpad: return snapshot.webview;
        case ResourceRole::MusicHost: return snapshot.music;
        case ResourceRole::Wallpaper: return snapshot.wallpaper;
        case ResourceRole::Other: return snapshot.nonWallpaper;
    }
    return snapshot.nonWallpaper;
}

Json OptionalNumber(const std::optional<std::uint64_t>& value) {
    return value ? Json(*value) : Json(nullptr);
}

Json ProcessJson(const ProcessSample& process) {
    return Json{
        {"pid", process.pid},
        {"parentPid", process.parentPid},
        {"name", Utf8(process.name)},
        {"role", Utf8(ResourceRoleName(process.role))},
        {"workingSetBytes", OptionalNumber(process.workingSetBytes)},
        {"privateWorkingSetBytes", OptionalNumber(process.privateWorkingSetBytes)},
        {"privateBytes", OptionalNumber(process.privateBytes)},
        {"handleCount", OptionalNumber(process.handleCount)},
        {"threadCount", OptionalNumber(process.threadCount)},
        {"gpuDedicatedBytes", OptionalNumber(process.gpuDedicatedBytes)},
        {"gpuSharedBytes", OptionalNumber(process.gpuSharedBytes)},
    };
}

Json GroupJson(const ResourceGroup& group) {
    Json processes = Json::array();
    for (const auto& process : group.processes) processes.push_back(ProcessJson(process));
    return Json{
        {"workingSetBytes", OptionalNumber(group.workingSetBytes)},
        {"privateWorkingSetBytes", OptionalNumber(group.privateWorkingSetBytes)},
        {"privateBytes", OptionalNumber(group.privateBytes)},
        {"handleCount", OptionalNumber(group.handleCount)},
        {"threadCount", OptionalNumber(group.threadCount)},
        {"gpuDedicatedBytes", OptionalNumber(group.gpuDedicatedBytes)},
        {"gpuSharedBytes", OptionalNumber(group.gpuSharedBytes)},
        {"processCount", group.processCount},
        {"coverage", Utf8(CoverageName(group.coverage))},
        {"processes", std::move(processes)},
    };
}

struct ProcessMeta {
    DWORD pid = 0;
    DWORD parentPid = 0;
    DWORD threadCount = 0;
    std::wstring name;
};

std::vector<ProcessMeta> ProcessList() {
    std::vector<ProcessMeta> result;
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return result;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            result.push_back(ProcessMeta{
                entry.th32ProcessID, entry.th32ParentProcessID, entry.cntThreads, entry.szExeFile});
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

// SDK-independent layout matching PROCESS_MEMORY_COUNTERS_EX2 (Win10 22H2+/Win11).
struct ProcessMemoryCountersEx2Compat {
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivateUsage;
    SIZE_T PrivateWorkingSetSize;
    ULONG64 SharedCommitUsage;
};
static_assert(offsetof(ProcessMemoryCountersEx2Compat, PrivateWorkingSetSize) == sizeof(PROCESS_MEMORY_COUNTERS_EX),
              "PROCESS_MEMORY_COUNTERS_EX2 layout mismatch");

std::wstring ReadProcessCommandLine(HANDLE process) {
    struct UnicodeStringView {
        USHORT Length;
        USHORT MaximumLength;
        PWSTR Buffer;
    };
    using NtQueryInformationProcessFn = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<NtQueryInformationProcessFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    if (!query) return {};
    constexpr ULONG kProcessCommandLineInformation = 60;
    constexpr ULONG kMaxBytes = 65536;
    ULONG needed = 0;
    query(process, kProcessCommandLineInformation, nullptr, 0, &needed);
    if (!needed || needed > kMaxBytes) return {};
    std::vector<unsigned char> buffer(needed);
    if (query(process, kProcessCommandLineInformation, buffer.data(), needed, &needed) != 0) return {};
    if (needed < sizeof(UnicodeStringView) || needed > buffer.size()) return {};
    const auto* value = reinterpret_cast<const UnicodeStringView*>(buffer.data());
    if (!value->Buffer || value->Length == 0 || (value->Length % sizeof(wchar_t)) != 0) return {};
    const auto* start = reinterpret_cast<const unsigned char*>(value->Buffer);
    const auto* begin = buffer.data();
    if (start < begin || static_cast<std::size_t>(start - begin) + value->Length > needed) return {};
    return std::wstring(value->Buffer, value->Length / sizeof(wchar_t));
}

void ProcessCounters(ProcessSample& sample) {
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, sample.pid);
    if (!process) return;
    // Retain only a process role flag for WebView2. Command lines can contain private data.
    if (Lower(sample.name) == L"msedgewebview2.exe") {
        const auto command = Lower(ReadProcessCommandLine(process));
        for (const auto type : {L"--type=gpu-process", L"--type=renderer", L"--type=utility", L"--type=crashpad-handler"}) {
            if (Contains(command, type)) { sample.commandLine = type; break; }
        }
    }
    DWORD handles = 0;
    if (GetProcessHandleCount(process, &handles) != FALSE) sample.handleCount = handles;
    ProcessMemoryCountersEx2Compat countersEx2{};
    countersEx2.cb = sizeof(countersEx2);
    if (GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&countersEx2),
                             sizeof(countersEx2)) != FALSE) {
        sample.privateBytes = countersEx2.PrivateUsage;
        sample.workingSetBytes = countersEx2.WorkingSetSize;
        sample.privateWorkingSetBytes = countersEx2.PrivateWorkingSetSize;
        CloseHandle(process);
        return;
    }
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    const bool complete = GetProcessMemoryInfo(
        process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)) != FALSE;
    CloseHandle(process);
    if (!complete) return;
    sample.privateBytes = counters.PrivateUsage;
    sample.workingSetBytes = counters.WorkingSetSize;
}
}

ResourceRole ClassifyProcess(std::wstring_view name, std::wstring_view commandLine) {
    const auto executable = Lower(name);
    const auto command = Lower(commandLine);
    if (executable == L"halodesk.exe" || executable == L"lumeshell.exe" || executable == L"lume.exe")
        return ResourceRole::Shell;
    if (executable == L"lumemusichost.exe") return ResourceRole::MusicHost;
    if (executable == L"mpv.exe") return ResourceRole::Wallpaper;
    if (executable != L"msedgewebview2.exe") return ResourceRole::Other;
    if (Contains(command, L"--type=gpu-process")) return ResourceRole::WebViewGpu;
    if (Contains(command, L"--type=renderer")) return ResourceRole::WebViewRenderer;
    if (Contains(command, L"--type=utility")) return ResourceRole::WebViewUtility;
    if (Contains(command, L"--type=crashpad-handler")) return ResourceRole::WebViewCrashpad;
    return ResourceRole::WebViewBrowser;
}

ResourceSnapshot Aggregate(const std::vector<ProcessSample>& samples) {
    ResourceSnapshot snapshot;
    GetSystemTimeAsFileTime(&snapshot.sampledAt);
    for (const auto& original : samples) {
        auto process = original;
        process.role = ClassifyProcess(process.name, process.commandLine);
        snapshot.processes.push_back(process);
        if(process.role!=ResourceRole::Other)Add(GroupForRole(snapshot, process.role), process);
        if (process.role != ResourceRole::Wallpaper) Add(snapshot.nonWallpaper, process);
        if (process.role == ResourceRole::WebViewGpu || process.gpuDedicatedBytes ||
            process.gpuSharedBytes)
            Add(snapshot.gpu, process);
    }
    Finalize(snapshot.shell);
    Finalize(snapshot.webview);
    Finalize(snapshot.music);
    Finalize(snapshot.gpu);
    Finalize(snapshot.wallpaper);
    Finalize(snapshot.nonWallpaper);
    return snapshot;
}

ResourceSnapshot SampleProcessTree(DWORD rootPid) {
    const auto list = ProcessList();
    std::unordered_set<DWORD> selected{rootPid};
    std::queue<DWORD> pending;
    pending.push(rootPid);
    while (!pending.empty()) {
        const auto parent = pending.front();
        pending.pop();
        for (const auto& process : list) {
            if (process.parentPid == parent && selected.insert(process.pid).second)
                pending.push(process.pid);
        }
    }
    std::vector<ProcessSample> samples;
    for (const auto& process : list) {
        if (selected.find(process.pid) == selected.end()) continue;
        ProcessSample sample;
        sample.pid = process.pid;
        sample.parentPid = process.parentPid;
        sample.name = process.name;
        sample.threadCount = process.threadCount;
        ProcessCounters(sample);
        samples.push_back(std::move(sample));
    }
    return Aggregate(samples);
}

const wchar_t* ResourceRoleName(ResourceRole role) noexcept {
    switch (role) {
        case ResourceRole::Shell: return L"Shell";
        case ResourceRole::WebViewBrowser: return L"WebViewBrowser";
        case ResourceRole::WebViewRenderer: return L"WebViewRenderer";
        case ResourceRole::WebViewGpu: return L"WebViewGpu";
        case ResourceRole::WebViewUtility: return L"WebViewUtility";
        case ResourceRole::WebViewCrashpad: return L"WebViewCrashpad";
        case ResourceRole::MusicHost: return L"MusicHost";
        case ResourceRole::Wallpaper: return L"Wallpaper";
        case ResourceRole::Other: return L"Other";
    }
    return L"Other";
}

const wchar_t* CoverageName(Coverage coverage) noexcept {
    switch (coverage) {
        case Coverage::Unavailable: return L"unavailable";
        case Coverage::Partial: return L"partial";
        case Coverage::Complete: return L"complete";
    }
    return L"unavailable";
}

std::wstring EncodeResourceSnapshot(const ResourceSnapshot& snapshot) {
    Json processes = Json::array();
    for (const auto& process : snapshot.processes) processes.push_back(ProcessJson(process));
    const Json value{
        {"version", 1},
        {"type", "resource-snapshot"},
        {"schemaVersion", snapshot.schemaVersion},
        {"sampledAt", {
            {"low", snapshot.sampledAt.dwLowDateTime},
            {"high", snapshot.sampledAt.dwHighDateTime},
        }},
        {"shell", GroupJson(snapshot.shell)},
        {"webview", GroupJson(snapshot.webview)},
        {"music", GroupJson(snapshot.music)},
        {"gpu", GroupJson(snapshot.gpu)},
        {"wallpaper", GroupJson(snapshot.wallpaper)},
        {"nonWallpaper", GroupJson(snapshot.nonWallpaper)},
        {"processes", std::move(processes)},
    };
    return Wide(value.dump());
}

}  // namespace lume::shell::resources
