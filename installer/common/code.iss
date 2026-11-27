; 서버 · 클라이언트 설치 관리자가 함께 쓰는 코드:
;   설정 값 저장소 · 응답 파일/명령줄 키 · JSON · 실행 파일 명령 호출 · 기본 검사 · 판 비교 · 업그레이드 판정 ·
;   설정 창 배치 · 특징 슬라이드 · 설치 뒤 확인 결과.
; 로그 줄은 "[open-nvr]" 로 시작한다 — 시험이 이 접두어로 찾는다.

[Code]
const
  // 실행 파일이 모르는 옵션을 받았을 때(사용법 오류) 내는 종료 코드
  ExitUsage = 2;
  // 설치 뒤 확인(무결성 · 서비스 등록 · 자가 진단 …)이 하나라도 실패했을 때 설치 관리자의 종료 코드
  ExitPostInstallFailed = 20;
  Unset = #1;
  BkEdit = 1;
  BkCheck = 2;
  BkCombo = 3;

type
  TBind = record
    Key: String;
    Kind: Integer;
    PageID: Integer;
    Edit: TNewEdit;
    Check: TNewCheckBox;
    Combo: TNewComboBox;
    Values: String;
  end;

var
  KNames, KVals, PNames, PVals: TStringList;
  PostFailures: TStringList;
  Binds: array of TBind;
  // 이전 설치 값이 있고(업그레이드 · 재설치) 사용자가 그대로 두기로 했는지
  ExistingConfig, KeepSettings: Boolean;
  KeepPage: TWizardPage;
  KeepRadio, EditRadio: TNewRadioButton;
  // --validate-setup 지원 여부: 0 모름 · 1 지원 · 2 미지원
  ToolState: Integer;
  ToolExtracted: Boolean;
  ListenCache: String;
  ListenCached: Boolean;
  LayParent: TNewNotebookPage;
  LayTop: Integer;
  // 마지막으로 만든 줄 이름표 — 줄을 숨길 때 함께 숨긴다
  LastLabel: TNewStaticText;
  SlideImage: TBitmapImage;
  SlideLabel: TNewStaticText;
  SlideIds: TStringList;
  SlideIndex: Integer;
  SlideTimer: Longword;

function SetTimer(hWnd, nIDEvent, uElapse, lpTimerFunc: Longword): Longword;
  external 'SetTimer@user32.dll stdcall';
function KillTimer(hWnd, nIDEvent: Longword): BOOL;
  external 'KillTimer@user32.dll stdcall';
function GetVolumeInformation(lpRootPathName, lpVolumeNameBuffer: String; nVolumeNameSize: DWORD;
  var lpVolumeSerialNumber, lpMaximumComponentLength, lpFileSystemFlags: DWORD;
  lpFileSystemNameBuffer: String; nFileSystemNameSize: DWORD): BOOL;
  external 'GetVolumeInformationW@kernel32.dll stdcall';

procedure Note(const S: String);
begin
  Log('[open-nvr] ' + S);
end;

{ ---------- 문자열 · 목록 ---------- }

procedure SplitTo(const S: String; Sep: Char; L: TStringList);
var
  i: Integer;
  Part: String;
begin
  L.Clear;
  Part := '';
  for i := 1 to Length(S) + 1 do
    if (i > Length(S)) or (S[i] = Sep) then begin
      Part := Trim(Part);
      if Part <> '' then L.Add(Part);
      Part := '';
    end else
      Part := Part + S[i];
end;

function PosFrom(const Sub, S: String; Start: Integer): Integer;
begin
  Result := Pos(Sub, Copy(S, Start, Length(S)));
  if Result > 0 then Result := Result + Start - 1;
end;

function IsDigits(const S: String): Boolean;
var
  i: Integer;
begin
  Result := S <> '';
  for i := 1 to Length(S) do
    if (S[i] < '0') or (S[i] > '9') then Result := False;
end;

function IsHex(const S: String): Boolean;
var
  i: Integer;
begin
  Result := S <> '';
  for i := 1 to Length(S) do
    if Pos(Lowercase(S[i]), '0123456789abcdef') = 0 then Result := False;
end;

function InList(const V, List: String): Boolean;
begin
  Result := Pos(',' + Lowercase(V) + ',', ',' + Lowercase(List) + ',') > 0;
end;

{ ---------- 설정 값 저장소(키 → 값) ---------- }

procedure EnsureStores;
begin
  if KNames = nil then begin
    KNames := TStringList.Create;
    KVals := TStringList.Create;
    PNames := TStringList.Create;
    PVals := TStringList.Create;
    PostFailures := TStringList.Create;
  end;
end;

function GetV(const K: String): String;
var
  i: Integer;
begin
  EnsureStores;
  i := KNames.IndexOf(K);
  if i < 0 then Result := '' else Result := KVals[i];
end;

procedure SetV(const K, V: String);
var
  i: Integer;
begin
  EnsureStores;
  i := KNames.IndexOf(K);
  if i < 0 then begin
    KNames.Add(K);
    KVals.Add(V);
  end else
    KVals[i] := V;
end;

function HasPrev(const K: String): Boolean;
begin
  EnsureStores;
  Result := PNames.IndexOf(K) >= 0;
end;

function PrevV(const K: String): String;
var
  i: Integer;
begin
  EnsureStores;
  i := PNames.IndexOf(K);
  if i < 0 then Result := '' else Result := PVals[i];
end;

procedure SetPrev(const K, V: String);
begin
  EnsureStores;
  if PNames.IndexOf(K) < 0 then begin
    PNames.Add(K);
    PVals.Add(V);
  end;
end;

{ ---------- 응답 파일 · 명령줄 ---------- }

// 명령줄 /<키>=<값> 이 응답 파일(/LOADINF 의 [Setup] 절)보다 이긴다. 없으면 Unset.
function CmdArg(const K: String): String;
begin
  Result := ExpandConstant('{param:' + K + '|' + Unset + '}');
end;

function InfArg(const K: String): String;
var
  F: String;
begin
  Result := Unset;
  F := ExpandConstant('{param:LOADINF|}');
  if (F <> '') and FileExists(F) then
    Result := GetIniString('Setup', K, Unset, F);
end;

function AnswerGiven(const K: String): Boolean;
begin
  Result := (CmdArg(K) <> Unset) or (InfArg(K) <> Unset);
end;

function Answer(const K, Def: String): String;
begin
  Result := CmdArg(K);
  if Result = Unset then Result := InfArg(K);
  if Result = Unset then Result := Def;
end;

// 기본값 → 이전 설치 값 → 응답 파일 → 명령줄 순으로 덮어쓴다.
procedure InitValue(const K, Def: String);
var
  V: String;
