; Open NVR Client 설치 관리자(Windows x64).
;   ISCC /DAppVersion=1.2.3 /DStageDir=<설치할 파일 폴더> installer\client\open-nvr-client.iss
; 손으로 설치할 때와 클라이언트 업데이트 도우미가 조용히 실행할 때 같은 파일 · 같은 규칙이다.
; 이 PC 의 기본값(서버 목록 · 업데이트 원본 · 표시 · 영상 · 구성)은 %ProgramData%\OpenNVR\Client\client-machine.json 에 둔다.
; 사용자별 설정(%APPDATA%\OpenNVR · %LOCALAPPDATA%\OpenNVR)은 이 설치 관리자가 만들거나 바꾸지 않는다.

#define Component "client"
#define ComponentTitle "Client"
#define AppIdGuid "ABBDCB42-4A30-4A26-80AA-C721F8A05B89"
#define ProductName "Open NVR Client"
#define ExeName "nvr-client.exe"
; Windows 10 22H2(빌드 19045) 이상
#define MinWinVersion "10.0.19045"

#include "..\common\setup.iss"

[Setup]
; 실행 중인 클라이언트에 닫기를 요청한다(업데이트 도우미가 조용히 실행할 때도 같다)
CloseApplications=yes
; 기계 단위 설치가 기본이다. 관리자 권한 없는 시험 · 개인 설치만 명령줄 /CURRENTUSER 로 허용한다.
PrivilegesRequiredOverridesAllowed=commandline

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#ProductName}"; Filename: "{app}\{#ExeName}"; Check: WantShortcut('StartMenu')
Name: "{autodesktop}\{#ProductName}"; Filename: "{app}\{#ExeName}"; Check: WantShortcut('Desktop')

[CustomMessages]
korean.C1Title=서버 주소
english.C1Title=Server addresses
korean.C1Sub=접속할 서버의 주소와 서버를 믿는 방법을 정하세요.
english.C1Sub=Enter the servers to connect to and how to trust them.
korean.ServersHint=https:// 주소를 쉼표로 나눕니다. 이중화 구성이면 두 노드를 모두 넣으세요.
english.ServersHint=Separate https:// addresses with commas; for redundancy enter both nodes.
korean.TrustPin=인증서 지문 고정
english.TrustPin=Pin the certificate fingerprint
korean.TrustOs=Windows 신뢰 저장소
english.TrustOs=Windows trust store
korean.TrustCa=CA 파일 가져오기
english.TrustCa=Import a CA file
korean.C2Title=업데이트 원본
english.C2Title=Update source
korean.C2Sub=새 판을 어디에서 확인할지 정하세요. 확인만 하고, 설치는 사용자가 고를 때만 합니다.
english.C2Sub=Choose where new versions are checked. Updates are only installed when the user chooses.
korean.UpdGithub=GitHub 릴리스
english.UpdGithub=GitHub releases
korean.UpdServer=접속한 서버(사내 미러)
english.UpdServer=Connected server (internal mirror)
korean.UpdOffline=오프라인 패키지만
english.UpdOffline=Offline packages only
korean.UpdOff=확인하지 않음
english.UpdOff=Do not check
korean.C3Title=표시
english.C3Title=Display
korean.C3Sub=기본 언어와 테마입니다. 사용자가 서버에 저장한 화면 구성이 있으면 그것을 씁니다.
english.C3Sub=Default language and theme. A user's screen layout saved on the server takes precedence.
korean.ThemeDark=다크
english.ThemeDark=Dark
korean.ThemeLight=라이트
english.ThemeLight=Light
korean.C4Title=영상 · 모니터
english.C4Title=Video and monitors
korean.C4Sub=하드웨어 디코더가 없으면 소프트웨어로 동작합니다.
english.C4Sub=Without a hardware decoder the client decodes in software.
korean.HwAuto=자동
english.HwAuto=Automatic
korean.HwOff=끔(소프트웨어)
english.HwOff=Off (software)
korean.MonRestore=마지막 배치 복원
english.MonRestore=Restore last arrangement
korean.MonPrimary=주 모니터에서만
english.MonPrimary=Primary monitor only
korean.C5Title=바로 가기 · 구성
english.C5Title=Shortcuts and configuration
korean.C5Sub=바로 가기와 설치 구성을 정하세요.
english.C5Sub=Choose shortcuts and the installation configuration.
korean.PurgeAskClient=이 PC 의 사용자 설정 · 캐시(%APPDATA%\OpenNVR · %LOCALAPPDATA%\OpenNVR)를 지웁니다. 서버에 저장된 화면 구성은 남습니다.%n%n정말 지울까요?
english.PurgeAskClient=This deletes the user settings and cache on this PC (%APPDATA%\OpenNVR, %LOCALAPPDATA%\OpenNVR). Screen layouts stored on the server are kept.%n%nDelete them?

