; Windows installer for the editor (#297). Per user, so it needs no administrator rights and the editor can
; write beside itself. A stopgap until docs/INSTALLER_PLAN.md's own installer exists. Unsigned (#153).
;   ISCC /DSourceDir=<unzipped release folder> /DAppVersion=2026.1-abc1234 scripts\installer\LuxEngine.iss
#ifndef SourceDir
  #error Pass /DSourceDir=<folder holding Editor.exe>
#endif
#ifndef AppVersion
  #define AppVersion "2026.1"
#endif

[Setup]
AppId={{6B0E4E0B-5C43-4B8E-9B59-2F2B7F3C9A11}
AppName=Lux Studio
AppVersion={#AppVersion}
AppPublisher=Lux Engine
DefaultDirName={localappdata}\Programs\LuxEngine
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
ChangesAssociations=yes
UninstallDisplayIcon={app}\Editor.exe
Compression=lzma2/max
SolidCompression=yes
OutputBaseFilename=LuxEngine-Setup-{#AppVersion}

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Tasks]
Name: desktopicon; Description: "Create a &desktop shortcut"; Flags: unchecked

[Icons]
Name: "{autoprograms}\Lux Studio"; Filename: "{app}\Editor.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\Lux Studio"; Filename: "{app}\Editor.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\.luxproj"; ValueType: string; ValueData: "LuxEngine.Project"; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\LuxEngine.Project"; ValueType: string; ValueData: "LuxEngine Project"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\LuxEngine.Project\DefaultIcon"; ValueType: string; ValueData: "{app}\Editor.exe,0"
Root: HKA; Subkey: "Software\Classes\LuxEngine.Project\shell\open\command"; ValueType: string; ValueData: """{app}\Editor.exe"" ""%1"""

[Run]
Filename: "{app}\Editor.exe"; WorkingDir: "{app}"; Description: "Start Lux Studio"; Flags: nowait postinstall skipifsilent
