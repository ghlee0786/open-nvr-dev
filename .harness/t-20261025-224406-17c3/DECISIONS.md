# 결정 기록 — c4 `nvr-server --validate-setup`

## 1. 비밀번호 확인 칸 · 마법사에서 비운 비밀번호 칸을 누가 보나
- options: (가) 설치 관리자가 확인 칸 내용을 새 비밀 파일(`AdminPasswordConfirmFile`)로 넘기고 실행 파일이 비교 · (나) 실행 파일은 넘겨받은 값만 보고, 화면에만 있는 상태(확인 칸 · 마법사인지)는 설치 관리자가 실행 파일 검사 뒤에 본다
- chosen: (나). 실행 파일은 `AdminPasswordFile` 이 비어 있으면 조용한 설치(부트스트랩 비밀번호, R22.13)로 보고 규칙을 보지 않는다. `open-nvr-server.iss` 의 `ValidateScope` 가 실행 파일 검사 뒤에 `ChkPwConfirm`(기존 확인 칸 비교를 프로시저로 뺀 것)과 "마법사에서 빈 비밀번호 칸 → V_Required" 를 더한다.
- why: 목표의 입력 키 목록을 그대로 두고(새 키를 지어내지 않음 — pattern: follow-recommended), 규칙(R8.5)은 실행 파일 한 곳에 남는다. 두 칸 일치는 규칙이 아니라 화면 상태다. 이것을 하지 않으면 실행 파일이 검사를 맡는 순간 마법사의 두 칸 불일치 · 빈 칸이 통과한다.
- effect: 나중에 실행 파일이 확인 칸도 보게 하려면 `WriteSecrets` 에 확인 칸 비밀 파일을 더하고 `checkSetup` 의 `AdminPasswordConfirm` 분기를 넣은 뒤 `ValidateScope` 의 else 가지를 지우면 된다.

## 2. 업그레이드 때 포트 사용 중 검사
- options: (가) 늘 bind 해 본다 · (나) `Upgrade=1` 이면 사용 중은 보지 않는다(범위 · 서로 다름 · 개발 판 대역은 본다) · (다) 경고로 낮춘다
- chosen: (나)
- why: 기본 검사는 "이전 값과 같으면" 뺀다(자기 서비스가 쓰고 있다). 이전 값은 설정 파일에 있는데 이 명령은 설정 파일 없이 돌아야 한다. (다)는 업그레이드 마법사마다 포트 경고 확인 창이 떠서 소음이다. 설치 뒤 `--doctor` 가 다시 본다.
- effect: `setup_checks.cpp` `Checker::port` 의 `if (upgrade_) return;` 한 줄. 나중에 `--print-setup` 값(이전 포트)이 값 JSON 에 오면 그 값과 같을 때만 빼도록 바꾸면 된다.

## 3. 포트 사용 중을 어느 주소로 bind 해 보나
- options: 0.0.0.0 만 · 127.0.0.1 만 · 둘 다
- chosen: 둘 다(재사용 옵션 없이 열고 bind, 어느 하나라도 실패하면 사용 중)
- why: 서버는 모든 주소에서 받는다. 다른 프로그램이 루프백에만 듣고 있으면 와일드카드 bind 가 Windows 에서 통과할 수 있다. 시험(allocatePort 로 잡은 포트를 루프백에 bind)도 이 경로를 본다.
- effect: `Checker::port` 의 주소 목록.

## 4. 인증서 "SAN 에 이 호스트 포함" 의 '이 호스트'
- options: 이 컴퓨터 호스트 이름만 · 입력한 인증서 주소(`TlsSan`)가 있으면 그것 모두, 없으면 호스트 이름
- chosen: 후자. DNS SAN 이 `<호스트 이름>.<도메인>` 이어도 같은 호스트로 본다. IP 는 주소로 견준다. 없으면 `error`(키는 PEM 이면 `TlsCert`, PFX 면 `TlsPfx`).
- why: 설치자가 클라이언트가 붙을 이름을 `TlsSan` 에 적으므로 그것이 가장 정확하다. 비우면 R22.13 표 그대로 호스트 이름.
- effect: `Checker::certificate` 의 `wanted` 목록.

## 5. 인증서 "유효기간 30일 이상" 의 등급
- options: warn · error
- chosen: error("30일 안에 만료" — 만료일을 사유에 적음)
- why: R22.13 표가 이것을 즉시 검사 항목(체인 · 키 강도와 같은 줄)으로 둔다. 기본 검사는 인증서를 보지 못해 warn(V_CertBuiltin)만 냈다 — 실행 파일은 실제로 보므로 그 경고는 내지 않는다.
- effect: `Checker::certificate` 의 `error(k, …30일…)` 를 `warn` 으로 바꾸면 된다.

