# 공용 부품(C-AppBar · C-Help · C-Tokens · 타일 T0–T13 · K1–K11) — 대조 기록

카드 `shared`(브랜치 `cs/shared`, 기준 `client-batch` e27a3c7). 앞 작업 c1(`.harness/t-20261025-212748-311d`)이 하다 멈춘
공용 부품 대조를 이어서 끝냈다. c1 의 결정(DECISIONS.md 1–12)은 그대로 두고, 이 문서는 그 뒤의 대조 · 수정 · 남긴 차이를 적는다.

## 1. 기준

| 보드 | canvas.json 제목 | 캔버스 크기 | 클라이언트 그림(만든 곳) |
|---|---|---|---|
| AppBar.dc.html | AppBar — 리소스 배지 · 테마 전환 · 메뉴 · 작업 공간 | 1440×72 | `tests/ui/gallery_test.cpp` `GrabBoardsForCanvasCompare` → `appbar-dark.png` |
| Tile.dc.html | 카메라 타일 · 상태 표기 규칙(T0–T13) | 1440×1300 | `tests/gridview/grid_view_test.cpp` `StateGalleryCoversEveryState`(NVR_TILE_GALLERY) → `tile-gallery.png` |
| Help.dc.html | Help — ? 도움말 팝업 | 340×260 | `gallery_test.cpp` → `help-dark.png`(? 를 누르고 자세히 펼침) |
| Tokens.dc.html | 테마 토큰 — 다크 · 라이트 | 1440×1200 | `gallery_test.cpp` → `tokens.png`(위젯 갤러리 다크 · 라이트 + 영상 고정색 띠) |

- 문서: 설계 문서 "공통 규칙 · 공용 컴포넌트 · 카메라 타일 상태 T0–T13", 디자인 시스템 2–12절 · 구현 적용 목록 K1–K11.
- 그리기: `QT_QPA_PLATFORM=offscreen` · `QT_QPA_FONTDIR=C:/Windows/Fonts`(없으면 한글이 네모) · `NVR_GRAB_DIR=<폴더>` 로
  `ctest -R "^WidgetGalleryTest\."`, 타일은 `NVR_TILE_GALLERY=<폴더>` 로 `ctest -R "^GridViewTest\.StateGalleryCoversEveryState"`.
  그 PNG 로 `scripts/e2e-compare.ps1 -Board <보드> -Client <png>`(Help 는 `-State '{"open":true}'`).

## 2. 핸들러 대조표(DCLogic)

| 보드 | 핸들러 · 상태 | 캔버스에서 바뀌는 것 | 클라이언트 | 구현 | 확인한 시험 |
|---|---|---|---|---|---|
| AppBar | `toggleScope` | scope pc ⇄ srv, 버튼 글 "이 PC ⇄" ↔ "서버 ⇄", 배지 값 범위 | `scopeToggle` 클릭 → `setScope` · `resourceScopeChanged` | 있음 | FidelityTest.ResourceDotsAndScopeToggle · ShellTest.ScopeSwitchShowsRememberedSnapshot |
| AppBar | `b.open`(배지 5개) | res=true → 리소스 팝업 | `badge<Kind>` 클릭 → `showDetail` → `resourcePopup` | 있음 | ShellTest.BadgeClickShowsDetailItems |
| AppBar | `scopePc` · `scopeSrv` | 팝업 안 세그먼트 · 범위 | `scopeThisPc` · `scopeServer` | 있음 | FidelityTest.ResourceDotsAndScopeToggle |
| AppBar | `closeRes` | res=false | `popupClose`(✕) · Esc · 바깥 클릭(Qt::Popup) | 있음 | 시나리오 s1-shared-parts |
| AppBar | `setDark` · `setLight` | theme, aria-pressed · 세그먼트 켜짐 | `themeDark` · `themeLight` → ThemeManager(재시작 없이 · client.ini 저장) | 있음 | FidelityTest.AppBarTwoRowsLikeCanvas · ThemeTest.* |
| AppBar | 작업 공간 링크 4개(href) | 다른 보드로 이동 | `ws_live/playback/events/settings` → `workspaceRequested` | 있음 | ShellTest.MainWindowWorkspacesAndDocks |
| AppBar | 메뉴 9개 · `admin ▾` | (핸들러 없음) | `menuBar_<이름>` 펼침(mainMenu 거울) · `userMenuButton`(조립이 채움) | 있음 | FidelityTest.MenuBarMirrorsMainMenu |
| Help | `toggle` | open 반전 · 버튼 acb/ac/act | `helpButton` 클릭 → 팝업 · `open=true` | 있음 | FidelityTest.HelpPopupLikeCanvas · ShellTest.HelpButtonPopup |
| Help | `close` | open=false | `helpClose` · Esc · 바깥 클릭 → `open=false` · 포커스 ? 로 | 있음 | FidelityTest.HelpPopupLikeCanvas |
| Tile | `setTheme`(AppBar 를 통해) | 테마 — 영상 위 표기는 그대로 | 타일은 videoColor 만 씀(테마 무관) | 있음 | TileFidelityTest.BordersAndTitleBandPaintVideoColors |
| Tokens | (핸들러 없음) | — | WidgetGallery(K10) | 있음 | WidgetGalleryTest.* |

