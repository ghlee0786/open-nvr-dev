#include "ui/widget_gallery.h"

#include <algorithm>
#include <cmath>

#include <QFontInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QShowEvent>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/badge.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {

namespace m = metrics;

// 캔버스 Tokens 보드의 견본 목록: [토큰, 용도, 대비 기준 바탕(빈 값 = 면), 기준값(0 = 장식)]
struct SwatchDef {
  const char* token;
  const char* use;
  const char* base;
  double need;
};
constexpr SwatchDef kSwatches[] = {
    {"bg", "앱 바탕", "", 0},
    {"ch", "제목 표시줄", "", 0},
    {"pn", "패널 · 목록", "", 0},
    {"tb", "도구줄 · 표 머리", "", 0},
    {"rs", "눌림 · 막대 바탕 · 읽기 전용", "", 0},
    {"sel", "선택 행", "", 0},
    {"acb", "선택 바탕(켜짐)", "", 0},
    {"ln", "구분선(장식)", "pn", 0},
    {"ln2", "보조 버튼 테두리(장식)", "pn", 0},
    {"ln3", "입력 · 체크 테두리", "pn", 3},
    {"tx", "본문", "pn", 4.5},
    {"tx2", "보조 글자", "pn", 4.5},
    {"tx3", "설명 글자", "pn", 4.5},
    {"tx4", "자리표시 · 흐린 글자", "rs", 4.5},
    {"act", "선택 글자", "acb", 4.5},
    {"inv", "주 버튼 글자", "ac", 4.5},
    {"ac", "강조 · 링크 · 포커스", "bg", 4.5},
    {"rec", "녹화 · 오류(면)", "bg", 3},
    {"rect", "오류 글자", "pn", 4.5},
    {"ev", "이벤트 · 주의(면)", "bg", 3},
    {"evt", "주의 글자", "pn", 4.5},
    {"ok", "정상(면)", "bg", 3},
    {"okt", "정상 글자", "pn", 4.5},
    {"pu", "북마크 · 마스크", "pn", 4.5},
    {"okb", "정상 배지 바탕", "", 0},
    {"wb", "주의 배지 바탕", "", 0},
    {"wl", "주의 배지 테두리(장식)", "pn", 0},
    {"bb", "오류 배지 바탕", "", 0},
    {"bl", "오류 배지 테두리(장식)", "pn", 0},
    {"lane", "재생 레인 연속", "rs", 3},
    {"laneev", "재생 레인 이벤트", "rs", 3},
};

// 2026-10-24 에 값이 바뀐 토큰(디자인 시스템 2.2) — 견본에 ▲
bool changedToken(Theme t, QStringView token) {
  static const QStringList dark = {QStringLiteral("ln3"), QStringLiteral("tx4"), QStringLiteral("lane")};
  static const QStringList light = {QStringLiteral("ln3"), QStringLiteral("tx4"), QStringLiteral("ac"), QStringLiteral("ev"),
                                    QStringLiteral("ok")};
  return (t == Theme::Dark ? dark : light).contains(token.toString());
}

// 영상 고정색 견본(이름 · 용도)
constexpr std::pair<const char*, const char*> kVideoSwatches[] = {
    {"vbg", "영상 없는 칸"},          {"vov", "영상 위 글자 바탕"}, {"vtx", "이름 · OSD"},
    {"vtx2", "스트림 · 보조"},        {"vtx3", "연결 중 · 녹화 안 됨"}, {"vrec", "REC · 끊김 · 공백 글자"},
    {"vev", "이벤트 · 전환 글자"},    {"vok", "정상 글자"},         {"vac", "선택 · 드롭 테두리"},
    {"vact", "잠김 · 드롭 글자"},     {"vbl", "오류 테두리"},       {"vwl", "주의 테두리"},
    {"vrecl", "심각 테두리 · REC 점"}, {"vevl", "이벤트 테두리"},
};

double luminance(const QColor& c) {
  auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
  return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}

