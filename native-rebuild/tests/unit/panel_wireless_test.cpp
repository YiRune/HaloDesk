#include "platform/windows/control_center/panel_wireless.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace lume::platform::windows::control_center;

constexpr unsigned kBssInfra = 1;
constexpr unsigned kBssAdhoc = 2;
constexpr unsigned kAuthOpen = 1;
constexpr unsigned kAuthRsnaPsk = 7;
constexpr unsigned kAuthWpa3Sae = 9;
constexpr unsigned kCipherNone = 0;
constexpr unsigned kCipherTkip = 2;
constexpr unsigned kCipherCcmp = 4;

void Check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

GUID MakeGuid(unsigned long id) {
    return {id, 0x1111, 0x2222, {0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA}};
}

WifiNetwork MakeRow(unsigned long adapter,
                    std::wstring ssid,
                    std::string ssidBytes,
                    std::wstring profile,
                    int signal,
                    bool secure,
                    bool known,
                    bool connected,
                    unsigned bssType = kBssInfra,
                    unsigned auth = kAuthRsnaPsk,
                    unsigned cipher = kCipherCcmp) {
    WifiNetwork row;
    row.adapter = MakeGuid(adapter);
    row.adapterName = adapter == 1 ? L"Adapter A" : L"Adapter B";
    row.ssid = std::move(ssid);
    row.ssidBytes = std::move(ssidBytes);
    row.profile = std::move(profile);
    row.signal = signal;
    row.secure = secure;
    row.known = known;
    row.connected = connected;
    row.bssType = bssType;
    row.authentication = auth;
    row.cipher = cipher;
    return row;
}

void TestConnectedDuplicateCollapsedRegardlessOfOrder() {
    // Windows emits a profileless raw beacon row alongside the HAS_PROFILE row.
    const auto rawFirst = NormalizeWifiNetworks({
        MakeRow(1, L"Studio", "Studio", L"", 92, true, false, false),
        MakeRow(1, L"Studio", "Studio", L"Studio", 78, true, true, true),
    });
    Check(rawFirst.size() == 1, "raw-first connected duplicate not collapsed");
    Check(rawFirst[0].connected && rawFirst[0].known && rawFirst[0].profile == L"Studio",
          "saved profile and connected state lost (raw first)");
    Check(rawFirst[0].signal == 92, "max signal not preserved (raw first)");
    Check(rawFirst[0].displayName == L"Studio", "unique row must not get qualifier suffix");

    const auto profileFirst = NormalizeWifiNetworks({
        MakeRow(1, L"Studio", "Studio", L"Studio", 78, true, true, true),
        MakeRow(1, L"Studio", "Studio", L"", 92, true, false, false),
    });
    Check(profileFirst.size() == 1, "profile-first connected duplicate not collapsed");
    Check(profileFirst[0].connected && profileFirst[0].known && profileFirst[0].profile == L"Studio",
          "saved profile and connected state lost (profile first)");
    Check(profileFirst[0].signal == 92, "max signal not preserved (profile first)");
    Check(profileFirst[0].displayName == L"Studio", "unique row displayName mismatch");

    // Both rows flagged connected on one adapter: keep the saved profile.
    const auto bothConnected = NormalizeWifiNetworks({
        MakeRow(1, L"Studio", "Studio", L"", 85, true, false, true),
        MakeRow(1, L"Studio", "Studio", L"Studio", 70, true, true, true),
    });
    Check(bothConnected.size() == 1, "dual-connected duplicate not collapsed");
    Check(bothConnected[0].connected && bothConnected[0].known && bothConnected[0].profile == L"Studio",
          "dual-connected merge dropped saved profile");
    Check(bothConnected[0].displayName == L"Studio", "dual-connected displayName mismatch");

    // Connected profileless ordinary row plus idle profileless duplicate -> 1 row.
    const auto connectedProfileless = NormalizeWifiNetworks({
        MakeRow(1, L"OpenNet", "OpenNet", L"", 60, false, false, false, kBssInfra, kAuthOpen, kCipherNone),
        MakeRow(1, L"OpenNet", "OpenNet", L"", 82, false, false, true, kBssInfra, kAuthOpen, kCipherNone),
    });
    Check(connectedProfileless.size() == 1, "connected profileless duplicate not collapsed");
    Check(connectedProfileless[0].connected && !connectedProfileless[0].known &&
          connectedProfileless[0].signal == 82 && connectedProfileless[0].displayName == L"OpenNet",
          "connected profileless state lost");

    // Saved-profile connected flag quirk (known=false with non-empty profile) + raw duplicate -> 1 row.
    const auto profileKnownQuirk = NormalizeWifiNetworks({
        MakeRow(1, L"Lab", "Lab", L"Lab", 70, true, false, true),
        MakeRow(1, L"Lab", "Lab", L"", 88, true, false, false),
    });
    Check(profileKnownQuirk.size() == 1, "profile-name connected row plus raw row not collapsed");
    Check(profileKnownQuirk[0].connected && profileKnownQuirk[0].profile == L"Lab" &&
          profileKnownQuirk[0].signal == 88 && profileKnownQuirk[0].displayName == L"Lab",
          "profile-name connected row lost state");
}