## 3. 요소 대조표

| 요소 ID | 이름 | 있음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| C-AppBar 윗줄 | 로고 · 제목 · crumb | 있음 | 같음 | 40 · 로고 18 | 13.5→13/600 · crumb 12 tx3 | ch · ln · ac | — | — | 같음 | 제목은 제품 이름(조립), 대조 그림은 "NVR Client" |
| C-AppBar 배지 | CPU · GPU · RAM · 디스크 · NET | 있음 | 같음 | 24 | 12 · 값 고정폭 500 | ln2/wl/bl · wb/bb · 점 ok/ev/rec | 점 + ▲(triangle-fill)/◆(diamond-fill) + 글자 | — | 같음 | NET 값은 % (캔버스 "312M") — 4절 |
| C-AppBar 범위 | "이 PC ⇄" | 있음 | 같음 | 24 | 11.5→12 tx3 | — | — | — | 같음 | |
| C-AppBar 테마 | 다크 \| 라이트 세그먼트 | 있음 | 같음 | **30(전: 40 으로 늘어남)** | 아이콘 16 | ln2 · acb/act | 켜짐 = acb | — | 고침 | 세그먼트를 줄 가운데 정렬 |
| C-AppBar 사용자 | admin ▾ | 있음 | 같음 | 24 | 12.5 tx2 + caret-down 12 | — | — | — | 같음 | 값은 조립이 setUser |
| C-AppBar 메뉴 줄 | 메뉴 9개 | 있음 | 같음 | 32 · **항목 폭 = 글 + 10×2(전: +20px 넓음)** | 13 tx | tb · ln · hover rs | — | — | 고침 | `fitTextWidth` · `metrics::kMenuItemPadX` |
| C-AppBar 작업 공간 | 라이브 · 재생 · 이벤트 검색 · 설정 | 있음 | 오른쪽 끝 | **폭 = 글 + 12×2(전: 넓음)** | 13(켜짐 600) | bg · ln2 · acb/act · tx2 | 켜짐 바탕 + 굵게 | — | 고침 | 켜져도 폭 같음(600 으로 잼) |
| C-AppBar 팝업 | 리소스 상세 | 있음 | 바 오른쪽 아래 | 380 · r-xl | 머리 15/600 · 값 고정폭 | **pn · ln3(전: 바탕 · 테두리가 안 그려져 투명)** | 막대 ac/ev/rec | — | 고침 | `ui::PopupFrame` |
| C-Help 버튼 | ? 18 | 있음 | 제목 줄 끝 | 18 원 | 11/600 tx3 | ln3 · 열림 acb/ac/act | — | 자체 | 같음 | |
| C-Help 팝업 | 제목 · 안내 · 자세히 | 있음 | 아래 · 오른쪽(가장자리면 위 · 왼쪽) | 300 · 안쪽 12 · r-lg | 13/600 · 12.5/1.6 tx2 · 12 tx3 | **pn · ln3(전: 투명 — 글만 떠 있었다)** | — | — | 고침 | `[자세히]` 는 11/600 tx3 글(전: 켜지면 acb 알약) |
| C-Tokens | 토큰 31 + 영상 14 | 있음 | 같음(4열 · 다크 \| 라이트) | 견본 28 | 고정폭 12/11 | 토큰 표 | ▲ = 바뀐 값 | — | 고침 | 새 위젯 갤러리(K10) |
| C-Tokens 버튼 | 주 · 보조 · 고스트 · 선택됨 · 위험 · 포커스 · 비활성 · 작게 · 아이콘 · ? | 있음 | 같음 | 28 / 24 | 13(주 · 위험 600) | ac/inv · pn/ln2 · rec/inv · **선택됨 acb/ac/act(새 QSS `QPushButton:checked`)** | — | 있음 | 고침 | 포커스 견본은 링 모양을 직접 그림 |
| C-Tokens 입력 | 기본 · 포커스 · 오류 | 있음 | 같음 | 28 | 13 | ln3 · ac 2 · rec + x-circle 12 rect | ✕ 아이콘 + 글 | — | 같음 | |
| C-Tokens 배지 | 의미 배지 | 있음 | 2줄(6개씩) | 20 | 12/500 | 3절 표 | 아이콘 12 + 글 | — | 같음 | 캔버스 9개, 갤러리는 12종 모두 |
| S1-16 | 상태 표시줄 끝 묶음 | 있음 | 오른쪽 끝 | 24 | 12 tx3 · 시각 고정폭 | ch · ln | — | 있음(`statusHelp`) | 고침 | E2E 가 고를 수 있게 이름 `statusHelp`(모양은 helpButton 과 같은 QSS) |
| T0 | 연결 중 | 있음 | 같음 | 160 | "… 연결 중" · "첫 I-frame 대기\nN ms" | vtx3 · vov | 글 | — | 같음 | |
| T1 | 녹화 중 | 있음 | 같음 | | REC | vrec · 점 vrecl | record-fill + REC | — | 같음 | |
| T2 | 선택됨 | 있음 | | | | vac 2 + 검정 1 | 테두리 | — | 같음 | |
| T3 · T3s | 이벤트 · 심각 | 있음 | | | "⚑ 모션 14:32:07" · "◆ 심각 침입 …" | vevl 2 · vrecl 이중 | flag-fill · diamond-fill + 글 | — | 고침 | 움직임 줄이기 = 깜박임 없이 3px 10초 → 2px(전: 계속 깜박임) |
| T4 · T5 | 끊김 · 인증 | 있음 | | | ✕ 끊김 · 원인 · 회차 / ✕ 인증 | vbl 1 · vrec | x-circle-fill + 글 | — | 같음 | T5 안내 "5분 대기" 는 "300초 후 다시 시도"(서버 값) |
| T6 | 권한 없음 | 있음 | | | "볼 권한 없음" · — | vtx2 | 글 | — | 같음 | |
| T7 · T8 | 메인 · 과부하 | 있음 | | | "MAIN 2560×1440 · fps · 자동" · "I-ONLY fps" + 가운데 안내 | vwl | 글 | — | 같음 | |
| T9 | 드롭 대상 | 있음 | | | "놓으면 배치" | vac 점선 · vact | 점선 + 글 | — | 같음 | |
| T10 | 녹화 안 됨 | 있음 | | | ○ 녹화 안 됨 | vtx3 | circle + 글 | — | 같음 | |
| T11 | 녹화 공백 | 있음 | | | ⚠ 녹화 공백 n초 | vbl 1 · vrec | **warning(전: triangle-fill = ▲ 주의와 같은 모양)** | — | 고침 | 디자인 시스템 3절 |
| T12 | 서버 전환 | 있음 | | | "… 확인 중" · "⟳ 서버 전환 중\n정지 화면" | vwl · vev | arrows-clockwise + 글 | — | 같음 | |
| T13 | 조작 잠금 | 있음 | | | "잠김" + REC | vact | **lock-simple SVG(전: 손으로 그린 선)** | — | 고침 | Phosphor 한 계열 |

