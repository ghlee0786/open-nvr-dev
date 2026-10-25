#pragma once
// 움직임(디자인 시스템 8절 · K9). 상태 표시 변화(REC · 끊김 · 알람 · 배지 숫자)는 m0 — 애니메이션 없이 바로 바뀐다.
// 움직임은 불투명도 · 색만, 크기 · 위치는 움직이지 않는다. '움직임 줄이기'(Windows "애니메이션 효과 표시" 끔 또는
// client.ini ui/reduce_motion=true)면 m1–m3 = 0, 깜박임 대신 3px 정적 강조, 스피너 대신 정지 표시.
namespace nvr::client::ui::motion {

constexpr int kM0 = 0;                     // 상태 표시 · 영상 · 테마 전환
constexpr int kM1 = 100;                   // hover · 눌림 색
constexpr int kM2 = 150, kM2Exit = 100;    // 메뉴 · 팝오버 · 툴팁 · 토스트 나타남(나갈 때 70%)
constexpr int kM3 = 220, kM3Exit = 150;    // 도크 접기 · 패널 펼침
constexpr int kBlinkHalfMs = 500;          // 깜박임 1Hz(켜짐 500 · 꺼짐 500) — 초당 3회를 넘지 않는다(WCAG 2.3.1)
constexpr int kBlinkMaxMs = 10000;         // 깜박임은 최대 10초
constexpr int kSpinnerTurnMs = 1000;       // 스피너 1초에 한 바퀴(선형)
constexpr int kStaticEmphasis = 3;         // 움직임 줄이기: 깜박임 대신 3px 테두리

// 움직임 줄이기가 켜졌나(앱 설정 → Windows 설정 순). 부를 때마다 읽는다(설정은 실행 중에도 바뀐다).
bool reducedMotion();
// m 을 움직임 줄이기에 맞춘 값(줄이기면 0)
int duration(int m);

}  // namespace nvr::client::ui::motion
