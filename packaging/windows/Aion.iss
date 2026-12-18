; Inno Setup 6 script for the Aion Windows installer (issue #33).
; Built by the `windows` CI job after windeployqt has staged the runtime under
; dist/aion-windows-x86_64 — run from anywhere as: ISCC packaging/windows/Aion.iss
; Output: dist/Aion-Setup-windows-x86_64.exe, the exact name ReleaseUpdates::signedPackageUrl
; looks for in a GitHub release (keep both in sync).
;
; v1 ships UNSIGNED by owner decision (issue #33): first launch through the browser download
; shows SmartScreen's "unknown publisher" warning. A code-signing certificate is a separate
; purchase decision; until then each asset carries only its detached GPG .sig, created and
; uploaded on omarchy (docs/windows-release.md).

#define AppName "Aion"
; VERSION lives at the repository root; bin/release bumps it together with the tag.
; ISPP re-evaluates {#AppVersion} as an expression at each use, so FileRead must open
; the file itself (FileOpen(path) → handle) — a bare path argument is a type error.
#define AppVersion FileRead(FileOpen(AddBackslash(SourcePath) + "..\..\VERSION"))

[Setup]
; Fixed forever — changing it orphans old entries in "Apps & features".
AppId={{0AC71818-3D59-4DE7-8F80-244A647B6171}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=maajix
AppPublisherURL=https://github.com/maajix/Aion
AppSupportURL=https://github.com/maajix/Aion/issues
DefaultDirName={autopf}\Aion
DisableProgramGroupPage=yes
; User data (%APPDATA%\Aion) is deliberately never touched by install or uninstall —
; updating and removing the program must not be able to destroy plans.
CloseApplications=yes
; Machine-wide, with the per-user choice offered in the dialog (updater launches this exe).
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\..\dist
OutputBaseFilename=Aion-Setup-windows-x86_64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern

[Languages]
; German.isl ships with the Inno Setup 6 installer (the CI job installs it via Chocolatey).
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"

[Files]
; recurse-subdirs alone is the Inno 6 form — CreateAllSubDirs was removed; windeployqt
; leaves no empty directories, so nothing is lost.
Source: "..\..\dist\aion-windows-x86_64\*"; DestDir: "{app}"; \
  Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\Aion"; Filename: "{app}\aion.exe"
Name: "{autodesktop}\Aion"; Filename: "{app}\aion.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Run]
Filename: "{app}\aion.exe"; Description: "{cm:LaunchProgram,{#AppName}}"; \
  Flags: nowait postinstall skipifsilent
