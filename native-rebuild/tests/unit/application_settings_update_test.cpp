#include "core/application_settings/application_settings.h"
#include "core/ui/application_settings_page_protocol.h"
#include "platform/windows/user_data_files.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
using namespace lume::application_settings;
namespace {
void Check(bool ok, const char* reason) {
    if (!ok) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
}
int main(int argc, char** argv) {
    Check(std::string(CurrentVersion) == "2.5.1", "workspace identifies the 2.5.1 release");
    Check(CompareVersions(CurrentVersion, "2.1.1") == 1, "current release supersedes earlier versions");
    Check(CompareVersions("1.0.3.2", "1.0.2.1") == 1, "release is newer than the accepted baseline");
    Check(CompareVersions("1.0.3.2", "1.0.3") == 1, "fourth version segment identifies the patch release");
    Check(CompareVersions("1.0.2.2", "1.0.2.1") == 1, "compare the fourth version segment");
    Check(CompareVersions("1.0.2", "1.0.2.1") == -1, "missing fourth segment is zero");
    Check(CompareVersions("1.0", "1.0.0.0") == 0, "zero padding is numerically equivalent");
    Check(CompareVersions("1.10.0", "1.9.99") == 1, "numeric not lexical version comparison");
    for (const auto* bad : {"", "1", "1.", "1..2", "1.2.3.4.5", "1.2-beta", "-1.2", " 1.2", "1.2e2", "999999999999999999999.0"})
        Check(!CompareVersions(bad, CurrentVersion), "reject malformed or overflowing versions");

    // GitHub Releases API format (current & newer with native sha256 digest)
    const std::string ghCurrent = R"({"tag_name":"v2.5.1","assets":[]})";
    Check(EvaluateManifest(ghCurrent, "2.5.1").update.status == "current", "GitHub release matching current version is current");
    const std::string ghNew = R"({"tag_name":"v2.5.1","assets":[{"name":"HaloDesk-Setup-2.5.1.exe","size":30000000,"digest":"sha256:)" +
        std::string(64, 'b') + R"(","browser_download_url":"https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/HaloDesk-Setup-2.5.1.exe"}]})";
    const auto ghRelease = EvaluateManifest(ghNew, "2.1.1");
    Check(ghRelease.update.status == "available" && ghRelease.update.version == CurrentVersion &&
          ghRelease.error.empty() && ghRelease.installer.size == 30000000 &&
          ghRelease.installer.sha256 == std::string(64, 'b'),
          "GitHub release with native digest produces a verified update descriptor");

    // Static manifest format
    Check(EvaluateManifest(R"({"version":"2.5.1"})").update.status == "current", "current native version does not require an installer");
    Check(EvaluateManifest(R"({"version":"2.5.1","downloadUrl":"https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/HaloDesk-Setup-2.5.1.exe"})", "2.1.1").update.status == "incompatible",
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

    // Static updates.json manifest URL allowlist
    Check(std::string(ManifestUrl) == "https://github.com/YiRune/HaloDesk/releases/latest/download/updates.json",
          "primary manifest uses static release updates.json URL");
    Check(std::string(FallbackManifestUrl) == "https://api.github.com/repos/YiRune/HaloDesk/releases/latest",
          "fallback manifest uses GitHub Releases API URL");
    for (const auto* okUrl : {
             "https://github.com/YiRune/HaloDesk/releases/latest/download/updates.json",
             "https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/updates.json",
             "https://objects.githubusercontent.com/github-production-release-asset-2e65be/123/updates.json?sp=r",
             "https://release-assets.githubusercontent.com/github-production-release-asset-2e65be/123/updates.json",
             "https://github-releases.githubusercontent.com/12345/updates.json"})
        Check(IsOfficialManifestUrl(okUrl), "allow official manifest URLs and GitHub asset CDNs");
    for (const auto* badUrl : {
             "",
             "http://github.com/YiRune/HaloDesk/releases/latest/download/updates.json",
             "https://github.com/OtherUser/HaloDesk/releases/latest/download/updates.json",
             "https://github.com/YiRune/HaloDesk/releases/latest/download/HaloDesk-Setup-2.5.1.exe",
             "https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/HaloDesk-Setup-2.5.1.exe",
             "https://github.com/YiRune/HaloDesk/releases/download/../v2.5.1/updates.json",
             "https://github.com/YiRune/HaloDesk/releases/download/v2..5/updates.json",
             "https://objects.githubusercontent.com/a/../updates.json",
             "https://objects.githubusercontent.com/a/..",
             "https://github.com/YiRune/HaloDesk/releases/download//updates.json",
             "https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/sub/updates.json",
             "https://github.com/YiRune/HaloDesk/releases/latest/download/updates.json/",
             "https://user@github.com/YiRune/HaloDesk/releases/latest/download/updates.json",
             "https://github.com/YiRune/HaloDesk/releases/latest/download/updates.json#frag",
             "https://github.com.evil.test/YiRune/HaloDesk/releases/latest/download/updates.json",
             "https://api.github.com/repos/YiRune/HaloDesk/releases/latest",
             "https://github.com/YiRune/HaloDesk/releases/latest/download/updates.json\\x",
             "https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/updates.json?x=1"})
        Check(!IsOfficialManifestUrl(badUrl), "reject non-manifest or unsafe redirect URLs");

    // HTTP ETag sanitization
    Check(SanitizeHttpEtag("\"abc123\"") == "\"abc123\"", "accept standard ETag");
    Check(SanitizeHttpEtag("W/\"abc123\"") == "W/\"abc123\"", "accept weak ETag");
    Check(SanitizeHttpEtag("  \t\"etag-val\"\t ") == "\"etag-val\"", "trim leading and trailing spaces/tabs");
    Check(SanitizeHttpEtag(std::string(256, 'e')).size() == 256, "accept 256-byte ETag boundary");
    for (const auto* badEtag : {"", "   \t  ", "\"a\"\r\nX-Evil: 1", "\"a\nb\"", "\"a b\"", "\"é\""})
        Check(SanitizeHttpEtag(badEtag).empty(), "reject empty, whitespace, CRLF, space, or non-ASCII ETag");
    Check(SanitizeHttpEtag(std::string(257, 'e')).empty(), "reject ETag longer than 256 bytes");

    // Exact updates.json schema emitted by build-installer.ps1
    const std::string emittedSha = "c6199cb3173581d906c830f30a466a52982fd22eb56ad1174ae57f255c8717b0";
    const std::string emittedUrl = "https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/HaloDesk-Setup-2.5.1.exe";
    const std::string emittedJson =
        "{\n"
        "  \"version\": \"2.5.1\",\n"
        "  \"runtime\": \"native-win32\",\n"
        "  \"channel\": \"standalone\",\n"
        "  \"downloadUrl\": \"" + emittedUrl + "\",\n"
        "  \"sha256\": \"" + emittedSha + "\",\n"
        "  \"size\": 30456559\n"
        "}\n";
    const auto emittedAvail = EvaluateManifest(emittedJson, "2.5.0");
    Check(emittedAvail.update.status == "available" && emittedAvail.update.version == "2.5.1" &&
          emittedAvail.error.empty() && emittedAvail.installer.url == emittedUrl &&
          emittedAvail.installer.sha256 == emittedSha && emittedAvail.installer.size == 30456559,
          "updates.json emitted by build-installer.ps1 produces exact available descriptor");
    Check(EvaluateManifest(emittedJson, "2.5.1").update.status == "current",
          "updates.json matching current version returns current");

    const auto sizeField = valid.find("\"size\":1024");
    for (const auto* size : {"true", "1", "1073741825", "1.0", "\"1024\""}) {
        auto invalidSize = valid;
        invalidSize.replace(sizeField, std::string("\"size\":1024").size(), std::string("\"size\":") + size);
        Check(EvaluateManifest(invalidSize, "1.0.3").update.status == "error", "installer metadata has strictly bounded integer size");
    }
    Check(EvaluateManifest(std::string(262145, ' ')).update.status == "error", "bounded manifest");

    // Global hotkey validation, protocol parsing, and preferences round-trip
    for (const auto* ok : {"", "Alt+Space", "Ctrl+Shift+V", "Alt+A", "Win+F12", "Ctrl+Alt+1"})
        Check(IsValidHotkeyString(ok), "accept valid hotkey strings");
    for (const auto* bad : {"Space", "A", "Alt+", "+A", "Ctrl+A+B", "Alt+<script>", "A+Ctrl"})
        Check(!IsValidHotkeyString(bad), "reject invalid hotkey strings");
    Preferences prefs;
    prefs.launchpadHotkey = "Ctrl+Space";
    prefs.clipboardHotkey = "";
    prefs.screenshotHotkey = "Ctrl+Shift+A";
    const auto decoded = DecodePreferences(EncodePreferences(prefs));
    Check(decoded.error.empty() && decoded.preferences.launchpadHotkey == "Ctrl+Space" &&
          decoded.preferences.clipboardHotkey.empty() &&
          decoded.preferences.screenshotHotkey == "Ctrl+Shift+A",
          "custom and cleared global hotkeys round-trip through v6 preferences");
    const auto cmdHk = lume::ui::ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"launchpadHotkey","value":"Ctrl+Shift+A"})");
    Check(cmdHk && cmdHk->action == lume::ui::ApplicationSettingsAction::SetLaunchpadHotkey &&
          cmdHk->hotkey == "Ctrl+Shift+A", "parse hotkey command");
    Check(lume::ui::ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"exportConfigBackup"})").has_value(),
        "parse backup export command");
    Check(lume::ui::ParseApplicationSettingsPageJson(
        LR"({"version":1,"scope":"app-settings","action":"importConfigBackup"})").has_value(),
        "parse backup import command");
    for (const auto* retired : {
             LR"({"version":1,"scope":"app-settings","action":"triggerScreenshot"})",
             LR"({"version":1,"scope":"app-settings","action":"screenshotHotkey","value":"Alt+A"})",
             LR"({"version":1,"scope":"app-settings","action":"clipboardHotkey","value":"Ctrl+Shift+V"})"})
        Check(!lume::ui::ParseApplicationSettingsPageJson(retired), "reject retired desktop tool commands");

    // Portable config backup ZIP round-trip & DPAPI exclusion
    if (argc >= 2) {
        namespace fs = std::filesystem;
        using namespace lume::platform::windows::user_data;
        const auto root = fs::u8path(argv[1]) / ("config-backup-test-" + std::to_string(GetCurrentProcessId()) +
                                                 "-" + std::to_string(GetTickCount64()));
        const auto src = root / "src";
        const auto dst = root / "dst";
        const auto zip = root / "HaloDesk-Backup.zip";
        fs::create_directories(src / "todo-data" / "local");
        { std::ofstream out(src / "dock-preferences.json", std::ios::binary); out << R"({"enabled":true})"; }
        { std::ofstream out(src / "todo-data" / "local" / "todo-data.json", std::ios::binary); out << R"({"tasks":[]})"; }
        // Machine-bound DPAPI clipboard file MUST be excluded from portable backups.
        { std::ofstream out(src / "dynamic-island-preferences.json.tools", std::ios::binary); out << "SECRET_DPAPI"; }
        const auto exp = ExportConfigBackupZip(src, zip);
        Check(exp.ok && exp.fileCount == 2, "export packs owned portable files and excludes DPAPI clipboard");
        const auto imp = ImportConfigBackupZip(dst, zip);
        Check(imp.ok && imp.fileCount == 2 && fs::exists(dst / "dock-preferences.json") &&
              fs::exists(dst / "todo-data" / "local" / "todo-data.json") &&
              !fs::exists(dst / "dynamic-island-preferences.json.tools"),
              "import restores portable files cleanly without DPAPI files");
        // Tampering with ZIP payload triggers CRC rejection without mutating dst.
        std::string raw;
        { std::ifstream in(zip, std::ios::binary); raw.assign(std::istreambuf_iterator<char>(in), {}); }
        const auto pos = raw.find("true");
        Check(pos != std::string::npos, "find payload byte in stored zip");
        raw[pos] = 'X';
        const auto corruptZip = root / "corrupt.zip";
        { std::ofstream out(corruptZip, std::ios::binary); out.write(raw.data(), static_cast<std::streamsize>(raw.size())); }
        const auto bad = ImportConfigBackupZip(dst, corruptZip);
        Check(!bad.ok && bad.error == "backup-corrupt", "corrupt backup zip is rejected by CRC32 check");
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    std::cout << "application settings update policy passed\n";
}
