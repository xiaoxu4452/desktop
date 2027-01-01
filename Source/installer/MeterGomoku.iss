; Meter Gomoku desktop - bilingual installer (Inno Setup 7)
; Build the Free edition (matches the /DMETER_FREE host build):
;   ISCC.exe /DFreeEdition MeterGomoku.iss
; Optional overrides:
;   /DMyAppDir=<dir containing the two host executables>
;   /DMyOutputDir=<directory for the Setup executable>

#define MyAppVersion "4.67"
; Loose (unpacked) build output and installer output (both relative to this .iss).
#ifndef MyAppDir
#define MyAppDir "..\..\Meter gomoku"
#endif
#ifndef MyOutputDir
#define MyOutputDir "..\..\release"
#endif

[Setup]
#ifdef FreeEdition
AppId={{9A86DE40-6C9F-4339-8257-63E45B19AE70}
#else
AppId={{A3F5B1D2-7C4E-4A9B-8D21-6F0E3C9A5B72}
#endif
AppName={cm:AppName}
AppVersion={#MyAppVersion}
AppVerName={cm:AppName} {#MyAppVersion}
AppPublisher=Meter
AppCopyright=Meter
VersionInfoVersion=4.67.0.0
VersionInfoCompany=Meter
VersionInfoDescription=Meter Gomoku Setup
VersionInfoProductName=Meter Gomoku
VersionInfoProductVersion={#MyAppVersion}
#ifdef FreeEdition
DefaultDirName={localappdata}\Programs\Meter Gomoku Free
#else
DefaultDirName={localappdata}\Programs\Meter Gomoku
#endif
#ifdef FreeEdition
DefaultGroupName=Meter Gomoku Free
#else
DefaultGroupName=Meter Gomoku
#endif
DisableProgramGroupPage=yes
DisableWelcomePage=no
AllowNoIcons=yes
PrivilegesRequired=lowest
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#MyOutputDir}
#ifdef FreeEdition
OutputBaseFilename=MeterGomoku-Setup-{#MyAppVersion}-Free
#else
OutputBaseFilename=MeterGomoku-Setup-{#MyAppVersion}
#endif
SetupIconFile=..\desktop-connect\src\Calculator.ico
UninstallDisplayIcon={app}\Desktop GomokuTrainer.exe
UninstallDisplayName={cm:AppName}
Compression=lzma2/max
SolidCompression=yes
; Sky-blue-gray dark wizard theme (Inno Setup 7 custom dark style + custom colors/images).
WizardStyle=modern dark polar includetitlebar hidebevels
WizardBackColor=#1E2C37
WizardImageBackColor=#1E2C37
WizardSmallImageBackColor=#1E2C37
WizardImageFile=theme\wizard-side.png
WizardSmallImageFile=theme\wizard-small.png
WizardKeepAspectRatio=yes
ShowLanguageDialog=yes
LanguageDetectionMethod=uilanguage
SetupLogging=yes
LicenseFile=EULA.txt
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[CustomMessages]
english.AppName=Meter Gomoku
chinesesimplified.AppName=Meter 五子棋
english.ShortcutGroup=Shortcuts
chinesesimplified.ShortcutGroup=快捷方式
english.TrainerShortcut=Meter Gomoku Trainer
chinesesimplified.TrainerShortcut=米特五子棋
english.ReviewShortcut=Meter Gomoku Review
chinesesimplified.ReviewShortcut=米特五子棋（复盘分析）
english.LaunchTrainer=Launch Meter Gomoku Trainer
chinesesimplified.LaunchTrainer=启动 Meter 五子棋训练器

[Tasks]
Name: "trainer"; Description: "{cm:TrainerShortcut}"; GroupDescription: "{cm:ShortcutGroup}"
Name: "review"; Description: "{cm:ReviewShortcut}"; GroupDescription: "{cm:ShortcutGroup}"; Flags: unchecked
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#MyAppDir}\*.pdf"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#MyAppDir}\Desktop GomokuTrainer.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyAppDir}\Review and analyze.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#MyAppDir}\rapfi-native\*"; DestDir: "{app}\rapfi-native"; Excludes: ".variant-ok,.variant-bench,*.log,*.tmp,*.bak,*.bak-*"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#MyAppDir}\Vision\*"; DestDir: "{app}\Vision"; Flags: ignoreversion recursesubdirs createallsubdirs skipifsourcedoesntexist

[Icons]
Name: "{group}\{cm:TrainerShortcut}"; Filename: "{app}\Desktop GomokuTrainer.exe"; Tasks: trainer
Name: "{group}\{cm:ReviewShortcut}"; Filename: "{app}\Review and analyze.exe"; Tasks: review
Name: "{autodesktop}\{cm:TrainerShortcut}"; Filename: "{app}\Desktop GomokuTrainer.exe"; Tasks: trainer and desktopicon
Name: "{autodesktop}\{cm:ReviewShortcut}"; Filename: "{app}\Review and analyze.exe"; Tasks: review and desktopicon

[Run]
Filename: "{app}\Desktop GomokuTrainer.exe"; Description: "{cm:LaunchTrainer}"; Flags: nowait postinstall skipifsilent

[Code]
// Enlarge the top-right small bitmap into a wide landscape rectangle (2:1 aspect, matching
// theme/wizard-small.png) so both Review and Calculator icons show larger and undistorted.
procedure InitializeWizard();
var
  ImgRight: Integer;
begin
  with WizardForm.WizardSmallBitmapImage do
  begin
    ImgRight := Left + Width;
    Width := ScaleX(108);
    Height := ScaleY(54);
    Left := ImgRight - Width;
    Top := (Parent.ClientHeight - Height) div 2;
  end;
  WizardForm.PageNameLabel.Width := WizardForm.WizardSmallBitmapImage.Left - WizardForm.PageNameLabel.Left - ScaleX(8);
  WizardForm.PageDescriptionLabel.Width := WizardForm.WizardSmallBitmapImage.Left - WizardForm.PageDescriptionLabel.Left - ScaleX(8);
end;

procedure CurPageChanged(CurPage: Integer);
begin
  WizardForm.PageNameLabel.Width := WizardForm.WizardSmallBitmapImage.Left - WizardForm.PageNameLabel.Left - ScaleX(8);
  WizardForm.PageDescriptionLabel.Width := WizardForm.WizardSmallBitmapImage.Left - WizardForm.PageDescriptionLabel.Left - ScaleX(8);
  // Free-software notice is embedded in the compiled installer (EULA page + page header),
  // so it cannot be edited by simply replacing an external text file next to Setup.exe.
  if CurPage = wpLicense then
  begin
    if ActiveLanguage = 'chinesesimplified' then
      WizardForm.PageDescriptionLabel.Caption := '本软件为免费软件，不可用于个人贩卖，以谋取盈利。'
    else
      WizardForm.PageDescriptionLabel.Caption := 'This software is free software and may not be sold for personal profit.';
  end;
end;
