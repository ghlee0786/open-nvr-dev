// 공용 부품 코드(src/ui · src/gridview · src/timeline)의 디자인 시스템 grep 시험.
//   K6 — 상태 기호를 글꼴 글리프로 쓰지 않는다: 컬러 이모지가 될 수 있는 ⚑ ⚠ ⟳ ✓ ✕ ✗ 가 코드(주석 밖)에 없다.
//        (◆ ▲ ● 는 기하 도형 글리프라 이모지가 되지 않아 툴팁 · 표 글에만 허용 — 화면에 그리는 상태는 SVG 아이콘)
//   K8 — 크기 숫자를 직접 쓰지 않는다: 2px 이상의 'Npx' · setFixed/Minimum/Maximum(Size|Width|Height)(숫자) ·
//        setContentsMargins(숫자) · setSpacing(숫자) 가 없다(1px 선 · 0 은 허용). 크기는 ui/metrics.h, QSS 는 템플릿 치환값.
// 예외: ui/theme.cpp(토큰 표 · QSS 템플릿) · ui/metrics.h · ui/motion.h(상수 표).
#include <QDirIterator>
#include <QFile>
#include <QRegularExpression>
#include <gtest/gtest.h>

namespace {

struct Hit {
  QString file;
  int line;
  QString text;
};

// 주석을 뺀 코드 줄마다 re 를 찾는다(// 뒤 · /* */ 줄은 건너뛴다 — 문자열 안의 // 는 공용 코드에 없다)
std::vector<Hit> grepShared(const QRegularExpression& re) {
  std::vector<Hit> hits;
  const QString root = QStringLiteral(NVR_SOURCE_DIR "/apps/nvr-client/src/");
  for (const char* sub : {"ui", "gridview", "timeline"}) {
    for (QDirIterator it(root + QLatin1StringView(sub), {QStringLiteral("*.cpp"), QStringLiteral("*.h")}, QDir::Files,
                         QDirIterator::Subdirectories);
         it.hasNext();) {
      const QString path = it.next();
      if (path.endsWith(QStringLiteral("/ui/theme.cpp")) || path.endsWith(QStringLiteral("/ui/metrics.h")) ||
          path.endsWith(QStringLiteral("/ui/motion.h")))
        continue;
      QFile f(path);
      if (!f.open(QIODevice::ReadOnly)) continue;
      const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
      bool block = false;
      for (int i = 0; i < lines.size(); ++i) {
        QString code = lines[i];
        if (block) {
          const auto end = code.indexOf(QStringLiteral("*/"));
          if (end < 0) continue;
          code = code.mid(end + 2);
          block = false;
        }
        if (const auto c = code.indexOf(QStringLiteral("//")); c >= 0) code.truncate(c);
        if (const auto b = code.indexOf(QStringLiteral("/*")); b >= 0) {
          block = !code.mid(b).contains(QStringLiteral("*/"));
          code.truncate(b);
        }
        if (re.match(code).hasMatch()) hits.push_back({path.mid(root.size()), i + 1, lines[i].trimmed()});
      }
    }
  }
  return hits;
}

std::string describe(const std::vector<Hit>& hits) {
  std::string out;
  for (const auto& h : hits) out += h.file.toStdString() + ':' + std::to_string(h.line) + "  " + h.text.toStdString() + '\n';
  return out;
}

}  // namespace

TEST(DesignRules, SharedCodeHasNoEmojiProneGlyphs) {
  static const QRegularExpression re(QStringLiteral("[\\x{2691}\\x{26A0}\\x{27F3}\\x{2713}\\x{2715}\\x{2717}]"));
  const auto hits = grepShared(re);
  EXPECT_TRUE(hits.empty()) << describe(hits);
}

TEST(DesignRules, SharedCodeHasNoRawSizes) {
  static const QRegularExpression re(QStringLiteral(
      "((?<![%\\w.])([2-9]|\\d{2,})px\\b)"  // %3px 같은 .arg() 자리는 허용
      "|(set(Fixed|Minimum|Maximum)(Size|Width|Height)\\(\\s*([2-9]|\\d{2,})\\s*[,)])"
      "|(setContentsMargins\\(\\s*[1-9])"
      "|(setSpacing\\(\\s*[1-9])"));
  const auto hits = grepShared(re);
  EXPECT_TRUE(hits.empty()) << describe(hits);
}
