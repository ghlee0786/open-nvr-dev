# 공용 부품(C-AppBar · C-Help · C-Tokens · 타일 T0–T13 · K1–K11) — 대조 기록

카드 `shared`(브랜치 `cs/shared`, 기준 `client-batch` e27a3c7). 앞 작업 c1(`.harness/t-20261025-212748-311d`)이 하다 멈춘
공용 부품 대조를 254b228 에서 이었고, 그 뒤 독립 검토가 찾은 차이(그림자 · 글자 크기 · 타일 표기 · 보드 ? · 비교 그림 ·
Help.toggle 닫기 · closeRes 시험 · 고정 대기)를 이 판에서 고쳤다. c1 결정 6([자세히] 펼침)은 캔버스 DCLogic 에 맞춰 뒤집었다(아래 3절).

## 1. 기준

| 보드 | canvas.json 제목 | 캔버스 크기 | 클라이언트 그림(만든 곳) |
|---|---|---|---|
| AppBar.dc.html | AppBar — 리소스 배지 · 테마 전환 · 메뉴 · 작업 공간 | 1440×72 | `tests/ui/gallery_test.cpp` `GrabBoardsForCanvasCompare` → `appbar-dark.png` |
| AppBar.dc.html `{"res":true}` | (같은 보드 · 리소스 팝업 연 상태) | 1440×300 | 같은 시험 → `appbar-res-dark.png`(바 + 팝업을 같은 자리에) |
| Tile.dc.html | 카메라 타일 · 상태 표기 규칙(T0–T13) | 1440×1300 | `tests/gridview/grid_view_test.cpp` `StateGalleryCoversEveryState`(NVR_TILE_GALLERY) → `tile-gallery.png` |
| Help.dc.html `{"open":true}` | Help — ? 도움말 팝업 | 340×260 | `gallery_test.cpp` → `help-dark.png`(캔버스 기본값: 제목 "도움말" · detail 없음 · 흰 페이지 왼쪽 위) |
| Tokens.dc.html | 테마 토큰 — 다크 · 라이트 | 1440×1200 | `gallery_test.cpp` → `tokens.png`(위젯 갤러리 다크 · 라이트 + 영상 고정색 띠) |
| Main.dc.html 아래 줄 | (S1-16 상태 표시줄 — 보드 안의 한 줄) | 1440×27 잘라냄 | `gallery_test.cpp` → `statusbar-dark.png`(MainWindow 상태 표시줄, 캔버스와 같은 항목 글) |

- 문서: 설계 문서 "공통 규칙 · 공용 컴포넌트 · 카메라 타일 상태 T0–T13", 디자인 시스템 2–12절 · 구현 적용 목록 K1–K11.
- 그리기: `QT_QPA_PLATFORM=offscreen` · `QT_QPA_FONTDIR=C:/Windows/Fonts`(없으면 한글이 네모) · `NVR_GRAB_DIR=<폴더>` 로
  `ctest -R "^WidgetGalleryTest\."`, 타일은 `NVR_TILE_GALLERY=<폴더>` 로 `ctest -R "^GridViewTest\.StateGalleryCoversEveryState"`.
  그 PNG 로 `scripts/e2e-compare.ps1 -Board <보드> -Client <png>`(Help 는 `-State '{"open":true}'`, 리소스 팝업은
  `-Board AppBar -State '{"res":true}'`). 상태 표시줄은 `-Board Main`(클라이언트 없이)으로 캔버스만 그려 y 837–864 띠를 잘라
  클라이언트 띠와 위아래로 붙였다(`StatusBar-after.png`).

## 2. 핸들러 대조표(DCLogic)

