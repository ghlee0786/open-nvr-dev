#pragma once
// 크기 · 밀도 상수(디자인 시스템 — 관제용 compact 하나). 바 · 컨트롤 · 행 높이 · 모서리 · 아이콘 · 글자 크기는 여기서만 꺼낸다.
// "표준 밀도" 를 더할 때 이 표만 바꾸면 되게 한 곳에 둔다. 값은 논리 px.
namespace nvr::client::ui::metrics {

// 바 · 컨트롤 높이
constexpr int kAppBar = 40;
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

// 모서리
constexpr int kRadiusXs = 3;  // 영상 타일 · 영상 위 칩
constexpr int kRadiusSm = 4;  // 메뉴 항목 · 체크박스
constexpr int kRadiusMd = 6;  // 버튼 · 입력 · 배지
constexpr int kRadiusLg = 8;  // 팝오버 · 메뉴 · 툴팁
constexpr int kRadiusXl = 10;  // 대화 상자 · 카드

// 간격(4 단위)
constexpr int kSpace2xs = 2, kSpaceXs = 4, kSpaceSm = 6, kSpaceMd = 8, kSpaceLg = 12, kSpaceXl = 16;

// 아이콘 — 12 는 영상 위 오버레이 · 배지 안에만
constexpr int kIconXs = 12, kIcon = 16, kIconMd = 20, kIconLg = 24;

// 글자 크기(px). 11 미만은 쓰지 않는다.
constexpr int kTextXl = 20, kTextLg = 17, kTextMd = 15, kTextBody = 13, kTextSm = 12, kTextXs = 11;

// 포커스 링: 2px 선 + 컨트롤과 2px 간격
constexpr int kFocusRing = 2, kFocusGap = 2;

}  // namespace nvr::client::ui::metrics
