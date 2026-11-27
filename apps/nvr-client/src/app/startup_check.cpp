#include "app/startup_check.h"

#include <filesystem>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QMutex>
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

QString machineConfigPath() {
#ifdef _WIN32
  return qEnvironmentVariable("ProgramData") + QStringLiteral("/OpenNVR/Client/client-machine.json");
#else
  return QStringLiteral("/etc/opennvr/client-machine.json");
#endif
}

QMutex g_last_mu;
std::optional<StartupCheck> g_last;

StartupCheck remember(StartupCheck c) {
  QMutexLocker lock(&g_last_mu);
  g_last = c;
  return c;
}

}  // namespace

std::optional<Profile> machineProfileFrom(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return Profile::Standard;
  const nlohmann::json j = nlohmann::json::parse(f.readAll().toStdString(), nullptr, false);
  if (!j.is_object() || !j.contains("profile")) return Profile::Standard;
  const auto& v = j["profile"];
  return v.is_string() ? integrity::parseProfile(v.get<std::string>()) : std::nullopt;
}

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

std::optional<StartupCheck> lastStartupCheck() {
  QMutexLocker lock(&g_last_mu);
  return g_last;
}

fs::path installDir() {
  fs::path dir = QCoreApplication::applicationDirPath().toStdWString();
  if (!fs::exists(dir / integrity::kManifestFile) && fs::exists(dir.parent_path() / integrity::kManifestFile))
    dir = dir.parent_path();
  return dir;
}

StartupCheck runStartupCheck(StartupRun run) {
  const bool kc_ok = (run == StartupRun::Manual ? kc_selftest() : kc_init()) == KC_OK;
  const std::optional<Profile> profile = machineProfileFrom(machineConfigPath());
  if (!profile)
    return remember({StartupCheck::Result::Refuse, QStringLiteral("기계 설정(client-machine.json)의 profile 값을 모릅니다")});
  const fs::path dir = installDir();
  const bool found = fs::exists(dir / integrity::kManifestFile);
  const bool dev = nvr::Edition::current().isDev();
  integrity::Report report;
  if (kc_ok && found)
    report = integrity::IntegrityService(dev ? integrity::Mode::Dev : integrity::modeFromModuleInfo()).verifyInstall(dir);
  return remember(judgeStartup(kc_ok, found, !dev, report, *profile));
}

}  // namespace nvr::client::app
