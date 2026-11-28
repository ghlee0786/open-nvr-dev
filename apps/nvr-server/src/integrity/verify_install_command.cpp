#include "integrity/verify_install_command.h"

#include <nlohmann/json.hpp>

#include "integrity/integrity_monitor.h"

namespace nvr::server::integrity {

int runVerifyInstall(const std::filesystem::path& install_dir, nvr::integrity::Mode mode, nvr::integrity::Profile profile,
                     std::ostream& out) {
  IntegrityMonitor::Options o;
  o.install_dir = install_dir;
  o.mode = mode;
  o.require_manifest = true;  // 설치판은 매니페스트를 늘 넣는다
  o.profile = profile;
  IntegrityMonitor m(o, nullptr, nullptr);
  const auto verdict = m.startupCheck();
  const char* name = verdict == nvr::integrity::Verdict::Pass       ? "pass"
                     : verdict == nvr::integrity::Verdict::Modified ? "modified"
                                                                    : "refuse";
  nlohmann::json j = toJson(m.status());
  j["verdict"] = name;
  j["install_dir"] = std::string(reinterpret_cast<const char*>(install_dir.u8string().c_str()));
  out << j.dump(2) << "\n";
  return verdict == nvr::integrity::Verdict::Refuse ? 1 : 0;
}

}  // namespace nvr::server::integrity
