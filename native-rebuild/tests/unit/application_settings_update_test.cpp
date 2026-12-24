#include "core/application_settings/application_settings.h"
#include <cstdlib>
#include <iostream>
#include <string>
using namespace lume::application_settings;
namespace {
void Check(bool ok, const char* reason) {
    if (!ok) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
}
int main() {
    Check(std::string(CurrentVersion) == "2.0.0", "workspace identifies the 2.0.0 release");
    Check(CompareVersions("2.0.1", CurrentVersion) == 1, "2.0.1 supersedes 2.0.0");
    Check(CompareVersions("1.0.3.2", "1.0.2.1") == 1, "release is newer than the accepted baseline");
    Check(CompareVersions("1.0.3.2", "1.0.3") == 1, "fourth version segment identifies the patch release");
    Check(CompareVersions("1.0.2.2", "1.0.2.1") == 1, "compare the fourth version segment");
    Check(CompareVersions("1.0.2", "1.0.2.1") == -1, "missing fourth segment is zero");
    Check(CompareVersions("1.0", "1.0.0.0") == 0, "zero padding is numerically equivalent");
    Check(CompareVersions("1.10.0", "1.9.99") == 1, "numeric not lexical version comparison");
    for (const auto* bad : {"", "1", "1.", "1..2", "1.2.3.4.5", "1.2-beta", "-1.2", " 1.2", "1.2e2", "999999999999999999999.0"})
        Check(!CompareVersions(bad, CurrentVersion), "reject malformed or overflowing versions");

    // GitHub Releases API format (current & newer with native sha256 digest)
    const std::string ghCurrent = R"({"tag_name":"v2.0.0","assets":[]})";
    Check(EvaluateManifest(ghCurrent, "2.0.0").update.status == "current", "GitHub release matching current version is current");
    const std::string ghNew = R"({"tag_name":"v2.0.1","assets":[{"name":"HaloDesk-Setup-2.0.1.exe","size":30000000,"digest":"sha256:)" +
        std::string(64, 'b') + R"(","browser_download_url":"https://github.com/YiRune/HaloDesk/releases/download/v2.0.1/HaloDesk-Setup-2.0.1.exe"}]})";
    const auto ghRelease = EvaluateManifest(ghNew, "2.0.0");
    Check(ghRelease.update.status == "available" && ghRelease.update.version == "2.0.1" &&
          ghRelease.error.empty() && ghRelease.installer.size == 30000000 &&
          ghRelease.installer.sha256 == std::string(64, 'b'),
          "GitHub release with native digest produces a verified update descriptor");

    // Static manifest format
    Check(EvaluateManifest(R"({"version":"2.0.0"})").update.status == "current", "current native version does not require an installer");
    Check(EvaluateManifest(R"({"version":"2.2.0","downloadUrl":"https://github.com/YiRune/HaloDesk/releases/download/v2.2.0/HaloDesk-Setup-2.2.0.exe"})").update.status == "incompatible",
          "static manifest without explicit native identity is blocked");
    const std::string valid = R"({"version":"1.0.4","runtime":"native-win32","channel":"standalone","downloadUrl":"https://github.com/YiRune/HaloDesk/releases/download/v1.0.4/HaloDesk-Setup-1.0.4.exe","sha256":")" +
        std::string(64, 'a') + R"(","size":1024})";
    const auto release = EvaluateManifest(valid, "1.0.3");
    Check(release.update.status == "available" && release.update.version == "1.0.4" && release.error.empty() && release.installer.size == 1024,
          "valid static metadata exposes a verified download descriptor");

    // Strict official URL policy
    Check(IsOfficialUpdateUrl("https://github.com/YiRune/HaloDesk/releases/download/v1.0.4/HaloDesk-Setup-1.0.4.exe"), "allow repo release asset");
    Check(IsOfficialUpdateUrl("https://objects.githubusercontent.com/github-production-release-asset-2e65be/123/HaloDesk.exe"), "allow GitHub CDN redirect");
    for (const auto* bad : {"https://github.com/OtherUser/OtherRepo/releases/download/v1.0.4/x.exe",
                            "https://github.com.evil.test/YiRune/HaloDesk/releases/download/v1.0.4/x.exe",
                            "http://github.com/YiRune/HaloDesk/releases/download/v1.0.4/x.exe",
                            "https://user@github.com/YiRune/HaloDesk/releases/download/v1.0.4/x.exe",
                            "https://github.com/YiRune/HaloDesk/releases/download/v1.0.4/x.exe#fragment"})
        Check(!IsOfficialUpdateUrl(bad), "strict official URL policy");

    const auto sizeField = valid.find("\"size\":1024");
    for (const auto* size : {"true", "1", "1073741825", "1.0", "\"1024\""}) {
        auto invalidSize = valid;
        invalidSize.replace(sizeField, std::string("\"size\":1024").size(), std::string("\"size\":") + size);
        Check(EvaluateManifest(invalidSize, "1.0.3").update.status == "error", "installer metadata has strictly bounded integer size");
    }
    Check(EvaluateManifest(std::string(262145, ' ')).update.status == "error", "bounded manifest");
    std::cout << "application settings update policy passed\n";
}
