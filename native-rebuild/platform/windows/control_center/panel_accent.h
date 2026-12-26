#pragma once
// Ported from Smooth 54532c464760170e32c128003fa35e560bff170e
// (License: GPL-3.0-only, Date: 2026-12-27).
// Sources: crates/shell/src/jobs.rs (wallpaper) and
//          crates/platform/src/wallpaper.rs.

#include <cstdint>

namespace lume::platform::windows::control_center {

// Reads the current desktop wallpaper path via SPI_GETDESKWALLPAPER, validates
// that it is a regular local file on a fixed drive (rejecting network paths,
// cloud placeholders, and reparse points), decodes and center-crop scales it to
// 320x180 RGBA via WIC, and extracts an accent color via hd_panel_accent.
// Results are cached in memory by (path, mtime, size).
// Must be called on a background MTA worker thread. Returns 0x7aa2f7 on failure.
std::uint32_t ReadPanelAccent();

}  // namespace lume::platform::windows::control_center