| 보드 | 핸들러 · 상태 | 캔버스에서 바뀌는 것 | 클라이언트 | 구현 | 확인한 시험 |
|---|---|---|---|---|---|
| AppBar | `toggleScope` | scope pc ⇄ srv, 버튼 글 "이 PC ⇄" ↔ "서버 ⇄", 배지 값 범위 | `scopeToggle` 클릭 → `setScope` · `resourceScopeChanged` | 있음 | FidelityTest.ResourceDotsAndScopeToggle · ShellTest.ScopeSwitchShowsRememberedSnapshot |
| AppBar | `b.open`(배지 5개) | res=true → 리소스 팝업 | `badge<Kind>` 클릭 → `showDetail` → `resourcePopup` | 있음 | ShellTest.BadgeClickShowsDetailItems |
| AppBar | `scopePc` · `scopeSrv` | 팝업 안 세그먼트 · 범위 | `scopeThisPc` · `scopeServer`("서버 NODE-A" — `setServerName`) | 있음 | FidelityTest.ResourceDotsAndScopeToggle · ShellTest.BadgeShowsShortValueWhenGiven |
| AppBar | `closeRes` | res=false | `popupClose`(✕) 클릭 · Esc · 바깥 · 그림자 여백 클릭 | 있음 | **ShellTest.BadgeClickShowsDetailItems(✕ 를 눌러 닫음 · Esc)** · 시나리오 s1-shared-parts |
| AppBar | `setDark` · `setLight` | theme, aria-pressed · 세그먼트 켜짐 | `themeDark` · `themeLight` → ThemeManager(재시작 없이 · client.ini 저장) | 있음 | FidelityTest.AppBarTwoRowsLikeCanvas · ThemeTest.* |
| AppBar | 작업 공간 링크 4개(href) | 다른 보드로 이동 · active="none" 이면 숨김 | `ws_live/playback/events/settings` → `workspaceRequested` · `setWorkspaceSegmentVisible` | 있음 | ShellTest.MainWindowWorkspacesAndDocks · FidelityTest.AppBarTwoRowsLikeCanvas |
| AppBar | 메뉴 9개 · `admin ▾` | (핸들러 없음) | `menuBar_<이름>` 펼침(mainMenu 거울) · `userMenuButton`(조립이 채움) | 있음 | FidelityTest.MenuBarMirrorsMainMenu |
| Help | `toggle` | open 반전 · 버튼 acb/ac/act | `helpButton` 클릭 → `HelpButton::toggle`: 닫혀 있으면 열고 열려 있으면 닫는다. 열린 팝업 밖의 ? 를 마우스로 누르면 팝업이 받아 닫고 그 누름을 ? 에 다시 보내지 않는다(`PopupFrame::setOpener` → `WA_NoMouseReplay`) | 있음 | **FidelityTest.HelpSecondPressClosesPopup(QWindow 로 실제 마우스 경로)** · ShellTest.HelpButtonPopup(click 세 번) |
| Help | `close` | open=false | `helpClose` · Esc · 바깥 · 그림자 여백 클릭 → `open=false` · 포커스 ? 로 | 있음 | FidelityTest.HelpPopupLikeCanvas · HelpSecondPressClosesPopup |
| Tile | `setTheme`(AppBar 를 통해) | 테마 — 영상 위 표기는 그대로 | 타일은 videoColor 만 씀(테마 무관) | 있음 | TileFidelityTest.BordersAndTitleBandPaintVideoColors |
| Tile | 제목 줄 ? · 칸마다 ?(Help import) | 규칙 · 자세히 팝업 | 보드에 `HelpButton` 16개(제목 "T0 연결 중" · 안내 = rule · 자세히 = more) | 있음 | GridViewTest.StateGalleryCoversEveryState |
| Tokens | (핸들러 없음) | — | WidgetGallery(K10) | 있음 | WidgetGalleryTest.* |

## 3. 요소 대조표

