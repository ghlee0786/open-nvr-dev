# 결정 기록 — c04 (b) 클라이언트 시험 지원 · E2E 드라이버 입력 경로

## 1. 가짜 서버의 포트 고르기를 어디에 둘까
- options: (a) FakeHttpServer · FakeMediaServer 에 각자 재시도 루프 / (b) support/qt_test_util 에 `listenLocal(QTcpServer&, quint16 port = 0)` 하나를 두고 둘이(그리고 tls_test 의 QSslServer 도) 쓴다 / (c) `nvr::test::slots::processAllocator().take()` 를 직접 부른다
- chosen: (b), 포트는 목표대로 `nvr::test::allocatePort()` 로 고른다(bind 실패 시 다음 포트로 5번까지)
- why: pattern: reuse — 같은 규칙을 세 곳에 복사하지 않는다. allocatePort 를 슬롯 블록 포트로 바꾸는 것은 c03 의 몫이고(그 worktree 에서 `allocatePort() { return slots::processAllocator().take(1); }` 확인), 목표 문구도 allocatePort 를 쓰라고 한다.
- effect: c03 이 합쳐지기 전 이 브랜치만으로는 allocatePort 가 아직 bind(0) 방식이라 포트가 슬롯 블록 범위가 아니다. 그래서 할당 시험(tests/net/fake_server_port_test.cpp)은 슬롯 범위 대신 '닫은 포트가 다시 할당되지 않는다 · restart 는 같은 포트 · 정한 포트는 그대로' 를 단언한다(범위는 c02/c03 의 port_slot 시험이 본다). 범위까지 단언하려면 c03 이 합쳐진 뒤 이 시험에 `(port - 20000) % 400 >= 100` 을 더하면 된다.

## 2. E2E 드라이버의 끌기(drag) — SendInput 대신 무엇으로
- options: (a) 늘 QTest 누르기 · 움직이기 · 놓기만 / (b) QDrag 를 쓰는 원천(카메라가 있는 타일 · 끌기를 켠 항목 보기)은 원천이 만들 MIME 을 드라이버가 만들어 놓을 곳에 QDragEnter/Move/Drop 이벤트를 직접 보내고, 그 밖(그리드 편집기 칸 고르기)은 (a) / (c) 끌기를 의도(intent)로
- chosen: (b)
- why: pattern: broad · follow-recommended — Windows 의 QDrag::exec 는 OLE 루프가 실제 마우스만 따라 합성 이벤트로는 움직이지 않으므로 (a) 만으로는 카메라 트리 → 그리드 같은 끌어 놓기가 깨진다. (c) 는 화면 코드(이 카드 밖)를 고쳐야 한다. (b) 는 드라이버 안에서 끝나고 OS 입력 · 포커스가 필요 없다.
- effect: `native_drag_win.cpp` · `native_drag_linux.cpp` 를 지웠다. drag 응답의 `native` 는 늘 false, MIME 경로면 `drop: true` 가 더 붙는다. 같은 보기 안의 InternalMove(QDropEvent::source() 를 보는 것)는 이 경로로 흉내 낼 수 없다 — 지금 그런 시나리오는 없다.
- 다른 카드에 필요한 변경: `apps/nvr-client/e2e/README.md`(c06 소유)의 drag 설명("Windows 실제 창에서는 실제 마우스(SendInput)로 … 응답 native", "끌기는 실제 마우스를 움직인다 · 도는 동안 마우스 · 키보드를 건드리지 않는다")을 "위젯에 직접 보내는 Qt 이벤트 · QDrag 원천은 MIME 을 놓을 곳에 직접 놓는다 · 응답 drop" 으로, 시나리오 필드 표에 `needs_focus` 와 `${sim_camera_port_<k>}` 를 더해야 한다.

