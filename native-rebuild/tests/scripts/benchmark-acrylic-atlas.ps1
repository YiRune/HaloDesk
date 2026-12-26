#requires -Version 7.2
<#
.SYNOPSIS
  Standalone offscreen benchmark comparing real acrylic_background.cpp from a baseline
  Git ref (default 3c9f940) against the current working tree, without cmake or HaloDesk.
.EXAMPLE
  pwsh -NoProfile -File .\native-rebuild\tests\scripts\benchmark-acrylic-atlas.ps1
#>
[CmdletBinding()]
param(
    [string]$BaseRef = '3c9f940',
    [ValidateRange(1, 1000)][int]$BuildRuns = 30,
    [ValidateRange(1, 10000)][int]$RenderRuns = 200,
    [switch]$KeepTemp
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$relPath = 'native-rebuild/platform/windows/material/acrylic_background.cpp'
$includeRoot = Join-Path $repoRoot 'native-rebuild'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { throw "vswhere.exe not found: $vswhere" }
$vsPath = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1).Trim()
if (-not $vsPath) { throw 'Visual Studio C++ x64 Build Tools not found.' }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) { throw "vcvars64.bat not found: $vcvars" }

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$work = Join-Path $tempRoot "halodesk-acrylic-bench-$([guid]::NewGuid())"
$null = New-Item -ItemType Directory -Path $work -Force

$baseSource = (git -C $repoRoot show "${BaseRef}:$relPath") -join "`r`n"
$candSource = Get-Content -LiteralPath (Join-Path $repoRoot $relPath) -Raw

$baseCpp = Join-Path $work 'base.cpp'
$candCpp = Join-Path $work 'cand.cpp'
$baseOut = Join-Path $work 'base_out'
$candOut = Join-Path $work 'cand_out'
$null = New-Item -ItemType Directory -Path $baseOut,$candOut -Force

