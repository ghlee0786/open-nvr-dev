# PLAN — c04 (b) 클라이언트 시험 지원 · E2E 드라이버 입력 경로 (두 번째 시도 t-20261025-211656-6fbe)

## 이번 시도에서 한 일
- 첫 시도(t-20261025-181400-14f1, 커밋 424af5a)는 통합 브랜치에서 check.ps1 이 exit 8(ctest 실패 1건)로 되돌려졌다(1d42408). 로그는
  잘려 어떤 시험인지 남지 않았다. 그 변경(apps/ 아래 전부)을 `git diff c8ffd14 424af5a -- apps/` 로 그대로 다시 적용했다.
- c03 이 합쳐져 allocatePort 가 슬롯 블록 포트가 됐으므로 fake_server_port_test 에 슬롯 블록 범위 단언(inSlotBlock)을 더했다.
  support/port_slot.h 는 이름공간 `nvr::test::slots` 가 Qt 의 `slots` 매크로와 부딪쳐 Qt 시험에서 include 하면 빌드가 깨진다
  (error C2589) — 그래서 계약 1 의 수치(20000 · 400 · 50 · 100)를 시험 안에 직접 쓴다.
- 이번 PC 에서 본 실패: check2 에서 ctest 가 시험을 돌리기도 전에 `nvrcore_test` 의 gtest_discover_tests(목록 조회 5초 상한)
  시간 초과로 멈췄다(Errors while running CTest, exit 8). 동시에 다른 worktree 빌드가 돌아 CPU 60% · cl/ctest/msbuild 31개였고
  `nvrcore_test.exe --gtest_list_tests` 만으로 3.2초. 이 카드의 경로 밖(libs/nvrcore · cmake) — DECISIONS 5.

