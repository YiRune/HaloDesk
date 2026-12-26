#requires -Version 7.2
# Run from the configured Release worktree. Use -Clean after header changes.
# -Suite Verify only checks the current UI payload and Rust tests.
[CmdletBinding()]
param(
    [ValidateSet('All','Quick','Dock','Tray','Verify')][string]$Suite = 'All',
    [switch]$Clean,
    [ValidateRange(1,64)][int]$Jobs = 10
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$source = Split-Path $PSScriptRoot -Parent
$artifacts = Join-Path (Split-Path $source -Parent) 'build-artifacts'
$build = Join-Path $artifacts 'native-rebuild/release'
$logs = Join-Path $artifacts "smooth-tests/$(Get-Date -Format yyyyMMdd-HHmmss)-$PID"
$null = New-Item -ItemType Directory -Path $logs -Force
Write-Host "Logs $logs"
if ($Suite -eq 'Verify' -and $Clean) { throw 'Verify does not build. Choose another suite with -Clean.' }
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $locator = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vs = & $locator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$vs) { throw 'VS x64 tools required' }
    & "$vs/Common7/Tools/Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation *> "$logs/vs.log"
}
function Invoke-SmoothCheck([string]$Name, [string]$Program, [string[]]$Arguments) {
    $log = Join-Path $logs "$Name.log"
    & $Program @Arguments *> $log
    if ($LASTEXITCODE) {
        Get-Content $log -Tail 16
        throw "$Name failed. See $log"
    }
    Write-Host "PASS $Name"
}
if ($Suite -ne 'Verify') {
    $flags = @('--build', $build, '-j', "$Jobs")
    if ($Clean) { $flags += '--clean-first' }
    chcp 65001 | Out-Null
    Invoke-SmoothCheck build cmake $flags
}
$manifest = Get-Content -LiteralPath "$build/generated/ui_integrity_manifest.h" -Raw
$assets = [regex]::Matches($manifest, '\{L"([^"]+)", (\d+)ULL, "([0-9a-f]{64})"\}')
$names = @($assets | ForEach-Object { $_.Groups[1].Value })
if (!$assets.Count -or (Compare-Object $names @(Get-Content "$build/ui/payload-manifest.txt"))) {
    throw 'UI inventory mismatch'
}
foreach ($m in $assets) {
    $path = Join-Path "$build/ui" $m.Groups[1].Value
    if ((Get-FileHash -LiteralPath $path).Hash -ne $m.Groups[3].Value) { throw "UI hash mismatch $path" }
}
Write-Host "PASS UI resources $($assets.Count)"
$rust = Join-Path $artifacts 'dependencies/rust-1.90.0/bin'
$env:CARGO_HOME = "$artifacts/dependencies/cargo-home"
$env:RUSTC = "$rust/rustc.exe"
$env:RUSTFLAGS = '-Ctarget-feature=+crt-static'
Invoke-SmoothCheck rust "$rust/cargo.exe" @('test','--release','--offline','--locked',
    '--manifest-path', "$source/platform/windows/control_center/rust/Cargo.toml",
    '--target-dir', "$artifacts/smooth-tests/cargo", '--target', 'x86_64-pc-windows-msvc')
Get-Content "$logs/rust.log" | Select-String '^test result:' | ForEach-Object Line
if ($Suite -ne 'Verify') {
    Invoke-SmoothCheck memory ctest @('--test-dir', $build, '--output-on-failure','-j','1',
        '-R','^lume-(acrylic-background|resource-snapshot|widget-canvas)-test$','--no-tests=error')
    if ($Suite -in 'Dock','All') {
        Invoke-SmoothCheck shader ctest @('--test-dir', $build, '--output-on-failure','-j','1',
            '-R','^lume-material-shader-test$','--no-tests=error')
    }
    Invoke-SmoothCheck $Suite pwsh @('-NoProfile','-File',"$PSScriptRoot/test-quiet.ps1",'-Suite',$Suite)
    Get-Content "$logs/$Suite.log" | Select-String '测试记录|tests passed|^ℹ (pass|skipped)' | ForEach-Object Line
}