# Inject only the probe into temporary copies to exercise the real internal functions.
function Inject-Probe([string]$src, [bool]$isCand) {
    $marker = "void SetAcrylicSettings("
    $idx = $src.IndexOf($marker)
    if ($idx -lt 0) { throw "Marker not found in acrylic_background.cpp" }
    # Move closing "}  // namespace" after probe by removing it before SetAcrylicSettings
    $close = $src.LastIndexOf("}  // namespace", $idx)
    if ($close -lt 0) { throw "Anonymous namespace close not found" }
    $prefix = $src.Substring(0, $close)
    $suffix = $src.Substring($close + "}  // namespace".Length)
    $define = if ($isCand) { "#define BENCH_CANDIDATE 1`r`n" } else { "" }
    $runner = @"
$define
namespace bench_impl {
static std::vector<std::uint32_t> MakeWallpaper(int w, int h, bool stressChecker) {
    std::vector<std::uint32_t> px(static_cast<std::size_t>(w) * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int r = 0, g = 0, b = 0;
            if (stressChecker) {
                const bool high = ((x / 8) + (y / 8)) % 2 == 0;
                const bool fine = ((x / 2) % 2) == 0 && y > h / 2;
                r = high ? 235 : 20;
                g = high ? (fine ? 80 : 210) : (fine ? 220 : 35);
                b = high ? 45 : 230;
                if (std::abs(x - w / 2) < 2) { r = 255; g = 255; b = 255; }
            } else {
                const double u = static_cast<double>(x) / std::max(1, w - 1);
                const double v = static_cast<double>(y) / std::max(1, h - 1);
                r = static_cast<int>(28 + 150 * u + 40 * std::sin(v * 3.14159));
                g = static_cast<int>(45 + 110 * (1.0 - v) + 30 * u);
                b = static_cast<int>(90 + 135 * v);
                if (x >= w / 8 && x < w * 3 / 8 && y >= h / 6 && y < h * 5 / 6) {
                    r = 240; g = 242; b = 246;
                    if (x >= w / 8 + 12 && x < w * 3 / 8 - 12 && y % 12 < 2 && y > h / 4) {
                        r = 35; g = 42; b = 55;
                    }
                }
                if (x >= w * 5 / 8 && x < w * 7 / 8 && y >= h / 4 && y < h * 3 / 4) {
                    r = 24; g = 34; b = 52;
                }
                const double dx = u - 0.52, dy = v - 0.38;
                const double d = std::sqrt(dx * dx + dy * dy);
                if (d < 0.16) {
                    const double t = 1.0 - d / 0.16;
                    r = std::min(255, r + static_cast<int>(180 * t * t));
                    g = std::min(255, g + static_cast<int>(120 * t * t));
                    b = std::min(255, b + static_cast<int>(40 * t * t));
                }
                if (y < h / 5 && ((x + y) % 10) < 2) {
                    r = 250; g = 180; b = 60;
                }
            }
            px[static_cast<std::size_t>(y) * w + x] =
                0xff000000u | (static_cast<std::uint32_t>(std::clamp(r, 0, 255)) << 16) |
                (static_cast<std::uint32_t>(std::clamp(g, 0, 255)) << 8) |
                static_cast<std::uint32_t>(std::clamp(b, 0, 255));
        }
    }
    return px;
}
static double Median(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    if (v.empty()) return 0.0;
    const std::size_t n = v.size();
    return (n % 2 == 1) ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) * 0.5;
}
static void WriteRaw(const std::string& path, const WidgetBitmap& bmp) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(&bmp.width), sizeof(bmp.width));
    out.write(reinterpret_cast<const char*>(&bmp.height), sizeof(bmp.height));
    out.write(reinterpret_cast<const char*>(bmp.pixels.data()),
              static_cast<std::streamsize>(bmp.pixels.size() * sizeof(std::uint32_t)));
}
}
static int RunBench(const std::string& outDir, int buildRuns, int renderRuns) {
    const struct { const char* name; int w; int h; bool checker; } atlases[] = {
        {"16x9_512x288", 512, 288, false},
        {"16x10_512x320", 512, 320, false},
        {"square_512x512", 512, 512, false},
        {"checker_512x288", 512, 288, true},
    };
    const struct { const char* name; unsigned blur; unsigned opacity; unsigned grain; RECT box; float radius; } cases[] = {
        {"blur0_op0",    0,  0,  0, {64, 36, 448, 252}, 0.f},
        {"blur20_op0",  20,  0,  0, {64, 36, 448, 252}, 0.f},
        {"blur40_op0",  40,  0,  0, {64, 36, 448, 252}, 0.f},
        {"blur60_op0",  60,  0,  0, {64, 36, 448, 252}, 0.f},
        {"blur60_def",  60, 66, 12, {64, 36, 448, 252}, 16.f},
        {"blur80_op0",  80,  0,  0, {64, 36, 448, 252}, 0.f},
        {"blur100_op0",100,  0,  0, {64, 36, 448, 252}, 0.f},
        {"strip_b60",   60, 40,  6, { 0,192, 512, 288}, 18.f},
    };
    std::ofstream json(outDir + "/metrics.json", std::ios::trunc);
    json << std::fixed << std::setprecision(4);
    json << "{\n  \"atlases\": [\n";
    for (std::size_t ai = 0; ai < std::size(atlases); ++ai) {
        const auto& a = atlases[ai];
        const auto src = bench_impl::MakeWallpaper(a.w, a.h, a.checker);
        for (int i = 0; i < 3; ++i) {
            WallpaperAtlas warm;
            warm.width = a.w; warm.height = a.h; warm.area = {0, 0, a.w, a.h};
#ifdef BENCH_CANDIDATE
            warm.pixels.front() = std::make_shared<WallpaperAtlas::Level>(src);
            BuildBlurLevels(warm, BlurLevelMask(60));
#else
            warm.pixels.front() = src;
            BuildBlurLevels(warm);
#endif
        }
        std::vector<double> buildMs;
        std::shared_ptr<WallpaperAtlas> atlas;
        for (int i = 0; i < buildRuns; ++i) {
            auto candidate = std::make_shared<WallpaperAtlas>();
            candidate->width = a.w; candidate->height = a.h; candidate->area = {0, 0, a.w, a.h};
#ifdef BENCH_CANDIDATE
            candidate->pixels.front() = std::make_shared<WallpaperAtlas::Level>(src);
            const auto t0 = std::chrono::steady_clock::now();
            BuildBlurLevels(*candidate, BlurLevelMask(60));
            const auto t1 = std::chrono::steady_clock::now();
#else
            candidate->pixels.front() = src;
            const auto t0 = std::chrono::steady_clock::now();
            BuildBlurLevels(*candidate);
            const auto t1 = std::chrono::steady_clock::now();
#endif
            buildMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            atlas = std::move(candidate);
        }
        std::size_t logical = 0, cap = 0, l0 = 0, lBlur = 0;
#ifdef BENCH_CANDIDATE
        std::vector<const void*> counted;
        for (unsigned i = 0; i < BlurLevels; ++i) {
            if (!atlas->pixels[i]) continue;
            const void* ptr = atlas->pixels[i].get();
            if (std::find(counted.begin(), counted.end(), ptr) != counted.end()) continue;
            counted.push_back(ptr);
            const auto sz = atlas->pixels[i]->size() * sizeof(std::uint32_t);
            logical += sz;
            cap += atlas->pixels[i]->capacity() * sizeof(std::uint32_t);
            if (i == 0) l0 = sz; else lBlur += sz;
        }
        const std::size_t peakTemp = static_cast<std::size_t>(atlas->width) * atlas->height * sizeof(std::uint32_t);
        // Also measure blur=50 (3 levels: 0,2,3) and all 6 levels before running DrawPane cases.
        auto blur50Atlas = std::make_shared<WallpaperAtlas>();
        blur50Atlas->width = a.w; blur50Atlas->height = a.h; blur50Atlas->area = {0, 0, a.w, a.h};
        blur50Atlas->pixels.front() = atlas->pixels.front();
        BuildBlurLevels(*blur50Atlas, BlurLevelMask(50));
        auto fullAtlas = std::make_shared<WallpaperAtlas>(*atlas);
        BuildBlurLevels(*fullAtlas, kAllBlurLevelsMask);
        // Verify trim drops unused blur levels without copying pixels.
        auto trimmed = TrimAtlasLevels(*fullAtlas, BlurLevelMask(60));
        if (trimmed->ReadyMask() != BlurLevelMask(60) || trimmed->pixels[3].get() != fullAtlas->pixels[3].get()) {
            return 9;
        }
        // Give each frame only the levels it requests.
        atlas = std::move(fullAtlas);
#else
        for (unsigned i = 0; i < BlurLevels; ++i) {
            const auto sz = atlas->pixels[i].size() * sizeof(std::uint32_t);
            logical += sz;
            cap += atlas->pixels[i].capacity() * sizeof(std::uint32_t);
            if (i == 0) l0 = sz; else lBlur += sz;
        }
        const std::size_t peakTemp = static_cast<std::size_t>(atlas->width) * atlas->height * sizeof(std::uint32_t);
#endif
        json << "    {\"name\":\"" << a.name << "\",\"w\":" << a.w << ",\"h\":" << a.h
             << ",\"logicalBytes\":" << logical
             << ",\"capacityBytes\":" << cap
             << ",\"level0Bytes\":" << l0
             << ",\"blurLevelsBytes\":" << lBlur
             << ",\"peakTempBytes\":" << peakTemp
             << ",\"buildMedianMs\":" << bench_impl::Median(buildMs)
             << "}" << (ai + 1 < std::size(atlases) ? "," : "") << "\n";
        if (ai == 0 || ai == 3) {
            PaintInputs inputs;
            inputs.displayCount = 1;
            inputs.displays[0] = {atlas->area, atlas};
            for (const auto& c : cases) {
                if (ai == 3 && c.blur != 20 && c.blur != 60 && c.blur != 100) continue;
#ifdef BENCH_CANDIDATE
                inputs.displays[0] = {atlas->area, TrimAtlasLevels(*atlas, BlurLevelMask(c.blur))};
#endif
                const AcrylicSettings settings{0x203942, c.opacity, c.blur, c.grain};
                const double w = static_cast<double>(c.box.right - c.box.left);
                const double h = static_cast<double>(c.box.bottom - c.box.top);
                const FrameKey key{static_cast<double>(c.box.left), static_cast<double>(c.box.top),
                    w, h, c.radius, 0.f, 96u, 1024u, settings, 0};
                volatile std::uint32_t sink = 0;
                for (int i = 0; i < 5; ++i) { auto f = DrawPane(key, inputs); sink ^= f.pixels[0]; }
                std::vector<double> renderMs;
                WidgetBitmap last;
                for (int i = 0; i < renderRuns; ++i) {
                    const auto t0 = std::chrono::steady_clock::now();
                    last = DrawPane(key, inputs);
                    const auto t1 = std::chrono::steady_clock::now();
                    sink ^= last.pixels[i % last.pixels.size()];
                    renderMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
                }
                (void)sink;
                const std::string tag = std::string(a.name) + "__" + c.name;
                bench_impl::WriteRaw(outDir + "/" + tag + ".raw", last);
                std::ofstream cfile(outDir + "/" + tag + ".ms", std::ios::trunc);
                cfile << std::fixed << std::setprecision(4) << bench_impl::Median(renderMs);
            }
        }
    }
    json << "  ]\n}\n";
    return 0;
}
}  // namespace
"@
    $headers = "#include <chrono>`r`n#include <fstream>`r`n#include <iomanip>`r`n#include <cstdlib>`r`n"
    $tail = @"