begin
  V := Def;
  if HasPrev(K) then V := PrevV(K);
  SetV(K, Answer(K, V));
end;

// 비밀번호는 명령줄 · 응답 파일로 받지 않는다(값이 로그 · 프로세스 목록에 남는다). 파일 경로 키만 받는다.
procedure RejectSecretArgs(const Names: String);
var
  L: TStringList;
  i: Integer;
begin
  L := TStringList.Create;
  try
    SplitTo(Names, ',', L);
    for i := 0 to L.Count - 1 do
      if AnswerGiven(L[i]) then
        Note(FmtMessage(CustomMessage('SecretArgIgnored'), [L[i]]));
  finally
    L.Free;
  end;
end;

{ ---------- JSON(평평한 객체만) ---------- }

function JsonEscape(const S: String): String;
var
  i: Integer;
  C: Char;
begin
  Result := '';
  for i := 1 to Length(S) do begin
    C := S[i];
    if C = '"' then Result := Result + '\"'
    else if C = '\' then Result := Result + '\\'
    else if C = #10 then Result := Result + '\n'
    else if C = #13 then Result := Result + '\r'
    else if C = #9 then Result := Result + '\t'
    else if Ord(C) < 32 then Result := Result + Format('\u%.4x', [Ord(C)])
    else Result := Result + C;
  end;
end;

// 저장소의 모든 키를 문자열 값으로 낸다. 비밀은 저장소에 없으므로(파일 경로만) 그대로 내도 된다.
function ValuesJson: String;
var
  i: Integer;
begin
  EnsureStores;
  Result := '{';
  for i := 0 to KNames.Count - 1 do begin
    if i > 0 then Result := Result + ',';
    Result := Result + #13#10 + '  "' + JsonEscape(KNames[i]) + '": "' + JsonEscape(KVals[i]) + '"';
  end;
  Result := Result + #13#10 + '}' + #13#10;
end;

// S[P] = '"' 에서 시작하는 문자열을 읽고 P 를 닫는 따옴표 다음으로 옮긴다.
function JsonReadString(const S: String; var P: Integer): String;
var
  C: Char;
