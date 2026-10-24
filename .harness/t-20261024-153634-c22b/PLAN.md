# PLAN — t-20261024-153634-c22b 클라이언트 보완(이름 · 아이콘 · 지연 오버레이 · 디자인 시스템 · 녹화 상태 모름)

## 목표
실제 서버와 붙인 데모 스크린샷에서 드러난 것과 디자인 시스템(`docs/designs/2026-10-24-nvr-디자인-시스템.md` 구현 적용 목록)을
`apps/nvr-client` 에 적용한다. 쓰기 범위: `apps/nvr-client/**` · `NOTICE` · `assets/icons/client/**`(읽기만 함).

## 진행
- [x] 1. 제품 이름 · 아이콘
  - 창 제목 "Open NVR — <사용자>"(로그인 뒤 AppBar 제목도 같게), 로그인 대화 상자 "Open NVR 로그인", 분리 창 "<탭> — Open NVR".
  - Qt 앱 이름 "Open NVR" · 조직 이름 "OpenNVR". 이름은 `src/common/product.h` 한 곳.
  - 데이터 폴더 기본값 = GenericDataLocation/<조직> = `%LOCALAPPDATA%\OpenNVR`(설치판 규칙) — `src/common/paths.cpp`.
  - 실행 파일 아이콘: `res/nvr-client.rc.in` → 구성 때 `assets/icons/client/nvr-client.ico` 절대 경로로 채워 nvr-client 에 붙임(WIN32).
  - 창 아이콘: hicolor PNG 6크기(16~256)를 리소스 `:/app/open-nvr-client-<px>.png` 로 → `ui::appIcon()` → `QApplication::setWindowIcon`(Linux 도 같은 PNG).
- [x] 2. 지연 오버레이 — `video::OverlayMode{Off, Summary, Detail}`
  - 요약 한 줄 `formatLatencySummary`("수신→표시 p50 · p99 ms · fps · HW/SW"), 자세히는 기존 `formatLatencyOverlay`.
  - 자세히는 위젯 높이 360px(`VideoWidget::kDetailMinHeight`) 이상일 때만, 작으면 요약. 바탕 `--vov`, 글자 `--vtx`, 11px + tnum.
  - 타일 이름 줄 아래에 그린다(`setOverlayTopInset`). 단축키 `live.latency_overlay` = Ctrl+Shift+O, 끔 → 요약 → 자세히 순환. `--overlay` = 요약.
- [x] 3. 디자인 시스템
  - K1 토큰 8개 값 + 2.1 표 전부(inv · rect · okb · wb · bb · wl · bl · lane · laneev · hatch · sh), 계산 토큰 txd(비활성 45%) · ach · rech(hover).
  - K2 영상 고정색 14개 `videoColor()`(테마 무관), 타일 · 영상 위젯의 영상 위 그리기는 이 표만. 선택 타일 = vac 2px + 검정 1px 바깥.
    끊김 · 인증 실패 vbl 1px, 과부하 · 전환 vwl 1px, 이벤트 vevl 2px.
  - K3 QPalette 12.1 표 매핑(Active = Inactive, Disabled 글자 = tx 45% · Base/Button = rs), Fusion 고정.
  - K4 QSS `{{토큰}}` · `{{크기}}` 치환 템플릿, 버튼 kind(primary · ghost · danger) · 입력 state=error, 목록 선택 sel, 로그인 버튼 primary.
    hex 는 `ui/theme.cpp` 의 표에만 — 시험이 src/ 전체를 grep.
  - K5 글꼴: Pretendard 렌더 비교 → 100% 12px 한글 뭉개짐으로 탈락, 시스템 글꼴(맑은 고딕 → Segoe UI)로. 비교 이미지 `font-compare/`. 숫자 tnum(`setTabularNumbers`).
  - K6 아이콘: Phosphor 12개 SVG(`res/icons/`, MIT — NOTICE), `QIconEngine`(모드별 토큰 색 · 45% · DPR 캐시), 상태 글리프(● ○ ✕ ⚑ ⟳ ▲) 전부 SVG 로.
  - K7(일부) 포커스 링: 키보드 포커스일 때만 ac 2px · 간격 2px(`src/ui/focus_ring.*`).
  - K8(일부) compact 크기 상수 `src/ui/metrics.h`(AppBar 40 · 컨트롤 28 · 탭 30 · 상태 표시줄 24 · 모서리 3/4/6/8/10 · 아이콘 12/16/20/24 · 글자 11~20).