namespace wallpaper {
StaticImageLoad LoadStaticImage(const std::wstring&, const StaticImageSource*, int, int, bool,
    const std::atomic<bool>*, StaticImage&, std::string&) {
    return StaticImageLoad::Unsupported;
}
}
bool WidgetCanvas::ImageFrame(std::shared_ptr<const WidgetBitmap>, WidgetRect, float, bool) { return false; }
void WidgetCanvas::AnnularSector(float, float, float, float, float, float, std::uint32_t, float) {}
void WidgetCanvas::Rounded(WidgetRect, float, std::uint32_t, float) {}
}  // namespace lume::platform::windows
int main(int argc, char** argv) {
    if (argc < 4) return 2;
    return lume::platform::windows::RunBench(argv[1], std::atoi(argv[2]), std::atoi(argv[3]));
}
"@
    # Strip the original final "}" of namespace lume::platform::windows cleanly.
    $trimmedSuffix = $suffix.TrimEnd()
    if ($trimmedSuffix.EndsWith('}')) { $trimmedSuffix = $trimmedSuffix.Substring(0, $trimmedSuffix.Length - 1) }
    return $headers + $prefix + $runner + $trimmedSuffix + "`r`n" + $tail
}

Set-Content -LiteralPath $baseCpp -Value (Inject-Probe $baseSource $false) -Encoding utf8
Set-Content -LiteralPath $candCpp -Value (Inject-Probe $candSource $true) -Encoding utf8

