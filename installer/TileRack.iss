; TileRack installer (Inno Setup 6.3 or later, or Inno Setup 7).
; SPDX-License-Identifier: AGPL-3.0-or-later
; Copyright (C) 2026 The TileRack authors
;
; Normally compiled by tools\release.ps1. By hand:
;   ISCC.exe /DAppVersion=1.0.0 /DStageDir=<stage dir> [/DOutputDir=<dir>] [/DSourceUrl=<url>] installer\TileRack.iss
;
; Defines (all given on the ISCC command line):
;   AppVersion  required. Numeric x.y.z (also used for the file version info).
;   StageDir    folder prepared by tools\release.ps1 (default: build\Dist\stage):
;                 VST3\TileRack.vst3\...            the effect bundle
;                 VST3\TileRack Instrument.vst3\... the instrument bundle
;                 app\TileRack.exe, app\TileRackScanner.exe
;                 docs\LICENSE, docs\THIRD_PARTY_NOTICES.md, docs\README.md
;   OutputDir   where Setup goes (default: dist).
;   SourceUrl   optional. Public source location; adds the publisher/support/update URLs to Add/Remove Programs.
;   SignTool    optional. Name of a sign tool registered with ISCC /S<name>=<command>; signs Setup and the uninstaller.
;   TestMode=1  test build: per-user (no admin rights), everything (VST3 folder and Start-menu shortcuts included) goes
;               under the directory given with /DIR=..., no Add/Remove Programs entry. Used by tools\test-installer.ps1.
;
; The AppId below identifies TileRack installations for upgrades and uninstall. NEVER change it.

#ifndef AppVersion
  #error AppVersion is not defined. Compile with /DAppVersion=x.y.z (tools\release.ps1 does this).
#endif

; SourcePath = this folder with a trailing backslash: the first ExtractFileDir strips the backslash, the second "installer".
#define RepoRoot ExtractFileDir(ExtractFileDir(SourcePath))

#ifndef StageDir
  #define StageDir RepoRoot + "\build\Dist\stage"
#endif

#ifndef OutputDir
  #define OutputDir RepoRoot + "\dist"
#endif

#ifdef TestMode
  #if Int(TestMode, 0) != 0
    #define IsTestMode
  #endif
#endif

#ifdef IsTestMode
  ; Test layout under {app}: Program\ (app + docs), VST3\ (bundles), StartMenu\ (shortcuts), unins000.*
  #define AppDir   "{app}\Program"
  #define Vst3Dir  "{app}\VST3"
  #define GroupDir "{app}\StartMenu"
  #define LockedFileFlags ""
#else
  #define AppDir   "{app}"
  #define Vst3Dir  "{commoncf64}\VST3"
  #define GroupDir "{group}"
  ; A DAW that keeps the plugin loaded locks its DLL: replace / delete it at the next restart in that case.
  #define LockedFileFlags " restartreplace uninsrestartdelete"
#endif

#if !FileExists(StageDir + "\VST3\TileRack.vst3\Contents\x86_64-win\TileRack.vst3")
  #error Stage folder incomplete (no VST3\TileRack.vst3 bundle). Run tools\release.ps1, or pass /DStageDir=<dir>.
#endif