| 요소 ID | 이름 | 있음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| C-AppBar 윗줄 | 로고 · 제목 · crumb | 있음 | 같음 | 40 · 로고 18 | **제목 13.5/600(전: 13)** · crumb 12 tx3 | ch · ln · ac | — | — | 고침 | `metrics::kTextAppTitle` · `uiFontF` |
| C-AppBar 배지 | CPU · GPU · RAM · 디스크 · NET | 있음 | 같음 | 24 | 12 · 값 고정폭 500 · **NET "312M"(전: 31%)** | ln2/wl/bl · wb/bb · 점 ok/ev/rec | 점 + ▲(triangle-fill)/◆(diamond-fill) + 글자 | — | 고침 | `ResourceMetric::value` — 있으면 % 대신 보이고 수준은 percent |
| C-AppBar 범위 | "이 PC ⇄" | 있음 | 같음 | 24 | **11.5 tx3(전: 12)** | — | — | — | 고침 | QSS `t-bar-note`(반 px 는 pt 로) |
| C-AppBar 테마 | 다크 \| 라이트 세그먼트 | 있음 | 같음 | 30 | 아이콘 16 | ln2 · acb/act | 켜짐 = acb | — | 같음 | |
| C-AppBar 사용자 | admin ▾ | 있음 | 같음 | 24 | **12.5 tx2(전: 13)** + caret-down 12 | — | — | — | 고침 | QSS `t-bar` |
| C-AppBar 메뉴 줄 | 메뉴 9개 | 있음 | 같음 | 32 · 항목 폭 = 글 + 10×2 | 13 tx | tb · ln · hover rs | — | — | 같음 | |
| C-AppBar 작업 공간 | 라이브 · 재생 · 이벤트 검색 · 설정 | 있음 | 오른쪽 끝 | 폭 = 글 + 12×2 | **12.5(켜짐 600, 전: 13)** | bg · ln2 · acb/act · tx2 | 켜짐 바탕 + 굵게 | — | 고침 | active="none" 보드는 `setWorkspaceSegmentVisible(false)` |
| C-AppBar 팝업 | 리소스 상세 | 있음 | **판이 바 오른쪽 10 · 위 44(전: 8)** | 380 · r-xl · **안쪽 14 · 줄 간격 10** | **머리 14/600(전: 15) · 이름 12.5/600 · 값 고정폭 12.5 · 설명 11.5 · 안내 11.5(전: 12 · 11)** | pn · ln3 · **그림자 e2 0 16 36 sh(전: 없음)** | 막대 ac/ev/rec | — | 고침 | **격자 44 \| 1fr \| 62 · 간격 10(전: 열 폭 없음 · 8)**, "서버 NODE-A", 요약 · 항목 표는 items 가 있을 때만 |
| C-Help 버튼 | ? 18 | 있음 | 제목 줄 끝 | 18 원 | 11/600 tx3 | ln3 · 열림 acb/ac/act | — | 자체 | 고침 | 모양을 objectName 대신 속성 `helpButton=true` 로도 받는다(전: 이름을 바꾼 ? 는 원 없는 글자) |
| C-Help 팝업 | 제목 · 안내 · 자세히 | 있음 | 판 = ? 아래 6 · 왼쪽 -6(up 이면 위) | 300 · 안쪽 12 · r-lg | 13/600 · 12.5/1.6 tx2 · **"자세히" 머리 11/600 자간 0.5 tx3 + 글 12/1.6 tx3(늘 펼침)** | pn · ln3 · **그림자 e1 0 8 24 sh(전: 없음)** | — | — | 고침 | **전: `[자세히]`/`[접기]` 단추로 펼침(c1 결정 6) — 캔버스 DCLogic 에 펼침 상태가 없어 뒤집었다** |
| C-Tokens | 토큰 31 + 영상 14 | 있음 | 같음(4열 · 다크 \| 라이트) | 견본 28 | 고정폭 12/11 | 토큰 표 | ▲ = 바뀐 값 | — | 같음 | |
| C-Tokens 버튼 | 주 · 보조 · 고스트 · 선택됨 · 위험 · 포커스 · 비활성 · 작게 · 아이콘 · ? | 있음 | 같음 | 28 / 24 | 13(주 · 위험 600) | ac/inv · pn/ln2 · rec/inv · acb/ac/act | — | 있음 | 고침 | **아이콘 견본 = 해(sun) · "설정"(전: 돋보기)**, ? 원 모양(전: 글자만) |
| C-Tokens 입력 | 기본 · 포커스 · 오류 | 있음 | 같음 | 28 | 13 | ln3 · ac 2 · rec + **x 12(전: x-circle-fill)** | × 아이콘 + 글 | — | 고침 | |
| C-Tokens 배지 | 의미 배지 | 있음 | **한 줄 9개(전: 6개씩 두 줄 12개)** | 20 | 12/500 | 3절 표 | 아이콘 12 + 글 | — | 고침 | 보드에 없는 녹화 공백 · 전환 중 · 정보는 KitFidelityTest 가 본다 |
| C-Tokens 글자 척도 | 제목 | 있음 | 같음 | — | **"글자 크기 · 굵기(본문 Malgun Gothic · 코드 Consolas)"(전: 글꼴 이름 없음)** | tx3 | — | — | 고침 | 이 PC 에서 실제로 그리는 글꼴 이름(QFontInfo) — 6절 K5 |
| S1-16 | 상태 표시줄 | 있음 | **항목 → ? 는 왼쪽부터, [시스템 상태] · 시각은 오른쪽 끝(전: 모두 오른쪽에 몰림)** | 24 | **11.5(전: 13 — QSS font-size 가 자식 QLabel 에 안 퍼졌다)** | ch · ln · tx3 · ac 링크 | — | 있음(`statusHelp`, **위로 연다**) | 고침 | showNotice 글은 줄 안의 `statusNotice` |
| T0 | 연결 중 | 있음 | 같음 | 160 | "… 연결 중" · "첫 I-frame 대기\n320 ms" | vtx3 · vov | 글 | 있음 | 같음 | |
| T1 | 녹화 중 | 있음 | 같음 | | REC | vrec · 점 vrecl | record-fill + REC | 있음 | 같음 | |
| T2 | 선택됨 | 있음 | | | | vac 2 + 검정 1 | 테두리 | 있음 | 같음 | |
| T3 · T3s | 이벤트 · 심각 | 있음 | | | "⚑ 모션 14:32:07" · **"◆ 심각 침입 14:05:12"(전: 14:05:07)** | vevl 2 · vrecl 이중 | flag-fill · diamond-fill + 글 | 있음 | 고침 | **배지는 이벤트 하나 — 평상 REC · "녹화 상태 모름" 은 그 자리를 내준다(전: 이벤트 + REC).** 녹화 · 연결 이상(공백 · 녹화 안 됨 · 끊김 · 인증)은 이벤트가 가리지 않게 함께 |
| T4 | 끊김 | 있음 | | | ✕ 끊김 · "연결 끊김 · 3회차\n8초 후 재시도" | vbl 1 · vrec | x-circle-fill + 글 | 있음 | 같음 | |
| T5 | 인증 | 있음 | | | ✕ 인증 · **"카메라 인증 실패\n5분 대기"(전: "… · 재시도 멈춤\n300초 후 다시 시도")** | vbl 1 · vrec | x-circle-fill + 글 | 있음 | 고침 | 남은 대기 1분 이상 = 분(올림), 그 아래 = 초 |
| T6 | 권한 없음 | 있음 | | | "볼 권한 없음" · — | vtx2 | 글 | 있음 | 같음 | |
| T7 | 메인 | 있음 | | | "MAIN 2560×1440 · 30fps · 자동" | vwl | 글 | 있음 | 차이 | fps — 6절 |
| T8 | 과부하 | 있음 | | | "I-ONLY 1fps"(**전: 시험 영상이 65fps 로 보였다**) · **가운데 띠 = 위아래 띠 사이 폭 전체 vov(전: 글 둘레만)** | vwl | 글 | 있음 | 고침 | |
| T9 | 드롭 대상 | 있음 | | | "놓으면 배치" | vac 점선 · vact | 점선 + 글 | 있음 | 같음 | |
| T10 | 녹화 안 됨 | 있음 | | | ○ 녹화 안 됨 | vtx3 | circle + 글 | 있음 | 같음 | |
| T11 | 녹화 공백 | 있음 | | | ⚠ 녹화 공백 n초 | vbl 1 · vrec | warning | 있음 | 같음 | |
| T12 | 서버 전환 | 있음 | | | "… 확인 중" · "⟳ 서버 전환 중\n정지 화면" | vwl · vev | arrows-clockwise + 글 | 있음 | 같음 | OSD 시각은 마지막 화면(캔버스 :09 는 예시값) |
| T13 | 조작 잠금 | 있음 | | | "잠김" + REC | vact | lock-simple SVG | 있음 | 같음 | |
| Tile 보드 | AppBar · 제목 줄 ? · 칸마다 ? | 있음 | **위 AppBar(crumb "공용 부품 · 타일 상태" · 작업 공간 숨김 · 캔버스 리소스 값) · 제목 17/600 + "T0–T13" 12 tx3 + ?(전: 빈 띠 · ? 없음)** | 4열 · 간격 18 | 캡션 = id 고정폭 11 tx3 · 이름 13/600 · ? / 요약 12 tx3 | bg | — | 16개 | 고침 | |