Write-Host "Compiling real acrylic_background.cpp ($BaseRef vs working tree) with cl /O2 ..."

$baseExe = Join-Path $work 'base.exe'
$candExe = Join-Path $work 'cand.exe'
$bat = Join-Path $work 'build.bat'
@"
@echo off
call "$vcvars" >nul || exit /b 1
cl /nologo /O2 /std:c++20 /EHsc /utf-8 /DNOMINMAX /I"$includeRoot" "$baseCpp" /Fe:"$baseExe" /Fo:"$work\base.obj" ole32.lib user32.lib || exit /b 2
cl /nologo /O2 /std:c++20 /EHsc /utf-8 /DNOMINMAX /I"$includeRoot" "$candCpp" /Fe:"$candExe" /Fo:"$work\cand.obj" ole32.lib user32.lib || exit /b 3
"@ | Set-Content -LiteralPath $bat -Encoding ascii

& cmd.exe /c "`"$bat`""
if ($LASTEXITCODE -ne 0) { throw "cl.exe compile failed with exit code $LASTEXITCODE (work=$work)" }

Write-Host "Running baseline ($BaseRef)..."
& $baseExe $baseOut $BuildRuns $RenderRuns
if ($LASTEXITCODE -ne 0) { throw "base.exe failed: $LASTEXITCODE" }
Write-Host "Running candidate (working tree)..."
& $candExe $candOut $BuildRuns $RenderRuns
if ($LASTEXITCODE -ne 0) { throw "cand.exe failed: $LASTEXITCODE" }

$baseJson = Get-Content -LiteralPath (Join-Path $baseOut 'metrics.json') -Raw | ConvertFrom-Json
$candJson = Get-Content -LiteralPath (Join-Path $candOut 'metrics.json') -Raw | ConvertFrom-Json

Write-Host ""
Write-Host "=== Atlas Memory & Build Time ($BaseRef vs working tree) ==="
$atlasRows = for ($i = 0; $i -lt $baseJson.atlases.Count; $i++) {
    $b = $baseJson.atlases[$i]; $c = $candJson.atlases[$i]
    $savedKb = [Math]::Round(($b.logicalBytes - $c.logicalBytes) / 1KB, 1)
    $savedPct = [Math]::Round(100.0 * ($b.logicalBytes - $c.logicalBytes) / $b.logicalBytes, 1)
    $bTempKb = [Math]::Round($b.peakTempBytes / 1KB, 1)
    $cTempKb = [Math]::Round($c.peakTempBytes / 1KB, 1)
    [pscustomobject]@{
        Atlas     = $b.name
        Base_MB   = [Math]::Round($b.logicalBytes / 1MB, 2)
        Cand_MB   = [Math]::Round($c.logicalBytes / 1MB, 2)
        Saved     = "-$savedKb KB (-$savedPct%)"
        Temp_KB   = "$bTempKb -> $cTempKb"
        Build_ms  = "$([Math]::Round($b.buildMedianMs, 3)) -> $([Math]::Round($c.buildMedianMs, 3))"
    }
}
$atlasRows | Format-Table -AutoSize

# Raw frame comparison helper
function Compare-Raw([string]$baseFile, [string]$candFile) {
    $bb = [IO.File]::ReadAllBytes($baseFile)
    $cb = [IO.File]::ReadAllBytes($candFile)
    $bw = [BitConverter]::ToUInt32($bb, 0); $bh = [BitConverter]::ToUInt32($bb, 4)
    $cw = [BitConverter]::ToUInt32($cb, 0); $ch = [BitConverter]::ToUInt32($cb, 4)
    if ($bw -ne $cw -or $bh -ne $ch) { throw "Size mismatch: ${bw}x${bh} vs ${cw}x${ch}" }
    $n = [int64]$bw * [int64]$bh
    [double]$sumAbs = 0; [double]$sumSq = 0; [int]$maxDiff = 0
    [int64]$gt2 = 0; [int64]$gt5 = 0; [int64]$gt10 = 0
    for ([int]$i = 8; $i -lt $bb.Length; $i += 4) {
        [int]$pxMax = 0
        for ([int]$chIdx = 0; $chIdx -lt 3; $chIdx++) {
            $d = [Math]::Abs([int]$bb[$i + $chIdx] - [int]$cb[$i + $chIdx])
            $sumAbs += $d
            $sumSq += $d * $d
            if ($d -gt $pxMax) { $pxMax = $d }
        }
        if ($pxMax -gt $maxDiff) { $maxDiff = $pxMax }
        if ($pxMax -gt 2) { $gt2++ }
        if ($pxMax -gt 5) { $gt5++ }
        if ($pxMax -gt 10) { $gt10++ }
    }
    $mae = $sumAbs / ($n * 3.0)
    $rmse = [Math]::Sqrt($sumSq / ($n * 3.0))
    $psnr = if ($rmse -eq 0) { [double]::PositiveInfinity } else { 20.0 * [Math]::Log10(255.0 / $rmse) }
    [pscustomobject]@{
        MaxDiff = $maxDiff
        MAE     = [Math]::Round($mae, 3)
        RMSE    = [Math]::Round($rmse, 3)
        PSNR_dB = if ([double]::IsInfinity($psnr)) { 'inf' } else { [Math]::Round($psnr, 2) }
        PctGt2  = [Math]::Round(100.0 * $gt2 / $n, 2)
        PctGt5  = [Math]::Round(100.0 * $gt5 / $n, 2)
        PctGt10 = [Math]::Round(100.0 * $gt10 / $n, 2)
    }
}

Write-Host "=== Single-Frame DrawPane Latency & Pixel Error (RGB channels) ==="
$renderRows = foreach ($file in (Get-ChildItem -LiteralPath $baseOut -Filter '*.raw' | Sort-Object Name)) {
    $tag = [IO.Path]::GetFileNameWithoutExtension($file.Name)
    $bMs = [double](Get-Content -LiteralPath (Join-Path $baseOut "$tag.ms") -Raw)
    $cMs = [double](Get-Content -LiteralPath (Join-Path $candOut "$tag.ms") -Raw)
    $ratio = if ($bMs -gt 0) { [Math]::Round($cMs / $bMs, 2) } else { 0 }
    $err = Compare-Raw $file.FullName (Join-Path $candOut $file.Name)
    [pscustomobject]@{
        Case    = $tag
        Base_ms = [Math]::Round($bMs, 3)
        Cand_ms = [Math]::Round($cMs, 3)
        Ratio   = "${ratio}x"
        MaxDiff = $err.MaxDiff
        MAE     = $err.MAE
        RMSE    = $err.RMSE
        PSNR_dB = $err.PSNR_dB
        Gt2Pct  = "$($err.PctGt2)%"
        Gt5Pct  = "$($err.PctGt5)%"
        Gt10Pct = "$($err.PctGt10)%"
    }
}
$renderRows | Format-Table -AutoSize

if (-not $KeepTemp) {
    $absolute = (Resolve-Path -LiteralPath $work).Path
    if ([IO.Path]::GetRelativePath($tempRoot, $absolute) -notmatch '^halodesk-acrylic-bench-[0-9a-f-]{36}$') { throw 'Unexpected temporary path' }
    Remove-Item -LiteralPath $absolute -Recurse -Force -ErrorAction SilentlyContinue
} else {
    Write-Host "Kept temp dir: $work"
}
