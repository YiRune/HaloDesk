param([string]$OutputDirectory,[string]$Iscc=$env:LUME_ISCC,[string]$BuildDirectory)
$ErrorActionPreference='Stop'
if(-not $OutputDirectory){throw 'Supply a dedicated verification output directory'}
$output=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $output -Force | Out-Null
if(-not $Iscc){$Iscc=Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'}
$repository=(Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$include=(Join-Path $repository 'native-rebuild\packaging\installer_ui_integrity_se.iss').Replace('\','/')
if(-not $BuildDirectory){$BuildDirectory=Join-Path $repository 'build-artifacts\native-rebuild\release'}
$header=Get-Content -LiteralPath (Join-Path $BuildDirectory 'generated\ui_integrity_manifest.h') -Raw
if($header -notmatch 'UiIntegrityId\[\]\s*=\s*"([0-9a-f]{64})"'){throw 'Missing UI manifest ID'}
$id=$Matches[1]
$entry=[regex]::Match($header,'\{L"localization\.js",\s*(\d+)ULL,\s*"([0-9a-f]{64})"\}')
if(!$entry.Success){throw 'Missing localization.js manifest entry'}
$digest=$entry.Groups[2].Value
$good=Join-Path $BuildDirectory 'ui\localization.js'
$backup=Join-Path $BuildDirectory 'ui-recovery\localization.js'
# The installer stages recovery and stamp from the Release UI and manifest.
if(!(Test-Path -LiteralPath "$BuildDirectory\ui-recovery")){$backup=$good}
foreach($asset in $good,$backup){
    if((Get-Item -LiteralPath $asset).Length -ne [long]$entry.Groups[1].Value -or
       (Get-FileHash -LiteralPath $asset).Hash -ne $digest){throw "Invalid Release input $asset"}
}
$stamp=Join-Path $BuildDirectory 'ui-integrity.stamp'
if((Test-Path -LiteralPath $stamp) -and (Get-Content -LiteralPath $stamp -Raw).Trim() -ne $id){throw 'Invalid UI stamp'}
foreach($case in @('healthy','corrupt','corrupt-recovery')){
    $caseRoot=Join-Path $output $case
    New-Item -ItemType Directory -Path $caseRoot | Out-Null
    $source=Join-Path $caseRoot 'source.js'
    $recovery=Join-Path $caseRoot 'backup.js'
    Copy-Item -LiteralPath $good -Destination $source
    Copy-Item -LiteralPath $backup -Destination $recovery
    if($case -ne 'healthy'){
        $bad=if($case -eq 'corrupt'){$source}else{$recovery}
        [IO.File]::WriteAllBytes($bad,[byte[]]::new([int]$entry.Groups[1].Value))
    }
    Set-Content -LiteralPath "$caseRoot\ui-integrity.stamp" -Value $id -Encoding ascii -NoNewline
    $checks=Join-Path $caseRoot 'checks.iss'
    @("VerifyInstalledUiFile('ui\localization.js', '$digest');",
      "VerifyInstalledUiFile('ui-recovery\localization.js', '$digest');") | Set-Content -LiteralPath $checks -Encoding UTF8
    $script=Join-Path $caseRoot 'fixture.iss'
    @"
#define UiIntegrityChecksFile `"$($checks.Replace('\','/'))`"
[Setup]
AppName=HaloDesk UI integrity verification
AppVersion=1
DefaultDirName=$caseRoot\installed
PrivilegesRequired=lowest
Uninstallable=no
CloseApplications=no
RestartApplications=no
UsePreviousAppDir=no
CreateAppDir=yes
OutputDir=$caseRoot
OutputBaseFilename=verify-ui
DisableDirPage=yes
DisableProgramGroupPage=yes
[Files]
Source: `"$source`"; DestDir: `"{app}\ui`"; DestName: `"localization.js`"
Source: "$recovery"; DestDir: "{app}\ui-recovery"; DestName: "localization.js"
Source: "$caseRoot\ui-integrity.stamp"; DestDir: `"{app}`"; DestName: `"ui-integrity.stamp`"; Flags: ignoreversion; AfterInstall: VerifyAllInstalledUi
[Run]
Filename: `"{cmd}`"; Parameters: `"/c exit 0`"; Flags: runhidden; Check: UiWasVerified
[Code]
#include `"$include`"
"@ | Set-Content -LiteralPath $script -Encoding utf8BOM
    & $Iscc '/Q' $script *> (Join-Path $caseRoot 'compile.log')
    if($LASTEXITCODE -ne 0){Get-Content -LiteralPath (Join-Path $caseRoot 'compile.log') -Tail 15;throw ('Installer fixture compile failed: '+$case)}
    $setup=Join-Path $caseRoot 'verify-ui.exe'
    $log=Join-Path $caseRoot 'install.log'
    $process=Start-Process -FilePath $setup -ArgumentList @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',('/LOG="'+$log+'"')) -PassThru -WindowStyle Hidden
    if(-not $process.WaitForExit(20000)){throw 'Isolated installer verification timed out'}
    if($case -eq 'healthy' -and $process.ExitCode -ne 0){throw 'Verified UI fixture failed installation'}
    if($case -ne 'healthy' -and $process.ExitCode -eq 0){throw 'Corrupt UI fixture was accepted by the installer'}
    $text=Get-Content -LiteralPath $log -Raw
    if($case -eq 'healthy' -and $text -notmatch 'flushed and SHA-256 verified'){throw 'Installer did not perform the integrity phase'}
    if($case -ne 'healthy'){
        $badName=if($case -eq 'corrupt'){'ui\localization.js'}else{'ui-recovery\localization.js'}
        if(!$text.Contains($badName) -or $process.ExitCode -ne 14){throw "Expected integrity failure for $badName"}
    }
    if($case -ne 'healthy' -and $text -match '-- Run entry --'){throw 'Corrupt UI was allowed to launch a program'}
    if($case -eq 'healthy' -and $text -notmatch '-- Run entry --'){throw 'Healthy UI was not allowed to launch'}
    Write-Output ("PASS isolated installer UI $case exit="+$process.ExitCode)
}