[Setup]
#ifdef IsTestMode
AppId={{FA430891-B1DA-4BD0-A6E5-6D5465F6DD07}-TestMode
#else
AppId={{FA430891-B1DA-4BD0-A6E5-6D5465F6DD07}
#endif
AppName=TileRack
AppVersion={#AppVersion}
AppVerName=TileRack {#AppVersion}
AppPublisher=TileRack
AppCopyright=Copyright (C) 2026 The TileRack authors
#ifdef SourceUrl
AppPublisherURL={#SourceUrl}
AppSupportURL={#SourceUrl}
AppUpdatesURL={#SourceUrl}
#endif
AppComments=Hosts VST3 plugins and tiles their editor windows. Free software under the GNU AGPL v3 or later.
VersionInfoVersion={#AppVersion}
VersionInfoProductVersion={#AppVersion}
VersionInfoProductName=TileRack
VersionInfoCompany=TileRack
VersionInfoCopyright=Copyright (C) 2026 The TileRack authors
VersionInfoDescription=TileRack Setup
UninstallDisplayName=TileRack
UninstallDisplayIcon={uninstallexe}

LicenseFile={#RepoRoot}\LICENSE
InfoBeforeFile={#RepoRoot}\docs\INSTALLER_README.txt
#if FileExists(RepoRoot + "\resources\icons\TileRack.ico")
SetupIconFile={#RepoRoot}\resources\icons\TileRack.ico
#else
  #pragma message "resources\icons\TileRack.ico not found: Setup uses the default icon"
#endif

#if Ver >= EncodeVer(7, 0, 0, 0)
; Inno Setup 7: a native 64-bit Setup.exe (Inno Setup 6 builds a 32-bit one that installs in 64-bit mode).
SetupArchitecture=x64
#endif
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0

DefaultGroupName=TileRack
DisableProgramGroupPage=yes
AllowNoIcons=no
WizardStyle=modern
ShowLanguageDialog=no

; Close DAWs / the Standalone that hold files Setup replaces (the plugin binary inside the bundle is a *.vst3 DLL).
CloseApplications=yes
CloseApplicationsFilter=*.exe,*.dll,*.vst3
RestartApplications=no

Compression=lzma2/ultra64
SolidCompression=yes
#if Ver < EncodeVer(7, 0, 0, 0)
LZMAUseSeparateProcess=yes
#endif

OutputDir={#OutputDir}
SetupLogging=yes

#ifdef SignTool
SignTool={#SignTool}
SignedUninstaller=yes
#endif

#ifdef IsTestMode
PrivilegesRequired=lowest
DefaultDirName={src}\testmode-install
DisableDirPage=no
CreateUninstallRegKey=no
UsePreviousAppDir=no
OutputBaseFilename=TileRack-{#AppVersion}-Setup-x64-TestMode
#else
PrivilegesRequired=admin
DefaultDirName={autopf}\TileRack
OutputBaseFilename=TileRack-{#AppVersion}-Setup-x64
#endif

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Messages]
FinishedLabel=Setup has finished installing [name].%n%nOpen your DAW and rescan its plugins to find TileRack (effect) and TileRack Instrument in the VST3 list. If you installed the Standalone app, you find it in the Start menu.
UninstalledAll=%1 was successfully removed from your computer.%n%nYour TileRack settings and plugin list are kept (folder AppData\Roaming\TileRack in each Windows user's profile). Delete that folder yourself if you no longer need them.

[Types]
Name: "full";    Description: "Full installation (VST3 effect + instrument + Standalone app)"
Name: "compact"; Description: "Compact installation (VST3 plugins only)"
Name: "custom";  Description: "Custom installation"; Flags: iscustom

[Components]
Name: "fx";         Description: "TileRack (VST3 effect)";                Types: full compact custom
Name: "instrument"; Description: "TileRack Instrument (VST3 instrument)"; Types: full compact custom
Name: "standalone"; Description: "Standalone app";                        Types: full custom

[InstallDelete]
; Each VST3 bundle is replaced as a whole folder, so no stale file from an older version survives (this includes
; bundles copied there by hand or by the developer script tools\install.ps1).
Type: filesandordirs; Name: "{#Vst3Dir}\TileRack.vst3";            Components: fx
Type: filesandordirs; Name: "{#Vst3Dir}\TileRack Instrument.vst3"; Components: instrument
; Upgrading with a component deselected removes what the earlier installation put there.
Type: filesandordirs; Name: "{#Vst3Dir}\TileRack.vst3";            Components: not fx;         Check: IsUpgrade
Type: filesandordirs; Name: "{#Vst3Dir}\TileRack Instrument.vst3"; Components: not instrument; Check: IsUpgrade
Type: files;          Name: "{#AppDir}\TileRack.exe";              Components: not standalone; Check: IsUpgrade
Type: files;          Name: "{#AppDir}\TileRackScanner.exe";       Components: not standalone; Check: IsUpgrade
Type: files;          Name: "{#GroupDir}\TileRack.lnk";            Components: not standalone; Check: IsUpgrade

; A bundle with an icon has desktop.ini + Plugin.ico at its top; like JUCE's build, desktop.ini and the bundle folder
; get the System attribute so Explorer shows the icon.
#define FxHasIcon         FileExists(StageDir + "\VST3\TileRack.vst3\desktop.ini")
#define InstrumentHasIcon FileExists(StageDir + "\VST3\TileRack Instrument.vst3\desktop.ini")

[Dirs]
; uninsalwaysuninstall: the uninstaller removes each bundle folder when it is empty, also when it already existed
; before Setup ran (e.g. a hand-copied bundle whose DLL a DAW kept locked during the first install, so [InstallDelete]
; could not remove it). Inno uninstalls folders only it created otherwise, and an empty *.vst3 folder would be left.
; Children are listed after their parents: the uninstaller works backwards, so they are removed first.
#if FxHasIcon
Name: "{#Vst3Dir}\TileRack.vst3";                               Components: fx;         Flags: uninsalwaysuninstall; Attribs: system
#else
Name: "{#Vst3Dir}\TileRack.vst3";                               Components: fx;         Flags: uninsalwaysuninstall
#endif
Name: "{#Vst3Dir}\TileRack.vst3\Contents";                      Components: fx;         Flags: uninsalwaysuninstall
Name: "{#Vst3Dir}\TileRack.vst3\Contents\Resources";            Components: fx;         Flags: uninsalwaysuninstall
Name: "{#Vst3Dir}\TileRack.vst3\Contents\x86_64-win";           Components: fx;         Flags: uninsalwaysuninstall
#if InstrumentHasIcon
Name: "{#Vst3Dir}\TileRack Instrument.vst3";                    Components: instrument; Flags: uninsalwaysuninstall; Attribs: system
#else
Name: "{#Vst3Dir}\TileRack Instrument.vst3";                    Components: instrument; Flags: uninsalwaysuninstall
#endif
Name: "{#Vst3Dir}\TileRack Instrument.vst3\Contents";           Components: instrument; Flags: uninsalwaysuninstall
Name: "{#Vst3Dir}\TileRack Instrument.vst3\Contents\Resources"; Components: instrument; Flags: uninsalwaysuninstall
Name: "{#Vst3Dir}\TileRack Instrument.vst3\Contents\x86_64-win"; Components: instrument; Flags: uninsalwaysuninstall

[Files]
Source: "{#StageDir}\VST3\TileRack.vst3\*";            DestDir: "{#Vst3Dir}\TileRack.vst3";            Components: fx;         Excludes: "\desktop.ini"; Flags: ignoreversion recursesubdirs createallsubdirs{#LockedFileFlags}
Source: "{#StageDir}\VST3\TileRack Instrument.vst3\*"; DestDir: "{#Vst3Dir}\TileRack Instrument.vst3"; Components: instrument; Excludes: "\desktop.ini"; Flags: ignoreversion recursesubdirs createallsubdirs{#LockedFileFlags}
#if FxHasIcon
Source: "{#StageDir}\VST3\TileRack.vst3\desktop.ini";            DestDir: "{#Vst3Dir}\TileRack.vst3";            Components: fx;         Attribs: system; Flags: ignoreversion
#endif
#if InstrumentHasIcon
Source: "{#StageDir}\VST3\TileRack Instrument.vst3\desktop.ini"; DestDir: "{#Vst3Dir}\TileRack Instrument.vst3"; Components: instrument; Attribs: system; Flags: ignoreversion
#endif
Source: "{#StageDir}\app\*";                           DestDir: "{#AppDir}";                           Components: standalone; Flags: ignoreversion recursesubdirs createallsubdirs{#LockedFileFlags}
Source: "{#StageDir}\docs\LICENSE";                    DestDir: "{#AppDir}"; Flags: ignoreversion
Source: "{#StageDir}\docs\THIRD_PARTY_NOTICES.md";     DestDir: "{#AppDir}"; Flags: ignoreversion
Source: "{#StageDir}\docs\README.md";                  DestDir: "{#AppDir}"; Flags: ignoreversion

[Icons]
Name: "{#GroupDir}\TileRack";           Filename: "{#AppDir}\TileRack.exe"; WorkingDir: "{#AppDir}"; Components: standalone; Comment: "TileRack Standalone app"
Name: "{#GroupDir}\Uninstall TileRack"; Filename: "{uninstallexe}"; Comment: "Remove TileRack (your settings are kept)"

[Run]
Filename: "{#AppDir}\TileRack.exe"; Description: "Start the TileRack Standalone app"; Components: standalone; Flags: nowait postinstall skipifsilent unchecked runasoriginaluser

[Code]
// True when this folder already holds a TileRack installation (upgrade / reinstall / component change).
function IsUpgrade(): Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\unins000.dat'));
end;

// Settings (%APPDATA%\TileRack: tilerack.conf, plugins.xml, ...) are never deleted by Setup or the uninstaller. The
// uninstaller runs elevated, so {userappdata} there can be another account's folder (a standard user who uninstalls
// with an administrator's credentials): it must not offer to delete anything there. UninstalledAll says where they are.
