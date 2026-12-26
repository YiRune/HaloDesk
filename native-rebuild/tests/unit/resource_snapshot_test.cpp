#include "apps/shell/resource_snapshot.h"

#include <iostream>
#include <string>
#include <vector>

namespace {
using lume::shell::resources::Aggregate;
using lume::shell::resources::ClassifyProcess;
using lume::shell::resources::Coverage;
using lume::shell::resources::ProcessSample;
using lume::shell::resources::ResourceRole;

bool passed = true;

void Check(bool condition, const char* message) {
    if (!condition) {
        passed = false;
        std::cerr << "FAIL: " << message << '\n';
    }
}

ProcessSample Process(unsigned long pid, unsigned long parentPid, const wchar_t* name,
                      const wchar_t* commandLine, unsigned long long workingSet) {
    ProcessSample sample;
    sample.pid = pid;
    sample.parentPid = parentPid;
    sample.name = name;
    sample.commandLine = commandLine;
    sample.workingSetBytes = workingSet;
    return sample;
}
}

int main() {
    Check(ClassifyProcess(L"HaloDesk.exe", L"") == ResourceRole::Shell,
          "HaloDesk shell role");
    Check(ClassifyProcess(L"LumeShell.exe", L"") == ResourceRole::Shell,
          "legacy LumeShell role");
    Check(ClassifyProcess(L"msedgewebview2.exe", L"--type=gpu-process") ==
              ResourceRole::WebViewGpu,
          "WebView2 GPU role");
    Check(ClassifyProcess(L"msedgewebview2.exe", L"--type=renderer") ==
              ResourceRole::WebViewRenderer,
          "WebView2 renderer role");
    Check(ClassifyProcess(L"LumeMusicHost.exe", L"") == ResourceRole::MusicHost,
          "music host role");
    Check(ClassifyProcess(L"mpv.exe", L"") == ResourceRole::Wallpaper,
          "wallpaper role");

    const std::vector<ProcessSample> samples{
        Process(100, 0, L"HaloDesk.exe", L"", 10),
        Process(101, 100, L"msedgewebview2.exe", L"--type=browser", 20),
        Process(102, 101, L"msedgewebview2.exe", L"--type=renderer", 30),
        Process(103, 101, L"msedgewebview2.exe", L"--type=gpu-process", 40),
        Process(104, 100, L"LumeMusicHost.exe", L"", 50),
        Process(105, 100, L"mpv.exe", L"", 60),
    };
    auto enriched = samples;
    enriched[0].privateWorkingSetBytes = 8;
    enriched[0].handleCount = 120;
    enriched[0].threadCount = 12;
    const auto enrichedSnap = Aggregate(enriched);
    Check(enrichedSnap.shell.processCount == 1 && enrichedSnap.shell.privateWorkingSetBytes == 8 &&
              enrichedSnap.shell.handleCount == 120 && enrichedSnap.shell.threadCount == 12,
          "shell aggregate includes private working set, handles and threads");
    const auto encoded = lume::shell::resources::EncodeResourceSnapshot(enrichedSnap);
    Check(encoded.find(L"\"privateWorkingSetBytes\":8") != std::wstring::npos &&
              encoded.find(L"\"handleCount\":120") != std::wstring::npos &&
              encoded.find(L"\"threadCount\":12") != std::wstring::npos,
          "encoded snapshot exposes privateWorkingSetBytes, handleCount and threadCount");
    const auto snapshot = Aggregate(samples);
    Check(snapshot.shell.processCount == 1 && snapshot.shell.workingSetBytes == 10,
          "HaloDesk shell group populated");
    Check(snapshot.nonWallpaper.workingSetBytes == 150,
          "non-wallpaper working set excludes mpv");
    Check(snapshot.wallpaper.workingSetBytes == 60,
          "wallpaper working set is separate");
    Check(snapshot.webview.processCount == 3, "all WebView2 helpers are grouped");
    Check(snapshot.music.processCount == 1, "music process is grouped");
    auto helpers=samples;
    helpers.push_back(Process(106,100,L"LumeIconHost.exe",L"",70));
    const auto withHelper=Aggregate(helpers);
    Check(withHelper.nonWallpaper.processCount==6&&withHelper.nonWallpaper.workingSetBytes==220,
        "other owned helpers count exactly once in the non-wallpaper aggregate");

    auto missing = samples;
    missing[2].workingSetBytes.reset();
    const auto partial = Aggregate(missing);
    Check(partial.nonWallpaper.coverage == Coverage::Partial,
          "missing process counters are partial");
    Check(!partial.nonWallpaper.workingSetBytes.has_value(),
          "partial aggregate does not replace missing bytes with zero");

    return passed ? 0 : 1;
}