void TestProfileCaseAndEmptyProfilelessRows() {
    // Windows profile names are case-insensitive.
    const auto cased = NormalizeWifiNetworks({
        MakeRow(1, L"Home", "Home", L"HomeProfile", 60, true, true, true),
        MakeRow(1, L"Home", "Home", L"homeprofile", 81, true, true, false),
    });
    Check(cased.size() == 1, "case-only profile duplicate not collapsed");
    Check(cased[0].connected && cased[0].signal == 81 && !cased[0].profile.empty(),
          "case-insensitive profile merge lost state");

    // Empty SSID bytes are ignored.
    const auto emptySsid = NormalizeWifiNetworks({
        MakeRow(1, L"", "", L"", 50, false, false, false, kBssInfra, kAuthOpen, kCipherNone),
    });
    Check(emptySsid.empty(), "empty ssidBytes row was not dropped");

    // Duplicate unknown rows still collapse to strongest signal.
    const auto unknownDup = NormalizeWifiNetworks({
        MakeRow(1, L"Guest", "Guest", L"", 40, true, false, false),
        MakeRow(1, L"Guest", "Guest", L"", 68, true, false, false),
    });
    Check(unknownDup.size() == 1 && unknownDup[0].signal == 68 && !unknownDup[0].known,
          "unknown duplicate did not collapse cleanly");
}

void TestDistinctProfilesAndTempConnectionKeptSeparate() {
    // Two distinct saved profiles plus one raw beacon -> 2 rows, raw folded into connected profile.
    const auto multiProfile = NormalizeWifiNetworks({
        MakeRow(1, L"Corp", "Corp", L"Corp-Backup", 75, true, true, false),
        MakeRow(1, L"Corp", "Corp", L"", 90, true, false, false),
        MakeRow(1, L"Corp", "Corp", L"Corp-Main", 65, true, true, true),
    });
    Check(multiProfile.size() == 2, "distinct saved profiles must remain separate");
    Check(multiProfile[0].profile == L"Corp-Main" && multiProfile[0].connected && multiProfile[0].signal == 90,
          "raw beacon should fold into the connected saved profile");
    Check(multiProfile[1].profile == L"Corp-Backup" && !multiProfile[1].connected && multiProfile[1].signal == 75,
          "secondary saved profile altered");
    Check(multiProfile[0].displayName != multiProfile[1].displayName &&
          multiProfile[0].displayName.find(L"Corp-Main") != std::wstring::npos &&
          multiProfile[1].displayName.find(L"Corp-Backup") != std::wstring::npos &&
          multiProfile[0].ssid == L"Corp" && multiProfile[1].ssid == L"Corp",
          "distinct profiles should be distinguished by displayName without mutating ssid");

    // Temporary-profile active connection must not be absorbed into a disconnected saved profile.
    const auto tempActive = NormalizeWifiNetworks({
        MakeRow(1, L"Hotel", "Hotel", L"HotelSaved", 72, true, true, false),
        MakeRow(1, L"Hotel", "Hotel", L"", 70, true, false, true),
    });
    Check(tempActive.size() == 2, "temporary connection must stay distinct from disconnected saved profile");
    Check(tempActive[0].connected && tempActive[0].profile.empty() && !tempActive[0].known,
          "temporary connection must remain first and profileless for disconnect");
    Check(!tempActive[1].connected && tempActive[1].profile == L"HotelSaved" && tempActive[1].known,
          "saved profile must not steal temporary connected state");
    Check(tempActive[0].displayName.find(L"临时连接") != std::wstring::npos &&
          tempActive[1].displayName.find(L"HotelSaved") != std::wstring::npos,
          "temporary vs saved profile displayName mismatch");
}

