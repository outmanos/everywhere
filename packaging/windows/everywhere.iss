; Inno Setup script for the Windows alpha. Build with:
;   iscc /DStageDir=C:\path\to\staged\files /DAppVersion=0.0.0 /DOutputDir=C:\out everywhere.iss
; StageDir holds everywhere.exe, everywhered.exe, es.exe and the Qt files windeployqt put next to them.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef StageDir
  #error StageDir must be given
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

[Setup]
AppId={{753F0556-0DEC-4937-B300-5C5A919ED88B}
AppName=Everywhere (alpha)
AppVersion={#AppVersion}
AppPublisher=Everywhere
AppPublisherURL=https://github.com/outmanos/everywhere
DefaultDirName={autopf}\Everywhere
DefaultGroupName=Everywhere
DisableProgramGroupPage=yes
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile=..\..\LICENSE
SetupIconFile=..\..\gui\resources\everywhere.ico
UninstallDisplayIcon={app}\everywhere.exe
InfoBeforeFile=alpha.txt
OutputDir={#OutputDir}
OutputBaseFilename=Everywhere-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName=Everywhere (alpha)

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{autoprograms}\Everywhere"; Filename: "{app}\everywhere.exe"
Name: "{autodesktop}\Everywhere"; Filename: "{app}\everywhere.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; Flags: unchecked
; Everything's installer options. Each is done by the program's own switch, as the user who ran Setup, and undone at
; uninstall when it was chosen. Options > General shows and changes them afterwards.
Name: "checkupdates"; Description: "Check for &updates on startup"; GroupDescription: "Options:"; Flags: unchecked
Name: "startup"; Description: "Start Everywhere on &system startup"; GroupDescription: "Options:"; Flags: unchecked
Name: "foldermenu"; Description: "Show &folder context menu item"; GroupDescription: "Options:"; Flags: unchecked
Name: "urlprotocol"; Description: "es: &URL Protocol"; GroupDescription: "Options:"; Flags: unchecked
Name: "efuassociation"; Description: "&EFU file association"; GroupDescription: "Options:"; Flags: unchecked
; NTFS volumes are indexed automatically; this adds the fixed FAT ones (the backend's auto-include-fixed line).
Name: "fatvolumes"; Description: "Automatically index F&AT volumes"; GroupDescription: "Options:"; Flags: unchecked

[Run]
Filename: "{app}\everywhere.exe"; Description: "Start Everywhere"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
Filename: "{app}\everywhere.exe"; Parameters: "-uninstall-run-on-system-startup"; Tasks: startup; Flags: runhidden waituntilterminated; RunOnceId: "startup"
Filename: "{app}\everywhere.exe"; Parameters: "-uninstall-folder-context-menu"; Tasks: foldermenu; Flags: runhidden waituntilterminated; RunOnceId: "foldermenu"
Filename: "{app}\everywhere.exe"; Parameters: "-uninstall-url-protocol"; Tasks: urlprotocol; Flags: runhidden waituntilterminated; RunOnceId: "urlprotocol"
Filename: "{app}\everywhere.exe"; Parameters: "-uninstall-efu-association"; Tasks: efuassociation; Flags: runhidden waituntilterminated; RunOnceId: "efuassociation"

[InstallDelete]
; The window was everywhere-gui.exe before it was everywhere.exe; it points what it set up in Windows at the new name when
; it starts.
Type: files; Name: "{app}\everywhere-gui.exe"

[UninstallDelete]
Type: files; Name: "{app}\portable-settings"
Type: files; Name: "{app}\indexing-mode"

[Code]
const
  ServiceKey = 'SYSTEM\CurrentControlSet\Services\EverywhereIndex';
  ServiceName = 'EverywhereIndex';
  ServiceDir = '{commonpf64}\Everywhere';

var
  IndexingPage: TInputOptionWizardPage;
  IndexingPageVisited: Boolean;
  RequestedMode: String;
  StoragePage: TInputOptionWizardPage;
  StoragePageVisited: Boolean;

function GetFileAttributes(Path: String): LongWord;
  external 'GetFileAttributesW@kernel32.dll stdcall setuponly';

function ModeIndex(Mode: String): Integer;
begin
  if Mode = 'service' then Result := 0
  else if Mode = 'helper' then Result := 1
  else if Mode = 'administrator' then Result := 2
  else if Mode = 'manual' then Result := 3
  else Result := -1;
end;

function ModeName(Index: Integer): String;
begin
  case Index of
    0: Result := 'service';
    1: Result := 'helper';
    2: Result := 'administrator';
    else Result := 'manual';
  end;
end;

procedure InitializeWizard;
begin
  RequestedMode := Lowercase(ExpandConstant('{param:INDEXINGMODE|}'));
  IndexingPage := CreateInputOptionPage(wpSelectDir, 'Indexing mode',
    'Choose how Everywhere indexes files.',
    'The first three modes index fixed NTFS drives by default. You can choose an individual folder from the Index menu.', True, False);
  IndexingPage.Add('Install the Everywhere Service (recommended; all users)');
  IndexingPage.Add('Run the indexing process as administrator (prompts when starting the indexer)');
  IndexingPage.Add('Run Everywhere as administrator (elevates the search window)');
  IndexingPage.Add('Configure manually (choose a folder; no elevation required)');
  if IsAdminInstallMode then IndexingPage.SelectedValueIndex := 0
  else IndexingPage.SelectedValueIndex := 3;
  StoragePage := CreateInputOptionPage(IndexingPage.ID, 'Settings and data',
    'Choose where Everywhere stores your settings.',
    'The Windows profile folder is writable when Everywhere runs as a standard user.', True, False);
  StoragePage.Add('%APPDATA%\Everywhere (recommended)');
  StoragePage.Add('Installation folder');
  StoragePage.SelectedValueIndex := 0;
end;

procedure LoadPreviousMode;
var
  Stored: AnsiString;
  Index: Integer;
begin
  if IndexingPageVisited then Exit;
  IndexingPageVisited := True;
  Index := ModeIndex(RequestedMode);
  if (RequestedMode = '') and LoadStringFromFile(AddBackslash(WizardDirValue) + 'indexing-mode', Stored) then
    Index := ModeIndex(Trim(String(Stored)));
  if Index >= 0 then IndexingPage.SelectedValueIndex := Index
  else if CompareText(RemoveBackslashUnlessRoot(WizardDirValue), ExpandConstant(ServiceDir)) <> 0 then
    IndexingPage.SelectedValueIndex := 3;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = IndexingPage.ID then LoadPreviousMode;
  if (CurPageID = StoragePage.ID) and not StoragePageVisited then
  begin
    if FileExists(AddBackslash(WizardDirValue) + 'portable-settings') then
      StoragePage.SelectedValueIndex := 1;
    StoragePageVisited := True;
  end;
end;

function ServiceCommandLine: String;
begin
  Result := '"' + AddBackslash(ExpandConstant(ServiceDir)) + 'everywhered.exe" --service';
end;

function OwnsService: Boolean;
var
  ImagePath: String;
begin
  Result := RegQueryStringValue(HKLM, ServiceKey, 'ImagePath', ImagePath) and
    (CompareText(ImagePath, ServiceCommandLine) = 0);
end;

// What the program does for the installer and the uninstaller (crates/everywhered/src/main.rs); -1 when it cannot run.
// The installer uses the new one, unpacked, since the one that is installed may not know it yet.
function RunHelper(Args: String): Integer;
var
  Helper: String;
begin
  if IsUninstaller then
    Helper := ExpandConstant('{app}\everywhered.exe')
  else
  begin
    Helper := ExpandConstant('{tmp}\everywhered.exe');
    if not FileExists(Helper) then
      ExtractTemporaryFile('everywhered.exe');
  end;
  if not Exec(Helper, Args, ExpandConstant('{sys}'), SW_HIDE, ewWaitUntilTerminated, Result) then
    Result := -1;
  Log('everywhered.exe ' + Args + ': ' + IntToStr(Result));
end;

function WindowRuns(Folder: String): Boolean;
begin
  Result := RunHelper('--window-runs "' + RemoveBackslashUnlessRoot(Folder) + '"') = 10;
end;

// Ends what runs from the folder, windows of other accounts too; a service that runs goes on, one that was told to stop
// is waited for.
function ClosePrograms(Folder: String): Boolean;
begin
  Result := RunHelper('--close-programs "' + RemoveBackslashUnlessRoot(Folder) + '"') = 0;
end;

function RunServiceCommand(Args: String): Integer;
begin
  if not Exec(ExpandConstant('{sys}\sc.exe'), Args, ExpandConstant('{sys}'), SW_HIDE, ewWaitUntilTerminated, Result) then
    Result := -1;
end;

// What the installer does as administrator (the service's registration and start): a command that fails is reported
// and the installation goes on, as Everything's installer reports "Failed to execute admin command".
// EVERYWHERE_TEST_FAIL_ADMIN_COMMAND (tools/installer_test.ps1): the start asks for a service that does not exist.
function RunAdminCommand(Args: String): Boolean;
var
  Code: Integer;
begin
  if (GetEnv('EVERYWHERE_TEST_FAIL_ADMIN_COMMAND') <> '') and (Pos('start ', Args) = 1) then
    Args := 'start EverywhereInstallerTestNoSuchService';
  Code := RunServiceCommand(Args);
  Result := (Code = 0) or ((Pos('start ', Args) = 1) and (Code = 1056));
  if Result then
    Exit;
  Log('Failed to execute admin command: sc.exe ' + Args + ' (error ' + IntToStr(Code) + ')');
  SuppressibleMsgBox('Failed to execute admin command:' + #13#10 + 'sc.exe ' + Args + #13#10#13#10 +
    'Unable to run admin command (error ' + IntToStr(Code) + ').', mbError, MB_OK, IDOK);
end;

function IsReparsePoint(Path: String): Boolean;
var
  Attributes: LongWord;
begin
  Attributes := GetFileAttributes(Path);
  Result := (Attributes <> $FFFFFFFF) and ((Attributes and $400) <> 0);
end;

function ModeProblem: String;
begin
  Result := '';
  if (RequestedMode <> '') and (ModeIndex(RequestedMode) < 0) then
    Result := 'INDEXINGMODE must be service, helper, administrator, or manual.'
  else if IndexingPage.SelectedValueIndex = 0 then
  begin
    if not IsAdminInstallMode then
      Result := 'The Everywhere Service requires an installation for all users. Choose another indexing mode for a per-user installation.'
    else if CompareText(RemoveBackslashUnlessRoot(WizardDirValue), ExpandConstant(ServiceDir)) <> 0 then
      Result := 'Install to the default Program Files folder to use the Everywhere Service. Choose another indexing mode for a custom folder.'
    else if IsReparsePoint(ExpandConstant('{commonpf64}')) or IsReparsePoint(WizardDirValue) or
      IsReparsePoint(AddBackslash(WizardDirValue) + 'everywhered.exe') then
      Result := 'The Everywhere Service needs a Program Files folder and executable without filesystem redirects.'
    else if RegKeyExists(HKLM, ServiceKey) and not OwnsService then
      Result := 'A different service is already registered as EverywhereIndex.';
  end;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Problem: String;
begin
  Result := True;
  if (CurPageID = wpReady) and not WizardSilent and WindowRuns(WizardDirValue) then
    Result := TaskDialogMsgBox('Everywhere is running', 'Close it and continue installing?', mbConfirmation,
      MB_OKCANCEL, ['&Close and continue'], 0) = IDOK;
  if CurPageID <> IndexingPage.ID then Exit;
  Problem := ModeProblem;
  if Problem <> '' then
  begin
    SuppressibleMsgBox(Problem, mbError, MB_OK, IDOK);
    Result := False;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
begin
  LoadPreviousMode;
  Result := ModeProblem;
  if Result <> '' then
    Exit;
  if not ClosePrograms(WizardDirValue) then
  begin
    Result := 'Everywhere is running and could not be closed. Close it, then try again.';
    Exit;
  end;
  if not IsAdminInstallMode or
    (CompareText(RemoveBackslashUnlessRoot(WizardDirValue), ExpandConstant(ServiceDir)) <> 0) then Exit;
  if OwnsService then
  begin
    Code := RunServiceCommand('stop ' + ServiceName);
    // 1060: it was removed while it ran, and is gone by now. 1062: it does not run.
    if (Code <> 0) and (Code <> 1060) and (Code <> 1062) then
    begin
      Result := 'Could not stop the Everywhere Service (error ' + IntToStr(Code) + ').';
      Exit;
    end;
  end;
  // The stop is only asked for: its program can be replaced once it has ended.
  if not ClosePrograms(WizardDirValue) then
    Result := 'The Everywhere Service does not stop. Restart Windows, then try again.';
end;

procedure ConfigureService;
var
  Code: Integer;
  Registered: Boolean;
begin
  if IndexingPage.SelectedValueIndex <> 0 then
  begin
    if IsAdminInstallMode and OwnsService and
      (CompareText(ExpandConstant('{app}'), ExpandConstant(ServiceDir)) = 0) then
    begin
      Code := RunServiceCommand('delete ' + ServiceName);
      if (Code <> 0) and (Code <> 1060) then
        RaiseException('Could not remove the Everywhere Service (error ' + IntToStr(Code) + ').');
    end;
    Exit;
  end;
  // One that was removed while it ran keeps its name until it is gone.
  Code := 0;
  while OwnsService and RegValueExists(HKLM, ServiceKey, 'DeleteFlag') and (Code < 40) do
  begin
    Sleep(250);
    Code := Code + 1;
  end;
  if not OwnsService then
    Registered := RunAdminCommand('create ' + ServiceName + ' binPath= "' +
      '\"' + ExpandConstant('{app}\everywhered.exe') + '\" --service"' +
      ' start= auto displayName= "Everywhere ({#AppVersion})"')
  else
    // LocalSystem is the account Everything's service uses, and the service scans as it.
    Registered := RunAdminCommand('config ' + ServiceName + ' obj= LocalSystem displayName= "Everywhere ({#AppVersion})"');
  if Registered then
    RunAdminCommand('start ' + ServiceName);
end;

// The settings file the program reads: in the installation folder when its settings are kept there, else the user's.
function SettingsFile: String;
begin
  if StoragePage.SelectedValueIndex = 1 then
    Result := ExpandConstant('{app}\Everywhere\Everywhere.ini')
  else
    Result := AddBackslash(GetEnv('APPDATA')) + 'Everywhere\Everywhere.ini';
end;

// "Automatically index FAT volumes": `fat` joins the auto-include-fixed line of the backend's config file (as
// -enable-auto-index-fat-volumes does for fixed volumes), keeping the kinds already there. The file is UTF-8 without a
// byte order mark; the rest of it is written back byte for byte.
procedure IncludeFixedFat;
var
  Path: String;
  Text, Line, Done: AnsiString;
  Cut: Integer;
  Found: Boolean;
begin
  Path := AddBackslash(GetEnv('LOCALAPPDATA')) + 'Everywhere\everywhered.conf';
  ForceDirectories(ExtractFileDir(Path));
  if not LoadStringFromFile(Path, Text) then
    Text := '';
  // The installer of 1.0.0 wrote one.
  if Copy(Text, 1, 3) = #$EF#$BB#$BF then
    Delete(Text, 1, 3);
  Found := False;
  Done := '';
  while Length(Text) > 0 do
  begin
    Cut := Pos(#10, Text);
    if Cut = 0 then
      Cut := Length(Text);
    Line := Copy(Text, 1, Cut);
    Delete(Text, 1, Cut);
    if (Pos('auto-include-fixed', Trim(Line)) = 1) and (Pos('=', Line) > 0) then
    begin
      Found := True;
      if Pos('fat', Lowercase(Line)) = 0 then
      begin
        if Trim(Copy(Line, Pos('=', Line) + 1, Length(Line))) = '' then
          Line := 'auto-include-fixed = fat' + #13#10
        else
          Line := TrimRight(Line) + ', fat' + #13#10;
      end;
    end;
    Done := Done + Line;
  end;
  if not Found then
  begin
    if (Done <> '') and (Copy(Done, Length(Done), 1) <> #10) then
      Done := Done + #13#10;
    Done := Done + 'auto-include-fixed = fat' + #13#10;
  end;
  if not SaveStringToFile(Path, Done, False) then
    RaiseException('Could not turn on indexing of FAT volumes in ' + Path + '.');
end;

// The options for the current user are set by the program itself, run as that user; a run that fails is reported, as
// Everything's installer reports "Failed to execute user command".
procedure RunUserCommand(Params: String);
var
  Code: Integer;
begin
  if ExecAsOriginalUser(ExpandConstant('{app}\everywhere.exe'), Params, ExpandConstant('{app}'), SW_HIDE,
    ewWaitUntilTerminated, Code) and (Code = 0) then
    Exit;
  Log('Failed to execute user command: everywhere.exe ' + Params + ' (error ' + IntToStr(Code) + ')');
  SuppressibleMsgBox('Failed to execute user command:' + #13#10 + 'everywhere.exe ' + Params + #13#10#13#10 +
    'Unable to run user command (error ' + IntToStr(Code) + ').', mbError, MB_OK, IDOK);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Marker: String;
begin
  if CurStep <> ssPostInstall then
    Exit;
  ConfigureService;
  if WizardIsTaskSelected('checkupdates') then
  begin
    ForceDirectories(ExtractFileDir(SettingsFile));
    if not SetIniString('options', 'checkUpdates', 'true', SettingsFile) then
      RaiseException('Could not turn on the check for updates in ' + SettingsFile + '.');
  end;
  if WizardIsTaskSelected('fatvolumes') then
    IncludeFixedFat;
  if WizardIsTaskSelected('startup') then
    RunUserCommand('-install-run-on-system-startup');
  if WizardIsTaskSelected('foldermenu') then
    RunUserCommand('-install-folder-context-menu');
  if WizardIsTaskSelected('urlprotocol') then
    RunUserCommand('-install-url-protocol');
  if WizardIsTaskSelected('efuassociation') then
    RunUserCommand('-install-efu-association');
  if not SaveStringToFile(ExpandConstant('{app}\indexing-mode'), ModeName(IndexingPage.SelectedValueIndex), False) then
    RaiseException('Could not save the indexing mode.');
  Marker := ExpandConstant('{app}\portable-settings');
  if StoragePage.SelectedValueIndex = 1 then
  begin
    if not SaveStringToFile(Marker, '1', False) then
      RaiseException('Could not select the installation folder for settings.');
  end
  else if StoragePageVisited and FileExists(Marker) and not DeleteFile(Marker) then
    RaiseException('Could not select the Windows profile folder for settings.');
end;

// Where the user's settings and data are: beside the program when its settings are kept there. Empty when they are of
// another account than the one that uninstalls (an administrator's), whose folders are not the user's.
function DataFolders: TArrayOfString;
begin
  if FileExists(ExpandConstant('{app}\portable-settings')) then
  begin
    SetArrayLength(Result, 1);
    Result[0] := ExpandConstant('{app}\Everywhere');
  end
  else if (GetEnv('APPDATA') <> '') and (GetEnv('LOCALAPPDATA') <> '') and (RunHelper('--desktop-user') = 10) then
  begin
    SetArrayLength(Result, 2);
    Result[0] := AddBackslash(GetEnv('APPDATA')) + 'Everywhere';
    Result[1] := AddBackslash(GetEnv('LOCALAPPDATA')) + 'Everywhere';
  end;
end;

// The folder the user chose for the index (`database-location`), empty without one.
function DatabaseLocation(Folders: TArrayOfString): String;
var
  Lines: TArrayOfString;
  Index: Integer;
begin
  Result := '';
  if (GetArrayLength(Folders) > 0) and
    LoadStringsFromFile(AddBackslash(Folders[GetArrayLength(Folders) - 1]) + 'everywhered.conf', Lines) then
    for Index := 0 to GetArrayLength(Lines) - 1 do
      if (Pos('database-location', Trim(Lines[Index])) = 1) and (Pos('=', Lines[Index]) > 0) then
        Result := Trim(Copy(Lines[Index], Pos('=', Lines[Index]) + 1, Length(Lines[Index])));
end;

var
  Folders: TArrayOfString;
  RemoveData: Boolean;

// Everything is asked before anything is changed: Cancel leaves it all as it was.
procedure AskBeforeUninstalling;
var
  Text, Location: String;
  Index: Integer;
begin
  Folders := DataFolders;
  // Without a window nothing is asked, and the data stays unless this switch is given.
  RemoveData := UninstallSilent and (ExpandConstant('{param:REMOVEDATA|0}') = '1');
  if UninstallSilent then
    Exit;
  if WindowRuns(ExpandConstant('{app}')) and
    (TaskDialogMsgBox('Everywhere is running', 'Close it and continue uninstalling?', mbConfirmation,
      MB_OKCANCEL, ['&Close and continue'], 0) <> IDOK) then
    Abort;
  if GetArrayLength(Folders) = 0 then
  begin
    if TaskDialogMsgBox('Settings and data are kept', 'You uninstall as another account than the one that is signed in. ' +
      'The settings and data of Everywhere stay in the Everywhere folders of each user''s %APPDATA% and %LOCALAPPDATA%.',
      mbInformation, MB_OKCANCEL, ['&Continue'], 0) <> IDOK then
      Abort;
    Exit;
  end;
  Text := 'These are the settings, bookmarks, filters, search and run history, and the index, in:' + #13#10;
  for Index := 0 to GetArrayLength(Folders) - 1 do
    Text := Text + #13#10 + Folders[Index];
  Location := DatabaseLocation(Folders);
  if Location <> '' then
    Text := Text + #13#10#13#10 + 'The index is in a folder you chose and stays in any case: ' + Location;
  if IsAdminInstallMode then
    Text := Text + #13#10#13#10 + 'Settings and data of other accounts are never removed.';
  case TaskDialogMsgBox('Keep your Everywhere settings and data?', Text, mbConfirmation,
    MB_YESNOCANCEL, ['&Keep', '&Remove'], 0) of
    IDYES: RemoveData := False;
    IDNO: RemoveData := True;
  else
    Abort;
  end;
end;

// Folders that were there before Setup ran, as after an uninstallation that was cut short, are not in its log: the empty
// ones go too.
procedure RemoveEmptyFolders;
var
  Found: TFindRec;
  Folder: String;
begin
  Folder := AddBackslash(ExpandConstant('{app}'));
  // Windows makes these beside settings that are kept in the installation folder.
  RemoveDir(Folder + 'Microsoft\Windows\Caches');
  RemoveDir(Folder + 'Microsoft\Windows');
  if FindFirst(Folder + '*', Found) then
  try
    repeat
      if (Found.Name <> '.') and (Found.Name <> '..') and (Found.Attributes and $410 = $10) then
        RemoveDir(Folder + Found.Name);
    until not FindNext(Found);
  finally
    FindClose(Found);
  end;
  RemoveDir(ExpandConstant('{app}'));
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Index: Integer;
  Closed: Boolean;
begin
  if CurUninstallStep = usPostUninstall then
    RemoveEmptyFolders;
  if CurUninstallStep = usAppMutexCheck then
    AskBeforeUninstalling;
  if CurUninstallStep <> usUninstall then
    Exit;
  Closed := ClosePrograms(ExpandConstant('{app}'));
  if IsAdminInstallMode and OwnsService and
    (CompareText(ExpandConstant('{app}'), ExpandConstant(ServiceDir)) = 0) then
  begin
    RunServiceCommand('stop ' + ServiceName);
    RunServiceCommand('delete ' + ServiceName);
    // The stop is only asked for: the program goes once it has ended.
    Closed := ClosePrograms(ExpandConstant('{app}')) and Closed;
  end;
  if not Closed then
    SuppressibleMsgBox('Everywhere could not be closed. Some of its files stay in ' + ExpandConstant('{app}') +
      ' until you remove them.', mbError, MB_OK, IDOK);
  if RemoveData then
    for Index := 0 to GetArrayLength(Folders) - 1 do
      if RunHelper('--remove-data "' + Folders[Index] + '"') <> 0 then
        SuppressibleMsgBox('Could not remove all of ' + Folders[Index] + '.', mbError, MB_OK, IDOK);
end;
