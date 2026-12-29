#Requires -Version 7.2
# Only exercise a unique, disposable export. No live installation changes.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
$tool = Join-Path $PSScriptRoot '..\..\tools\test-version.ps1'
$drill = & $tool -Action export -Version $Version
$repoPath = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$drills = Join-Path $repoPath 'build-artifacts\restore-drills'
if (!$drill -or [IO.Path]::GetDirectoryName($drill) -ne $drills -or
    [IO.Path]::GetFileName($drill) -notmatch '^v\d+\.\d+\.\d+-t\d{2,}-[0-9a-f]{32}$') { throw 'Unexpected export location' }
function Assert-Rejected([scriptblock]$Operation, [string]$Expected) {
    try { & $Operation | Out-Null }
    catch {
        if ($_.Exception.Message -notmatch $Expected) { throw }
        Write-Host "Rejected $Expected"
        return
    }
    throw "Did not reject $Expected"
}
Assert-Rejected { & $tool -Action verify -Version '..\outside' } 'Provide a test version'
Assert-Rejected { & $tool -Action save -Note 'incomplete' } 'Required:'
Assert-Rejected { & $tool -Action verify -Version $Version -Apply } 'only applies'
Assert-Rejected { & $tool -Action verify -Version $Version -CompleteVerification { throw 'Unexpected callback' } } 'only applies to save'
. $tool -Action verify -Version $Version
$null = Assert-Snapshot $drill $Version
$seal = Join-Path $drill 'version.sha256'
$notice = Join-Path $drill 'payload\LumeGlass.NOTICE'
$icon = Join-Path $drill 'payload\HaloDeskIconHost.exe'
$parked = Join-Path $drill 'payload\test-missing'
$sealData = [IO.File]::ReadAllBytes($seal)
$noticeData = [IO.File]::ReadAllBytes($notice)
try {
    [IO.File]::WriteAllText($seal,'invalid')
    Assert-Rejected { Assert-Snapshot $drill $Version } 'Metadata hash mismatch'
    [IO.File]::WriteAllBytes($seal,$sealData)
    [IO.File]::AppendAllText($notice,'altered')
    Assert-Rejected { Assert-Snapshot $drill $Version } 'Corrupt'
    [IO.File]::WriteAllBytes($notice,$noticeData)
    [IO.File]::Move($icon,$parked)
    Assert-Rejected { Assert-Snapshot $drill $Version } 'Incomplete or unexpected'
} finally {
    [IO.File]::WriteAllBytes($seal,$sealData)
    [IO.File]::WriteAllBytes($notice,$noticeData)
    if (Test-Path -LiteralPath $parked) { [IO.File]::Move($parked,$icon) }
}
$null = Assert-Snapshot $drill $Version
Write-Output "PASS $Version export, refusal checks, and full re-verification: $drill"
