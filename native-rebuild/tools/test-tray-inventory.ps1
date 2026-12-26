#Requires -Version 7.2
# This focused check never starts a proxy on the active desktop. The optional
# live scan reads the Explorer tree and tests simulated omissions in memory.
[CmdletBinding()]
param([switch]$Build, [switch]$InspectExplorer)
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$source = Join-Path $root 'native-rebuild'
$out = Join-Path $root 'build-artifacts/native-rebuild/release'
$binary = Join-Path $out 'lume-dock-tray_host-test.exe'
if ($Build) {
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        $locator = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio/Installer/vswhere.exe'
        $vs = & $locator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if (!$vs) { throw 'Missing MSVC x64 build tools' }
        & "$vs/Common7/Tools/Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
    }
    chcp 65001 | Out-Null
    if (!(Test-Path -LiteralPath "$out/CMakeCache.txt")) {
        cmake -S $source -B $out --preset windows-release
        if ($LASTEXITCODE) { throw 'CMake configuration failed' }
    }
    cmake --build $out --target LumeShell lume-dock-tray_host-test -j 8
    if ($LASTEXITCODE) { throw 'Build failed' }
}
if (!(Test-Path -LiteralPath $binary)) { throw 'Run with -Build to create the isolated tray test' }
& $binary
if ($LASTEXITCODE) { throw 'Isolated tray test failed' }
if ($InspectExplorer) {
    & $binary --inspect-explorer
    if ($LASTEXITCODE) { throw 'No readable Explorer inventory or the reconciliation check failed' }
}
