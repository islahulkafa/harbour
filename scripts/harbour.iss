#ifndef MyAppVersion
  #define MyAppVersion "0.0.1"
#endif
#ifndef BuildDir
  #define BuildDir "..\build-release\src"
#endif
#ifndef RepoRoot
  #define RepoRoot ".."
#endif
#ifndef OutputDir
  #define OutputDir "..\dist"
#endif

[Setup]
AppId={{8F6E6A94-5D4B-4E93-B9E4-6C8F4B9B3F12}
AppName=Harbour
AppVersion={#MyAppVersion}
AppVerName=Harbour {#MyAppVersion}
AppPublisher=Harbour Contributors
AppPublisherURL=https://github.com/islahulkafa/harbour
AppSupportURL=https://github.com/islahulkafa/harbour/issues
AppUpdatesURL=https://github.com/islahulkafa/harbour/releases
DefaultDirName={autopf}\Harbour
DefaultGroupName=Harbour
AllowNoIcons=yes
LicenseFile={#RepoRoot}\LICENSE
SetupIconFile={#RepoRoot}\assets\harbour.ico
UninstallDisplayIcon={app}\harbour.exe
OutputDir={#OutputDir}
OutputBaseFilename=harbour-{#MyAppVersion}-win64-setup
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "associate_torrent"; Description: "Associate .torrent files with Harbour"; GroupDescription: "File and protocol associations:"
Name: "associate_magnet"; Description: "Register magnet: URI handler with Harbour"; GroupDescription: "File and protocol associations:"

[Files]
Source: "{#BuildDir}\harbour.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\harbour_cli.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RepoRoot}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Harbour"; Filename: "{app}\harbour.exe"
Name: "{group}\{cm:UninstallProgram,Harbour}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Harbour"; Filename: "{app}\harbour.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\.torrent"; ValueType: string; ValueName: ""; ValueData: "Harbour.Torrent"; Flags: uninsdeletevalue; Tasks: associate_torrent
Root: HKCU; Subkey: "Software\Classes\Harbour.Torrent"; ValueType: string; ValueName: ""; ValueData: "BitTorrent Metadata File"; Flags: uninsdeletekey; Tasks: associate_torrent
Root: HKCU; Subkey: "Software\Classes\Harbour.Torrent\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\harbour.exe"",0"; Tasks: associate_torrent
Root: HKCU; Subkey: "Software\Classes\Harbour.Torrent\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\harbour.exe"" ""%1"""; Tasks: associate_torrent

Root: HKCU; Subkey: "Software\Classes\magnet"; ValueType: string; ValueName: ""; ValueData: "URL:Magnet URI"; Flags: uninsdeletekey; Tasks: associate_magnet
Root: HKCU; Subkey: "Software\Classes\magnet"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""; Tasks: associate_magnet
Root: HKCU; Subkey: "Software\Classes\magnet\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\harbour.exe"",0"; Tasks: associate_magnet
Root: HKCU; Subkey: "Software\Classes\magnet\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\harbour.exe"" ""%1"""; Tasks: associate_magnet

[Run]
Filename: "{app}\harbour.exe"; Description: "{cm:LaunchProgram,Harbour}"; Flags: nowait postinstall skipifsilent
