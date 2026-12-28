#requires -Version 7.2
<#
.SYNOPSIS
  从任意目录运行当前工作区的安静回归测试。默认运行离屏原生测试与 Node 测试。
.EXAMPLE
  pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1
.EXAMPLE
  pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite All -Build
.NOTES
  All 仅含已审核的用例。Isolated 使用用例自建的非活动桌面，UI 和 Motion 启动无头 Edge。
  Dock 和 Island 仅执行对应模块的原生与隔离桌面用例，适合改动后的局部回归。
  Tray 验证托盘收发、原始图标、拖动排序、原生切换协议和独立任务栏接口，不在当前桌面注册托盘。
  只有显式选择 -Suite Pointer 才执行会使用真实鼠标的两项测试，它们不包含在 All。
  -Build 需在 VS 2022 x64 开发环境中运行。日志与 summary.json 在 build-artifacts/quiet-tests 下。
#>
[CmdletBinding()]
param(
    [ValidateSet('Quick', 'Native', 'UI', 'Isolated', 'Motion', 'Dock', 'Island', 'Tray', 'All', 'Pointer')]
    [string]$Suite = 'Quick',
    [switch]$Build,
    [switch]$List
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$source = Split-Path -Parent $PSScriptRoot
$artifacts = Join-Path (Split-Path -Parent $source) 'build-artifacts'
$release = Join-Path $artifacts 'native-rebuild\release'
$ui = Join-Path $source 'ui'

# Positive lists only. "isolated" CTest labels alone do not rule out SendInput.
# Check both the entry point and its arguments before admitting a new test.
$core = @'
panel-wireless panel-usage panel-antigravity panel-shortcut panel-start frame-clock dock-model dock-reflection dock-quick_panel launchpad-wheel island-notification-preferences
island-reminder-scheduler island-shape-mask island-almanac organizer-model organizer-interaction
desktop-icons-policy desktop-icons-store taskbar-controller taskbar-store taskbar-port taskbar-early-shutdown device-battery-model
music-model home-screen-model settings-store json-settings-codec widget-preferences
calendar-model lunar-calendar almanac calendar-settings calendar-controller calendar-page-state
calendar-preferences-codec calendar-preferences-store calendar-preferences-file calendar-todo-draft
todo-core todo-repository todo-file reminder-ledger clock-controller external-lyrics widget-canvas
icon-art static-wallpaper-image calendar-layout calendar-todo-form_layout calendar-todo-render
calendar-antialias organizer-motion source-boundaries
'@ -split '\s+'
$privateDesktop = @'
taskbar-visibility dock-tray_host dock-window-isolated dock-application-layer dock-context-menu launchpad-diagnostics dock-interaction launchpad-collection
dynamic-island island-reminder-history island-animation-updates island-content-motion island-notification-session
'@ -split '\s+'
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
    if ($Suite -in 'Quick','Native','All') { $core }
    if ($Suite -in 'Isolated','All') { $privateDesktop }
    if ($Suite -eq 'Dock') { ($core + $privateDesktop) -match '^(dock|launchpad)-' }
    if ($Suite -eq 'Tray') { 'panel-wireless'; 'panel-usage'; 'panel-antigravity'; 'panel-shortcut'; 'panel-start'; 'dock-model'; 'dock-quick_panel'; 'dock-tray_host'; 'taskbar-port'; 'page_bridge' }
    if ($Suite -eq 'Island') { ($core + $privateDesktop) -match '^(dynamic-)?island-' }
    if ($Suite -eq 'Pointer') { 'dock-window'; 'webview-island-release' }
) | ForEach-Object { "lume-$_-test" }
$receiver = 'lume-island-notification-receiver-test'
$repeatReceiver = $Suite -in 'Island','All'
$uiFiles = @(
    if ($Suite -in 'Quick','UI','All') { $node | ForEach-Object { "tests/$_.test.js" } }
)
$motionFiles = @(
    if ($Suite -in 'Motion','All') {
        'tests/interaction-motion-browser.test.js'
        'tests/switch-dropdown-motion-browser.test.js'
    }
)
if ($List) {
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
function Invoke-HaloTestGroup([string]$Name, [string]$Program, [string[]]$Arguments) {
    $log = Join-Path $logDir "$Name.log"
    Write-Host "正在运行 $Name"
    $timer = [Diagnostics.Stopwatch]::StartNew()
    & $Program @Arguments *> $log
    $code = $LASTEXITCODE
    $seconds = [Math]::Round($timer.Elapsed.TotalSeconds, 2)
    $counts = [ordered]@{ passed = 0; failed = 0; skipped = 0 }
    foreach ($line in Get-Content -LiteralPath $log) {
        if ($Program -eq 'ctest') {
            # CTest can put ***Failed directly against the dot padding.
            if ($line -match 'Test\s+#\d+: .+\.{3,}\s*(?<result>Passed\b|\**Skipped\b|\*\*\*|Not Run\b)') {
                if ($Matches.result -eq 'Passed') { $counts.passed++ }
                elseif ($Matches.result -like '*Skipped') { $counts.skipped++ }
                else { $counts.failed++ }
            }
        } elseif ($line -match '^[ℹ#]\s+(pass|fail|skipped)\s+(\d+)') {
            $field = @{ pass='passed'; fail='failed'; skipped='skipped' }[$Matches[1]]
            $counts[$field] = [int]$Matches[2]
        }
    }
    $results.Add([pscustomobject]@{ group = $Name; exitCode = $code; seconds = $seconds; counts = $counts })
    ConvertTo-Json -InputObject $results -Depth 4 | Set-Content -LiteralPath (Join-Path $logDir 'summary.json')
    if ($code -ne 0) {
        $failed.Add($Name)
        Get-Content -LiteralPath $log -Tail 35
    } else {
        Get-Content -LiteralPath $log -Tail 10
    }
}

$variables = @('LUME_UI_BROWSER_TESTS','LUME_JSDOM_PATH','LUME_UI_PAYLOAD_ROOT',
    'LUME_MOTION_BROWSER_OUTPUT','LUME_SWITCH_BROWSER_OUTPUT','LUME_BROWSER_EXECUTABLE',
    'LUME_COLLECTION_PREVIEW','LUME_DOCK_PREVIEW_BMP','LUME_DOCK_COLLECTION_PREVIEW',
    'LUME_ISLAND_CONTENT_FRAMES','LUME_DOCK_HOLD_MS','LUME_CALENDAR_TODO_PROBE_OUTPUT',
    'LUME_TEST_LAYER_CHECKPOINT','LUME_ISLAND_PREVIEW_SAMPLES','LUME_ISLAND_PREVIEW_WALLPAPER',
    'CTEST_OUTPUT_ON_FAILURE')
$saved = @{}
foreach ($key in $variables) {
    $saved[$key] = [Environment]::GetEnvironmentVariable($key, 'Process')
    # Newer PowerShell can leave an empty variable visible to GetEnvironmentVariableW.
    if (Test-Path -LiteralPath "Env:$key") { Remove-Item -LiteralPath "Env:$key" }
}
Push-Location -LiteralPath $source
try {
    if ($Build) {
        & cmake --preset windows-release -B $release
        if ($LASTEXITCODE) { throw 'CMake 配置失败' }
        & chcp.com 65001 | Out-Null
        & cmake --build $release --clean-first --parallel 10
        if ($LASTEXITCODE) { throw 'Release 构建失败' }
    }
    if ($nativeNames) {
        $cache = Join-Path $release 'CMakeCache.txt'
        if (!(Test-Path -LiteralPath $cache)) { throw '缺少本工作区的 Release 构建，请使用 -Build。' }
        $homeLine = Select-String -LiteralPath $cache -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$'
        if (!$homeLine -or [IO.Path]::GetFullPath($homeLine.Matches[0].Groups[1].Value) -ne $source) {
            throw '构建目录属于其他工作区，已停止。'
        }
        $inventory = & ctest --test-dir $release --show-only=json-v1 | ConvertFrom-Json
        if ($LASTEXITCODE) { throw '读取 CTest 清单失败' }
        $expected = @($nativeNames)
        if ($repeatReceiver) { $expected += $receiver }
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
        $pattern = '^(' + (($nativeNames | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
        Invoke-HaloTestGroup 'native' ctest @('--test-dir',$release,'--no-tests=error',
            '--output-on-failure','-j','1','-R',$pattern)
        if ($repeatReceiver) {
            Invoke-HaloTestGroup 'receiver' ctest @('--test-dir',$release,'--no-tests=error',
                '--output-on-failure','-j','1','--repeat','until-fail:3','-R',('^' + $receiver + '$'))
        }
    }
    Set-Location -LiteralPath $ui
    $browserFiles = @()
    if ($uiFiles.Count) {
        $env:LUME_UI_BROWSER_TESTS = '0'
        if ($Suite -in 'UI','All') {
            # Opt in per file. The other two browser fixtures still require the retired
            # login and wallpaper quota protocols. Keep their Node tests in the run.
            $browserFiles = @('tests/glass-settings-protocol.test.js','tests/titlebar-visibility.test.js')
            $uiFiles = $uiFiles | Where-Object { $_ -notin $browserFiles }
            Write-Warning '旧登录和壁纸配额浏览器场景依赖已移除的协议，保留为两项跳过。'
        }
        $jsdom = Join-Path $artifacts 'ui-test-deps\node_modules\jsdom\lib\api.js'
        if (Test-Path -LiteralPath $jsdom) { $env:LUME_JSDOM_PATH = $jsdom }
        elseif ($saved.LUME_JSDOM_PATH) { $env:LUME_JSDOM_PATH = $saved.LUME_JSDOM_PATH }
        else { Write-Warning '未找到本地 jsdom，依赖它的 DOM 用例将跳过。' }
        Invoke-HaloTestGroup 'ui' node (@('--test') + $uiFiles)
    }
    if ($browserFiles.Count -or $motionFiles.Count) {
        $env:LUME_UI_BROWSER_TESTS = '1'
        if ($saved.LUME_BROWSER_EXECUTABLE) { $env:LUME_BROWSER_EXECUTABLE = $saved.LUME_BROWSER_EXECUTABLE }
    }
    if ($browserFiles.Count) {
        Invoke-HaloTestGroup 'browser' node (@('--test','--test-concurrency=1') + $browserFiles)
    }
    if ($motionFiles.Count) {
        $env:LUME_MOTION_BROWSER_OUTPUT = Join-Path $logDir 'motion'
        $env:LUME_SWITCH_BROWSER_OUTPUT = Join-Path $logDir 'switch'
        Invoke-HaloTestGroup 'motion' node (@('--test','--test-concurrency=1') + $motionFiles)
    }
} finally {
    Pop-Location
    foreach ($key in $variables) {
        if ($null -ne $saved[$key]) { [Environment]::SetEnvironmentVariable($key, $saved[$key], 'Process') }
        elseif (Test-Path -LiteralPath "Env:$key") { Remove-Item -LiteralPath "Env:$key" }
    }
}
if ($failed.Count) { throw "测试未通过 $($failed -join ', ')。日志保存在 $logDir" }
Write-Host "测试通过 $Suite"