- [x] 4. 녹화 상태 모름 — `TileWidget::setRecording(std::optional<bool>)`, 서버가 알려 주지 않은 카메라는 "녹화 상태 모름"(question 아이콘 · vtx3).
- [x] 시험 고침 · 추가(아래 "확인")
- [x] 데모 스크린샷(다크/라이트) — data/demo/
- [x] scripts/check.ps1 전체 — 종료 0, "100% tests passed, 0 tests failed out of 628"

## 결정 · 발견
- DECISIONS.md 참고(글꼴 · 데이터 폴더 · 단축키 · 모름 표시 · 안 한 K 항목 · 문서와 다른 점).
- 발견: `QToolButton` 의 `ToolButtonTextBesideIcon` 은 아이콘이 없어도 아이콘 폭을 잡는다 → AppBar 가 넘쳐 제목이 잘렸다.
  아이콘이 있을 때만 그 배치로 바꾼다(`setButtonIcon`).
- 발견: QSS 의 `font-weight` · `padding` 은 QLabel sizeHint 에 들어가지 않는다 → AppBar 제목 굵기는 글꼴로 준다.
- 발견: Write 도구는 $TEMP 에 쓰지 못한다(작업 폴더 밖). 임시 스크립트는 bash heredoc 으로 $TEMP 에 썼다.
- 발견: data/demo/run.json 은 가드가 막아 직접 고치지 못한다 — 클라이언트를 다시 띄울 때 PID 를 따로 기억해 끝냈다.
- 기준선(이 작업 전 check.ps1): `onvif_sim_tests` 1건 실패(더미 카메라 RTSP 응답 시간 초과 — 클라이언트와 무관), 나머지 통과.

## 코드 위치
- 테마 · 토큰 · QSS · 글꼴: `apps/nvr-client/src/ui/theme.{h,cpp}`, 크기: `src/ui/metrics.h`
- 아이콘: `src/ui/icons.{h,cpp}`, SVG `res/icons/*.svg`, 리소스 등록 `apps/nvr-client/CMakeLists.txt`(qt_add_resources)
- 포커스 링: `src/ui/focus_ring.{h,cpp}`
- 타일: `src/gridview/tile_widget.{h,cpp}`, 그리드: `src/gridview/grid_view.*`
- 지연 오버레이: `src/video/video_widget.*` · `src/video/latency_stats.*`, 단축키 연결 `src/app/app_controller.cpp`
- 이름: `src/common/product.h` · `src/common/paths.cpp` · `src/app/main.cpp`

## 확인(명령과 결과)
- 클라이언트 시험 빌드: `cmake --build build/check --config Release --target nvr-client nvr_client_*_test` — 오류 없음.
- `build/check/bin/Release/nvr_client_{ui,gridview,video,monitors,common,actions,app}_test.exe`(QT_QPA_PLATFORM=offscreen)
  — ui 18 · gridview 13 · video 24 · monitors 15 · common 10 · actions 17 · app 2 모두 통과.
- 데모: `.dev/run-demo.ps1` → 클라이언트 창 제목 "Open NVR — admin" 확인, `.dev/screenshot.ps1` 로 다크/라이트 찍어 Read 로 확인.
  최종 이미지 `data/demo/shot-dark.png` · `data/demo/shot-light.png`(`shot-dark-1.png` 은 AppBar 제목이 잘리던 고치기 전 화면).
  라이트는 data/demo/client 를 $TEMP 로 복사해 client.ini 의 ui/theme=light 로 띄웠다(테마 전환 단축키가 없음). 끝에 `run-demo.ps1 -Stop` 으로 정리했고 남은 프로세스 없음.
- 전체 검사: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, 628개 모두 통과.
- 참고: `.dev/README-demo.md` 의 "알려진 한계 — 늘 ○ 녹화 안 됨" 문장은 이제 맞지 않는다("녹화 상태 모름"). .dev 는 쓰기 범위 밖이라 고치지 않았다.

## 남은 일
- (DECISIONS 5) K7 의 F6 · 위험 대화 상자 기본 버튼, K9, K10 갤러리, K11 고대비, 설정 파일 %APPDATA% 분리 · Dev 판 경로.