## 4. 화면 상태 대조표

공용 부품 보드에는 '상태 보기'(불러오는 중 · 빈 상태 · 오류 · 권한 없음 · 서버 전환 중 · 저장 실패)가 없다. 그 표시는
화면 카드가 `ui/kit/screen_state.h`(ScreenState) 로 그리고, 공용 부품이 맡는 상태는 아래뿐이다.

| 상태 | 부품 | 클라이언트에서 띄운 방법 | 판정 |
|---|---|---|---|
| 측정 불가(— · tx4 점) | C-AppBar 배지 | percent < 0 | 같음(ShellTest) |
| 주의 ▲ · 위험 ◆ | C-AppBar 배지 | 70 · 90% 이상 | 같음 |
| 서버 전환 중 | 타일 T12 · 상태 표시줄 | `setFailover(true)` | 같음(GridViewTest.RecordingGapCountsUpAndFailoverRechecks) |
| 권한 없음 | 타일 T6 · 비활성 버튼 툴팁 | `can_view=false` · `setEnabled(false)` + 툴팁 이유 | 같음(WidgetGalleryTest) |
| 비활성 45% | 버튼 · 아이콘 | 팔레트 Disabled · QSS txd | 같음(ThemeTokens.PaletteRoles) |

## 5. K1–K11 완료 기준

