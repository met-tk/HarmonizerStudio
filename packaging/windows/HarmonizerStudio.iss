; Build with /DAppVersion /DPayloadDir /DOutputDir /DIconFile.
; SandboxRoot is for lifecycle tests only: no registry, shortcuts, or app launch.
#ifndef AppVersion
  #error AppVersion is required
#endif
#ifndef PayloadDir
  #error PayloadDir is required
#endif
#ifndef OutputDir
  #error OutputDir is required
#endif
#ifndef IconFile
  #error IconFile is required
#endif
#ifdef SandboxRoot
  #define ProductGuid "21CF2062-8E68-4E64-9235-19345728B2AD"
  #define OutputSuffix "-sandbox"
#else
  #define ProductGuid "23D07A9A-147F-4D40-A19A-707D84DA42DC"
  #define OutputSuffix ""
#endif
#define ProductName "Harmonizer Studio"
#define ProductExe "Harmonizer Studio.exe"

[Setup]
AppId={{{#ProductGuid}}
AppName={#ProductName}
AppVersion={#AppVersion}
AppPublisher={#ProductName}
AppVerName={#ProductName} {#AppVersion}
VersionInfoVersion={#AppVersion}
VersionInfoProductVersion={#AppVersion}
VersionInfoDescription={#ProductName} Setup
VersionInfoProductName={#ProductName}
DefaultGroupName={#ProductName}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
WizardStyle=modern
WizardSizePercent=110
DisableWelcomePage=no
DisableProgramGroupPage=yes
AllowNoIcons=yes
AllowRootDirectory=no
AllowUNCPath=no
AllowNetworkDrive=no
UsePreviousTasks=yes
UsePreviousLanguage=yes
SetupIconFile={#IconFile}
#ifdef WizardImageFile
WizardImageFile={#WizardImageFile}
#endif
#ifdef WizardSmallImageFile
WizardSmallImageFile={#WizardSmallImageFile}
#endif
UninstallDisplayIcon={app}\{#ProductExe}
UninstallDisplayName={#ProductName}
UninstallLogMode=append
Uninstallable=yes
AppMutex=Local\HarmonizerStudio.Application.23D07A9A
SetupMutex=Local\HarmonizerStudio.Setup.{#ProductGuid}
CloseApplications=no
RestartApplications=no
RestartIfNeededByRun=no
Compression=lzma2/max
SolidCompression=yes
OutputDir={#OutputDir}
OutputBaseFilename=HarmonizerStudio-{#AppVersion}-Setup-win64{#OutputSuffix}
#ifdef SandboxRoot
DefaultDirName={#SandboxRoot}\app
UsePreviousAppDir=no
DisableDirPage=yes
CreateUninstallRegKey=no
#else
DefaultDirName={localappdata}\Programs\Harmonizer Studio
UsePreviousAppDir=yes
DisableDirPage=auto
CreateUninstallRegKey=yes
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "chinesesimp"; MessagesFile: "languages\ChineseSimplified.isl"

[CustomMessages]
english.DesktopShortcut=Create a desktop shortcut
chinesesimp.DesktopShortcut=创建桌面快捷方式
english.LaunchApp=Launch Harmonizer Studio
chinesesimp.LaunchApp=启动 Harmonizer Studio
english.InstallNotes=Installs for your Windows account. Updates preserve your settings and workspace presets.%n%nUninstall removes application files, preferences, plugin scan caches, workspace presets, and temporary MIDI files in the app's drag_export cache. Projects, MIDI and audio saved elsewhere, and your VST plugins are kept.
chinesesimp.InstallNotes=仅为当前 Windows 账户安装。版本升级会保留设置与工作区预设。%n%n卸载会清理程序文件、偏好设置、插件扫描缓存、工作区预设，以及应用 drag_export 缓存中的临时 MIDI 文件。保存在其他位置的工程、MIDI、音频和 VST 插件会保留。
english.CleanUninstall=Uninstall Harmonizer Studio and remove its preferences, plugin scan caches, workspace presets, and temporary MIDI files in drag_export?%n%nProjects, MIDI and audio saved elsewhere, and your VST plugins will be kept.
chinesesimp.CleanUninstall=卸载 Harmonizer Studio，并清理偏好设置、插件扫描缓存、工作区预设与 drag_export 中的临时 MIDI 文件？%n%n保存在其他位置的工程、MIDI、音频和 VST 插件会保留。
english.CloseApp=Please close Harmonizer Studio and its plugin scan helpers, then retry. No application will be forcibly closed.
chinesesimp.CloseApp=请先关闭 Harmonizer Studio 及插件扫描进程，再重试。安装程序不会强制关闭应用。
english.Downgrade=Version %1 is already installed. Installing older version {#AppVersion} is not supported.
chinesesimp.Downgrade=已安装版本 %1，不能覆盖安装较旧的 {#AppVersion} 版本。
english.InvalidVersion=The installed version information cannot be read. Repair the installed version before updating.
chinesesimp.InvalidVersion=无法读取已安装版本的信息，请先修复当前版本再升级。
english.ExistingDirectory=Choose an empty folder. This folder contains files that do not belong to this installation.
chinesesimp.ExistingDirectory=请选择空文件夹。当前文件夹包含不属于此安装的文件。
english.PortableDirectory=This folder contains a portable edition. Choose a different, empty folder for the installed edition.
chinesesimp.PortableDirectory=此文件夹包含便携版，请为安装版选择另一个空文件夹。
english.KeepInstallDirectory=Updates must use the existing installation folder: %1
chinesesimp.KeepInstallDirectory=版本升级必须使用原安装目录：%1
english.UnsafePath=Installation cannot continue through a redirected folder or symbolic link. Choose a regular local folder.
chinesesimp.UnsafePath=不能通过重定向目录或符号链接安装，请选择普通的本地文件夹。
english.CleanupIncomplete=Some application data could not be safely removed (it may be locked, redirected, or protected). Review this location after closing the application:%n%1%n%nUser-created files are deliberately preserved.
chinesesimp.CleanupIncomplete=部分应用数据无法安全清理（可能被占用、重定向或受到保护）。请关闭应用后检查以下位置：%n%1%n%n用户自行存放的文件会保留。

#ifndef SandboxRoot
[Tasks]
Name: "desktopicon"; Description: "{cm:DesktopShortcut}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Icons]
Name: "{userprograms}\{#ProductName}\{#ProductName}"; Filename: "{app}\{#ProductExe}"; WorkingDir: "{app}"
Name: "{userprograms}\{#ProductName}\{cm:UninstallProgram,{#ProductName}}"; Filename: "{uninstallexe}"
Name: "{userdesktop}\{#ProductName}"; Filename: "{app}\{#ProductExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#ProductExe}"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent unchecked
#endif

[Files]
; Every payload file is individually recorded in the uninstall manifest.
Source: "{#PayloadDir}\*"; DestDir: "{app}"; Excludes: "portable.flag,Data,Data\*,install-info.ini"; Flags: ignoreversion recursesubdirs createallsubdirs

[INI]
Filename: "{app}\install-info.ini"; Section: "HarmonizerStudio"; Key: "AppId"; String: "{#ProductGuid}"
Filename: "{app}\install-info.ini"; Section: "HarmonizerStudio"; Key: "Version"; String: "{#AppVersion}"

[UninstallDelete]
Type: files; Name: "{app}\install-info.ini"

[Code]
const
  ApplicationMutex = 'Local\HarmonizerStudio.Application.23D07A9A';
  InvalidAttributes = $FFFFFFFF;
  ReparsePointAttribute = $400;

var
  PreviousAppDir: String;
  CleanupFailed: Boolean;

function GetFileAttributesW(FileName: String): LongWord;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function NormalPath(const Path: String): String;
begin
  Result := RemoveBackslashUnlessRoot(ExpandFileName(Path));
end;

function IsRegularLocalPath(const Path: String): Boolean;
var
  Current, Parent: String;
  Attributes: LongWord;
begin
  Result := False;
  Current := NormalPath(Path);
  if (Length(Current) < 3) or (Copy(Current, 2, 2) <> ':\') then Exit;
  repeat
    Attributes := GetFileAttributesW(Current);
    if (Attributes <> InvalidAttributes) and
       ((Attributes and ReparsePointAttribute) <> 0) then Exit;
    Parent := ExtractFileDir(Current);
    if CompareText(Parent, Current) = 0 then Break;
    Current := Parent;
  until Length(Current) < 3;
  Result := True;
end;

function DirectoryHasFiles(const Directory: String): Boolean;
var
  Entry: TFindRec;
begin
  Result := False;
  if FindFirst(AddBackslash(Directory) + '*', Entry) then
  try
    repeat
      if (Entry.Name <> '.') and (Entry.Name <> '..') then
      begin
        Result := True;
        Break;
      end;
    until not FindNext(Entry);
  finally
    FindClose(Entry);
  end;
end;

function CheckInstalledVersion(const Directory: String): String;
var
  ExistingVersion, Marker: String;
  InstalledVersion, SetupVersion, ExecutableVersion: Int64;
begin
  Result := '';
  Marker := AddBackslash(Directory) + 'install-info.ini';
  if not FileExists(Marker) then Exit;
  ExistingVersion := GetIniString('HarmonizerStudio', 'Version', '', Marker);
  if not StrToVersion(ExistingVersion, InstalledVersion) or
     not StrToVersion('{#AppVersion}', SetupVersion) then
  begin
    Result := CustomMessage('InvalidVersion');
    Exit;
  end;
  if GetPackedVersion(AddBackslash(Directory) + '{#ProductExe}', ExecutableVersion) then
    if ComparePackedVersion(ExecutableVersion, InstalledVersion) > 0 then
    begin
      InstalledVersion := ExecutableVersion;
      ExistingVersion := VersionToStr(ExecutableVersion);
    end;
  if ComparePackedVersion(InstalledVersion, SetupVersion) > 0 then
    Result := FmtMessage(CustomMessage('Downgrade'), [ExistingVersion]);
end;

function ValidateInstallDirectory(const Directory: String): String;
var
  Marker: String;
begin
  Result := '';
  if not IsRegularLocalPath(Directory) then
    Result := CustomMessage('UnsafePath')
  else if FileExists(AddBackslash(Directory) + 'portable.flag') then
    Result := CustomMessage('PortableDirectory')
  else if (PreviousAppDir <> '') and
          (CompareText(NormalPath(Directory), NormalPath(PreviousAppDir)) <> 0) then
    Result := FmtMessage(CustomMessage('KeepInstallDirectory'), [PreviousAppDir])
  else
  begin
    Marker := AddBackslash(Directory) + 'install-info.ini';
    if DirectoryHasFiles(Directory) and
       (GetIniString('HarmonizerStudio', 'AppId', '', Marker) <> '{#ProductGuid}') then
      Result := CustomMessage('ExistingDirectory')
    else
      Result := CheckInstalledVersion(Directory);
  end;
end;

function InitializeSetup: Boolean;
begin
#ifdef SandboxRoot
  PreviousAppDir := '{#SandboxRoot}\app';
#else
  RegQueryStringValue(HKCU,
    'Software\Microsoft\Windows\CurrentVersion\Uninstall\{{#ProductGuid}}_is1',
    'Inno Setup: App Path', PreviousAppDir);
#endif
  Result := True;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Problem: String;
begin
  Result := True;
  if CurPageID = wpSelectDir then
  begin
    Problem := ValidateInstallDirectory(WizardDirValue);
    Result := Problem = '';
    if not Result then MsgBox(Problem, mbError, MB_OK);
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := ValidateInstallDirectory(ExpandConstant('{app}'));
  if (Result = '') and CheckForMutexes(ApplicationMutex) then
    Result := CustomMessage('CloseApp');
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + NewLine + CustomMessage('InstallNotes');
  if MemoTasksInfo <> '' then Result := Result + NewLine + NewLine + MemoTasksInfo;
end;

function DataDirectory: String;
begin
#ifdef SandboxRoot
  Result := '{#SandboxRoot}\data\HarmonizerStudio';
#else
  Result := ExpandConstant('{userappdata}\HarmonizerStudio');
#endif
end;

procedure RemoveOwnedFile(const FileName: String);
begin
  if not IsRegularLocalPath(FileName) then
  begin
    CleanupFailed := True;
    Log('Preserving redirected application data: ' + FileName);
  end
  else if FileExists(FileName) and not DeleteFile(FileName) then
  begin
    CleanupFailed := True;
    Log('Could not remove application data: ' + FileName);
  end;
end;

procedure RemoveOwnedSetting(const Directory, Name: String);
var
  Entry: TFindRec;
  Prefix, Extension, Suffix: String;
  I: Integer;
  IsTemporary: Boolean;
begin
  RemoveOwnedFile(AddBackslash(Directory) + Name);
  Prefix := ChangeFileExt(Name, '') + '_temp';
  Extension := ExtractFileExt(Name);
  if FindFirst(AddBackslash(Directory) + Prefix + '*' + Extension, Entry) then
  try
    repeat
      Suffix := Copy(ChangeFileExt(Entry.Name, ''), Length(Prefix) + 1, MaxInt);
      IsTemporary := (Length(Suffix) >= 1) and (Length(Suffix) <= 8) and
        ((Entry.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0) and
        (CompareText(Copy(Entry.Name, 1, Length(Prefix)), Prefix) = 0) and
        (CompareText(ExtractFileExt(Entry.Name), Extension) = 0);
      for I := 1 to Length(Suffix) do
        if Pos(Lowercase(Copy(Suffix, I, 1)), '0123456789abcdef') = 0 then
          IsTemporary := False;
      if IsTemporary then RemoveOwnedFile(AddBackslash(Directory) + Entry.Name);
    until not FindNext(Entry);
  finally
    FindClose(Entry);
  end;
end;

procedure RemoveOwnedFolderFiles(const Directory, Extension: String);
var
  Entry: TFindRec;
begin
  if not IsRegularLocalPath(Directory) then
  begin
    CleanupFailed := True;
    Log('Preserving redirected application data: ' + Directory);
    Exit;
  end;
  if FindFirst(AddBackslash(Directory) + '*', Entry) then
  try
    repeat
      if ((Entry.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0) and
         (CompareText(ExtractFileExt(Entry.Name), Extension) = 0) then
        RemoveOwnedFile(AddBackslash(Directory) + Entry.Name);
    until not FindNext(Entry);
  finally
    FindClose(Entry);
  end;
  if DirExists(Directory) and not DirectoryHasFiles(Directory) then
    if not RemoveDir(Directory) then CleanupFailed := True;
end;

procedure CleanApplicationData;
var
  Directory: String;
begin
  Directory := DataDirectory;
  if not IsRegularLocalPath(Directory) then
  begin
    CleanupFailed := True;
    Exit;
  end;
  RemoveOwnedSetting(Directory, 'audio_settings.xml');
  RemoveOwnedSetting(Directory, 'general_settings.xml');
  RemoveOwnedSetting(Directory, 'language_settings.xml');
  RemoveOwnedSetting(Directory, 'theme_settings.xml');
  RemoveOwnedSetting(Directory, 'key_commands.xml');
  RemoveOwnedSetting(Directory, 'ui_state.xml');
  RemoveOwnedSetting(Directory, 'vst_paths.xml');
  RemoveOwnedSetting(Directory, 'vst_plugins.xml');
  RemoveOwnedSetting(Directory, 'vst_load_guard.xml');
  RemoveOwnedSetting(Directory, 'storage-write-check.tmp');
  RemoveOwnedFile(Directory + '\vst_pedal.txt');
  RemoveOwnedFile(Directory + '\load_debug.log');
  RemoveOwnedFolderFiles(Directory + '\workspaces', '.xml');
  RemoveOwnedFolderFiles(Directory + '\drag_export', '.mid');
  RemoveOwnedFolderFiles(Directory + '\scan-results', '.xml');
  if DirExists(Directory) then
    if DirectoryHasFiles(Directory) then
    begin
      CleanupFailed := True;
      Log('Preserving unrecognized or user-created files in: ' + Directory);
    end
    else if not RemoveDir(Directory) then CleanupFailed := True;
end;

function InitializeUninstall: Boolean;
begin
  Result := False;
  if CheckForMutexes(ApplicationMutex) then
  begin
    SuppressibleMsgBox(CustomMessage('CloseApp'), mbError, MB_OK, IDOK);
    Exit;
  end;
  if not IsRegularLocalPath(ExpandConstant('{app}')) then
  begin
    SuppressibleMsgBox(CustomMessage('UnsafePath'), mbError, MB_OK, IDOK);
    Exit;
  end;
  Result := UninstallSilent or
    (SuppressibleMsgBox(CustomMessage('CleanUninstall'), mbConfirmation,
      MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
  begin
    CleanupFailed := False;
    CleanApplicationData;
    if CleanupFailed then
      SuppressibleMsgBox(FmtMessage(CustomMessage('CleanupIncomplete'), [DataDirectory]), mbError, MB_OK, IDOK);
  end;
end;
