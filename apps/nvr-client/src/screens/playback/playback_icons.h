#pragma once
// 재생 화면 전용 아이콘 — res/icons(Phosphor)에 없는 관제 아이콘(달력 · 디지털 줌 · 스냅샷 · 북마크 윤곽 · 전송 단추 ·
// 패널 접기)을 디자인 시스템 7절 규칙(16 격자 · 선 = 크기/16 · 글꼴 글리프 금지)으로 직접 그린다.
// 색은 테마 토큰에서 받는다 — 테마가 바뀌면 호출자가 다시 만든다.
#include <QColor>
#include <QIcon>
#include <QPixmap>

namespace nvr::client::screens::playback {

enum class Glyph {
  Calendar,     // S4-02 날짜
  Zoom,         // S4-05 디지털 줌
  Camera,       // S4-05 스냅샷
  Bookmark,     // S4-05 북마크(윤곽)
  EventPrev,    // S4-08 이전 이벤트 |◀◀
  Reverse,      // ◀
  FramePrev,    // ◁|
  Pause,        // ❚❚
  Play,         // ▶
  FrameNext,    // |▷
  EventNext,    // ▶▶|
  PanelClose,   // » (S4-14 패널 닫기)
  PanelOpen,    // « (S4-14 패널 열기)
  SevCritical,  // ◆ 심각
  SevWarning,   // ▲ 주의
  SevInfo,      // ● 정보
};

// px(논리) 크기의 그림 한 장
QPixmap glyphPixmap(Glyph g, int px, const QColor& color, qreal dpr);
// Normal = color, Disabled = 45% 불투명도. 16 · 24 · 32(고DPI) 를 넣어 둔다.
QIcon glyphIcon(Glyph g, const QColor& color);

}  // namespace nvr::client::screens::playback
