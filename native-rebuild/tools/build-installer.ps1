#Requires -Version 7.0
param(
    [string]$BuildDir = '',
    [string]$OutputDir = '',
    [string]$Version = '2.5.2',
    [string]$IsccPath = ''
)

$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $BuildDir) {
    $BuildDir = Join-Path $repoRoot 'build-artifacts\native-rebuild\release'
}
if (-not $OutputDir) {
    $OutputDir = Join-Path $repoRoot 'release'
}
$packagingDir = Join-Path $repoRoot 'native-rebuild\packaging'
$issFile = Join-Path $packagingDir 'HaloDeskSetup.iss'
$iconFile = Join-Path $packagingDir 'halodesk.ico'
$stageDir = Join-Path $repoRoot 'build-artifacts\native-rebuild\installer-stage'
$checksFile = Join-Path $stageDir 'ui-integrity-checks.iss'

if (-not $IsccPath) {
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
        'C:\Program Files (x86)\Inno Setup 6\ISCC.exe',
        'C:\Program Files\Inno Setup 6\ISCC.exe'
    )
    $IsccPath = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $IsccPath -or -not (Test-Path $IsccPath)) {
    throw 'Inno Setup 6 (ISCC.exe) not found. Install Inno Setup 6 or pass -IsccPath.'
}

$requiredFiles = @(
    'HaloDesk.exe',
    'HaloDeskIconHost.exe',
    'HaloDeskSetupShutdown.exe',
    'LumeGlass.dll',
    'LumeGlass.NOTICE',
    'WebView2Loader.dll',
    'WebView2-LICENSE.txt',
    'WebView2-NOTICE.txt'
)

foreach ($f in $requiredFiles) {
    $src = Join-Path $BuildDir $f
    if (-not (Test-Path $src)) {
        throw "Missing required build artifact: $src"
    }
}

$manifestHeader = Join-Path $BuildDir 'generated\ui_integrity_manifest.h'
if (-not (Test-Path $manifestHeader)) {
    throw "Missing generated UI manifest header: $manifestHeader"
}

if (Test-Path $stageDir) {
    Remove-Item -LiteralPath $stageDir -Recurse -Force
}
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null

# Copy top-level runtime binaries & notices (excluding shutdown helper which is embedded separately as dontcopy)
foreach ($f in $requiredFiles) {
    if ($f -eq 'HaloDeskSetupShutdown.exe') { continue }
    Copy-Item -LiteralPath (Join-Path $BuildDir $f) -Destination (Join-Path $stageDir $f) -Force
}

# Copy open-source licenses and third-party notices required for AGPL-3.0 / GPL-3.0 compliance
$licenseCopies = @(
    @{ Src = Join-Path $repoRoot 'LICENSE'; Dst = Join-Path $stageDir 'LICENSE' },
    @{ Src = Join-Path $repoRoot 'THIRD-PARTY.md'; Dst = Join-Path $stageDir 'THIRD-PARTY.md' },
    @{ Src = Join-Path $repoRoot 'native-rebuild\vendor\smooth\LICENSE-GPL-3.0'; Dst = Join-Path $stageDir 'Smooth-GPL-3.0.txt' },
    @{ Src = Join-Path $repoRoot 'native-rebuild\vendor\smooth\LICENSE-MIT'; Dst = Join-Path $stageDir 'Smooth-MIT.txt' },
    @{ Src = Join-Path $repoRoot 'native-rebuild\vendor\smooth\SOURCES.md'; Dst = Join-Path $stageDir 'Smooth-SOURCES.md' },
    @{ Src = Join-Path $repoRoot 'native-rebuild\vendor\wireless-battery\LICENSE'; Dst = Join-Path $stageDir 'WirelessBattery-LICENSE.txt' }
)
foreach ($item in $licenseCopies) {
    if (-not (Test-Path -LiteralPath $item.Src)) {
        throw "Missing required license/notice file: $($item.Src)"
    }
    Copy-Item -LiteralPath $item.Src -Destination $item.Dst -Force
}

# Copy runtime directories
foreach ($dir in @('taskbar-runtime', 'Assets')) {
    $srcDir = Join-Path $BuildDir $dir
    if (Test-Path $srcDir) {
        Copy-Item -LiteralPath $srcDir -Destination (Join-Path $stageDir $dir) -Recurse -Force
    }
}

# Parse compiled UI integrity manifest so installer verifies the exact bytes compiled into LumeSE.exe
$headerText = Get-Content -LiteralPath $manifestHeader -Raw -Encoding UTF8
$idMatch = [regex]::Match($headerText, 'UiIntegrityId\[\]\s*=\s*"([0-9a-f]{64})"')
if (-not $idMatch.Success) {
    throw 'Could not parse UiIntegrityId from ui_integrity_manifest.h'
}
$uiIntegrityId = $idMatch.Groups[1].Value

