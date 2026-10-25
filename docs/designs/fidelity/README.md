# 화면 대조(fidelity) 기록

클라이언트 화면을 와이어프레임 캔버스(`docs/designs/wireframes/*.dc.html` · `canvas.json`) · [설계 문서](../2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md) ·
[디자인 시스템](../2026-10-24-nvr-디자인-시스템.md)과 **눈으로 대조한** 기록이다. 화면 폴더마다 한 문서(`<화면폴더>.md`, 공용 부품은
[`shared.md`](shared.md))와 전후 비교 이미지(`img/<화면폴더>/`)를 둔다.

## 1. 헤디드 실행 · 비교 이미지 만들기

```powershell
# 헤디드 E2E — 기계 전체에서 하나만 돈다(잠금). 서버 · 드라이버 포트는 빈 포트를 골라 쓴다.
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Scenario apps/nvr-client/e2e/scenarios/s1-smoke.json
#   → data/e2e/s1-smoke/window.png · grid.png …, 시나리오의 compare[] 가 있으면 data/e2e/compare/<시나리오>-<보드>.png

# 캔버스 ↔ 클라이언트 나란히(왼쪽 캔버스 · 오른쪽 클라이언트, 같은 논리 크기 · 배율)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S1 -Client data/e2e/s1-smoke/window.png `
  -Out docs/designs/fidelity/img/live/Main-base-after.png
