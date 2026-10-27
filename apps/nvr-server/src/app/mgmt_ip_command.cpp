#include "app/mgmt_ip_command.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pwd.h>
#include <unistd.h>
#endif

#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "db/database.h"
#include "integrity/audit_key.h"
#include "integrity/config_mac.h"
#include "integrity/reseal_command.h"
#include "nvrcore/log.h"
#include "nvrstore/keys.h"
#include "record/paths.h"

namespace nvr::server::app {

using nlohmann::json;

namespace {

int usage() {
  std::cerr << "usage: nvr-server [--config <nvr-server.json>] admin mgmt-ip list\n"
               "       nvr-server [--config <nvr-server.json>] admin mgmt-ip add <ip> [--label <이름>] [--kind admin|readonly]\n"
               "       nvr-server [--config <nvr-server.json>] admin mgmt-ip remove <ip>\n";
  return 2;
}

// 감사 행의 행위자 — 서비스 계정이 아닌 명령을 친 OS 사용자(R8.7). Linux 에서 sudo 로 올렸으면 원래 사용자다.
std::string osUserName() {
#ifdef _WIN32
  wchar_t buf[257];
  DWORD n = 257;
  if (!GetUserNameW(buf, &n) || n == 0) return "unknown";
  return record::utf8Path(std::filesystem::path(std::wstring(buf, n - 1)));  // n 은 끝의 NUL 을 센다
#else
  if (const char* s = std::getenv("SUDO_USER"); s && *s) return s;
  if (const passwd* pw = getpwuid(geteuid())) return pw->pw_name;
  return "uid:" + std::to_string(geteuid());
#endif
}

}  // namespace

int runMgmtIpCommand(const Config& cfg, db::Database& db, nvr::store::KeyStore& keys,
                     const std::vector<std::string>& args) {
  if (args.empty()) return usage();
  const std::string& verb = args[0];
  std::string ip, label, kind = "admin";
  if (verb == "list") {
    if (args.size() != 1) return usage();
  } else if (verb == "add" || verb == "remove") {
    if (args.size() < 2) return usage();
    ip = args[1];
    for (size_t i = 2; i < args.size(); ++i) {
      const bool has_value = verb == "add" && i + 1 < args.size();
      if (args[i] == "--label" && has_value)
        label = args[++i];
      else if (args[i] == "--kind" && has_value)
        kind = args[++i];
      else
        return usage();
    }
  } else {
    return usage();
  }

  try {
    // 서버와 같은 감사 키 · 감사 표에 남긴다(admin netfilter off 와 같다).
    auth::AuditLog audit(db, integrity::loadAuditKey(keys));
    auth::AuthOptions auth_opts;
    auth_opts.background = false;
    auth::AuthService auth(db, auth_opts);
    const std::string action = verb == "add" ? "mgmt_ip.recover" : "mgmt_ip.remove";
    const std::string os_user = osUserName();
    const integrity::LocalAdmin who = integrity::checkLocalAdmin();
    auto record = [&](const std::string& result, const std::string& reason, json detail) {
      auth::AuditEvent ev;
      ev.action = action;
      ev.username = os_user;
      ev.target = auth::normalizeSingleHost(ip).value_or(ip);
      ev.result = result;
      ev.reason = reason;
      detail["local"] = true;
      detail["os_user"] = os_user;
      ev.detail = std::move(detail);
      audit.write(ev);
    };

    if (!who.ok) {
      if (verb != "list") record("denied", who.how, {{"kind", kind}});
      nvr::log::json({{"level", "error"},
                      {"event", "mgmt_ip.admin_denied"},
                      {"reason", who.how},
                      {"hint", "로컬 콘솔에서 관리자 권한(Windows: 관리자 권한으로 실행 · Linux: root)으로 실행한다"}});
      return 1;
    }
    if (verb == "list") {
      std::cout << json(auth.mgmtTerminals()).dump(2) << "\n";
      return 0;
    }

    integrity::ConfigMacGuard guard(db, integrity::loadConfigMacKey(keys), cfg.config_file);
    const bool sealed = guard.startupCheck().ok;
    const json before = auth.mgmtTerminals();
    const std::string err = verb == "add" ? auth.addMgmtTerminal(ip, label, kind) : auth.removeMgmtTerminal(ip);
    if (!err.empty()) {
      record("denied", err, {{"kind", kind}, {"local_admin", who.how}});
      nvr::log::json({{"level", "error"}, {"event", "mgmt_ip.admin_rejected"}, {"ip", ip}, {"error", err}});
      return 1;
    }
    // 바꾸기 전에 기록과 맞았으면 이 변경만 봉인한다. 아니면 다음 시동이 설정 MAC 실패로 알린다(확인 뒤 --reseal-config).
    if (sealed) guard.resealAll();
    const json after = auth.mgmtTerminals();
    record("ok", "", {{"before", before}, {"after", after}, {"local_admin", who.how}, {"resealed", sealed}});
    nvr::log::json({{"event", "mgmt_ip." + verb}, {"ip", ip}, {"resealed", sealed}});
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "mgmt_ip.admin_failed"}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::app
