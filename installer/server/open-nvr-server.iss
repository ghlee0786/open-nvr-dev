; Open NVR Server 설치 관리자(Windows x64).
;   ISCC /DAppVersion=1.2.3 /DStageDir=<설치할 파일 폴더> installer\server\open-nvr-server.iss
; 서버는 화면이 없는 서비스다. 서비스 등록 · 서비스 계정 · 폴더 권한 · 방화벽 · 복구 옵션은 이 스크립트가 직접 만들지 않고
; nvr-server --install-service 가 한다(규칙을 만드는 코드는 실행 파일 하나). 이 스크립트는 그 명령을 부르고 결과를 보고한다.

#define Component "server"
#define ComponentTitle "Server"
#define AppIdGuid "F0583B99-9BF7-450D-A02C-5AF7EF759232"
#define ProductName "Open NVR Server"
#define ExeName "nvr-server.exe"
#define ServiceName "nvr-server"
#ifdef SelfTest
  #define MinWinVersion "10.0"
#else
  ; Windows Server 2022(빌드 20348) 이상 — 서버 OS 인지는 코드에서 따로 본다
  #define MinWinVersion "10.0.20348"
#endif

#include "..\common\setup.iss"

[Setup]
CloseApplications=no

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
; 시작 메뉴에는 진단 바로 가기 하나만 둔다 — 관리자 권한 콘솔에서 자가 진단을 돌린다.
Name: "{group}\{cm:DiagShortcut}"; Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; \
  Parameters: "-NoProfile -WindowStyle Hidden -Command ""Start-Process -Verb RunAs $env:ComSpec -ArgumentList '/k \""{app}\{#ExeName}\"" --doctor'"""; \
  IconFilename: "{app}\{#ExeName}"

[CustomMessages]
korean.DiagShortcut=Open NVR Server 진단
english.DiagShortcut=Open NVR Server Diagnostics
korean.NotServerOs=Open NVR Server 는 Windows Server 2022 이상에서만 설치할 수 있습니다.
english.NotServerOs=Open NVR Server can only be installed on Windows Server 2022 or later.
korean.StopNotice=업그레이드하려고 서비스를 멈춥니다. 끝날 때까지(보통 몇 분) 이 서버의 녹화가 멈춥니다. 이중화 구성이면 대기 노드부터 업그레이드하세요.
english.StopNotice=The service will be stopped for the upgrade. Recording on this server pauses until it finishes (usually a few minutes). In a redundant setup, upgrade the standby node first.
korean.PrecheckFailed=업그레이드 사전 확인에서 멈췄습니다:%n%n%1
english.PrecheckFailed=The upgrade pre-check stopped the upgrade:%n%n%1
korean.StopFailed=서비스를 멈추지 못했습니다(%1).
english.StopFailed=Could not stop the service (%1).
korean.BackupFailed=업그레이드 백업을 만들지 못했습니다(%1).
english.BackupFailed=Could not create the upgrade backup (%1).
korean.RollbackDone=새 판 확인에 실패해 이전 판으로 되돌렸습니다.
english.RollbackDone=The new version failed its checks and the previous version was restored.
korean.RollbackFailed=자동으로 되돌리지 못했습니다 — 백업 %1 에서 복원하세요.
english.RollbackFailed=Automatic rollback failed — restore from the backup at %1.
korean.HealthFailed=서비스가 60초 안에 정상 상태가 되지 않았습니다.
english.HealthFailed=The service did not become healthy within 60 seconds.
korean.StartFailed=서비스를 시작하지 못했습니다(%1).
english.StartFailed=Could not start the service (%1).

; ---- 창 ----
korean.P1Title=설치 유형
english.P1Title=Installation type
korean.P1Sub=이 서버가 맡을 역할을 고르세요.
english.P1Sub=Choose the role of this server.
korean.TypeSingle=단일 서버
english.TypeSingle=Single server
korean.TypeHaFirst=이중화 — 첫 노드
english.TypeHaFirst=Redundancy — first node
korean.TypeHaJoin=이중화 — 합류 노드
english.TypeHaJoin=Redundancy — joining node
korean.TypeWitness=증인(이중화 판정용)
english.TypeWitness=Witness (tie-breaker for redundancy)
korean.TypeScale=확장형 역할 — 3단계 · 평가 구성 밖(지금은 쓸 수 없음)
english.TypeScale=Scale-out role — later release, outside the evaluated configuration (not available)
korean.P2Title=폴더 · 녹화 볼륨
english.P2Title=Folders and recording volumes
korean.P2Sub=데이터 폴더와 녹화를 저장할 볼륨을 정하세요.
english.P2Sub=Choose the data folder and the volumes that store recordings.
korean.VolumesHint=녹화 볼륨 — 한 줄에 하나, "경로;할당"(할당은 GB 또는 %). 예: D:\NVR;500 · E:\NVR;90%
english.VolumesHint=Recording volumes — one per line as "path;allocation" (GB or %). E.g. D:\NVR;500 or E:\NVR;90%
korean.P3Title=네트워크 · 포트
english.P3Title=Network and ports
korean.P3Sub=서버가 받을 포트와 허용할 주소 대역을 정하세요.
english.P3Sub=Choose the ports the server listens on and the allowed address ranges.
korean.CidrHint=대역은 쉼표로 나눕니다(예 192.168.10.0/24, 10.0.0.0/16). 카메라 대역을 비우면 카메라를 수동으로 등록할 수 없습니다.
english.CidrHint=Separate ranges with commas (e.g. 192.168.10.0/24, 10.0.0.0/16). Leaving the camera range empty blocks manual camera registration.
korean.P4Title=TLS 인증서
english.P4Title=TLS certificate
korean.P4Sub=클라이언트가 이 서버를 확인할 인증서를 정하세요.
english.P4Sub=Choose the certificate clients use to verify this server.
korean.TlsSelf=자체 서명 인증서 만들기(ECDSA P-256 · 397일)
english.TlsSelf=Create a self-signed certificate (ECDSA P-256, 397 days)
korean.TlsPfx=PFX 파일 가져오기
english.TlsPfx=Import a PFX file
korean.TlsPem=PEM 가져오기(인증서 체인 + 개인 키)
english.TlsPem=Import PEM (certificate chain + private key)
korean.TlsCsr=사설 CA 용 인증서 요청(CSR) 만들기 — 설치 뒤 가져오기
english.TlsCsr=Create a certificate request (CSR) for a private CA — import after setup
korean.P5Title=첫 관리자
english.P5Title=First administrator
korean.P5Sub=시스템 관리자 계정을 만듭니다. 보안 관리자 · 감사자 계정은 설치 뒤 관리 화면에서 만듭니다.
english.P5Sub=Create the system administrator account. Security officer and auditor accounts are created later from the management screen.
korean.PwRule=9~64자 · 대문자 · 소문자 · 숫자 · 특수문자 각 1개 이상 · ID 포함 · 3번 반복 · 연속 문자(abc · 123 · qwe) 금지
english.PwRule=9-64 characters with an uppercase letter, lowercase letter, digit and symbol; no user ID, no 3 repeats, no sequences (abc, 123, qwe)
korean.PwOk=규칙을 만족합니다.
english.PwOk=Meets the rules.
korean.P6Title=키 보호
english.P6Title=Key protection
korean.P6Sub=녹화 암호 키를 보호할 방법과 복구용 키 백업(에스크로) 위치를 정하세요.
english.P6Sub=Choose how the recording encryption keys are protected and where the recovery key backup (escrow) goes.
korean.TpmLater=TPM — 후속 판에서 지원(지금은 쓸 수 없음)
english.TpmLater=TPM — supported in a later release (not available)
korean.EscrowNote=설치가 끝나면 콘솔 창이 열려 복구 패스프레이즈를 받습니다. 이 마법사는 패스프레이즈를 받지 않습니다. 비워 두면 나중에 해야 하며 자가 진단이 경고합니다.
english.EscrowNote=When setup finishes a console window opens to take the recovery passphrase; this wizard never asks for it. If left empty, do it later — the self-check will warn.
korean.P7Title=이중화
english.P7Title=Redundancy
korean.P7Sub=노드 이름과 상대 노드 · 증인 주소를 정하세요.
english.P7Sub=Set the node name and the addresses of the peer node and the witness.
korean.JoinHint=첫 노드에서 받은 조인 토큰을 붙여 넣고 [시험] 으로 첫 노드에 닿는지 확인하세요.
english.JoinHint=Paste the join token from the first node and click [Test] to check that the first node is reachable.
korean.P8Title=시간
english.P8Title=Time
korean.P8Sub=녹화 시각의 기준이 되는 NTP 서버를 정하세요. 비우면 Windows 시간 서비스 설정을 따릅니다.
english.P8Sub=Choose the NTP servers that recording timestamps rely on. Leave empty to follow the Windows Time service.
korean.P9Title=관리 단말 IP
english.P9Title=Management terminal IPs
korean.P9Sub=관리 작업을 허용할 PC 의 IP 를 하나 이상 넣으세요(대역이 아니라 각 PC 의 IP). 이 PC 의 IP 를 제안합니다.
english.P9Sub=Enter at least one IP of a PC allowed to perform administration (single host IPs, not ranges). This PC's IPs are suggested.
korean.P10Title=서비스 · 로그
english.P10Title=Service and logs
korean.P10Sub=서비스는 전용 가상 계정으로 자동(지연 시작) 실행됩니다.
english.P10Sub=The service runs automatically (delayed start) under a dedicated virtual account.
korean.SvcAccount=서비스 계정: NT SERVICE\nvr-server
english.SvcAccount=Service account: NT SERVICE\nvr-server
korean.SvcStart=시작 유형: 자동(지연 시작)
english.SvcStart=Startup type: Automatic (delayed start)
korean.P12Title=자가 진단
english.P12Title=Self-check
korean.P12Sub=설치 뒤 확인 결과입니다. 실패한 항목이 있으면 고친 뒤 시작 메뉴의 진단으로 다시 확인하세요.
english.P12Sub=Results of the post-install checks. If anything failed, fix it and re-run Diagnostics from the Start menu.
korean.JoinTokenOut=이중화 조인 토큰(1시간 · 한 번만 쓸 수 있음):
english.JoinTokenOut=Redundancy join token (valid 1 hour, single use):
korean.PurgeWarnServer=녹화 · 설정을 지우고 암호 키를 파기합니다 — 이 노드의 녹화는 다시 복호화할 수 없습니다(노드 밖에 둔 에스크로 · 키 백업으로만 복원). 감사 기록은 지우지 않고 ProgramData\OpenNVR\Server-audit 폴더에 남깁니다.%n%n계속하려면 노드 이름 "%1" 을 그대로 입력하세요.
english.PurgeWarnServer=This deletes recordings and settings and DESTROYS the encryption keys — recordings of this node can never be decrypted again (only an escrow or key backup kept off this node can restore them). Audit records are not deleted; they are kept in the ProgramData\OpenNVR\Server-audit folder.%n%nType the node name "%1" to continue.
korean.PurgeAuditKeepFailed=감사 기록을 옮겨 두지 못해 데이터는 지우지 않았습니다(설치 로그 참고). 프로그램만 제거했습니다.
english.PurgeAuditKeepFailed=The audit records could not be kept aside, so the data was not deleted (see the setup log). Only the program was removed.

; ---- 항목 이름(검사 사유 · 요약에 쓴다) ----
korean.F_InstallType=설치 유형
english.F_InstallType=Installation type
korean.F_Profile=인증 평가 구성으로 설치(무결성 certified · 업데이트 끔)
english.F_Profile=Install as the certified configuration (integrity certified, updates off)
korean.F_DataDir=데이터 폴더
english.F_DataDir=Data folder
korean.F_Volumes=녹화 볼륨
english.F_Volumes=Recording volumes
korean.F_RetentionDays=보존 기본 일수
english.F_RetentionDays=Default retention (days)
korean.F_ApiPort=REST 포트
english.F_ApiPort=REST port
korean.F_MediaPort=Media 포트
english.F_MediaPort=Media port
korean.F_PeerPort=노드 간 포트
english.F_PeerPort=Inter-node port
korean.F_Firewall=방화벽 규칙 만들기
english.F_Firewall=Create firewall rules
korean.F_ClientCidrs=클라이언트 · 관리 단말 허용 대역
english.F_ClientCidrs=Allowed client ranges
korean.F_CameraCidrs=카메라 대역
english.F_CameraCidrs=Camera ranges
korean.F_TlsMode=인증서
english.F_TlsMode=Certificate
korean.F_TlsPfx=PFX 파일
english.F_TlsPfx=PFX file
korean.F_PfxPassword=PFX 비밀번호
english.F_PfxPassword=PFX password
korean.F_TlsCert=인증서 체인(PEM)
english.F_TlsCert=Certificate chain (PEM)
korean.F_TlsKey=개인 키(PEM)
english.F_TlsKey=Private key (PEM)
korean.F_TlsSan=인증서 주소(SAN)
english.F_TlsSan=Certificate names (SAN)
korean.F_AdminUser=관리자 ID
english.F_AdminUser=Administrator ID
korean.F_AdminPassword=비밀번호
english.F_AdminPassword=Password
korean.F_AdminPasswordConfirm=비밀번호 확인
english.F_AdminPasswordConfirm=Confirm password
korean.F_AdminMustChange=첫 로그인 때 비밀번호 변경
english.F_AdminMustChange=Change password at first sign-in
korean.F_KeyProvider=키 보호 방법
english.F_KeyProvider=Key protection
korean.F_EscrowDir=에스크로 내보낼 위치
english.F_EscrowDir=Escrow export location
korean.F_NodeName=노드 이름
english.F_NodeName=Node name
korean.F_Priority=우선순위
english.F_Priority=Priority
korean.F_Peers=상대 노드 주소
english.F_Peers=Peer node address
korean.F_Witness=증인 주소
english.F_Witness=Witness address
korean.F_AutoFailback=복구되면 자동으로 되돌리기(auto_failback)
english.F_AutoFailback=Fail back automatically on recovery (auto_failback)
korean.F_JoinToken=조인 토큰
english.F_JoinToken=Join token
korean.F_JoinTokenFile=조인 토큰 파일
english.F_JoinTokenFile=Join token file
korean.F_AdminPasswordFile=관리자 비밀번호 파일
english.F_AdminPasswordFile=Administrator password file
korean.F_PfxPasswordFile=PFX 비밀번호 파일
english.F_PfxPasswordFile=PFX password file
korean.F_NtpServers=NTP 서버
english.F_NtpServers=NTP servers
korean.F_MgmtIps=관리 단말 IP
english.F_MgmtIps=Management terminal IPs
korean.F_LogLevel=로그 수준
english.F_LogLevel=Log level

[Code]
const
  SERVICE_QUERY_STATUS = $4;
  SERVICE_START = $10;
  SERVICE_STOP = $20;
  SC_MANAGER_CONNECT = $1;
  SERVICE_CONTROL_STOP = 1;
  SERVICE_STOPPED = 1;
  SERVICE_RUNNING = 4;
  // 서버 창에 묶인 키(이전 값 · 응답 파일에서 읽는 것) — 녹화 볼륨은 Volume1.. 로 따로
  ServerKeys = 'InstallType,Profile,DataDir,RetentionDays,ApiPort,MediaPort,PeerPort,Firewall,ClientCidrs,CameraCidrs,' +
               'TlsMode,TlsPfx,TlsCert,TlsKey,TlsSan,AdminUser,AdminMustChange,KeyProvider,EscrowDir,' +
               'NodeName,Priority,Peers,Witness,AutoFailback,NtpServers,MgmtIps,LogLevel';
  MaxVolumes = 32;

type
  TServiceStatus = record
    dwServiceType, dwCurrentState, dwControlsAccepted, dwWin32ExitCode,
    dwServiceSpecificExitCode, dwCheckPoint, dwWaitHint: DWORD;
  end;
  TSystemTime = record
    wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds: Word;
  end;

function OpenSCManager(lpMachineName, lpDatabaseName: String; dwDesiredAccess: DWORD): THandle;
  external 'OpenSCManagerW@advapi32.dll stdcall';
function OpenService(hSCManager: THandle; lpServiceName: String; dwDesiredAccess: DWORD): THandle;
  external 'OpenServiceW@advapi32.dll stdcall';
function CloseServiceHandle(hSCObject: THandle): Boolean;
  external 'CloseServiceHandle@advapi32.dll stdcall';
function ControlService(hService: THandle; dwControl: DWORD; var lpServiceStatus: TServiceStatus): Boolean;
  external 'ControlService@advapi32.dll stdcall';
function QueryServiceStatus(hService: THandle; var lpServiceStatus: TServiceStatus): Boolean;
  external 'QueryServiceStatus@advapi32.dll stdcall';
function StartService(hService: THandle; dwNumServiceArgs: DWORD; lpServiceArgVectors: Longword): Boolean;
  external 'StartServiceW@advapi32.dll stdcall';
procedure GetSystemTime(var lpSystemTime: TSystemTime);
  external 'GetSystemTime@kernel32.dll stdcall';

var
  Pages: array[1..12] of TWizardPage;
  TypeRadios: array[0..4] of TNewRadioButton;
  ProfileCheck: TNewCheckBox;
  VolumesMemo: TNewMemo;
  VolumesLabel, RetentionLabel, PeerPortLabel, PwHint: TNewStaticText;
  RetentionEdit, PeerPortEdit, DataDirEdit, PfxEdit, CertEdit, KeyEdit, SanEdit, EscrowEdit: TNewEdit;
  NodeEdit, PriorityEdit, PeersEdit, WitnessEdit, TokenEdit, NtpEdit, MgmtEdit: TNewEdit;
  TlsCombo: TNewComboBox;
  AdminPwEdit, AdminPw2Edit, PfxPwEdit: TPasswordEdit;
  FailbackCheck: TNewCheckBox;
  SummaryMemo, DoctorMemo: TNewMemo;
  FixCombo: TNewComboBox;
  FixButton: TNewButton;
  FixPages: TStringList;
  // 비밀은 메모리에만 두고, 실행 파일에 넘길 때만 임시 폴더 파일로 쓴 뒤 바로 지운다
  AdminPw, PfxPw, JoinToken: String;
  BackupDir, DoctorText, JoinTokenText: String;
  PurgeData: Boolean;

{ ---------- 비밀 파일 ---------- }

procedure WipeFile(const F: String);
begin
  if FileExists(F) then begin
    SaveStringToFile(F, StringOfChar(#0, 128), False);
    DeleteFile(F);
  end;
end;

// 사용자가 준 비밀 파일(AdminPasswordFile= 등)을 읽어 메모리로 옮기고 지운다.
function TakeSecretFile(const K: String): String;
var
  F: String;
begin
  Result := '';
  F := Answer(K, '');
  if (F = '') or not FileExists(F) then Exit;
  if LoadUtf8(F, Result) then begin
    Result := Trim(Result);
    WipeFile(F);
    Note('secret file taken and wiped: ' + K);
  end;
end;

procedure PutSecret(const K, Value: String);
var
  F: String;
begin
  F := ExpandConstant('{tmp}\') + K + '.secret';
  if Value = '' then
    SetV(K, '')
  else begin
    SaveUtf8(F, Value);
    SetV(K, F);
  end;
end;

procedure WriteSecrets;
begin
  PutSecret('AdminPasswordFile', AdminPw);
  PutSecret('PfxPasswordFile', PfxPw);
  PutSecret('JoinTokenFile', JoinToken);
end;

// 실행 파일이 읽자마자 지우지만, 옵션을 모르는 판이면 남으므로 설치 관리자가 다시 지운다.
procedure WipeSecrets;
begin
  WipeFile(ExpandConstant('{tmp}\AdminPasswordFile.secret'));
  WipeFile(ExpandConstant('{tmp}\PfxPasswordFile.secret'));
  WipeFile(ExpandConstant('{tmp}\JoinTokenFile.secret'));
end;

{ ---------- 값 ---------- }

function IsHa: Boolean;
begin
  Result := InList(GetV('InstallType'), 'ha-first,ha-join,witness');
end;

function DefaultDataDir: String;
begin
  Result := ExpandConstant('{commonappdata}\OpenNVR\Server');
end;

procedure VolumesFromAnswers;
var
  i: Integer;
  V: String;
begin
  for i := 1 to MaxVolumes do begin
    V := '';
    if HasPrev('Volume' + IntToStr(i)) then V := PrevV('Volume' + IntToStr(i));
    V := Answer('Volume' + IntToStr(i), V);
    SetV('Volume' + IntToStr(i), V);
  end;
end;

function VolumesText: String;
var
  i: Integer;
begin
  Result := '';
  for i := 1 to MaxVolumes do
    if GetV('Volume' + IntToStr(i)) <> '' then Result := Result + GetV('Volume' + IntToStr(i)) + #13#10;
end;

procedure VolumesFromMemo;
var
  i, n: Integer;
begin
  n := 0;
  for i := 0 to VolumesMemo.Lines.Count - 1 do
    if (Trim(VolumesMemo.Lines[i]) <> '') and (n < MaxVolumes) then begin
      n := n + 1;
      SetV('Volume' + IntToStr(n), Trim(VolumesMemo.Lines[i]));
    end;
  for i := n + 1 to MaxVolumes do SetV('Volume' + IntToStr(i), '');
end;

procedure InitServerValues;
begin
  RejectSecretArgs('AdminPassword,PfxPassword,JoinToken');
  LoadPrevious(ServerKeys + ',Volume1,Volume2,Volume3,Volume4,Volume5,Volume6,Volume7,Volume8');
  InitValue('InstallType', 'single');
  InitValue('Profile', 'standard');
  InitValue('DataDir', DefaultDataDir);
  VolumesFromAnswers;
  InitValue('RetentionDays', '30');
  InitValue('ApiPort', '7443');
  InitValue('MediaPort', '7081');
  InitValue('PeerPort', '7444');
  InitValue('Firewall', '1');
  InitValue('ClientCidrs', '');
  InitValue('CameraCidrs', '');
  InitValue('TlsMode', 'self');
  InitValue('TlsPfx', '');
  InitValue('TlsCert', '');
  InitValue('TlsKey', '');
  InitValue('TlsSan', '');
  InitValue('AdminUser', '');  // 기본값 없음 — 고정 admin 폐지(PRD 설치 마법사 5단계 · 금지 이름)
  InitValue('AdminMustChange', '1');
  InitValue('KeyProvider', 'dpapi-machine');
  InitValue('EscrowDir', '');
  InitValue('NodeName', '');
  InitValue('Priority', '100');
  InitValue('Peers', '');
  InitValue('Witness', '');
  InitValue('AutoFailback', '0');
  InitValue('NtpServers', '');
  InitValue('MgmtIps', '');
  InitValue('LogLevel', 'info');
  AdminPw := TakeSecretFile('AdminPasswordFile');
  PfxPw := TakeSecretFile('PfxPasswordFile');
  JoinToken := TakeSecretFile('JoinTokenFile');
  SetV('InstallDir', WizardDirValue);
  SetV('Upgrade', IntToStr(Ord(ExistingConfig)));
  // 업그레이드에서 바꿀 수 없는 항목은 이전 값으로 되돌린다(응답 파일이 다른 값을 줘도)
  if ExistingConfig then begin
    if HasPrev('InstallType') then SetV('InstallType', PrevV('InstallType'));
    if HasPrev('Profile') then SetV('Profile', PrevV('Profile'));
    if HasPrev('DataDir') then SetV('DataDir', PrevV('DataDir'));
    if HasPrev('KeyProvider') then SetV('KeyProvider', PrevV('KeyProvider'));
  end;
end;

{ ---------- 기본 검사 ---------- }

function InScope(const Scope, K: String): Boolean;
begin
  Result := (Scope = '*') or InList(K, Scope);
end;

procedure ChkVolumes(R: TStringList);
var
  i, j, P, Pct: Integer;
  V, Path, Alloc: String;
  Paths: TStringList;
  Free, Total: Int64;
  NeedGb: Int64;
begin
  Paths := TStringList.Create;
  try
    for i := 1 to MaxVolumes do begin
      V := GetV('Volume' + IntToStr(i));
      if V = '' then Continue;
      P := Pos(';', V);
      Path := Trim(Copy(V, 1, P - 1));
      Alloc := Trim(Copy(V, P + 1, Length(V)));
      Pct := 0;
      if Copy(Alloc, Length(Alloc), 1) = '%' then begin
        Alloc := Copy(Alloc, 1, Length(Alloc) - 1);
        Pct := 1;
      end;
      if (P = 0) or not IsAbsPath(Path) or not IsDigits(Alloc) or (Length(Alloc) > 7) or (StrToInt(Alloc) = 0) or
         ((Pct = 1) and (StrToInt(Alloc) > 100)) then begin
        AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_Volume'), [Fld('Volumes'), V]));
        Continue;
      end;
      if not DirWritable(Path) then
        AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_PathWrite'), [Fld('Volumes'), Path]))
      else if (FileSystemOf(Path) <> '') and (CompareText(FileSystemOf(Path), 'NTFS') <> 0) then
        AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_PathNtfs'), [Fld('Volumes'), Path, FileSystemOf(Path)]));
      if (Pct = 0) and GetSpaceOnDisk64(ExistingAncestor(Path), Free, Total) then begin
        NeedGb := StrToInt(Alloc);
        if Free div (1024 * 1024 * 1024) < NeedGb then
          AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_DiskFree'), [Fld('Volumes'),
            IntToStr(Free div (1024 * 1024 * 1024)), Alloc]));
      end;
      if CompareText(ExtractFileDrive(Path), ExtractFileDrive(ExpandConstant('{sys}'))) = 0 then
        AddRes(R, 'warn', 'Volumes', FmtMessage(CustomMessage('V_SysDrive'), [Fld('Volumes')]));
      if SamePathOrInside(Path, WizardDirValue) then
        AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_PathOverlap'), [Fld('Volumes'), WizardDirValue]));
      for j := 0 to Paths.Count - 1 do
        if SamePathOrInside(Path, Paths[j]) then
          AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_PathOverlap'), [Fld('Volumes'), Paths[j]]));
      Paths.Add(Path);
    end;
    if (Paths.Count = 0) and (GetV('InstallType') <> 'witness') then
      AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_VolumeNeeded'), [Fld('Volumes')]));
    // 업그레이드에서는 볼륨을 더하기만 한다 — 이전 볼륨이 빠지면 오류
    if ExistingConfig then
      for i := 1 to MaxVolumes do
        if HasPrev('Volume' + IntToStr(i)) and (PrevV('Volume' + IntToStr(i)) <> '') then begin
          V := PrevV('Volume' + IntToStr(i));
          if Pos(Lowercase(Copy(V, 1, Pos(';', V + ';') - 1)), Lowercase(VolumesText)) = 0 then
            AddRes(R, 'error', 'Volumes', FmtMessage(CustomMessage('V_Required'), [Fld('Volumes') + ' ' + V]));
        end;
  finally
    Paths.Free;
  end;
end;

// 확인 칸은 화면에만 있다(실행 파일에 넘기지 않는다) — 어느 검사 엔진이든 여기서 본다.
procedure ChkPwConfirm(const Scope: String; R: TStringList);
begin
  if InScope(Scope, 'AdminPasswordConfirm') and not WizardSilent and not ExistingConfig and
     (AdminPw2Edit <> nil) and (AdminPw2Edit.Text <> AdminPw) then
    AddRes(R, 'error', 'AdminPasswordConfirm', FmtMessage(CustomMessage('V_PwMatch'), [Fld('AdminPasswordConfirm')]));
end;

procedure BuiltinServerChecks(const Scope: String; R: TStringList);
begin
  BuiltinBegin;
  if InScope(Scope, 'InstallType') then ChkChoice(R, 'InstallType', 'single,ha-first,ha-join,witness');
  if InScope(Scope, 'Profile') then ChkChoice(R, 'Profile', 'standard,certified');
  if InScope(Scope, 'DataDir') then begin
    ChkDir(R, 'DataDir', True);
    if SamePathOrInside(GetV('DataDir'), WizardDirValue) then
      AddRes(R, 'error', 'DataDir', FmtMessage(CustomMessage('V_PathOverlap'), [Fld('DataDir'), WizardDirValue]));
    // 개발 판 데이터 폴더(OpenNVR-Dev)는 설치판이 쓰지 않는다
    if Pos('opennvr-dev', Lowercase(GetV('DataDir'))) > 0 then
      AddRes(R, 'error', 'DataDir', FmtMessage(CustomMessage('V_PathOverlap'), [Fld('DataDir'), 'OpenNVR-Dev']));
  end;
  if InScope(Scope, 'Volumes') then ChkVolumes(R);
  if InScope(Scope, 'RetentionDays') and (GetV('InstallType') <> 'witness') then ChkInt(R, 'RetentionDays', 1, 3650);
  if InScope(Scope, 'ApiPort') then ChkPort(R, 'ApiPort', 'MediaPort,PeerPort');
  if InScope(Scope, 'MediaPort') then ChkPort(R, 'MediaPort', 'ApiPort,PeerPort');
  if InScope(Scope, 'PeerPort') and IsHa then ChkPort(R, 'PeerPort', 'ApiPort,MediaPort');
  if InScope(Scope, 'Firewall') then ChkChoice(R, 'Firewall', '0,1');
  if InScope(Scope, 'ClientCidrs') then ChkCidrList(R, 'ClientCidrs');
  if InScope(Scope, 'CameraCidrs') then ChkCidrList(R, 'CameraCidrs');
  if InScope(Scope, 'TlsMode') and not ExistingConfig then begin
    ChkChoice(R, 'TlsMode', 'self,pfx,pem,csr');
    if GetV('TlsMode') = 'pfx' then begin
      ChkFile(R, 'TlsPfx');
      if PfxPw = '' then AddRes(R, 'error', 'PfxPassword', FmtMessage(CustomMessage('V_Required'), [Fld('PfxPassword')]));
    end;
    if GetV('TlsMode') = 'pem' then begin
      ChkFile(R, 'TlsCert');
      ChkFile(R, 'TlsKey');
    end;
    if InList(GetV('TlsMode'), 'pfx,pem') then
      AddRes(R, 'warn', 'TlsMode', FmtMessage(CustomMessage('V_CertBuiltin'), [Fld('TlsMode')]));
    ChkAddrList(R, 'TlsSan');
  end;
  if InScope(Scope, 'AdminUser') and not ExistingConfig then begin
    if not IsUserId(GetV('AdminUser')) then
      AddRes(R, 'error', 'AdminUser', FmtMessage(CustomMessage('V_UserId'), [Fld('AdminUser')]));
    // 조용한 설치에서 비밀번호 파일이 없으면 실행 파일이 일회용 부트스트랩 비밀번호를 만든다
    if (AdminPw <> '') or not WizardSilent then
      ChkPassword(R, 'AdminPassword', AdminPw, GetV('AdminUser'));
    ChkChoice(R, 'AdminMustChange', '0,1');
  end;
  ChkPwConfirm(Scope, R);
  if InScope(Scope, 'KeyProvider') then ChkChoice(R, 'KeyProvider', 'dpapi-machine');
  if InScope(Scope, 'EscrowDir') and (GetV('EscrowDir') <> '') then begin
    ChkDir(R, 'EscrowDir', False);
    if CompareText(ExtractFileDrive(GetV('EscrowDir')), ExtractFileDrive(GetV('DataDir'))) = 0 then
      AddRes(R, 'warn', 'EscrowDir', FmtMessage(CustomMessage('V_SameDrive'), [Fld('EscrowDir')]));
  end;
  if IsHa then begin
    if InScope(Scope, 'NodeName') and (GetV('InstallType') <> 'witness') then begin
      ChkRequired(R, 'NodeName');
      if (GetV('NodeName') <> '') and not IsHostName(GetV('NodeName')) then
        AddRes(R, 'error', 'NodeName', FmtMessage(CustomMessage('V_UserId'), [Fld('NodeName')]));
    end;
    if InScope(Scope, 'Priority') and (GetV('InstallType') = 'ha-first') then ChkInt(R, 'Priority', 1, 255);
    if InScope(Scope, 'Peers') then begin
      if GetV('InstallType') <> 'ha-first' then ChkRequired(R, 'Peers');
      ChkAddrList(R, 'Peers');
    end;
    if InScope(Scope, 'Witness') then ChkAddrList(R, 'Witness');
    if InScope(Scope, 'AutoFailback') then ChkChoice(R, 'AutoFailback', '0,1');
    if InScope(Scope, 'JoinTokenFile') and InList(GetV('InstallType'), 'ha-join,witness') and (JoinToken = '') then
      AddRes(R, 'error', 'JoinToken', FmtMessage(CustomMessage('V_Required'), [Fld('JoinToken')]));
  end;
  if InScope(Scope, 'NtpServers') then ChkAddrList(R, 'NtpServers');
  if InScope(Scope, 'MgmtIps') then begin
    ChkRequired(R, 'MgmtIps');
    ChkIpList(R, 'MgmtIps');
  end;
  if InScope(Scope, 'LogLevel') then begin
    ChkChoice(R, 'LogLevel', 'error,warn,info,debug');
    if GetV('LogLevel') = 'debug' then AddRes(R, 'warn', 'LogLevel', FmtMessage(CustomMessage('V_DebugLog'), [Fld('LogLevel')]));
  end;
end;

// 검사 하나의 입구: 실행 파일(--validate-setup)이 있으면 그것, 없으면 기본 검사. Scope 는 쉼표 키 목록 또는 '*'.
procedure ValidateScope(const Scope: String; R: TStringList);
begin
  WriteSecrets;
  try
    if not ExeValidate(Scope, R) then BuiltinServerChecks(Scope, R)
    else begin
      // 실행 파일은 마법사인지 모른다 — 비밀번호 파일이 없으면 조용한 설치로 보고(부트스트랩 비밀번호) 규칙을 보지 않으므로,
      // 마법사에서 비운 칸은 여기서 막는다.
      ChkPwConfirm(Scope, R);
      if InScope(Scope, 'AdminUser') and not WizardSilent and not ExistingConfig and (AdminPw = '') then
        AddRes(R, 'error', 'AdminPassword', FmtMessage(CustomMessage('V_Required'), [Fld('AdminPassword')]));
    end;
  finally
    WipeSecrets;
  end;
end;

{ ---------- 창 ---------- }

function TypeValues: String;
begin
  Result := 'single,ha-first,ha-join,witness';
end;

procedure ServerValuesFromPage(PageID: Integer);
var
  i: Integer;
begin
  ValuesFromControls(PageID);
  if (PageID < 0) or (PageID = Pages[1].ID) then begin
    for i := 0 to 3 do
      if TypeRadios[i].Checked then SetV('InstallType', ComboValue(TypeValues, i));
    if ProfileCheck.Checked then SetV('Profile', 'certified') else SetV('Profile', 'standard');
  end;
  if (PageID < 0) or (PageID = Pages[2].ID) then VolumesFromMemo;
  if (PageID < 0) or (PageID = Pages[4].ID) then PfxPw := PfxPwEdit.Text;
  if (PageID < 0) or (PageID = Pages[5].ID) then AdminPw := AdminPwEdit.Text;
  if (PageID < 0) or (PageID = Pages[7].ID) then JoinToken := Trim(TokenEdit.Text);
end;

procedure UpdateVisibility;
var
  Witness, Ha, First: Boolean;
  Mode: String;
begin
  Witness := TypeRadios[3].Checked;
  Ha := not TypeRadios[0].Checked;
  First := TypeRadios[1].Checked;
  VolumesLabel.Visible := not Witness;
  VolumesMemo.Visible := not Witness;
  RetentionLabel.Visible := not Witness;
  RetentionEdit.Visible := not Witness;
  PeerPortLabel.Visible := Ha;
  PeerPortEdit.Visible := Ha;
  PriorityEdit.Enabled := First and not ExistingConfig;
  WitnessEdit.Enabled := First and not ExistingConfig;
  FailbackCheck.Enabled := First and not ExistingConfig;
  TokenEdit.Enabled := not First and not ExistingConfig;
  Mode := ComboValue('self,pfx,pem,csr', TlsCombo.ItemIndex);
  PfxEdit.Enabled := Mode = 'pfx';
  PfxPwEdit.Enabled := Mode = 'pfx';
  CertEdit.Enabled := Mode = 'pem';
  KeyEdit.Enabled := Mode = 'pem';
end;

procedure OnTypeClick(Sender: TObject);
begin
  UpdateVisibility;
end;

procedure OnPasswordChange(Sender: TObject);
var
  R, Cols: TStringList;
begin
  AdminPw := AdminPwEdit.Text;
  SetV('AdminUser', Trim(GetV('AdminUser')));
  R := TStringList.Create;
  Cols := TStringList.Create;
  try
    ValidateScope('AdminUser', R);
    PwHint.Caption := CustomMessage('PwOk');
    if R.Count > 0 then begin
      SplitTo(R[0], #9, Cols);
      if Cols.Count >= 3 then PwHint.Caption := Cols[2];
    end;
  finally
    R.Free;
    Cols.Free;
  end;
end;

procedure BrowseDirInto(Edit: TNewEdit);
var
  D: String;
begin
  D := Edit.Text;
  if BrowseForFolder(SetupMessage(msgBrowseDialogLabel), D, True) then Edit.Text := D;
end;

procedure BrowseFileInto(Edit: TNewEdit);
var
  F: String;
begin
  F := Edit.Text;
  if GetOpenFileName('', F, '', 'All files|*.*', '') then Edit.Text := F;
end;

procedure OnBrowseData(Sender: TObject); begin BrowseDirInto(DataDirEdit); end;
procedure OnBrowseEscrow(Sender: TObject); begin BrowseDirInto(EscrowEdit); end;
procedure OnBrowsePfx(Sender: TObject); begin BrowseFileInto(PfxEdit); end;
procedure OnBrowseCert(Sender: TObject); begin BrowseFileInto(CertEdit); end;
procedure OnBrowseKey(Sender: TObject); begin BrowseFileInto(KeyEdit); end;

// 도달만 본다 — 인증서를 믿을지는 판단하지 않으므로 인증서 오류를 무시하고 HTTP 응답이 오는지만 확인한다.
function HttpReach(const Url: String; var Detail: String): Integer;
var
  Req: Variant;
begin
  Result := -1;
  try
    Req := CreateOleObject('WinHttp.WinHttpRequest.5.1');
    Req.SetTimeouts(3000, 3000, 3000, 5000);
    Req.Open('GET', Url, False);
    Req.Option(4) := $3300;
    Req.Send('');
    Result := Req.Status;
    Detail := IntToStr(Result);
  except
    Detail := GetExceptionMessage;
  end;
end;

// [시험] — 실행 파일의 --probe-peer(첫 노드 인증서 · 토큰 확인), 모르면 도달만.
procedure OnProbePeer(Sender: TObject);
var
  OutF, Txt, Body, Res, Reason, Addr, Detail: String;
  Code, Status: Integer;
  L: TStringList;
begin
  ServerValuesFromPage(Pages[7].ID);
  L := TStringList.Create;
  try
    SplitTo(GetV('Peers'), ',', L);
    if L.Count = 0 then Exit;
    Addr := L[0];
  finally
    L.Free;
  end;
  OutF := ExpandConstant('{tmp}\probe-peer.json');
  DeleteFile(OutF);
  WriteSecrets;
  try
    RunTool(ToolExe, '--probe-peer "' + Addr + '" --join-token-file "' + GetV('JoinTokenFile') + '" --out "' + OutF + '"', Code, Txt);
  finally
    WipeSecrets;
  end;
  if LoadUtf8(OutF, Body) then begin
    DeleteFile(OutF);
    JsonGet(Body, 'result', Res);
    if not JsonGet(Body, 'reason', Reason) then Reason := Res;
    if Res = 'ok' then MsgBox(FmtMessage(CustomMessage('ProbeOk'), [Reason]), mbInformation, MB_OK)
    else MsgBox(FmtMessage(CustomMessage('ProbeFail'), [Reason]), mbError, MB_OK);
    Exit;
  end;
  Note('probe-peer engine=builtin');
  Status := HttpReach('https://' + Addr + '/', Detail);
  if Status > 0 then MsgBox(FmtMessage(CustomMessage('ProbeReachOnly'), [Addr, Detail]), mbInformation, MB_OK)
  else MsgBox(FmtMessage(CustomMessage('ProbeFail'), [Detail]), mbError, MB_OK);
end;

// NTP [시험] — 실행 파일 검사(도달 · 오프셋), 모르면 w32tm 으로 한 번 재 본다.
procedure OnProbeNtp(Sender: TObject);
var
  R, L, Lines: TStringList;
  i, j, Code: Integer;
  Txt, Line, Off: String;
  Ok: Boolean;
begin
  ServerValuesFromPage(Pages[8].ID);
  R := TStringList.Create;
  L := TStringList.Create;
  Lines := TStringList.Create;
  try
    WriteSecrets;
    try
      Ok := ExeValidate('NtpServers', R);
    finally
      WipeSecrets;
    end;
    // 실행 파일의 --validate-setup 은 주소 형식만 본다 — 형식이 맞으면(또는 그 명령을 모르는 판이면) 도달 · 오프셋은 w32tm 으로 잰다.
    if Ok then Note('ntp format engine=exe');
    if R.Count = 0 then begin
      SplitTo(GetV('NtpServers'), ',', L);
      for i := 0 to L.Count - 1 do begin
        RunTool(ExpandConstant('{sys}\w32tm.exe'), '/stripchart /computer:' + L[i] + ' /samples:1 /dataonly', Code, Txt);
        Lines.Text := Txt;
        Off := '';
        for j := 0 to Lines.Count - 1 do begin
          Line := Trim(Lines[j]);
          // "hh:mm:ss, +00.0123456s" 꼴의 줄에서 쉼표 뒤 오프셋을 읽는다
          if (Pos(', ', Line) > 0) and (Copy(Line, Length(Line), 1) = 's') then
            Off := Trim(Copy(Line, Pos(', ', Line) + 2, Length(Line) - Pos(', ', Line) - 2));
        end;
        if Off = '' then
          AddRes(R, 'error', 'NtpServers', FmtMessage(CustomMessage('V_NtpFail'), [Fld('NtpServers'), L[i]]))
        else if (Copy(Off, 2, 2) <> '00') or (Pos('.', Off) <> 4) then
          AddRes(R, 'warn', 'NtpServers', FmtMessage(CustomMessage('V_NtpOffset'), [Fld('NtpServers'), L[i], Off]))
        else
          Note('ntp ok ' + L[i] + ' ' + Off);
      end;
    end;
    if R.Count = 0 then MsgBox(FmtMessage(CustomMessage('ProbeOk'), [GetV('NtpServers')]), mbInformation, MB_OK)
    else ReportResults(R);
  finally
    R.Free;
    L.Free;
    Lines.Free;
  end;
end;

// ipconfig 의 "IPv4" 줄(언어와 상관없이 이 낱말은 그대로다)에서 주소를 모은다.
function LocalIPv4s: String;
var
  Code, i, P: Integer;
  Txt, A: String;
  L: TStringList;
begin
  Result := '';
  RunTool(ExpandConstant('{sys}\ipconfig.exe'), '', Code, Txt);
  L := TStringList.Create;
  try
    L.Text := Txt;
    for i := 0 to L.Count - 1 do
      if Pos('IPv4', L[i]) > 0 then begin
        A := L[i];
        P := Pos(':', A);
        while P > 0 do begin
          A := Copy(A, P + 1, Length(A));
          P := Pos(':', A);
        end;
        A := Trim(A);
        P := Pos('(', A);
        if P > 0 then A := Trim(Copy(A, 1, P - 1));
        if IsIPv4(A) and (Copy(A, 1, 4) <> '127.') and (Copy(A, 1, 8) <> '169.254.') then begin
          if Result <> '' then Result := Result + ', ';
          Result := Result + A;
        end;
      end;
  finally
    L.Free;
  end;
end;

procedure OnFixClick(Sender: TObject);
begin
  if FixCombo.ItemIndex >= 0 then GoBackTo(StrToInt(FixPages[FixCombo.ItemIndex]));
end;

procedure CreateServerPages;
var
  P: TWizardPage;
  E: TNewEdit;
  After, i: Integer;
  Caps: array[0..4] of String;
begin
  After := wpSelectDir;
  if ExistingConfig then begin
    CreateKeepPage(After);
    After := KeepPage.ID;
  end;

  // 1 설치 유형
  P := CreateCustomPage(After, CustomMessage('P1Title'), CustomMessage('P1Sub'));
  Pages[1] := P;
  LayStart(P);
  Caps[0] := CustomMessage('TypeSingle');
  Caps[1] := CustomMessage('TypeHaFirst');
  Caps[2] := CustomMessage('TypeHaJoin');
  Caps[3] := CustomMessage('TypeWitness');
  Caps[4] := CustomMessage('TypeScale');
  for i := 0 to 4 do begin
    TypeRadios[i] := TNewRadioButton.Create(WizardForm);
    TypeRadios[i].Parent := P.Surface;
    TypeRadios[i].Top := LayTop;
    TypeRadios[i].Width := P.SurfaceWidth;
    TypeRadios[i].Caption := Caps[i];
    TypeRadios[i].OnClick := @OnTypeClick;
    LayTop := LayTop + TypeRadios[i].Height + ScaleY(6);
  end;
  TypeRadios[4].Enabled := False;
  LaySkip(10);
  ProfileCheck := TNewCheckBox.Create(WizardForm);
  ProfileCheck.Parent := P.Surface;
  ProfileCheck.Top := LayTop;
  ProfileCheck.Width := P.SurfaceWidth;
  ProfileCheck.Caption := Fld('Profile');

  // 2 폴더 · 녹화 볼륨
  P := CreateCustomPage(P.ID, CustomMessage('P2Title'), CustomMessage('P2Sub'));
  Pages[2] := P;
  LayStart(P);
  DataDirEdit := RowEdit('DataDir', ScaleX(90));
  BindEdit('DataDir', P, DataDirEdit);
  RowButton(DataDirEdit, CustomMessage('Browse'), 84, @OnBrowseData);
  VolumesLabel := LayText(CustomMessage('VolumesHint'));
  VolumesMemo := TNewMemo.Create(WizardForm);
  VolumesMemo.Parent := P.Surface;
  VolumesMemo.Top := LayTop;
  VolumesMemo.Width := P.SurfaceWidth;
  VolumesMemo.Height := ScaleY(70);
  // 긴 경로가 화면에서 줄바꿈되면 한 볼륨이 두 줄로 읽힌다
  VolumesMemo.WordWrap := False;
  VolumesMemo.ScrollBars := ssBoth;
  LayTop := LayTop + VolumesMemo.Height + ScaleY(8);
  RetentionEdit := RowEdit('RetentionDays', P.SurfaceWidth - LabelWidth - ScaleX(80));
  BindEdit('RetentionDays', P, RetentionEdit);
  RetentionLabel := LastLabel;

  // 3 네트워크 · 포트
  P := CreateCustomPage(P.ID, CustomMessage('P3Title'), CustomMessage('P3Sub'));
  Pages[3] := P;
  LayStart(P);
  BindEdit('ApiPort', P, RowEdit('ApiPort', P.SurfaceWidth - LabelWidth - ScaleX(80)));
  BindEdit('MediaPort', P, RowEdit('MediaPort', P.SurfaceWidth - LabelWidth - ScaleX(80)));
  PeerPortEdit := RowEdit('PeerPort', P.SurfaceWidth - LabelWidth - ScaleX(80));
  PeerPortLabel := LastLabel;
  BindEdit('PeerPort', P, PeerPortEdit);
  BindCheck('Firewall', P, RowCheck('Firewall'));
  BindEdit('ClientCidrs', P, RowEdit('ClientCidrs', 0));
  BindEdit('CameraCidrs', P, RowEdit('CameraCidrs', 0));
  LayText(CustomMessage('CidrHint')).Height := ScaleY(44);

  // 4 TLS 인증서
  P := CreateCustomPage(P.ID, CustomMessage('P4Title'), CustomMessage('P4Sub'));
  Pages[4] := P;
  LayStart(P);
  TlsCombo := RowCombo('TlsMode', CustomMessage('TlsSelf') + '|' + CustomMessage('TlsPfx') + '|' +
                                  CustomMessage('TlsPem') + '|' + CustomMessage('TlsCsr'));
  TlsCombo.OnChange := @OnTypeClick;
  BindCombo('TlsMode', P, TlsCombo, 'self,pfx,pem,csr');
  PfxEdit := RowEdit('TlsPfx', ScaleX(90));
  RowButton(PfxEdit, CustomMessage('Browse'), 84, @OnBrowsePfx);
  BindEdit('TlsPfx', P, PfxEdit);
  PfxPwEdit := RowPassword('PfxPassword');
  CertEdit := RowEdit('TlsCert', ScaleX(90));
  RowButton(CertEdit, CustomMessage('Browse'), 84, @OnBrowseCert);
  BindEdit('TlsCert', P, CertEdit);
  KeyEdit := RowEdit('TlsKey', ScaleX(90));
  RowButton(KeyEdit, CustomMessage('Browse'), 84, @OnBrowseKey);
  BindEdit('TlsKey', P, KeyEdit);
  SanEdit := RowEdit('TlsSan', 0);
  BindEdit('TlsSan', P, SanEdit);

  // 5 첫 관리자
  P := CreateCustomPage(P.ID, CustomMessage('P5Title'), CustomMessage('P5Sub'));
  Pages[5] := P;
  LayStart(P);
  E := RowEdit('AdminUser', 0);
  BindEdit('AdminUser', P, E);
  AdminPwEdit := RowPassword('AdminPassword');
  AdminPwEdit.OnChange := @OnPasswordChange;
  AdminPw2Edit := RowPassword('AdminPasswordConfirm');
  PwHint := LayText(CustomMessage('PwRule'));
  BindCheck('AdminMustChange', P, RowCheck('AdminMustChange'));

  // 6 키 보호
  P := CreateCustomPage(P.ID, CustomMessage('P6Title'), CustomMessage('P6Sub'));
  Pages[6] := P;
  LayStart(P);
  BindCombo('KeyProvider', P, RowCombo('KeyProvider', 'DPAPI (machine)'), 'dpapi-machine');
  LayText(CustomMessage('TpmLater')).Enabled := False;
  EscrowEdit := RowEdit('EscrowDir', ScaleX(90));
  RowButton(EscrowEdit, CustomMessage('Browse'), 84, @OnBrowseEscrow);
  BindEdit('EscrowDir', P, EscrowEdit);
  LayText(CustomMessage('EscrowNote')).Height := ScaleY(60);

  // 7 이중화
  P := CreateCustomPage(P.ID, CustomMessage('P7Title'), CustomMessage('P7Sub'));
  Pages[7] := P;
  LayStart(P);
  NodeEdit := RowEdit('NodeName', 0);
  BindEdit('NodeName', P, NodeEdit);
  PriorityEdit := RowEdit('Priority', P.SurfaceWidth - LabelWidth - ScaleX(80));
  BindEdit('Priority', P, PriorityEdit);
  PeersEdit := RowEdit('Peers', 0);
  BindEdit('Peers', P, PeersEdit);
  WitnessEdit := RowEdit('Witness', 0);
  BindEdit('Witness', P, WitnessEdit);
  FailbackCheck := RowCheck('AutoFailback');
  BindCheck('AutoFailback', P, FailbackCheck);
  TokenEdit := RowEdit('JoinToken', ScaleX(90));
  RowButton(TokenEdit, CustomMessage('Test'), 84, @OnProbePeer);
  LayText(CustomMessage('JoinHint'));

  // 8 시간
  P := CreateCustomPage(P.ID, CustomMessage('P8Title'), CustomMessage('P8Sub'));
  Pages[8] := P;
  LayStart(P);
  NtpEdit := RowEdit('NtpServers', ScaleX(90));
  RowButton(NtpEdit, CustomMessage('Test'), 84, @OnProbeNtp);
  BindEdit('NtpServers', P, NtpEdit);

  // 9 관리 단말 IP
  P := CreateCustomPage(P.ID, CustomMessage('P9Title'), CustomMessage('P9Sub'));
  Pages[9] := P;
  LayStart(P);
  MgmtEdit := RowEdit('MgmtIps', 0);
  BindEdit('MgmtIps', P, MgmtEdit);

  // 10 서비스 · 로그
  P := CreateCustomPage(P.ID, CustomMessage('P10Title'), CustomMessage('P10Sub'));
  Pages[10] := P;
  LayStart(P);
  LayText(CustomMessage('SvcAccount')).Height := ScaleY(18);
  LayText(CustomMessage('SvcStart')).Height := ScaleY(18);
  LaySkip(6);
  BindCombo('LogLevel', P, RowCombo('LogLevel', 'error|warn|info|debug'), 'error,warn,info,debug');

  // 11 요약
  P := CreateCustomPage(P.ID, CustomMessage('SummaryTitle'), CustomMessage('SummarySub'));
  Pages[11] := P;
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

  // 12 완료 · 자가 진단(설치 뒤)
  P := CreateCustomPage(wpInfoAfter, CustomMessage('P12Title'), CustomMessage('P12Sub'));
  Pages[12] := P;
  DoctorMemo := TNewMemo.Create(WizardForm);
  DoctorMemo.Parent := P.Surface;
  DoctorMemo.SetBounds(0, 0, P.SurfaceWidth, P.SurfaceHeight);
  DoctorMemo.ReadOnly := True;
  DoctorMemo.ScrollBars := ssBoth;
  DoctorMemo.WordWrap := False;
end;

procedure ControlsFromServerValues;
var
  i: Integer;
begin
  ControlsFromValues;
  for i := 0 to 3 do TypeRadios[i].Checked := GetV('InstallType') = ComboValue(TypeValues, i);
  ProfileCheck.Checked := GetV('Profile') = 'certified';
  VolumesMemo.Text := VolumesText;
  AdminPwEdit.Text := AdminPw;
  AdminPw2Edit.Text := AdminPw;
  PfxPwEdit.Text := PfxPw;
  TokenEdit.Text := JoinToken;
  if (MgmtEdit.Text = '') and not WizardSilent then MgmtEdit.Text := LocalIPv4s;
  // 업그레이드에서 바꿀 수 없는 항목(설치 유형 · 데이터 폴더 · 키 보호 · 이중화 구성)은 읽기 전용
  if ExistingConfig then begin
    for i := 0 to 4 do TypeRadios[i].Enabled := False;
    ProfileCheck.Enabled := False;
    SetKeyEnabled('DataDir', False);
    SetKeyEnabled('KeyProvider', False);
    SetKeyEnabled('EscrowDir', False);
    SetKeyEnabled('NodeName', False);
    SetKeyEnabled('Peers', False);
  end;
  UpdateVisibility;
end;

function PageVisible(PageID: Integer): Boolean;
begin
  Result := True;
  if (KeepPage <> nil) and KeepSettings and (PageID >= Pages[1].ID) and (PageID <= Pages[11].ID) then Result := False
  else if ExistingConfig and ((PageID = Pages[4].ID) or (PageID = Pages[5].ID)) then Result := False
  else if (PageID = Pages[7].ID) and not IsHa then Result := False;
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (Pages[1] <> nil) and not PageVisible(PageID);
end;

procedure RefreshSummary;
var
  Visible: TStringList;
  i: Integer;
  Extra: String;
begin
  ServerValuesFromPage(-1);
  Visible := TStringList.Create;
  try
    FixCombo.Items.Clear;
    FixPages.Clear;
    for i := 1 to 10 do
      if PageVisible(Pages[i].ID) then begin
        Visible.Add(IntToStr(Pages[i].ID));
        FixCombo.Items.Add(Pages[i].Caption);
        FixPages.Add(IntToStr(Pages[i].ID));
      end;
    FixCombo.ItemIndex := 0;
    Extra := Fld('InstallType') + ': ' + GetV('InstallType') + #13#10 +
             Fld('Profile') + ': ' + YesNo(GetV('Profile') = 'certified') + #13#10;
    if PageVisible(Pages[2].ID) then
      Extra := Extra + Fld('Volumes') + ': ' + VolumesText;
    if PageVisible(Pages[5].ID) then begin
      if AdminPw <> '' then Extra := Extra + Fld('AdminPassword') + ': ' + CustomMessage('SecretSet') + #13#10
      else Extra := Extra + Fld('AdminPassword') + ': ' + CustomMessage('SecretUnset') + #13#10;
    end;
    SummaryMemo.Text := Extra + SummaryText(Visible);
  finally
    Visible.Free;
  end;
end;

<event('CurPageChanged')>
procedure ServerPageChanged(CurPageID: Integer);
begin
  if (Pages[11] <> nil) and (CurPageID = Pages[11].ID) then RefreshSummary;
  if (Pages[12] <> nil) and (CurPageID = Pages[12].ID) then DoctorMemo.Text := DoctorText + JoinTokenText;
end;

function ScopeOfPage(PageID: Integer): String;
begin
  Result := KeysOfPage(PageID);
  if PageID = Pages[1].ID then Result := 'InstallType,Profile';
  if PageID = Pages[2].ID then Result := Result + 'Volumes';
  if PageID = Pages[5].ID then Result := Result + 'AdminPasswordConfirm';
  if PageID = Pages[7].ID then Result := Result + 'JoinTokenFile';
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
  // 조용한 설치는 창마다가 아니라 PrepareToInstall 에서 한 번에 검사한다
  if WizardSilent or (Pages[1] = nil) then Exit;
  for i := 1 to 10 do
    if CurPageID = Pages[i].ID then begin
      ServerValuesFromPage(CurPageID);
      if i = 1 then UpdateVisibility;
      R := TStringList.Create;
      try
        ValidateScope(ScopeOfPage(CurPageID), R);
        Result := ReportResults(R);
      finally
        R.Free;
      end;
    end;
  // 11 요약: 모든 창 검사 다시
  if CurPageID = Pages[11].ID then begin
    R := TStringList.Create;
    try
      ValidateScope('*', R);
      Result := ReportResults(R);
    finally
      R.Free;
    end;
  end;
end;

{ ---------- 서비스 ---------- }

function ServiceState: DWORD;
var
  M, S: THandle;
  St: TServiceStatus;
begin
  Result := 0;
  M := OpenSCManager('', 'ServicesActive', SC_MANAGER_CONNECT);
  if M = 0 then Exit;
  S := OpenService(M, '{#ServiceName}', SERVICE_QUERY_STATUS);
  if S <> 0 then begin
    if QueryServiceStatus(S, St) then Result := St.dwCurrentState;
    CloseServiceHandle(S);
  end;
  CloseServiceHandle(M);
end;

// 서비스를 멈추고 최대 60초 기다린다. 서비스가 없으면 성공.
function StopServerService(var Why: String): Boolean;
var
  M, S: THandle;
  St: TServiceStatus;
  n: Integer;
begin
  Result := True;
  M := OpenSCManager('', 'ServicesActive', SC_MANAGER_CONNECT);
  if M = 0 then begin
    Why := SysErrorMessage(DLLGetLastError);
    Result := False;
    Exit;
  end;
  S := OpenService(M, '{#ServiceName}', SERVICE_STOP or SERVICE_QUERY_STATUS);
  if S <> 0 then begin
    if QueryServiceStatus(S, St) and (St.dwCurrentState <> DWORD(SERVICE_STOPPED)) then begin
      ControlService(S, SERVICE_CONTROL_STOP, St);
      n := 0;
      while QueryServiceStatus(S, St) and (St.dwCurrentState <> DWORD(SERVICE_STOPPED)) and (n < 120) do begin
        Sleep(500);
        n := n + 1;
      end;
      Result := St.dwCurrentState = DWORD(SERVICE_STOPPED);
      if not Result then Why := 'timeout';
    end;
    CloseServiceHandle(S);
  end;
  CloseServiceHandle(M);
  Note(Format('service stop ok=%d', [Ord(Result)]));
end;

function StartServerService(var Why: String): Boolean;
var
  M, S: THandle;
begin
  Result := False;
  M := OpenSCManager('', 'ServicesActive', SC_MANAGER_CONNECT);
  if M = 0 then begin
    Why := SysErrorMessage(DLLGetLastError);
    Exit;
  end;
  S := OpenService(M, '{#ServiceName}', SERVICE_START);
  if S = 0 then
    Why := SysErrorMessage(DLLGetLastError)
  else begin
    Result := StartService(S, 0, 0);
    if not Result then Why := SysErrorMessage(DLLGetLastError);
    CloseServiceHandle(S);
  end;
  CloseServiceHandle(M);
  Note(Format('service start ok=%d', [Ord(Result)]));
end;

function WaitHealthy: Boolean;
var
  n: Integer;
  Detail: String;
begin
  Result := False;
  for n := 1 to 30 do begin
    // 로그인 없이 답하는 경로 — /api/v1/system/health 는 로그인이 필요하다(R12). version 은 로그인 전에 제품명 · 판만 낸다.
    if HttpReach('https://127.0.0.1:' + GetV('ApiPort') + '/api/v1/system/version', Detail) = 200 then begin
      Result := True;
      Exit;
    end;
    Sleep(2000);
  end;
end;

{ ---------- 업그레이드: 사전 확인 · 정지 · 백업 · 되돌림 ---------- }

function UtcStamp: String;
var
  T: TSystemTime;
begin
  GetSystemTime(T);
  Result := Format('%.4d%.2d%.2dT%.2d%.2d%.2dZ', [T.wYear, T.wMonth, T.wDay, T.wHour, T.wMinute, T.wSecond]);
end;

// robocopy 는 ACL 을 그대로 복사한다(/COPY:DATS) — 키 파일의 접근 권한이 백업에서 넓어지지 않게.
function CopyTree(const Src, Dst, Filter: String): Boolean;
var
  Code: Integer;
  Txt: String;
begin
  RunTool(ExpandConstant('{sys}\robocopy.exe'),
    '"' + Src + '" "' + Dst + '" ' + Filter + ' /COPY:DATS /DCOPY:DAT /R:0 /W:0 /NP /NJH /NJS', Code, Txt);
  Result := (Code >= 0) and (Code < 8);
end;

// 최근 2벌만 남긴다(이름 끝의 UTC 시각으로 정렬).
procedure PruneBackups(const Root: String);
var
  F: TFindRec;
  L: TStringList;
  i: Integer;
begin
  L := TStringList.Create;
  try
    if FindFirst(AddBackslash(Root) + '*', F) then
      try
        repeat
          if (F.Name <> '.') and (F.Name <> '..') and ((F.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0) then
            L.Add(Copy(F.Name, Length(F.Name) - 15, 16) + #9 + F.Name);
        until not FindNext(F);
      finally
        FindClose(F);
      end;
    L.Sort;
    for i := 0 to L.Count - 3 do begin
      Note('prune backup ' + Copy(L[i], 18, Length(L[i])));
      DelTree(AddBackslash(Root) + Copy(L[i], 18, Length(L[i])), True, True, True);
    end;
  finally
    L.Free;
  end;
end;

// 서비스가 멈춘 뒤라 DB 파일을 그대로 복사해도 일관된다(실행 중 DB 의 온라인 백업이 필요 없다).
function BackupForUpgrade(var Why: String): Boolean;
var
  Data: String;
begin
  Data := RemoveBackslash(GetV('DataDir'));
  BackupDir := Data + '\upgrade\' + InstalledVersion + '-' + UtcStamp;
  Result := CopyTree(RemoveBackslash(InstalledDir), BackupDir + '\program', '/E') and
            CopyTree(Data, BackupDir + '\config', 'nvr-server.json') and
            CopyTree(Data, BackupDir + '\db', '*.db *.db-wal *.db-shm /XF recindex.db recindex.db-wal recindex.db-shm');
  if Result and DirExists(Data + '\keys') then
    Result := CopyTree(Data + '\keys', BackupDir + '\keys', '/E');
  if Result then PruneBackups(Data + '\upgrade') else Why := BackupDir;
  Note(Format('upgrade backup ok=%d dir=%s', [Ord(Result), BackupDir]));
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  R: TStringList;
  Code: Integer;
  Txt, Why: String;
begin
#ifdef SelfTest
  // 자체 시험 빌드는 여기서 멈춘다 — 아무것도 설치하지 않는다
  Result := 'selftest finished';
  Exit;
#endif
  Result := AppDirProblem;
  if Result <> '' then Exit;
  if not KeepSettings then begin
    if Pages[1] <> nil then ServerValuesFromPage(-1);
    R := TStringList.Create;
    try
      ValidateScope('*', R);
      if not ReportResults(R) then begin
        Result := CustomMessage('SilentInvalid');
        Exit;
      end;
    finally
      R.Free;
    end;
  end;
  if not IsUpgrade then Exit;
  // 이중화 Active 노드 · 판 차이 초과는 실행 파일이 판정한다
  RunTool(ToolExe, '--upgrade-precheck', Code, Txt);
  if Code = ExitUsage then
    Note('upgrade-precheck unsupported by this build (exit 2) — continuing without the redundancy check')
  else if Code <> 0 then begin
    Result := FmtMessage(CustomMessage('PrecheckFailed'), [Txt]);
    Exit;
  end;
  if SuppressibleMsgBox(CustomMessage('StopNotice'), mbInformation, MB_OKCANCEL, IDOK) <> IDOK then begin
    Result := CustomMessage('StopNotice');
    Exit;
  end;
  if not StopServerService(Why) then begin
    Result := FmtMessage(CustomMessage('StopFailed'), [Why]);
    Exit;
  end;
  if not BackupForUpgrade(Why) then
    Result := FmtMessage(CustomMessage('BackupFailed'), [Why]);
end;

// 되돌림은 백업해 둔 옛 판 실행 파일이 한다(새 판 코드에 기대지 않는다).
procedure RollbackUpgrade;
var
  Txt: String;
begin
  if RunStep(BackupDir + '\program\{#ExeName}', '--restore-upgrade "' + BackupDir + '"', 'nvr-server --restore-upgrade', Txt) then
    PostFail(CustomMessage('RollbackDone'))
  else
    PostFail(FmtMessage(CustomMessage('RollbackFailed'), [BackupDir]));
end;

// 재설치: 제거 뒤 남은 설정 위에 다시 설치(업그레이드 아님)하거나 같은 판을 다시 설치(/ALLOWDOWNGRADE=1)한다.
function IsReinstall: Boolean;
begin
  Result := (ExistingConfig and not IsUpgrade) or (IsUpgrade and (CompareVer('{#AppVersion}', InstalledVersion) = 0));
end;

// 설치 뒤: 무결성 → 설정 적용 → 스키마 이전 → 서비스 등록 → 시작 → 상태 확인 → 자가 진단. 하나라도 실패하면 멈추고
// 업그레이드면 되돌린다. 재설치는 서비스 등록 뒤(서비스 시작 전) 감사 system.reinstall 을 남긴다 — 남기지 못해도 계속하고
// 설치 로그에 남긴다.
procedure PostInstall;
var
  Exe, Txt, AnswersF, Why: String;
  Ok: Boolean;
  EscrowCode, AuditCode: Integer;
begin
  Exe := ExpandConstant('{app}\{#ExeName}');
  Ok := RunStep(Exe, '--verify-install', 'nvr-server --verify-install', Txt);
  if Ok and not KeepSettings then begin
    AnswersF := ExpandConstant('{tmp}\setup-answers.json');
    SetV('Scope', '*');
    WriteSecrets;
    try
      SaveUtf8(AnswersF, ValuesJson);
      Ok := RunStep(Exe, '--setup --answers "' + AnswersF + '"', 'nvr-server --setup', Txt);
    finally
      DeleteFile(AnswersF);
      WipeSecrets;
    end;
  end;
  if Ok and IsUpgrade then Ok := RunStep(Exe, '--migrate', 'nvr-server --migrate', Txt);
  if Ok then Ok := RunStep(Exe, '--install-service', 'nvr-server --install-service', Txt);
  if Ok and IsReinstall then begin
    RunTool(Exe, '--audit-event system.reinstall', AuditCode, Txt);
    if AuditCode <> 0 then Note('reinstall audit failed: ' + Txt);
  end;
  if Ok then begin
    Ok := StartServerService(Why);
    if not Ok then PostFail(FmtMessage(CustomMessage('StartFailed'), [Why]));
  end;
  if Ok then begin
    Ok := WaitHealthy;
    if not Ok then PostFail(CustomMessage('HealthFailed'));
  end;
  RunStep(Exe, '--doctor', 'nvr-server --doctor', DoctorText);
  if (not Ok) and IsUpgrade and (BackupDir <> '') then RollbackUpgrade;
  if Ok and not WizardSilent and not IsUpgrade and (GetV('EscrowDir') <> '') then
    // 복구 패스프레이즈는 콘솔에서만 받는다 — 보이는 콘솔 창으로 띄우고 끝날 때까지 기다린다
    Exec(Exe, 'keys escrow-export --out "' + GetV('EscrowDir') + '"', '', SW_SHOWNORMAL, ewWaitUntilTerminated, EscrowCode);
  if Ok and (GetV('InstallType') = 'ha-first') and not IsUpgrade then
    if RunStep(Exe, 'cluster join-token', 'nvr-server cluster join-token', Txt) then
      JoinTokenText := #13#10 + CustomMessage('JoinTokenOut') + #13#10 + Txt;
  if PostFailures.Count > 0 then DoctorText := PostFailures.Text + #13#10 + DoctorText;
end;

<event('CurStepChanged')>
procedure ServerStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then PostInstall;
end;

#ifdef SelfTest
  #include "..\tests\selftest.iss"
#endif

{ ---------- 시작 ---------- }

function InitializeSetup: Boolean;
#ifndef SelfTest
var
  V: TWindowsVersion;
#endif
begin
  Result := True;
#ifndef SelfTest
  GetWindowsVersionEx(V);
  if V.ProductType = VER_NT_WORKSTATION then begin
    SuppressibleMsgBox(CustomMessage('NotServerOs'), mbCriticalError, MB_OK, IDOK);
    Result := False;
  end;
#endif
end;

procedure InitializeWizard;
begin
  EnsureStores;
  // 데이터 폴더의 설정 파일이 있으면(업그레이드 · 제거 뒤 재설치) 기존 설정이 있는 것으로 본다
  ExistingConfig := IsUpgrade or
    FileExists(AddBackslash(GetPreviousData('DataDir', DefaultDataDir)) + 'nvr-server.json');
  KeepSettings := ExistingConfig and (Answer('KeepSettings', '1') = '1');
  InitServerValues;
  Note(Format('server setup existing=%d keep=%d silent=%d', [Ord(ExistingConfig), Ord(KeepSettings), Ord(WizardSilent)]));
  CreateServerPages;
  ControlsFromServerValues;
#ifdef SelfTest
  RunSelfTests;
#endif
end;

{ ---------- 제거 ---------- }

function UninstallPrev(const K, Def: String): String;
begin
  if not RegQueryStringValue(HKA, UninstallKey, 'Inno Setup CodeFile: ' + K, Result) then Result := Def;
end;

function NodeNameForConfirm: String;
begin
  Result := UninstallPrev('NodeName', '');
  if Result = '' then Result := GetComputerNameString;
end;

// 두 번째 확인: 노드 이름을 그대로 입력해야 한다.
function AskNodeName(const Prompt: String): String;
var
  Form: TSetupForm;
  Lbl: TNewStaticText;
  Edit: TNewEdit;
  OkBtn, CancelBtn: TNewButton;
begin
  Result := '';
  Form := CreateCustomForm(ScaleX(460), ScaleY(230), False, False);
  try
    Form.Caption := '{#ProductName}';
    Lbl := TNewStaticText.Create(Form);
    Lbl.Parent := Form;
    Lbl.AutoSize := False;
    Lbl.WordWrap := True;
    Lbl.SetBounds(ScaleX(12), ScaleY(12), Form.ClientWidth - ScaleX(24), ScaleY(130));
    Lbl.Caption := Prompt;
    Edit := TNewEdit.Create(Form);
    Edit.Parent := Form;
    Edit.SetBounds(ScaleX(12), ScaleY(150), Form.ClientWidth - ScaleX(24), ScaleY(23));
    OkBtn := TNewButton.Create(Form);
    OkBtn.Parent := Form;
    OkBtn.Caption := CustomMessage('OK');
    OkBtn.ModalResult := mrOk;
    OkBtn.SetBounds(Form.ClientWidth - ScaleX(184), ScaleY(190), ScaleX(84), ScaleY(25));
    CancelBtn := TNewButton.Create(Form);
    CancelBtn.Parent := Form;
    CancelBtn.Caption := CustomMessage('Cancel');
    CancelBtn.ModalResult := mrCancel;
    CancelBtn.Cancel := True;
    CancelBtn.SetBounds(Form.ClientWidth - ScaleX(96), ScaleY(190), ScaleX(84), ScaleY(25));
    Form.ActiveControl := Edit;
    if Form.ShowModal = mrOk then Result := Trim(Edit.Text);
  finally
    Form.Free;
  end;
end;

function InitializeUninstall: Boolean;
var
  Node: String;
begin
  Result := True;
  Node := NodeNameForConfirm;
  if UninstallSilent then begin
    if ExpandConstant('{param:PURGEDATA|0}') = '1' then begin
      PurgeData := CompareText(ExpandConstant('{param:CONFIRMNODE|}'), Node) = 0;
      if not PurgeData then begin
        Log('[open-nvr] ' + FmtMessage(CustomMessage('PurgeSilentNeedsConfirm'), ['/CONFIRMNODE=<node>']));
        Result := False;
      end;
    end;
  end else if MsgBox(CustomMessage('PurgeAsk'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then begin
    PurgeData := CompareText(AskNodeName(FmtMessage(CustomMessage('PurgeWarnServer'), [Node])), Node) = 0;
    if not PurgeData then MsgBox(CustomMessage('PurgeMismatch'), mbInformation, MB_OK);
  end;
  Log(Format('[open-nvr] uninstall purge=%d', [Ord(PurgeData)]));
end;

// 감사 기록(audit.db)은 데이터 삭제를 골라도 남긴다(인증 기준 V4 · R22.12) — 데이터 폴더 밖
// {commonappdata}\OpenNVR\Server-audit\<UTC 시각>\ 으로 복사해 둔 뒤 --purge-data 를 부른다. 서비스가 멈춘 뒤라 그대로 복사해도
// 일관된다. 복사하지 못하면 데이터를 지우지 않는다.
function KeepAuditFiles(const Data: String): Boolean;
var
  Dst: String;
begin
  Result := True;
  if not FileExists(Data + '\audit.db') then Exit;
  Dst := ExpandConstant('{commonappdata}\OpenNVR\Server-audit\') + UtcStamp;
  Result := CopyTree(Data, Dst, 'audit.db audit.db-wal audit.db-shm') and FileExists(Dst + '\audit.db');
  Note(Format('uninstall keep audit ok=%d dir=%s', [Ord(Result), Dst]));
end;

// 서비스 해제 · 데이터 삭제는 실행 파일이 한다. 프로그램 파일은 그 뒤 Inno 가 지운다. 제거 감사(system.uninstall)는 서비스를
// 멈춘 뒤 · 데이터(키)를 지우기 전에 남긴다 — 남기지 못해도 제거는 계속하고 설치 로그에 남긴다.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Exe, Txt, Reason: String;
  Code: Integer;
begin
  if CurUninstallStep <> usUninstall then Exit;
  EnsureStores;
  Exe := ExpandConstant('{app}\{#ExeName}');
  if not RunStep(Exe, '--uninstall-service', 'nvr-server --uninstall-service', Txt) and not UninstallSilent then
    MsgBox(PostFailures.Text, mbError, MB_OK);
  if PurgeData then Reason := 'purge-data' else Reason := 'keep-data';
  RunTool(Exe, '--audit-event system.uninstall --reason ' + Reason, Code, Txt);
  if Code <> 0 then Note('uninstall audit failed: ' + Txt);
  if PurgeData then begin
    if not KeepAuditFiles(RemoveBackslash(UninstallPrev('DataDir', DefaultDataDir))) then begin
      Note('purge skipped: audit records could not be kept');
      if not UninstallSilent then MsgBox(CustomMessage('PurgeAuditKeepFailed'), mbError, MB_OK);
    end else if not RunStep(Exe, '--purge-data', 'nvr-server --purge-data', Txt) and not UninstallSilent then
      MsgBox(PostFailures.Text, mbError, MB_OK);
  end;
end;
