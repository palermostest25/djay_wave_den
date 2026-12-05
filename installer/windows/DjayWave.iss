; djay Wave for Windows: installs for the signed-in user (no administrator needed), with Start menu and desktop
; shortcuts and an uninstaller. djay Pro itself comes from the Microsoft Store.
; Built by CI: iscc /DAppVersion=x.y.z installer\windows\DjayWave.iss, with the app in dist\.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif

[Setup]
AppId={{4C1D8E2B-7A3F-4B9C-9E5D-2F6A8B0C3D71}
AppName=djay Wave
AppVersion={#AppVersion}
AppVerName=djay Wave {#AppVersion}
AppPublisher=djay Wave contributors
AppPublisherURL=https://github.com/palermostest25/djay_wave_den
AppSupportURL=https://github.com/palermostest25/djay_wave_den/issues
AppUpdatesURL=https://github.com/palermostest25/djay_wave_den/releases
DefaultDirName={localappdata}\Programs\djay Wave
DefaultGroupName=djay Wave
DisableProgramGroupPage=yes
DisableDirPage=auto
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=..\..\dist
OutputBaseFilename=djay-Wave-Setup-Windows-x64
SetupIconFile=..\..\app\resources\icon.ico
UninstallDisplayIcon={app}\djay Wave.exe
UninstallDisplayName=djay Wave
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
CloseApplications=force
RestartApplications=no
VersionInfoVersion={#AppVersion}
VersionInfoProductName=djay Wave

[Messages]
WelcomeLabel2=This installs djay Wave {#AppVersion}, the XDJ-AZ style deck screen and touch browser for Algoriddim djay Pro.%n%ndjay Pro comes from the Microsoft Store.

[Tasks]
Name: "desktopicon"; Description: "Put djay Wave on the desktop"
Name: "startup"; Description: "Start djay Wave when I sign in"; Flags: unchecked
Name: "djaccount"; Description: "Set djay Wave up on the DJ account Rekordbox Wave made (Windows IoT; needs administrator permission)"; Flags: unchecked

[Files]
Source: "..\..\dist\djay Wave.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\djay Wave"; Filename: "{app}\djay Wave.exe"
Name: "{autodesktop}\djay Wave"; Filename: "{app}\djay Wave.exe"; Tasks: desktopicon
Name: "{userstartup}\djay Wave"; Filename: "{app}\djay Wave.exe"; Tasks: startup

[Run]
; The administrator window that sets up Rekordbox Wave's DJ account (also: Settings > SYSTEM in Wave).
Filename: "{app}\djay Wave.exe"; Parameters: "--dj-account"; Verb: runas; Flags: shellexec waituntilterminated skipifsilent; Tasks: djaccount
Filename: "{app}\djay Wave.exe"; Description: "Start djay Wave"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; What an update leaves beside Wave.
Type: files; Name: "{app}\djay Wave.old.exe"