## 6. 인증서 검사를 nvrtls 로 하는 방법
- options: (가) libs/nvrtls 에 검사 전용 함수를 더한다(맡은 경로 밖) · (나) `CertStore::importPem/importPkcs12` + `stage()` 를 임시 폴더에서 부른다
- chosen: (나). 감싼 키를 디스크에 남기지 않는 `IKeyWrap`(wrap 이 빈 바이트)을 주어 `staged.pem` 에는 공개 체인만 남고, 끝나면 임시 폴더를 지운다. kcrypto 연산(kc_init)은 필요 없다 — `SecretBytes` 의 `kc_secure_zero` 는 상태와 무관하다.
- why: 서버가 실제로 인증서를 가져올 때와 같은 검사(키 쌍 · 유효기간 · 서명 SHA-256 이상 · P-256/RSA 3072+)를 다시 쓰지 않는다(pattern: reuse). nvrtls 는 다른 카드의 영역이다.
- effect: nvrtls 가 검사만 하는 공개 함수를 내면 `Checker::certificate` 를 그것으로 바꾼다. "체인" 은 nvrtls 가 하는 만큼(체인 PEM 읽기 · 끝 인증서와 키 쌍)이다 — 체인 서명 연결 검증은 nvrtls 에 공개 함수가 없어 하지 않는다.

## 7. 비밀 파일을 검사가 지우나
- options: 읽고 덮어써 지운다 · 읽기만 한다
- chosen: 읽기만 한다(내용은 `SecretBytes` 로 들고 바로 지운다).
- why: 설치 관리자는 검사마다 `WriteSecrets` 로 다시 쓰고 `WipeSecrets` 로 지운다. 검사는 입력하는 대로 여러 번 돌므로 실행 파일이 지울 까닭이 없다. "읽고 지운다" 는 설치 단계(`--setup` · `--install-service`, 이 카드 밖)의 규칙이다.
- effect: `readSecret` 뒤에 덮어쓰고 지우는 줄을 더하면 된다.

## 8. 사유 문구의 언어
- options: 설치 관리자 언어에 맞춤(값 JSON 에 언어 키를 더함) · 한국어 고정
- chosen: 한국어 고정 — `messages.iss` 의 `korean.V_*` · `korean.F_*` 문구와 같다.
- why: 목표의 입력 키 목록에 언어가 없다. 서버 판의 다른 사람용 문구도 한국어다.
- effect: 영어가 필요하면 값 JSON 에 `Language` 를 받아 `setup_checks.cpp` 의 문구 표를 고른다.

## 9. installer/tests/run-tests.ps1 의 'validator fallback' 시험
- options: 시험을 지운다 · 자체 시험 설치 파일을 자리 표시 실행 파일로 만든다
- chosen: 후자. 지금까지 자체 시험은 실제 `nvr-server.exe` 를 담아 "옵션을 모르는 판" 을 보았는데, 이제 실제 실행 파일이 지원하므로 그대로면 깨진다. `stage-selftest` 에 스테이징 폴더를 복사하고 `nvr-server.exe` 만 `placeholder-client.cs`(늘 종료 코드 2)로 바꾼다. 그 앞에 실제 실행 파일의 `--validate-setup` 을 직접 부르는 [2] 단계(종료 코드 1 · 결과 두 error · 인자 오류 2 + 결과 없음)를 더했다.
- why: 목표가 "자리 실행 파일로 도는 validator fallback 검사는 깨지 않게 둔다" 고 정했다.
- effect: 이 PC 에는 Inno Setup(ISCC)이 없어 run-tests.ps1 전체는 못 돌렸다 — ISCC 가 필요 없는 [2] · 자리 표시 단계는 `.harness/t-20261025-224406-17c3/rt-sim.ps1` 로 흉내 내 확인했다.

## 10. NTP [시험] 버튼
- options: 그대로 둔다(실행 파일이 검사를 지원하면 w32tm 측정을 건너뜀) · 형식이 맞으면 늘 w32tm 으로 잰다
- chosen: 후자 — `OnProbeNtp` 의 `if not Ok` 를 `if R.Count = 0` 으로.
- why: 이 카드의 `--validate-setup` 은 NTP 주소 형식만 본다(도달 · 오프셋은 목표 밖). 그대로 두면 실행 파일이 지원하는 순간 [시험] 이 아무것도 재지 않고 "통과" 를 보인다.
- effect: 실행 파일이 NTP 도달 · 오프셋까지 보게 되면(O25 의 나머지) 이 줄을 되돌린다.

## 11. 증인 · 이중화 노드 이름 등 기본 검사의 조건
- chosen: BuiltinServerChecks 의 조건을 그대로 옮겼다(노드 간 포트 · 이중화 항목은 IsHa 일 때만, 보존 일수 · 볼륨 필수는 증인 제외, TLS · 첫 관리자는 업그레이드 때 건너뜀). 업그레이드의 "이전 볼륨이 빠지면 오류" 는 이전 값이 없어 하지 않는다(설치 관리자 기본 검사에도 이전 값이 있어야 돈다).
- why: "결과 등급과 사유는 BuiltinServerChecks 와 같은 뜻" (목표).
- effect: `--print-setup` 이 생기면 이전 볼륨 값을 값 JSON 에 넣어 같은 검사를 더할 수 있다.
