# 결정 기록 — t-20261024-153634-c22b (클라이언트 보완: 이름 · 아이콘 · 지연 오버레이 · 디자인 시스템 · 녹화 상태 모름)

## 1. 본문 글꼴: Pretendard 번들 vs 시스템 글꼴
- options: (a) Pretendard 400·500·600 + IBM Plex Mono 번들(OFL) (b) 시스템 글꼴(맑은 고딕 → Segoe UI)
- chosen: (b) 시스템 글꼴. Pretendard · Plex Mono 는 저장소에 넣지 않았고 NOTICE 에 OFL 항목도 없다.
- why: 디자인 문서의 완료 기준대로 Qt 6.8(DirectWrite) · 100% · 150% 배율에서 12 · 13px 을 맑은 고딕과 나란히 렌더했다
  (`.harness/t-20261024-153634-c22b/font-compare/` — cmp-100-*.png · cmp-150-*.png · 3배 확대 zoom-100-*.png).
  100% 12px 에서 Pretendard 한글 받침이 뭉개져 "1층" 이 "1종" 처럼 읽혔고 PreferVerticalHinting 으로도 같았다.
  12px(배지 · 라벨) · 11px(영상 위 표기)를 많이 쓰는 관제 화면이라 탈락 → 문서가 정한 대체 조합으로 되돌렸다. 150% 에서는 둘 다 깨끗했다.
- effect: 글꼴은 `src/ui/theme.cpp` 의 `uiFont()` 한 곳(setFamilies). 나중에 Pretendard 를 넣으려면 OTF 를 리소스로 넣고
  `QFontDatabase::addApplicationFont` + families 맨 앞에 "Pretendard" 를 더하고 NOTICE 에 OFL 을 적는다.

## 2. 로컬 데이터 폴더 이름(설치판 경로와 맞추기)
- options: (a) Qt AppLocalDataLocation(%LOCALAPPDATA%\<조직>\<앱>) 그대로 (b) GenericDataLocation\<조직> = %LOCALAPPDATA%\OpenNVR
- chosen: (b). 조직 이름 "OpenNVR", 앱 이름 "Open NVR". `appDataDir()` 기본값 = GenericDataLocation + "/" + 조직 이름.
- why: 문서의 설치판 경로는 사용자별 `%LOCALAPPDATA%\OpenNVR`(앱 이름 단계 없음)이다. (a) 로는 `…\OpenNVR\Open NVR` 이 된다.
  조직 이름을 따르게 해서, 시험(조직 "nvr-client")이 설치판 폴더를 건드리지 않는다.
- effect: 아직 남은 차이 — 문서는 설정(테마 · 서버 목록)을 `%APPDATA%\OpenNVR\client.json`(로밍)에, 캐시를 `%LOCALAPPDATA%` 에
  나누지만 지금 클라이언트는 client.ini · nodes.json · layout-cache.json 을 한 폴더(%LOCALAPPDATA%\OpenNVR)에 둔다.
  Linux 는 `~/.local/share/OpenNVR`(문서: ~/.config · ~/.local/state). 나누기 · Dev 판 경로는 판 정보(NVR_EDITION) 카드와 함께 한다.
  이름은 `src/common/product.h` 한 곳.

## 3. 지연 오버레이 단축키 · 시작 단계
- options: 단축키 (a) Ctrl+Shift+O (b) 한 글자 키 (c) 없음(메뉴만) / `--overlay` = 요약 또는 자세히
- chosen: (a) Ctrl+Shift+O(라이브 범위), 누를 때마다 끔 → 요약 → 자세히 → 끔. `--overlay` 는 요약으로 시작.
- why: 기존 키와 겹치지 않고(충돌 검사 통과) 라이브 한 글자 키(I · S · A · Z)는 PTZ · 재생과 섞이기 쉽다. 자세히는 타일 높이 360px 이상에서만 그리고
  작은 타일은 요약으로 그린다(목표의 예시 값).
- effect: 사용자가 단축키를 바꿀 수 있다(layout.shortcuts). 기준 높이는 `VideoWidget::kDetailMinHeight`.

## 4. "녹화 상태 모름" 표시 모양
- options: (a) 배지 숨김 (b) 중립 배지 "녹화 상태 모름" + 물음표 아이콘(vtx3)
- chosen: (b)
- why: 목표가 "중립 표시" 를 요구한다. 디자인 문서 3절 표에는 "모름" 행이 없어 정보 · 녹화 안 됨과 같은 무채색(vtx3)에 Phosphor `question` 을 썼다.
- effect: `TileWidget::badges()`. 서버가 recording_state 를 한 번이라도 보내면(GridView::setRecording) 지금 규칙(REC / 녹화 안 됨)으로 바뀐다.

## 5. 디자인 시스템 K 목록 중 이번에 하지 않은 것
- options: (a) K1~K11 전부 (b) 목표가 나열한 항목(토큰 · 영상 고정색 · 팔레트 · QSS · 포커스 링 2px · 비활성 45% · 상태 아이콘 · Phosphor · 글꼴 · tnum · compact)만
- chosen: (b). 하지 않은 것: K7 의 F6 구역 순환 · 위험 대화 상자 기본 버튼 · 끌어 놓기 대안 메뉴 · 표 포커스 행, K8 의 "크기 숫자 grep 시험",
  K9 모션(지금 클라이언트에 애니메이션 · 깜박임이 없다), K10 위젯 갤러리, K11 고대비(SPI_GETHIGHCONTRAST).
- why: 목표의 대시 뒤 목록이 범위를 정하고, "범위를 넓히지 말 것" 규칙. 각 항목은 독립 카드로 할 수 있다.
- effect: 다음 카드에서 K7 · K9 · K10 · K11 을 따로 하면 된다. 크기 상수는 `src/ui/metrics.h` 에 이미 모았다.

## 6. 디자인 문서와 다르게 한 것
- options: 문서대로 / 다르게
- chosen: 아래 두 가지만 다르게 했다.
  1) 포커스 링을 `QProxyStyle::drawPrimitive(PE_FrameFocusRect)` 가 아니라 앱 전체 하나의 `QFocusFrame` 하위 클래스로 그린다
     (PE_FrameFocusRect 는 끄기만 한다). 문서도 "컨트롤 바깥은 QFocusFrame" 이라 했고, 바깥 2px 간격을 위젯 안에서는 그릴 수 없어서다.
     입력 상자(QLineEdit 등)와 그리드(선택 타일 테두리)는 링을 붙이지 않는다.
  2) Phosphor Regular 의 일부 선(list 등)은 16px 에서 반 픽셀에 걸쳐 1px 이 2줄 50% 로 그려진다 — 문서의 "16px 에서 정확히 1px" 은 모든 아이콘에 맞지는 않는다.
     지금은 그대로 쓴다(150% 이상에서는 깨끗).
- effect: `src/ui/focus_ring.*`. 아이콘을 장치 픽셀에 맞추려면 그 아이콘만 경로를 0.5 단위로 옮긴 사본을 둔다.
