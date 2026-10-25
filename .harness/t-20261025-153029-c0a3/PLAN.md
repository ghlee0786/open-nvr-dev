# PLAN — t-20261025-153029-c0a3 (factory f-20261025-152126-deaa · c01 전체 검사 복구)

## 목표
서버 카드(c01 · c02 O22)와 클라이언트 브랜치(client-phase2-wip + c1 TLS)를 합친 main 에서
`powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 이 종료 코드 0 으로 끝나게 한다(Windows).
두 번 연속 0(두 번째는 흔들림 확인). 시험을 지우거나 약하게 하지 않고 원인을 고친다. 포트 슬롯 공용 헬퍼는 뒤 카드(c02) 몫.

## 진행
- [x] 앞 작업 확인: t-20261025-115344-1be4(accepted 11c3cf3) 가 RealServer · RolesPageTest 를 이미 고쳤고,
      MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets 는 "서버 시험 결함(차례 대기)" 으로 남겼다.
- [x] MediaTlsTest.OneTicket… 고침
- [x] 전체 검사에서 새로 드러난 RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus 크래시 고침
- [x] 전체 검사 2회 연속 종료 0 (974 통과 · 0 실패, 두 번 모두)

## 실패 목록 · 원인 · 고친 것
| 시험 | 원인 | 고친 것 |
|---|---|---|
| MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets (흔들림) | 서버는 스트림마다 다른 스레드에서 STREAM_INFO 를 보내 sid 2 가 sid 1 보다 먼저 올 수 있다. 시험이 sid 1 → sid 2 차례로 기다리며 먼저 온 sid 2 를 버려 5초 뒤 실패(앞 작업 측정: 단독 60회 중 4회) | `apps/nvr-server/tests/media/media_tls_test.cpp` — 두 sid 의 STREAM_INFO 를 차례와 상관없이 모아 둘 다 받을 때까지 기다린다. ERROR 가 오면 여전히 실패(단언 그대로) |
| RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus (흔들림 · 접근 위반 0xc0000005) | 화면 결함. `RegionGroupPage` 파괴 때 멤버(`name_region_` 등)가 먼저 소멸되고 자식 위젯은 그 뒤 `~QWidget` 에서 지워진다. 포커스를 쥔 이름 칸(`S11-04-edit`)이 지워지며 포커스를 잃어 `editingFinished` 가 나오고, 연결된 람다가 소멸된 멤버로 `renameRegion` 을 부른다. 임시 표시로 `p.reset()` 안에서 터짐을 확인 | `apps/nvr-client/src/screens/region_group/region_group_page.{h,cpp}` — 소멸자에서 자식 객체 → this 연결을 먼저 끊는다 |
| RealServer.LoginLayoutAndLiveVideoFromServerProcess | 앞 작업이 고침(서버 Media 리스너 평문 · `tls://` 알림 → 개발 판 클라이언트 평문 재시도) | 이번에는 변경 없음, 두 번 모두 통과 — DECISIONS 1 |
| RolesPageTest.LoadsUsersProfilesAndMatrix | 앞 작업이 고침(서버 권한 목록에 `request.manage` 추가) | 변경 없음, 두 번 모두 통과 |
| 클라이언트 c1 의 '6건'(.dev/failure-log.md) | 목록이 남아 있지 않다. 기록상 같은 시각 다른 작업자의 시험과 겹쳐 돌았음(포트 충돌 추정). 같은 작업의 재시도(turn 2)는 977건 모두 통과했고, 이번 두 번의 전체 검사에서도 나머지 실패는 없었다 | 위 두 건 외에 재현되는 실패 없음 |

## 발견
- **Git Bash 에서 check.ps1 을 돌리면 구성이 깨지고, 그 흔적이 build/check 캐시에 남는다.** Git Bash 는 `_CL_=/MP2` 를
  `C:\Program Files\Git\MP2` 로 바꿔 MSVC 에 넘겨 컴파일러 탐지가 실패한다. 그 실패한 구성이 `build/check/CMakeCache.txt` 에
  `CMAKE_CXX_FLAGS` · `CMAKE_*_LINKER_FLAGS` 를 **빈 값**으로 남기고, 다음 구성(PowerShell)은 그 캐시를 그대로 쓴다 →
  `/EHsc` · `/O2` 없이 빌드되어 예외 펼침 때 소멸자가 돌지 않는다("resource deadlock would occur", terminate → exit 3).
  그 상태에서 예외를 쓰는 시험 8건이 실패했다(StoreTest.KcvMismatchRefusesStart · KeyRingGetOrCreateUsesKeysDbAndSlashAad ·
  DpapiKwkRoundTripWindowsOnly · RecIndexTest.CreateFileTakesIdAndKeepsHighWater · KeysTable ·
  ApiTest.LoginFailureAndLockAfterFiveFailures · CameraCrudSealsPasswordAndValidatesRecording · RtspClientFake.MalformedCacheIsIgnored).
  코드 결함이 아니라 이 작업의 실행 환경 문제였다. 복구:
  `cmake -U "CMAKE_C_FLAGS*" -U "CMAKE_CXX_FLAGS*" -U "CMAKE_*_LINKER_FLAGS*" -U "CMAKE_RC_FLAGS*" build/check`
  (build/check 를 지우는 것은 소유 경로 밖이라 막혀 있다). **check.ps1 은 PowerShell 도구에서 돌린다.**