double contrastRatio(const QColor& a, const QColor& b) {
  const double x = luminance(a), y = luminance(b);
  return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

QLabel* label(const QString& text, QWidget* parent, int px, QFont::Weight weight = QFont::Normal) {
  auto* l = new QLabel(text, parent);
  l->setFont(uiFont(px, weight));
  return l;
}

// 소제목(12 · 600 · tx3)
QLabel* heading(const QString& text, QWidget* parent) {
  auto* l = label(text, parent, m::kTextSm, QFont::DemiBold);
  kit::setThemedStyle(l, QStringLiteral("color: {{tx3}};"));
  return l;
}

QString hexOf(const QColor& c) {
  if (c.alpha() == 255) return c.name().toUpper();
  return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alphaF(), 0, 'f', 2);
}

// 견본 한 칸 — 색 상자 28 · 토큰 이름(고정폭) · 값 · ▲ · 용도 · 대비. 테마가 바뀌면 다시 그린다.
class SwatchCell : public QWidget {
 public:
  SwatchCell(const QString& token, const QString& use, const QString& base, double need, bool video, QWidget* parent)
      : QWidget(parent), token_(token), use_(use), base_(base), need_(need), video_(video) {
    setObjectName(QStringLiteral("swatch_") + token);
    setMinimumHeight(m::kRow + m::kSpaceXl + m::kSpaceMd);
    setToolTip(QStringLiteral("--") + token + QStringLiteral(" · ") + use);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { update(); });
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    const auto& tm = ThemeManager::instance();
    // 영상 견본은 테마와 무관하게 어두운 칸(다크 표)으로 그린다
    const Theme th = video_ ? Theme::Dark : tm.theme();
    auto col = [&](QStringView t) { return video_ ? themeColor(th, t) : tm.color(t); };
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(col(u"ln"), 1));
    p.setBrush(col(u"pn"));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusMd, m::kRadiusMd);
    const QColor color = video_ ? videoColor(token_) : col(token_);
    const QRect box(m::kSpaceSm, (height() - m::kRow) / 2, m::kRow, m::kRow);
    p.setPen(QPen(col(u"ln3"), 1));
    p.setBrush(color);
    p.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusSm, m::kRadiusSm);
    p.setRenderHint(QPainter::Antialiasing, false);

    const int x = box.right() + m::kSpaceMd, w = width() - x - m::kSpaceSm;
    QFont mono = monoFont(m::kTextSm);
    QFont mono_s = monoFont(m::kTextXs);
    const QFont small = uiFont(m::kTextXs);
    const int line = QFontMetrics(small).height();
    int y = (height() - 3 * line) / 2;
    // 1줄: --이름 값 ▲
    p.setFont(mono);
    p.setPen(col(u"tx"));
    const QString name = QStringLiteral("--") + token_;
    p.drawText(QRect(x, y, w, line), Qt::AlignLeft | Qt::AlignVCenter, name);
    int nx = x + QFontMetrics(mono).horizontalAdvance(name) + m::kSpaceSm;
    p.setFont(mono_s);
    p.setPen(col(u"tx3"));
    const QString hex = hexOf(color);
    p.drawText(QRect(nx, y, std::max(0, x + w - nx), line), Qt::AlignLeft | Qt::AlignVCenter, hex);
    nx += QFontMetrics(mono_s).horizontalAdvance(hex) + m::kSpaceSm;
    if (!video_ && changedToken(th, token_)) {
      p.setPen(col(u"evt"));
      p.drawText(QRect(nx, y, std::max(0, x + w - nx), line), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("▲"));
    }
    // 2줄: 용도
    y += line;
    p.setFont(small);
    p.setPen(col(u"tx3"));
    p.drawText(QRect(x, y, w, line), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(small).elidedText(use_, Qt::ElideRight, w));
    // 3줄: 대비
    y += line;
    if (video_) return;
    p.setFont(mono_s);
    p.setPen(col(u"tx2"));
    QString cr = QStringLiteral("면");
    if (!base_.isEmpty()) {
      const double r = contrastRatio(color, col(base_));
      cr = QStringLiteral("%1 / %2 %3")
               .arg(r, 0, 'f', 2)
               .arg(base_, need_ <= 0 ? QStringLiteral("장식")
                                      : (r >= need_ ? QStringLiteral("≥%1").arg(need_) : QStringLiteral("미달")));
    }
    p.drawText(QRect(x, y, w, line), Qt::AlignLeft | Qt::AlignVCenter, cr);
  }

 private:
  QString token_, use_, base_;
  double need_;
  bool video_;
};

