#requires -Version 7.2
<#
.SYNOPSIS
  从任意目录运行当前工作区的安静回归测试。默认运行离屏原生测试与 Node 测试。
.EXAMPLE
  pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1
.EXAMPLE
  pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite All -Build
.EXAMPLE
  pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite Release
  在 VS x64 环境中执行静默预发布验收。可用 -List -InventoryFile <CTest JSON> 离线审计。
.NOTES
  All 仅含已审核的用例。Isolated 使用用例自建的非活动桌面，UI 和 Motion 启动无头 Edge。
  Dock 和 Island 仅执行对应模块的原生与隔离桌面用例，适合改动后的局部回归。
  Tray 验证托盘收发、原始图标、拖动排序、原生切换协议和独立任务栏接口，不在当前桌面注册托盘。
  只有显式选择 -Suite Pointer 才执行会使用真实鼠标的两项测试，它们不包含在 All。
  -Build 需在 VS 2022 x64 开发环境中运行。日志与 summary.json 在 build-artifacts/quiet-tests 下。
  -Serial 顺序执行各组和每项 CTest，用于排查时序或资源争用。
#>
[CmdletBinding()]
param(
    [ValidateSet('Quick', 'Native', 'UI', 'Isolated', 'Motion', 'Dock', 'Island', 'Tray', 'All', 'Release', 'Pointer')]
    [string]$Suite = 'Quick',
    [switch]$Build,
    [switch]$List,
    [string]$InventoryFile,
    [switch]$Serial
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
# Resolve-Path preserves NTFS junction ancestors. Resolve each component,
# including ancestors of a link target, and retain not-yet-built suffixes.
function Resolve-HaloPath([string]$Path, [int]$Depth = 0) {
    if ($Depth -gt 32) { throw "Too many directory links in $Path" }
    $full = [IO.Path]::GetFullPath($Path)
    $real = [IO.Path]::GetPathRoot($full)
    foreach ($part in $full.Substring($real.Length).Split('\',[StringSplitOptions]::RemoveEmptyEntries)) {
        $real = [IO.Path]::Combine($real,$part)
        $item = [IO.DirectoryInfo]::new($real)
        if ($item.LinkTarget) {
            $real = Resolve-HaloPath ($item.ResolveLinkTarget($false).FullName) ($Depth + 1)
        }
    }
    return $real
}
$isRelease = $Suite -eq 'Release'
if ($InventoryFile -and !($List -and $isRelease)) { throw '-InventoryFile requires -Suite Release -List' }
$source = Resolve-HaloPath (Split-Path -Parent $PSScriptRoot)
$artifacts = Resolve-HaloPath (Join-Path (Split-Path -Parent $source) 'build-artifacts')
$release = Resolve-HaloPath (Join-Path $artifacts 'native-rebuild\release')
$ui = Resolve-HaloPath (Join-Path $source 'ui')

# Positive lists only. "isolated" CTest labels alone do not rule out SendInput.
# Check both the entry point and its arguments before admitting a new test.
$core = @'
dock-telemetry-demand glass-scene-policy dock-minimize-target
panel-wireless panel-usage panel-antigravity panel-shortcut panel-start frame-clock dock-model dock-reflection dock-quick_panel launchpad-wheel wpn-notifications island-notification-preferences
island-reminder-scheduler island-shape-mask island-almanac organizer-model organizer-interaction
desktop-icons-policy desktop-icons-store taskbar-controller taskbar-store taskbar-port taskbar-early-shutdown device-battery-model
music-model home-screen-model settings-store json-settings-codec widget-preferences
calendar-model lunar-calendar almanac calendar-settings calendar-controller calendar-page-state
calendar-preferences-codec calendar-preferences-store calendar-preferences-file calendar-todo-draft
todo-core todo-repository todo-file reminder-ledger clock-controller external-lyrics widget-canvas
icon-art static-wallpaper-image calendar-layout calendar-todo-form_layout calendar-todo-render
calendar-antialias organizer-motion source-boundaries private-messages ui-integrity
'@ -split '\s+'
$privateDesktop = @'
taskbar-visibility dock-tray_host dock-window-isolated dock-application-layer dock-context-menu dock-startup-recovery dock-popup-drag dock-game-win dock-manager-compat launchpad-diagnostics dock-interaction launchpad-collection
dynamic-island island-reminder-history island-animation-updates island-content-motion island-notification-session
'@ -split '\s+'
$releaseExtra = @'
application-settings-protocol application-settings-service application-settings-update
application-settings-file application-settings-session application-settings-installer taskbar-runtime
taskbar-session taskbar-payload taskbar-frameworks taskbar-pinned-payload window-layer-policy
island-notification-audio island-browser-overlay material-capture-permission
material-capture-permission-session diagnostic-job-session desktop-service-lifecycle music-material-menu
diagnostics-collector installer-shutdown music-online_lyrics music-online_provider music-desktop_controls
music-desktop_session organizer-drop-target widget-menu-font widget-typography direct-write-text
organizer-icons organizer-display-restore organizer-cold-icons weather-view weather-preferences
weather-backend weather-places weather-worker weather-location weather-timezone weather-http weather-provider
weather performance-metrics performance-view spectrum-capture native-smoke service-container
calendar-todo-editor todo-sheet-native todo-session calendar-todo-view windows-local-time window-service
glass-service widget-service resource-snapshot shell-activation application-tray-menu compatible-material
material-presentation-recovery material-capture-retirement material-capture-compatibility message-router
webview-host local-settings-file-store page_bridge original_window_layout screen_fit webview-lifecycle
almanac-view acrylic-background display-layout-memory widget-display-restore native-widget-material-hit
native-widget-desktop-level material-shader material-studio-shader window-ids widget-session-common
diagnostic-operations diagnostic-report diagnostic-storage-bounds todo-board timer-widgets
'@ -split '\s+'
$excluded = [ordered]@{
    'live-desktop-pointer' = @'
dock-window webview-island-release organizer-session native-calendar-window webview-page-window
native-widget-drag-release
'@ -split '\s+'
    'hardware-or-network' = @'
spectrum-session performance-runtime
'@ -split '\s+'
    'slow-benchmark' = @'
widget-layer-stress
'@ -split '\s+'
    'live-desktop-window' = @'
desktop-taskbar desktop-dock-settings desktop-dock-apps-status desktop-dock-acrylic desktop-dock-summon dock-system-items
dynamic-island-glass desktop-dynamic-island desktop-island-notifications desktop-icons-windows
desktop-icons-runtime desktop-icons-session desktop-icons-persistence desktop-icons-manager widget-menu-native
direct-write-edit direct-write-tooltip organizer-desktop organizer-icon-host organizer-instance-selection
organizer-editor-material organizer-selection-dismiss organizer-delete-confirmation
organizer-shell-context-menu organizer-large-collection organizer-collapse desktop-organizer
desktop-organizer-narrow-state desktop-organizer-instances-merged desktop-organizer-instances-split
weather-session desktop-weather performance-session local_reminder_runtime reminder_presenter
calendar-todo-window calendar-todo-session calendar-todo-text calendar-todo-material clock-interaction
clock-reset calendar-session desktop-performance native-material desktop-reminder desktop-application
native-home-window webview-application-commands interface-scale-window native-clock-window
clock-application-lifecycle today-todo-session desktop-today-todo widget-instances almanac-session
native-widget-window desktop-almanac moments organizer-drag-target
'@ -split '\s+'
}
$node = @'
application-settings behavior compact-snapshot component-defaults component-settings-commands
component-settings-controls desktop-beauty-home device-battery diagnostics dock dynamic-island
expanded-widgets feature-state glass-settings-protocol halodesk-ui island-almanac island-notifications
island-preview-controller island-tools localization lume-modal motif-score music native-almanac
native-calendar native-clock native-desktop-icons native-organizer native-performance native-spectrum
native-system-settings native-today-todo native-weather notice page-bridge-protocol release-version
settings-page-controller smooth-selection startup titlebar-visibility todo-board-performance
ui-staging window-interaction
'@ -split '\s+'
$nativeNames = @(
    if ($Suite -in 'Quick','Native','All','Release') { $core }
    if ($Suite -in 'Isolated','All','Release') { $privateDesktop }
    if ($isRelease) { $releaseExtra }
    if ($Suite -eq 'Dock') { ($core + $privateDesktop) -match '^(dock|launchpad)-' }
    if ($Suite -eq 'Tray') { 'panel-wireless'; 'panel-usage'; 'panel-antigravity'; 'panel-shortcut'; 'panel-start'; 'dock-model'; 'dock-quick_panel'; 'dock-tray_host'; 'taskbar-port'; 'page_bridge' }
    if ($Suite -eq 'Island') { ($core + $privateDesktop) -match '^(dynamic-)?island-' }
    if ($Suite -eq 'Pointer') { 'dock-window'; 'webview-island-release' }
) | ForEach-Object { if ($_ -eq "native-smoke") { "lume-$_" } else { "lume-$_-test" } }
$receiver = 'lume-island-notification-receiver-test'
$repeatReceiver = $Suite -in 'Island','All','Release'
# The old wallpaper HomeHero carousel and thumbnail preheater were retired.
$retiredBrowser = @('tests/home-warmup-browser.test.js')
$uiFiles = @(
    if ($isRelease) {
        Get-ChildItem -LiteralPath "$ui/tests" -File -Filter '*.test.js' |
            Where-Object Name -NotLike '*-motion-browser.test.js' | ForEach-Object { "tests/$($_.Name)" } |
            Where-Object { $_ -notin $retiredBrowser }
    }
    if ($Suite -in 'Quick','UI','All') { $node | ForEach-Object { "tests/$_.test.js" } }
)
$motionFiles = @(
    if ($Suite -in 'Motion','All','Release') {
        'tests/interaction-motion-browser.test.js'
        'tests/switch-dropdown-motion-browser.test.js'
    }
)
$expected = @($nativeNames)
if ($repeatReceiver) { $expected += $receiver }
$classification = [ordered]@{}
foreach ($key in $excluded.Keys) {
    $classification[$key] = @($excluded[$key] | ForEach-Object { "lume-$_-test" })
}
$excludedNames = @($classification.Values | ForEach-Object { $_ })
$known = $expected + $excludedNames
function Get-HaloAudit([string[]]$Registered) {
    if (($known | Sort-Object -Unique).Count -ne $known.Count) { throw 'Duplicate CTest classification' }
    $classification['unclassified'] = @($Registered | Where-Object { $_ -notin $known })
    return [ordered]@{
        registered = $Registered.Count
        selected = @($Registered | Where-Object { $_ -in $expected }).Count
        missing = @($known | Where-Object { $_ -notin $Registered })
        excluded = $classification
        retiredBrowser = $retiredBrowser
        executed = 0
    }
}
if ($List) {
    if ($isRelease) {
        $registered = if ($InventoryFile) {
            (Get-Content -LiteralPath $InventoryFile -Raw | ConvertFrom-Json).tests.name
        } elseif (Test-Path -LiteralPath "$release/CTestTestfile.cmake") {
            (& ctest --test-dir $release --show-only=json-v1 | ConvertFrom-Json).tests.name
            if ($LASTEXITCODE) { throw 'CTest inventory failed' }
        } else {
            Write-Host 'Static plan only. No local CTest build.'
            $known
        }
        $audit = Get-HaloAudit $registered
        "safe_quiet=$($audit.selected) total_registered=$($audit.registered)"
        foreach ($key in $classification.Keys) { "$key=$($classification[$key].Count) $($classification[$key] -join ' ')" }
        "retired-browser=$($retiredBrowser -join ', ')"
        if ($audit.missing) { "missing=$($audit.missing -join ' ')" }
        'rust offline locked / system-settings-dom / release-guide / installer-shutdown / ui-integrity-install'
    }
    $nativeNames
    if ($repeatReceiver) { $receiver }
    $uiFiles
    $motionFiles
    return
}

$logDir = Join-Path $artifacts "quiet-tests\$(Get-Date -Format yyyyMMdd-HHmmss)-$PID"
$null = New-Item -Path $logDir -ItemType Directory -Force
Write-Host "测试记录 $logDir"
$failed = [Collections.Generic.List[string]]::new()
$results = [Collections.Generic.List[object]]::new()
$totalTimer = [Diagnostics.Stopwatch]::StartNew()
$executed = [Collections.Generic.HashSet[string]]::new()
$audit = $null
function Write-HaloReport {
    if (!$isRelease) {
        ConvertTo-Json -InputObject $results -Depth 5 | Set-Content -LiteralPath "$logDir\summary.json"
        return
    }
    if ($audit) { $audit.executed = $executed.Count }
    $seconds = [Math]::Round($totalTimer.Elapsed.TotalSeconds,2)
    [ordered]@{ suite=$Suite; seconds=$seconds; inventory=$audit; groups=$results; failures=$failed } |
        ConvertTo-Json -Depth 8 | Set-Content -LiteralPath "$logDir\summary.json"
    $table = @(
        '| Group | Passed | Failed | Skipped | Seconds | Exit | Log |'
        '|---|---:|---:|---:|---:|---:|---|'
        foreach ($r in $results) {
            "| $($r.group) | $($r.counts.passed) | $($r.counts.failed) | $($r.counts.skipped) | $($r.seconds) | $($r.exitCode) | [$($r.group)]($($r.group).log) |"
        }
    )
    $summary = "CTest $($executed.Count)/$($audit.registered) executed, $seconds s total"
    @(
        '# HaloDesk Release'
        ''
        $summary
        ''
        $table
        ''
        '## Failures'
        foreach ($failure in $failed) { "- $failure" }
        foreach ($r in $results) {
            foreach ($test in $r.failures) { "- $test [$($r.group)]($($r.group).log)" }
        }
        if ($audit) {
            '## retired-browser'
            foreach ($file in $retiredBrowser) { "- $file (retired wallpaper carousel)" }
            if ($audit.missing) { "Missing registrations $($audit.missing -join ', ')" }
            foreach ($key in $classification.Keys) {
                "## $key ($($classification[$key].Count))"
                foreach ($test in $classification[$key]) { "- $test" }
            }
        }
    ) | Set-Content -LiteralPath "$logDir\report.md"
    Write-Host ($table -join [Environment]::NewLine)
    Write-Host "$summary  $logDir\report.md"
}
$groupOrder = 'native','receiver','rust','ui','dom','browser','motion','guide','shutdown','integrity'
$testLine = '^\s*(?:\d+/\d+\s+)?Test\s+#(\d+):\s+(\S+?)\s*\.{3,}\s*(Passed\b|\**Skipped\b|Not Run\b|(?:Exit code .*?)?\*\*\*.*)'
function Complete-HaloGroup($Run) {
    $Name = $Run.Name
    $log = $Run.Log
    $code = $Run.Code
    $seconds = [Math]::Round($Run.Timer.Elapsed.TotalSeconds, 2)
    $counts = [ordered]@{ passed = 0; failed = 0; skipped = 0 }
    $errors = [Collections.Generic.List[string]]::new()
    foreach ($line in Get-Content -LiteralPath $log) {
        if ($Run.Total) {
            if ($line -match $testLine) {
                $test = $Matches[2]
                $status = $Matches[3]
                if ($status -eq 'Passed') { $counts.passed++ }
                elseif ($status -like '*Skipped*') { $counts.skipped++ }
                else { $counts.failed++; $errors.Add($test) }
                if ($status -notmatch 'Skipped|Not Run|Disabled') { $null = $executed.Add($test) }
            }
        } elseif ($Name -eq 'rust') {
            if ($line -match 'test result: .*?(\d+) passed; (\d+) failed; (\d+) ignored') {
                $counts.passed += [int]$Matches[1]
                $counts.failed += [int]$Matches[2]
                $counts.skipped += [int]$Matches[3]
            } elseif ($line -match '^test (.+) \.\.\. FAILED') { $errors.Add($Matches[1]) }
        } elseif ($line -match '^[ℹ#]\s+(pass|fail|skipped)\s+(\d+)') {
            $field = @{ pass='passed'; fail='failed'; skipped='skipped' }[$Matches[1]]
            $counts[$field] = [int]$Matches[2]
        } elseif ($line -match '^\s*(?:✖ |not ok \d+ - )(.+)$') {
            # Node repeats the same failures after its summary.
            if ($Matches[1] -ne 'failing tests:' -and !$errors.Contains($Matches[1])) { $errors.Add($Matches[1]) }
        }
    }
    if ($code -eq 0 -and $Name -in 'dom','guide','shutdown','integrity') { $counts.passed = 1 }
    if ($code -eq 0 -and (($isRelease -and !$counts.passed) -or
        ($Run.Total -and ($counts.passed + $counts.skipped -ne $Run.Total -or $counts.failed)) -or
        ($Name -eq 'receiver' -and $counts.passed -ne 3))) {
        $code = 1
        $errors.Add("$Name incomplete test results")
    }
    if ($code -ne 0) {
        if (!$counts.failed) { $counts.failed = 1 }
        if (!$errors.Count) { $errors.Add($Name) }
        $failed.Add($Name)
    }
    $index = @($results | Where-Object { $groupOrder.IndexOf($_.group) -lt $groupOrder.IndexOf($Name) }).Count
    $results.Insert($index,[pscustomobject]@{ group=$Name; exitCode=$code; seconds=$seconds; counts=$counts; failures=$errors; log=$log })
    $status = if ($code) { 'FAIL' } else { 'DONE' }
    $total = $counts.passed + $counts.failed + $counts.skipped
    Write-Host "[$status] $Name $($counts.passed)/$total ($seconds s)  failed=$($counts.failed) skipped=$($counts.skipped)"
    if (!$isRelease) { Write-HaloReport }
    if ($code -ne 0) { Get-Content -LiteralPath $log -Tail 35 | Out-Host }
}

function New-HaloCommand([string]$Program, [string[]]$Arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new($Program)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.WorkingDirectory = $PWD.ProviderPath
    $info.RedirectStandardOutput = $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = $info.StandardErrorEncoding = [Text.Encoding]::UTF8
    $null = $info.Environment # Snapshot this group's browser flags and output paths before launching siblings.
    foreach ($arg in $Arguments) { $info.ArgumentList.Add($arg) }
    return $info
}

function Show-HaloProgress($Run, [string]$Line) {
    if ($Line) {
        if ($Line -match $testLine) { $Run.Done++ }
        elseif ($Line -notmatch '^\s*Start\s+(\d+):\s+(\S+)') { return }
        $Run.Label = "#$($Matches[1]) $($Matches[2])"
    } elseif (!$Run.Label -or [Console]::IsOutputRedirected -or $Run.Timer.ElapsedMilliseconds -lt $Run.NextRefresh) {
        return
    }
    $Run.NextRefresh = $Run.Timer.ElapsedMilliseconds + 1000
    $fraction = $Run.Done / $Run.Total
    $filled = [Math]::Min(16,[int][Math]::Floor(16 * $fraction))
    $bar = '█' * $filled + '░' * (16 - $filled)
    $text = '[{0}] {1}/{2} ({3:P0}) | {4} {5:F1}s | {6}' -f $bar,$Run.Done,$Run.Total,$fraction,$Run.Name,$Run.Timer.Elapsed.TotalSeconds,$Run.Label
    if ([Console]::IsOutputRedirected -or [Console]::WindowWidth -lt 40) { Write-Host $text }
    else {
        $width = [Math]::Min([Console]::WindowWidth - 1,120)
        Write-Host -NoNewline ("`r" + $text.PadRight($width).Substring(0,$width))
    }
}

# Each group owns one log and at most one child. Drain both pipes asynchronously
# so a verbose failure cannot stall a sibling, and never share CTest's Testing tree.
function Invoke-HaloBatch($Plan) {
    $runs = [Collections.Generic.List[object]]::new()
    try {
        foreach ($name in $Plan.Keys) {
            $log = Join-Path $logDir "$name.log"
            $total = switch ($name) { native { $nativeNames.Count } receiver { 3 } default { 0 } }
            Write-Host "[RUN] $name"
            $runs.Add(@{ Name=$name; Commands=@($Plan[$name]); Index=0; Process=$null; Code=0
                Timer=[Diagnostics.Stopwatch]::StartNew(); Total=$total; Done=0; Log=$log
                Writer=[IO.StreamWriter]::new($log,$false,[Text.UTF8Encoding]::new($false)) })
        }
        while ($runs.Count) {
            foreach ($run in $runs.ToArray()) {
                if (!$run.Process -and $run.Index -lt $run.Commands.Count) {
                    $info = $run.Commands[$run.Index++]
                    try {
                        $run.Process = [Diagnostics.Process]::Start($info)
                    } catch {
                        $run.Writer.WriteLine($_.Exception.Message)
                        $run.Code = 1
                        continue
                    }
                    $run.Read = $run.Process.StandardOutput.ReadLineAsync()
                    $run.Err = $run.Process.StandardError.ReadToEndAsync()
                }
                if ($run.Process) {
                    while ($run.Read -and $run.Read.IsCompleted) {
                        $line = $run.Read.GetAwaiter().GetResult()
                        if ($null -eq $line) { $run.Read = $null; break }
                        $run.Writer.WriteLine($line)
                        if ($run.Total) { Show-HaloProgress $run $line }
                        $run.Read = $run.Process.StandardOutput.ReadLineAsync()
                    }
                    $run.Writer.Flush()
                    if ($run.Total) { Show-HaloProgress $run }
                    if ($run.Read -or !$run.Err.IsCompleted -or !$run.Process.HasExited) { continue }
                    $stderr = $run.Err.GetAwaiter().GetResult()
                    if ($stderr) { $run.Writer.WriteLine($stderr) }
                    if ($run.Process.ExitCode -and !$run.Code) { $run.Code = $run.Process.ExitCode }
                    $run.Process.Dispose()
                    $run.Process = $null
                    if ($run.Index -lt $run.Commands.Count) { continue }
                }
                $run.Writer.Dispose()
                $null = $runs.Remove($run)
                if (![Console]::IsOutputRedirected) { Write-Host }
                Complete-HaloGroup $run
            }
            if ($runs.Count) { Start-Sleep -Milliseconds 40 }
        }
    } finally {
        foreach ($run in $runs) {
            $run.Writer.Dispose()
            if ($run.Process) {
                if (!$run.Process.HasExited) { $run.Process.Kill($true) }
                $run.Process.Dispose()
            }
        }
    }
}

function Invoke-HaloTestGroup([string]$Name, [string]$Program, [string[]]$Arguments) {
    Invoke-HaloBatch @{ $Name = New-HaloCommand $Program $Arguments }
}

function Assert-HaloCacheOwner([string]$CacheFile) {
    $homeLine = Select-String -LiteralPath $CacheFile -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$'
    if (!$homeLine -or (Resolve-HaloPath $homeLine.Matches[0].Groups[1].Value) -ne $source) {
        throw '构建目录属于其他工作区，已停止。'
    }
}

function Assert-HaloReleaseCommands($Tests) {
    # Shared executables can default to live input. Approve only the reviewed mode.
    $modes = @{
        'taskbar-early-shutdown' = 'taskbar-runtime','--early-shutdown-only'
        'dock-window-isolated' = 'dock-window','--isolated'
        'launchpad-diagnostics' = 'dock-context-menu','--drag-diagnostics'
        'dock-startup-recovery' = 'dock-context-menu','--startup-recovery'
        'dock-popup-drag' = 'dock-context-menu','--popup-drag'
        'dock-game-win' = 'dock-context-menu','--game-win'
        'dock-manager-compat' = 'dock-context-menu','--manager-compat'
        'island-reminder-history' = 'dynamic-island','--reminder-history-only'
        'island-browser-overlay' = 'dynamic-island','--browser-overlay-only'
        'organizer-display-restore' = 'organizer-session','--display-restore'
        'organizer-cold-icons' = 'organizer-session','--cold-icons'
        'native-widget-material-hit' = 'native-widget-window','--material-hit'
        'native-widget-desktop-level' = 'native-widget-window','--desktop-level'
        'taskbar-pinned-payload' = 'taskbar-payload',"$source\vendor\taskbar-runtime\2026.1"
        'installer-shutdown' = 'installer-shutdown',"$release\HaloDeskSetupShutdown.exe"
        'island-notification-audio' = 'island-notification-audio',"$release\ui\assets\notifications\off-work-squidward.wav"
    }
    foreach ($test in $Tests) {
        if ($test.name -notin $expected) { continue }
        $command = $test.command
        $id = $test.name -replace '^lume-|(-test)$',''
        $exe = "$($test.name).exe"
        $argument = $null
        if ($modes.ContainsKey($id)) {
            $exe = "lume-$($modes[$id][0])-test.exe"
            $argument = $modes[$id][1]
        } elseif ($id -like 'application-settings-*') {
            $argument = "$artifacts\application-settings-tests"
        } elseif ($id -eq 'source-boundaries') {
            $exe = 'node.exe'
            $argument = "$source\tests\scripts\source-boundaries-test.mjs"
        }
        if (!$command -or [IO.Path]::GetFileName($command[0]) -ne $exe -or
            ($exe -ne 'node.exe' -and [IO.Path]::GetDirectoryName($command[0]) -notin @($release,"$release\tests\unit")) -or
            $command.Count -ne (1 + [int][bool]$argument) -or
            ($argument -like '--*' -and $command[1] -cne $argument) -or
            ($argument -and $argument -notlike '--*' -and (Resolve-HaloPath $command[1]) -ne (Resolve-HaloPath $argument))) {
            throw "Unaudited CTest command for $($test.name) $command"
        }
    }
}

function New-HaloCTest([string[]]$Names, [int]$Jobs, [string]$Directory = $release) {
    if (!$Names.Count) { return }
    $pattern = '^(' + (($Names | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
    New-HaloCommand ctest @('--test-dir',$Directory,'--no-tests=error','--output-on-failure','-j',$Jobs,'-R',$pattern)
}

function New-HaloNativePlan {
    if ($Serial -or $Suite -eq 'Pointer') { New-HaloCTest $nativeNames 1; return }
    # Only reviewed CPU/read-only tests get the wider pool. Files, registry,
    # timed waits, live ports and all Release-only additions default to serial.
    $parallel = @'
panel-wireless panel-usage panel-antigravity panel-shortcut dock-model dock-reflection launchpad-wheel
island-notification-preferences island-shape-mask island-almanac organizer-model organizer-interaction
desktop-icons-policy taskbar-controller device-battery-model music-model home-screen-model json-settings-codec
widget-preferences calendar-model lunar-calendar almanac calendar-settings calendar-controller calendar-page-state
calendar-preferences-codec calendar-todo-draft todo-core clock-controller widget-canvas icon-art
calendar-layout calendar-todo-form_layout calendar-todo-render calendar-antialias organizer-motion source-boundaries private-messages
'@ -split '\s+' | ForEach-Object { "lume-$_-test" }
    $desktopNames = $privateDesktop | ForEach-Object { "lume-$_-test" }
    $desktop = @($nativeNames | Where-Object { $_ -in $desktopNames })
    $coreJobs = [Math]::Min(8,[Math]::Max(2,[int][Math]::Floor([Environment]::ProcessorCount / 2)))
    New-HaloCTest @($nativeNames | Where-Object { $_ -in $parallel }) $coreJobs
    New-HaloCTest @($nativeNames | Where-Object { $_ -notin $parallel -and $_ -notin $desktopNames }) 1
    if ($desktop.Count -lt 2) { New-HaloCTest $desktop 1; return }

    # The generated unit registrations mark even PID-scoped private desktops
    # RUN_SERIAL. Override only those names in a run-local CTest view, keeping
    # commands, timeouts and working directory. Shared executable modes must
    # never overlap (history/full island and diagnostics/context menu).
    # Keep the frame-sensitive island captures apart from each other as well.
    $dir = Join-Path $logDir 'desktop'
    $null = New-Item -ItemType Directory -Path $dir
    $unit = (Join-Path $release 'tests/unit').Replace('\','/')
    $cost = @{ 'dock-window-isolated'=58; 'dynamic-island'=56; 'dock-interaction'=30; 'dock-tray_host'=26
        'dock-context-menu'=24; 'island-content-motion'=13; 'island-animation-updates'=13; 'launchpad-collection'=7 }
    $tests = @($inventory.tests | Where-Object name -in $desktop)
    Assert-HaloReleaseCommands $tests
    @(
        "include([==[$unit/CTestTestfile.cmake]==])"
        foreach ($test in $tests) {
            $id = $test.name -replace '^lume-|(-test)$',''
            $weight = [Math]::Max(1,[int]$cost[$id])
            $lock = if ($id -match '^(dynamic-)?island-?') { 'island' }
                    else { [IO.Path]::GetFileNameWithoutExtension($test.command[0]) }
            $work = ($test.properties | Where-Object name -eq WORKING_DIRECTORY).value
            if (!$work -or (Resolve-HaloPath $work) -ne (Resolve-HaloPath $unit)) { throw "Unexpected desktop test directory: $work" }
            "set_tests_properties($($test.name) PROPERTIES RUN_SERIAL FALSE COST $weight RESOURCE_LOCK $lock WORKING_DIRECTORY [==[$work]==])"
        }
    ) | Set-Content -LiteralPath "$dir/CTestTestfile.cmake"
    $desktopJobs = if ([Environment]::ProcessorCount -ge 8) { 3 } else { 2 }
    New-HaloCTest $desktop $desktopJobs $dir
}

function Invoke-HaloRust {
    # Match test-smooth.ps1 when started outside the VS developer shell.
    if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
        if (Test-Path -LiteralPath $vswhere) {
            $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
            if ($vs) {
                & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation *> "$logDir\vs.log"
            }
        }
    }
    $dependencies = Join-Path $artifacts 'dependencies'
    $cargo = Get-ChildItem -Path "$dependencies\rust-*\bin\cargo.exe" -File -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1
    if ($cargo) {
        $env:PATH = "$($cargo.DirectoryName);$env:PATH"
        $env:RUSTC = Join-Path $cargo.DirectoryName 'rustc.exe'
    }
    if (Test-Path -LiteralPath "$dependencies\cargo-home") { $env:CARGO_HOME = "$dependencies\cargo-home" }
    $env:CARGO_TARGET_DIR = "$logDir\cargo-target"
    $env:RUSTFLAGS = '-Ctarget-feature=+crt-static'
    Invoke-HaloTestGroup rust cargo @('test','--release','--offline','--locked',
        '--manifest-path',"$source\platform\windows\control_center\rust\Cargo.toml",'--target','x86_64-pc-windows-msvc')
}

$variables = @('LUME_UI_BROWSER_TESTS','LUME_JSDOM_PATH','LUME_UI_PAYLOAD_ROOT',
    'LUME_MOTION_BROWSER_OUTPUT','LUME_SWITCH_BROWSER_OUTPUT','LUME_BROWSER_EXECUTABLE',
    'LUME_COLLECTION_PREVIEW','LUME_DOCK_PREVIEW_BMP','LUME_DOCK_COLLECTION_PREVIEW',
    'LUME_ISLAND_CONTENT_FRAMES','LUME_DOCK_HOLD_MS','LUME_CALENDAR_TODO_PROBE_OUTPUT',
    'LUME_TEST_LAYER_CHECKPOINT','LUME_ISLAND_PREVIEW_SAMPLES','LUME_ISLAND_PREVIEW_WALLPAPER',
    'CTEST_OUTPUT_ON_FAILURE')
if ($isRelease) {
    # Do not inherit paths that redirect diagnostics, previews or verification
    # to an installed application or a previous run's output.
    $variables += @('LUME_SELF_CHECK_INSTALL','LUME_KEEP_REPORT','LUME_MATERIAL_DIAGNOSTIC_LOG',
        'LUME_TODO_TRACE','LUME_ORGANIZER_TRACE','LUME_WIDGET_DRAG_TRACE','LUME_WIDGET_LAYER_TRACE',
        'LUME_DOCK_RESET_ONLY','LUME_DOCK_SUMMON_ONLY','LUME_STABILITY_UI_ROOT','LUME_UI_SCREENSHOT_DIR',
        'LUME_DOCK_BROWSER_OUTPUT','LUME_ISLAND_BROWSER_OUTPUT','LUME_ORGANIZER_BROWSER_OUTPUT',
        'LUME_RESET_BROWSER_OUTPUT','LUME_SETTINGS_CHOICE_OUTPUT','LUME_STABILITY_BROWSER_OUTPUT',
        'LUME_SURFACE_BROWSER_OUTPUT','LUME_TOOLS_ENTRY_BROWSER_OUTPUT')
}
$saved = @{}
if ($isRelease) {
    foreach ($key in 'PATH','CARGO_HOME','CARGO_TARGET_DIR','RUSTC','RUSTFLAGS') {
        $saved[$key] = [Environment]::GetEnvironmentVariable($key,'Process')
    }
}
foreach ($key in $variables) {
    $saved[$key] = [Environment]::GetEnvironmentVariable($key, 'Process')
    # Newer PowerShell can leave an empty variable visible to GetEnvironmentVariableW.
    if (Test-Path -LiteralPath "Env:$key") { Remove-Item -LiteralPath "Env:$key" }
}
Push-Location -LiteralPath $source
try {
    $cache = Join-Path $release 'CMakeCache.txt'
    if ($Build -and (Test-Path -LiteralPath $cache)) { Assert-HaloCacheOwner $cache }
    if ($Build) {
        & cmake --preset windows-release -B $release
        if ($LASTEXITCODE) { throw 'CMake 配置失败' }
        & chcp.com 65001 | Out-Null
        & cmake --build $release --clean-first --parallel 10
        if ($LASTEXITCODE) { throw 'Release 构建失败' }
    }
    $plan = [ordered]@{}
    if ($nativeNames) {
        if (!(Test-Path -LiteralPath $cache)) { throw '缺少本工作区的 Release 构建，请使用 -Build。' }
        Assert-HaloCacheOwner $cache
        $inventory = & ctest --test-dir $release --show-only=json-v1 | ConvertFrom-Json
        if ($LASTEXITCODE) { throw '读取 CTest 清单失败' }
        if ($isRelease) {
            $audit = Get-HaloAudit $inventory.tests.name
            if ($classification.unclassified -or $audit.missing) {
                $failed.Add('inventory')
                Write-Warning "unclassified=$($classification.unclassified -join ', ') missing=$($audit.missing -join ', ')"
            }
            Assert-HaloReleaseCommands $inventory.tests
            # These programs have live desktop defaults in older builds.
            foreach ($test in $inventory.tests | Where-Object name -in @(
                'lume-organizer-display-restore-test','lume-organizer-cold-icons-test',
                'lume-native-widget-material-hit-test','lume-native-widget-desktop-level-test')) {
                $image = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($test.command[0]))
                if (!$image.Contains($test.command[1])) { throw "Missing isolated mode for $($test.name)" }
            }
        }
        $missing = $expected | Where-Object { $_ -notin $inventory.tests.name }
        if ($missing) { throw "以下用例未注册，请重新构建后再测 $($missing -join ', ')" }
        if ('lume-dock-window-isolated-test' -in $nativeNames) {
            $dock = ($inventory.tests | Where-Object name -eq 'lume-dock-window-isolated-test').command
            # An old binary may ignore --isolated and run its live input path.
            if ($dock.Count -ne 2 -or $dock[1] -cne '--isolated' -or
                $dock[0] -ne (Join-Path $release 'lume-dock-window-test.exe').Replace('\','/') -or
                !(Test-Path -LiteralPath $dock[0] -PathType Leaf) -or
                ![Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($dock[0])).Contains('--isolated-child')) {
                throw 'Dock 测试无法确认隔离参数或程序版本，已停止。请重新构建本工作区。'
            }
        }
        if ($Suite -eq 'Pointer') { Write-Warning '正在运行真实桌面测试，期间会使用鼠标并切换焦点。' }
        $plan.native = @(New-HaloNativePlan)
        if ($repeatReceiver) {
            $receiverCommand = New-HaloCommand ctest @('--test-dir',$release,'--no-tests=error',
                '--output-on-failure','-j','1','--repeat','until-fail:3','-R',('^' + $receiver + '$'))
        }
    }
    Set-Location -LiteralPath $ui
    $browserFiles = @()
    if ($uiFiles.Count) {
        $env:LUME_UI_BROWSER_TESTS = '0'
        if ($Suite -in 'UI','All','Release') {
            # Opt in per file for active real-browser suites. Legacy login and
            # wallpaper quota browser skips have been retired from the UI suite.
            $browserFiles = @('tests/glass-settings-protocol.test.js','tests/titlebar-visibility.test.js')
            if ($isRelease) {
                $browserFiles += @($uiFiles -like '*-browser.test.js')
                if ('tests/component-settings-browser.test.js' -notin $browserFiles) {
                    throw 'Missing component settings browser suite'
                }
            }
            $uiFiles = $uiFiles | Where-Object { $_ -notin $browserFiles }
        }
        $jsdom = Join-Path $artifacts 'ui-test-deps\node_modules\jsdom\lib\api.js'
        if (Test-Path -LiteralPath $jsdom) { $env:LUME_JSDOM_PATH = $jsdom }
        elseif ($saved.LUME_JSDOM_PATH) { $env:LUME_JSDOM_PATH = $saved.LUME_JSDOM_PATH }
        else { Write-Warning '未找到本地 jsdom，依赖它的 DOM 用例将跳过。' }
        $nodeOptions = @('--test')
        if (!$Serial -and $Suite -in 'All','Release') { $nodeOptions += "--test-concurrency=$([Math]::Min(8,[Environment]::ProcessorCount))" }
        $plan.ui = New-HaloCommand node ($nodeOptions + $uiFiles)
        if ($isRelease -and (Test-Path -LiteralPath 'tests/system-settings-dom.mjs')) {
            $plan.dom = New-HaloCommand node @('tests/system-settings-dom.mjs')
        }
    }
    if ($browserFiles.Count -or $motionFiles.Count) {
        $env:LUME_UI_BROWSER_TESTS = '1'
        if ($saved.LUME_BROWSER_EXECUTABLE) { $env:LUME_BROWSER_EXECUTABLE = $saved.LUME_BROWSER_EXECUTABLE }
    }
    if ($isRelease) {
        $env:LUME_SETTINGS_CHOICE_OUTPUT = "$logDir\settings-choice"
        foreach ($key in $variables -like '*_BROWSER_OUTPUT') {
            [Environment]::SetEnvironmentVariable($key, "$logDir\$key", 'Process')
        }
    }
    if ($browserFiles.Count) {
        $plan.browser = New-HaloCommand node (@('--test','--test-concurrency=1') + $browserFiles)
    }
    if ($motionFiles.Count) {
        $env:LUME_MOTION_BROWSER_OUTPUT = Join-Path $logDir 'motion'
        $env:LUME_SWITCH_BROWSER_OUTPUT = Join-Path $logDir 'switch'
        $plan.motion = New-HaloCommand node (@('--test','--test-concurrency=1') + $motionFiles)
    }
    Set-Location -LiteralPath $source
    $concurrent = !$Serial -and $Suite -in 'All','Release'
    if ($concurrent) {
        Invoke-HaloBatch $plan
    } elseif ($plan.native) {
        Invoke-HaloBatch @{ native=$plan.native }
    }
    # The receiver measures attention windows on the wall clock. Give all
    # three repetitions exclusive use of the machine after the batch drains.
    if ($repeatReceiver) { Invoke-HaloBatch @{ receiver=$receiverCommand } }
    if ($isRelease) {
        if ($executed.Count -ne $audit.selected) { $failed.Add('incomplete CTest execution') }
        Invoke-HaloRust
    }
    Set-Location -LiteralPath $ui
    if (!$concurrent) {
        foreach ($name in $plan.Keys) {
            if ($name -ne 'native') { Invoke-HaloBatch @{ $name=$plan[$name] } }
        }
    }
    if ($isRelease) {
        $scripts = "$source\tests\scripts"
        if (Test-Path -LiteralPath "$scripts\release-guide-check.mjs") {
            Invoke-HaloTestGroup guide node @("$scripts\release-guide-check.mjs","$release\ui")
        }
        Invoke-HaloTestGroup shutdown pwsh @('-NoProfile','-File',"$scripts\verify-installer-shutdown.ps1",
            '-BuildDirectory',$release,'-OutputDirectory',"$logDir\shutdown")
        Invoke-HaloTestGroup integrity pwsh @('-NoProfile','-File',"$scripts\ui-integrity-install-test.ps1",
            '-BuildDirectory',$release,'-OutputDirectory',"$logDir\integrity")
    }
} catch {
    if ($isRelease) { $failed.Add($_.Exception.Message) }
    throw
} finally {
    Pop-Location
    foreach ($key in $saved.Keys) {
        if ($null -ne $saved[$key]) { [Environment]::SetEnvironmentVariable($key, $saved[$key], 'Process') }
        elseif (Test-Path -LiteralPath "Env:$key") { Remove-Item -LiteralPath "Env:$key" }
    }
    if ($isRelease) { Write-HaloReport }
}
if ($failed.Count) { throw "测试未通过 $($failed -join ', ')。日志保存在 $logDir" }
Write-Host "测试通过 $Suite"