void TestRawSsidSecurityBssAndAdapterBoundaries() {
    // Same display text ("0xFF") but different raw SSID bytes must not merge.
    const auto rawBytesDiff = NormalizeWifiNetworks({
        MakeRow(1, L"0xFF", std::string("\xFF", 1), L"RawFF", 80, true, true, true),
        MakeRow(1, L"0xFF", "0xFF", L"", 70, true, false, false),
    });
    Check(rawBytesDiff.size() == 2, "same display text with different raw ssidBytes must not merge");
    Check(rawBytesDiff[0].displayName != rawBytesDiff[1].displayName &&
          rawBytesDiff[0].ssid == L"0xFF" && rawBytesDiff[1].ssid == L"0xFF",
          "raw ssid collision must produce distinct displayName while preserving ssid");

    // Open network with same SSID must never inherit a saved secured profile.
    const auto openVsSecure = NormalizeWifiNetworks({
        MakeRow(1, L"Cafe", "Cafe", L"CafeSaved", 80, true, true, true, kBssInfra, kAuthRsnaPsk, kCipherCcmp),
        MakeRow(1, L"Cafe", "Cafe", L"", 85, false, false, false, kBssInfra, kAuthOpen, kCipherNone),
    });
    Check(openVsSecure.size() == 2, "open network must not merge with secured profile");
    Check(WifiNeedsPassword(openVsSecure[1]) == false, "open network should not require password");
    Check(openVsSecure[0].displayName.find(L"WPA2") != std::wstring::npos &&
          openVsSecure[1].displayName.find(L"开放") != std::wstring::npos,
          "open vs secured displayName mismatch");

    // Distinct auth/cipher suites (WPA2 vs WPA3, CCMP vs TKIP) remain separate.
    const auto securityDiff = NormalizeWifiNetworks({
        MakeRow(1, L"Mesh", "Mesh", L"Mesh2", 80, true, true, true, kBssInfra, kAuthRsnaPsk, kCipherCcmp),
        MakeRow(1, L"Mesh", "Mesh", L"", 82, true, false, false, kBssInfra, kAuthWpa3Sae, kCipherCcmp),
        MakeRow(1, L"Mesh", "Mesh", L"", 70, true, false, false, kBssInfra, kAuthRsnaPsk, kCipherTkip),
    });
    Check(securityDiff.size() == 3, "different auth or cipher suites must remain separate");
    Check(securityDiff[0].displayName != securityDiff[1].displayName &&
          securityDiff[0].displayName != securityDiff[2].displayName &&
          securityDiff[1].displayName != securityDiff[2].displayName,
          "distinct security suites must have distinct displayNames");

    // Infrastructure vs ad-hoc BSS types remain separate.
    const auto bssDiff = NormalizeWifiNetworks({
        MakeRow(1, L"Direct", "Direct", L"DirectInfra", 70, true, true, true, kBssInfra, kAuthRsnaPsk, kCipherCcmp),
        MakeRow(1, L"Direct", "Direct", L"", 90, true, false, false, kBssAdhoc, kAuthRsnaPsk, kCipherCcmp),
    });
    Check(bssDiff.size() == 2, "different BSS types must remain separate");
    Check(bssDiff[0].displayName.find(L"基础架构") != std::wstring::npos &&
          bssDiff[1].displayName.find(L"Ad-hoc") != std::wstring::npos,
          "BSS type displayName mismatch");

    // Two adapters seeing the same network remain separate for routing/disconnect.
    const auto adapterDiff = NormalizeWifiNetworks({
        MakeRow(1, L"Office", "Office", L"Office", 70, true, true, true),
        MakeRow(2, L"Office", "Office", L"", 95, true, false, false),
    });
    Check(adapterDiff.size() == 2, "different adapters must remain separate");
    Check(IsEqualGUID(adapterDiff[0].adapter, MakeGuid(1)) && adapterDiff[0].connected && adapterDiff[0].adapterName == L"Adapter A",
          "adapter A routing lost");
    Check(IsEqualGUID(adapterDiff[1].adapter, MakeGuid(2)) && !adapterDiff[1].connected && adapterDiff[1].adapterName == L"Adapter B",
          "adapter B routing lost");
    Check(adapterDiff[0].displayName.find(L"Adapter A") != std::wstring::npos &&
          adapterDiff[1].displayName.find(L"Adapter B") != std::wstring::npos,
          "multi-adapter displayName should include adapter names");

    // Same empty adapterName fallback uses ordinal suffixes so labels stay unique.
    auto emptyA = MakeRow(1, L"Dup", "Dup", L"", 70, true, false, false);
    auto emptyB = MakeRow(2, L"Dup", "Dup", L"", 60, true, false, false);
    emptyA.adapterName.clear();
    emptyB.adapterName.clear();
    const auto unnamedAdapters = NormalizeWifiNetworks({emptyA, emptyB});
    Check(unnamedAdapters.size() == 2 &&
          unnamedAdapters[0].displayName != unnamedAdapters[1].displayName &&
          unnamedAdapters[1].displayName.find(L"(2)") != std::wstring::npos,
          "ordinal fallback missing for colliding empty adapter names");

    // Re-normalizing preserves displayName without stacking suffixes.
    const auto idempotent = NormalizeWifiNetworks(securityDiff);
    Check(idempotent.size() == securityDiff.size() &&
          idempotent[0].displayName == securityDiff[0].displayName &&
          idempotent[1].displayName == securityDiff[1].displayName,
          "NormalizeWifiNetworks must be idempotent for displayName");
}

