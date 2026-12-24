#include "core/device_battery/device_battery_model.h"
#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <cwctype>
#include <set>
#include <utility>

namespace lume::device_battery {
namespace {
using Json = nlohmann::json;

constexpr std::uint64_t kConnectDebounceMs = 15000;
// Passive-push mice (e.g. Nordic nRF54L) and RF keyboards can miss a single
// 4-5s poll window or get polled early between periodic broadcasts while the
// user is actively using them. Require sustained silence (>= 2 consecutive
// misses and >= 3 minutes since the last fresh reading) before marking a
// grace-held device as asleep so active mice do not falsely dim.
constexpr std::uint64_t kGraceSleepDelayMs = 180000ULL;
constexpr unsigned kGraceSleepMinMisses = 2u;
constexpr std::size_t kMaxPreferencesBytes = 64 * 1024;
constexpr std::size_t kMaxStoredDevices = 128;

std::wstring NormalizeNameForMatch(std::wstring_view input) {
    std::wstring out;
    out.reserve(input.size());
    for (const wchar_t ch : input) {
        if (std::iswalnum(static_cast<wint_t>(ch))) {
            out.push_back(static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch))));
        }
    }
    // Strip common Windows Bluetooth transport suffixes.
    for (const std::wstring_view suffix : {L"handsfreeag", L"handsfree", L"stereo", L"leaudio", L"ble", L"le"}) {
        if (out.size() > suffix.size() + 2 && out.compare(out.size() - suffix.size(), suffix.size(), suffix) == 0) {
            out.erase(out.size() - suffix.size());
        }
    }
    return out;
}

bool HasNumericPercent(const RawDeviceReading& r) {
    return r.percent >= 0 && r.percent <= 100;
}

bool HasVisibleReading(const RawDeviceReading& r) {
    return HasNumericPercent(r) || !r.levelText.empty() || r.charging || r.full;
}

int NormalizePollInterval(int seconds) {
    if (seconds <= 30) return 30;
    if (seconds <= 60) return 60;
    if (seconds <= 120) return 120;
    return 300;
}

}  // namespace

std::string_view DeviceKindId(DeviceKind kind) noexcept {
    switch (kind) {
        case DeviceKind::Laptop: return "laptop";
        case DeviceKind::Mouse: return "mouse";
        case DeviceKind::Headset: return "headset";
        case DeviceKind::Keyboard: return "keyboard";
        case DeviceKind::Gamepad: return "gamepad";
        case DeviceKind::Phone: return "phone";
        case DeviceKind::Microphone: return "microphone";
        case DeviceKind::Speaker: return "speaker";
        case DeviceKind::Other: return "other";
    }
    return "other";
}

