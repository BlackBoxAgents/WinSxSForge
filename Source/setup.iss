; Makes WinSxSForge_Setup.exe from dist\ with Inno Setup 6.3 or newer. Run it through build.ps1 -Setup
#define Program "..\dist\WinSxSForge.exe"
#define Version GetStringFileInfo(Program, "ProductVersion")

[Setup]
; Never change AppId: an update finds the installed program by it
AppId={{7B0B5F0C-6A53-4C3E-9C0E-5B1B5D2A9E41}
AppName=WinSxSForge
AppVersion={#Version}
AppVerName=WinSxSForge {#Version}
VersionInfoVersion={#GetVersionNumbersString(Program)}
DefaultDirName={autopf}\WinSxSForge
DisableDirPage=no
; An update stays in the folder of the installed program
UsePreviousAppDir=yes
DisableProgramGroupPage=yes
; For all users in Program Files; the first page also offers "only for me", which needs no administrator
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.26100
; [Code] below closes the program, and asks first. Windows would end it even while it works
CloseApplications=no
UninstallDisplayIcon={app}\WinSxSForge.exe
SetupIconFile=gui\app.ico
WizardStyle=modern
OutputDir=..\release
OutputBaseFilename=WinSxSForge_Setup
Compression=lzma2
SolidCompression=yes

[Code]
function FindWindowEx(Parent, After: HWND; ClassName: String; Title: UINT_PTR): HWND; external 'FindWindowExW@user32.dll stdcall';
function GetWindowThreadProcessId(Window: HWND; var Process: DWORD): DWORD; external 'GetWindowThreadProcessId@user32.dll stdcall';
function IsIconic(Window: HWND): BOOL; external 'IsIconic@user32.dll stdcall';
function ShowWindowAsync(Window: HWND; Show: Integer): BOOL; external 'ShowWindowAsync@user32.dll stdcall';
function SetForegroundWindow(Window: HWND): BOOL; external 'SetForegroundWindow@user32.dll stdcall';

// Goes through the programs that run from this folder. Helpers are those that an AI program started with --ai: they have no window and only read, so they can be ended at any time.
// All others are asked to close if Ask is set, and never ended: the window itself asks before it stops its work. Others gets a line for each
procedure Look(Dir: String; EndHelpers, Ask: Boolean; var Helpers: Integer; var Others: String);
var
  Locator, Service, Found, One: Variant;
  Path, Command, Line: String;
  I: Integer;
  Process, Id: DWORD;
  Window: HWND;
begin
  Helpers := 0;
  Others := '';
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\cimv2');
    Found := Service.ExecQuery('SELECT * FROM Win32_Process WHERE Name = "WinSxSForge.exe"');
    for I := 0 to Found.Count - 1 do begin
      One := Found.ItemIndex(I);
      Id := One.ProcessId;
      Path := '';
      Command := '';
      if not VarIsNull(One.ExecutablePath) then Path := One.ExecutablePath;
      if not VarIsNull(One.CommandLine) then Command := One.CommandLine + ' ';
      StringChangeEx(Command, '"', ' ', True);
      if Path = '' then                 // of another user or an administrator: it can be this one
        Others := Others + #13#10 + '- WinSxSForge of another user or an administrator, process ' + IntToStr(Id)
      else if CompareText(Path, AddBackslash(Dir) + 'WinSxSForge.exe') <> 0 then
        continue
      else if Pos(' --ai ', Command) > 0 then begin
        Helpers := Helpers + 1;
        if EndHelpers then try One.Terminate(0); except Log(GetExceptionMessage); end;   // it can have ended by itself
      end else begin
        Line := '- WinSxSForge without a window on this desktop, perhaps of another user, process ';
        Window := 0;
        repeat
          Window := FindWindowEx(0, Window, 'WinSxSForge', 0);
          if (Window <> 0) and (GetWindowThreadProcessId(Window, Process) <> 0) and (Process = Id) then begin
            Line := '- the WinSxSForge window, process ';
            if Ask then begin
              if IsIconic(Window) then ShowWindowAsync(Window, 9);
              SetForegroundWindow(Window);    // its question must not come up behind the setup
              PostMessage(Window, $10, 0, 0); // WM_CLOSE
            end;
          end;
        until Window = 0;
        Others := Others + #13#10 + Line + IntToStr(Id);
      end;
    end;
  except
    Log('Cannot list the programs: ' + GetExceptionMessage);
    if CheckForMutexes('Global\WinSxSForge') then Others := #13#10 + '- WinSxSForge.exe (Task Manager shows it under Details)';
  end;
end;

// False: it is still open, and the user does not want to go on
function ProgramClosed(Dir: String): Boolean;
var
  Helpers, I: Integer;
  Others, Text: String;
begin
  Look(Dir, False, False, Helpers, Others);
  Result := (Helpers = 0) and (Others = '');
  if Result then exit;
  Text := 'Still open:' + Others;
  if Helpers > 0 then Text := Text + #13#10 + '- ' + IntToStr(Helpers) + ' without a window, started by an AI program such as Claude to read what WinSxSForge does. Closing that is safe. The AI program may need a restart to read again.';
  if Others <> '' then Text := Text + #13#10#13#10 + 'If WinSxSForge is working, it asks you before it stops.';
  if SuppressibleTaskDialogMsgBox('Close WinSxSForge and go on?', Text, mbConfirmation, MB_OKCANCEL, ['Close it and go on', 'Cancel'], 0, IDCANCEL) <> IDOK then exit;
  repeat
    Look(Dir, True, True, Helpers, Others);
    for I := 1 to 20 do begin                 // 10 seconds
      Sleep(500);
      Look(Dir, True, False, Helpers, Others);
      Result := (Helpers = 0) and (Others = '');
      if Result then exit;
    end;
    if Others = '' then Others := #13#10 + '- a helper that could not be closed, or that an AI program starts again. Close the AI program.';
  until SuppressibleTaskDialogMsgBox('WinSxSForge is still open', 'It may be working, or have a question open. Look at its window, then try again.' + #13#10 + Others, mbError, MB_RETRYCANCEL, ['Try again', 'Cancel'], 0, IDCANCEL) <> IDRETRY;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  if not ProgramClosed(ExpandConstant('{app}')) then Result := 'WinSxSForge is still open. Nothing was installed.';
end;

// An AI program can have started a helper again since then
procedure EndHelpers;
var
  Helpers: Integer;
  Others: String;
begin
  Look(ExpandConstant('{app}'), True, False, Helpers, Others);
end;

// After the question whether to remove the program
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if (CurUninstallStep = usAppMutexCheck) and not ProgramClosed(ExpandConstant('{app}')) then Abort;
end;

// For all users only Program Files: in a folder that every user can change, anybody could replace the program. An administrator can still give /DIR=
// If it is installed in another folder already, the page is shown: an update must not stay there without a word
function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = wpSelectDir) and IsAdminInstallMode
    and (Pos(AddBackslash(Lowercase(ExpandConstant('{autopf}'))), Lowercase(ExpandFileName(WizardDirValue))) = 1);
end;

[Tasks]
Name: desktopicon; Description: "Put an icon on the &desktop"
Name: startmenu; Description: "Add it to the &Start menu"

[Files]
Source: "..\dist\WinSxSForge.exe"; DestDir: "{app}"; Flags: ignoreversion; BeforeInstall: EndHelpers
Source: "..\dist\*"; Excludes: "\WinSxSForge.exe"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autodesktop}\WinSxSForge"; Filename: "{app}\WinSxSForge.exe"; Tasks: desktopicon
Name: "{autoprograms}\WinSxSForge"; Filename: "{app}\WinSxSForge.exe"; Tasks: startmenu

[Run]
; As the user, not as administrator: Explorer hands it to the desktop of the user. Not runasoriginaluser: its helper fails with "CallSpawnServer: Unexpected response" when an antivirus holds a new program for a check
Filename: "{win}\explorer.exe"; Parameters: """{app}\WinSxSForge.exe"""; Description: "Start WinSxSForge"; Flags: nowait postinstall skipifsilent runascurrentuser
