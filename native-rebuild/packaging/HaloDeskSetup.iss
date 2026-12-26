#ifndef SourceDir
#error SourceDir must be supplied by build-installer.ps1
#endif
#ifndef OutputDir
#error OutputDir must be supplied by build-installer.ps1
#endif
#ifndef AppVersion
#define AppVersion "2.3.0"
#endif
#ifndef OutputBaseFilename
#define OutputBaseFilename "HaloDesk-Setup-" + AppVersion
#endif
#ifndef IconFile
#error IconFile must be supplied by build-installer.ps1
#endif
#ifndef ShutdownHelperFile
#error ShutdownHelperFile must be supplied by build-installer.ps1
#endif
#ifndef UiIntegrityChecksFile
#error UiIntegrityChecksFile must be supplied by build-installer.ps1
#endif

[Setup]
AppId={{8E3C7B42-61A9-4D58-9C14-2A7F5E3B8D61}
AppName=HaloDesk
AppVersion={#AppVersion}
AppPublisher=HaloDesk
DefaultDirName={code:GetDefaultInstallDir}
UsePreviousAppDir=yes
UsePreviousTasks=yes
UninstallLogMode=overwrite
DefaultGroupName=HaloDesk
DisableProgramGroupPage=yes
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBaseFilename}
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\HaloDesk.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
DisableDirPage=no
DirExistsWarning=no
CloseApplications=no
RestartApplications=no
LanguageDetectionMethod=uilanguage
ShowLanguageDialog=no
VersionInfoVersion={#AppVersion}.0
VersionInfoCompany=HaloDesk
VersionInfoDescription=HaloDesk Setup
VersionInfoProductName=HaloDesk
VersionInfoProductVersion={#AppVersion}.0

[Languages]
Name: "chinesesimp"; MessagesFile: "{#SourcePath}\installer-languages\ChineseSimplified.isl"

[Dirs]
Name: "{app}"; Permissions: users-modify
Name: "{app}\Data"; Permissions: users-modify; Flags: uninsneveruninstall

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers"; ValueType: string; ValueName: "{app}\HaloDesk.exe"; ValueData: "~ RUNASADMIN"; Flags: uninsdeletevalue

[Files]
Source: "{#ShutdownHelperFile}"; DestDir: "{tmp}"; DestName: "HaloDeskSetupShutdown.exe"; Flags: dontcopy
Source: "{#SourceDir}\HaloDesk.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\HaloDeskIconHost.exe"; DestDir: "{app}"; Flags: ignoreversion
#if FileExists(SourceDir + "\LumeGlass.dll")
Source: "{#SourceDir}\LumeGlass.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\LumeGlass.NOTICE"; DestDir: "{app}"; Flags: ignoreversion
#endif
Source: "{#SourceDir}\taskbar-runtime\*"; DestDir: "{app}\taskbar-runtime"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourceDir}\WebView2Loader.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\WebView2-LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\WebView2-NOTICE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\THIRD-PARTY.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\WirelessBattery-LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\Smooth-GPL-3.0.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\Smooth-MIT.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\Smooth-SOURCES.md"; DestDir: "{app}"; Flags: ignoreversion
#if DirExists(SourceDir + "\Assets")
Source: "{#SourceDir}\Assets\*"; DestDir: "{app}\Assets"; Flags: ignoreversion recursesubdirs createallsubdirs
#endif
Source: "{#SourceDir}\ui\*"; DestDir: "{app}\ui"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourceDir}\ui-recovery\*"; DestDir: "{app}\ui-recovery"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourceDir}\ui-integrity.stamp"; DestDir: "{app}"; Flags: ignoreversion; AfterInstall: PrepareInstalledHaloDesk

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加快捷方式："

[InstallDelete]
; Previous versions shipped a pair of animation hosts and hooks. The shutdown
; helper handles locked legacy DLLs before this step. Keep user data intact.
Type: files; Name: "{app}\LumeMinimizeHost32.exe"
Type: files; Name: "{app}\LumeMinimizeHost64.exe"
Type: files; Name: "{app}\LumeMinimizeHook32.dll"
Type: files; Name: "{app}\LumeMinimizeHook64.dll"
Type: files; Name: "{app}\LumeMinimize.NOTICE.md"
Type: files; Name: "{app}\LumeMinimize.SOURCES.md"

[UninstallDelete]
Type: files; Name: "{app}\LumeMinimizeHook*.dll.*.old"

[Icons]
Name: "{group}\HaloDesk"; Filename: "{app}\HaloDesk.exe"; WorkingDir: "{app}"; IconFilename: "{app}\HaloDesk.exe"
Name: "{autodesktop}\HaloDesk"; Filename: "{app}\HaloDesk.exe"; WorkingDir: "{app}"; IconFilename: "{app}\HaloDesk.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\HaloDesk.exe"; Description: "运行 HaloDesk"; Flags: postinstall nowait skipifsilent; Check: IsVerifiedHaloDeskStart
Filename: "{app}\HaloDesk.exe"; Flags: nowait; Check: IsSilentUpdateAutoRestart

[Code]
function GetDefaultInstallDir(Param: String): String;
begin
  if DirExists('D:\Program Files') then
    Result := 'D:\Program Files\HaloDesk'
  else
    Result := ExpandConstant('{autopf}\HaloDesk');
end;

#include "installer_shutdown_se.iss"
#include "installer_ui_integrity_se.iss"

var InstallPreparedForLaunch: Boolean;

function IsVerifiedHaloDeskStart: Boolean;
begin
  Result := UiWasVerified and InstallPreparedForLaunch;
end;

function IsSilentUpdateAutoRestart: Boolean;
begin
  Result := IsVerifiedHaloDeskStart and
    ((ExpandConstant('{param:HALODESKUPDATE|0}') = '1') or (ExpandConstant('{param:LUMEUPDATE|0}') = '1'));
end;

procedure RefreshExistingStartupTaskIfEnabled;
var
  RunCommand: String;
  ResultCode: Integer;
  HasTask, HasRun: Boolean;
begin
  HasRun := RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'HaloDesk', RunCommand) and (RunCommand <> '');
  HasTask := Exec(ExpandConstant('{sys}\schtasks.exe'),
    '/Query /TN "HaloDesk Startup (' + GetUserNameString + ')"', '', SW_HIDE,
    ewWaitUntilTerminated, ResultCode) and (ResultCode = 0);
  if HasTask or HasRun then
  begin
    Exec(ExpandConstant('{app}\HaloDesk.exe'), '--install-startup-task',
      ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
    Log('Refreshed existing HaloDesk startup task (exit=' + IntToStr(ResultCode) + ')');
  end;
end;

procedure PrepareInstalledHaloDesk;
begin
  InstallPreparedForLaunch := False;
  VerifyAllInstalledUi;
  RefreshExistingStartupTaskIfEnabled;
  InstallPreparedForLaunch := True;
end;

function WebView2RuntimeVersion(RootKey: Integer; const Key: String): String;
begin
  if not RegQueryStringValue(RootKey, Key, 'pv', Result) then
    Result := '';
  if Result = '0.0.0.0' then
    Result := '';
end;

function HasWebView2Runtime: Boolean;
begin
  Result :=
    (WebView2RuntimeVersion(HKLM,
      'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}') <> '') or
    (WebView2RuntimeVersion(HKLM,
      'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}') <> '') or
    (WebView2RuntimeVersion(HKCU,
      'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}') <> '');
end;

function InitializeSetup: Boolean;
begin
  Result := True;
  if not HasWebView2Runtime then
  begin
    if not WizardSilent then
    begin
      if MsgBox(
        '未检测到 Microsoft Edge WebView2 Runtime。HaloDesk 的设置面板依赖 WebView2 Runtime。' + #13#10 +
        '建议先从微软官网安装 Evergreen WebView2 Runtime。是否仍继续安装？',
        mbConfirmation, MB_YESNO) = IDNO then
        Result := False;
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  RunCommand: String;
  ResultCode: Integer;
begin
  if CurUninstallStep = usUninstall then
  begin
    if RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'HaloDesk', RunCommand) then
    begin
      if CompareText(RunCommand, '"' + ExpandConstant('{app}\HaloDesk.exe') + '" --tray-only') = 0 then
        RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'HaloDesk');
    end;
    Exec(ExpandConstant('{sys}\schtasks.exe'),
      '/Delete /TN "HaloDesk Startup (' + GetUserNameString + ')" /F', '', SW_HIDE,
      ewWaitUntilTerminated, ResultCode);
  end;
end;