// 포커스 링 견본 — 링은 키보드 포커스 때만 앱이 그리므로 견본은 같은 모양(ac 2px · 간격 2px)을 직접 그린다
class FocusSample : public QWidget {
 public:
  FocusSample(QWidget* inner, QWidget* parent) : QWidget(parent) {
    auto* box = new QHBoxLayout(this);
    const int pad = m::kFocusRing + m::kFocusGap;
    box->setContentsMargins(pad, pad, pad, pad);
    box->addWidget(inner);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { update(); });
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(ThemeManager::instance().color(u"ac"), m::kFocusRing));
    p.setBrush(Qt::NoBrush);
    const qreal half = m::kFocusRing / 2.0;
    const int radius = m::kRadiusMd + m::kFocusGap;
    p.drawRoundedRect(QRectF(rect()).adjusted(half, half, -half, -half), radius, radius);
  }
};

// 간격 · 모서리 견본
class BoxSample : public QWidget {
 public:
  enum Kind { Space, Radius };
  BoxSample(Kind kind, int value, QWidget* parent) : QWidget(parent), kind_(kind), value_(value) {
    setFixedSize(kind == Space ? std::max(value, m::kSpaceXl) : m::kSpace3xl + m::kSpaceXs,
                 kind == Space ? m::kSpace3xl + m::kTextSm + m::kSpaceXs : m::kControlSmall);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { update(); });
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    const auto& tm = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QString text = QString::number(value_);
    if (kind_ == Space) {
      const int top = m::kSpace3xl - value_;
      p.fillRect(QRect((width() - value_) / 2, top, value_, value_), tm.color(u"ac"));
      p.setFont(monoFont(m::kTextXs));
      p.setPen(tm.color(u"tx3"));
      p.drawText(QRect(0, m::kSpace3xl + m::kSpace2xs, width(), m::kTextSm + m::kSpaceXs), Qt::AlignCenter, text);
      return;
    }
    p.setPen(QPen(tm.color(u"ln3"), 1));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), value_, value_);
    p.setFont(uiFont(m::kTextXs));
    p.setPen(tm.color(u"tx3"));
    p.drawText(rect(), Qt::AlignCenter, text);
  }

 private:
  Kind kind_;
  int value_;
};

// 아이콘 크기 견본(같은 그림 12 · 16 · 20 · 24, tx2)
class IconSample : public QLabel {
 public:
  IconSample(int px, QWidget* parent) : QLabel(parent), px_(px) {
    setFixedSize(px, px);
    repaintIcon();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { repaintIcon(); });
  }

 private:
  void repaintIcon() {
    setPixmap(iconPixmap(QStringLiteral("lock-simple"), px_, ThemeManager::instance().color(u"tx2"), devicePixelRatioF()));
  }
  int px_;
};

}  // namespace

std::vector<GallerySwatch> gallerySwatches() {
  const auto& tm = ThemeManager::instance();
  std::vector<GallerySwatch> out;
  for (const auto& d : kSwatches) {
    GallerySwatch s{QString::fromLatin1(d.token), QString::fromUtf8(d.use), QString::fromLatin1(d.base), d.need, 0};
    if (!s.base.isEmpty()) s.ratio = contrastRatio(tm.color(s.token), tm.color(s.base));
    out.push_back(s);
  }
  return out;
}

