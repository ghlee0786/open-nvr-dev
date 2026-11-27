#pragma once
// 정보 창 — 클라이언트 자기 형상 출력(PRD R21.3 · R21.8 · 3401, U-019 V5).
//   제품 · 버전 · 빌드 · 커밋 · 빌드 시각(UTC) · 프리셋 · 실행 파일(nvr-client · kcrypto 공유 라이브러리) SHA-256 ·
//   manifest.json SHA-256 · kc_module_info · 무결성 구성(시동 검사 결과)을 읽기 전용 글로 보인다(사용자가 바꿀 수 없다).
//   [지금 검증] 은 암호 모듈 재시험(kc_selftest) + 패키지 무결성을 작업 스레드에서 다시 돌린다(GUI 를 막지 않는다).
#include <functional>
#include <optional>
#include <vector>

#include <QDialog>
#include <QString>

#include "app/startup_check.h"
#include "nvrcore/edition.h"

class QPlainTextEdit;
class QPushButton;

namespace nvr::client::app {

// 클라이언트 형상 값(서버 productIdentity 와 같은 모양). 해시를 계산하지 못한 값은 빈 문자열.
struct Identity {
  struct Binary {
    QString name, version, sha256;
  };
  QString product, version, build, commit, build_time_utc, preset;
  std::vector<Binary> binaries;  // 실행 중인 exe · kcrypto 공유 라이브러리(정적으로 묶였으면 exe 하나)
  QString manifest_sha256;       // 설치 폴더의 manifest.json(없으면 빈 문자열)
  QString kcrypto_module_info;
};

// 프로세스에서 한 번 계산해 둔다(파일 해시가 들어가므로 작업 스레드에서 부른다)
const Identity& clientIdentity();

// 무결성 구성 한 줄 — 시동 · 지금 검증 결과
QString describeConfiguration(const std::optional<StartupCheck>& check);

class AboutDialog : public QDialog {
 public:
  struct Deps {
    std::function<Identity()> identity = [] { return clientIdentity(); };
    std::function<StartupCheck()> verify = [] { return runStartupCheck(StartupRun::Manual); };
    std::optional<StartupCheck> last = lastStartupCheck();  // 없으면 「검사하지 않음」
    bool dev = nvr::Edition::current().isDev();
    bool can_verify = false;  // [지금 검증] 은 로그인 사용자가 system.config 일 때만(PRD 2459 「관리자가」) — 결과 보기는 누구나
  };
  AboutDialog(Deps deps, QWidget* parent = nullptr);
  // 아직 도는 작업 스레드가 끝날 때까지 기다린다 — 앱 종료 중에 스레드를 남기지 않는다(리뷰 184c MINOR)
  ~AboutDialog() override;

 private:
  void render();
  void verifyNow();

  Deps deps_;
  QPlainTextEdit* text_ = nullptr;
  QPushButton* verify_ = nullptr;
  bool have_identity_ = false;
  Identity identity_;
  std::optional<StartupCheck> check_;
};

}  // namespace nvr::client::app