begin
  Result := '';
  P := P + 1;
  while P <= Length(S) do begin
    C := S[P];
    if C = '"' then begin
      P := P + 1;
      Exit;
    end;
    if (C = '\') and (P < Length(S)) then begin
      P := P + 1;
      C := S[P];
      if C = 'n' then Result := Result + #10
      else if C = 'r' then Result := Result + #13
      else if C = 't' then Result := Result + #9
      else if (C = 'u') and (P + 4 <= Length(S)) then begin
        Result := Result + Chr(StrToIntDef('$' + Copy(S, P + 1, 4), 63));
        P := P + 4;
      end else
        Result := Result + C;
    end else
      Result := Result + C;
    P := P + 1;
  end;
end;

procedure JsonSkipSpace(const S: String; var P: Integer);
begin
  while (P <= Length(S)) and ((S[P] = ' ') or (S[P] = #9) or (S[P] = #10) or (S[P] = #13)) do
    P := P + 1;
end;

// "Key": 값 을 찾아 문자열 · 숫자 · true/false 를 글자로 돌려준다(중첩 값은 다루지 않는다).
function JsonGet(const S, K: String; var V: String): Boolean;
var
  P, Q: Integer;
begin
  Result := False;
  P := 1;
  repeat
    P := PosFrom('"' + K + '"', S, P);
    if P = 0 then Exit;
    Q := P + Length(K) + 2;
    JsonSkipSpace(S, Q);
    if (Q <= Length(S)) and (S[Q] = ':') then begin
      Q := Q + 1;
      JsonSkipSpace(S, Q);
      if (Q <= Length(S)) and (S[Q] = '"') then
        V := JsonReadString(S, Q)
      else begin
        V := '';
        while (Q <= Length(S)) and (Pos(S[Q], ',}] '#9#13#10) = 0) do begin
          V := V + S[Q];
          Q := Q + 1;
        end;
        if V = 'null' then V := '';
      end;
      Result := True;
      Exit;
    end;
    P := P + 1;
  until False;
end;

// 평평한 객체 { "k": "v", ... } 의 모든 쌍을 Names · Vals 에 담는다.
procedure JsonFlatRead(const S: String; Names, Vals: TStringList);
var
  P: Integer;
  K, V: String;
begin
  P := Pos('{', S) + 1;
  while P <= Length(S) do begin
    JsonSkipSpace(S, P);
    if (P > Length(S)) or (S[P] <> '"') then begin
      P := P + 1;
      Continue;
    end;
    K := JsonReadString(S, P);
    JsonSkipSpace(S, P);
    if (P <= Length(S)) and (S[P] = ':') then begin
      P := P + 1;
      JsonSkipSpace(S, P);
      if (P <= Length(S)) and (S[P] = '"') then
        V := JsonReadString(S, P)
      else begin
        V := '';
        while (P <= Length(S)) and (Pos(S[P], ',}'#9#13#10' ') = 0) do begin
          V := V + S[P];
          P := P + 1;
        end;
      end;
      Names.Add(K);
      Vals.Add(V);
    end;
  end;
end;

function SaveUtf8(const F, S: String): Boolean;
var
  A: TArrayOfString;
begin
  SetArrayLength(A, 1);
  A[0] := S;
  Result := SaveStringsToUTF8FileWithoutBOM(F, A, False);
end;

function LoadUtf8(const F: String; var S: String): Boolean;
var
  Raw: AnsiString;
begin
  Result := LoadStringFromFile(F, Raw);
  if Result then S := UTF8Decode(Raw) else S := '';
end;

{ ---------- 실행 파일 명령 ---------- }

// 설치 중에는 새 판 실행 파일을 임시 폴더에 풀어 부르고(설치 전 검사), 제거 중에는 설치된 것을 부른다.
function ToolExe: String;
begin
  if IsUninstaller then begin
    Result := ExpandConstant('{app}\{#ExeName}');
    Exit;
  end;
  if not ToolExtracted then begin
    ToolExtracted := True;
    try
      ExtractTemporaryFiles('{app}\{#ExeName}');
    except
      Note('tool extract failed: ' + GetExceptionMessage);
    end;
    // 의존 DLL 이 없는 실행 파일(자리 표시 등)도 있다 — 없으면 그대로 둔다
    try
      ExtractTemporaryFiles('{app}\*.dll');
    except
    end;
  end;
  // ExtractTemporaryFiles 는 {tmp} 아래에 "{app}" 이라는 이름의 폴더를 그대로 만든다
  Result := ExpandConstant('{tmp}') + '\{app}\{#ExeName}';
end;

// 출력 · 종료 코드를 받는다. 매개변수에는 파일 경로만 넣고 비밀 값은 넣지 않는다(로그에 남는다).
function RunTool(const Exe, Params: String; var Code: Integer; var Output: String): Boolean;
var
  O: TExecOutput;
  i: Integer;
begin
  Output := '';
  Code := -1;
  Result := FileExists(Exe);
  if Result then
    Result := ExecAndCaptureOutput(Exe, Params, ExtractFileDir(Exe), SW_HIDE, ewWaitUntilTerminated, Code, O);
  if Result then begin
    for i := 0 to GetArrayLength(O.StdOut) - 1 do Output := Output + O.StdOut[i] + #13#10;
    for i := 0 to GetArrayLength(O.StdErr) - 1 do Output := Output + O.StdErr[i] + #13#10;
  end;
  Note(Format('run %s %s -> %d', [ExtractFileName(Exe), Params, Code]));
end;

// 결과 항목: "<error|warn>" #9 "<키>" #9 "<사유>"
procedure AddRes(R: TStringList; const Level, K, Reason: String);
begin
  R.Add(Level + #9 + K + #9 + Reason);
  Note(Format('check %s %s: %s', [Level, K, Reason]));
end;

function Fld(const K: String): String;
begin
  Result := CustomMessage('F_' + K);
end;

// 계약: <exe> --validate-setup <값 JSON> --out <결과 JSON>
//   결과 {"items":[{"key":"…","result":"ok|warn|error","reason":"…"}]} · 종료 코드 0 통과 · 1 항목 실패.
// 결과 파일이 생기지 않으면(옵션을 모르는 판 · 실행 실패) 미지원으로 보고 False — 부른 쪽이 기본 검사로 대신한다.
function ExeValidate(const Scope: String; R: TStringList): Boolean;
var
  InF, OutF, Txt, Body, Chunk, K, Res, Reason: String;
  Code, P, N: Integer;
begin
  Result := False;
  if ToolState = 2 then begin
    Note('validate engine=builtin scope=' + Scope);
    Exit;
  end;
  InF := ExpandConstant('{tmp}\setup-values.json');
  OutF := ExpandConstant('{tmp}\setup-validate.json');
  DeleteFile(OutF);
  SetV('Scope', Scope);
  SaveUtf8(InF, ValuesJson);
  RunTool(ToolExe, '--validate-setup "' + InF + '" --out "' + OutF + '"', Code, Txt);
  DeleteFile(InF);
  if not LoadUtf8(OutF, Body) then begin
    ToolState := 2;
    Note(Format('validate engine=builtin reason="{#ExeName} --validate-setup unsupported (exit %d)" scope=%s', [Code, Scope]));
    Exit;
  end;
  DeleteFile(OutF);
  ToolState := 1;
  Note('validate engine=exe scope=' + Scope);
  P := 1;
  repeat
    P := PosFrom('"key"', Body, P);
    if P = 0 then Break;
    N := PosFrom('"key"', Body, P + 5);
    if N = 0 then N := Length(Body) + 1;
    Chunk := Copy(Body, P, N - P);
    if JsonGet(Chunk, 'key', K) and JsonGet(Chunk, 'result', Res) and (Res <> 'ok') then begin
      if not JsonGet(Chunk, 'reason', Reason) then Reason := Res;
      AddRes(R, Res, K, Reason);
    end;
    P := N;
  until N > Length(Body);
  Result := True;
end;

// 업그레이드 · 재설치 때 창을 미리 채울 값.
//   ① <exe> --print-setup --out <파일>(비밀 없는 현재 값, 평평한 JSON) ② 지난 설치가 남긴 값(Inno 이전 데이터)
procedure LoadPrevious(const KeyList: String);
var
  F, Txt, Body, V: String;
  Code, i: Integer;
  L: TStringList;
begin
  EnsureStores;
  F := ExpandConstant('{tmp}\setup-print.json');
  RunTool(ToolExe, '--print-setup --out "' + F + '"', Code, Txt);
  if LoadUtf8(F, Body) then begin
    DeleteFile(F);
    JsonFlatRead(Body, PNames, PVals);
    Note(Format('previous values engine=exe count=%d', [PNames.Count]));
    Exit;
  end;
  L := TStringList.Create;
  try
    SplitTo(KeyList, ',', L);
    for i := 0 to L.Count - 1 do begin
      V := GetPreviousData(L[i], Unset);
      if V <> Unset then SetPrev(L[i], V);
    end;
  finally
    L.Free;
  end;
  Note(Format('previous values engine=previous-data (print-setup unsupported, exit %d) count=%d', [Code, PNames.Count]));
end;

{ ---------- 기본 검사(실행 파일이 검사를 지원하지 않을 때만) ---------- }

procedure BuiltinBegin;
begin
  ListenCached := False;
end;

procedure ChkRequired(R: TStringList; const K: String);
begin
  if Trim(GetV(K)) = '' then AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Required'), [Fld(K)]));
end;

procedure ChkInt(R: TStringList; const K: String; Lo, Hi: Integer);
var
  V: String;
begin
  V := Trim(GetV(K));
  if (not IsDigits(V)) or (Length(V) > 9) or (StrToInt(V) < Lo) or (StrToInt(V) > Hi) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Int'), [Fld(K), IntToStr(Lo), IntToStr(Hi)]));
end;

procedure ChkChoice(R: TStringList; const K, Choices: String);
begin
  if not InList(GetV(K), Choices) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Choice'), [Fld(K), Choices]));
end;

// netstat 의 수신 대기 소켓(상대 주소 0.0.0.0:0 · [::]:0 — 언어와 상관없음) 중 그 포트가 있는지.
function PortListening(Port: Integer): Boolean;
var
  Code, i: Integer;
  Lines, Cols: TStringList;
  Local: String;
begin
  if not ListenCached then begin
    RunTool(ExpandConstant('{sys}\netstat.exe'), '-an', Code, ListenCache);
    ListenCached := True;
  end;
  Result := False;
  Lines := TStringList.Create;
  Cols := TStringList.Create;
  try
    Lines.Text := ListenCache;
    for i := 0 to Lines.Count - 1 do begin
      SplitTo(Lines[i], ' ', Cols);
      if (Cols.Count >= 3) and (CompareText(Cols[0], 'TCP') = 0) and
         ((Cols[2] = '0.0.0.0:0') or (Cols[2] = '[::]:0')) then begin
        Local := Cols[1];
        if Copy(Local, Length(Local) - Length(IntToStr(Port)), Length(Local)) = ':' + IntToStr(Port) then begin
          Result := True;
          Exit;
        end;
      end;
    end;
  finally
    Lines.Free;
    Cols.Free;
  end;
end;

// 포트: 범위 · 서로 다름 · 개발 판 대역 경고 · 사용 중(업그레이드 때 자기 값은 제외 — 자기 서비스가 쓰고 있다)
procedure ChkPort(R: TStringList; const K, Others: String);
var
  L: TStringList;
  i, Port: Integer;
begin
  ChkInt(R, K, 1024, 65535);
  if not IsDigits(GetV(K)) or (Length(GetV(K)) > 5) then Exit;
  Port := StrToInt(GetV(K));
  if (Port < 1024) or (Port > 65535) then Exit;
  L := TStringList.Create;
  try
    SplitTo(Others, ',', L);
    for i := 0 to L.Count - 1 do
      if GetV(L[i]) = GetV(K) then
        AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PortSame'), [Fld(K), Fld(L[i])]));
  finally
    L.Free;
  end;
  if (Port >= 17000) and (Port <= 17999) then
    AddRes(R, 'warn', K, FmtMessage(CustomMessage('V_PortDev'), [Fld(K), IntToStr(Port)]));
  if not (ExistingConfig and (PrevV(K) = GetV(K))) and PortListening(Port) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PortInUse'), [Fld(K), IntToStr(Port)]));
end;

function IsAbsPath(const P: String): Boolean;
begin
  Result := (Length(P) >= 3) and (P[2] = ':') and (P[3] = '\') and
            (Pos(Uppercase(P[1]), 'ABCDEFGHIJKLMNOPQRSTUVWXYZ') > 0);
end;

function ExistingAncestor(P: String): String;
begin
  P := RemoveBackslashUnlessRoot(P);
  while not DirExists(P) do begin
    if (ExtractFileDir(P) = P) or (ExtractFileDir(P) = '') then begin
      P := '';
      Break;
    end;
    P := ExtractFileDir(P);
  end;
  Result := P;
end;

// 아직 없는 폴더는 가장 가까운 있는 상위 폴더에 시험 파일을 써 본다(검사가 폴더를 만들지 않게).
function DirWritable(const P: String): Boolean;
var
  A, F: String;
begin
  A := ExistingAncestor(P);
  Result := A <> '';
  if not Result then Exit;
  F := AddBackslash(A) + '.opennvr-setup-write-test.tmp';
  Result := SaveStringToFile(F, 'x', False);
  if Result then DeleteFile(F);
end;

function FileSystemOf(const P: String): String;
var
  Name, Fs: String;
  Serial, MaxLen, Flags: DWORD;
begin
  Name := StringOfChar(' ', 261);
  Fs := StringOfChar(' ', 261);
  if GetVolumeInformation(ExtractFileDrive(P) + '\', Name, 261, Serial, MaxLen, Flags, Fs, 261) then
    Result := Trim(Copy(Fs, 1, Pos(#0, Fs + #0) - 1))
  else
    Result := '';
end;

function SamePathOrInside(A, B: String): Boolean;
begin
  A := Lowercase(AddBackslash(A));
  B := Lowercase(AddBackslash(B));
  Result := (Copy(A, 1, Length(B)) = B) or (Copy(B, 1, Length(A)) = A);
end;

procedure ChkDir(R: TStringList; const K: String; NeedNtfs: Boolean);
var
  P, Fs: String;
begin
  P := Trim(GetV(K));
  if not IsAbsPath(P) then begin
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PathAbs'), [Fld(K)]));
    Exit;
  end;
  if not DirWritable(P) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PathWrite'), [Fld(K), P]));
  if NeedNtfs then begin
    Fs := FileSystemOf(P);
    if (Fs <> '') and (CompareText(Fs, 'NTFS') <> 0) then
      AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PathNtfs'), [Fld(K), P, Fs]));
  end;
end;

procedure ChkFile(R: TStringList; const K: String);
begin
  if not FileExists(Trim(GetV(K))) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_File'), [Fld(K), GetV(K)]));
end;

function IsIPv4(const S: String): Boolean;
var
  L: TStringList;
  i: Integer;
begin
  L := TStringList.Create;
  try
    SplitTo(S + '.', '.', L);
    Result := (L.Count = 4) and (Pos('..', S) = 0) and (Copy(S, 1, 1) <> '.') and (Copy(S, Length(S), 1) <> '.');
    for i := 0 to L.Count - 1 do
      if not IsDigits(L[i]) or (Length(L[i]) > 3) or (StrToInt(L[i]) > 255) then Result := False;
  finally
    L.Free;
  end;
end;

function IsIPv6(const S: String): Boolean;
var
  i: Integer;
begin
  Result := (Pos(':', S) > 0) and (Length(S) <= 45);
  for i := 1 to Length(S) do
    if Pos(Lowercase(S[i]), '0123456789abcdef:.') = 0 then Result := False;
end;

function IsHostName(const S: String): Boolean;
var
  i: Integer;
begin
  Result := (S <> '') and (Length(S) <= 253);
  for i := 1 to Length(S) do
    if Pos(Lowercase(S[i]), 'abcdefghijklmnopqrstuvwxyz0123456789.-') = 0 then Result := False;
end;

// host · host:port · [IPv6]:port
function IsHostPort(const S: String): Boolean;
var
  Host, Port: String;
  P: Integer;
begin
  if Copy(S, 1, 1) = '[' then begin
    P := Pos(']', S);
    Result := (P > 2) and IsIPv6(Copy(S, 2, P - 2));
    Port := Copy(S, P + 2, Length(S));
    if Result and (P < Length(S)) then
      Result := (S[P + 1] = ':') and IsDigits(Port) and (Length(Port) <= 5) and (StrToInt(Port) >= 1) and (StrToInt(Port) <= 65535);
    Exit;
  end;
  P := Pos(':', S);
  if P = 0 then begin
    Result := IsHostName(S);
    Exit;
  end;
  Host := Copy(S, 1, P - 1);
  Port := Copy(S, P + 1, Length(S));
  Result := IsHostName(Host) and IsDigits(Port) and (Length(Port) <= 5) and (StrToInt(Port) >= 1) and (StrToInt(Port) <= 65535);
end;

procedure ChkCidrList(R: TStringList; const K: String);
var
  L: TStringList;
  i, P: Integer;
  Addr, Bits: String;
  Ok: Boolean;
begin
  L := TStringList.Create;
  try
    SplitTo(GetV(K), ',', L);
    for i := 0 to L.Count - 1 do begin
      P := Pos('/', L[i]);
      Addr := Copy(L[i], 1, P - 1);
      Bits := Copy(L[i], P + 1, Length(L[i]));
      Ok := (P > 0) and IsDigits(Bits) and (Length(Bits) <= 3);
      if Ok and (StrToInt(Bits) = 0) then begin
        AddRes(R, 'error', K, FmtMessage(CustomMessage('V_CidrAll'), [Fld(K), L[i]]));
        Continue;
      end;
      if Ok then
        Ok := (IsIPv4(Addr) and (StrToInt(Bits) <= 32)) or (IsIPv6(Addr) and (StrToInt(Bits) <= 128));
      if not Ok then AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Cidr'), [Fld(K), L[i]]));
    end;
  finally
    L.Free;
  end;
end;

procedure ChkIpList(R: TStringList; const K: String);
var
  L: TStringList;
  i: Integer;
begin
  L := TStringList.Create;
  try
    SplitTo(GetV(K), ',', L);
    for i := 0 to L.Count - 1 do
      if Pos('/', L[i]) > 0 then
        AddRes(R, 'error', K, FmtMessage(CustomMessage('V_IpHost'), [Fld(K), L[i]]))
      else if not (IsIPv4(L[i]) or IsIPv6(L[i])) then
        AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Ip'), [Fld(K), L[i]]));
  finally
    L.Free;
  end;
end;

procedure ChkAddrList(R: TStringList; const K: String);
var
  L: TStringList;
  i: Integer;
begin
  L := TStringList.Create;
  try
    SplitTo(GetV(K), ',', L);
    for i := 0 to L.Count - 1 do
      if not IsHostPort(L[i]) then
        AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Addr'), [Fld(K), L[i]]));
  finally
    L.Free;
  end;
end;

procedure ChkHttpsList(R: TStringList; const K: String);
var
  L: TStringList;
  i, P: Integer;
  Rest: String;
begin
  L := TStringList.Create;
  try
    SplitTo(GetV(K), ',', L);
    for i := 0 to L.Count - 1 do begin
      Rest := '';
      if CompareText(Copy(L[i], 1, 8), 'https://') = 0 then begin
        Rest := Copy(L[i], 9, Length(L[i]));
        P := Pos('/', Rest);
        if P > 0 then Rest := Copy(Rest, 1, P - 1);
      end;
      if (Rest = '') or not IsHostPort(Rest) then
        AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Https'), [Fld(K), L[i]]));
    end;
  finally
    L.Free;
  end;
end;

procedure ChkFingerprints(R: TStringList; const K: String);
var
  L: TStringList;
  i: Integer;
  F: String;
begin
  L := TStringList.Create;
  try
    SplitTo(GetV(K), ',', L);
    for i := 0 to L.Count - 1 do begin
      F := L[i];
      StringChangeEx(F, ':', '', True);
      StringChangeEx(F, ' ', '', True);
      if (Length(F) <> 64) or not IsHex(F) then
        AddRes(R, 'error', K, FmtMessage(CustomMessage('V_Fp'), [Fld(K), L[i]]));
    end;
  finally
    L.Free;
  end;
end;

function IsUserId(const S: String): Boolean;
var
  i: Integer;
begin
  Result := (Length(S) >= 3) and (Length(S) <= 32) and (Pos(Lowercase(Copy(S, 1, 1)), 'abcdefghijklmnopqrstuvwxyz') > 0);
  for i := 1 to Length(S) do
    if Pos(Lowercase(S[i]), 'abcdefghijklmnopqrstuvwxyz0123456789._-') = 0 then Result := False;
  // 금지 이름(대소문자 무시) — 출처: apps/nvr-server/src/auth/auth_service.cpp kReservedNames + 제품 이름(opennvr · open-nvr).
  // 서버 시작 검사 · --validate-setup 과 같은 목록이다 — 바꾸면 셋을 같이.
  if Pos(',' + Lowercase(S) + ',', ',root,admin,administrator,sysadmin,system,guest,user,test,operator,nvr,opennvr,open-nvr,') > 0 then
    Result := False;
end;

// 비밀번호 조합 규칙(서버가 같은 규칙으로 다시 검사한다). 결과는 사유만 — 비밀번호는 로그에 남기지 않는다.
procedure ChkPassword(R: TStringList; const K, Pw, User: String);
var
  i, Up, Lo, Dg, Sp, A, B: Integer;
  L, Row, Tri: String;
  Rows: TStringList;
  j: Integer;
begin
  if (Length(Pw) < 9) or (Length(Pw) > 64) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PwLen'), [Fld(K)]));
  Up := 0; Lo := 0; Dg := 0; Sp := 0;
  for i := 1 to Length(Pw) do
    if (Pw[i] >= 'A') and (Pw[i] <= 'Z') then Up := Up + 1
    else if (Pw[i] >= 'a') and (Pw[i] <= 'z') then Lo := Lo + 1
    else if (Pw[i] >= '0') and (Pw[i] <= '9') then Dg := Dg + 1
    else if (Ord(Pw[i]) >= 33) and (Ord(Pw[i]) <= 126) then Sp := Sp + 1;
  if (Up = 0) or (Lo = 0) or (Dg = 0) or (Sp = 0) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PwClass'), [Fld(K)]));
  L := Lowercase(Pw);
  if (Length(User) >= 3) and (Pos(Lowercase(User), L) > 0) then
    AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PwId'), [Fld(K)]));
  for i := 1 to Length(L) - 2 do
    if (L[i] = L[i + 1]) and (L[i] = L[i + 2]) then begin
      AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PwRepeat'), [Fld(K)]));
      Break;
    end;
  Rows := TStringList.Create;
  try
    Rows.CommaText := 'abcdefghijklmnopqrstuvwxyz,0123456789,qwertyuiop,asdfghjkl,zxcvbnm';
    for j := 0 to Rows.Count - 1 do begin
      Row := Rows[j];
      for i := 1 to Length(Row) - 2 do begin
        Tri := Copy(Row, i, 3);
        A := Pos(Tri, L);
        B := Pos(Tri[3] + Tri[2] + Tri[1], L);
        if (A > 0) or (B > 0) then begin
          AddRes(R, 'error', K, FmtMessage(CustomMessage('V_PwSeq'), [Fld(K)]));
          Exit;
        end;
      end;
    end;
  finally
    Rows.Free;
  end;
end;

{ ---------- 판 · 업그레이드 ---------- }

function UninstallKey: String;
begin
  Result := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{' + '{#AppIdGuid}' + '}_is1';
end;

function InstalledVersion: String;
begin
  if not RegQueryStringValue(HKA, UninstallKey, 'DisplayVersion', Result) then Result := '';
end;

function InstalledDir: String;
begin
  if not RegQueryStringValue(HKA, UninstallKey, 'Inno Setup: App Path', Result) then Result := '';
end;

function IsUpgrade: Boolean;
begin
  Result := InstalledVersion <> '';
end;

function NextVerPart(var S: String): Integer;
var
  P: Integer;
begin
  P := Pos('.', S);
  if P = 0 then P := Length(S) + 1;
  Result := StrToIntDef(Copy(S, 1, P - 1), 0);
  S := Copy(S, P + 1, Length(S));
end;

// 음수 A<B · 0 같음 · 양수 A>B (점으로 나눈 숫자 4칸까지)
function CompareVer(A, B: String): Integer;
var
  i, X, Y: Integer;
begin
  Result := 0;
  for i := 1 to 4 do begin
    X := NextVerPart(A);
    Y := NextVerPart(B);
    if X <> Y then begin
      Result := X - Y;
      Exit;
    end;
  end;
end;

function DirIsEmpty(const D: String): Boolean;
var
  F: TFindRec;
begin
  Result := True;
  if FindFirst(AddBackslash(D) + '*', F) then
    try
      repeat
        if (F.Name <> '.') and (F.Name <> '..') then begin
          Result := False;
          Exit;
        end;
      until not FindNext(F);
    finally
      FindClose(F);
    end;
end;

// [InstallDelete] 의 조건: 업그레이드이고, 비울 폴더가 지난번에 이 제품을 깐 그 폴더일 때만.
function ShouldEmptyAppDir: Boolean;
var
  Dir: String;
begin
  Dir := RemoveBackslash(WizardDirValue);
  Result := IsUpgrade and (CompareText(Dir, RemoveBackslash(InstalledDir)) = 0) and
            (FileExists(Dir + '\unins000.dat') or FileExists(Dir + '\{#ExeName}'));
  Note(Format('empty program folder=%d dir=%s', [Ord(Result), Dir]));
end;

// 새로 설치할 폴더는 비어 있어야 한다 — 다음 업그레이드가 그 폴더를 통째로 비우기 때문이다.
function AppDirProblem: String;
var
  Dir: String;
begin
  Result := '';
  Dir := RemoveBackslash(WizardDirValue);
  if DirExists(Dir) and not DirIsEmpty(Dir) and
     not (IsUpgrade and (CompareText(Dir, RemoveBackslash(InstalledDir)) = 0)) then
    Result := CustomMessage('DirNotEmpty');
end;

<event('InitializeSetup')>
function CommonInitializeSetup: Boolean;
begin
  Result := True;
  if IsUpgrade then begin
    Note(Format('upgrade from=%s to={#AppVersion} dir=%s', [InstalledVersion, InstalledDir]));
    if (CompareVer('{#AppVersion}', InstalledVersion) <= 0) and (CmdArg('ALLOWDOWNGRADE') <> '1') then begin
      Note('refused: not a newer version');
      SuppressibleMsgBox(FmtMessage(CustomMessage('Downgrade'), [InstalledVersion, '{#AppVersion}']), mbError, MB_OK, IDOK);
      Result := False;
    end;
  end;
end;

{ ---------- 설정 창 배치 · 값 묶기 ---------- }

function LabelWidth: Integer;
begin
  Result := ScaleX(170);
end;

procedure LayStart(Page: TWizardPage);
begin
  LayParent := Page.Surface;
  LayTop := 0;
end;

procedure LaySkip(Pixels: Integer);
begin
  LayTop := LayTop + ScaleY(Pixels);
end;

function LayText(const Caption: String): TNewStaticText;
begin
  Result := TNewStaticText.Create(WizardForm);
  Result.Parent := LayParent;
  Result.Left := 0;
  Result.Top := LayTop;
  Result.Width := LayParent.Width;
  Result.AutoSize := False;
  Result.WordWrap := True;
  Result.Caption := Caption;
  Result.Height := ScaleY(30);
  LayTop := LayTop + Result.Height + ScaleY(4);
end;

function RowLabel(const Caption: String): TNewStaticText;
begin
  Result := TNewStaticText.Create(WizardForm);
  Result.Parent := LayParent;
  Result.Left := 0;
  Result.Top := LayTop + ScaleY(3);
  Result.Caption := Caption;
  LastLabel := Result;
end;

function RowEdit(const K: String; Right: Integer): TNewEdit;
begin
  RowLabel(Fld(K));
  Result := TNewEdit.Create(WizardForm);
  Result.Parent := LayParent;
  Result.Left := LabelWidth;
  Result.Top := LayTop;
  Result.Width := LayParent.Width - LabelWidth - Right;
  LayTop := LayTop + Result.Height + ScaleY(6);
end;

function RowPassword(const K: String): TPasswordEdit;
begin
  RowLabel(Fld(K));
  Result := TPasswordEdit.Create(WizardForm);
  Result.Parent := LayParent;
  Result.Left := LabelWidth;
  Result.Top := LayTop;
  Result.Width := LayParent.Width - LabelWidth;
  LayTop := LayTop + Result.Height + ScaleY(6);
end;

// Captions · Values 는 쉼표 목록(같은 순서). 콤보는 값이 아니라 화면 문구를 보인다.
function RowCombo(const K, Captions: String): TNewComboBox;
var
  L: TStringList;
  i: Integer;
begin
  RowLabel(Fld(K));
  Result := TNewComboBox.Create(WizardForm);
  Result.Parent := LayParent;
  Result.Style := csDropDownList;
  Result.Left := LabelWidth;
  Result.Top := LayTop;
  Result.Width := LayParent.Width - LabelWidth;
  L := TStringList.Create;
  try
    SplitTo(Captions, '|', L);
    for i := 0 to L.Count - 1 do Result.Items.Add(L[i]);
  finally
    L.Free;
  end;
  LayTop := LayTop + Result.Height + ScaleY(6);
end;

function RowCheck(const K: String): TNewCheckBox;
begin
  Result := TNewCheckBox.Create(WizardForm);
  Result.Parent := LayParent;
  Result.Left := LabelWidth;
  Result.Top := LayTop;
  Result.Width := LayParent.Width - LabelWidth;
  Result.Caption := Fld(K);
  LayTop := LayTop + Result.Height + ScaleY(6);
end;

// 바로 앞 줄 오른쪽에 붙는 버튼(찾아보기 · 시험)
function RowButton(Edit: TControl; const Caption: String; Width: Integer; Handler: TNotifyEvent): TNewButton;
begin
  Result := TNewButton.Create(WizardForm);
  Result.Parent := LayParent;
  Result.Caption := Caption;
  Result.Width := ScaleX(Width);
  Result.Left := LayParent.Width - Result.Width;
  Result.Top := Edit.Top - ScaleY(1);
  Result.Height := Edit.Height + ScaleY(2);
  Result.OnClick := Handler;
end;

procedure AddBind(const K: String; Kind, PageID: Integer; Edit: TNewEdit; Check: TNewCheckBox; Combo: TNewComboBox; const Values: String);
var
  n: Integer;
begin
  n := GetArrayLength(Binds);
  SetArrayLength(Binds, n + 1);
  Binds[n].Key := K;
  Binds[n].Kind := Kind;
  Binds[n].PageID := PageID;
  Binds[n].Edit := Edit;
  Binds[n].Check := Check;
  Binds[n].Combo := Combo;
  Binds[n].Values := Values;
end;

procedure BindEdit(const K: String; Page: TWizardPage; E: TNewEdit);
begin
  AddBind(K, BkEdit, Page.ID, E, nil, nil, '');
end;

procedure BindCheck(const K: String; Page: TWizardPage; C: TNewCheckBox);
begin
  AddBind(K, BkCheck, Page.ID, nil, C, nil, '');
end;

procedure BindCombo(const K: String; Page: TWizardPage; C: TNewComboBox; const Values: String);
begin
  AddBind(K, BkCombo, Page.ID, nil, nil, C, Values);
end;

function ComboIndex(const Values, V: String): Integer;
var
  L: TStringList;
begin
  L := TStringList.Create;
  try
    SplitTo(Values, ',', L);
    Result := L.IndexOf(V);
  finally
    L.Free;
  end;
end;

function ComboValue(const Values: String; Index: Integer): String;
var
  L: TStringList;
begin
  L := TStringList.Create;
  try
    SplitTo(Values, ',', L);
    if (Index >= 0) and (Index < L.Count) then Result := L[Index] else Result := '';
  finally
    L.Free;
  end;
end;

procedure ControlsFromValues;
var
  i: Integer;
begin
  for i := 0 to GetArrayLength(Binds) - 1 do
    case Binds[i].Kind of
      BkEdit: Binds[i].Edit.Text := GetV(Binds[i].Key);
      BkCheck: Binds[i].Check.Checked := GetV(Binds[i].Key) = '1';
      BkCombo: Binds[i].Combo.ItemIndex := ComboIndex(Binds[i].Values, GetV(Binds[i].Key));
    end;
end;

// PageID < 0 이면 모든 창
procedure ValuesFromControls(PageID: Integer);
var
  i: Integer;
begin
  for i := 0 to GetArrayLength(Binds) - 1 do
    if (PageID < 0) or (Binds[i].PageID = PageID) then
      case Binds[i].Kind of
        BkEdit: SetV(Binds[i].Key, Trim(Binds[i].Edit.Text));
        BkCheck: if Binds[i].Check.Checked then SetV(Binds[i].Key, '1') else SetV(Binds[i].Key, '0');
        BkCombo: SetV(Binds[i].Key, ComboValue(Binds[i].Values, Binds[i].Combo.ItemIndex));
      end;
end;

function KeysOfPage(PageID: Integer): String;
var
  i: Integer;
begin
  Result := '';
  for i := 0 to GetArrayLength(Binds) - 1 do
    if Binds[i].PageID = PageID then Result := Result + Binds[i].Key + ',';
end;

// 업그레이드에서 바꿀 수 없는 항목은 읽기 전용으로만 보인다.
procedure SetKeyEnabled(const K: String; Enabled: Boolean);
var
  i: Integer;
begin
  for i := 0 to GetArrayLength(Binds) - 1 do
    if CompareText(Binds[i].Key, K) = 0 then
      case Binds[i].Kind of
        BkEdit: Binds[i].Edit.Enabled := Enabled;
        BkCheck: Binds[i].Check.Enabled := Enabled;
        BkCombo: Binds[i].Combo.Enabled := Enabled;
      end;
end;

function YesNo(B: Boolean): String;
begin
  if B then Result := CustomMessage('Yes') else Result := CustomMessage('No');
end;

function DisplayValue(const B: TBind): String;
begin
  case B.Kind of
    BkCheck: if GetV(B.Key) = '1' then Result := CustomMessage('Yes') else Result := CustomMessage('No');
    BkCombo: if B.Combo.ItemIndex >= 0 then Result := B.Combo.Items[B.Combo.ItemIndex] else Result := GetV(B.Key);
  else
    Result := GetV(B.Key);
  end;
end;

// 요약: 창마다 "항목: 값", 이전 설치 값과 다르면 (바뀜). Visible 이 False 인 창의 키는 뺀다.
function SummaryText(Visible: TStringList): String;
var
  i: Integer;
  Mark: String;
begin
  Result := '';
  for i := 0 to GetArrayLength(Binds) - 1 do
    if Visible.IndexOf(IntToStr(Binds[i].PageID)) >= 0 then begin
      Mark := '';
      if ExistingConfig and HasPrev(Binds[i].Key) and (PrevV(Binds[i].Key) <> GetV(Binds[i].Key)) then
        Mark := '  ' + CustomMessage('Changed');
      Result := Result + Fld(Binds[i].Key) + ': ' + DisplayValue(Binds[i]) + Mark + #13#10;
    end;
end;

// [고치기] — 고른 창이 나올 때까지 뒤로 간다.
procedure GoBackTo(PageID: Integer);
var
  n: Integer;
begin
  n := 0;
  while (WizardForm.CurPageID <> PageID) and (n < 40) do begin
    WizardForm.BackButton.OnClick(WizardForm.BackButton);
    n := n + 1;
  end;
end;

// 검사 결과를 보인다: 오류가 있으면 False, 경고만 있으면 계속할지 묻는다. 조용한 설치에서는 로그만 남긴다.
function ReportResults(R: TStringList): Boolean;
var
  i: Integer;
  Errs, Warns: String;
  Cols: TStringList;
begin
  Errs := '';
  Warns := '';
  Cols := TStringList.Create;
  try
    for i := 0 to R.Count - 1 do begin
      SplitTo(R[i], #9, Cols);
      if Cols.Count < 3 then Continue;
      if Cols[0] = 'error' then Errs := Errs + '• ' + Cols[2] + #13#10
      else Warns := Warns + '• ' + Cols[2] + #13#10;
    end;
  finally
    Cols.Free;
  end;
  Result := Errs = '';
  if WizardSilent then Exit;
  if not Result then
    MsgBox(FmtMessage(CustomMessage('ValidateErrors'), [Errs]), mbError, MB_OK)
  else if Warns <> '' then
    Result := MsgBox(FmtMessage(CustomMessage('ValidateWarnings'), [Warns]), mbConfirmation, MB_YESNO) = IDYES;
end;

{ ---------- 기존 설정 유지 창 ---------- }

procedure CreateKeepPage(AfterID: Integer);
begin
  KeepPage := CreateCustomPage(AfterID, CustomMessage('KeepTitle'), CustomMessage('KeepSub'));
  LayStart(KeepPage);
  KeepRadio := TNewRadioButton.Create(WizardForm);
  KeepRadio.Parent := KeepPage.Surface;
  KeepRadio.Width := KeepPage.SurfaceWidth;
  KeepRadio.Caption := CustomMessage('KeepKeep');
  KeepRadio.Checked := KeepSettings;
  LayTop := KeepRadio.Height + ScaleY(8);
  EditRadio := TNewRadioButton.Create(WizardForm);
  EditRadio.Parent := KeepPage.Surface;
  EditRadio.Top := LayTop;
  EditRadio.Width := KeepPage.SurfaceWidth;
  EditRadio.Caption := CustomMessage('KeepEdit');
  EditRadio.Checked := not KeepSettings;
  LayTop := LayTop + EditRadio.Height + ScaleY(16);
  LayText(CustomMessage('KeepNote')).Height := ScaleY(60);
end;

<event('NextButtonClick')>
function KeepNextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (KeepPage <> nil) and (CurPageID = KeepPage.ID) then begin
    KeepSettings := KeepRadio.Checked;
    Note(Format('keep settings=%d (wizard)', [Ord(KeepSettings)]));
  end;
end;

{ ---------- 응답 파일 저장 · 이전 데이터 ---------- }

function IsSecretPathKey(const K: String): Boolean;
begin
  Result := InList(K, 'AdminPasswordFile,PfxPasswordFile,JoinTokenFile,Scope');
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
var
  i: Integer;
begin
  EnsureStores;
  for i := 0 to KNames.Count - 1 do
    if not IsSecretPathKey(KNames[i]) then
      SetPreviousData(PreviousDataKey, KNames[i], KVals[i]);
end;

// /SAVEINF 는 Inno 자체 키만 쓴다 — 설정 창 키(비밀 파일 경로 제외)를 같은 [Setup] 절에 더한다.
<event('CurStepChanged')>
procedure SaveInfStep(CurStep: TSetupStep);
var
  F: String;
  i: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  F := ExpandConstant('{param:SAVEINF|}');
  if F = '' then Exit;
  EnsureStores;
  for i := 0 to KNames.Count - 1 do
    if not IsSecretPathKey(KNames[i]) then
      SetIniString('Setup', KNames[i], KVals[i], F);
end;

{ ---------- 설치 뒤 확인 결과 ---------- }

procedure PostFail(const S: String);
begin
  EnsureStores;
  PostFailures.Add(S);
  Note('post-install failure: ' + S);
end;

// 실행 파일 명령 하나를 돌려 성공 여부를 낸다. 종료 코드 2 는 "이 판이 그 명령을 모름" 으로 따로 알린다.
function RunStep(const Exe, Params, Name: String; var Output: String): Boolean;
var
  Code: Integer;
begin
  RunTool(Exe, Params, Code, Output);
  Result := Code = 0;
  if Code = ExitUsage then
    PostFail(FmtMessage(CustomMessage('StepUnsupported'), [Name, IntToStr(Code)]))
  else if not Result then
    PostFail(FmtMessage(CustomMessage('StepFailed'), [Name, IntToStr(Code)]));
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := 0;
  if (PostFailures <> nil) and (PostFailures.Count > 0) then Result := ExitPostInstallFailed;
end;

<event('CurPageChanged')>
procedure FinishedPageChanged(CurPageID: Integer);
begin
  if (CurPageID <> wpFinished) or (PostFailures = nil) or (PostFailures.Count = 0) then Exit;
  WizardForm.FinishedHeadingLabel.Caption := CustomMessage('PostFailedTitle');
  WizardForm.FinishedLabel.Caption := FmtMessage(CustomMessage('PostFailedText'), [PostFailures.Text, ExpandConstant('{log}')]);
end;

{ ---------- 특징 슬라이드(설치 진행 화면) ---------- }

procedure ShowSlide;
var
  Id, F: String;
begin
  Id := SlideIds[SlideIndex mod SlideIds.Count];
  F := ExpandConstant('{tmp}\' + Id + '.png');
  try
    if not FileExists(F) then ExtractTemporaryFile(Id + '.png');
    SlideImage.PngImage.LoadFromFile(F);
    StringChangeEx(Id, '-', '_', True);
    SlideLabel.Caption := CustomMessage('Scene_' + Id);
  except
    Note('slide failed: ' + GetExceptionMessage);
  end;
end;

procedure SlideTick(Wnd, Msg, IdEvent, Time: Longword);
begin
  SlideIndex := SlideIndex + 1;
  ShowSlide;
end;

procedure StopSlides;
begin
  if SlideTimer <> 0 then KillTimer(0, SlideTimer);
  SlideTimer := 0;
end;

procedure StartSlides;
var
  Top, W, H, Avail: Integer;
  Page: TNewNotebookPage;
begin
  SlideIds := TStringList.Create;
  SplitTo('{#Slides}', ',', SlideIds);
  if SlideIds.Count = 0 then Exit;
  Page := WizardForm.InstallingPage;
  Top := WizardForm.ProgressGauge.Top + WizardForm.ProgressGauge.Height + ScaleY(14);
  Avail := Page.Height - Top - ScaleY(26);
  // 화면 비율 16:10 을 지키며 남은 칸에 맞춘다
  W := Page.Width;
  H := W * 10 div 16;
  if H > Avail then begin
    H := Avail;
    W := H * 16 div 10;
  end;
  SlideImage := TBitmapImage.Create(WizardForm);
  SlideImage.Parent := Page;
  SlideImage.SetBounds((Page.Width - W) div 2, Top, W, H);
  SlideImage.Stretch := True;
  SlideLabel := TNewStaticText.Create(WizardForm);
  SlideLabel.Parent := Page;
  SlideLabel.AutoSize := False;
  SlideLabel.Alignment := taCenter;
  SlideLabel.SetBounds(0, Top + H + ScaleY(6), Page.Width, ScaleY(18));
  SlideIndex := 0;
  ShowSlide;
  SlideTimer := SetTimer(0, 0, 4000, CreateCallback(@SlideTick));
end;

<event('CurPageChanged')>
procedure SlidesPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpInstalling) and not WizardSilent then StartSlides
  else StopSlides;
end;

<event('DeinitializeSetup')>
procedure SlidesDeinitialize;
begin
  StopSlides;
end;
