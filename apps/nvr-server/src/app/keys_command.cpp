// nvr-server keys <init|rotate-kek|rotate-kwk|escrow-export|backup|restore>(PRD R1.5 키 관리 · 에스크로 · 키 백업 · 복원).
// 키 자료를 다루므로 서버 로컬 콘솔의 OS 관리자만 돌린다. 복구 패스프레이즈는 설정 · 환경 변수 · 명령줄로 받지 않고
// 콘솔에서 화면에 보이지 않게 읽는다.
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "app/keys_platform.h"
#include "app/node_keys.h"
#include "app/server.h"
#include "db/repos.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace nvr::server::app {

namespace fs = std::filesystem;

namespace {

constexpr int kMaxBackupRetentionDays = 35;  // 키 백업 보관 기간 B 의 상한(PRD R1.5)

void wipe(std::string& s) {
  if (!s.empty()) kc_secure_zero(s.data(), s.size());
  s.clear();
}

// 키 백업 보관 기간 B 의 기본값 — 카메라 보존 기간의 최댓값(상한 35일).
int defaultBackupRetention(db::Database& db) {
  int days = 0;
  for (const auto& c : db::CameraRepo(db).list()) days = std::max(days, c.recording.retention_days);
  return std::clamp(days, 0, kMaxBackupRetentionDays);
}

int usage() {
  std::cerr << "usage: nvr-server [--config <파일>] keys init\n"
               "       nvr-server [--config <파일>] keys rotate-kek\n"
               "       nvr-server [--config <파일>] keys rotate-kwk --to <dpapi-machine|systemd-creds|test-passphrase>\n"
               "       nvr-server [--config <파일>] keys escrow-export --out <파일|폴더>\n"
               "       nvr-server [--config <파일>] keys backup [--dir <폴더>] [--retention-days <일>]\n"
               "       nvr-server [--config <파일>] keys restore --escrow <파일> --backup <.nkb>\n";
  return 2;
}

}  // namespace

int runKeysCommand(const Config& cfg, const std::vector<std::string>& args) {
  if (args.empty()) return usage();
  const std::string& cmd = args[0];
  static const std::map<std::string, std::vector<std::string>> kAllowed = {
      {"init", {}},
      {"rotate-kek", {}},
      {"rotate-kwk", {"--to"}},
      {"escrow-export", {"--out"}},
      {"backup", {"--dir", "--retention-days"}},
      {"restore", {"--escrow", "--backup"}}};
  const auto allowed = kAllowed.find(cmd);
  if (allowed == kAllowed.end()) return usage();
  std::map<std::string, std::string> opt;
  for (size_t i = 1; i < args.size(); i += 2) {
    if (i + 1 >= args.size() ||
        std::find(allowed->second.begin(), allowed->second.end(), args[i]) == allowed->second.end())
      return usage();
    opt[args[i]] = args[i + 1];
  }
  auto has = [&](const char* k) { return opt.count(k) > 0; };
  if ((cmd == "rotate-kwk" && !has("--to")) || (cmd == "escrow-export" && !has("--out")) ||
      (cmd == "restore" && (!has("--escrow") || !has("--backup"))))
    return usage();

  // 시험 모드(개발 빌드 전용 — 운영 빌드는 main 이 먼저 거부한다)는 시험이 관리자 권한 없이 돌 수 있게 확인을 건너뛴다.
  std::string why;
  if (!cfg.test_mode && !localAdminConsole(&why)) {
    nvr::log::json({{"level", "error"}, {"event", "keys.denied"}, {"command", cmd}, {"error", why}});
    std::cerr << "nvr-server keys " << cmd << ": " << why << "\n";
    return 1;
  }

  try {
    if (cmd == "restore") {
      if (fs::exists(cfg.data_dir / "keys" / "keys.db")) {
        nvr::log::json({{"level", "error"}, {"event", "keys.restore_failed"}, {"error", "이미 keys.db 가 있다"}});
        return 1;
      }
      auto provider = makeKwkProvider(cfg.key_store);
      std::string pass = readConsoleSecret("복구 패스프레이즈: ");
      auto ks = nvr::store::KeyStore::restore(cfg.data_dir, *provider, record::fromUtf8(opt["--escrow"]), pass,
                                              record::fromUtf8(opt["--backup"]));
      wipe(pass);
      nvr::log::json({{"event", "keys.restored"}, {"node", ks->nodeId()}, {"kek_id", ks->kekId()}});
      return 0;
    }

    // rotate-kwk 의 새 공급자는 이후 KeyStore 의 공급자가 되므로 KeyStore(opened)보다 먼저 만들어 나중에 닫는다.
    std::unique_ptr<nvr::store::IKwkProvider> next;
    if (cmd == "rotate-kwk") next = makeKwkProvider(KeyStoreConfig{opt["--to"], cfg.key_store.test_passphrase});
    auto opened = openKeys(cfg);
    auto& keys = *opened.keys;

    if (cmd == "init") {
      nvr::log::json({{"event", "keys.init"}, {"node", keys.nodeId()}, {"kek_id", keys.kekId()},
                      {"kwk_provider", opened.provider->name()}});
    } else if (cmd == "rotate-kek") {
      const auto r = keys.rotateKek([](const nvr::store::KekRotation& p) {
        nvr::log::json({{"event", "keys.rotate_kek_progress"}, {"done", p.done_rows}, {"total", p.total_rows}});
      });
      nvr::log::json({{"event", "keys.rotate_kek"}, {"state", r.state}, {"kek_id", r.kek_id}, {"old_kek_id", r.old_kek_id}});
      if (r.state == "escrow_required")
        std::cerr << "새 KEK 의 에스크로가 없다 — nvr-server keys escrow-export --out <폴더> 뒤 keys rotate-kek 를 다시 돌린다.\n";
    } else if (cmd == "rotate-kwk") {
      keys.rotateKwk(*next);
      nvr::log::json({{"event", "keys.rotate_kwk"}, {"from", opened.provider->name()}, {"to", next->name()}});
      std::cerr << "설정 파일의 key_store.provider 를 \"" << next->name() << "\" 로 바꾼 뒤 서버를 시작한다.\n";
    } else if (cmd == "escrow-export") {
      std::string pass = readConsoleSecret("새 복구 패스프레이즈(20자 이상): ");
      std::string again = readConsoleSecret("한 번 더: ");
      const bool same = pass == again;
      wipe(again);
      if (!same) {
        wipe(pass);
        nvr::log::json({{"level", "error"}, {"event", "keys.escrow_failed"}, {"error", "두 입력이 다르다"}});
        return 1;
      }
      const auto path = keys.exportEscrow(record::fromUtf8(opt["--out"]), pass);
      wipe(pass);
      nvr::log::json({{"event", "keys.escrow_exported"}, {"path", record::utf8Path(path)}, {"kek_id", keys.kekId()}});
    } else if (cmd == "backup") {
      const int days =
          has("--retention-days") ? std::atoi(opt["--retention-days"].c_str()) : defaultBackupRetention(*opened.db);
      const auto b = keys.backup(days, has("--dir") ? record::fromUtf8(opt["--dir"]) : fs::path());
      nvr::log::json({{"event", "keys.backup"},
                      {"path", record::utf8Path(b.path)},
                      {"created_us", b.created_us},
                      {"expires_us", b.expires_us}});
    }
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "keys.failed"}, {"command", cmd}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::app
