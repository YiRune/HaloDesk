#pragma once

#include <windows.h>
#include <iostream>
#include <string>
#include <string_view>

namespace lume::test {

// A hidden window on the input desktop can still receive real shell events.
// Keep the desktop alive until all process-lifetime UI threads have exited.
inline std::wstring PrivateDesktopName(std::wstring_view prefix) {
    const auto desktop = GetThreadDesktop(GetCurrentThreadId());
    wchar_t name[128]{};
    BOOL input = TRUE;
    DWORD bytes = 0;
    if (!desktop || !GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &bytes) ||
        !GetUserObjectInformationW(desktop, UOI_IO, &input, sizeof(input), &bytes) || input ||
        std::wstring_view(name).substr(0, prefix.size()) != prefix) return {};
    return name;
}

inline int RunOnPrivateDesktop(const wchar_t* prefix) {
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
    if (!length || length >= 32768) return 1;
    auto name = std::wstring(prefix) + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64());
    const auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) {
        std::cerr << "CreateDesktop failed: " << GetLastError() << '\n';
        return 1;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = name.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    auto command = std::wstring(L"\"") + executable + L"\" --private-test";
    const auto job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    DWORD code = 1;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, nullptr, &startup, &child)) {
        std::cerr << "Private scenario setup failed: " << GetLastError() << '\n';
    } else {
        if (!AssignProcessToJobObject(job, child.hProcess)) {
            std::cerr << "Cannot contain private scenario: " << GetLastError() << '\n';
            // This suspended child has not executed a single test instruction.
            TerminateProcess(child.hProcess, 1);
        } else if (ResumeThread(child.hThread) == DWORD(-1) ||
                   WaitForSingleObject(child.hProcess, 19000) != WAIT_OBJECT_0 ||
                   !GetExitCodeProcess(child.hProcess, &code)) {
            std::cerr << "Private scenario failed to complete within 19 seconds\n";
            code = 1;
        }
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    if (job) CloseHandle(job);
    if (!CloseDesktop(desktop)) {
        std::cerr << "CloseDesktop failed: " << GetLastError() << '\n';
        return 1;
    }
    return static_cast<int>(code);
}

} // namespace lume::test
