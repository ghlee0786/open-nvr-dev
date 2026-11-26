#include "app/startup_check.h"

#include <filesystem>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <kcrypto/kcrypto.h>
#include <nlohmann/json.hpp>

#include "nvrcore/edition.h"

namespace nvr::client::app {

namespace fs = std::filesystem;
using integrity::Profile;
using integrity::Verdict;

namespace {

QString joinFailures(const integrity::Report& r) {
  QStringList out;
  for (const std::string& f : r.failures) out << QString::fromStdString(f);
  if (out.size() > 3) out = out.mid(0, 3) << QStringLiteral("… 외 %1건").arg(r.failures.size() - 3);
  return out.join(QStringLiteral(" · "));
}

// 기계 설정의 프로파일(없거나 읽지 못하면 standard, 모르는 값은 설정 오류 — 거부)
std::optional<Profile> machineProfile() {
#ifdef _WIN32
  const QString path = qEnvironmentVariable("ProgramData") + QStringLiteral("/OpenNVR/Client/client-machine.json");
#else
  const QString path = QStringLiteral("/etc/opennvr/client-machine.json");
#endif
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return Profile::Standard;
  const nlohmann::json j = nlohmann::json::parse(f.readAll().toStdString(), nullptr, false);
  if (!j.is_object() || !j.contains("product") || !j["product"].is_object() || !j["product"].contains("profile"))
    return Profile::Standard;
  const auto& v = j["product"]["profile"];
  return v.is_string() ? integrity::parseProfile(v.get<std::string>()) : std::nullopt;
}

}  // namespace

StartupCheck judgeStartup(bool kc_ok, bool manifest_found, bool require_manifest, const integrity::Report& report,
                          Profile profile) {
  using R = StartupCheck::Result;
  if (!kc_ok) return {R::Refuse, QStringLiteral("암호 모듈 자체시험(kc_init)에 실패해 시작하지 않습니다")};
  if (!manifest_found)
    return require_manifest ? StartupCheck{R::Refuse, QStringLiteral("설치 무결성 목록(manifest.json)이 없어 시작하지 않습니다")}
                            : StartupCheck{R::Unverified, {}};
  switch (integrity::judge(report, profile)) {
    case Verdict::Pass: return {R::Pass, {}};
    case Verdict::Modified:
      return {R::Modified, QStringLiteral("⚠ 비평가 구성 — 바뀐 제3자 라이브러리: %1").arg(joinFailures(report))};
    case Verdict::Refuse: break;
  }
  return {R::Refuse, QStringLiteral("설치 파일이 변조되어 시작하지 않습니다: %1").arg(joinFailures(report))};
}

StartupCheck runStartupCheck() {
  const bool kc_ok = kc_init() == KC_OK;
  const std::optional<Profile> profile = machineProfile();
  if (!profile)
    return {StartupCheck::Result::Refuse, QStringLiteral("기계 설정(client-machine.json)의 product.profile 값을 모릅니다")};
  fs::path dir = QCoreApplication::applicationDirPath().toStdWString();
  if (!fs::exists(dir / integrity::kManifestFile) && fs::exists(dir.parent_path() / integrity::kManifestFile))
    dir = dir.parent_path();
  const bool found = fs::exists(dir / integrity::kManifestFile);
  const bool dev = nvr::Edition::current().isDev();
  integrity::Report report;
  if (kc_ok && found)
    report = integrity::IntegrityService(dev ? integrity::Mode::Dev : integrity::modeFromModuleInfo()).verifyInstall(dir);
  return judgeStartup(kc_ok, found, !dev, report, *profile);
}

}  // namespace nvr::client::app
