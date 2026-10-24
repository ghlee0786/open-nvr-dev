# DECISIONS — 설치 관리자(t-20261024-085716-dbdc)

## 1. 설치 스크립트를 어디에 두나(PRD · 작업 목록은 `packaging/inno/` · `packaging/installer-media/` · `packaging/answers/`)
- options: ① PRD 경로(`packaging/…`) ② 이번 작업이 정한 `installer/**`
- chosen: ② — `installer/server` · `installer/client` · `installer/common` · `installer/assets/screenshots/scenes.json` · `installer/answers`
- why: 사용자 지시가 쓰기 범위를 `installer/**` 로 정했다(다른 경로는 이 작업에서 쓸 수 없다).
- effect: PRD R22.12 · O20 · O23 · O24 · O25 의 파일 경로 문구가 실제와 다르다. PRD(docs/prds/…)의 `packaging/inno/…` · `packaging/installer-media/scenes.json` · `packaging/answers/` 를 `installer/…` 로 고쳐야 한다(이 작업은 docs 를 쓸 수 없어 남김). 폴더를 옮기려면 .iss 의 상대 경로(`..\common` · `RepoDir`)만 바꾸면 된다.

## 2. 실행 파일 설정 명령의 인자 모양(PRD 는 "값 JSON → 항목별 결과" 까지만 정함)
- options: ① 표준 입력/출력 ② 파일 경로 인자(`<in> --out <out>`) ③ 명령줄 키=값
- chosen: ② — `--validate-setup <값.json> --out <결과.json>` · `--print-setup --out <값.json>` · `--setup --answers <값.json>` · `--probe-server <url> --out <결과.json>` · `--probe-peer <주소> --join-token-file <파일> --out <결과.json>`. 값 JSON 은 응답 파일 키 그대로의 평평한 객체(값은 모두 문자열, 비밀은 `*File` 경로만, 맥락 키 `Scope` · `InstallDir` · `Upgrade`). 결과는 `{"items":[{"key","result":"ok|warn|error","reason"}]}`, probe 결과는 `{"result","reason","fingerprint"?}`. 종료 코드 2 = 옵션 모름.
- why: Inno Pascal 은 표준 입력을 줄 수 없고, 명령줄은 설치 로그에 남는다(파일이면 값이 로그에 안 남는다). Linux `--setup --answers` 와 같은 키를 쓰게 돼 마법사 · 응답 파일 · `--setup --answers` 가 같은 입력이 된다.
- effect: O25 를 구현할 때 `apps/nvr-server/src/app/` · 클라이언트가 이 모양을 따라야 한다. PRD R22.13 에 인자 모양을 적어야 한다. 바꾸려면 `installer/common/code.iss` 의 `ExeValidate` · `LoadPrevious` 와 서버 · 클라이언트 스크립트의 probe · `--setup` 호출만 고치면 된다.

## 3. 실행 파일이 아직 설정 명령을 모를 때
- options: ① 설치를 막음 ② 설치 관리자 기본 검사로 대신하고 로그에 남김
- chosen: ② (지시대로) — 결과 파일이 생기지 않으면 미지원으로 보고 `[open-nvr] validate engine=builtin reason="... unsupported (exit N)"` 를 남긴 뒤 기본 검사. 미리 채우기도 `--print-setup` → 지난 설치가 남긴 Inno 이전 데이터 순(`previous values engine=…`). 연결 시험은 도달만(인증서 오류 무시 · "도달만 확인" 이라고 표시), NTP 는 `w32tm /stripchart`.
- why: 지시. 시험이 어느 쪽인지 로그 줄로 판정할 수 있다.
- effect: 실행 파일이 계약을 구현하면 자동으로 `engine=exe` 가 된다(설치 관리자 수정 불필요). 기본 검사는 인증서 내용(체인 · 유효기간 · 키 강도 · SAN) · 하드웨어 디코더 · 노드 이름 중복 · 토큰 만료를 보지 못한다(경고로 알림).

## 4. 설치 뒤 단계가 실행 파일 미지원일 때(서비스 등록 등)
- options: ① sc.exe 로 우회 ② 실패를 명확히 보고
- chosen: ② (지시대로) — `RunStep` 이 종료 코드 2 를 "이 판의 실행 파일이 이 명령을 지원하지 않습니다" 로 보고, 마지막 창 "설치됨 — 운영 불가", 설치 파일 종료 코드 20. 서비스 정지 · 시작만 설치 관리자가 SCM API(advapi32)로 직접 한다(등록 · 계정 · ACL · 방화벽은 하지 않음).
- why: 지시 + 규칙을 만드는 코드는 실행 파일 하나. 정지 · 시작은 등록 규칙이 아니고 PRD 가 주체를 정하지 않았다.
- effect: 지금 `nvr-server` 는 `--verify-install` 부터 모르므로 서버 설치는 늘 종료 코드 20 으로 끝난다. 클라이언트 자리 표시도 `--verify-install` 을 몰라 20. 실행 파일이 O12 · O20 · O25 명령을 구현하면 0 이 된다.

## 5. `--upgrade-precheck` 를 모르는 판
- options: ① 업그레이드 거부 ② 로그 남기고 진행
- chosen: ② — `upgrade-precheck unsupported by this build (exit 2) — continuing without the redundancy check` 를 남기고 진행. 종료 코드 1 등 실패는 출력과 함께 멈춘다.
- why: 지금 판에는 이중화 역할 판정이 없어 막으면 어떤 업그레이드도 할 수 없다. 실행 파일이 구현하면 바로 막는 쪽으로 동작한다.
- effect: 실행 파일이 구현되기 전에는 이중화 Active 노드 보호가 없다. 막는 쪽으로 바꾸려면 `PrepareToInstall` 의 `ExitUsage` 분기를 오류로 바꾼다.