## 4. 화면 상태 대조표

공용 부품 보드에는 '상태 보기'(불러오는 중 · 빈 상태 · 오류 · 권한 없음 · 서버 전환 중 · 저장 실패)가 없다. 그 표시는
화면 카드가 `ui/kit/screen_state.h`(ScreenState) 로 그리고, 공용 부품이 맡는 상태는 아래뿐이다.

| 상태 | 부품 | 클라이언트에서 띄운 방법 | 판정 |
|---|---|---|---|
| 측정 불가(— · tx4 점 · 팝업 설명 "측정할 수 없음") | C-AppBar 배지 · 팝업 | percent < 0 · value 없음 | 같음(ShellTest) |
| 주의 ▲ · 위험 ◆ | C-AppBar 배지 | 70 · 90% 이상(value 가 있어도 percent 로) | 같음(ShellTest.BadgeShowsShortValueWhenGiven) |
| 서버 전환 중 | 타일 T12 · 상태 표시줄 | `setFailover(true)` | 같음(GridViewTest.RecordingGapCountsUpAndFailoverRechecks) |
| 권한 없음 | 타일 T6 · 비활성 버튼 툴팁 | `can_view=false` · `setEnabled(false)` + 툴팁 이유 | 같음(WidgetGalleryTest) |
| 비활성 45% | 버튼 · 아이콘 | 팔레트 Disabled · QSS txd | 같음(ThemeTokens.PaletteRoles) |

