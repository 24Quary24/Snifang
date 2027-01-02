; The installer. Only for the current user, so it needs no administrator and the app can update itself.
; Usage: ISCC /DVersion=0.7.0 /DRuntime=path\to\vcruntime140.dll scripts\setup.iss
#ifndef Version
  #error Give the version: /DVersion=0.7.0
#endif

[Setup]
AppId=Snifang
AppName=Snifang
AppVersion={#Version}
AppVerName=Snifang
AppPublisher=24Quary24
AppPublisherURL=https://github.com/24Quary24/Snifang
AppSupportURL=https://github.com/24Quary24/Snifang/issues
LicenseFile=..\LICENSE
VersionInfoVersion={#Version}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 version 1803 introduced IDXGIFactory6 for Blood's UI and tar.exe for unpacking.
MinVersion=10.0.17134
DefaultDirName={localappdata}\Programs\Snifang
DisableProgramGroupPage=yes
DisableDirPage=auto
WizardStyle=modern dark
SetupIconFile=..\assets\snifang.ico
UninstallDisplayIcon={app}\snifang.exe
; Snifang hides instead of closing when Windows asks it to, so it is closed in the code below.
CloseApplications=no
Compression=lzma2/max
SolidCompression=yes
OutputDir=..\dist
OutputBaseFilename=snifang-setup

[Tasks]
Name: desktop; Description: "Put Snifang on the desktop"; Flags: unchecked

[Files]
Source: "..\dist\snifang.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\snifang.xpi"; DestDir: "{app}"; Flags: ignoreversion
#ifdef Runtime
Source: "{#Runtime}"; DestDir: "{app}"; Flags: ignoreversion
#endif

[Icons]
Name: "{userprograms}\Snifang"; Filename: "{app}\snifang.exe"; WorkingDir: "{app}"; Comment: "Download manager"
Name: "{userdesktop}\Snifang"; Filename: "{app}\snifang.exe"; WorkingDir: "{app}"; Comment: "Download manager"; Tasks: desktop

[Run]
Filename: "{app}\snifang.exe"; Description: "Start Snifang"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\snifang.exe.old"
Type: files; Name: "{app}\snifang.exe.new"
Type: files; Name: "{app}\snifang.exe.gone"
Type: files; Name: "{app}\snifang.xpi.old"

[Code]
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  Classes = 'Software\Classes\';
  HostKey = '\NativeMessagingHosts\app.snifang.bridge';

{ Closes a running Snifang as its tray menu does, so downloads are saved and go on later. }
function CloseSnifang: Boolean;
var
  I: Integer;
begin
  Result := True;
  if ExpandConstant('{param:NOCLOSE|0}') = '1' then exit;
  for I := 1 to 75 do begin
    if FindWindowByClassName('SnifangTray') = 0 then begin
      if I > 1 then Sleep(1500); { the program saves its list after its window is gone }
      exit;
    end;
    if I mod 25 = 1 then PostMessage(FindWindowByClassName('SnifangTray'), $8003, 0, 0);
    Sleep(200);
  end;
  Result := False;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if not CloseSnifang then Result := 'Snifang is still running. Right-click its icon next to the clock, choose Quit, and try again.';
end;

function InitializeUninstall: Boolean;
begin
  Result := CloseSnifang;
  if not Result then SuppressibleMsgBox('Snifang is still running. Right-click its icon next to the clock, choose Quit, and try again.', mbError, MB_OK, IDOK);
end;

function LinkTarget(File: String): String;
var
  Shell, Link: Variant;
begin
  Result := '';
  try
    Shell := CreateOleObject('WScript.Shell');
    Link := Shell.CreateShortcut(File);
    Result := Link.TargetPath;
  except
  end;
end;

function DesktopIsOurs: Boolean;
var
  File: String;
begin
  File := ExpandConstant('{userdesktop}\Snifang.lnk');
  Result := FileExists(File) and (CompareText(LinkTarget(File), ExpandConstant('{app}\snifang.exe')) = 0);
end;

{ Whether this file, which tells browsers where the app is, names this copy. If so, it is deleted. }
function TakeBack(File: String): Boolean;
var
  Text: String;
  Raw: AnsiString;
begin
  Result := False;
  if not LoadStringFromFile(File, Raw) then exit;
  Text := UTF8Decode(Raw);
  StringChangeEx(Text, '\\', '\', True);
  Result := Pos(Lowercase(ExpandConstant('{app}\snifang.exe')), Lowercase(Text)) > 0;
  if Result then DeleteFile(File);
end;

{ Magnet links and .torrent files, if they open with this copy. }
procedure TakeBackTorrents(App: String);
var
  Value, Link: String;
begin
  if not RegQueryStringValue(HKCU, Classes + 'Snifang.Magnet\shell\open\command', '', Value) or (Pos(Lowercase(App), Lowercase(Value)) = 0) then exit;
  if RegQueryStringValue(HKCU, Classes + 'magnet\shell\open\command', '', Link) and (CompareText(Link, Value) = 0) then
    RegDeleteKeyIncludingSubkeys(HKCU, Classes + 'magnet');
  if RegQueryStringValue(HKCU, Classes + '.torrent', '', Link) and (Link = 'Snifang.Torrent') then
    RegDeleteValue(HKCU, Classes + '.torrent', '');
  RegDeleteValue(HKCU, Classes + '.torrent\OpenWithProgids', 'Snifang.Torrent');
  RegDeleteValue(HKCU, 'Software\RegisteredApplications', 'Snifang');
  RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Snifang');
  RegDeleteKeyIncludingSubkeys(HKCU, Classes + 'Snifang.Magnet');
  RegDeleteKeyIncludingSubkeys(HKCU, Classes + 'Snifang.Torrent');
end;

{ Takes back what the app itself set up, but only if it belongs to this copy. }
procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Data, App, Value: String;
begin
  Data := ExpandConstant('{localappdata}\Snifang');
  App := ExpandConstant('{app}\snifang.exe');
  if Step = usUninstall then begin
    { The app may have made this one itself, after the installation. }
    if DesktopIsOurs then DeleteFile(ExpandConstant('{userdesktop}\Snifang.lnk'));
    if RegQueryStringValue(HKCU, RunKey, 'Snifang', Value) and (Pos(Lowercase(App), Lowercase(Value)) > 0) then
      RegDeleteValue(HKCU, RunKey, 'Snifang');
    TakeBackTorrents(App);
    if TakeBack(Data + '\app.snifang.bridge.json') then
      RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Mozilla' + HostKey);
    if TakeBack(Data + '\app.snifang.bridge.chromium.json') then begin
      RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Google\Chrome' + HostKey);
      RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Microsoft\Edge' + HostKey);
      RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Chromium' + HostKey);
      DelTree(Data + '\chrome-extension', True, True, True);
    end;
  end;
  if (Step = usPostUninstall) and DirExists(Data) then
    if SuppressibleMsgBox('Also delete your Snifang settings and download list?' + #13#10#13#10 + 'The files you downloaded stay either way.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES then
      DelTree(Data, True, True, True);
end;
