#include "integrity/profile_command.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "db/database.h"
#include "integrity/audit_key.h"
#include "integrity/config_mac.h"
#include "integrity/reseal_command.h"
#include "nvrcore/log.h"
#include "nvrstore/keys.h"

namespace nvr::server::integrity {

namespace fs = std::filesystem;

namespace {

// 키 순서를 지켜 다시 쓴다(사람이 고치는 파일이라 diff 가 작게). 같은 폴더의 임시 파일에 쓰고 바꿔 넣는다.
void writeProfile(const fs::path& file, std::string_view profile) {
  std::ifstream in(file, std::ios::binary);
  if (!in) throw std::runtime_error("설정 파일을 열 수 없다");
  auto j = nlohmann::ordered_json::parse(in, nullptr, false);
  in.close();
  if (!j.is_object()) throw std::runtime_error("설정 파일이 JSON 객체가 아니다");
  if (!j.contains("product") || !j["product"].is_object()) j["product"] = nlohmann::ordered_json::object();
  j["product"]["profile"] = std::string(profile);
  fs::path tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump(2) << "\n";
    if (!out.flush()) throw std::runtime_error("설정 파일을 쓸 수 없다");
  }
  fs::rename(tmp, file);
}

}  // namespace

int runSetProfile(const app::Config& cfg, const std::string& passphrase, nvr::integrity::Profile profile) {
  const std::string to(nvr::integrity::profileName(profile));
  try {
    if (cfg.config_file.empty()) {
      nvr::log::json({{"level", "error"}, {"event", "integrity.set_profile_failed"}, {"error", "설정 파일이 없다 — --config 로 준다"}});
      return 1;
    }
    // reseal_command.cpp 와 같은 길로 연다 — 서버가 읽는 같은 감사 표에 남는다.
    fs::create_directories(cfg.data_dir / "keys");
    auto keystore =
        nvr::store::KeyStore::openOrCreate(cfg.data_dir / "keys" / "kek.bin", passphrase, cfg.kek_iterations);
    auto db = db::Database::open(cfg.data_dir / "nvr.db");
    auth::AuditLog audit(*db, loadAuditKey(*keystore, cfg.data_dir / "keys" / "audit.key"));

    auth::AuditEvent ev;
    ev.action = "config.profile";
    ev.target = "product.profile";
    ev.detail = {{"from", cfg.product.profile}, {"to", to}};
    const LocalAdmin who = checkLocalAdmin();
    if (!who.ok) {
      ev.result = "denied";
      ev.reason = who.how;
      audit.write(ev);
      nvr::log::json({{"level", "error"},
                      {"event", "integrity.set_profile_denied"},
                      {"reason", who.how},
                      {"hint", "로컬 콘솔에서 관리자 권한(Windows: 관리자 권한으로 실행 · Linux: root)으로 실행한다"}});
      return 1;
    }
    ev.detail["local_admin"] = who.how;

    // 이미 서버 밖에서 바뀐 설정을 프로파일 변경이 함께 봉인해 덮지 않게, 먼저 지금 기록과 맞는지 본다.
    ConfigMacGuard guard(*db, loadConfigMacKey(*keystore), cfg.config_file);
    if (const auto before = guard.startupCheck(); !before.ok) {
      ev.result = "failed";
      ev.reason = "config_mismatch";
      ev.detail["mismatched"] = before.mismatched;
      audit.write(ev);
      nvr::log::json({{"level", "error"},
                      {"event", "integrity.set_profile_failed"},
                      {"mismatched", before.mismatched},
                      {"hint", "의도한 변경이면 먼저 nvr-server --config <파일> --reseal-config"}});
      return 1;
    }
    writeProfile(cfg.config_file, to);
    guard.resealAll();
    audit.write(ev);
    nvr::log::json({{"event", "integrity.profile_set"}, {"from", cfg.product.profile}, {"to", to}});
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "integrity.set_profile_failed"}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::integrity
