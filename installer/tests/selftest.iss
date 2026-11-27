// 서버 설치 관리자의 자체 시험 — ISCC /DSelfTest 로 만든 설치 파일에서만 들어간다(출시 설치 파일에는 없다).
// 설치하지 않고 응답 파일 · 명령줄 해석, JSON, 기본 검사, 창 로직을 확인한 뒤 PrepareToInstall 에서 멈춘다.
// 결과는 설치 로그의 "[open-nvr] SELFTEST passed=<n> failed=<n>" 줄과 실패마다 "SELFTEST FAIL <이름>" 줄.
// installer/tests/run-tests.ps1 이 응답 파일 · 명령줄 · 비밀번호 파일을 만들어 실행한다.

[Code]
var
  StPassed, StFailed: Integer;

procedure Expect(const Name: String; Cond: Boolean);
begin
  if Cond then StPassed := StPassed + 1
  else begin
    StFailed := StFailed + 1;
    Note('SELFTEST FAIL ' + Name);
  end;
end;

function HasError(R: TStringList; const K: String): Boolean;
var
  i: Integer;
begin
  Result := False;
  for i := 0 to R.Count - 1 do
    if Pos('error' + #9 + K + #9, R[i]) = 1 then Result := True;
end;

function CheckOne(const K, V: String): TStringList;
var
  Old: String;
begin
  Old := GetV(K);
  SetV(K, V);
  Result := TStringList.Create;
  BuiltinServerChecks(K, Result);
  SetV(K, Old);
end;

procedure ExpectCheck(const Name, K, V: String; WantError: Boolean);
var
  R: TStringList;
begin
  R := CheckOne(K, V);
  try
    Expect(Name, HasError(R, K) = WantError);
  finally
    R.Free;
  end;
end;

procedure ExpectPassword(const Name, Pw: String; WantError: Boolean);
var
  R: TStringList;
begin
  R := TStringList.Create;
  try
    ChkPassword(R, 'AdminPassword', Pw, 'operator');
    Expect(Name, (R.Count > 0) = WantError);
  finally
    R.Free;
  end;
end;

procedure RunSelfTests;
var
  V, J: String;
  N, Vl: TStringList;
  R: TStringList;
begin
  Note('SELFTEST start');
  // 응답 파일 · 명령줄 우선순위(run-tests.ps1: INF 에 ApiPort=8000 · MediaPort=8081 · MgmtIps, 명령줄 /ApiPort=8443)
  Expect('cmdline beats answer file', GetV('ApiPort') = '8443');
  Expect('answer file beats default', GetV('MediaPort') = '8081');
  Expect('default when absent', GetV('PeerPort') = '7444');
  Expect('inf list value', GetV('MgmtIps') = '192.168.10.5');
  Expect('volume from inf', Copy(GetV('Volume1'), Length(GetV('Volume1')) - 1, 2) = ';1');
  // 비밀: 값은 받지 않고 파일만 받아 읽은 뒤 지운다
  Expect('secret value arg ignored', GetV('AdminPassword') = '');
  Expect('secret file read', AdminPw = 'Nvr#Install9x');
  Expect('secret file wiped', not FileExists(CmdArg('AdminPasswordFile')));
  Expect('secret not in values json', Pos('Nvr#Install9x', ValuesJson) = 0);

  // JSON
  J := '{"a": "x\"y\\z", "b": 12, "c": true, "d": "\u00e9"}';
  Expect('json string', JsonGet(J, 'a', V) and (V = 'x"y\z'));
  Expect('json number', JsonGet(J, 'b', V) and (V = '12'));
  Expect('json bool', JsonGet(J, 'c', V) and (V = 'true'));
  Expect('json unicode', JsonGet(J, 'd', V) and (V = Chr($e9)));
  Expect('json missing', not JsonGet(J, 'zz', V));
  Expect('json escape roundtrip', JsonGet('{"k": "' + JsonEscape('a"b\c' + #10) + '"}', 'k', V) and (V = 'a"b\c' + #10));
  N := TStringList.Create;
  Vl := TStringList.Create;
  try
    JsonFlatRead(ValuesJson, N, Vl);
    Expect('values json roundtrip', (N.IndexOf('ApiPort') >= 0) and (Vl[N.IndexOf('ApiPort')] = '8443'));
  finally
    N.Free;
    Vl.Free;
  end;

  // 판 비교
  Expect('ver less', CompareVer('1.2.0', '1.10.0') < 0);
  Expect('ver equal', CompareVer('1.2', '1.2.0') = 0);
  Expect('ver greater', CompareVer('2.0.0', '1.99.99') > 0);

  // 실행 파일 검사 계약: 옵션을 모르는 판이면 기본 검사로 대신한다
  R := TStringList.Create;
  try
    ValidateScope('ApiPort', R);
    Expect('validator falls back to builtin', ToolState = 2);
  finally
    R.Free;
  end;

  // 기본 검사
  ExpectCheck('port range low', 'ApiPort', '80', True);
  ExpectCheck('port ok', 'ApiPort', '7443', False);
  ExpectCheck('port same as media', 'ApiPort', '8081', True);
  // run-tests.ps1 이 이 포트에서 수신 대기한다
  ExpectCheck('port in use', 'ApiPort', CmdArg('BusyPort'), True);
  ExpectCheck('cidr ok', 'CameraCidrs', '192.168.10.0/24, 10.0.0.0/8', False);
  ExpectCheck('cidr /0 rejected', 'CameraCidrs', '0.0.0.0/0', True);
  ExpectCheck('cidr bad octet', 'CameraCidrs', '300.1.1.0/24', True);
  ExpectCheck('cidr missing bits', 'ClientCidrs', '10.0.0.1', True);
  ExpectCheck('mgmt ip range rejected', 'MgmtIps', '10.0.0.0/24', True);
  ExpectCheck('mgmt ip required', 'MgmtIps', '', True);
  ExpectCheck('mgmt ip ok', 'MgmtIps', '10.0.0.5, 10.0.0.6', False);
  ExpectCheck('data dir relative', 'DataDir', 'data\nvr', True);
  ExpectCheck('data dir dev path', 'DataDir', ExpandConstant('{tmp}\OpenNVR-Dev\a'), True);
  ExpectCheck('data dir temp ok', 'DataDir', ExpandConstant('{tmp}\data'), False);
  ExpectCheck('install type bad', 'InstallType', 'cluster', True);
  ExpectCheck('log level bad', 'LogLevel', 'trace', True);
  ExpectCheck('retention range', 'RetentionDays', '0', True);
  ExpectCheck('ntp addr ok', 'NtpServers', 'time.windows.com, 10.0.0.1:123', False);
  ExpectCheck('ntp addr bad', 'NtpServers', 'ntp://x', True);
  SetV('Volume1', 'relative;10');
  R := TStringList.Create;
  try
    BuiltinServerChecks('Volumes', R);
    Expect('volume relative rejected', HasError(R, 'Volumes'));
  finally
    R.Free;
  end;
  SetV('Volume1', ExpandConstant('{tmp}') + ';999999');
  R := TStringList.Create;
  try
    BuiltinServerChecks('Volumes', R);
    Expect('volume disk too small', HasError(R, 'Volumes'));
  finally
    R.Free;
  end;
  SetV('Volume1', ExpandConstant('{tmp}') + ';1');

  // 비밀번호 규칙
  ExpectPassword('pw ok', 'Nvr#Install9x', False);
  ExpectPassword('pw short', 'Ab1#xyz', True);
  ExpectPassword('pw no symbol', 'NvrInstall9x', True);
  ExpectPassword('pw contains id', 'Operator#9Nx', True);
  ExpectPassword('pw repeat', 'Nvr#Insttt9x', True);
  ExpectPassword('pw sequence', 'Nvr#Abc9xyQ', True);
  ExpectPassword('pw keyboard', 'Nvr#Qwe9xQz', True);
  ExpectPassword('pw reverse sequence', 'Nvr#ts321xQ', True);

  // 주소 · 지문
  R := TStringList.Create;
  try
    SetV('Peers', 'http://nvr:7080');
    ChkHttpsList(R, 'Peers');
    Expect('plain http rejected', HasError(R, 'Peers'));
    R.Clear;
    SetV('Peers', 'https://nvr-a:7443, https://[::1]:7443');
    ChkHttpsList(R, 'Peers');
    Expect('https ok', R.Count = 0);
    SetV('Witness', 'AB:CD');
    ChkFingerprints(R, 'Witness');
    Expect('fingerprint bad', HasError(R, 'Witness'));
  finally
    R.Free;
  end;
  Expect('user id ok', IsUserId('admin.01'));
  Expect('user id bad', not IsUserId('1admin'));
  Expect('user id reserved', not IsUserId('Admin'));
  Expect('user id reserved 2', not IsUserId('open-nvr'));

  // 창 로직
  Expect('ha page hidden for single', ShouldSkipPage(Pages[7].ID));
  TypeRadios[1].Checked := True;
  ServerValuesFromPage(Pages[1].ID);
  Expect('install type from radio', GetV('InstallType') = 'ha-first');
  Expect('ha page shown for ha-first', not ShouldSkipPage(Pages[7].ID));
  UpdateVisibility;
  Expect('peer port row shown for ha', PeerPortEdit.Visible);
  TypeRadios[3].Checked := True;
  UpdateVisibility;
  Expect('volumes hidden for witness', not VolumesMemo.Visible);
  TypeRadios[0].Checked := True;
  ServerValuesFromPage(Pages[1].ID);
  UpdateVisibility;
  Expect('scale-out role disabled', not TypeRadios[4].Enabled);
  Expect('page keys', InList('ApiPort', KeysOfPage(Pages[3].ID)) and InList('CameraCidrs', KeysOfPage(Pages[3].ID)));
  V := ExpandConstant('{tmp}');
  VolumesMemo.Text := V + '\a;1' + #13#10 + #13#10 + V + '\b;90%';
  VolumesFromMemo;
  Expect('volumes from memo', (GetV('Volume1') = V + '\a;1') and (GetV('Volume2') = V + '\b;90%') and (GetV('Volume3') = ''));
  Expect('not an upgrade', not ExistingConfig and not KeepSettings);
  Expect('admin page shown on new install', not ShouldSkipPage(Pages[5].ID));
  Expect('tls page shown on new install', not ShouldSkipPage(Pages[4].ID));
  ExistingConfig := True;
  Expect('admin page hidden on upgrade', ShouldSkipPage(Pages[5].ID));
  ExistingConfig := False;
  KeepSettings := True;
  Expect('keep without keep page shows pages', not ShouldSkipPage(Pages[3].ID));
  KeepSettings := False;
  TlsCombo.ItemIndex := 1;
  UpdateVisibility;
  Expect('pfx fields enabled for pfx', PfxEdit.Enabled and not CertEdit.Enabled);
  ControlsFromServerValues;
  Expect('controls reflect values', AdminPwEdit.Text = AdminPw);

  // 특징 슬라이드: 그림을 풀어 읽고 한 줄 설명을 붙이며 다음 장으로 넘어간다
  StartSlides;
  Expect('slides listed', SlideIds.Count = 5);
  Expect('slide image extracted', FileExists(ExpandConstant('{tmp}\E2E-SHOT-01.png')));
  Expect('slide caption', SlideLabel.Caption = CustomMessage('Scene_E2E_SHOT_01'));
  Expect('slide timer started', SlideTimer <> 0);
  SlideTick(0, 0, 0, 0);
  Expect('slide advances', SlideLabel.Caption = CustomMessage('Scene_E2E_SHOT_05'));
  StopSlides;
  Expect('slide timer stopped', SlideTimer = 0);

  Note(Format('SELFTEST passed=%d failed=%d', [StPassed, StFailed]));
end;
