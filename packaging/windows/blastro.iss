; BLastro Inno Setup Installer Script
; Registers BLastro in Windows "Open With" menus without overriding default file associations.

#ifndef MyAppVersion
  #define MyAppVersion "0.6.2"
#endif
#ifndef SourceDir
  #define SourceDir "dist"
#endif
#ifndef OutputDir
  #define OutputDir "out"
#endif

[Setup]
AppId={{8F4C2B91-6E3A-4D7F-9A12-5C8B3E7D4106}
AppName=BLastro
AppVersion={#MyAppVersion}
AppPublisher=Benjamin Land
AppPublisherURL=https://github.com/BenLand100/blastro
AppSupportURL=https://github.com/BenLand100/blastro/issues
AppUpdatesURL=https://github.com/BenLand100/blastro/releases
DefaultDirName={autopf}\BLastro
DefaultGroupName=BLastro
AllowNoIcons=yes
LicenseFile=..\..\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=BLastro-{#MyAppVersion}-windows-x86_64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ChangesAssociations=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "openwith"; Description: "Register BLastro in the 'Open With' menu for FITS, XISF, TIFF, PNG, and JPEG files (does not change default apps)"; GroupDescription: "File Integration:"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\BLastro"; Filename: "{app}\blastro.exe"
Name: "{group}\{cm:UninstallProgram,BLastro}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\BLastro"; Filename: "{app}\blastro.exe"; Tasks: desktopicon

[Registry]
; Register BLastro under Applications\blastro.exe so Windows shows it in "Open With"
; without modifying existing default file associations.
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "BLastro"; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\blastro.exe"" ""%1"""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".fits"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".fit"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".fts"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".fz"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".xisf"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".tif"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".tiff"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".png"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".jpg"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\blastro.exe\SupportedTypes"; ValueType: string; ValueName: ".jpeg"; ValueData: ""; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\.fits\OpenWithList\blastro.exe"; ValueType: none; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\.fit\OpenWithList\blastro.exe"; ValueType: none; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\.fts\OpenWithList\blastro.exe"; ValueType: none; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\.fz\OpenWithList\blastro.exe"; ValueType: none; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\.xisf\OpenWithList\blastro.exe"; ValueType: none; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\.tif\OpenWithList\blastro.exe"; ValueType: none; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\.tiff\OpenWithList\blastro.exe"; ValueType: none; Flags: uninsdeletekey; Tasks: openwith

[Run]
Filename: "{app}\blastro.exe"; Description: "{cm:LaunchProgram,BLastro}"; Flags: nowait postinstall skipifsilent