## 3. 창 단축키를 쓰는 시나리오 — 단축키를 의도로 바꿀까, needs_focus 로 둘까
- options: (a) 단축키 단계를 invoke 의도로 바꾼다 / (b) 단축키는 그대로 두고 "needs_focus": true / (c) 드라이버가 키를 보내기 직전 QApplication::setActiveWindow 로 Qt 의 활성 창만 바꾼다
- chosen: (b) — s1-live-events(Ctrl+E) · s1-live-tab-undo(Ctrl+W) · s3-arrange(Ctrl+Shift+W) · s4-playback · s4-sync(Ctrl+Shift+P) · s6-event-search · s21-evidence(Ctrl+Shift+E)
- why: pattern: follow-recommended — 목표가 "창 단축키 · QShortcut 처럼 활성 창이 있어야 하는 것을 쓰는 시나리오만 needs_focus" 라고 정했다. 이 단축키들은 모두 ActionRegistry 의 QAction(WindowShortcut · ApplicationShortcut)이라 QShortcutMap 이 Qt 의 활성 창을 본다. 시나리오 설명이 단축키 자체를 확인한다고 적고 있고("Ctrl+E 로 다시 열림", "Ctrl+Shift+W 로 열기"), 작업 공간 전환 의도는 등록돼 있지 않아 (a) 는 화면 코드(카드 밖)를 고쳐야 한다. (c) 는 Qt 6.5 부터 폐기된 API 이다.
- effect: 나머지 14개 시나리오는 잠금 없이 동시에 돌 수 있다. 그리드 편집기(S2) · 창 배치(S3) 의 Esc · Ctrl+Z · Ctrl+M · Ctrl+Return 은 위젯 keyPressEvent(+ ShortcutOverride)라 포커스 없이 동작해 needs_focus 가 아니다. 작업 공간 전환 의도가 생기면 s4 · s6 · s21 의 Ctrl+Shift+P/E 단계를 invoke 로 바꾸고 needs_focus 를 뺄 수 있다.

## 4. NVR_CLIENT_DATA_DIR 를 시험마다 늘 임시 폴더로
- options: (a) 시험 파일마다 tempDataDir() 를 부르게 고친다 / (b) 공용 main(qt_gtest_main.cpp)이 시작할 때 한 번 부른다
- chosen: (b)
- why: pattern: reuse · speed — tempDataDir() 를 부르지 않던 시험 파일(actions · layout · media · video · *_logic 등)은 appDataDir() 가 %LOCALAPPDATA%\nvr-client 로 떨어져 동시에 도는 시험 프로세스끼리 같은 폴더를 썼다. 한 줄로 모든 시험 exe 가 프로세스별 임시 폴더를 갖는다. 시험이 스스로 tempDataDir() 를 다시 부르면 그 폴더가 앞선다(기존 동작 그대로).
- effect: 사용자 폴더를 건드리는 시험이 없어진다. 실제 기본 경로를 보려는 시험은 qunsetenv 로 지우고 보면 된다(지금은 없다).

## 5. gtest 목록 조회(DISCOVERY) 시간 초과 — 이 카드 밖, 바꿔야 할 곳 기록
- options: (a) 그대로 두고 다시 돌린다 / (b) gtest_discover_tests 에 `DISCOVERY_TIMEOUT 60` 을 준다(cmake/NvrGlob.cmake · apps/nvr-server/CMakeLists.txt · apps/nvr-client/CMakeLists.txt · libs/*/tests/CMakeLists.txt · tests/*/CMakeLists.txt)
- chosen: (a) 이 카드에서는. (b) 는 쓸 수 있는 경로 밖이라 여기 적는다.
- why: pattern: verify · record — 여러 worktree 가 동시에 빌드 · 시험을 돌리면 시험 exe 시작(목록 조회)만 3초를 넘어 기본 5초 상한에 걸리고, 그러면 ctest 가 시험을 하나도 돌리지 않고 exit 8 로 끝난다. serial_checks 를 끄는 목표(동시 실행)와 정면으로 부딪친다.
- effect: 다른 카드(빌드 설정 소유)가 모든 gtest_discover_tests 에 `DISCOVERY_TIMEOUT 60` 을 더하면 된다. 시험 자체의 상한(TIMEOUT 300)은 그대로.