std::string WideToUtf8(std::wstring_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::uint32_t cp = static_cast<std::uint16_t>(text[i]);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < text.size()) {
            const std::uint32_t low = static_cast<std::uint16_t>(text[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                ++i;
            }
        }
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

std::wstring Utf8ToWide(std::string_view text) {
    std::wstring out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        std::uint32_t cp = 0xFFFDu;
        if (c < 0x80u) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < text.size()) {
            const unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
            if ((c1 & 0xC0u) == 0x80u) {
                cp = ((c & 0x1Fu) << 6) | (c1 & 0x3Fu);
                i += 2;
            } else {
                i += 1;
            }
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < text.size()) {
            const unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(text[i + 2]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
                cp = ((c & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
                i += 3;
            } else {
                i += 1;
            }
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < text.size()) {
            const unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(text[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(text[i + 3]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
                cp = ((c & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
                i += 4;
            } else {
                i += 1;
            }
        } else {
            i += 1;
        }
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<wchar_t>(cp));
        } else if (cp <= 0x10FFFFu) {
            cp -= 0x10000u;
            out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
        }
    }
    return out;
}

std::string SanitizeAlias(std::string_view raw) {
    std::wstring wide = Utf8ToWide(raw);
    // Strip control characters and trim whitespace.
    std::wstring cleaned;
    cleaned.reserve(wide.size());
    for (const wchar_t ch : wide) {
        if (ch < 0x20 || ch == 0x7F) continue;
        cleaned.push_back(ch);
    }
    const auto first = cleaned.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return {};
    const auto last = cleaned.find_last_not_of(L" \t");
    cleaned = cleaned.substr(first, last - first + 1);
    if (cleaned.size() > kMaxAliasCodePoints) cleaned.resize(kMaxAliasCodePoints);
    return WideToUtf8(cleaned);
}

bool operator==(const Preferences& a, const Preferences& b) {
    return a.style == b.style && a.pollIntervalSeconds == b.pollIntervalSeconds &&
           a.includeSystemBattery == b.includeSystemBattery && a.showSleeping == b.showSleeping &&
           a.showDisconnected == b.showDisconnected && a.brandColors == b.brandColors &&
           a.autoDetectUnknown == b.autoDetectUnknown &&
           a.pauseOnFullscreen == b.pauseOnFullscreen && a.pauseOnMaximized == b.pauseOnMaximized &&
           a.aliases == b.aliases && a.hiddenKeys == b.hiddenKeys;
}

Preferences LoadPreferences(settings::IFileStore& files, const std::string& path) {
    Preferences prefs;
    if (path.empty()) return prefs;
    std::string raw;
    if (!files.ReadBounded(path, kMaxPreferencesBytes, raw)) return prefs;
    const auto json = Json::parse(raw, nullptr, false);
    if (!json.is_object()) return prefs;
    if (auto it = json.find("style"); it != json.end() && it->is_number_integer()) {
        const int s = it->get<int>();
        if (s >= 1 && s <= kWidgetStyles) prefs.style = s;
    }
    if (auto it = json.find("pollIntervalSeconds"); it != json.end() && it->is_number_integer()) {
        prefs.pollIntervalSeconds = NormalizePollInterval(it->get<int>());
    }
    const auto readBool = [&](const char* key, bool& out) {
        if (auto it = json.find(key); it != json.end() && it->is_boolean()) out = it->get<bool>();
    };
    readBool("includeSystemBattery", prefs.includeSystemBattery);
    readBool("showSleeping", prefs.showSleeping);
    readBool("showDisconnected", prefs.showDisconnected);
    readBool("brandColors", prefs.brandColors);
    readBool("autoDetectUnknown", prefs.autoDetectUnknown);
    readBool("pauseOnFullscreen", prefs.pauseOnFullscreen);
    readBool("pauseOnMaximized", prefs.pauseOnMaximized);
    if (auto it = json.find("aliases"); it != json.end() && it->is_object()) {
        for (const auto& entry : it->items()) {
            if (prefs.aliases.size() >= kMaxStoredDevices) break;
            if (entry.key().empty() || entry.key().size() > 256 || !entry.value().is_string()) continue;
            const auto clean = SanitizeAlias(entry.value().get<std::string>());
            if (!clean.empty()) prefs.aliases[entry.key()] = clean;
        }
    }
    if (auto it = json.find("hiddenKeys"); it != json.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (prefs.hiddenKeys.size() >= kMaxStoredDevices) break;
            if (!entry.is_string()) continue;
            const auto key = entry.get<std::string>();
            if (!key.empty() && key.size() <= 256) prefs.hiddenKeys.insert(key);
        }
    }
    return prefs;
}

bool SavePreferences(settings::IFileStore& files, const std::string& path, const Preferences& prefs) {
    if (path.empty()) return true;
    Json aliases = Json::object();
    for (const auto& [k, v] : prefs.aliases) {
        if (!k.empty() && !v.empty()) aliases[k] = v;
    }
    Json hidden = Json::array();
    for (const auto& k : prefs.hiddenKeys) {
        if (!k.empty()) hidden.push_back(k);
    }
    const Json doc{
        {"version", 1},
        {"style", std::clamp(prefs.style, 1, kWidgetStyles)},
        {"pollIntervalSeconds", NormalizePollInterval(prefs.pollIntervalSeconds)},
        {"includeSystemBattery", prefs.includeSystemBattery},
        {"showSleeping", prefs.showSleeping},
        {"showDisconnected", prefs.showDisconnected},
        {"brandColors", prefs.brandColors},
        {"autoDetectUnknown", prefs.autoDetectUnknown},
        {"pauseOnFullscreen", prefs.pauseOnFullscreen},
        {"pauseOnMaximized", prefs.pauseOnMaximized},
        {"aliases", std::move(aliases)},
        {"hiddenKeys", std::move(hidden)},
    };
    const std::string payload = doc.dump();
    if (payload.size() > kMaxPreferencesBytes) return false;
    const std::string pending = path + ".tmp";
    if (files.Write(pending, payload) && files.Rename(pending, path)) return true;
    files.Remove(pending);
    return false;
}

PollUpdate DeviceBatteryTracker::Ingest(const std::vector<RawDeviceReading>& raw,
                                        const Preferences& prefs,
                                        const AlertOptions& alerts,
                                        std::uint64_t nowMs) {
    PollUpdate update;
    std::set<std::wstring> presentKeys;
    std::vector<RawDeviceReading> merged;
    merged.reserve(raw.size() + 4);

    for (const auto& item : raw) {
        if (item.key.empty() || !presentKeys.insert(item.key).second) continue;
        RawDeviceReading cur = item;
        auto& mem = memory_[cur.key];
        const bool wasConnected = mem.currentlyConnected;
        const int prevAlertPercent = mem.lastAlertPercent;
        const bool freshNumeric = cur.connected && !cur.asleep && HasNumericPercent(cur);
        const bool freshVisible = cur.connected && !cur.asleep && HasVisibleReading(cur);

        if (freshNumeric) {
            mem.lastPercent = cur.percent;
            mem.lastFreshTick = nowMs;
            mem.consecutiveMisses = 0;
        } else if (cur.connected && cur.charging && !HasNumericPercent(cur)) {
            // Many 2.4 GHz keyboards/mice hide intermediate percentages while charging
            // (only reporting 100% / full when done). Leave percent unknown rather than
            // injecting a stale pre-charge reading, and do not mark the device as asleep.
            mem.consecutiveMisses = 0;
        } else if (cur.connected && cur.asleep && !HasNumericPercent(cur) && mem.lastPercent >= 0) {
            cur.percent = mem.lastPercent;
        } else if (cur.connected && !cur.asleep && !HasNumericPercent(cur) && cur.levelText.empty() &&
                   mem.lastPercent >= 0 && cur.graceSec > 0 && mem.lastFreshTick > 0 &&
                   nowMs >= mem.lastFreshTick &&
                   (nowMs - mem.lastFreshTick) <= static_cast<std::uint64_t>(cur.graceSec) * 1000ULL) {
            ++mem.consecutiveMisses;
            cur.percent = mem.lastPercent;
            cur.asleep = mem.consecutiveMisses >= kGraceSleepMinMisses &&
                         (nowMs - mem.lastFreshTick) >= kGraceSleepDelayMs;
        } else if (freshVisible) {
            mem.consecutiveMisses = 0;
        }

        mem.lastRaw = cur;
        mem.lastSeenTick = nowMs;
        mem.currentlyConnected = cur.connected;

        const std::string keyUtf8 = WideToUtf8(cur.key);
        const bool isHidden = prefs.hiddenKeys.count(keyUtf8) != 0;
        const auto aliasIt = prefs.aliases.find(keyUtf8);
        const std::wstring displayName =
            aliasIt != prefs.aliases.end() && !aliasIt->second.empty() ? Utf8ToWide(aliasIt->second) : cur.name;

        const bool alertEligible = !cur.isSystemBattery && !cur.unsupported && !isHidden;

        // 1. Connect popup: never on initial baseline poll; only on transitions after baseline.
        if (!baselineDone_) {
            mem.connectPopupPending = false;
        } else if (alertEligible && alerts.connectEnabled) {
            if (!wasConnected && cur.connected) {
                mem.connectPopupPending = true;
            } else if (!cur.connected) {
                mem.connectPopupPending = false;
            }
            if (mem.connectPopupPending && freshVisible) {
                const bool debounced = mem.lastConnectEventTick == 0 ||
                                       (nowMs >= mem.lastConnectEventTick &&
                                        nowMs - mem.lastConnectEventTick >= kConnectDebounceMs);
                mem.connectPopupPending = false;
                if (debounced) {
                    mem.lastConnectEventTick = nowMs;
                    update.events.push_back(BatteryEvent{
                        AlertKind::Connected, cur.key, displayName, cur.kind,
                        cur.percent, cur.charging, cur.detail, cur.via, cur.brandColor,
                    });
                }
            }
        } else {
            mem.connectPopupPending = false;
        }

        // 2. Low-battery & full-charge alerts: fresh numeric readings on wireless devices only.
        if (alertEligible && freshNumeric) {
            const int threshold = std::clamp(alerts.lowThreshold, 5, 40);
            if (!alerts.lowEnabled) {
                mem.lowWarned = mem.criticalWarned = mem.emergencyWarned = false;
            } else if (cur.charging || cur.percent > threshold + 10) {
                mem.lowWarned = mem.criticalWarned = mem.emergencyWarned = false;
            } else {
                std::optional<AlertKind> lowKind;
                if (alerts.tieredAlerts && cur.percent <= 5 && !mem.emergencyWarned) {
                    mem.emergencyWarned = mem.criticalWarned = mem.lowWarned = true;
                    lowKind = AlertKind::Emergency;
                } else if (alerts.tieredAlerts && threshold > 10 && cur.percent <= 10 && !mem.criticalWarned) {
                    mem.criticalWarned = mem.lowWarned = true;
                    lowKind = AlertKind::Critical;
                } else if (cur.percent <= threshold && !mem.lowWarned) {
                    mem.lowWarned = true;
                    lowKind = AlertKind::Low;
                }
                if (lowKind) {
                    update.events.push_back(BatteryEvent{
                        *lowKind, cur.key, displayName, cur.kind,
                        cur.percent, cur.charging, cur.detail, cur.via, cur.brandColor,
                    });
                }
            }

            if (!cur.charging && !cur.full) {
                mem.fullWarned = false;
                mem.sawChargingNotFull = false;
            } else {
                const bool reachedFull = cur.full || cur.percent >= 100;
                if (!reachedFull) {
                    mem.sawChargingNotFull = true;
                } else if (alerts.fullEnabled && !mem.fullWarned &&
                           (mem.sawChargingNotFull || (prevAlertPercent >= 0 && prevAlertPercent < 100))) {
                    mem.fullWarned = true;
                    mem.sawChargingNotFull = false;
                    update.events.push_back(BatteryEvent{
                        AlertKind::FullCharged, cur.key, displayName, cur.kind,
                        cur.percent, true, cur.detail, cur.via, cur.brandColor,
                    });
                } else {
                    mem.fullWarned = true;
                    mem.sawChargingNotFull = false;
                }
            }

            mem.lastAlertPercent = cur.percent;
        } else if (alertEligible && cur.connected && !cur.asleep) {
            // Handle devices whose firmware hides intermediate percent while charging (percent == -1)
            // and only reports charging=true until full/100%.
            if (!cur.charging && !cur.full) {
                mem.fullWarned = false;
                mem.sawChargingNotFull = false;
            } else if (cur.full) {
                if (alerts.fullEnabled && !mem.fullWarned &&
                    (mem.sawChargingNotFull || (prevAlertPercent >= 0 && prevAlertPercent < 100))) {
                    mem.fullWarned = true;
                    mem.sawChargingNotFull = false;
                    update.events.push_back(BatteryEvent{
                        AlertKind::FullCharged, cur.key, displayName, cur.kind,
                        cur.percent >= 0 ? cur.percent : 100, true, cur.detail, cur.via, cur.brandColor,
                    });
                } else {
                    mem.fullWarned = true;
                    mem.sawChargingNotFull = false;
                }
            } else if (cur.charging) {
                mem.lowWarned = mem.criticalWarned = mem.emergencyWarned = false;
                mem.sawChargingNotFull = true;
            }
        }

        merged.push_back(std::move(cur));
    }

    // Handle devices absent from this poll: honor graceSec briefly, then mark disconnected.
    for (auto& [key, mem] : memory_) {
        if (presentKeys.count(key) != 0) continue;
        if (!mem.lastRaw.isSystemBattery && mem.lastRaw.graceSec > 0 && mem.lastPercent >= 0 &&
            mem.lastSeenTick > 0 && nowMs >= mem.lastSeenTick &&
            (nowMs - mem.lastSeenTick) <= static_cast<std::uint64_t>(mem.lastRaw.graceSec) * 1000ULL) {
            ++mem.consecutiveMisses;
            RawDeviceReading held = mem.lastRaw;
            held.percent = mem.lastPercent;
            held.asleep = mem.consecutiveMisses >= kGraceSleepMinMisses &&
                          mem.lastFreshTick > 0 && nowMs >= mem.lastFreshTick &&
                          (nowMs - mem.lastFreshTick) >= kGraceSleepDelayMs;
            held.connected = true;
            merged.push_back(std::move(held));
        } else {
            mem.currentlyConnected = false;
            mem.connectPopupPending = false;
            mem.consecutiveMisses = 0;
        }
    }

    baselineDone_ = true;
    lastMerged_ = std::move(merged);
    lastUpdatedTick_ = nowMs;
    ++revision_;

    update.snapshot = BuildSnapshot(prefs, nowMs, false);
    return update;
}

Snapshot DeviceBatteryTracker::ReapplyPreferences(const Preferences& prefs, bool polling) const {
    return BuildSnapshot(prefs, lastUpdatedTick_, polling);
}

Snapshot DeviceBatteryTracker::BuildSnapshot(const Preferences& prefs,
                                             std::uint64_t updatedTick,
                                             bool polling) const {
    Snapshot snap;
    snap.updatedTick = updatedTick;
    snap.revision = revision_;
    snap.polling = polling;
    snap.initialPollDone = baselineDone_;

    for (const auto& raw : lastMerged_) {
        if (raw.unsupported) continue;
        // Skip entries that have never produced any battery info unless explicitly disconnected.
        if (raw.connected && !HasVisibleReading(raw)) continue;

        DeviceReading reading;
        reading.key = raw.key;
        reading.keyUtf8 = WideToUtf8(raw.key);
        reading.originalName = raw.name;
        const auto aliasIt = prefs.aliases.find(reading.keyUtf8);
        reading.displayName =
            aliasIt != prefs.aliases.end() && !aliasIt->second.empty() ? Utf8ToWide(aliasIt->second) : raw.name;
        reading.via = raw.via;
        reading.kind = raw.kind;
        reading.percent = raw.percent;
        reading.detail = raw.detail;
        reading.levelText = raw.levelText;
        reading.charging = raw.charging;
        reading.full = raw.full;
        reading.asleep = raw.asleep;
        reading.connected = raw.connected;
        reading.millivolts = raw.millivolts;
        reading.isSystemBattery = raw.isSystemBattery;
        reading.hidden = prefs.hiddenKeys.count(reading.keyUtf8) != 0;
        reading.unsupported = raw.unsupported;
        reading.brandColor = raw.brandColor;
        reading.subBatteries = raw.subBatteries;
        if (const auto memIt = memory_.find(raw.key); memIt != memory_.end()) {
            reading.lastFreshTick = memIt->second.lastFreshTick;
        }

        snap.allDiscovered.push_back(reading);

        if (reading.hidden) continue;
        if (reading.isSystemBattery && !prefs.includeSystemBattery) continue;
        if (!reading.connected && !prefs.showDisconnected) continue;
        if (reading.connected && reading.asleep && !prefs.showSleeping) continue;
        snap.devices.push_back(std::move(reading));
    }

    const auto sortReadings = [](std::vector<DeviceReading>& list) {
        const auto rank = [](const DeviceReading& d) {
            if (d.isSystemBattery) return 0;
            if (d.connected && !d.asleep) return 1;
            if (d.connected && d.asleep) return 2;
            return 3;
        };
        std::stable_sort(list.begin(), list.end(), [&](const DeviceReading& a, const DeviceReading& b) {
            const int ra = rank(a), rb = rank(b);
            if (ra != rb) return ra < rb;
            return a.displayName < b.displayName;
        });
    };
    sortReadings(snap.devices);
    sortReadings(snap.allDiscovered);
    return snap;
}

std::optional<DeviceReading> MatchBluetoothReading(const Snapshot& snapshot, std::wstring_view bluetoothName) {
    if (bluetoothName.empty()) return std::nullopt;
    const std::wstring target = NormalizeNameForMatch(bluetoothName);
    if (target.empty()) return std::nullopt;

    const auto eligible = [](const DeviceReading& d) {
        return !d.isSystemBattery && d.connected && (d.percent >= 0 || !d.levelText.empty() || d.charging || d.full);
    };

    // Pass 1: exact normalized match against original or aliased name.
    for (const auto& d : snapshot.allDiscovered) {
        if (!eligible(d)) continue;
        if (NormalizeNameForMatch(d.originalName) == target || NormalizeNameForMatch(d.displayName) == target) {
            return d;
        }
    }
    // Pass 2: substring containment (handles vendor suffixes like "AirPods Pro (Bluetooth)").
    for (const auto& d : snapshot.allDiscovered) {
        if (!eligible(d)) continue;
        const auto orig = NormalizeNameForMatch(d.originalName);
        if (orig.size() >= 4 && target.size() >= 4 &&
            (orig.find(target) != std::wstring::npos || target.find(orig) != std::wstring::npos)) {
            return d;
        }
    }
    return std::nullopt;
}

std::vector<DeviceReading> ExternalWirelessDevices(const Snapshot& snapshot) {
    std::vector<DeviceReading> out;
    out.reserve(snapshot.devices.size());
    for (const auto& d : snapshot.devices) {
        if (!d.isSystemBattery) out.push_back(d);
    }
    return out;
}

}  // namespace lume::device_battery