korean.F_Servers=서버 주소
english.F_Servers=Server addresses
korean.F_TrustMode=신뢰 방법
english.F_TrustMode=Trust method
korean.F_Fingerprints=인증서 지문(SHA-256)
english.F_Fingerprints=Certificate fingerprints (SHA-256)
korean.F_CaFile=CA 파일
english.F_CaFile=CA file
korean.F_UpdateSource=업데이트 원본
english.F_UpdateSource=Update source
korean.F_UpdateIntervalH=확인 주기(시간)
english.F_UpdateIntervalH=Check interval (hours)
korean.F_Language=언어
english.F_Language=Language
korean.F_Theme=테마
english.F_Theme=Theme
korean.F_HwDecode=하드웨어 디코딩
english.F_HwDecode=Hardware decoding
korean.F_MonitorStart=다중 모니터 시작 동작
english.F_MonitorStart=Multi-monitor start
korean.F_StartMenu=시작 메뉴 바로 가기
english.F_StartMenu=Start menu shortcut
korean.F_Desktop=바탕 화면 바로 가기
english.F_Desktop=Desktop shortcut
korean.F_Profile=인증 평가 구성으로 설치(무결성 certified · 업데이트 끔)
english.F_Profile=Install as the certified configuration (integrity certified, updates off)

[Code]
const
  ClientKeys = 'Servers,TrustMode,Fingerprints,CaFile,UpdateSource,UpdateIntervalH,Language,Theme,HwDecode,MonitorStart,StartMenu,Desktop,Profile';

var
  Pages: array[1..6] of TWizardPage;
  ServersEdit, CaEdit: TNewEdit;
  TrustCombo: TNewComboBox;
  ProfileCheck: TNewCheckBox;
  SummaryMemo: TNewMemo;
  FixCombo: TNewComboBox;
  FixButton: TNewButton;
  FixPages: TStringList;
  PurgeData: Boolean;

// 기계 설정 폴더. /MACHINEDIR= 은 관리자 권한 없는 설치 시험이 실제 %ProgramData% 를 건드리지 않게 하려는 것이다
// (클라이언트는 늘 %ProgramData%\OpenNVR\Client 를 읽으므로 제품 설치에서는 쓰지 않는다).
function MachineDir: String;
begin
  Result := GetV('MachineDir');
end;

function MachineFile: String;
begin
  Result := AddBackslash(MachineDir) + 'client-machine.json';
end;

function WantShortcut(const K: String): Boolean;
begin
  Result := GetV(K) = '1';
end;

procedure InitClientValues;
begin
  LoadPrevious(ClientKeys + ',MachineDir');
  InitValue('MachineDir', ExpandConstant('{commonappdata}\OpenNVR\Client'));
  InitValue('Servers', '');
  InitValue('TrustMode', 'pin');
  InitValue('Fingerprints', '');
  InitValue('CaFile', '');
  InitValue('UpdateSource', 'github');
  InitValue('UpdateIntervalH', '24');
  InitValue('Language', 'ko');
  InitValue('Theme', 'dark');
  InitValue('HwDecode', 'auto');
  InitValue('MonitorStart', 'restore');
  InitValue('StartMenu', '1');
  InitValue('Desktop', '0');
  InitValue('Profile', 'standard');
  // 인증 평가 구성은 업데이트 확인 off 가 기본이다
  if (GetV('Profile') = 'certified') and not AnswerGiven('UpdateSource') and not HasPrev('UpdateSource') then
    SetV('UpdateSource', 'off');
  SetV('InstallDir', WizardDirValue);
  SetV('Upgrade', IntToStr(Ord(ExistingConfig)));
end;

