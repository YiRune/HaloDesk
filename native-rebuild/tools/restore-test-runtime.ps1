#Requires -Version 7.0

# Versioned local runtime. Only test-version.ps1 should call this helper with a verified archive.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Source, [switch]$Apply)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$src = (Resolve-Path -LiteralPath $Source).Path
if (!(Get-Command Assert-Snapshot -ErrorAction SilentlyContinue) -or $src -ne (Join-Path $store "$Version\payload")) {
    throw 'Use test-version.ps1 -Action restore -Version <id>'
}
if ($Apply) { $null = Assert-Snapshot (Split-Path $src -Parent) $Version }
if ($Apply -and !([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run restore -Apply in an elevated PowerShell 7 prompt'
}
$dst = 'D:\Program Files\HaloDesk'
$task = 'HaloDesk Startup (DARLINGYI)'
$main = Join-Path $dst 'HaloDesk.exe'
if ((Get-Item -LiteralPath $dst).LinkType -or (Resolve-Path -LiteralPath $dst).Path -ne $dst) {throw "Unexpected installation directory"}
if (@((Get-ScheduledTask -TaskName $task).Actions | Where-Object {$_.Execute -eq $main -and $_.Arguments -eq '--tray-only'}).Count -ne 1) { throw 'Unexpected startup task' }
function Get-ProductHash([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash
}
function Test-InstalledFilePath([string]$Relative) {
    $path = [IO.Path]::GetFullPath($Relative,$dst)
    if (-not $path.StartsWith("$dst\",[StringComparison]::OrdinalIgnoreCase) -or $Relative -match '(^|[\\/])(\.\.?|Data|Diagnostics)([\\/]|$)' -or $Relative.Contains(':')) {throw "Unsafe path $Relative"}
    if (Test-Path -LiteralPath $path) {
        $item = Get-Item -LiteralPath $path -Force
        if ($item.PSIsContainer -or $item.LinkType) {throw "Unexpected link or directory $Relative"}
    }
    return $path
}
$manifest = Get-Content -LiteralPath (Join-Path $src 'generated\ui_integrity_manifest.h') -Raw -Encoding UTF8
$integrity = [regex]::Match($manifest,'UiIntegrityId\[\]\s*=\s*"([0-9a-f]{64})"').Groups[1].Value
if (-not $integrity) { throw 'Missing UI integrity id' }
$stamp = 'ui-integrity.stamp'
$files = [ordered]@{}
foreach ($leaf in @('HaloDesk.exe','HaloDeskIconHost.exe','LumeGlass.dll','LumeGlass.NOTICE','WebView2Loader.dll')) {
    $files[$leaf] = (Join-Path $src $leaf)
}
$assets = [regex]::Matches($manifest,'\{L"([^"]+)", (\d+)ULL, "([0-9a-f]{64})"\}')
$manifestNames = @($assets | ForEach-Object {$_.Groups[1].Value})
if ($assets.Count -lt 1 -or (Compare-Object $manifestNames @(Get-Content -LiteralPath (Join-Path $src 'ui\payload-manifest.txt')))) {throw 'Payload inventory mismatch'}
foreach ($dir in @('ui','ui-recovery')) {
    $folder = Join-Path $dst $dir
    if ((Get-Item -LiteralPath $folder).LinkType -or @(Get-ChildItem -LiteralPath $folder -Recurse -Force | Where-Object {$_.LinkType}).Count) {throw "Link in $folder"}
    foreach ($m in $assets) {
        $name = $m.Groups[1].Value.Replace('/','\')
        $relative = "$dir\$name"
        $path = Test-InstalledFilePath $relative
        $source = Join-Path $src "ui\$name"
        if ((Get-ProductHash $source) -ne $m.Groups[3].Value) {throw "Source mismatch $relative"}
        if ($name.EndsWith('.json',[StringComparison]::OrdinalIgnoreCase)) {
            if ((Get-ProductHash $path) -ne $m.Groups[3].Value) {throw "Protected file differs $name"}
            continue
        }
        $files[$relative] = $source
    }
    $files["$dir\payload-manifest.txt"] = Join-Path $src 'ui\payload-manifest.txt'
}
foreach ($dir in @('Assets','taskbar-runtime')) {
    $installedDir = Join-Path $dst $dir
    if ((Get-Item -LiteralPath $installedDir).LinkType -or @(Get-ChildItem -LiteralPath $installedDir -Recurse -Force | Where-Object LinkType).Count) {
        throw "Link in $installedDir"
    }
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $src $dir) -Recurse -File) {
        if ($file.Extension -eq '.json') { continue }
        $relative = [IO.Path]::GetRelativePath($src,$file.FullName)
        $files[$relative] = $file.FullName
    }
}
$oldHashes = @{}
$toWrite = @()
foreach ($relative in @($files.Keys) + @($stamp)) {
    if ($relative -match '\.json(\.|$)') {throw "Protected $relative"}
    $path = Test-InstalledFilePath $relative
    $oldHashes[$relative] = Get-ProductHash $path
    if ($relative -eq $stamp) {
        if ((Get-Content -LiteralPath $path -Raw).Trim() -ne $integrity) { $toWrite += $relative }
    } elseif ($oldHashes[$relative] -ne (Get-ProductHash $files[$relative])) {$toWrite += $relative}
}
. "$PSScriptRoot\test-runtime-shutdown.ps1"
function Get-InstalledShell {
    Get-TestRuntimeOwners $dst | Where-Object Path -eq $main
}
function Start-InstalledShell {
    # The task uses IgnoreNew and can briefly still be running after the old PID exits.
    for ($i=0; $i -lt 30 -and (Get-ScheduledTask -TaskName $task).State -eq 'Running'; ++$i) {
        if (Get-InstalledShell) { break }
        Start-Sleep -Milliseconds 100
    }
    Start-ScheduledTask -TaskName $task
    for ($i=0; $i -lt 20 -and -not (Get-InstalledShell); ++$i) {Start-Sleep -Milliseconds 500}
    Start-Sleep -Seconds 5
    $processes = @(Get-InstalledShell)
    if ($processes.Count -ne 1) {throw 'Installed shell did not stay running'}
    Write-Output "Running $($processes[0].Path) PID=$($processes[0].Id)"
}
Write-Output "Source=$src UI=$integrity assets=$($assets.Count) changes=$($toWrite.Count)"
if ($toWrite.Count) { Stop-TestRuntimeGracefully -Directory $dst -CheckOnly }
if (!$Apply -or !$toWrite.Count) {return}
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$backup = Join-Path $root ('build-artifacts\red\deployment-'+(Get-Date -Format yyyyMMdd-HHmmss-fff))
[void](New-Item -ItemType Directory -Path $backup)
Write-Output "Backup=$backup"
# Preserve only files that are about to change, outside the live installation.
foreach ($relative in $toWrite) {
    $saved = Join-Path $backup $relative
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($saved))
    Copy-Item -LiteralPath (Test-InstalledFilePath $relative) -Destination $saved
    if ((Get-ProductHash $saved) -ne $oldHashes[$relative]) {throw "Backup verification failed $relative"}
}
$edited = [Collections.Generic.List[string]]::new()
$wasRunning = @(Get-InstalledShell).Count -gt 0
$stopped = $false
try {
    Stop-TestRuntimeGracefully -Directory $dst
    $stopped = $true
    foreach ($relative in $toWrite) {
        $path = Test-InstalledFilePath $relative
        if ((Get-ProductHash $path) -ne $oldHashes[$relative]) {throw "Product changed since backup $relative"}
        $edited.Add($relative)
        if ($relative -eq $stamp) {
            Set-Content -LiteralPath $path -Value $integrity -NoNewline -Encoding ASCII
        } else {
            Copy-Item -LiteralPath $files[$relative] -Destination $path -Force
        }
    }
    foreach ($relative in $files.Keys) {
        if ((Get-ProductHash (Test-InstalledFilePath $relative)) -ne (Get-ProductHash $files[$relative])) {throw "Runtime check failed $relative"}
    }
    if ((Get-Content -LiteralPath (Test-InstalledFilePath $stamp) -Raw).Trim() -ne $integrity) {throw 'Stamp mismatch'}
    Start-InstalledShell
    Write-Output "Applied and verified $($edited.Count) changes"
} catch {
    $failure = $_
    if ($stopped) { Stop-TestRuntimeGracefully -Directory $dst }
    foreach ($relative in $edited) {
        $path = Test-InstalledFilePath $relative
        if (-not (Test-Path -LiteralPath $path) -or (Get-ProductHash $path) -ne $oldHashes[$relative]) {
            Copy-Item -LiteralPath (Join-Path $backup $relative) -Destination $path -Force
            if ((Get-ProductHash $path) -ne $oldHashes[$relative]) {throw "Rollback failed $relative"}
        }
    }
    if ($wasRunning -and -not (Get-InstalledShell)) {Start-InstalledShell}
    throw $failure
}