WidgetGallery::WidgetGallery(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("widgetGallery"));
  setAttribute(Qt::WA_StyledBackground);
  kit::setThemedStyle(this, QStringLiteral("#widgetGallery { background: {{bg}}; }"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(m::kSpace2xl, m::kSpace2xl, m::kSpace2xl, m::kSpace2xl);
  col->setSpacing(m::kSpaceXl);

  // 머리: 테마 이름 · 쓰임 · 읽는 법
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceLg);
  const bool dark = ThemeManager::instance().theme() == Theme::Dark;
  auto* name = label(dark ? QStringLiteral("다크") : QStringLiteral("라이트"), this, m::kTextLg, QFont::DemiBold);
  name->setObjectName(QStringLiteral("galleryTheme"));
  head->addWidget(name);
  auto* note = label(dark ? QStringLiteral("기본 · 관제실") : QStringLiteral("사무실 · 밝은 환경"), this, m::kTextBody);
  kit::setThemedStyle(note, QStringLiteral("color: {{tx3}};"));
  head->addWidget(note);
  head->addStretch(1);
  auto* legend = label(QStringLiteral("숫자 = 대비(기준 바탕 대비) · ▲ = 2026-10-24 값 변경"), this, m::kTextSm);
  kit::setThemedStyle(legend, QStringLiteral("color: {{tx3}};"));
  head->addWidget(legend);
  col->addLayout(head);

  // 토큰 견본 31개(4열)
  auto* grid = new QGridLayout;
  grid->setSpacing(m::kSpaceSm);
  int i = 0;
  for (const auto& d : kSwatches) {
    grid->addWidget(new SwatchCell(QString::fromLatin1(d.token), QString::fromUtf8(d.use), QString::fromLatin1(d.base),
                                   d.need, false, this),
                    i / 4, i % 4);
    ++i;
  }
  col->addLayout(grid);

  // 버튼 3종 · 상태
  col->addWidget(heading(QStringLiteral("버튼 3종 · 크기 %1 / %2 · 포커스 링 %3px(간격 %4px) · 비활성 45%")
                             .arg(m::kControl)
                             .arg(m::kControlSmall)
                             .arg(m::kFocusRing)
                             .arg(m::kFocusGap),
                         this));
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  auto add = [&](QWidget* w, const char* name) {
    w->setObjectName(QString::fromLatin1(name));
    buttons->addWidget(w);
  };
  add(kit::primaryButton(QStringLiteral("주 버튼"), this), "galleryPrimary");
  add(kit::secondaryButton(QStringLiteral("보조"), this), "gallerySecondary");
  add(kit::ghostButton(QStringLiteral("고스트"), this), "galleryGhost");
  auto* on = kit::secondaryButton(QStringLiteral("선택됨"), this);
  on->setCheckable(true);
  on->setChecked(true);
  add(on, "galleryChecked");
  add(kit::dangerButton(QStringLiteral("위험 · 확인"), this), "galleryDanger");
  add(new FocusSample(kit::secondaryButton(QStringLiteral("포커스"), this), this), "galleryFocus");
  auto* off = kit::secondaryButton(QStringLiteral("비활성"), this);
  off->setEnabled(false);
  off->setToolTip(QStringLiteral("권한: EXPORT 필요"));
  add(off, "galleryDisabled");
  auto* small = kit::secondaryButton(QStringLiteral("작게 24"), this);
  kit::setButtonSmall(small);
  add(small, "gallerySmall");
  add(kit::iconButton(QStringLiteral("sun"), QStringLiteral("설정"), this), "galleryIcon");  // 캔버스: 해 모양 아이콘 · 설정
  add(new HelpButton(QStringLiteral("위젯 갤러리"), QStringLiteral("디자인 시스템 K10 — 공용 부품의 모든 상태를 한 화면에 보인다."),
                     {}, this),
      "galleryHelp");
  buttons->addStretch(1);
  col->addLayout(buttons);

  // 입력: 기본 · 포커스 · 오류
  auto* inputs = new QGridLayout;
  inputs->setHorizontalSpacing(m::kSpaceLg);
  inputs->setVerticalSpacing(m::kSpaceXs);
  struct Field {
    const char *label, *value, *note, *name;
  };
  const Field fields[] = {{"카메라 이름", "정문 PTZ-01", "기본 · 테두리 ln3(3:1)", "galleryInput"},
                          {"IP 주소", "10.0.4.21", "포커스 · ac 두께 2", "galleryInputFocus"},
                          {"포트 *", "", "필수 · 숫자만", "galleryInputError"}};
  for (int c = 0; c < 3; ++c) {
    const Field& f = fields[c];
    auto* l = label(QString::fromUtf8(f.label), this, m::kTextSm);
    kit::setThemedStyle(l, QStringLiteral("color: {{tx2}};"));
    auto* edit = new QLineEdit(QString::fromUtf8(f.value), this);
    edit->setObjectName(QString::fromLatin1(f.name));
    edit->setFont(uiFont(m::kTextBody));
    inputs->addWidget(l, 0, c);
    inputs->addWidget(edit, 1, c);
    if (c == 2) {
      edit->setPlaceholderText(QStringLiteral("0–65535"));
      edit->setProperty("state", QStringLiteral("error"));
      edit->setAccessibleDescription(QStringLiteral("필수 · 숫자만"));
      // 오류 글: x 12(캔버스 ×) + rect 글자(입력 아래)
      auto* row = new QWidget(this);
      auto* rbox = new QHBoxLayout(row);
      rbox->setContentsMargins(0, 0, 0, 0);
      rbox->setSpacing(m::kSpaceXs);
      auto* icon = new QLabel(row);
      icon->setObjectName(QStringLiteral("galleryInputErrorIcon"));
      icon->setPixmap(iconPixmap(QStringLiteral("x"), m::kIconXs, ThemeManager::instance().color(u"rect"), devicePixelRatioF()));
      connect(&ThemeManager::instance(), &ThemeManager::themeChanged, icon, [icon] {
        icon->setPixmap(
            iconPixmap(QStringLiteral("x"), m::kIconXs, ThemeManager::instance().color(u"rect"), icon->devicePixelRatioF()));
      });
      rbox->addWidget(icon);
      auto* msg = label(QString::fromUtf8(f.note), row, m::kTextSm);
      msg->setProperty("state", QStringLiteral("error"));
      rbox->addWidget(msg);
      rbox->addStretch(1);
      inputs->addWidget(row, 2, c);
    } else {
      auto* n = label(QString::fromUtf8(f.note), this, m::kTextSm);
      kit::setThemedStyle(n, QStringLiteral("color: {{tx3}};"));
      inputs->addWidget(n, 2, c);
    }
  }
  col->addLayout(inputs);

  // 의미 배지
  col->addWidget(heading(QStringLiteral("의미 배지 — 색 + 모양 + 글자(색만으로 구분하지 않음)"), this));
  // 캔버스 Tokens 보드의 아홉 개를 한 줄로(간격 6). 나머지 종류(녹화 공백 · 전환 중 · 정보)는 보드에 없어 갤러리에도
  // 두지 않는다 — 모양 · 색은 KitFidelityTest 가 열두 종류 모두 본다.
  auto* badges = new QHBoxLayout;
  badges->setSpacing(m::kSpaceSm);
  using K = kit::BadgeKind;
  const std::pair<K, const char*> kinds[] = {
      {K::Recording, "REC"}, {K::NotRecording, "녹화 안 됨"}, {K::Event, "모션 14:32"}, {K::Warning, "주의 72%"},
      {K::Error, "끊김"},    {K::Critical, "심각"},           {K::Ok, "정상"},         {K::Selected, "선택됨"},
      {K::Bookmark, "북마크"},
  };
  for (const auto& [k, t] : kinds) badges->addWidget(new kit::Badge(k, QString::fromUtf8(t), this));
  badges->addStretch(1);
  col->addLayout(badges);

  // 글자 척도 · 간격 · 모서리 · 아이콘
  auto* bottom = new QHBoxLayout;
  bottom->setSpacing(m::kSpaceXl);
  auto* type = new QVBoxLayout;
  type->setSpacing(m::kSpaceSm);
  // 캔버스 "글자 크기 · 굵기(본문 Pretendard · 코드 IBM Plex Mono)" — 이 PC 에서 실제로 그리는 글꼴 이름을 적는다
  // (번들하지 않아 대체 순서의 시스템 글꼴이 그린다 — c1 결정 10)
  auto* type_head = heading(QStringLiteral("글자 크기 · 굵기(본문 %1 · 코드 %2)")
                                .arg(QFontInfo(uiFont(m::kTextBody)).family(), QFontInfo(monoFont(m::kTextSm)).family()),
                            this);
  type_head->setObjectName(QStringLiteral("galleryTypeHeading"));
  type->addWidget(type_head);
  type->addWidget(label(QStringLiteral("20 · 빈 상태 제목"), this, m::kTextXl, QFont::DemiBold));
  type->addWidget(label(QStringLiteral("17 · 화면 제목"), this, m::kTextLg, QFont::DemiBold));
  type->addWidget(label(QStringLiteral("15 · 대화 상자 · 패널 제목"), this, m::kTextMd, QFont::DemiBold));
  type->addWidget(label(QStringLiteral("13 · 본문 기본 · 표 · 메뉴"), this, m::kTextBody));
  auto* t12 = label(QStringLiteral("12 · 보조 · 배지 · 표 머리(600)"), this, m::kTextSm);
  kit::setThemedStyle(t12, QStringLiteral("color: {{tx2}};"));
  type->addWidget(t12);
  auto* t11 = label(QStringLiteral("11 · 캡션 · 영상 위 배지(최소)"), this, m::kTextXs);
  kit::setThemedStyle(t11, QStringLiteral("color: {{tx3}};"));
  type->addWidget(t11);
  auto* nums = new QHBoxLayout;
  nums->setSpacing(m::kSpaceLg);
  auto* tnum = label(QStringLiteral("14:32:07.118 · 1,204 Mbps"), this, m::kTextBody);
  QFont tf = tnum->font();
  setTabularNumbers(tf);
  tnum->setFont(tf);
  tnum->setObjectName(QStringLiteral("galleryTnum"));
  nums->addWidget(tnum);
  auto* code = new QLabel(QStringLiteral("S1-08 · Ctrl+K"), this);
  code->setFont(monoFont(m::kTextSm));
  kit::setThemedStyle(code, QStringLiteral("color: {{tx2}};"));
  nums->addWidget(code);
  nums->addStretch(1);
  type->addLayout(nums);
  type->addStretch(1);
  bottom->addLayout(type, 6);

  auto* scale = new QVBoxLayout;
  scale->setSpacing(m::kSpaceMd);
  scale->addWidget(heading(QStringLiteral("간격 4 단위 · 모서리 · 아이콘 12/16/20/24"), this));
  auto* spaces = new QHBoxLayout;
  spaces->setSpacing(m::kSpaceSm);
  for (int v : {m::kSpace2xs, m::kSpaceXs, m::kSpaceSm, m::kSpaceMd, m::kSpaceLg, m::kSpaceXl, m::kSpace2xl, m::kSpace3xl})
    spaces->addWidget(new BoxSample(BoxSample::Space, v, this), 0, Qt::AlignBottom);
  spaces->addStretch(1);
  scale->addLayout(spaces);
  auto* radii = new QHBoxLayout;
  radii->setSpacing(m::kSpaceMd);
  for (int v : {m::kRadiusXs, m::kRadiusSm, m::kRadiusMd, m::kRadiusLg, m::kRadiusXl})
    radii->addWidget(new BoxSample(BoxSample::Radius, v, this));
  radii->addStretch(1);
  scale->addLayout(radii);
  auto* icons = new QHBoxLayout;
  icons->setSpacing(m::kSpaceLg);
  for (int px : {m::kIconXs, m::kIcon, m::kIconMd, m::kIconLg}) icons->addWidget(new IconSample(px, this), 0, Qt::AlignVCenter);
  auto* stroke = label(QStringLiteral("선 = 크기의 1/16(%1px 에서 1px)").arg(m::kIcon), this, m::kTextXs);
  kit::setThemedStyle(stroke, QStringLiteral("color: {{tx3}};"));
  icons->addWidget(stroke);
  icons->addStretch(1);
  scale->addLayout(icons);
  scale->addStretch(1);
  bottom->addLayout(scale, 5);
  col->addLayout(bottom);
  col->addStretch(1);
}

