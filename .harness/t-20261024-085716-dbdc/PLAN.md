# PLAN — Inno Setup 설치 관리자(서버 · 클라이언트) · 설정 창 · 업그레이드/제거 · 특징 슬라이드

## 목표
사용자 요청: 서버 · 클라이언트를 Inno Setup 설치 관리자로 설치해 쓰고, 업그레이드 때 옛 프로그램 파일은 지우되 설정은 유지,
설치 때 필수 설정을 입력하는 여러 창, 특징 스크린샷 슬라이드, Dev 판과 충돌 없음.
명세: PRD R22.8 · R22.9 · R22.12 · R22.13 · R22.14, 작업 목록 O20 · O23 · O24 · O25. 쓰기 범위 `installer/**` 만.

## 진행
- [x] 그림: `installer/tools/make_media.py` → `installer/assets/screenshots/E2E-SHOT-01~08.png`(자리 표시 "화면 준비 중") · `installer/assets/wizard/{server,client}-{large,small}-{100,125,150,200}.png` · `installer/common/scenes.iss`(생성 파일)
- [x] 공용 include: `installer/common/setup.iss`([Setup] · 언어 · LICENSE/NOTICE · [InstallDelete]) · `messages.iss`(한국어 · 영어) · `code.iss`(값 저장소 · 응답 파일/명령줄 · JSON · 실행 파일 계약 호출 · 기본 검사 · 판 비교 · 창 배치/묶기 · 기존 설정 유지 창 · /SAVEINF · 이전 데이터 · 설치 뒤 확인 · 슬라이드)
- [x] 서버 `installer/server/open-nvr-server.iss` — 창 1~12, 업그레이드(사전 확인 · SCM 정지 · robocopy 백업 · 최근 2벌 · 설치 뒤 확인 · 옛 판 `--restore-upgrade` 되돌림), 제거(`--uninstall-service` · 데이터까지 삭제 2차 확인(노드 이름) · `/PURGEDATA=1 /CONFIRMNODE=`), 시작 메뉴 진단 바로 가기(관리자 콘솔)
- [x] 클라이언트 `installer/client/open-nvr-client.iss` — 창 1~6, `client-machine.json` 쓰기, `--verify-install`, 제거 시 사용자 설정 · 캐시 삭제 선택
- [x] `installer/build.ps1` — dumpbin 의존 추적 스테이징 · VC 런타임 · 자리 표시 클라이언트(컴파일만) · 경고=실패
- [x] `installer/answers/{server,client}-example.inf`
- [x] 시험 `installer/tests/run-tests.ps1` · 자체 시험 `installer/tests/selftest.iss`(+ `tools/placeholder-client.cs`)
- [x] `installer/README.md`(공개 문서 — 내부 문서 참조 없음)
- [x] DECISIONS.md
- [x] 최종: run-tests 재실행 · scripts/check.ps1 결과 기록

## 새로 온 사람을 위한 맥락
- 구조: 제품 스크립트(`server/…iss` · `client/…iss`)가 `#define Component/AppIdGuid/ProductName/ExeName/MinWinVersion` 뒤 `common/setup.iss` 를 include. 명령줄 `/DAppVersion /DStageDir /DOutputDir [/DSignToolName + /S…] [/DSelfTest]`.
- Pascal 주의(겪은 것): `[Code]` 안에서도 `[` 로 시작하는 줄은 섹션 태그로 읽힌다 · `Out` 은 예약어 · 외부 함수 반환형 `BOOL` 은 Boolean 과 `and` 가 안 됨(→ Boolean 으로 선언) · DWORD 와 정수 상수 비교는 `DWORD(…)` 캐스트 · `ExtractTemporaryFiles('{app}\*')` 는 `{tmp}\{app}\…`(문자 그대로의 폴더)에 푼다 · 조용한 모드에서도 NextButtonClick 이 불린다(그래서 조용한 모드 검사는 PrepareToInstall 에서 한 번) · 설치 중 자기 로그 파일은 읽을 수 없다 · 다크 모드(`WizardStyle=modern dynamic`)는 `…DynamicDark` 그림을 따로 주지 않으면 Inno 기본 그림으로 바뀐다 · FmtMessage 를 안 거치는 문구에 `%%` 를 쓰면 그대로 보인다 · 메모 WordWrap 이 긴 경로를 쪼갠다.
- 실행 파일 계약(인자 모양은 DECISIONS 2): 지금 `nvr-server` 는 `--config` 외 옵션이 없어 종료 코드 2(사용법) → 설치 관리자는 기본 검사 · 이전 데이터로 대신하고, 설치 뒤 단계는 "지원하지 않음" 으로 보고(종료 코드 20).
- 이 작업 환경 제약: `build/` · `dist/` 쓰기 불가 → 시험은 `-StageRoot/-OutDir` 를 %TEMP% 로. 관리자 권한 없음 → 서버는 실제 설치 대신 `/DSelfTest` 빌드.