- `$TEMP` 에는 Write 도구로 파일을 쓸 수 없다(승인 필요) — 보조 스크립트는 `.harness/t-20261025-153029-c0a3/ct.ps1`
  (check.ps1 과 같은 PATH 로 ctest 일부 실행: `-R <정규식> [-Repeat N]`).
- 같은 꼴(자식 `editingFinished` → `this` 람다, 소멸자 없음)이 `apps/nvr-client/src/screens/grid_editor/grid_editor.cpp:477`
  에도 있다. 지금 실패하는 시험이 없어 이 카드에서는 건드리지 않았다(범위 밖 — 나중에 같은 방법으로 막을 수 있다).
- Media 리스너 TLS 배선(서버 `server.cpp`)은 남아 있다 — DECISIONS 1.

## 검증(명령 · 결과)
- (Git Bash) `scripts/check.ps1` → 종료 1, 구성 실패(위 발견). 무효.
- (PowerShell, 빈 플래그 캐시) `scripts/check.ps1` → 종료 8, 974 중 8 실패(위 발견의 8건). 무효 — 빌드 플래그 문제.
- 캐시 복구 뒤(MediaTlsTest 고침 포함) `scripts/check.ps1` → 종료 0, 974 통과.
- `ct.ps1 -R OneTicketConnectionOpensTwoCameras -Repeat 60` → 60회 통과.
- 이어서 `scripts/check.ps1` → 종료 8, RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus 1건 실패(SEH 0xc0000005).
- 고치기 전 그 시험 exe 단독 반복: 4/40 · 10/60 실패, 임시 표시로 `p.reset()`(파괴) 안에서 터짐 확인.
- 고친 뒤: 단독 100회 0 실패, `ct.ps1 -R RegionGroupTest -Repeat 20`(12건 × 20) 모두 통과. 임시 표시는 지워 시험 파일은 원래대로.
- 최종: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 두 번 연속 → 둘 다 종료 0,
  974 통과 · 0 실패(실행 안 됨 5: Disabled 4 · EditionServer.InstalledServerAcceptsOnlyConfig Skipped — 원래 그렇다).

## 추가 지시(2회차 턴): check.ps1 이 Git Bash 환경을 스스로 막는다
- 사용자 참고: 통합 브랜치 기준선은 이미 977 통과 · 0 실패(15:45). 위 두 건(MediaTls · RegionGroup)은 그래도 흔들림의
  원인 수정이라 그대로 둔다.
- [x] (1) `scripts/check.ps1` 의 `Repair-ClEnv`: `_CL_` · `CL` 이 /MP 로 시작하지 않으면 메시지를 남기고 지운다.
      cl.exe 병렬도 = `NVR_CL_MP`(없으면 지운 값 끝 숫자, 예 `…/MP2` → 2) → `cmake --build … -- /p:UseMultiToolTask=true /p:CL_MPCount=N`.
      프로젝트 병렬은 그대로 `NVR_BUILD_JOBS`. (DECISIONS 2 · 3)
- [x] (2) `Get-PoisonedCacheFlags`: 구성 전에 `<BuildDir>/CMakeCache.txt` 의 C · CXX 언어 플래그(구성별 포함) · EXE · SHARED ·
      MODULE 링커 플래그가 빈 값이면 `-U CMAKE_C_FLAGS* -U CMAKE_CXX_FLAGS* -U CMAKE_*_LINKER_FLAGS* -U CMAKE_RC_FLAGS*` 를
      구성 명령에 붙인다. (DECISIONS 4)
- [x] (3) `check.ps1 -SelfTest`(가짜 환경 변수 · 임시 캐시로 두 함수를 시험) + ctest `build.check_env`(`tests/build/CMakeLists.txt`, WIN32).
- check.sh(Linux)는 MSVC 환경 변수와 무관해 바꾸지 않았다.

### 검증(추가 지시)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 -SelfTest` → 종료 0, ok 10개.
- **Git Bash 에서**(경로로 바뀐 `_CL_=C:/Program Files/Git/MP2` 를 물려받은 채) `scripts/check.ps1` → 첫 줄에 `_CL_` 무시 메시지,
  구성 성공, 975 통과 · 0 실패(`build.check_env` 포함), 종료 0. 이번 첫 턴에서는 같은 실행이 구성 실패(종료 1)였다.
- Git Bash 에서 2회차(연속) → 같은 메시지, 975 통과 · 0 실패, 종료 0. 두 번 연속 종료 0 확인.
- 빈 플래그 캐시 복구(2)는 실제 build/check 를 다시 망가뜨리지 않고 `-SelfTest` 의 임시 캐시로만 시험했다
  (build/check 쓰기는 소유 경로 밖). 실제로 깨진 캐시는 첫 턴에 같은 `-U` 명령으로 손으로 고쳐 효과를 확인했다.

## 남은 일
- 없음(이 카드 범위). 후속 후보: DECISIONS 1 의 Media TLS 배선, grid_editor 의 같은 꼴 방어.