VideoColorStrip::VideoColorStrip(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("videoColorStrip"));
  setAttribute(Qt::WA_StyledBackground);
  // 영상 띠는 테마와 무관하게 늘 어둡다 — vbg 바탕
  setStyleSheet(QStringLiteral("#videoColorStrip { background: %1; }").arg(videoColor(u"vbg").name()));
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(m::kSpace2xl, m::kSpaceXl + m::kSpaceXs, m::kSpace2xl, m::kSpace2xl);
  row->setSpacing(m::kSpace2xl);

  auto* intro = new QVBoxLayout;
  intro->setSpacing(m::kSpaceSm);
  auto* title = label(QStringLiteral("영상 고정색"), this, m::kTextMd, QFont::DemiBold);
  title->setStyleSheet(QStringLiteral("color: %1;").arg(videoColor(u"vtx").name()));
  intro->addWidget(title);
  auto* text = label(QStringLiteral("영상은 두 테마 모두 어둡다. 영상 위 글자 · 배지 · 테두리는 테마와 관계없이 이 값을 쓴다. "
                                    "글자는 반드시 --vov 바탕 위에 둔다(흰 화면 위에서도 대비 5.2 이상)."),
                     this, m::kTextSm);
  text->setWordWrap(true);
  text->setStyleSheet(QStringLiteral("color: %1;").arg(videoColor(u"vtx3").name()));
  intro->addWidget(text);
  intro->addStretch(1);
  auto* intro_box = new QWidget(this);
  intro_box->setLayout(intro);
  intro_box->setFixedWidth(m::kHelpPopupWidth);
  row->addWidget(intro_box);

  // 반은 흰 영상 · 반은 어두운 영상 위의 이름 줄 · OSD · 스트림 칩(선택 테두리 vac 2px + 검정 1px)
  class Sample : public QWidget {
   public:
    using QWidget::QWidget;

   protected:
    void paintEvent(QPaintEvent*) override {
      QPainter p(this);
      const QRect r = rect();
      p.fillRect(QRect(0, 0, r.width() / 2, r.height()), Qt::white);
      p.fillRect(QRect(r.width() / 2, 0, r.width() - r.width() / 2, r.height()), videoColor(u"vbg"));
      const QFont tf = uiFont(m::kTextSm, QFont::DemiBold), bf = uiFont(m::kTextXs, QFont::DemiBold);
      const int bar = QFontMetrics(tf).height() + 2 * (m::kSpaceXs + 1);
      p.fillRect(QRect(0, 0, r.width(), bar), videoColor(u"vov"));
      p.setFont(tf);
      p.setPen(videoColor(u"vtx"));
      p.drawText(QRect(m::kSpaceMd, 0, r.width(), bar), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("정문 PTZ-01"));
      p.setFont(bf);
      p.setPen(videoColor(u"vrec"));
      const QString rec = QStringLiteral("REC");
      const int rw = QFontMetrics(bf).horizontalAdvance(rec);
      p.drawText(QRect(r.width() - m::kSpaceMd - rw, 0, rw, bar), Qt::AlignVCenter, rec);
      p.drawPixmap(r.width() - m::kSpaceMd - rw - m::kSpaceXs - m::kIconXs, (bar - m::kIconXs) / 2,
                   iconPixmap(QStringLiteral("record-fill"), m::kIconXs, videoColor(u"vrecl"), devicePixelRatioF()));
      QFont mono = monoFont(m::kTextXs);
      const QFontMetrics fm(mono);
      p.setFont(mono);
      p.setRenderHint(QPainter::Antialiasing);
      auto chip = [&](const QString& t, const QColor& c, bool left) {
        const int w = fm.horizontalAdvance(t) + 2 * m::kSpaceXs, h = fm.height() + 2;
        const QRect cr(left ? m::kSpaceMd : r.width() - m::kSpaceMd - w, r.height() - m::kSpaceSm - h, w, h);
        p.setPen(Qt::NoPen);
        p.setBrush(videoColor(u"vov"));
        p.drawRoundedRect(cr, m::kRadiusXs, m::kRadiusXs);
        p.setPen(c);
        p.drawText(cr, Qt::AlignCenter, t);
      };
      chip(QStringLiteral("2026-10-23 14:32:07"), videoColor(u"vtx"), true);
      chip(QStringLiteral("SUB 640×360"), videoColor(u"vtx2"), false);
      p.setRenderHint(QPainter::Antialiasing, false);
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(Qt::black, 1));
      p.drawRect(r.adjusted(0, 0, -1, -1));
      p.setPen(QPen(videoColor(u"vac"), 2));
      p.drawRect(QRectF(r).adjusted(2, 2, -2, -2));
    }
  };
  auto* sample = new Sample(this);
  sample->setObjectName(QStringLiteral("videoSample"));
  sample->setFixedSize(m::kDialogSmall - m::kSpace3xl - m::kSpaceXl * 3, (m::kDialogSmall - m::kSpace3xl - m::kSpaceXl * 3) * 9 / 16);
  row->addWidget(sample, 0, Qt::AlignTop);

  auto* grid = new QGridLayout;
  grid->setSpacing(m::kSpaceSm);
  int i = 0;
  for (const auto& [token, use] : kVideoSwatches) {
    grid->addWidget(new SwatchCell(QString::fromLatin1(token), QString::fromUtf8(use), {}, 0, true, this), i / 5, i % 5);
    ++i;
  }
  row->addLayout(grid, 1);
}

}  // namespace nvr::client::ui
