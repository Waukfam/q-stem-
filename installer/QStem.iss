; =============================================================================
;  Q Stem — Windows installer (Inno Setup 6)
;
;  Built automatically by .github/workflows/build.yml. To build by hand:
;    iscc /DAppVersion=0.0.1 /DArtefactsDir=..\build\QStem_artefacts\Release installer\QStem.iss
;
;  Installs:
;    - Q Stem.vst3  ->  C:\Program Files\Common Files\VST3\   (where every DAW looks)
;    - Q Stem.exe   ->  C:\Program Files\Q Stem\              (standalone app)
;    - Runtime\     ->  C:\Program Files\Q Stem\Runtime\      (ONNX Runtime + DirectML, for the GPU)
;    - Models\      ->  C:\Program Files\Q Stem\Models\       (separation models: HTDemucs, HTDemucs-FT, Mel-Band RoFormer)
;      The plugin finds these through the Program Files folder too.
;    - A Start menu shortcut, and an optional desktop shortcut
; =============================================================================

#ifndef AppVersion
  #define AppVersion "0.0.0-dev"
#endif

#ifndef ArtefactsDir
  #define ArtefactsDir "..\build\QStem_artefacts\Release"
#endif

#ifndef BundleDir
  #define BundleDir "..\bundle"
#endif

#ifndef OutputDir
  #define OutputDir "..\dist"
#endif

#define AppName      "Q Stem"
#define AppPublisher "Waukfam"
#define AppExeName   "Q Stem.exe"

[Setup]
; A fixed AppId lets new versions upgrade in place instead of installing twice.
; Never change this GUID.
AppId={{6E0B1C4A-8F57-4C1E-9B7A-2D5F3A91C0E7}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
; Publisher details shown in the installer's file Properties (Details tab).
; Note: these don't stop Windows SmartScreen ("Windows protected your PC");
; only code signing does, see README > Windows SmartScreen.
VersionInfoVersion={#AppVersion}
VersionInfoCompany={#AppPublisher}
VersionInfoProductName={#AppName}
VersionInfoDescription={#AppName} installer (stem separation and key analysis)
VersionInfoCopyright=(c) {#AppPublisher}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\{#AppExeName}
OutputDir={#OutputDir}
OutputBaseFilename=QStem-{#AppVersion}-Windows-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
; Writing to Common Files\VST3 needs admin rights.
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Close a running Q Stem (or a DAW holding the plugin) before replacing files.
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut for the standalone app"; GroupDescription: "Shortcuts:"; Flags: unchecked

[InstallDelete]
; Remove the previous plugin bundle first so no stale files linger after upgrades.
Type: filesandordirs; Name: "{commoncf64}\VST3\{#AppName}.vst3"
Type: filesandordirs; Name: "{app}\Runtime"

[Files]
; VST3 plugin bundle (a folder), copied whole.
Source: "{#ArtefactsDir}\VST3\{#AppName}.vst3\*"; DestDir: "{commoncf64}\VST3\{#AppName}.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs
; Standalone app
Source: "{#ArtefactsDir}\Standalone\{#AppExeName}"; DestDir: "{app}"; Flags: ignoreversion
; Separation runtime and model (shared by the app and the plugin)
Source: "{#BundleDir}\Runtime\*"; DestDir: "{app}\Runtime"; Flags: ignoreversion
Source: "{#BundleDir}\Models\*.onnx"; DestDir: "{app}\Models"; Flags: ignoreversion

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\{#AppName}.vst3"
Type: filesandordirs; Name: "{app}\Runtime"
Type: filesandordirs; Name: "{app}\Models"

[Run]
Filename: "{app}\{#AppExeName}"; Description: "Open Q Stem now"; Flags: nowait postinstall skipifsilent unchecked