| K | 완료 기준 | 시험 · 기록 | 상태 |
|---|---|---|---|
| K1 | 2.3 표 72검사 | ThemeTokens.ContrastPairsMeetWcag · AllValuesMatchTable, 갤러리 견본 대비(WidgetGalleryTest) | 완료 |
| K2 | 영상 위 글자 대비 4.5 · 영상 그리기 hex 0 | ThemeTokens.VideoColorsAndContrastOnWhiteVideo · NoHexColorsOutsideTokenTable | 완료 |
| K3 | 팔레트 역할 = 토큰 · Fusion | ThemeTokens.PaletteRoles | 완료(두 모니터 비활성 창 확인은 수동) |
| K4 | QSS · UI hex 0 grep · 실행 중 테마 전환 | ThemeTokens.NoHexColorsOutsideTokenTable · ThemeTest.SetThemeAppliesImmediately | 완료 |
| K5 | 12 · 13px 렌더 비교 · 판정 기록 · tnum | ThemeFonts.UiFontAndTabularNumbers, 판정 = 시스템 글꼴(c1 결정 10) | 남김 — 4절 |
| K6 | 상태 표시에 글꼴 글리프 0 · MIT 동봉 · 배율별 선명 | **DesignRules.SharedCodeHasNoEmojiProneGlyphs(새)** · ThemeIcons.SvgIconsRenderAtEveryScale · NOTICE(Phosphor MIT) | 완료(공용 코드) |
| K7 | 링 대비 3 이상 · Tab · F6 | FidelityTest.FocusRingGeometryAndColor · F6CyclesRegions · ThemeTest.FocusRingOnlyForKeyboardFocus | 완료(화면별 수동 점검은 화면 카드) |
| K8 | 크기 숫자 직접 사용 0 grep | **DesignRules.SharedCodeHasNoRawSizes(새)** · DesignScale.MetricsMatchDesignSystem | 완료(공용 코드) |
| K9 | 움직임 줄이기면 깜박임 0 · 상태 변화 즉시 | FidelityTest.ReducedMotionSetting · **TileFidelityTest.EventBorderBlinksOrStaysWithReducedMotion(새)** · KitFidelityTest.BusyButtonShowsSpinner | 완료 |
| K10 | 위젯 갤러리(두 테마 · 모든 상태) 스크린샷 = 캔버스 보드 | **`ui::WidgetGallery` · `VideoColorStrip`(새)** · WidgetGalleryTest.* · img/shared/Tokens-base-after.png | 완료 |
| K11 | 고대비 시스템 팔레트 · 배율 이동 | FidelityTest.HighContrastUsesSystemPalette · Badge DPR 갱신 | 완료(실제 고대비 테마 · 모니터 이동은 수동) |