- 이번 시도의 검증(명령 · 결과):
  - check1: 빌드 실패(fake_server_port_test 에서 port_slot.h include → C2589) → 위처럼 고침.
  - check2: exit 8 — ctest 가 nvrcore_test 목록 조회 5초 시간 초과로 시험 시작 전에 멈춤(부하 · 카드 밖, DECISIONS 5).
  - check3: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 1006`
    (FakeServerPort.* 3건 · DriverTest.DragFromItemViewDropsItsMimeOnTarget · DriverTest.CommandsWorkWhileAnotherWindowIsActive 통과).
  - 클라이언트 묶음 -j 4 두 번: `ctest -N --show-only=json-v1` 에서 명령이 `nvr_client_*` 인 시험 426건을 골라
    `ctest --test-dir build/check -C Release --timeout 300 -j 4 -I 0,0,0,<번호들>`(PATH 에 nvr-deps ffmpeg · Qt bin,
    QT_QPA_PLATFORM=offscreen) → 1회차 · 2회차 모두 `100% tests passed, 0 tests failed out of 426`.
- 통합 브랜치에서 실패했던 1건은 로그가 남지 않아 특정하지 못했다. 같은 코드로 이 PC 에서 전체 · 동시 실행 모두 통과했고, 본 실패는
  목록 조회 시간 초과(부하)뿐이다 — 통합 때도 같은 원인이었을 가능성이 크다(DECISIONS 5 의 DISCOVERY_TIMEOUT 이 근본 처방).

## 첫 시도의 기록(아래는 그대로)

factory f-20261025-152126-deaa 의 카드 c04. 계약 원문은 `.git/harness/factory/f-20261025-152126-deaa/run.json` 의 `plan.contracts`(계약 1 포트 슬롯 · 7 E2E).
쓸 수 있는 경로: apps/nvr-client/tests/{support,actions,e2e,e2e_driver,gridview,kit,layout,media,monitors,net,screens_*,sysmon,timeline,ui,video}/** · apps/nvr-client/src/e2e/** · apps/nvr-client/e2e/scenarios/**.

## 목표
1. 가짜 서버(FakeHttpServer · FakeMediaServer)의 listen() 기본(port 0)을 nvr::test::allocatePort() 포트에 bind(실패 시 다음 포트로 재시도)로. restart · '죽은 포트' 시험 · 실서버 종단 시험도 슬롯 블록 포트 · TempDir.
2. 고정 경로 캐시 파일을 동시 실행에 안전하게. NVR_CLIENT_DATA_DIR 늘 임시 폴더.
3. E2E 드라이버에서 OS 입력 · 실제 포커스 · 활성 창 의존을 없앤다. 못 바꾸는 창 단축키 시나리오만 "needs_focus": true.
4. 시나리오 고정 포트 → 계약 7 변수.
5. 시험: 다른 창이 활성일 때 드라이버 동작 · support 할당 시험.
6. 완료: check.ps1 종료 0 + `ctest -R nvr_client -j 4` 두 번 실패 0.

## 진행
- [x] support/qt_test_util: `listenLocal(QTcpServer&, quint16 port = 0)` — port 0 이면 allocatePort 포트로 bind, 실패하면 다음 포트(5번). FakeHttpServer::listen · FakeMediaServer::listen · net/tls_test 의 QSslServer 가 쓴다. restart() 는 기존대로 listen(port_) — 같은 포트.
  - '죽은 포트'(net_test 의 dead: listen → close)는 이제 블록 포트라 다른 프로세스의 OS 임의 포트가 그 자리를 차지하지 않는다(c03 합류 뒤 allocatePort 가 블록 잠금 포트).
- [x] support/qt_gtest_main: 시작할 때 tempDataDir() — 모든 시험 exe 가 프로세스별 임시 NVR_CLIENT_DATA_DIR.
- [x] sample_video: 확인만 — 캐시는 프로세스 안 map 이고 인코딩 출력은 TempDir(고정 경로 없음). 바꿀 것 없음.
- [x] tests 안 고정 경로 · 고정 포트 확인: `tempPath()` · `temp_directory_path` 고정 이름 없음. 시험의 "tcp://127.0.0.1:7555" · 7601~7603 · "nvr://127.0.0.1:1" 은 연결하지 않는 문자열 값(주소 파싱 · 저장 확인용)이라 그대로.
- [x] e2e/real_server_test: ServerProcess 가 이미 allocatePort(REST · Media) + TempDir(설정 · data_dir) — peer_port 도 allocatePort 로 준다(지금 서버는 peer 리스너를 열지 않지만 판의 고정 기본값이 설정에 남지 않게).
- [x] src/e2e 드라이버:
  - native_drag_win.cpp(SendInput) · native_drag_linux.cpp 삭제, doDrag 의 raise() · activateWindow() 삭제.
  - QDrag 원천(카메라 있는 TileWidget · dragEnabled 항목 보기)은 MIME 을 만들어 놓을 곳(acceptDrops 인 첫 조상)에 QDragEnter/Move/Drop 직접 전송. 그 밖은 QTest 누르기 → (누른 채) 움직이기 → 놓기. QTest::mouseMove(QWidget*) 는 단추를 안 누르면 QCursor::setPos 를 쓰므로(Qt 6.8 qtestmouse.h) 누른 뒤에만 움직인다.
  - keyTarget: QApplication::focusWidget · activeWindow 대신 Qt 팝업/모달 스택 → 주 창의 focusWidget() → 주 창. mainWindow(): 보이는 QMainWindow → 보이는 첫 최상위 창(activeWindow 안 씀).
- [x] 시나리오: s9-probe 의 18081 → `${sim_camera_port_1}`(cam01 = 카메라 1). 단축키 시나리오 7개에 "needs_focus": true(DECISIONS 3).
- [x] 시험: e2e_driver_test 에 `CommandsWorkWhileAnotherWindowIsActive`(다른 창을 활성으로 두고 click · type · key · 이름 없는 type/key · drag, 끝에 활성 창이 그대로인지) · `DragFromItemViewDropsItsMimeOnTarget`. tests/net/fake_server_port_test.cpp(할당 시험 3개).
- [x] 빌드 · 시험 실행(아래 '검증')

## 검증(명령 · 결과)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 1004`(Disabled 5건은 원래 꺼진 자식 프로세스용 시험).
  - 새 시험 모두 통과: DriverTest.DragFromItemViewDropsItsMimeOnTarget · DriverTest.CommandsWorkWhileAnotherWindowIsActive · FakeServerPort.{ClosedPortIsNotReallocatedAndRestartReopensIt, MediaAndHttpServersGetDistinctPorts, ExplicitPortIsUsedAsIs}. RealServer.LoginLayoutAndLiveVideoFromServerProcess · Session.*(dead 포트) 통과.
- 클라이언트 시험 묶음 -j 4 두 번: ctest 시험 이름은 gtest 이름이라 `ctest -R nvr_client` 는 0건에 맞는다. 그래서 `ctest -N --show-only=json-v1` 에서 명령이 `nvr_client_*` exe 인 시험(426건)을 골라 `ctest -C Release --timeout 300 -j 4 -I 0,0,0,<번호들>` 로 돌렸다(PATH 에 nvr-deps Qt · ffmpeg bin, QT_QPA_PLATFORM=offscreen — check.ps1 과 같은 환경). 1회차 `100% tests passed, 0 tests failed out of 426`, 2회차 같은 결과.
- 주의: Git Bash 에서 PATH 없이 시험 exe · ctest 를 바로 돌리면 Qt DLL 을 못 찾아 출력 없이 300초 시간 초과로 보인다(코드 문제가 아님 — 위 환경으로 돌린다).

## 남은 일 · 다른 카드에 넘길 것
- apps/nvr-client/e2e/README.md(c06): drag 설명 · needs_focus · ${sim_camera_port_<k>} 반영(DECISIONS 2).
- scripts/e2e.ps1(c06): ${sim_camera_port_<k>} 치환과 needs_focus 시나리오만 Enter-NvrDesktopLock 안에서(계약 7).
- c03 합류 뒤 allocatePort 가 슬롯 블록 포트가 된다 — 그때 fake_server_port_test 에 범위 단언을 더할 수 있다(DECISIONS 1).