void TestSortingAndSignalClamping() {
    const auto sorted = NormalizeWifiNetworks({
        MakeRow(1, L"WeakOpen", "WeakOpen", L"", -5, false, false, false, kBssInfra, kAuthOpen, kCipherNone),
        MakeRow(1, L"StrongOpen", "StrongOpen", L"", 150, false, false, false, kBssInfra, kAuthOpen, kCipherNone),
        MakeRow(1, L"KnownNet", "KnownNet", L"KnownNet", 40, true, true, false),
        MakeRow(1, L"ActiveNet", "ActiveNet", L"ActiveNet", 10, true, true, true),
    });
    Check(sorted.size() == 4, "expected 4 distinct sorted rows");
    Check(sorted[0].ssid == L"ActiveNet" && sorted[1].ssid == L"KnownNet" &&
          sorted[2].ssid == L"StrongOpen" && sorted[2].signal == 100 &&
          sorted[3].ssid == L"WeakOpen" && sorted[3].signal == 0,
          "sorting or signal clamping incorrect");
}

}  // namespace

int main() {
    try {
        TestConnectedDuplicateCollapsedRegardlessOfOrder();
        TestProfileCaseAndEmptyProfilelessRows();
        TestDistinctProfilesAndTempConnectionKeptSeparate();
        TestRawSsidSecurityBssAndAdapterBoundaries();
        TestSortingAndSignalClamping();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