# 캔버스의 '상태 보기' 를 골라 그리기(이름 또는 별칭)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S1 -State switching -Out …/Main-switching-before.png
```

- **잠금**: `scripts/e2e.ps1` 은 빌드가 끝난 뒤(서버를 띄우기 전)부터 끝날 때까지(예외 포함) `%LOCALAPPDATA%\nvr-dev\e2e.lock` 을
  FileShare None 으로 연 채 쥔다. 다른 실행이 쥐고 있으면 `-LockTimeoutSec`(기본 1800)초 기다렸다가 실패한다. 프로세스가 죽어도
  OS 가 핸들을 닫으므로 잠금 파일을 지울 일은 없다. 도우미는 `scripts/e2e/lock.ps1`(`Enter-E2ELock` · `Exit-E2ELock`), 자가 시험은
  `scripts/e2e/lock-selftest.ps1`(Pester 없이 돈다).
- **포트**: `scripts/e2e/ports.ps1` 의 `Get-FreePort [-Exclude …]` — 127.0.0.1 포트 0 으로 열어 OS 가 고른 번호. e2e.ps1 은 잠금을 잡은
  뒤 REST · Media · 드라이버 포트를 고른다(`-ApiPort` 등으로 고정 가능).
- **`-State`**: `{` 로 시작하면 캔버스 처음 상태를 덮어쓸 JSON(예 `'{"theme":"light"}'`), 아니면 캔버스 '상태 보기' 버튼 이름
  (`"서버 전환 중"` · `"저장 실패"` …) 또는 별칭 `loading` · `empty` · `error` · `denied` · `switching` · `savefail`. 둘 다 쓰려면
  `'{"theme":"light","@view":"오류"}'`. 보드에 그 이름이 없으면 있는 이름을 적고 종료 코드 1.
- 여러 비교를 동시에 돌려도 된다(실행마다 다른 임시 HTML · 브라우저 프로필).
- PNG 하나는 1.5 MB 이하 — 넘으면 `-Scale 1`.
- 판정은 Read 도구로 PNG 를 직접 보고 한다(픽셀 비교 도구로 판정하지 않는다).

## 2. 문서 양식(`<화면폴더>.md`)

```markdown
# <화면 ID> <화면 이름> — 대조 기록

## 1. 기준
- 보드: <파일>.dc.html(<canvas.json 제목>) · 캔버스 <w>×<h> · 배율 <n>(클라이언트 PNG 해상도에서 읽음)
- 문서: 설계 문서 <절> · 디자인 시스템 <절>
- 클라이언트: <커밋 · 시나리오>

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S1-01 | 상단 바 | 있음 | 같음 | 72 | 같음 | ch · tb | — | — | 같음 | |

## 3. 화면 상태 대조표
| 상태(캔버스 '상태 보기') | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 불러오는 중 | … | | | |
| 빈 상태 · 오류 · 권한 없음 · 서버 전환 중 · 저장 실패 | … | | | |

## 4. 남긴 차이와 이유
| 요소 ID | 차이 | 이유(서버 기능 3단계 · 공용 부품 — <부품> <내용> · 시험 계약 …) |

## 5. 전후 이미지
- img/<화면폴더>/<보드>-<상태>-before.png · -after.png

## 6. 다룬 SB 흐름 · 시나리오
- SB<n> — apps/nvr-client/e2e/scenarios/<접두>-sb<n>-<짧은말>.json (결과)
```

- **판정**: `같음`(처음부터 맞음) · `고침`(이번에 맞춤) · `남김`(이유를 4절에 적음). 완료 조건 = `남김` 은 모두 이유가 있고 나머지 차이는 0.
- **열의 뜻**: 위치 = 캔버스와 같은 자리(왼쪽 · 오른쪽 · 순서), 크기 = 높이 · 너비(논리 px), 글 = 글자 · 글꼴 크기 · 굵기,
  색 토큰 = 바탕 · 글자 · 테두리의 토큰 이름(hex 를 쓰지 않는다), 상태 표시 = 기호(SVG 아이콘) + 글자가 함께 있나, `?` = 도움말 버튼과
  팝업 글이 있나.
- 공용 부품의 결함은 화면 카드가 고치지 않고 4절에 `공용 부품 — <부품> <내용>` 으로 적는다.

## 3. 화면 카드가 쓸 이름

화면 안의 색 · 글꼴 · 간격은 아래 이름으로만 쓴다(hex · px 숫자 금지 — `tests/ui/theme_test.cpp` 가 hex 를 grep 한다). 이번 대조에서
더한 이름은 **(새)**. 기존 이름은 지우지 않았다.

### 색 — `ui/theme.h`
- 테마 토큰: `ThemeManager::instance().color(u"<토큰>")` · `themeColor(theme, u"<토큰>")` — `bg ch pn tb rs sel acb ln ln2 ln3 tx tx2 tx3 tx4
  ac act inv rec rect ev evt ok okt pu okb wb bb wl bl lane laneev hatch1 hatch2 sh` + 계산 토큰 `txd`(비활성 글자) · `ach` · `rech`(hover).
  테마가 바뀌면 `ThemeManager::themeChanged` 에 다시 칠한다.
- 영상 위 고정색: `videoColor(u"<토큰>")` — `vbg vov vtx vtx2 vtx3 vrec vev vok vac vact vrecl vevl vbl vwl`.
- 위젯 QSS: `kit::setThemedStyle(w, "… {{토큰}} … {{크기}} …")`(테마 바뀌면 다시 칠함) · `applyThemeTokens(tpl, theme)`.
  템플릿 크기 이름: `r-xs r-sm r-md r-lg r-xl`(새: r-xl) · `h-ctl h-ctl-focus h-ctl-sm`(새) · `h-tab h-status h-help r-help` ·
  `p-btn p-btn-sm`(새) · `h-close h-logo`(새) · `t-xs t-sm t-body`(새: t-sm · t-body).

### 크기 · 간격 · 글자 — `ui/metrics.h` (`nvr::client::ui::metrics`)
- 간격: `kSpace2xs 2 · kSpaceXs 4 · kSpaceSm 6 · kSpaceMd 8 · kSpaceLg 12 · kSpaceXl 16 · kSpace2xl 24`(새) `· kSpace3xl 32`(새)
- 안쪽 여백(새): `kBadgePadX 7 · kButtonPadX 12 · kButtonPadXSmall 8 · kDialogPad 20`
- 높이: `kAppBar 40 · kMenuBar 32`(새) `· kToolbar 36 · kTab 30 · kDockTitle 28 · kControl 28 · kControlSmall 24 · kRow 28 · kTreeRow 24 ·
  kBadge 20 · kStatusBar 24 · kHelpButton 18 · kHelpClose 20`(새) `· kLogo 18`(새)
- 너비(새): `kHelpPopupWidth 300 · kResourcePopupWidth 380 · kToastWidth 360 · kDialogSmall 400 · kDialogMedium 560 · kDialogLarge 720`
- 모서리: `kRadiusXs 3 · kRadiusSm 4 · kRadiusMd 6 · kRadiusLg 8 · kRadiusXl 10`
- 아이콘: `kIconXs 12 · kIcon 16 · kIconMd 20 · kIconLg 24`
- 글자: `kTextXl 20 · kTextLg 17 · kTextMd 15 · kTextBody 13 · kTextSm 12 · kTextXs 11 · kTextHelp 12.5`(새, double) `· kLineHeightHelpPercent 160`(새)
- 포커스 링: `kFocusRing 2 · kFocusGap 2`

### 글꼴 — `ui/theme.h`
- `uiFont(px, weight)` — 본문(400 · 500 · 600 만). `uiFontF(12.5)`(새) — 반 px(t-help).
- `monoFont(px, weight)`(새) — 코드성 값(요소 ID · IP · 키 · OSD 시각 · 고정폭 숫자): IBM Plex Mono → Consolas → 맑은 고딕.
- `setTabularNumbers(font)` — 바뀌는 숫자(시각 · 경과 초 · % · fps).

### 부품 — `ui/kit/*` · `ui/*`
- 버튼(`kit/buttons.h`): `primaryButton` · `secondaryButton` · `ghostButton` · `dangerButton`(새 — 위험 확인 대화 상자 안에만) ·
  `setButtonSmall(button)`(새 — 24 · 좌우 8, QSS `QPushButton[buttonSize="small"]`) · `iconButton(icon, name, parent, IconSize, key)` ·
  `tooltipWithKey`. QSS 변형: `kind` = primary · ghost · danger(보조는 속성 없음), 입력 `state="error"`.
- 배지(`kit/badge.h`): `Badge(BadgeKind, 글자)` — Recording · NotRecording · Event · Warning · Error · Gap · Critical · Ok · Info ·
  Switching · Selected · Bookmark. 모든 종류의 아이콘 SVG 가 이제 리소스에 있다(Ok · Gap · Info · Bookmark 는 이전에 글자만 보였다).
- 화면 상태 `kit/screen_state.h` · 토스트 `kit/toast.h` · 표 `kit/data_table.h` · 입력 줄 `kit/form_row.h` · 위험 확인 `kit/danger_confirm.h` ·
  도구줄 `kit/toolbar.h` · 권한 `kit/require_permission.h` · 시각 `kit/format_time.h`.
- 도움말: `HelpButton(제목, 안내, 자세히)` — 제목 줄 오른쪽 끝에 둔다(모든 화면 같은 자리). 열림 표시 · 포커스 이동 · 가장자리 처리는 부품이 한다.
- 아이콘(`ui/icons.h`): `themedIcon(name)` · `colorIcon(name, color)` · `iconPixmap(name, px, color, dpr)`. 있는 이름:
  상태 `record-fill circle flag-fill triangle-fill x-circle-fill warning diamond-fill check-circle-fill info arrows-clockwise
  bookmark-simple-fill question`, 도구 `list magnifying-glass sun moon x lock-simple caret-down`(새: warning check-circle-fill info
  bookmark-simple-fill x lock-simple caret-down). 상태 기호를 글자 글리프(● ⚠ …)로 쓰지 않는다.
- AppBar(`ui/app_bar.h`) 객체 이름(E2E): 윗줄 `appBarTop` · `appLogo` · `appTitle` · `appCrumb` · `scopeToggle` · `badgeCpu…badgeNet` ·
  `themeSegment`(`themeDark` · `themeLight`) · `userMenuButton`, 아랫줄 `appMenuRow` · `menuBar_<메뉴 이름>` · `workspaceSegment`(`ws_live` ·
  `ws_playback` · `ws_events` · `ws_settings`), 리소스 팝업 `resourcePopup`(`scopeThisPc` · `scopeServer` · `popupClose`). 새 API:
  `setCrumb` · `setUser` · `userMenu()` · `badgeDotToken()`.
- 상태 표시줄(`ui/main_window.h`): 끝 묶음 `statusTail` = `?`(statusHelp) · `statusSystemHealth`(도구 창 "health" 가 있을 때) ·
  `statusClock`. `addStatusWidget` 은 그 앞에 넣는다.
- 타일(`gridview/tile_widget.h`): 조회 `osdText()`(아래 왼쪽 칩) · `streamText()`(아래 오른쪽 칩) · `eventBorderShown()` ·
  `eventBorderWidth()`(새 — 움직임 줄이기면 깜박임 대신 3px 10초 → 2px). 상태 배지 `badges()` 의 글 —
  `REC` · `녹화 안 됨` · `녹화 상태 모름` · `녹화 공백 n초`(아이콘 warning) · `끊김` · `인증` · `… 연결 중` · `… 확인 중` · 이벤트.
- 떠 있는 팝업 틀(새, `ui/popup_frame.h`): `PopupFrame(parent, metrics::kRadiusLg | kRadiusXl)` — 모서리 밖 투명 + 바탕 pn · 테두리
  ln3 을 직접 그린다. 투명 창(WA_TranslucentBackground)에는 QSS 바탕이 그려지지 않으므로 팝업은 이것을 쓴다.
- 위젯 갤러리(새, `ui/widget_gallery.h`, K10): `WidgetGallery` · `VideoColorStrip` — 시험 `tests/ui/gallery_test.cpp` 가 캔버스
  Tokens · AppBar · Help 보드 크기로 그려 남긴다(`NVR_GRAB_DIR`). 공용 부품 대조 기록은 [`shared.md`](shared.md).
- 버튼 켜짐(새 QSS): 체크된 `QPushButton` = acb 바탕 · ac 테두리 · act 글자 600(캔버스 '선택됨').
- 상태 표시줄 `?` 의 이름은 `statusHelp`(새 — E2E 가 다른 `helpButton` 과 구분).
- 크기(새): `metrics::kMenuItemPadX 10`(AppBar 메뉴 항목 좌우 여백).
