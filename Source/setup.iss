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
DisableProgramGroupPage=yes
; For all users in Program Files; the first page also offers "only for me", which needs no administrator
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.26100
; The program holds this while it runs. The setup waits for the user to close it, and never ends it: it could be working
AppMutex=Global\WinSxSForge
CloseApplications=no
UninstallDisplayIcon={app}\WinSxSForge.exe
SetupIconFile=gui\app.ico
WizardStyle=modern
OutputDir=..\release
OutputBaseFilename=WinSxSForge_Setup
Compression=lzma2
SolidCompression=yes

[Tasks]
Name: desktopicon; Description: "Put an icon on the &desktop"
Name: startmenu; Description: "Add it to the &Start menu"

[Files]
Source: "..\dist\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autodesktop}\WinSxSForge"; Filename: "{app}\WinSxSForge.exe"; Tasks: desktopicon
Name: "{autoprograms}\WinSxSForge"; Filename: "{app}\WinSxSForge.exe"; Tasks: startmenu

[Run]
; As the user, not as administrator: the program needs no such rights
Filename: "{app}\WinSxSForge.exe"; Description: "Start WinSxSForge"; Flags: nowait postinstall skipifsilent runasoriginaluser