## 5. K1–K11 완료 기준

| K | 완료 기준 | 시험 · 기록 | 상태 |
|---|---|---|---|
| K1 | 2.3 표 72검사 | ThemeTokens.ContrastPairsMeetWcag · AllValuesMatchTable, 갤러리 견본 대비(WidgetGalleryTest) | 완료 |
| K2 | 영상 위 글자 대비 4.5 · 영상 그리기 hex 0 | ThemeTokens.VideoColorsAndContrastOnWhiteVideo · NoHexColorsOutsideTokenTable | 완료 |
| K3 | 팔레트 역할 = 토큰 · Fusion | ThemeTokens.PaletteRoles | 완료(두 모니터 비활성 창 확인은 수동 — 6절) |
| K4 | QSS · UI hex 0 grep · 실행 중 테마 전환 | ThemeTokens.NoHexColorsOutsideTokenTable · ThemeTest.SetThemeAppliesImmediately | 완료 |
| K5 | 12 · 13px 렌더 비교 · 판정 기록 · tnum | ThemeFonts.UiFontAndTabularNumbers, 판정 = 시스템 글꼴(c1 결정 10) | 남김 — 6절 |
| K6 | 상태 표시에 글꼴 글리프 0 · MIT 동봉 · 배율별 선명 | DesignRules.SharedCodeHasNoEmojiProneGlyphs · ThemeIcons.SvgIconsRenderAtEveryScale · NOTICE(Phosphor MIT) | 완료(공용 코드) |
| K7 | 링 대비 3 이상 · Tab · F6 | FidelityTest.FocusRingGeometryAndColor · F6CyclesRegions · ThemeTest.FocusRingOnlyForKeyboardFocus | 완료(화면별 수동 점검은 화면 카드) |
| K8 | 크기 숫자 직접 사용 0 grep | DesignRules.SharedCodeHasNoRawSizes · DesignScale.MetricsMatchDesignSystem | 완료(공용 코드) |
| K9 | 움직임 줄이기면 깜박임 0 · 상태 변화 즉시 | FidelityTest.ReducedMotionSetting · TileFidelityTest.EventBorderBlinksOrStaysWithReducedMotion · KitFidelityTest.BusyButtonShowsSpinner | 완료 |
| K10 | 위젯 갤러리(두 테마 · 모든 상태) 스크린샷 = 캔버스 보드 | `ui::WidgetGallery` · `VideoColorStrip` · WidgetGalleryTest.* · img/shared/Tokens-base-after.png | 완료 |
| K11 | 고대비 시스템 팔레트 · 배율 이동 | FidelityTest.HighContrastUsesSystemPalette · Badge DPR 갱신 | 완료(실제 고대비 테마 · 모니터 이동은 수동 — 6절) |

