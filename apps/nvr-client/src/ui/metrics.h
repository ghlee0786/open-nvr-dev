#pragma once
// 크기 · 밀도 상수(디자인 시스템 — 관제용 compact 하나). 바 · 컨트롤 · 행 높이 · 모서리 · 아이콘 · 글자 크기는 여기서만 꺼낸다.
// "표준 밀도" 를 더할 때 이 표만 바꾸면 되게 한 곳에 둔다. 값은 논리 px.
namespace nvr::client::ui::metrics {

// 바 · 컨트롤 높이
constexpr int kAppBar = 40;         // AppBar 윗줄(앱 이름 · 리소스 배지 · 테마 · 사용자)
constexpr int kMenuBar = 32;        // AppBar 아랫줄(메뉴 · 작업 공간)
constexpr int kToolbar = 36;
constexpr int kTab = 30;
constexpr int kDockTitle = 28;
constexpr int kControl = 28;       // 버튼 · 입력 · 콤보
constexpr int kControlSmall = 24;  // 도구줄 아이콘 · 표 안 버튼 — 최소 목표 크기
constexpr int kRow = 28;           // 표 · 목록 행
constexpr int kTreeRow = 24;
constexpr int kBadge = 20;
constexpr int kStatusBar = 24;
constexpr int kHelpButton = 18;
constexpr int kHelpClose = 20;      // ? 팝업 닫기(고스트 아이콘 버튼, x 16)
constexpr int kLogo = 18;           // AppBar 앱 로고 사각형

// 너비
constexpr int kHelpPopupWidth = 300;
constexpr int kResourcePopupWidth = 380;  // AppBar 리소스 팝업
constexpr int kToastWidth = 360;
constexpr int kDialogSmall = 400, kDialogMedium = 560, kDialogLarge = 720;

// 모서리
constexpr int kRadiusXs = 3;  // 영상 타일 · 영상 위 칩
constexpr int kRadiusSm = 4;  // 메뉴 항목 · 체크박스
constexpr int kRadiusMd = 6;  // 버튼 · 입력 · 배지
constexpr int kRadiusLg = 8;  // 팝오버 · 메뉴 · 툴팁
constexpr int kRadiusXl = 10;  // 대화 상자 · 카드

// 간격(4 단위)
constexpr int kSpace2xs = 2, kSpaceXs = 4, kSpaceSm = 6, kSpaceMd = 8, kSpaceLg = 12, kSpaceXl = 16, kSpace2xl = 24,
              kSpace3xl = 32;
// 부품 안쪽 여백: 배지 좌우 7 · 버튼 좌우 12(작게 8) · 대화 상자 20
constexpr int kBadgePadX = 7, kButtonPadX = 12, kButtonPadXSmall = 8, kDialogPad = 20;
// AppBar 아랫줄 메뉴 항목 좌우 안쪽 여백(캔버스 padding 5px 10px)
constexpr int kMenuItemPadX = 10;

// 아이콘 — 12 는 영상 위 오버레이 · 배지 안에만
constexpr int kIconXs = 12, kIcon = 16, kIconMd = 20, kIconLg = 24;

// 글자 크기(px). 11 미만은 쓰지 않는다.
constexpr int kTextXl = 20, kTextLg = 17, kTextMd = 15, kTextBody = 13, kTextSm = 12, kTextXs = 11;
// ? 팝업 본문(t-help) — 12.5px · 줄 높이 1.6. 반 px 이라 uiFontF 로 만든다.
constexpr double kTextHelp = 12.5;
constexpr int kLineHeightHelpPercent = 160;
// 공용 부품 캔버스(AppBar.dc.html · Help.dc.html)가 척도 사이에 둔 값 — 그 부품에서만 쓴다(uiFontF).
constexpr double kTextAppTitle = 13.5;  // AppBar 제품 이름(<b> 13.5)
constexpr double kTextBar = 12.5;       // 작업 공간 세그먼트 · 사용자 메뉴 · 리소스 팝업 행 이름 · 값
constexpr double kTextBarNote = 11.5;   // 범위 "이 PC ⇄" · 리소스 팝업 설명 · 기준 안내 · 상태 표시줄(캔버스 Main)
constexpr int kTextPopupHead = 14;      // 리소스 팝업 머리 "리소스"
constexpr int kResourceKeyWidth = 44, kResourceValueWidth = 62;  // 리소스 팝업 격자 열(캔버스 44px · 1fr · 62px)
constexpr int kResourceGridGapX = 10;   // 리소스 팝업 격자 열 간격(캔버스 gap 4px 10px)
constexpr double kHelpDetailLetterSpacing = 0.5;  // ? 팝업 "자세히" 머리(11 · 600 · letter-spacing 0.5px)

// 떠 있는 것의 그림자(디자인 시스템 6절 e1 · e2 — box-shadow 0 y blur var(--sh)). PopupFrame 이 틀 둘레 투명 여백에
// 한 번 흐려 둔 그림을 그린다(QGraphicsDropShadowEffect 아님 — 최상위 팝업 창 안이라 영상 위젯과 상관없다).
constexpr int kShadowE1Y = 8, kShadowE1Blur = 24;   // 메뉴 · 팝오버 · ? 팝업
constexpr int kShadowE2Y = 16, kShadowE2Blur = 36;  // 대화 상자 · 리소스 팝업

// 포커스 링: 2px 선 + 컨트롤과 2px 간격
constexpr int kFocusRing = 2, kFocusGap = 2;

}  // namespace nvr::client::ui::metrics