$entryMatches = [regex]::Matches($headerText, '\{L"([^"]+)",\s*(\d+)ULL,\s*"([0-9a-f]{64})"\}')
if ($entryMatches.Count -eq 0) {
    throw 'No UiIntegrityEntries found in ui_integrity_manifest.h'
}

$uiStage = Join-Path $stageDir 'ui'
$uiRecoveryStage = Join-Path $stageDir 'ui-recovery'
New-Item -ItemType Directory -Path $uiStage -Force | Out-Null
New-Item -ItemType Directory -Path $uiRecoveryStage -Force | Out-Null

$checkLines = [System.Collections.Generic.List[string]]::new()
foreach ($m in $entryMatches) {
    $relPosix = $m.Groups[1].Value
    $expectedBytes = [int64]$m.Groups[2].Value
    $expectedHash = $m.Groups[3].Value
    $relWin = $relPosix.Replace('/', '\')

    $srcFile = Join-Path (Join-Path $BuildDir 'ui') $relWin
    if (-not (Test-Path $srcFile)) {
        throw "Staged UI file missing: $srcFile"
    }
    $actualItem = Get-Item -LiteralPath $srcFile
    if ($actualItem.Length -ne $expectedBytes) {
        throw "Size mismatch for UI file $relPosix (expected $expectedBytes, actual $($actualItem.Length))"
    }
    $actualHash = (Get-FileHash -LiteralPath $srcFile -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actualHash -ne $expectedHash) {
        throw "SHA-256 mismatch for UI file $relPosix (expected $expectedHash, actual $actualHash)"
    }

    foreach ($destRoot in @($uiStage, $uiRecoveryStage)) {
        $dstFile = Join-Path $destRoot $relWin
        $dstParent = Split-Path -Parent $dstFile
        if (-not (Test-Path $dstParent)) {
            New-Item -ItemType Directory -Path $dstParent -Force | Out-Null
        }
        Copy-Item -LiteralPath $srcFile -Destination $dstFile -Force
    }

    $escapedWin = $relWin.Replace("'", "''")
    $checkLines.Add("  VerifyInstalledUiFile('ui\$escapedWin', '$expectedHash');")
    $checkLines.Add("  VerifyInstalledUiFile('ui-recovery\$escapedWin', '$expectedHash');")
}

Set-Content -LiteralPath (Join-Path $stageDir 'ui-integrity.stamp') -Value $uiIntegrityId -NoNewline -Encoding ASCII
Set-Content -LiteralPath $checksFile -Value ($checkLines -join "`r`n") -Encoding UTF8

$outputBase = "HaloDesk-Setup-$Version"
$shutdownHelper = Join-Path $BuildDir 'HaloDeskSetupShutdown.exe'

Write-Host "Staged $($entryMatches.Count) verified UI files (x2 with recovery) + binaries. Invoking ISCC..."
& $IsccPath `
    "/DSourceDir=$stageDir" `
    "/DOutputDir=$OutputDir" `
    "/DAppVersion=$Version" `
    "/DOutputBaseFilename=$outputBase" `
    "/DIconFile=$iconFile" `
    "/DShutdownHelperFile=$shutdownHelper" `
    "/DUiIntegrityChecksFile=$checksFile" `
    $issFile

if ($LASTEXITCODE -ne 0) {
    throw "ISCC failed with exit code $LASTEXITCODE"
}

$installerExe = Join-Path $OutputDir "$outputBase.exe"
if (-not (Test-Path $installerExe)) {
    throw "Expected installer not created: $installerExe"
}

$info = Get-Item -LiteralPath $installerExe
$sha256 = (Get-FileHash -LiteralPath $installerExe -Algorithm SHA256).Hash
$sha256Lower = $sha256.ToLowerInvariant()
Write-Host ''
[IO.File]::WriteAllText("$installerExe.sha256", "$sha256  $($info.Name)`n", [Text.Encoding]::ASCII)
$updatesJsonPath = Join-Path $OutputDir 'updates.json'
$updatesManifest = [ordered]@{
    version     = $Version
    runtime     = 'native-win32'
    channel     = 'standalone'
    downloadUrl = "https://github.com/YiRune/HaloDesk/releases/download/v$Version/$($info.Name)"
    sha256      = $sha256Lower
    size        = [int64]$info.Length
}
$utf8NoBom = [System.Text.UTF8Encoding]::new($false)
[IO.File]::WriteAllText($updatesJsonPath, ($updatesManifest | ConvertTo-Json -Depth 4) + "`n", $utf8NoBom)
Write-Host '=== Installer Ready ==='
Write-Host ("Path:    {0}" -f $info.FullName)
Write-Host ("Size:    {0:N2} MB ({1:N0} bytes)" -f ($info.Length / 1MB), $info.Length)
Write-Host ("SHA256:  {0}" -f $sha256)
Write-Host ("Updates: {0}" -f $updatesJsonPath)
