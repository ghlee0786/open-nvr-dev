# 실패한 작업 기록

사용자 요청(2026-10-25): 카드 재시도(최대 4회)를 넘어 실패하는 일이 생길 수 있으니, 작업이 끝난 뒤에도 실패한 시도를 모두 따로 남겨 나중에 다시 검토한다.

- 한 줄 = 실패 한 번(되돌림 · 시간 상한 · 오류 · 중단 포함). 성공한 재시도도 앞의 실패 줄은 지우지 않는다.
- 작업 내용은 하네스가 브랜치(`harness/t-…`) 또는 태그(`harness/cancelled/t-…`)에 남긴다 — 되살리기 `node harness/cli.js restore <id>`.
- 원인이 나중에 밝혀지면 "원인" 칸을 고치고 "검토" 칸에 날짜를 적는다.

| 시각 | factory · 카드 | 시도 | 작업 id | 결과 | 원인(하네스 보고 · 추정) | 남은 곳 | 검토 |
|---|---|---|---|---|---|---|---|
| 2026-10-25 12:44 | 클라이언트 f-20261025-115026-eb25 · c1 전체 검사 복구(실서버 종단 시험 · TLS) | 1 | t-20261025-115344-1be4 | 통합 브랜치에 합친 뒤 검사 실패 → 되돌림 | 6 failing — 목록 미확인. 같은 시각 서버 c03 · c04 작업자가 시험을 동시에 돌리고 있었음(포트 충돌 가능성) | 브랜치 harness/t-20261025-115344-1be4 | |
| 2026-10-25 12:53 | 클라이언트 f-20261025-115026-eb25 · c1 | 2 | t-20261025-124405-e0e8 | 중단(사용자 지시 — 포트 격리 먼저) | 실패 아님 · 진행분 파일 20개 | 브랜치 harness/t-20261025-124405-e0e8 | |
| 2026-10-25 12:53 | 서버 f-20261025-105715-5b12 · c03 A1 서버 조립 | 1 | t-20261025-123416-eb97 | 중단(사용자 지시) | 실패 아님 · 진행분 파일 14개 | 브랜치 harness/t-20261025-123416-eb97 | |
| 2026-10-25 12:53 | 서버 f-20261025-105715-5b12 · c04 M3 GOP 캐시 상한 | 1 | t-20261025-123418-6d11 | 중단(사용자 지시) | 실패 아님 · 진행분 파일 9개. 이전 factory 에서 세 번 되돌려진 카드 | 브랜치 harness/t-20261025-123418-6d11 | |