## 확인(명령과 결과)
- `powershell -NoProfile -ExecutionPolicy Bypass -File installer/tests/run-tests.ps1` → `installer tests: passed=48 failed=0`(자체 시험 `passed=75 failed=0`) — 마지막 실행 결과는 아래 "최종" 에.
  - build.ps1: 서버 설치 파일 생성 · 서버 스테이징에 FFmpeg DLL 없음 · kcrypto 있음 · 자리 표시 클라이언트는 dist 에 안 둠 · ISCC 경고 0(서버 · 클라이언트 · 자체 시험 빌드)
  - 서버 자체 시험: 명령줄 > 응답 파일 > 기본값, 비밀 값 인자 무시 · 비밀 파일 읽고 지움 · 값 JSON 에 비밀 없음, JSON, 판 비교, `--validate-setup` 미지원 → 기본 검사, 포트(범위 · 중복 · 사용 중) · 대역(/0) · 관리 IP · 경로 · 볼륨(형식 · 여유) · 비밀번호 규칙 8종 · https 만 · 지문, 창 로직(설치 유형별 건너뛰기 · 증인 볼륨 숨김 · 확장형 비활성 · 업그레이드 때 관리자/TLS 창 숨김 · PFX 칸), 슬라이드(그림 풀기 · 설명 · 타이머 · 넘김)
  - 클라이언트(/CURRENTUSER · /DIR · /MACHINEDIR 모두 %TEMP%): 평문 주소 → 종료 7 · 아무것도 안 깔림 · 로그에 항목/사유, 새 설치(응답 파일 + 명령줄 우선) · 종료 20(자리 표시가 `--verify-install` 모름), 업그레이드 1.0.0→1.1.0: 옛 전용 파일 삭제 · 설정 해시 같음 · 기존 설정 유지, 같은/낮은 판 거부(종료 1), `/KeepSettings=0` 재구성은 준 키만 바뀜 · /SAVEINF 에 설정 키, 제거: 프로그램 · 등록 항목 삭제 · 설정 남음 · purge=0, 제거 뒤 재설치가 남은 설정 사용, 저장소 응답 파일 예 통과
- 화면 확인(`.harness/…/shots.ps1`, SendKeys 캡처): 클라이언트 환영(마법사 그림) · 폴더 · 서버 주소(값 미리 채움) · 요약 창, 서버 환영 · 설치 유형 · 폴더/볼륨 창을 눈으로 봄. 이것으로 다크 모드 그림 · `%%` · 볼륨 메모 줄바꿈 문제를 찾아 고침. 서버 나머지 창 · 설치 진행 중 슬라이드 화면은 자동 조작이 불안정해 눈으로는 못 봄(슬라이드 로직은 자체 시험이 확인).
- `scripts/check.ps1`: 변경 전 종료 0. 최종 결과는 아래.

## 남은 일 · 이 작업 밖
- 실행 파일 쪽 계약 구현(O12 · O20 · O25): `--validate-setup` · `--print-setup` · `--setup --answers` · `--probe-*` · `--verify-install` · `--migrate` · `--install-service`/`--uninstall-service` · `--upgrade-precheck` · `--restore-upgrade` · `--purge-data` · `--doctor` · `keys escrow-export` · `cluster join-token`.
- PRD 고칠 것(DECISIONS 1 · 2 · 6 · 7 · 9 · 10): 경로 `installer/…`, 인자 모양, `[Code]` 호출, client-machine.json HMAC/ACL 주체, `KeepSettings` · `AutoFailback` 키.
- 관리자 일회용 러너에서 서버 실제 설치 · 업그레이드 · 되돌림 · 제거 시험, 클라이언트 기계 단위 설치 시험, Linux deb · rpm(이번 범위 밖), 실제 E2E 화면 그림으로 교체(같은 이름 + `make_media.py`).

## 최종
- `installer/tests/run-tests.ps1` → `installer tests: passed=49 failed=0`, 자체 시험 `passed=75 failed=0`(/SAVEINF 시험 포함).
- `scripts/check.ps1` → 종료 0, `100% tests passed, 0 tests failed out of 316`(Disabled 2개는 원래 꺼져 있음).
- `.harness/t-20261024-085716-dbdc/shots.ps1` 는 마법사 창을 SendKeys 로 넘기며 캡처하는 시각 확인용 임시 스크립트다(제품 · 시험 일부 아님).
