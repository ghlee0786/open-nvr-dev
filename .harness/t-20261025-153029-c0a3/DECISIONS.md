# 결정 기록 — t-20261025-153029-c0a3 (factory f-20261025-152126-deaa · c01 전체 검사 복구)

## 1. RealServer 실패의 근본 원인(서버 Media 리스너가 평문)을 서버 쪽에서 고칠까
- options: (a) 이 카드에서 `server.cpp` 가 `MediaDeps.tls` 에 공급자를 넘기게 하고 서버 통합 시험의 `MediaClient`(평문) · 클라이언트 평문 재시도를 함께 바꾼다 · (b) 앞 작업(t-20261025-115344-1be4)의 클라이언트 개발 판 평문 재시도를 그대로 두고, 서버 배선은 작업 목록 T4 후속으로 남긴다
- chosen: (b)
- why: RealServer 는 이미 앞 작업의 클라이언트 재시도로 통과한다(이번 기준 검사에서 확인). 서버 배선은 `apps/nvr-server/tests/integration/server_env.cpp` 의 `MediaClient` · e2e · 권한 통합 시험을 모두 TLS 로 바꿔야 하는 T4 범위 일이고, 이 카드("합친 뒤 깨진 것 복구")를 넘는다. pattern: follow-recommended · 범위는 카드 안.
- effect: Media 는 개발 판 서버에서 계속 평문, 서버는 `tls://` 로 알린다. 나중에 `server.cpp` 의 `media::MediaServer media(media::MediaDeps{…})` 에 `tls` 를 넣고, `MediaClient` 를 TLS 로 바꾸고, `apps/nvr-client/src/media/media_connection.cpp` 의 `plainFallback` 과 그 시험을 지우면 된다.

## 2. 경로로 바뀐 _CL_ 를 지운 뒤 cl.exe 병렬도를 어떻게 정할까 (추가 지시)
- options: (a) NVR_CL_MP 가 있을 때만 병렬(없으면 /MP 없음) · (b) NVR_CL_MP, 없으면 지운 값 끝의 숫자(`…/MP2` → 2) · (c) 늘 고정 기본값
- chosen: (b). 넘기는 방법은 MSBuild 속성 `/p:UseMultiToolTask=true /p:CL_MPCount=N`(환경 변수를 다시 만들지 않음)
- why: factory 가 `_CL_=/MP2` 로 뜻한 병렬도를 Git Bash 를 거쳐도 잃지 않는다(같은 결과면 빠른 쪽 — pattern: speed · follow-recommended). `CL_MPCount` 만으로는 /MP 가 켜지지 않아 `UseMultiToolTask` 를 함께 준다.
- effect: `scripts/check.ps1` 의 `Repair-ClEnv`. NVR_CL_MP 를 주면 그것이 앞서고, /MP 만 든 _CL_ · CL 은 겹치지 않게 뺀다. /MP 로 시작하는 정상 값은 그대로 둔다. 숫자 복구를 없애려면 `$Matches` 줄을 지운다.

## 3. "/MP 로 시작하지 않는 _CL_ · CL" 을 모두 지울까
- options: (a) 지시대로 /MP 로 시작하지 않으면 모두 지움 · (b) 경로처럼 보이는 값(`X:/…`)만 지움
- chosen: (a)
- why: 지시 문구 그대로. 이 저장소는 CL · _CL_ 로 다른 컴파일 옵션을 넘기지 않는다(옵션은 CMake 에 둔다).
- effect: 사람이 CL=/W4 같은 값을 넣어 두면 check.ps1 이 지우고 메시지를 남긴다. 바꾸려면 `Repair-ClEnv` 의 `^/MP` 조건을 넓힌다.

## 4. 빈 플래그 캐시 판정 · 점검 시험의 모양
- options: 판정 — (a) CMAKE_CXX_FLAGS 하나만 · (b) C · CXX 언어 플래그(구성별 포함)와 EXE · SHARED · MODULE 링커 기본 플래그 중 하나라도 빈 값 / 시험 — (a) 별도 모듈 + 시험 스크립트 · (b) check.ps1 -SelfTest + ctest build.check_env
- chosen: 판정 (b) — MSVC 에서 원래 비는 STATIC_LINKER_FLAGS_<구성> · RC_FLAGS_<구성> 은 판정에서 뺀다. 지울 때는 C · CXX · 링커 · RC 플래그를 모두 -U. 시험 (b)
- why: 실제로 본 깨진 캐시는 언어 · 링커 플래그가 함께 비었다. 시험은 check.ps1 안의 함수를 그대로 부르는 것이 가장 적은 코드(scripts/lib/ 는 다른 카드가 NvrPortSlot.psm1 을 만드는 자리라 피함 — pattern: reuse).
- effect: `tests/build/CMakeLists.txt` 의 `build.check_env`(WIN32). check.sh(Linux · Ninja)는 MSVC 환경 변수 문제가 없어 바꾸지 않았다.
