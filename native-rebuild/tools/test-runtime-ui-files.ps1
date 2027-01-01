#Requires -Version 7.2
# Helper for restore-test-runtime.ps1. The caller has already verified the
# source snapshot, checked the installation and rejected links in both trees.
function Get-HaloUiAssetPath([string]$Directory, [string]$Relative, [hashtable]$UiAssets) {
    if (!$UiAssets.ContainsKey($Relative) -or $Relative -notmatch '^ui(-recovery)?\\[^\\]' -or
        $Relative -match '(^|[\\/])(\.\.?|Data|Diagnostics)([\\/]|$)|\.json(\.|$)|[:/]' -or
        $UiAssets[$Relative] -notmatch '^[a-f0-9]{64}$') { throw "Not a managed UI asset $Relative" }
    $root = [IO.Path]::GetFullPath($Directory).TrimEnd('\')
    $path = [IO.Path]::GetFullPath($Relative, $root)
    if (!$path.StartsWith("$root\",[StringComparison]::OrdinalIgnoreCase)) {throw "Unsafe path $Relative"}
    $parent = [IO.DirectoryInfo]::new([IO.Path]::GetDirectoryName($path))
    while ($parent -and $parent.FullName.Length -ge $root.Length) {
        if (!$parent.Exists -or ($parent.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Missing or linked UI directory $Relative"
        }
        $parent = $parent.Parent
    }
    return $path
}
function Add-HaloUiAsset([string]$Directory, [string]$Relative, [hashtable]$UiAssets, [string]$InputFile) {
    $path = Get-HaloUiAssetPath $Directory $Relative $UiAssets
    if ((Get-FileHash -LiteralPath $InputFile -Algorithm SHA256).Hash -ne $UiAssets[$Relative]) {
        throw "UI source changed $Relative"
    }
    # An intervening file must never be overwritten or treated as ours on rollback.
    [IO.File]::Copy($InputFile, $path, $false)
}
function Undo-HaloUiAsset([string]$Directory, [string]$Relative, [hashtable]$UiAssets) {
    $path = Get-HaloUiAssetPath $Directory $Relative $UiAssets
    if (!(Test-Path -LiteralPath $path)) {return}
    $item = Get-Item -LiteralPath $path -Force
    if ($item.PSIsContainer -or $item.LinkType -or
        (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $UiAssets[$Relative]) {
        throw "Preserving changed UI asset $Relative"
    }
    Remove-Item -LiteralPath $path -ErrorAction Stop
}