## 6. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| C-AppBar | 창 단추(— □ ✕)가 바 안에 없다 | 클라이언트는 Windows 기본 창 틀을 쓴다(캔버스는 틀 없는 창 그림). 틀 없는 창으로 바꾸면 끌기 · 스냅 · 다중 모니터 이동을 직접 만들어야 해 공용 부품 범위 밖 — 결정이 필요하면 조립(c11) 과 함께 |
| C-AppBar 배지 NET · 팝업 "서버 NODE-A" | 공용 부품은 됐다(`ResourceMetric::value` · `AppBar::setServerName`). 실제 앱에서는 값을 넣는 쪽이 아직 없다 | sysmon(`local_sampler_win/linux` · `server_health`)이 NET 에 `value`("312M")를, 조립(app_controller)이 Active 노드 이름을 넣어야 한다 — 공용 변경 요청 |
| C-AppBar 팝업 | 배지에 항목(items)이 있으면 요약 줄 · 항목 표가 더 보인다 | 설계 문서 C-AppBar 배지 "누르면 상세 팝업(코어 · 디코더 세션 · VRAM · 볼륨별 사용률 …)". 캔버스 값(items 없음)에서는 캔버스와 같다(ShellTest) |
| 타일 스트림 칩 | "SUB 640×360 · 15fps"(캔버스 "SUB 640×360") — T1 · T2 · T3 · T3s · T7 · T10 · T11 · T13 | 설계 문서 S1-10 요소 표가 "하단: OSD 시각 · 스트림(SUB/MAIN · 해상도 · **fps**)" 를 요구한다. 캔버스 예시는 T8 에만 fps 를 적었다 — 문서를 따랐다 |
| 타일 영상 | 시험 영상은 색 막대(캔버스는 어두운 원근 그림) | offscreen 시험의 합성 영상. 덧그림(띠 · 칩 · 테두리 · 배지)만 견준다 |
| 타일 기본 테두리 | 캔버스의 1px 회색 테두리(토큰 아님)를 그리지 않는다 | 그리드 칸 사이 2px bg 가 경계를 준다(디자인 시스템 9절). 토큰이 없는 색은 쓰지 않는다 |
| T6 | 아래 OSD 칩 없음(캔버스는 시각) | 권한 없는 칸은 영상을 요청하지 않아 시각이 없다 |
| Tile 보드 캡션 | "주황 2px + ⚑ 유형 · 시각" 의 ⚑ 가 offscreen 글꼴에서 빠져 보인다 | 시험 보드의 캡션 글(시험 파일의 문자열)일 뿐, 제품의 상태 기호는 SVG(K6) |
| 칸 ? 팝업 방향 | 캔버스 타일 ? 는 side="left"(왼쪽으로), 클라이언트는 오른쪽으로 열고 화면 끝에서만 왼쪽 | HelpButton 에 왼쪽 고정 옵션이 없다 — 닫힌 그림에는 차이가 없다 |
| 상태 표시줄 | 높이 24(캔버스 min-height 26), 숫자 고정폭 · tx 색은 조립 항목이 정한다 | 디자인 시스템 5절 상태 표시줄 24. 항목 글 · 색은 조립(app_controller)이 넣는 QLabel |
| 그림자 | 디자인 시스템 12절은 "OS(DWM) 그림자"라 적었지만 직접 그린다 | 투명(레이어드) 팝업에는 DWM 그림자가 붙지 않고 offscreen 그림에도 없다. 판 모양을 한 번 흐린 그림(크기 · 테마가 바뀔 때만)을 팝업 창 안 여백에 그리므로 QGraphicsEffect 처럼 영상 위젯을 다시 그리게 하지 않는다. 문서 12절 갱신 요청 |
| K5 글꼴 | Pretendard · Plex Mono 번들 안 함 — 글자 폭 · 자간이 캔버스보다 넓다 | c1 결정 10 — 시스템 글꼴(맑은 고딕 · Consolas). 12px 이하 한글 받침 판독 문제로 번들하지 않았다 |
| K3 · K7 · K11 수동 | 두 모니터 비활성 창 · 화면별 Tab 순서 · 실제 고대비 테마 · 배율 다른 모니터 이동 | offscreen 으로 재현할 수 없다 — 사람이 실제 화면에서 본다 |
| E2E | `apps/nvr-client/e2e/scenarios/s1-shared-parts.json`(closeRes ✕ · Help 다시 눌러 닫기 포함)을 헤디드로 돌리지 않았다 | 이 카드는 같은 PC 의 여러 에이전트와 함께 돌아 헤디드 E2E · 실서버를 돌리지 않는다. 같은 동작은 단위 시험(ShellTest · FidelityTest.HelpSecondPressClosesPopup)이 QWindow 마우스 경로로 본다 |

