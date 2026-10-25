#pragma once
// 위젯 갤러리(디자인 시스템 K10 · 캔버스 "테마 토큰 — 다크 · 라이트" 보드). 지금 테마의 토큰 견본(값 · 용도 · 대비) ·
// 버튼 3종 + 상태 · 입력(기본 · 포커스 · 오류) · 의미 배지 · 글자 척도 · 간격 · 모서리 · 아이콘 크기를 한 화면에 보인다.
// 두 테마를 나란히 보려면 테마마다 한 번씩 그려 붙인다(앱 QSS 는 한 번에 한 테마). 영상 고정색(--v*)은
// VideoColorStrip 이 따로 보인다(테마 무관). 디버그 · 대조용 — 화면 카드가 쓰는 부품이 아니다.
#include <vector>

#include <QString>
#include <QWidget>

namespace nvr::client::ui {

// 토큰 견본 한 칸의 내용(시험이 본다). base 가 비면 면 토큰(대비 없음), need 0 이면 장식.
struct GallerySwatch {
  QString token, use, base;
  double need = 0;
  double ratio = 0;  // base 대비(WCAG 2.x)
};

// 캔버스 보드의 견본 목록(31개 — 순서 · 용도 · 대비 기준 바탕이 캔버스와 같다)을 지금 테마로 계산한다.
std::vector<GallerySwatch> gallerySwatches();

class WidgetGallery : public QWidget {
  Q_OBJECT
 public:
  explicit WidgetGallery(QWidget* parent = nullptr);
};

// 영상 고정색 띠 — 견본 14개와 흰/어두운 반반 영상 위의 이름 줄 · OSD · 스트림 칩 예시
class VideoColorStrip : public QWidget {
  Q_OBJECT
 public:
  explicit VideoColorStrip(QWidget* parent = nullptr);
};

}  // namespace nvr::client::ui