procedure BuiltinClientChecks(const Scope: String; R: TStringList);
begin
  BuiltinBegin;
  if (Scope = '*') or InList('Servers', Scope) then begin
    ChkRequired(R, 'Servers');
    ChkHttpsList(R, 'Servers');
  end;
  if (Scope = '*') or InList('TrustMode', Scope) then begin
    ChkChoice(R, 'TrustMode', 'pin,os,cafile');
    if GetV('TrustMode') = 'pin' then begin
      ChkRequired(R, 'Fingerprints');
      ChkFingerprints(R, 'Fingerprints');
    end;
    if GetV('TrustMode') = 'cafile' then ChkFile(R, 'CaFile');
  end;
  if (Scope = '*') or InList('UpdateSource', Scope) then begin
    ChkChoice(R, 'UpdateSource', 'github,server,offline,off');
    if (GetV('Profile') = 'certified') and (GetV('UpdateSource') <> 'off') then
      AddRes(R, 'error', 'UpdateSource', FmtMessage(CustomMessage('V_Certified'), [Fld('UpdateSource')]));
    ChkInt(R, 'UpdateIntervalH', 1, 168);
  end;
  if (Scope = '*') or InList('Language', Scope) then begin
    ChkChoice(R, 'Language', 'ko');
    ChkChoice(R, 'Theme', 'dark,light');
  end;
  if (Scope = '*') or InList('HwDecode', Scope) then begin
    ChkChoice(R, 'HwDecode', 'auto,off');
    ChkChoice(R, 'MonitorStart', 'restore,primary');
  end;
  if (Scope = '*') or InList('StartMenu', Scope) then begin
    ChkChoice(R, 'StartMenu', '0,1');
    ChkChoice(R, 'Desktop', '0,1');
    ChkChoice(R, 'Profile', 'standard,certified');
  end;
end;

procedure ValidateScope(const Scope: String; R: TStringList);
begin
  SetV('InstallDir', WizardDirValue);
  if not ExeValidate(Scope, R) then BuiltinClientChecks(Scope, R);
end;

procedure ClientValuesFromPage(PageID: Integer);
begin
  ValuesFromControls(PageID);
  if (PageID < 0) or (PageID = Pages[5].ID) then
    if ProfileCheck.Checked then SetV('Profile', 'certified') else SetV('Profile', 'standard');
end;

procedure OnTrustChange(Sender: TObject);
begin
  CaEdit.Enabled := TrustCombo.ItemIndex = 2;
end;

procedure OnBrowseCa(Sender: TObject);
var
  F: String;
begin
  F := CaEdit.Text;
  if GetOpenFileName('', F, '', 'Certificates (*.pem;*.crt;*.cer)|*.pem;*.crt;*.cer|All files|*.*', '') then CaEdit.Text := F;
end;

function HttpReach(const Url: String; var Detail: String): Integer;
var
  Req: Variant;
begin
  Result := -1;
  try
    Req := CreateOleObject('WinHttp.WinHttpRequest.5.1');
    Req.SetTimeouts(3000, 3000, 3000, 5000);
    Req.Open('GET', Url, False);
    // 도달만 본다 — 인증서를 믿을지는 판단하지 않으므로 인증서 오류를 무시한다
    Req.Option(4) := $3300;
    Req.Send('');
    Result := Req.Status;
    Detail := IntToStr(Result);
  except
    Detail := GetExceptionMessage;
  end;
end;

// [연결 시험] — nvr-client --probe-server(TLS · 제품 이름 · 판 · 지문), 모르는 판이면 도달만 본다.
procedure OnProbeServer(Sender: TObject);
var
  L: TStringList;
  Url, OutF, Txt, Body, Res, Reason, Fp, Detail: String;
  Code, Status: Integer;
