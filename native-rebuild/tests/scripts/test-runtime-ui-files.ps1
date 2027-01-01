#Requires -Version 7.2
# Exercise newly introduced UI files in a scratch directory only. No installed
# process, scheduled task or user settings are needed.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot\..\..\tools\test-runtime-ui-files.ps1"
$root = Join-Path ([IO.Path]::GetTempPath()) ('HaloDesk-ui-drill-' + [guid]::NewGuid().ToString('N'))
$sourceFile = Join-Path $root 'new.js'
$relativePaths = @('ui\new.js','ui-recovery\new.js')
$checks = 0
function Assert-UiDrill([bool]$Ok, [string]$Reason) {
    if (!$Ok) { throw $Reason }
    ++$script:checks
}
function Assert-UiRejection([scriptblock]$Action, [string]$Expected) {
    try { & $Action | Out-Null }
    catch {
        if ($_.Exception.Message -notmatch $Expected) { throw }
        ++$script:checks
        return
    }
    throw "Expected rejection $Expected"
}
try {
    [void][IO.Directory]::CreateDirectory((Join-Path $root 'ui'))
    [void][IO.Directory]::CreateDirectory((Join-Path $root 'ui-recovery'))
    Set-Content -LiteralPath $sourceFile -Value 'new module' -Encoding UTF8
    $hash = (Get-FileHash -LiteralPath $sourceFile).Hash
    $manifest = @{}
    foreach ($rel in $relativePaths) { $manifest[$rel] = $hash }
    foreach ($rel in $relativePaths) {
        $file = Get-HaloUiAssetPath $root $rel $manifest
        Assert-UiDrill (!(Test-Path -LiteralPath $file)) 'missing UI inventory'
        Add-HaloUiAsset $root $rel $manifest $sourceFile
        Assert-UiDrill ((Get-FileHash -LiteralPath $file).Hash -eq $hash) 'new UI module hash'
        Undo-HaloUiAsset $root $rel $manifest
        Undo-HaloUiAsset $root $rel $manifest
        Assert-UiDrill (!(Test-Path -LiteralPath $file)) 'rollback of a newly installed module'
        Set-Content -LiteralPath $file -Value 'created elsewhere' -NoNewline
        $refused = $false
        try { Add-HaloUiAsset $root $rel $manifest $sourceFile }
        catch [IO.IOException] { $refused = $true }
        Assert-UiDrill ($refused -and (Get-Content -LiteralPath $file -Raw) -eq 'created elsewhere') 'no clobber after preflight'
        Assert-UiRejection {Undo-HaloUiAsset $root $rel $manifest} 'Preserving changed'
        Assert-UiDrill ((Get-Content -LiteralPath $file -Raw) -eq 'created elsewhere') 'preserve an externally changed file'
    }
    Assert-UiRejection {Get-HaloUiAssetPath $root 'ui\not-in-snapshot.js' $manifest} 'Not a managed'
    foreach ($bad in @('ui\config.json','ui\config.JSON.bak','ui\..\other.js','ui\Data\settings.js',
                       'ui\Diagnostics\lume.log','HaloDesk.exe','ui\file.js:stream','ui\folder/other.js')) {
        $manifest[$bad] = $hash
        Assert-UiRejection {Get-HaloUiAssetPath $root $bad $manifest} 'Not a managed'
    }
    $manifest['ui\absent\new.js'] = $hash
    Assert-UiRejection {Get-HaloUiAssetPath $root 'ui\absent\new.js' $manifest} 'Missing or linked'
    Set-Content -LiteralPath $sourceFile -Value 'modified after verification'
    Assert-UiRejection {Add-HaloUiAsset $root 'ui\new.js' $manifest $sourceFile} 'UI source changed'
    Write-Output "Test runtime UI file checks: $checks passed"
} finally {
    foreach ($leaf in @('new.js') + $relativePaths) {
        $file = Join-Path $root $leaf
        if (Test-Path -LiteralPath $file -PathType Leaf) {Remove-Item -LiteralPath $file}
    }
    foreach ($dir in @((Join-Path $root 'ui'),(Join-Path $root 'ui-recovery'),$root)) {
        if ((Test-Path -LiteralPath $dir -PathType Container) -and !(Get-ChildItem -LiteralPath $dir -Force)) {
            Remove-Item -LiteralPath $dir
        }
    }
}