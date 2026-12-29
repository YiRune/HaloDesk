#requires -Version 7.2
<#
  Versioned local tests. Saving builds from a clean commit. Restore is read-only
  unless explicitly passed -Apply in an elevated PowerShell 7 process.
#>
[CmdletBinding()]
param(
    [ValidateSet('list','save','verify','export','restore')][string]$Action = 'list',
    [string]$Version,
    [string]$Note,
    [string]$Verified,
    [string]$Pending,
    [switch]$Apply,
    # Optional local coordinator callback. A regression run in the separate
    # release directory can finish while the numbered binaries are building.
    [scriptblock]$CompleteVerification
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$common = git -C $repo rev-parse --path-format=absolute --git-common-dir
if ($LASTEXITCODE -or !$common) { throw 'Missing Git repository' }
$store = Join-Path (Split-Path $common -Parent) 'build-artifacts\test-versions'
$build = Join-Path $repo 'build-artifacts\native-rebuild\versioned'
$pattern = '^v[0-9]+\.[0-9]+\.[0-9]+-t[0-9]{2,}$'
if ($Apply -and $Action -ne 'restore') { throw '-Apply only applies to restore' }
if ($CompleteVerification -and $Action -ne 'save') { throw '-CompleteVerification only applies to save' }
if ($Action -in 'save','list') {
    if ($Version) { throw 'Version IDs are allocated automatically' }
} elseif ($Version -cnotmatch $pattern) { throw 'Provide a test version such as v2.3.0-t16' }
function Assert-OrdinaryPath([string]$Path) {
    if ((Get-Item -LiteralPath $Path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Refusing reparse point $Path"
    }
}
function Get-ContentHash([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}
function Get-ArchivePaths([string]$Dir) {
    Assert-OrdinaryPath $Dir
    foreach ($file in (Get-ChildItem -LiteralPath $Dir -Recurse -Force)) {
        if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Link $($file.Name)" }
        if (!$file.PSIsContainer) {
            [IO.Path]::GetRelativePath($Dir,$file.FullName).Replace('\','/')
        }
    }
}
function Get-UiId([string]$Payload) {
    $raw = Get-Content -Raw -LiteralPath (Join-Path $Payload 'generated\ui_integrity_manifest.h')
    $id = [regex]::Match($raw,'UiIntegrityId\[\]\s*=\s*"([0-9a-f]{64})"').Groups[1].Value
    $entries = [regex]::Matches($raw,'\{L"([^"]+)", (\d+)ULL, "([0-9a-f]{64})"\}')
    if (!$id -or $entries.Count -lt 1) { throw 'Empty UI manifest' }
    $expected = @($entries | ForEach-Object { $_.Groups[1].Value })
    if (Compare-Object $expected @(Get-Content -LiteralPath (Join-Path $Payload 'ui\payload-manifest.txt'))) {
        throw 'UI inventory mismatch'
    }
    foreach ($entry in $entries) {
        $name = $entry.Groups[1].Value
        if ($name -match '(^[/\\]|:|(^|[/\\])\.\.([/\\]|$))') { throw "Unsafe UI path $name" }
        if ((Get-ContentHash (Join-Path $Payload "ui\$name")) -ne $entry.Groups[3].Value) { throw "UI mismatch $name" }
    }
    $exe = Join-Path $Payload 'HaloDesk.exe'
    if (![Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($exe)).Contains($id)) {
        throw 'UI manifest does not match shell'
    }
    $id
}
$runtime = @('HaloDesk.exe','HaloDeskIconHost.exe','HaloDeskSetupShutdown.exe','LumeGlass.dll',
             'LumeGlass.NOTICE','WebView2Loader.dll','generated\ui_integrity_manifest.h',
             'ui','taskbar-runtime','Assets')
function Assert-Snapshot([string]$Dir,[string]$Id) {
    $names = @(Get-ArchivePaths $Dir | Where-Object { $_ -notin 'version.json','version.sha256' })
    $json = Join-Path $Dir 'version.json'
    if ((Get-ContentHash $json) -ne (Get-Content -LiteralPath (Join-Path $Dir 'version.sha256') -Raw).Trim()) {
        throw "Metadata hash mismatch $Id"
    }
    $info = Get-Content -LiteralPath $json -Raw | ConvertFrom-Json -AsHashtable
    if ($info.id -cne $Id -or $info.commit -notmatch '^[0-9a-f]{40}$' -or !$info.changes -or !$info.verified -or !$info.pending) {
        throw "Missing version or release notes for $Id"
    }
    if (!$info.files.Count -or (Compare-Object @($info.files.Keys) $names -CaseSensitive)) { throw "Incomplete or unexpected files in $Id" }
    foreach ($name in $names) {
        if ((Get-ContentHash (Join-Path $Dir $name)) -ne $info.files[$name]) { throw "Corrupt $Id/$name" }
    }
    foreach ($name in 'SOURCE.zip','CHANGELOG.md','payload/taskbar-runtime/x64/LumeTaskbarCore.exe','payload/Assets/StoreLogo.png') {
        if ($name -notin $names) { throw "Missing $name" }
    }
    foreach ($name in $runtime) {
        if (!(Test-Path -LiteralPath (Join-Path $Dir "payload\$name"))) { throw "Missing payload $name" }
    }
    if ($info.ui -ne (Get-UiId (Join-Path $Dir 'payload'))) { throw 'UI identity mismatch' }
    if (!(Get-Content -Raw -LiteralPath (Join-Path $Dir 'CHANGELOG.md')).Contains($Id)) { throw 'Changelog missing ID' }
    $info
}
function Publish-Snapshot([string]$Source,[string]$Id,[string]$Commit,[string]$Changes,[string]$Checks,[string]$Limitations) {
    $dir = Join-Path $store $Id
    if (Test-Path -LiteralPath $dir) { throw "Already archived $Id" }
    $stage = Join-Path $store ('.staging-' + [guid]::NewGuid().ToString('N'))
    $payload = Join-Path $stage 'payload'
    [void][IO.Directory]::CreateDirectory($payload)
    foreach ($name in $runtime) {
        $inputPath = Join-Path $Source $name
        Assert-OrdinaryPath $inputPath
        $dest = Join-Path $payload $name
        [void][IO.Directory]::CreateDirectory((Split-Path $dest -Parent))
        Copy-Item -LiteralPath $inputPath -Destination $dest -Recurse -ErrorAction Stop
    }
    $ui = Get-UiId $payload
    git -C $repo archive --format=zip --output="$stage\SOURCE.zip" $Commit
    if ($LASTEXITCODE) { throw 'Source export failed' }
    $at = Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz'
    @("# HaloDesk $Id","","归档于 $at，源码 $Commit","","## 更新内容","",$Changes,"",
      "## 已验证","",$Checks,"","## 待确认","",$Limitations) |
        Set-Content -LiteralPath "$stage\CHANGELOG.md" -Encoding utf8
    $hashes = [ordered]@{}
    foreach ($path in (Get-ArchivePaths $stage | Sort-Object)) { $hashes[$path] = Get-ContentHash (Join-Path $stage $path) }
    [ordered]@{id=$Id;archived=$at;commit=$Commit;changes=$Changes;verified=$Checks;pending=$Limitations;ui=$ui;files=$hashes} |
        ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$stage\version.json" -Encoding utf8
    Get-ContentHash "$stage\version.json" | Set-Content -LiteralPath "$stage\version.sha256" -Encoding ascii
    $null = Assert-Snapshot $stage $Id
    [IO.Directory]::Move($stage,$dir)
    Write-Host "Archived $Id  $dir"
}

if ($Action -eq 'save') {
    foreach ($value in $Note,$Verified,$Pending) {
        if ([string]::IsNullOrWhiteSpace($value)) { throw 'Required: -Note -Verified -Pending' }
    }
    if (git -C $repo status --porcelain) { throw 'Commit the tested source before archiving' }
    $commit = git -C $repo rev-parse HEAD
    if ($LASTEXITCODE) { throw 'Cannot read source revision' }
    $base = [regex]::Match((Get-Content "$repo\native-rebuild\CMakeLists.txt" -Raw),
        'project\(halodesk VERSION (\d+\.\d+\.\d+)').Groups[1].Value
    if (!$base) { throw 'Unknown release version' }
    [void][IO.Directory]::CreateDirectory($store)
    Assert-OrdinaryPath $store
    $lock = [IO.File]::Open((Join-Path $store 'save.lock'),'OpenOrCreate','ReadWrite','None')
    try {
        $last = if ($base -eq '2.3.0') { 16 } else { 0 }
        foreach ($item in Get-ChildItem -Directory -LiteralPath $store) {
            if ($item.Name -cmatch $pattern -and $item.Name.StartsWith("v$base-t")) {
                $last = [Math]::Max([int]$last,[int]($item.Name.Split('t')[-1]))
            }
        }
        $id = 'v{0}-t{1:00}' -f $base,($last+1)
        if ($last -gt 0) {
            $prior = 'v{0}-t{1:00}' -f $base,$last
            $null = Assert-Snapshot (Join-Path $store $prior) $prior
        }
        if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
            $locator = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
            $vs = & $locator -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
            if (!$vs) {throw 'VS 2022 x64 required'}
            & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
        }
        Push-Location -LiteralPath "$repo\native-rebuild"
        try {
            chcp.com 65001 | Out-Null
            cmake --preset windows-release -B $build "-DLUME_TEST_ID=$id"
            if ($LASTEXITCODE) { throw 'Configure failed' }
            cmake --build $build --clean-first --parallel 10 --target LumeShell LumeIconHost LumeSetupShutdown lume-material-dll
            if ($LASTEXITCODE) { throw 'Release build failed' }
        } finally { Pop-Location }
        if ($CompleteVerification) {
            # Require actual evidence. Do not publish on timeout, throw,
            # missing output or an unexpected stream of command results.
            $proof = @(& $CompleteVerification $id $commit)
            if ($proof.Count -ne 1 -or $proof[0] -isnot [string] -or [string]::IsNullOrWhiteSpace($proof[0])) {
                throw 'Missing final regression report'
            }
            $Verified += [Environment]::NewLine + $proof[0]
        }
        if ((git -C $repo rev-parse HEAD) -ne $commit -or (git -C $repo status --porcelain)) { throw 'Source changed during build' }
        if ((Get-Item -LiteralPath "$build\HaloDesk.exe").VersionInfo.ProductVersion -cne $id) {
            throw "Missing embedded version $id"
        }
        Publish-Snapshot $build $id $commit $Note $Verified $Pending
    } finally { $lock.Dispose() }
    return
}
if (!(Test-Path -LiteralPath $store)) {throw "No version store at $store"}
Assert-OrdinaryPath $store
if ($Action -eq 'list') {
    $installed = 'D:\Program Files\HaloDesk\HaloDesk.exe'
    $installedHash = if (Test-Path -LiteralPath $installed) { Get-ContentHash $installed } else { '' }
    foreach ($item in (Get-ChildItem -LiteralPath $store -Directory | Where-Object Name -CMatch $pattern | Sort-Object Name)) {
        try {
            $info = Assert-Snapshot $item.FullName $item.Name
            [pscustomobject]@{ID=$info.id;Verified=$true;InstalledExe=($info.files['payload/HaloDesk.exe'] -eq $installedHash);Changes=$info.changes}
        } catch {
            [pscustomobject]@{ID=$item.Name;Verified=$false;InstalledExe=$false;Changes=$_.Exception.Message}
        }
    }
    return
}
$dir = Join-Path $store $Version
$info = Assert-Snapshot $dir $Version
Write-Host "Verified $Version  $($info.files.Count) files  $($info.commit)"
if ($Action -eq 'verify') {return}
if ($Action -eq 'export') {
    $dest = Join-Path $repo ('build-artifacts\restore-drills\' + $Version + '-' + [guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory((Split-Path $dest -Parent))
    Copy-Item -LiteralPath $dir -Destination $dest -Recurse
    $null = Assert-Snapshot $dest $Version
    Write-Output $dest
    return
}
if ($Action -eq 'restore') {
    $lock = [IO.File]::Open((Join-Path $store 'restore.lock'),'OpenOrCreate','ReadWrite','None')
    try {
        & "$PSScriptRoot\restore-test-runtime.ps1" -Source (Join-Path $dir 'payload') -Apply:$Apply
    } finally { $lock.Dispose() }
}