## 6. 설치 뒤 단계를 [Run] · [UninstallRun] 대신 [Code] 에서 부름
- options: ① PRD 문구대로 `[Run]` · `[UninstallRun]` ② `[Code]`(Exec + 종료 코드 확인)
- chosen: ② — `ssPostInstall` 에서 순서대로 부르고, `usUninstall` 에서 `--uninstall-service` · `--purge-data`.
- why: `[Run]` 은 실패를 알 수 없어 "실패 시 되돌림 · 운영 불가 표시" 를 할 수 없다. 부르는 명령은 같다.
- effect: 동작 · 명령은 PRD 와 같다. PRD 문구("[Run] 에서")를 "[Code] 에서" 로 고치면 맞다.

## 7. 클라이언트 기계 설정 `client-machine.json` 을 누가 쓰나
- options: ① 설치 관리자가 직접 쓴다 ② 클라이언트 실행 파일 명령(`--setup` 류 — PRD 에 없음)
- chosen: ① — 설정 창 값만 담은 JSON(`v · servers · trust{mode,fingerprints,ca_file} · update{mode,interval_h} · display · video · shortcuts · profile`)을 통째로 쓴다. 기존 설정 유지면 건드리지 않는다.
- why: PRD 의 클라이언트 명령은 `--validate-setup` · `--print-setup` · `--probe-server` 뿐이고, 이 파일은 설치 마법사 값의 저장 위치로 정해져 있다.
- effect: PRD 가 요구하는 "고정 지문 HMAC(기계 DPAPI 키)" 와 "Administrators 만 쓰기" ACL 은 아직 없다 — 지문은 평문으로 들어간다. 클라이언트가 생길 때 ① 클라이언트가 첫 시동 때 봉인하거나 ② `nvr-client --write-machine-config` 같은 명령을 PRD 에 더하고 `PostInstall` 이 부르게 바꿔야 한다. ACL 은 `--install-…` 계열 명령 또는 [Dirs] Permissions 로 더한다.

## 8. 관리자 권한 없는 설치 시험을 어떻게 하나
- options: ① 시험하지 않음 ② `PrivilegesRequiredOverridesAllowed=commandline`(클라이언트만) + 시험용 `/MACHINEDIR=` ③ 관리자 시험 러너
- chosen: ② — 기본은 PRD 대로 기계 단위(admin). `/CURRENTUSER` 는 명령줄로만 허용하고, `/MACHINEDIR=` 은 기계 설정 폴더를 바꾼다(클라이언트는 늘 `%ProgramData%\OpenNVR\Client` 를 읽으므로 제품 설치에는 영향 없음).
- why: 지시가 "/CURRENTUSER 로 실제 설치 · 제거" 를 요구했고, 이 PC 의 실제 `%ProgramData%` 에 시험 파일을 남기면 안 된다(작업 밖 삭제 금지).
- effect: 서버는 admin 고정 · Windows Server 확인 때문에 실제 설치를 하지 않고 `/DSelfTest` 빌드로 로직만 확인한다. 실제 서버 설치 · 업그레이드 · 되돌림 · 제거는 관리자 일회용 러너(O20 의 `package-test`)가 필요하다.

## 9. 업그레이드 · 재설치에서 설정 창을 어떻게 다루나
- options: ① 늘 창을 다시 보임 ② "기존 설정 유지" 창(기본 켬) · 조용한 설치는 `KeepSettings`(기본 1)
- chosen: ② — 설정 파일이 있으면(업그레이드 또는 제거 뒤 재설치) 기존 설정이 있는 것으로 보고, 유지하면 설정 창을 건너뛰고 설정 파일을 건드리지 않는다. `/KeepSettings=0` 이면 이전 값으로 채운 뒤 준 키만 바꿔 다시 쓴다.
- why: 클라이언트 업데이트 도우미의 조용한 업그레이드가 설정을 바꾸지 않아야 하고, 제거 뒤 재설치도 "남은 설정을 그대로 쓴다".
- effect: `KeepSettings` 는 PRD 키 목록에 없는 키다 — PRD R22.13 에 더해야 한다.

## 10. 응답 파일 키를 PRD 목록보다 더한 것
- options: ① 목록만 ② 표의 항목인데 키가 없는 것을 더함
- chosen: ② — `AutoFailback`(서버 창 7 의 `auto_failback` 항목) · `KeepSettings` · 클라이언트 `MachineDir`(시험용). 반대로 마법사에서 조인 토큰은 붙여 넣은 값을 임시 파일로 바꿔 `JoinTokenFile` 로 넘긴다.
- why: 표의 항목을 조용한 설치에서도 정할 수 있어야 한다.
- effect: PRD R22.13 키 목록에 더해야 한다.

## 11. 출력 · 스테이징 폴더
- options: ① `dist/` · `build/installer/stage` ② 다른 곳
- chosen: ① 기본값 그대로(지시). 이 작업의 시험은 쓰기 범위 때문에 `-OutDir` · `-StageRoot` 를 `%TEMP%` 로 준다.
- why: 지시 · 작업 쓰기 범위.
- effect: 없음.

## 12. AppId
- chosen: 서버 `{F0583B99-9BF7-450D-A02C-5AF7EF759232}` · 클라이언트 `{ABBDCB42-4A30-4A26-80AA-C721F8A05B89}` — 바꾸지 않는다.