## 6. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| C-AppBar | 창 단추(— □ ✕)가 바 안에 없다 | 클라이언트는 Windows 기본 창 틀을 쓴다(캔버스는 틀 없는 창 그림) |
| C-AppBar 배지 NET | 값이 % (캔버스 "312M") | 조립(app_controller)의 ResourceSnapshot 이 NET 을 사용률로 준다 — 공용 부품은 받은 값을 그린다. 조립 쪽 변경 요청 |
| C-AppBar 팝업 | 범위 버튼 "서버"(캔버스 "서버 NODE-A"), 고른 배지 요약 줄 · 항목 표 | 노드 이름은 조립이 알아야 한다. 요약 · 표는 설계 문서 C-AppBar 배지("누르면 상세 팝업 — 코어 · 디코더 세션 …") |
| C-Help | 자세히는 [자세히] 를 눌러 펼친다(캔버스 늘 펼침) | c1 결정 6 — 설계 문서 C-Help "[자세히]" · ShellTest 계약 |
| T1–T3 | 이벤트 배지 옆에 REC 도 보인다(캔버스는 이벤트 배지 하나) | 녹화 상태를 이벤트가 가리지 않게 — GridViewTest.EventBlinksThenStaysUntilCleared 계약 |
| T6 | 아래 OSD 칩 없음(캔버스는 시각) | 권한 없는 칸은 영상을 요청하지 않아 시각이 없다 |
| 타일 기본 테두리 | 캔버스의 1px 회색 테두리(토큰 아님)를 그리지 않는다 | 그리드 칸 사이 2px bg 가 경계를 준다(디자인 시스템 9절). 토큰이 없는 색은 쓰지 않는다 |
| K5 글꼴 | Pretendard · Plex Mono 번들 안 함 | c1 결정 10 — 시스템 글꼴(맑은 고딕 · Consolas). 번들은 라이선스 · 렌더 비교가 따로 필요 |

## 7. 전후 이미지(img/shared/)

- `AppBar-base-before.png` → `AppBar-base-after.png` — 메뉴 · 작업 공간 폭, 테마 세그먼트 높이
- `Help-popup-before.png`(바탕 투명) → `Help-open-after.png`(캔버스 Help `{"open":true}` 와 나란히)
- `ResourcePopup-before.png`(바탕 투명) → `ResourcePopup-after.png`
- `Tile-base-after.png` — 캔버스 Tile 과 나란히(T0–T13 · T3s)
- `Tokens-base-after.png` — 캔버스 Tokens 와 나란히(위젯 갤러리)
- `StatusBar-after.png` — 상태 표시줄 끝 묶음(보드 없음, 눈 확인용)

## 8. 다룬 SB 흐름 · 시나리오

- 공용 부품은 모든 흐름의 바탕(SB1–SB19 의 AppBar · 상태 표시줄). 공용 동작만 모은 시나리오:
  `apps/nvr-client/e2e/scenarios/s1-shared-parts.json` — 테마 세그먼트 · 리소스 배지 → 팝업 · 범위 · 닫기 · 범위 토글 · 작업 공간 ·
  메뉴 막대 · 상태 표시줄 ? (열기 · 자세히 · Esc). 헤디드 실행은 하지 않았다(이 카드는 offscreen 그림으로 대조).
