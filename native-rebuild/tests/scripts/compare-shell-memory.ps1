#requires -Version 7.2
<#
.SYNOPSIS
  Read-only, repeatable baseline/candidate memory comparison script for HaloDesk.
  Never launches HaloDesk and never touches user data or settings.
.EXAMPLE
  # Sample a running HaloDesk instance for 60s (idle scene, same widgets & DPI):
  pwsh -NoProfile -File .\native-rebuild\tests\scripts\compare-shell-memory.ps1 -ProcessId 12345 -DurationSeconds 60 -Label idle-baseline -OutputPath .\build-artifacts\mem-baseline.json
.EXAMPLE
  # Compare two saved snapshots side by side:
  pwsh -NoProfile -File .\native-rebuild\tests\scripts\compare-shell-memory.ps1 -Baseline .\build-artifacts\mem-baseline.json -Candidate .\build-artifacts\mem-candidate.json
#>
[CmdletBinding(DefaultParameterSetName = 'Sample')]
param(
    [Parameter(ParameterSetName = 'Sample', Mandatory = $true)][ValidateRange(1, 2147483647)][int]$ProcessId,
    [Parameter(ParameterSetName = 'Sample')][ValidateRange(4, 600)][int]$DurationSeconds = 60,
    [Parameter(ParameterSetName = 'Sample')][ValidateRange(500, 10000)][int]$IntervalMs = 2000,
    [Parameter(ParameterSetName = 'Sample')][string]$Label = 'sample',
    [Parameter(ParameterSetName = 'Sample', Mandatory = $true)][string]$OutputPath,

    [Parameter(ParameterSetName = 'Compare', Mandatory = $true)][string]$Baseline,
    [Parameter(ParameterSetName = 'Compare', Mandatory = $true)][string]$Candidate
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Get-Stat([double[]]$Values) {
    $sorted = @($Values | Sort-Object)
    if ($sorted.Count -eq 0) { return $null }
    $mid = [int][Math]::Floor($sorted.Count / 2)
    $median = if (($sorted.Count % 2) -eq 1) { $sorted[$mid] } else { ($sorted[$mid - 1] + $sorted[$mid]) / 2.0 }
    $m = $sorted | Measure-Object -Average -Minimum -Maximum
    [pscustomobject]@{
        count  = $sorted.Count
        median = [Math]::Round($median, 2)
        mean   = [Math]::Round($m.Average, 2)
        min    = [Math]::Round($m.Minimum, 2)
        max    = [Math]::Round($m.Maximum, 2)
    }
}

function Format-Delta($BaseVal, $CandVal, [string]$Unit) {
    if ($null -eq $BaseVal -or $null -eq $CandVal) { return 'n/a' }
    $diff = [Math]::Round(($CandVal - $BaseVal), 2)
    $pct = if ($BaseVal -ne 0) { [Math]::Round(100.0 * ($CandVal - $BaseVal) / $BaseVal, 1) } else { 0.0 }
    $sign = if ($diff -gt 0) { '+' } else { '' }
    "$sign$diff $Unit ($sign$pct%)"
}

if ($PSCmdlet.ParameterSetName -eq 'Compare') {
    $b = Get-Content -LiteralPath $Baseline -Raw | ConvertFrom-Json
    $c = Get-Content -LiteralPath $Candidate -Raw | ConvertFrom-Json
    Write-Host "Comparing baseline ($($b.label), pid=$($b.rootProcessId)) vs candidate ($($c.label), pid=$($c.rootProcessId))"
    Write-Host ""
    $metrics = @(
        @{ Key = 'shellWsMb';        Name = 'Shell WorkingSet';        Unit = 'MB' },
        @{ Key = 'shellPrivateWsMb'; Name = 'Shell PrivateWS';         Unit = 'MB' },
        @{ Key = 'shellPrivateMb';   Name = 'Shell PrivateBytes';      Unit = 'MB' },
        @{ Key = 'shellHandles';     Name = 'Shell Handles';           Unit = ''   },
        @{ Key = 'shellThreads';     Name = 'Shell Threads';           Unit = ''   },
        @{ Key = 'shellGpuCommitMb'; Name = 'Shell GPU Commit';        Unit = 'MB' },
        @{ Key = 'webviewWsMb';      Name = 'WebView2 WS';             Unit = 'MB' },
        @{ Key = 'webviewPrivateMb'; Name = 'WebView2 PrivateBytes';   Unit = 'MB' },
        @{ Key = 'nonWallpaperWsMb'; Name = 'Total Non-Wallpaper WS';  Unit = 'MB' }
    )
    $rows = foreach ($m in $metrics) {
        $bv = $b.summary.($m.Key).median
        $cv = $c.summary.($m.Key).median
        [pscustomobject]@{
            Metric    = $m.Name
            Baseline  = if ($null -ne $bv) { "$bv $($m.Unit)".Trim() } else { 'n/a' }
            Candidate = if ($null -ne $cv) { "$cv $($m.Unit)".Trim() } else { 'n/a' }
            Delta     = Format-Delta $bv $cv $m.Unit
        }
    }
    $rows | Format-Table -AutoSize
    return
}

$rootProc = Get-CimInstance Win32_Process -Filter "ProcessId=$ProcessId" -Property ProcessId,Name,CreationDate
if ($null -eq $rootProc) { throw "Process not found: $ProcessId" }

$samples = [Collections.Generic.List[object]]::new()
$deadline = [DateTime]::UtcNow.AddSeconds($DurationSeconds)
while ([DateTime]::UtcNow -lt $deadline) {
    $all = @(Get-CimInstance Win32_Process -Property ProcessId,ParentProcessId,Name,WorkingSetSize,PrivatePageCount,HandleCount,ThreadCount)
    $children = @{}
    foreach ($p in $all) {
        $pp = [int]$p.ParentProcessId
        if (-not $children.ContainsKey($pp)) { $children[$pp] = [Collections.Generic.List[object]]::new() }
        $children[$pp].Add($p)
    }
    $tree = [Collections.Generic.List[object]]::new()
    $seen = [Collections.Generic.HashSet[int]]::new()
    $queue = [Collections.Generic.Queue[int]]::new()
    $queue.Enqueue($ProcessId)
    $null = $seen.Add($ProcessId)
    $byPid = @{}
    foreach ($p in $all) { $byPid[[int]$p.ProcessId] = $p }
    while ($queue.Count -gt 0) {
        $cur = $queue.Dequeue()
        if ($byPid.ContainsKey($cur)) { $tree.Add($byPid[$cur]) }
        if ($children.ContainsKey($cur)) {
            foreach ($ch in $children[$cur]) {
                $cp = [int]$ch.ProcessId
                if ($seen.Add($cp)) { $queue.Enqueue($cp) }
            }
        }
    }
    $shell = $byPid[$ProcessId]
    if ($null -eq $shell) { break }
    $privWs = $null
    try {
        $perf = Get-CimInstance Win32_PerfFormattedData_PerfProc_Process -Filter "IDProcess=$ProcessId" -Property WorkingSetPrivate
        if ($null -ne $perf) { $privWs = [Math]::Round($perf.WorkingSetPrivate / 1MB, 2) }
    } catch {}
    $gpuCommit = $null
    try {
        $gpu = @(Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory | Where-Object { $_.Name -match "^pid_${ProcessId}_" })
        if ($gpu.Count -gt 0) {
            $gpuCommit = [Math]::Round((($gpu | Measure-Object -Property TotalCommitted -Sum).Sum) / 1MB, 2)
        }
    } catch {}
    $webview = @($tree | Where-Object { $_.Name -ieq 'msedgewebview2.exe' })
    $nonWall = @($tree | Where-Object { $_.Name -ine 'mpv.exe' })
    $samples.Add([pscustomobject]@{
        timestampUtc     = [DateTime]::UtcNow.ToString('o')
        shellWsMb        = [Math]::Round($shell.WorkingSetSize / 1MB, 2)
        shellPrivateWsMb = $privWs
        shellPrivateMb   = [Math]::Round($shell.PrivatePageCount / 1MB, 2)
        shellHandles     = [double]$shell.HandleCount
        shellThreads     = [double]$shell.ThreadCount
        shellGpuCommitMb = $gpuCommit
        webviewWsMb      = if (!$webview.Count) { 0 } else { [Math]::Round(($webview | Measure-Object -Property WorkingSetSize -Sum).Sum / 1MB, 2) }
        webviewPrivateMb = if (!$webview.Count) { 0 } else { [Math]::Round(($webview | Measure-Object -Property PrivatePageCount -Sum).Sum / 1MB, 2) }
        nonWallpaperWsMb = [Math]::Round((($nonWall | Measure-Object -Property WorkingSetSize -Sum).Sum) / 1MB, 2)
    })
    if ([DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds $IntervalMs }
}

$summary = [ordered]@{}
foreach ($key in @('shellWsMb','shellPrivateWsMb','shellPrivateMb','shellHandles','shellThreads','shellGpuCommitMb','webviewWsMb','webviewPrivateMb','nonWallpaperWsMb')) {
    $vals = @($samples | ForEach-Object { $_.$key } | Where-Object { $null -ne $_ } | ForEach-Object { [double]$_ })
    $summary[$key] = Get-Stat $vals
}

$report = [ordered]@{
    schemaVersion   = 1
    label           = $Label
    capturedUtc     = [DateTime]::UtcNow.ToString('o')
    rootProcessId   = $ProcessId
    rootName        = $rootProc.Name
    durationSeconds = $DurationSeconds
    intervalMs      = $IntervalMs
    sampleCount     = $samples.Count
    summary         = $summary
    samples         = $samples
}
$parent = Split-Path -Parent ([IO.Path]::GetFullPath($OutputPath))
if ($parent -and -not (Test-Path -LiteralPath $parent)) { $null = New-Item -ItemType Directory -Path $parent -Force }
$report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $OutputPath -Encoding utf8
Write-Host "Saved $($samples.Count) samples to $OutputPath"
$summary.GetEnumerator() | ForEach-Object {
    if ($null -ne $_.Value) { Write-Host ("  {0,-18} median={1,8}  min={2,8}  max={3,8}" -f $_.Key, $_.Value.median, $_.Value.min, $_.Value.max) }
}
