#define MyAppName "EVO Desktop"
#define MyAppVersion "1.1.0-dev"
#define MyAppPublisher "EVO"
#define MyAppExeName "EVO Desktop.exe"

[Setup]
AppId={{9E7AF0D5-EA49-4B61-92CB-D60D14C8F7E6}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\EVO Desktop
DefaultGroupName=EVO Desktop
DisableProgramGroupPage=yes
OutputDir=installer
OutputBaseFilename=EVO-Desktop-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
UninstallDisplayIcon={app}\{#MyAppExeName}
SetupIconFile=generated\evo-desktop.ico

[Languages]
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"

[Tasks]
Name: "desktopicon"; Description: "Crear acceso directo en el escritorio"; GroupDescription: "Accesos directos:"; Flags: unchecked
Name: "autostart"; Description: "Iniciar EVO Desktop con Windows"; GroupDescription: "Inicio:"; Flags: unchecked
Name: "firewall"; Description: "Permitir EVO Watch en la LAN privada (TCP 9443)"; GroupDescription: "Red segura:"; Flags: checkedonce

[Files]
Source: "dist\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "tools\install_evo_desktop_firewall.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion
Source: "tools\remove_evo_desktop_firewall.ps1"; DestDir: "{app}\tools"; Flags: ignoreversion

[Icons]
Name: "{group}\EVO Desktop"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\EVO Desktop"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "EVO Desktop"; ValueData: """{app}\{#MyAppExeName}"" --minimized"; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\tools\install_evo_desktop_firewall.ps1"" -Executable ""{app}\{#MyAppExeName}"" -Port 9443"; Flags: runhidden waituntilterminated; Tasks: firewall
Filename: "{app}\{#MyAppExeName}"; Description: "Abrir EVO Desktop"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "taskkill.exe"; Parameters: "/IM ""{#MyAppExeName}"" /F"; Flags: runhidden; RunOnceId: "StopEvoDesktop"
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\tools\remove_evo_desktop_firewall.ps1"""; Flags: runhidden waituntilterminated; RunOnceId: "RemoveEvoFirewall"
