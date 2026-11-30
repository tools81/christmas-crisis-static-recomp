; Inno Setup script for the Christmas Crisis (CD-i) recompilation.
; Built by tools\package.ps1:  ISCC /DAppVersion=1.0.0 /DDistDir=<folder> xmascrisis.iss
;
; Portable layout: everything the game writes (saves\, settings, the .ini with
; the disc image path) lives in the program folder, so the default folder is
; per-user and writable without administrator rights.  Installing to a USB
; stick or any other folder works the same way.

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif
#ifndef DistDir
  #define DistDir "..\dist\ChristmasCrisis-" + AppVersion
#endif
#define AppName "Christmas Crisis"
#define AppExe "xmascrisis.exe"
#define AppIni "xmascrisis.ini"

[Setup]
AppId={{6A4D61A8-5345-42DA-B94D-B3E5E80AABE0}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=Christmas Crisis recomp
DefaultDirName={userpf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=ChristmasCrisis-{#AppVersion}-Setup
OutputDir=..\dist
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\{#AppExe}
CloseApplications=yes

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Shortcuts:"

[Files]
Source: "{#DistDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
; the game is always portable (it writes next to the executable): no flag needed
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"; Description: "Play {#AppName} now"; Flags: nowait postinstall skipifsilent

[Code]
var
  RomPage: TInputFileWizardPage;

function IniFile(): String;
begin
  Result := ExpandConstant('{app}\{#AppIni}');
end;

{ rom= from an existing ini (when upgrading), or '' }
function ExistingRom(Dir: String): String;
var
  Lines: TArrayOfString;
  I: Integer;
begin
  Result := '';
  if LoadStringsFromFile(AddBackslash(Dir) + '{#AppIni}', Lines) then
    for I := 0 to GetArrayLength(Lines) - 1 do
      if CompareText(Copy(Lines[I], 1, 4), 'rom=') = 0 then
        Result := Copy(Lines[I], 5, Length(Lines[I]) - 4);
end;

procedure InitializeWizard();
begin
  RomPage := CreateInputFilePage(wpSelectDir,
    'Game disc image',
    'Where is your Christmas Crisis disc image?',
    'Select the .cue (or .bin) file of your own Christmas Crisis (Europe) CD-i disc image, ' +
    'raw 2352-byte sectors. The game reads it from that location; nothing is copied.' + #13#10#13#10 +
    'You can leave this empty: the game will ask for the file the first time it starts.');
  RomPage.Add('&Disc image (.cue or .bin):', 'CD-i disc image (*.cue;*.bin)|*.cue;*.bin|All files|*.*', '.cue');
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = RomPage.ID) and (RomPage.Values[0] = '') then
    RomPage.Values[0] := ExistingRom(WizardDirValue());
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = RomPage.ID) and (RomPage.Values[0] <> '') and not FileExists(RomPage.Values[0]) then
  begin
    MsgBox('That file does not exist. Choose the .cue or .bin file, or leave the field empty.', mbError, MB_OK);
    Result := False;
  end;
end;

{ write rom= into the ini next to the game, keeping its other settings }
procedure CurStepChanged(CurStep: TSetupStep);
var
  Lines, NewLines: TArrayOfString;
  I, N: Integer;
begin
  if (CurStep <> ssPostInstall) or (RomPage.Values[0] = '') then Exit;
  N := 1;
  SetArrayLength(NewLines, 1);
  NewLines[0] := 'rom=' + RomPage.Values[0];
  if LoadStringsFromFile(IniFile(), Lines) then
    for I := 0 to GetArrayLength(Lines) - 1 do
      if CompareText(Copy(Lines[I], 1, 4), 'rom=') <> 0 then
      begin
        SetArrayLength(NewLines, N + 1);
        NewLines[N] := Lines[I];
        N := N + 1;
      end;
  SaveStringsToFile(IniFile(), NewLines, False);
end;
