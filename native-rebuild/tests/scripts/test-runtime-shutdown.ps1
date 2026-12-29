#Requires -Version 7.2
# Uses only the hidden --fixture mode of the C++ installer shutdown test.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = (Resolve-Path "$PSScriptRoot\..\..\..").Path
. "$repo\native-rebuild\tools\test-runtime-shutdown.ps1"
$fixture = Join-Path $repo 'build-artifacts\native-rebuild\release\lume-installer-shutdown-test.exe'
if (!(Test-Path -LiteralPath $fixture -PathType Leaf)) { throw 'Build lume-installer-shutdown-test first' }
$root = Join-Path $repo ('build-artifacts\restore-drills\exit-' + [guid]::NewGuid().ToString('N'))
$target = Join-Path $root 'Program Files\HaloDesk'
$other = Join-Path $root 'unrelated'
$children = @()
function Start-TestTrayFixture([string]$Directory, [string]$Leaf, [string]$Mode) {
    [void][IO.Directory]::CreateDirectory($Directory)
    $image = Join-Path $Directory $Leaf
    $marker = "$image.ready"
    Copy-Item -LiteralPath $fixture -Destination $image
    $child = Start-Process -FilePath $image -ArgumentList @('--fixture',$Mode,('"{0}"' -f $marker)) -PassThru -WindowStyle Hidden
    $script:children += $child
    for ($i=0; $i -lt 100 -and !(Test-Path -LiteralPath $marker) -and !$child.HasExited; ++$i) {
        Start-Sleep -Milliseconds 50
    }
    if ($child.HasExited -or $child.Path -ne $image -or !(Test-Path -LiteralPath $marker)) { throw "Fixture unavailable $image" }
    return $child
}
function Assert-TestStopRejected([string]$Message) {
    try { Stop-TestRuntimeGracefully -Directory $target -TimeoutMs 0 | Out-Null }
    catch { if ($_.Exception.Message -notlike "*$Message*") { throw }; return }
    throw "Expected rejection $Message"
}
try {
    $unrelated = Start-TestTrayFixture $other 'HaloDesk.exe' 'normal'
    $shell = Start-TestTrayFixture $target 'HaloDesk.exe' 'legacy'
    Stop-TestRuntimeGracefully -Directory $target -CheckOnly
    Assert-TestStopRejected 'Normal exit timed out'
    if ($shell.HasExited -or $unrelated.HasExited) { throw 'Preflight or timeout stopped a process' }
    Stop-TestRuntimeGracefully -Directory $target
    if (!$shell.WaitForExit(1000) -or !(Test-Path "$target\HaloDesk.exe.ready.clean") -or $unrelated.HasExited) {
        throw 'Expected only the target to exit its two message loops normally'
    }
    $hostFixture = Start-TestTrayFixture $target 'HaloDeskIconHost.exe' 'normal'
    Assert-TestStopRejected 'Runtime components still active'
    if ($hostFixture.HasExited -or $unrelated.HasExited) { throw 'Unrelated or auxiliary process was stopped' }
    Stop-TestRuntimeGracefully -Directory $other
    if (!$unrelated.WaitForExit(1000) -or !(Test-Path "$other\HaloDesk.exe.ready.clean")) { throw 'Single-loop shutdown failed' }
    Write-Output 'PASS preflight, timeout, legacy and normal exit, unrelated install, orphaned host'
} finally {
    # Only ask our own remaining hidden fixture windows to exit.
    foreach ($child in $children) {
        for ($i=0; $i -lt 4 -and !$child.HasExited; ++$i) {
            $thread = [HaloDesk.TestUpdate.Tray]::ThreadFor($child.Id)
            if ($thread) { [HaloDesk.TestUpdate.Tray]::RequestExit($child, $thread) }
            $null = $child.WaitForExit(500)
        }
        if (!$child.HasExited) { throw "Fixture did not exit PID=$($child.Id)" }
        $child.Dispose()
    }
}