## 7. 전후 이미지(img/shared/)

- `AppBar-base-before.png` → `AppBar-base-after.png` — 제목 13.5 · 범위 11.5 · 사용자 12.5 · NET 312M
- `ResourcePopup-before.png`(바탕 투명) → `ResourcePopup-after.png` — 캔버스 AppBar `{"res":true}` 1440×300 과 나란히(그림자 e2 · 14/12.5/11.5 · 격자 44/62 · 서버 NODE-A)
- `Help-popup-before.png`(바탕 투명) → `Help-open-after.png` — 캔버스 Help `{"open":true}` 기본값과 같은 내용(detail 없음)으로 나란히(그림자 e1)
- `Tile-base-after.png` — 캔버스 Tile 과 나란히(AppBar · 제목 ? · 칸마다 ? · T3/T3s 이벤트 배지 하나 · T5 5분 대기 · T8 띠 전체 · I-ONLY 1fps)
- `Tokens-base-after.png` — 캔버스 Tokens 와 나란히(배지 한 줄 9개 · 해 아이콘 · ? 원 · 오류 × · 글꼴 이름)
- `StatusBar-after.png` — 캔버스 Main 아래 줄(위)과 클라이언트 상태 표시줄(아래)

## 8. 다룬 SB 흐름 · 시나리오

- 공용 부품은 모든 흐름의 바탕(SB1–SB19 의 AppBar · 상태 표시줄). 공용 동작만 모은 시나리오:
  `apps/nvr-client/e2e/scenarios/s1-shared-parts.json` — 테마 세그먼트 · 리소스 배지 → 팝업 · 범위 · ✕ 닫기 · 범위 토글 · 작업 공간 ·
  메뉴 막대 · 상태 표시줄 ? (열기 · 자세히 늘 펼침 · Esc · 다시 눌러 닫기). 헤디드 실행은 하지 않았다(6절).

## 9. 시험

- `ctest --test-dir build/check -C Release -R "^(DesignRules|DesignScale|FidelityTest|GridViewTest|KitFidelityTest|KitTest|NeedsRestep|PopupShadow|ShellTest|ThemeFonts|ThemeIcons|ThemeTest|ThemeTokens|TileFidelityTest|TileStates|WidgetGalleryTest)\."` — 81개 통과.
- 새 · 바뀐 시험: FidelityTest.HelpSecondPressClosesPopup(새) · PopupShadow.BlurredBelowPanel(새) · ShellTest.BadgeShowsShortValueWhenGiven(새) ·
  ShellTest.BadgeClickShowsDetailItems(✕ 클릭 · Esc · 항목 없는 팝업) · ShellTest.HelpButtonPopup(늘 펼친 자세히 · toggle) ·
  FidelityTest.AppBarTwoRowsLikeCanvas(글자 크기) · ResourceDotsAndScopeToggle(그림자 · 격자 · 크기) · HelpPopupLikeCanvas(판 자리 · 그림자) ·
  StatusBarTailStaysLast(왼쪽부터 · 11.5 · 위로 여는 ? · 알림) · GridViewTest.StateGalleryCoversEveryState(T5 · T8 · T3 · T3s · 스트림 글 · T8 띠 픽셀 · ? 16개) ·
  WidgetGalleryTest.*(배지 9 한 줄 · 해 아이콘 · 글꼴 이름 · 그림자 · 서버 NODE-A · 312M · 상태 표시줄 순서).
- 고정 대기 제거: GridViewTest.OpensOncePerCameraCellAndShowsFrames · ResizeIsDebouncedWithHysteresis 의 `qWait` 를
  `GridView::restepPending()`(디바운스 타이머) · 칸 크기 조건 대기로 바꿨다.
- 디버그용으로 남아 있던 `tests/ui/zz_probe_test.cpp` · `zz_probe2_test.cpp`(단언 없음)는 지웠다.