begin
  ClientValuesFromPage(Pages[1].ID);
  L := TStringList.Create;
  try
    SplitTo(GetV('Servers'), ',', L);
    if L.Count = 0 then Exit;
    Url := L[0];
  finally
    L.Free;
  end;
  OutF := ExpandConstant('{tmp}\probe-server.json');
  DeleteFile(OutF);
  RunTool(ToolExe, '--probe-server "' + Url + '" --out "' + OutF + '"', Code, Txt);
  if LoadUtf8(OutF, Body) then begin
    DeleteFile(OutF);
    JsonGet(Body, 'result', Res);
    if not JsonGet(Body, 'reason', Reason) then Reason := Res;
    if Res = 'ok' then begin
      // 지문 고정이면 받은 지문을 칸에 넣어 사용자가 서버 쪽 값과 대조하게 한다
      if JsonGet(Body, 'fingerprint', Fp) and (TrustCombo.ItemIndex = 0) and (Pages[1] <> nil) then
        SetV('Fingerprints', Fp);
      ControlsFromValues;
      MsgBox(FmtMessage(CustomMessage('ProbeOk'), [Reason + #13#10 + Fp]), mbInformation, MB_OK);
    end else
      MsgBox(FmtMessage(CustomMessage('ProbeFail'), [Reason]), mbError, MB_OK);
    Exit;
  end;
  Note('probe-server engine=builtin');
  Status := HttpReach(Url + '/system/version', Detail);
  if Status > 0 then MsgBox(FmtMessage(CustomMessage('ProbeReachOnly'), [Url, Detail]), mbInformation, MB_OK)
  else MsgBox(FmtMessage(CustomMessage('ProbeFail'), [Detail]), mbError, MB_OK);
end;

procedure OnFixClick(Sender: TObject);
begin
  if FixCombo.ItemIndex >= 0 then GoBackTo(StrToInt(FixPages[FixCombo.ItemIndex]));
end;

procedure CreateClientPages;
var
  P: TWizardPage;
  After: Integer;
begin
  After := wpSelectDir;
  if ExistingConfig then begin
    CreateKeepPage(After);
    After := KeepPage.ID;
  end;

  P := CreateCustomPage(After, CustomMessage('C1Title'), CustomMessage('C1Sub'));
  Pages[1] := P;
  LayStart(P);
  ServersEdit := RowEdit('Servers', ScaleX(90));
  RowButton(ServersEdit, CustomMessage('ProbeTitle'), 84, @OnProbeServer);
  BindEdit('Servers', P, ServersEdit);
  LayText(CustomMessage('ServersHint')).Height := ScaleY(44);
  TrustCombo := RowCombo('TrustMode', CustomMessage('TrustPin') + '|' + CustomMessage('TrustOs') + '|' + CustomMessage('TrustCa'));
  TrustCombo.OnChange := @OnTrustChange;
  BindCombo('TrustMode', P, TrustCombo, 'pin,os,cafile');
  BindEdit('Fingerprints', P, RowEdit('Fingerprints', 0));
  CaEdit := RowEdit('CaFile', ScaleX(90));
  RowButton(CaEdit, CustomMessage('Browse'), 84, @OnBrowseCa);
  BindEdit('CaFile', P, CaEdit);

  P := CreateCustomPage(P.ID, CustomMessage('C2Title'), CustomMessage('C2Sub'));
  Pages[2] := P;
  LayStart(P);
  BindCombo('UpdateSource', P, RowCombo('UpdateSource', CustomMessage('UpdGithub') + '|' + CustomMessage('UpdServer') + '|' +
    CustomMessage('UpdOffline') + '|' + CustomMessage('UpdOff')), 'github,server,offline,off');
  BindEdit('UpdateIntervalH', P, RowEdit('UpdateIntervalH', P.SurfaceWidth - LabelWidth - ScaleX(80)));

  P := CreateCustomPage(P.ID, CustomMessage('C3Title'), CustomMessage('C3Sub'));
  Pages[3] := P;
  LayStart(P);
  BindCombo('Language', P, RowCombo('Language', '한국어'), 'ko');
  BindCombo('Theme', P, RowCombo('Theme', CustomMessage('ThemeDark') + '|' + CustomMessage('ThemeLight')), 'dark,light');

  P := CreateCustomPage(P.ID, CustomMessage('C4Title'), CustomMessage('C4Sub'));
  Pages[4] := P;
  LayStart(P);
  BindCombo('HwDecode', P, RowCombo('HwDecode', CustomMessage('HwAuto') + '|' + CustomMessage('HwOff')), 'auto,off');
  BindCombo('MonitorStart', P, RowCombo('MonitorStart', CustomMessage('MonRestore') + '|' + CustomMessage('MonPrimary')), 'restore,primary');

  P := CreateCustomPage(P.ID, CustomMessage('C5Title'), CustomMessage('C5Sub'));
  Pages[5] := P;
  LayStart(P);
  BindCheck('StartMenu', P, RowCheck('StartMenu'));
  BindCheck('Desktop', P, RowCheck('Desktop'));
  LaySkip(8);
  ProfileCheck := TNewCheckBox.Create(WizardForm);
  ProfileCheck.Parent := P.Surface;
  ProfileCheck.Top := LayTop;
  ProfileCheck.Width := P.SurfaceWidth;
  ProfileCheck.Caption := Fld('Profile');

  P := CreateCustomPage(P.ID, CustomMessage('SummaryTitle'), CustomMessage('SummarySub'));
  Pages[6] := P;
  SummaryMemo := TNewMemo.Create(WizardForm);
  SummaryMemo.Parent := P.Surface;
  SummaryMemo.SetBounds(0, 0, P.SurfaceWidth, P.SurfaceHeight - ScaleY(32));
  SummaryMemo.ReadOnly := True;
  SummaryMemo.ScrollBars := ssVertical;
  FixCombo := TNewComboBox.Create(WizardForm);
  FixCombo.Parent := P.Surface;
  FixCombo.Style := csDropDownList;
  FixCombo.SetBounds(0, P.SurfaceHeight - ScaleY(25), P.SurfaceWidth - ScaleX(100), ScaleY(23));
  FixButton := TNewButton.Create(WizardForm);
  FixButton.Parent := P.Surface;
  FixButton.Caption := CustomMessage('Fix');
  FixButton.SetBounds(P.SurfaceWidth - ScaleX(92), P.SurfaceHeight - ScaleY(26), ScaleX(92), ScaleY(25));
  FixButton.OnClick := @OnFixClick;
  FixPages := TStringList.Create;

  ControlsFromValues;
  ProfileCheck.Checked := GetV('Profile') = 'certified';
  OnTrustChange(nil);
end;

function PageVisible(PageID: Integer): Boolean;
begin
  Result := not ((KeepPage <> nil) and KeepSettings and (PageID >= Pages[1].ID) and (PageID <= Pages[6].ID));
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (Pages[1] <> nil) and not PageVisible(PageID);
end;

procedure RefreshSummary;
var
  Visible: TStringList;
  i: Integer;
begin
  ClientValuesFromPage(-1);
  Visible := TStringList.Create;
  try
    FixCombo.Items.Clear;
    FixPages.Clear;
    for i := 1 to 5 do begin
      Visible.Add(IntToStr(Pages[i].ID));
      FixCombo.Items.Add(Pages[i].Caption);
      FixPages.Add(IntToStr(Pages[i].ID));
    end;
    FixCombo.ItemIndex := 0;
    SummaryMemo.Text := SummaryText(Visible) + Fld('Profile') + ': ' + YesNo(GetV('Profile') = 'certified') + #13#10;
  finally
    Visible.Free;
  end;
end;

<event('CurPageChanged')>
procedure ClientPageChanged(CurPageID: Integer);
begin
  if (Pages[6] <> nil) and (CurPageID = Pages[6].ID) then RefreshSummary;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  R: TStringList;
  i: Integer;
begin
  Result := True;
  if (CurPageID = wpSelectDir) and not WizardSilent and (AppDirProblem <> '') then begin
    MsgBox(AppDirProblem, mbError, MB_OK);
    Result := False;
    Exit;
  end;
  if WizardSilent or (Pages[1] = nil) then Exit;
  for i := 1 to 6 do
    if CurPageID = Pages[i].ID then begin
      ClientValuesFromPage(CurPageID);
      R := TStringList.Create;
      try
        if i = 6 then ValidateScope('*', R) else ValidateScope(KeysOfPage(CurPageID), R);
        Result := ReportResults(R);
      finally
        R.Free;
      end;
    end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  R: TStringList;
begin
  Result := AppDirProblem;
  if (Result <> '') or KeepSettings then Exit;
  if Pages[1] <> nil then ClientValuesFromPage(-1);
  R := TStringList.Create;
  try
    ValidateScope('*', R);
    if not ReportResults(R) then Result := CustomMessage('SilentInvalid');
  finally
    R.Free;
  end;
end;

function JsonStrArray(const Csv: String): String;
var
  L: TStringList;
  i: Integer;
begin
  L := TStringList.Create;
  try
    SplitTo(Csv, ',', L);
    Result := '[';
    for i := 0 to L.Count - 1 do begin
      if i > 0 then Result := Result + ', ';
      Result := Result + '"' + JsonEscape(L[i]) + '"';
    end;
    Result := Result + ']';
  finally
    L.Free;
  end;
end;

function JsonBool(const V: String): String;
begin
  if V = '1' then Result := 'true' else Result := 'false';
end;

// 설정 창 값만 담는다(비밀 없음). 이 파일 전체가 설치 관리자의 것이라 바꿀 때는 통째로 다시 쓴다.
function MachineJson: String;
begin
  Result := '{' + #13#10 +
    '  "v": 1,' + #13#10 +
    '  "servers": ' + JsonStrArray(GetV('Servers')) + ',' + #13#10 +
    '  "trust": {"mode": "' + JsonEscape(GetV('TrustMode')) + '", "fingerprints": ' + JsonStrArray(GetV('Fingerprints')) +
      ', "ca_file": "' + JsonEscape(GetV('CaFile')) + '"},' + #13#10 +
    '  "update": {"mode": "' + JsonEscape(GetV('UpdateSource')) + '", "interval_h": ' + IntToStr(StrToIntDef(GetV('UpdateIntervalH'), 24)) + '},' + #13#10 +
    '  "display": {"language": "' + JsonEscape(GetV('Language')) + '", "theme": "' + JsonEscape(GetV('Theme')) + '"},' + #13#10 +
    '  "video": {"hw_decode": "' + JsonEscape(GetV('HwDecode')) + '", "monitor_start": "' + JsonEscape(GetV('MonitorStart')) + '"},' + #13#10 +
    '  "shortcuts": {"start_menu": ' + JsonBool(GetV('StartMenu')) + ', "desktop": ' + JsonBool(GetV('Desktop')) + '},' + #13#10 +
    '  "profile": "' + JsonEscape(GetV('Profile')) + '"' + #13#10 +
    '}' + #13#10;
end;

procedure PostInstall;
var
  Txt: String;
begin
  if KeepSettings then
    Note('machine settings kept: ' + MachineFile)
  else begin
    ForceDirectories(MachineDir);
    if SaveUtf8(MachineFile, MachineJson) then Note('machine settings written: ' + MachineFile)
    else PostFail(FmtMessage(CustomMessage('V_PathWrite'), [Fld('Servers'), MachineFile]));
  end;
  // 실행 확인(시동 자체시험)은 업데이트 도우미의 --post-update 가 한다. 설치 관리자는 무결성만 본다.
  RunStep(ExpandConstant('{app}\{#ExeName}'), '--verify-install', 'nvr-client --verify-install', Txt);
end;

<event('CurStepChanged')>
procedure ClientStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then PostInstall;
end;

procedure InitializeWizard;
var
  Dir: String;
begin
  EnsureStores;
  Dir := ExpandConstant('{param:MACHINEDIR|}');
  if Dir = '' then Dir := GetPreviousData('MachineDir', ExpandConstant('{commonappdata}\OpenNVR\Client'));
  ExistingConfig := IsUpgrade or FileExists(AddBackslash(Dir) + 'client-machine.json');
  KeepSettings := ExistingConfig and (Answer('KeepSettings', '1') = '1');
  InitClientValues;
  if ExpandConstant('{param:MACHINEDIR|}') <> '' then SetV('MachineDir', ExpandConstant('{param:MACHINEDIR|}'));
  Note(Format('client setup existing=%d keep=%d silent=%d machine=%s', [Ord(ExistingConfig), Ord(KeepSettings), Ord(WizardSilent), MachineDir]));
  CreateClientPages;
end;

{ ---------- 제거 ---------- }

function InitializeUninstall: Boolean;
begin
  Result := True;
  if UninstallSilent then
    PurgeData := ExpandConstant('{param:PURGEDATA|0}') = '1'
  else if MsgBox(CustomMessage('PurgeAsk'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
    PurgeData := MsgBox(CustomMessage('PurgeAskClient'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
  Log(Format('[open-nvr] uninstall purge=%d', [Ord(PurgeData)]));
end;

// 클라이언트의 "데이터까지 삭제" 는 제거하는 사용자의 설정 · 캐시만 지운다(기계 설정 · 서버 쪽 화면 구성은 남는다).
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if (CurUninstallStep <> usPostUninstall) or not PurgeData then Exit;
  DelTree(ExpandConstant('{userappdata}\OpenNVR'), True, True, True);
  DelTree(ExpandConstant('{localappdata}\OpenNVR'), True, True, True);
  Log('[open-nvr] user settings and cache deleted');
end;