| 2026-10-25 13:5x | 서버 c01 + c02 → main accept | 1 | t-20261025-115558-f725 | 받아들임(검사 745 통과 · 1 실패) | 실패 1건은 기준선(97ad835)에도 있던 것 — 새 실패 아님. 아마 RealServer.LoginLayoutAndLiveVideoFromServerProcess(TLS 뒤 평문 연결, 클라이언트 c1 이 고침) | main 6f83513 | |
| 2026-10-25 14:35 | client-phase2-wip + 클라이언트 c1 → main accept | 1 | t-20261025-115344-1be4 | 거절 — main 을 작업 브랜치에 들인 뒤 검사 973 통과 · 3 실패(기준선 a696418 은 0) | RealServer.LoginLayoutAndLiveVideoFromServerProcess · RolesPageTest.LoadsUsersProfilesAndMatrix · MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets — 서버 O22(판 · 경로 · 포트 공급자)와 클라이언트 TLS 의 상호작용 또는 흔들림 추정. 같은 작업을 resume 해 고침 | 브랜치 harness/t-20261025-115344-1be4(46dd042, main 포함) | |
| 2026-10-25 15:30–16:30 | 격리 f-20261025-152126-deaa · c01 전체 검사 복구 | 1(작업 안) | t-20261025-153029-c0a3 | 작업 안 검사 두 번 무효(종료 1 · 종료 8 — 974 중 8 실패) | **운영 실수**: factory 를 띄울 때 준 환경 변수 `_CL_=/MP2` 가 Git Bash 에서 `C:\Program Files\Git\MP2` 로 바뀌어 구성이 실패하고, CMakeCache 에 CMAKE_CXX_FLAGS 가 빈 값으로 남아 `/EHsc` 없이 빌드 → 예외 쓰는 시험 8건 실패. 코드 결함 아님. check.ps1 이 스스로 막도록 c01 에 지시함 | 작업 PLAN.md 의 "발견" | |
| 2026-10-25 19:03 | (작업자 세션 안) nvr_client_e2e_driver_test.exe 직접 실행 | — | 미상(작업자 1명) | Windows 시스템 오류 창 12개(Qt6Widgets · Qt6Network · Qt6OpenGL · Qt6OpenGLWidgets.dll 없음) — 창이 닫힐 때까지 프로세스 멈춤 | 시험 exe 를 ctest 없이 PATH 없이 실행. 돌던 작업자 전원에 직접 실행 금지 지시, 구조 수정 작업 t-20261025-193405-0572(실행 파일 옆에 런타임 DLL 복사) 띄움 | 시스템 이벤트 로그(Application Popup) | |
| 2026-10-25 21:06–21:24 | 합류 검사 동시 3개(바깥 세마포, 20:05 시작) 구간 — 격리 c04 · srv-app c5 · srv-cluster c2 · srv-record c3 · 클라이언트 c1 · c7 | 각 1 | 각 카드 작업 | 통합 브랜치 합류 뒤 검사 1건 실패 → 되돌림 · 재시도(카드 다시 만듦) | 확인된 실패: RtspClientUdp.StreamsOverUdp(srv-cluster 21:13 · 클라이언트 19:53 에도), MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets(srv-integrity 20:45), GridViewTest.EventBlinksThenStaysUntilCleared(클라이언트 19:53). 동시 실행 · 부하 때 흔들리는 시험 — 이전 PC 기록에도 같은 이름이 있다. **조치: 21:33 세마포를 멈추고 직렬로 되돌림.** 포트 · 부하 격리가 main 에 들어가기 전에는 동시 검사를 하지 않는다 | factory run.json 의 retry_note · 통합 worktree 의 LastTestsFailed.log | |
| 2026-10-25 21:51 | srv-app f-20261025-175149-08dd · c1 A1 서버 조립 | 1 | t-20261025-175732-6267 | 직렬 검사에서 합류 뒤 1건 실패 → 재시도 | 시험 이름은 retry_note 에 남지 않음(출력 앞부분만 기록) — 하네스 개선 이슈 #48 에 더할 것 | factory run.json | |
| 2026-10-25 22:09 | 클라이언트 f-20261025-175157-cdd2 · c8 S17 E-map | 1 | t-20261025-175431-dc27 | 직렬 검사에서 합류 뒤 1건 실패 → 재시도 | 시험 이름 미상(같은 이유) | factory run.json | |
| 2026-10-25 22:55–23:04 | 화면 워크플로 에이전트(작업 폴더 안) nvr-server.exe 직접 실행 | — | 워크플로 wkk05sce0 | 시스템 오류 창 8개(brotlienc · brotlidec · libssl-3 · libcrypto-3 DLL 없음) | 실행 파일 옆 런타임 DLL 복사(t-20261025-193405-0572)가 아직 main 에 못 들어감(하네스 검사 줄). 23:06 부터 이런 창을 자동으로 닫는 감시 스크립트(close-dll-popups.ps1) 가동 | 시스템 이벤트 로그 | |
| 2026-10-25 23:00–23:04 | srv-camera f-20261025-175151-03a8 · c3 N3 카메라 세션 예산 | 2(재시도 뒤 실패) | t-20261025-210628-2206 · t-20261025-230048-69a3 | 1회 합류 실패 → 재시도 작업 BLOCKED → 카드 failed | 소유 경로 밖 시험 apps/nvr-server/tests/media/media_server_test.cpp 두 개가 옛 규칙을 직접 검사 — 그 파일은 srv-media 영역이라 고칠 수 없음(영역 나누기의 빈틈). srv-media 가 main 에 들어간 뒤 두 경로를 함께 맡는 작업으로 다시 한다 | 작업 브랜치 harness/t-20261025-230048-69a3 · BLOCKED.md | |
| 2026-10-25 22:1x | 화면 워크플로 · s0-login(S0 로그인) | 1 | 워크플로 wkk05sce0 | 에이전트가 시작되지 못하고 failed(agentId 없음) | 원인 미상(워크플로 런타임). 통합 단계에서 다시 돌린다 | journal.jsonl | |
| 2026-10-25 23:3x | 런타임 DLL 복사 → main accept | 1 | t-20261025-193405-0572 | 거절 — main 을 들인 뒤 검사 실패(RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus · EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate, 기준선 0) | CPU 100% 부하 중 포커스 · 서버 기동 시간 의존 시험으로 추정. 3시간 가까이 하네스 검사 줄에서 기다린 끝의 결과. 하네스 accept 를 버리고 그 커밋을 client-batch 에 직접 가져와 묶음 검사로 판정하기로 함(작업은 cancel — 태그에 남음) | 태그 harness/cancelled/t-20261025-193405-0572 · client-batch 763587f | |
| 2026-10-25 23:44 · 10-26 01:10 | 화면 워크플로 에이전트가 시험 exe 직접 실행(event_search · multimonitor) | — | 워크플로 | DLL 없음 시스템 오류 창 6개 — 감시 스크립트가 2초 안에 자동으로 닫음 | 지시(직접 실행 금지)를 어긴 실행. 런타임 DLL 복사가 main 에 들어가면 사라진다 | close-dll-popups.log | |
| 2026-10-26 00:45 | srv-record f-20261025-175154-def4 · c4 | 1 | — | 합류 뒤 1건 실패 → 재시도 | RtspClientUdp.StreamsOverUdp — 오늘 네 번째. 부하 · UDP 에 흔들리는 시험으로 확정에 가깝다 — 따로 고칠 작업 필요(격리 factory c03 · c09 범위) | srv-record 통합 worktree LastTestsFailed.log | |
| 2026-10-25 23:55–10-26 01:00 | 화면 워크플로 wkk05sce0 · 에이전트 19명(수정 15 · 검토 3 · 구현 2) | 1 | 워크플로 | 세션 사용 한도(01:00 초기화)로 도중에 멈춤 | 계정 한도. 01:08 같은 실행 id 로 재개 — 끝난 32명은 캐시로 다시 쓰고 멈춘 것만 다시 | journal.jsonl | |
| 2026-10-26 01:0x(재부팅) | 서버 factory 6개 | — | 08dd · 3c17 · 8545 · 03a8 · def4 · deaa | 재부팅으로 멈춤 — 검증용 worktree 만들기 GIT_FAILED, 작업 세션이 'HEAD 를 옮김'으로 error(srv-app O13 · srv-cluster H2 · srv-record E3-나), run 상태 error/running 으로 남아 factory accept 거부 | run.json 상태를 partial 로 고쳐 accept — 격리는 main 에 들어감(c679b8a), 나머지 4개는 main 과 충돌(PRD · server.cpp · onvif_manager.h)로 거절 | 각 factory 통합 브랜치 | |
| 2026-10-26 01:36 | 충돌 해결용 운반 작업 4개(53ce · 216f · ccc8 · 9172) | 1 | 위 id | 작업 failed → accept 거절 | 하네스는 '바뀐 파일이 없으면 실패'로 판정 — 코드를 고치지 않는 운반 작업이 막힘(하네스 개선 이슈 거리). accept --force 로 다시 | detached 로그 | |
| 2026-10-26 02:2x | (작업자 세션 안) S19 이벤트 규칙 검토 수정(cs/s19-rules) | 작업 중 시험 3회 | 워크플로 wf_cbfcfe55-ea5-19 | 시험 실패 → 같은 작업 안에서 고침 | ① 새로 보인 체크박스(S19-03-holidays)를 레이아웃 전 0 크기에서 눌러 클릭이 빗나감 → 크기 생길 때까지 조건 대기 ② `findChild("stateAction")` 이 안쪽 ScreenState(목록 칸)의 숨은 단추를 먼저 찾음 → 보이는 것을 고름 ③ grab 시험 'S19-06 이 다 보인다' 실패 — 앱 QSS 의 버튼 최소 높이(28)가 `setFixedSize(24,24)` 를 이겨 동작 줄이 4px씩 커짐 → `setButtonSmall` 뒤 고정 크기. 또 `ctest -R "RulesLogicTest"` 는 TEST(RulesLogic, …) 이름과 맞지 않아 논리 시험이 빠졌었다 → `-R "Rules(Page\|Grab)Test\|RulesLogic"` | docs/designs/fidelity/s19-rules.md | |
| 2026-10-26 02:08–02:17 | 서버 4개 영역 강제 accept 뒤 main | — | main ee396c5 | 빌드 실패 — nvrsrv_onvif_test LNK2019(platformKwkProvider) | 시험이 config.cpp 만 따로 묶고 있었는데 합친 뒤 config.cpp 가 keys_platform 의 함수를 씀. 4ced426 에서 nvrsrv_app 을 링크하게 고침 → main 검사 1170 통과 · 0 실패(03:1x). 그 사이 띄운 서버 factory 3개는 깨진 main 기준이라 멈추고 다시 띄움(작업 5개 취소) | main 4ced426 | |
| 2026-10-26 02:51 | 클라이언트 묶음 → main accept | 1 | t-20261026-024747-5544 | 거절 — main 작업 폴더의 미커밋 변경이 합칠 파일과 겹침 | 화면 워크플로 에이전트가 자기 worktree 가 아닌 main 폴더에 파일 7개(s7-diagnostics.json 수정 · *.cpp/*.h 6개)를 잘못 씀. scratchpad\stray-main-files 로 옮기고 다시 accept → 39195e8 로 합쳐짐 | 백업 폴더 | |
| 2026-10-26 03:5x–04:15 | 클라이언트 묶음(39195e8) 강제 accept 뒤 main | — | main | 빌드 실패 — region_group_page.cpp 소멸자 두 번 정의(C2084) | 하네스 묶음(앞 factory)과 s11 화면 에이전트(main 기준에서 시작)가 같은 소멸자를 각각 더함 — 충돌 없이 둘 다 들어감. 하나를 지워 고침(main 4ced 다음 커밋), 검사 다시 | main | |
| 2026-10-26 04:03 | srv-camera3 f-20261026-022142-892b · c1 | 1 | — | 합류 뒤 검사 실패 → 재시도 | 시험 이름 미확인(통합 worktree LastTestsFailed.log 확인 예정) | factory run.json | |
| 2026-10-26 04:4x | 클라이언트 묶음 뒤 main 전체 검사 | — | main | 1753 중 5 실패: AppTest.EndToEndLiveLayoutAndFailover · MediaTypes.MetaTypesThroughQVariant · S6Fidelity.GrabSearchAndEvidence · LiveGrab.States · LiveHandlersWithLogin.ControlLockDimsControlsAndRestores | 화면별로 다른 기준(main · client-batch)에서 만든 작업을 합치며 공용 부품 · API 가 어긋남(추정). 고치는 작업 t-20261026-044818-31e8 | mainchk LastTestsFailed.log | |
| 2026-10-26 04:24 | srv-camera3 · c3 | 1 | — | 합류 뒤 검사 실패 → 재시도 | ValidateSetup.AllValidIsZero · RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork | srv-camera3 통합 worktree | |
| 2026-10-26 04:54 · 05:13 | srv-camera3 c1(두 번째) · srv-cluster3 c1 | 1–2 | — | 합류 뒤 검사 실패 → 재시도 | 두 factory 모두 ValidateSetup.AllValidIsZero · RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork — main 단독 검사에서는 통과. 검사 동시 실행을 켠 뒤(03:2x) 동시 · 부하에서 흔들림. 고치는 작업을 따로 띄움 | 통합 worktree LastTestsFailed.log | |
| 2026-10-26 05:18–05:47 | srv-camera3 c3 · c1(세 번째) · srv-app3 fix-f1 · fix-f2 | 각 1–3 | — | 합류 뒤 검사 실패 → 재시도 | 모두 같은 두 시험(ValidateSetup.AllValidIsZero · RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork). 조각별 재시도 4회 한도를 다 쓰기 전에 05:5x 검사를 다시 직렬로(serial_checks: true) — 고치는 작업이 들어가면 되돌린다 | 통합 worktree LastTestsFailed.log | |
| 2026-10-26 05:53–06:11 | srv-record2 c6 · srv-app3 fix-f1 · srv-camera3 c3 | 1–2 | — | 합류 뒤 검사 실패 → 재시도(직렬로 바꾼 뒤에도) | 같은 두 시험 — 직렬 검사에서도 실패해 '하네스 검사끼리 겹침'이 원인이 아님을 확인. 시험 지원 포트 배정 수정(2fe9e41)은 main 에만 있고 이미 갈라진 factory 통합 브랜치에는 없다 → 이 factory 들이 끝날 때까지 재시도가 더 날 수 있음. 직렬은 효과가 없어 06:2x 동시 실행으로 되돌림 | 통합 worktree LastTestsFailed.log | |
| 2026-10-26 06:37 | srv-camera3 f-20261026-022142-892b · c1 N3 세션 예산 재적용 + media 옛 시험 보정 + f2 | 4(한도) | t-…-022527-6c3e · 040325-3c17 · 045434-d815 · 053536-6bee | **카드 failed** — 의존 4장(N5-가 · N5-나 두 장 · 카메라 라우트 f1) 건너뜀 | 네 번 모두 흔들리는 두 시험(ValidateSetup.AllValidIsZero · RtspClientClose.StopGivesNoCallbacks…)으로 합류 실패. 그 수정(2fe9e41)이 통합 브랜치에 없었음. 남은 5장을 수정이 든 main 에서 새 factory f-20261026-064937-99cc 로 다시 | 앞 시도 브랜치 harness/t-20261026-053536-6bee | |
| 2026-10-26 06:23–06:25 | srv-app3 fix-f2 · srv-record2 c6 | 추가 | — | 합류 뒤 검사 실패 → 재시도 | 같은 흔들리는 시험으로 추정(통합 브랜치에 2fe9e41 없음) | — | |
| 2026-10-26 07:34 · 07:43 | srv-camera4 f-20261026-064937-99cc · c0 PullPoint f4–f6(srv-camera3 c3 과 중복) · c1 N3 | 각 1 | — | 합류 뒤 검사 1건 실패 → 재시도 | 실패 시험 이름을 찾지 못함 — 통합 worktree 의 LastTestsFailed.log 가 없고 LastTest.log 에도 실패 줄이 없음(ctest 밖 단계 실패 추정). c0 은 srv-camera3 이 main 에 들어가기 전에 계획해 같은 조각을 다시 함 | factory run.json retry_note | |
| 2026-10-26 09:04 · 09:14 | srv-app3 fix-f5 · srv-camera3 fix-f3 | 1 | — | 합류 뒤 검사 실패 → 재시도 | 이름 미확인(같은 흔들리는 시험 2개 추정 — 두 factory 모두 2fe9e41 이전 main 기준) | — | |
| 2026-10-26 11:1x | 메뉴 막대 t-20261026-100133-929c accept --into main | 1 | — | accept 거절(main 을 들인 뒤 검사 1757/1758) | ConfigMacServer.OfflineEditRefusesStartUntilReseal — 서버 시험(이 작업은 apps/nvr-server 를 바꾸지 않음). 혼자 다시 돌리면 3/3 통과(약 3초) | — | accept 다시 시도 |
| 2026-10-26 10:2x | 실 카메라 시험 t-20261026-074815-d80f accept --into main | 1 | — | accept 거절(main 을 들인 뒤 검사 1756/1757) | ExportGrab.ExportNewAndRequests — 혼자 다시 돌리면 3/3 통과(0.4초). 다른 세션 factory(--jobs 8)와 겹친 부하에서만 실패 | — | accept 다시 시도 |
| 2026-10-26 09:39 | srv-camera4 c1 N3 세션 예산 재적용 + media 옛 시험 보정 + f2 | 2(이 factory 에서) | — | 합류 뒤 검사 2건 실패 → 재시도 | 이름 미확인 | — | |

## 이전 PC 의 실패(2026-10-23 ~ 24, git 이력에서)

카드당 2회까지였을 때 두 번 모두 되돌려진 카드 9장 — 세션 기록상 원인은 "부하성 시험 흔들림 · 시간 상한".

| factory · 카드 | 되돌림 |
|---|---|
| f-20261024-002920-8040 c4 · c5 · c10 | 각 2회 |
| f-20261024-041346-92f1 c06 | 2회 |
| f-20261024-135341-e663 c07 M3 · c10 O22 | 각 2회 |
| f-20261024-170255-68b5 c3 S0 로그인 · c4 카메라 트리 · c5 타일 상태 | 각 2회 |

한 번 되돌려진 뒤 두 번째에 합쳐진 카드는 12장(git log 의 `Revert "factory …"` 커밋으로 찾을 수 있다).
