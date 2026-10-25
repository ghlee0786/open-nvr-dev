#include "ui/motion.h"

#include <QSettings>

#include "common/paths.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace nvr::client::ui::motion {

bool reducedMotion() {
  // 앱 설정이 있으면 그것(켬 · 끔 모두), 없으면 Windows "애니메이션 효과 표시"
  const QVariant app = QSettings(appDataDir() + QStringLiteral("/client.ini"), QSettings::IniFormat)
                           .value(QStringLiteral("ui/reduce_motion"));
  if (app.isValid()) return app.toBool();
#ifdef _WIN32
  BOOL animate = TRUE;
  if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) return !animate;
#endif
  return false;
}

int duration(int m) { return reducedMotion() ? kM0 : m; }

}  // namespace nvr::client::ui::motion
