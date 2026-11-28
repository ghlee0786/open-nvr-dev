#include "app/setup_command.h"

#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>

#include "app/node_audit.h"
#include "app/node_keys.h"
#include "app/server.h"
#include "auth/audit_log.h"
#include "integrity/config_mac.h"
#include "app/setup_checks.h"
#include "nvrtls/cert_store.h"
#include "db/repos.h"
#include "net/netfilter.h"
#include "onvif/camera_scope.h"
#include "nvrcore/edition.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using ojson = nlohmann::ordered_json;

namespace {

fs::path fromU8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string toU8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

std::vector<std::string> splitList(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  auto flush = [&] {
    const auto b = cur.find_first_not_of(" \t"), e = cur.find_last_not_of(" \t");
    if (b != std::string::npos) out.push_back(cur.substr(b, e - b + 1));
    cur.clear();
  };
  for (char c : s) {
    if (c == ',' || c == ';' || c == '\n')
      flush();
    else
      cur += c;
  }
  flush();
  return out;
}

std::string readFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

// 덮어써 지운다(비밀 파일)
void wipeFile(const fs::path& p) {
  std::error_code ec;
  const auto n = fs::file_size(p, ec);
  if (!ec) {
    std::ofstream f(p, std::ios::binary | std::ios::in | std::ios::out);
    f << std::string(static_cast<size_t>(n), '\0');
  }
  fs::remove(p, ec);
}

bool writeFile(const fs::path& p, const std::string& body) {
  const fs::path tmp = p.string() + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << body;
    if (!f.good()) return false;
  }
  std::error_code ec;
  fs::rename(tmp, p, ec);
  return !ec;
}

// 이중화 설치(첫 노드 · 합류 노드 · 증인) 결과에 늘 붙인다 — 첫 노드의 상대 목록은 합류 때 node_id 와 함께 생기고(J2) 하트비트 ·
// 임대 대상은 시작할 때 읽는다.
constexpr char kRestartNotice[] =
    "합류가 끝나면 첫 노드를 한 번 다시 시작하세요 — 다시 시작하는 몇 초 동안 첫 노드의 녹화가 끊깁니다.";

// 일회용 첫 관리자 비밀번호 — 20자, 대문자 · 소문자 · 숫자 · 기호를 하나 이상(R8.5 조합 규칙). 난수는 kcrypto.
std::string oneTimePassword() {
  static const std::string sets[] = {"ABCDEFGHJKLMNPQRSTUVWXYZ", "abcdefghijkmnopqrstuvwxyz", "23456789", "#%+=@!"};
  uint8_t r[20];
  if (kc_random(r, sizeof r) != KC_OK) throw std::runtime_error("일회용 비밀번호 난수 실패");
  std::string out;
  for (size_t i = 0; i < sizeof r; ++i) {
    const auto& set = sets[i < 4 ? i : r[i] % 3];  // 앞 네 글자가 네 종류를 채운다
    out += set[r[i] % set.size()];
  }
  return out;
}

}  // namespace

int runSetupCommand(const fs::path& config_file, const fs::path& answers, std::ostream& out) {
  std::map<std::string, std::string> v;
  try {
    const auto j = nlohmann::json::parse(readFile(answers));
    if (!j.is_object()) throw std::runtime_error("객체가 아니다");
    for (const auto& [k, x] : j.items()) {
      if (x.is_string())
        v[k] = x.get<std::string>();
      else if (x.is_number() || x.is_boolean())
        v[k] = x.dump();
    }
  } catch (const std::exception&) {
    out << nlohmann::json{{"applied", false}, {"error", "값 JSON 을 읽지 못했다"}}.dump() << "\n";
    return 2;
  }
  if (!v.count("Scope")) v["Scope"] = "*";
  const auto items = checkSetup(v);
  nlohmann::json result = {{"items", nlohmann::json::array()}, {"applied", false}};
  bool failed = false;
  for (const auto& i : items) {
    result["items"].push_back({{"key", i.key}, {"result", i.result}, {"reason", i.reason}});
    failed = failed || i.result == "error";
  }
  auto finish = [&](int rc) {
    out << result.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
    return rc;
  };
  if (failed) return finish(1);

  const bool existed = fs::exists(config_file);  // 다시 설정(업그레이드 KeepSettings=0) — 일회용 비밀번호를 만들지 않고 MAC 을 다시 봉인
  nlohmann::json notices = nlohmann::json::array();
  ojson c = ojson::object();
  if (existed) {
    c = ojson::parse(readFile(config_file), nullptr, false);
    if (!c.is_object()) {
      result["error"] = "있는 설정 파일을 읽지 못했다";
      return finish(1);
    }
  }
  auto has = [&](const char* k) { return v.count(k) && !v[k].empty(); };
  auto obj = [&](const char* k) -> ojson& {
    if (!c.contains(k) || !c[k].is_object()) c[k] = ojson::object();
    return c[k];
  };
  const bool witness = v["InstallType"] == "witness";
  if (has("Profile")) obj("product")["profile"] = v["Profile"];
  if (has("InstallType")) obj("cluster")["role"] = witness ? "witness" : "member";
  if (has("DataDir")) c["data_dir"] = v["DataDir"];
  std::vector<std::pair<int, std::string>> vols;
  for (const auto& [k, x] : v)
    if (k.rfind("Volume", 0) == 0 && k.size() > 6 && std::all_of(k.begin() + 6, k.end(), ::isdigit) && !x.empty())
      vols.emplace_back(std::stoi(k.substr(6)), x.substr(0, x.find(';')));
  std::sort(vols.begin(), vols.end());
  if (!vols.empty() && !witness) {
    ojson list = ojson::array();
    for (const auto& [n, path] : vols) {
      ojson e = {{"path", path}};
      // 할당 "%" 는 볼륨 한도 max_use_pct(50~99 로 자름 — PUT /storage/volumes 와 같은 범위). GB 할당은 아직 적용하지 않는다.
      const std::string spec = v["Volume" + std::to_string(n)];
      if (const auto semi = spec.find(';'); semi != std::string::npos && spec.back() != '%' && semi + 1 < spec.size())
        notices.push_back("Volume" + std::to_string(n) + ": GB 할당(" + spec.substr(semi + 1) +
                          ")은 쓰지 않습니다 — 볼륨 한도는 % 만 받습니다(설치 뒤 저장소 화면에서 정하세요).");
      if (const auto semi = spec.find(';'); semi != std::string::npos && spec.back() == '%') {
        try {
          e["max_use_pct"] = std::clamp(std::stoi(spec.substr(semi + 1)), 50, 99);
        } catch (const std::exception&) {
        }
      }
      list.push_back(e);
    }
    c["volumes"] = list;
  }
  if (has("RetentionDays") && !witness) obj("bootstrap")["retention_days"] = std::stoi(v["RetentionDays"]);
  const std::string tls_mode = v.count("TlsMode") ? v["TlsMode"] : "";
  if (tls_mode == "pfx" || tls_mode == "pem" || tls_mode == "csr")
    notices.push_back("인증서(TlsMode=" + tls_mode + ")는 설치 뒤 관리자 콘솔에서 nvr-server --import-cert 로 넣으세요.");
  if (v.count("CameraCidrs") && !witness) obj("bootstrap")["camera_subnets"] = splitList(v["CameraCidrs"]);
  if (v.count("ClientCidrs") && !witness) obj("bootstrap")["client_cidrs"] = splitList(v["ClientCidrs"]);
  const std::pair<const char*, const char*> ports[] = {{"ApiPort", "api_port"}, {"MediaPort", "media_port"}, {"PeerPort", "peer_port"}};
  for (const auto& [key, field] : ports)
    if (has(key)) c[field] = std::stoi(v[key]);
  if (has("AdminUser") && !witness) obj("bootstrap")["admin_username"] = v["AdminUser"];
  // 첫 로그인 때 비밀번호 변경(R22.13): 일회용 비밀번호면 늘, 운영자가 준 비밀번호면 AdminMustChange(기본 1)
  if (!witness) obj("bootstrap")["admin_must_change"] = !has("AdminPasswordFile") || v["AdminMustChange"] != "0";
  if (v.count("MgmtIps") && !witness) obj("bootstrap")["mgmt_ips"] = splitList(v["MgmtIps"]);
  if (has("KeyProvider")) obj("key_store")["provider"] = v["KeyProvider"];
  if (has("NodeName")) obj("node")["name"] = v["NodeName"];
  if (has("Priority")) obj("cluster")["priority"] = std::stoi(v["Priority"]);
  if (has("AutoFailback")) obj("cluster")["auto_failback"] = v["AutoFailback"] == "1" || v["AutoFailback"] == "true";
  if (v.count("NtpServers")) obj("time")["ntp_servers"] = splitList(v["NtpServers"]);
  if (has("LogLevel")) obj("log")["level"] = v["LogLevel"];
  c.erase("bootstrap_admin_password");  // 비밀번호는 설정 파일에 두지 않는다(R22.13)

  fs::path data = c.contains("data_dir") && c["data_dir"].is_string() ? fromU8(c["data_dir"].get<std::string>())
                                                                      : nvr::Edition::current().defaultDataDir();
  if (data.is_relative()) data = config_file.parent_path() / data;  // 설정 파일 폴더 기준(loadConfig 와 같이)
  std::error_code ec;
  fs::create_directories(data, ec);
  // 비밀번호 파일을 쓰기 전에 데이터 폴더를 잠근다 — 파일은 그 ACL 을 물려받는다(R22.13 · R22.1)
  if (std::string why; !restrictDataDir(data, &why)) {
    result["error"] = why;
    return finish(1);
  }
  if (!witness) {
    if (has("AdminPasswordFile")) {
      const fs::path src = fromU8(v["AdminPasswordFile"]);
      std::string pw = readFile(src);
      const bool ok = writeFile(data / "admin-password.txt", std::string(trimSecret(pw)));
      std::fill(pw.begin(), pw.end(), '\0');
      wipeFile(src);
      if (!ok) {
        result["error"] = "관리자 비밀번호를 데이터 폴더로 넘기지 못했다";
        return finish(1);
      }
    } else if (!existed && !fs::exists(data / "admin-password.txt") && !fs::exists(data / "bootstrap-admin-password.txt")) {
      if (kc_get_state() != KC_STATE_APPROVED && kc_init() != KC_OK) {
        result["error"] = "암호 모듈을 시작하지 못해 일회용 비밀번호를 만들 수 없다";
        return finish(1);
      }
      std::string pw = oneTimePassword();
      const bool ok = writeFile(data / "bootstrap-admin-password.txt", pw);
      std::fill(pw.begin(), pw.end(), '\0');
      if (!ok) {
        result["error"] = "일회용 비밀번호 파일을 쓰지 못했다";
        return finish(1);
      }
      result["one_time_password_file"] = toU8(data / "bootstrap-admin-password.txt");
    }
  }
  if (!config_file.parent_path().empty()) fs::create_directories(config_file.parent_path(), ec);
  if (!writeFile(config_file, c.dump(2) + "\n")) {
    result["error"] = "설정 파일을 쓰지 못했다";
    return finish(1);
  }
  const std::string type = v["InstallType"];
  if (type == "ha-first" || type == "ha-join" || witness) notices.push_back(kRestartNotice);
  // TlsMode self: REST 자체 서명 인증서(키 저장소를 처음 연다 · SAN = TlsSan · CN = NodeName). 설치판이 관리자로 부르므로 자동 생성으로
  // 한다(감사는 시스템). 이미 인증서가 있으면 그대로.
  if (tls_mode == "self" && !witness && !fs::exists(data / "tls" / "active.pem")) {
    try {
      if (kc_get_state() != KC_STATE_APPROVED && kc_init() != KC_OK) throw std::runtime_error("암호 모듈을 시작하지 못했다");
      const Config cfg = loadConfig(config_file, {});
      CertCommand cmd;
      cmd.common_name = v.count("NodeName") ? v["NodeName"] : "";
      cmd.san = splitList(v.count("TlsSan") ? v["TlsSan"] : "");
      cmd.automatic = true;
      if (runCertCommand(cfg, cmd) != 0) throw std::runtime_error("자체 서명 인증서를 만들지 못했다");
    } catch (const std::exception& e) {
      result["error"] = std::string("인증서: ") + e.what();
      result["notices"] = notices;
      return finish(1);
    }
  }
  // 이미 설치된 노드에서 설정을 바꿨다 — 설정 MAC 을 다시 봉인한다(안 하면 서버가 config_integrity_failed 로 서지 않는다).
  if (existed && fs::exists(data / "nvr.db")) {
    try {
      if (kc_get_state() != KC_STATE_APPROVED && kc_init() != KC_OK) throw std::runtime_error("암호 모듈을 시작하지 못했다");
      const Config cfg = loadConfig(config_file, {});
      auto opened = openKeys(cfg);
      integrity::ConfigMacGuard(*opened.db, integrity::loadConfigMacKey(*opened.keys), config_file).resealAll();
      const auto audit = openCommandAudit(cfg, *opened.db, *opened.keys);
      auth::AuditEvent ev;
      ev.action = "config.reseal";
      ev.target = "nvr-server.json";
      ev.reason = "setup";
      ev.detail = {{"keys", v["Scope"]}};
      audit->write(ev);
      result["resealed"] = true;
    } catch (const std::exception& e) {
      result["error"] = std::string("설정 MAC 다시 봉인 실패: ") + e.what();
      result["notices"] = notices;
      return finish(1);
    }
  }
  if (!notices.empty()) result["notices"] = notices;
  // 합류 노드 · 증인: 조인 토큰으로 첫 노드에 등록한다(R22.13 창 7 · R17.4 예외 — 지문 고정, J3).
  if ((type == "ha-join" || witness) && has("JoinTokenFile")) {
    const fs::path tf = fromU8(v["JoinTokenFile"]);
    std::string raw = readFile(tf);
    wipeFile(tf);  // 토큰 비밀은 읽고 지운다
    while (!raw.empty() && (raw.back() == '\n' || raw.back() == '\r' || raw.back() == ' ')) raw.pop_back();
    const auto t = cluster::decodeJoinToken(raw);
    std::fill(raw.begin(), raw.end(), '\0');
    if (!t) {
      result["error"] = "조인 토큰을 읽지 못했다";
      return finish(1);
    }
    try {
      if (kc_get_state() != KC_STATE_APPROVED && kc_init() != KC_OK) throw std::runtime_error("암호 모듈을 시작하지 못했다");
      const Config cfg = loadConfig(config_file, {});
      auto opened = openKeys(cfg);
      const std::string node_id = nodeIdOf(cfg, opened);
      KekTlsKeyWrap wrap(*opened.keys, node_id, "node");
      nvr::tls::CertStore certs(cfg.data_dir / "tls" / "node", wrap);
      std::string self = cfg.cluster.self_url;
      if (self.empty()) {
        const char* host = std::getenv("COMPUTERNAME");
        if (!host) host = std::getenv("HOSTNAME");
        self = "https://" + std::string(host ? host : "localhost") + ":" + std::to_string(cfg.peer_port);
      }
      const auto o = cluster::joinCluster(*t, node_id, self, witness ? "witness" : "member", certs);
      if (!o.ok) {
        result["error"] = "첫 노드에 합류하지 못했다: " + o.reason;
        return finish(1);
      }
      applyJoinedCluster(c, *t, o, node_id);
      if (!writeFile(config_file, c.dump(2) + "\n")) {
        result["error"] = "설정 파일에 이중화 상대를 쓰지 못했다";
        return finish(1);
      }
      result["joined"] = {{"node_id", node_id}, {"first_node", o.cluster.value("node_id", "")}};
    } catch (const std::exception& e) {
      result["error"] = std::string("합류 준비 실패: ") + e.what();
      return finish(1);
    }
  }
  result["applied"] = true;
  result["config"] = toU8(config_file);
  return finish(0);
}

void applyJoinedCluster(ojson& c, const cluster::JoinToken& t, const cluster::JoinOutcome& o, const std::string& self_id) {
  if (!c.contains("cluster") || !c["cluster"].is_object()) c["cluster"] = ojson::object();
  auto& cl = c["cluster"];
  ojson peers = ojson::array();
  const std::string first = o.cluster.value("node_id", "");
  if (!first.empty()) peers.push_back({{"node_id", first}, {"url", t.url}});
  if (o.cluster.contains("peers") && o.cluster["peers"].is_array())
    for (const auto& p : o.cluster["peers"]) {
      const std::string id = p.value("node_id", ""), url = p.value("url", "");
      if (id.empty() || id == self_id || id == first || url.empty()) continue;
      peers.push_back({{"node_id", id}, {"url", url}});
    }
  cl["peers"] = peers;
  if (o.cluster.contains("witness") && o.cluster["witness"].is_object() && !o.cluster["witness"].value("url", "").empty() &&
      !o.cluster["witness"].value("node_id", "").empty())
    cl["witness"] = {{"node_id", o.cluster["witness"]["node_id"].get<std::string>()},
                     {"url", o.cluster["witness"]["url"].get<std::string>()}};
}

std::string probeUrl(const std::string& addr, const std::string& token_url) {
  if (addr.empty()) return token_url;
  std::string a = addr.rfind("https://", 0) == 0 ? addr.substr(8) : addr;
  a = a.substr(0, a.find('/'));
  if (a.find(':') == std::string::npos) {
    const auto colon = token_url.rfind(':');
    a += colon != std::string::npos && token_url.find("://") != colon
             ? token_url.substr(colon)
             : ":" + std::to_string(nvr::Edition::current().defaultPorts().peer);
  }
  return "https://" + a;
}

int runProbePeerCommand(const std::vector<std::string>& args) {
  std::string addr, token_file, out_file;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--join-token-file" && i + 1 < args.size())
      token_file = args[++i];
    else if (args[i] == "--out" && i + 1 < args.size())
      out_file = args[++i];
    else if (addr.empty() && args[i].rfind("--", 0) != 0)
      addr = args[i];
    else
      return 2;
  }
  if (token_file.empty() || out_file.empty()) return 2;
  std::string raw = readFile(fromU8(token_file));
  while (!raw.empty() && (raw.back() == '\n' || raw.back() == '\r' || raw.back() == ' ')) raw.pop_back();
  auto t = cluster::decodeJoinToken(raw);
  std::fill(raw.begin(), raw.end(), '\0');
  nlohmann::json r;
  if (!t) {
    r = {{"result", "fail"}, {"reason", "token_invalid"}};
  } else {
    t->url = probeUrl(addr, t->url);
    const auto o = cluster::probePeer(*t);
    r = {{"result", o.ok ? "ok" : "fail"}, {"reason", o.reason}};
  }
  if (!writeFile(fromU8(out_file), r.dump() + "\n")) return 2;
  return r["result"] == "ok" ? 0 : 1;
}

bool applyFirstStartSettings(const Config& cfg, db::Database& db, nvr::store::RecIndex* index) {
  if (!db::UserRepo(db).empty()) return false;
  if (!cfg.bootstrap.camera_subnets.empty())
    onvif::saveCameraSubnets(db, onvif::parseCameraSubnets(nlohmann::json{{"subnets", cfg.bootstrap.camera_subnets}}));
  if (!cfg.bootstrap.client_cidrs.empty()) {
    nlohmann::json entries = nlohmann::json::array();
    for (const auto& cidr : cfg.bootstrap.client_cidrs) entries.push_back({{"cidr", cidr}, {"label", "설치 — 클라이언트 대역"}});
    for (const auto& ip : cfg.bootstrap.mgmt_ips) entries.push_back({{"cidr", ip}, {"label", "설치 — 관리 단말"}});
    for (const char* lo : {"127.0.0.1", "::1"}) entries.push_back({{"cidr", lo}, {"label", "설치 — 로컬(상태 확인)"}});
    nlohmann::json j = net::parseNetFilter(nlohmann::json{{"mode", "allow"}, {"entries", entries}});
    db::SettingsRepo(db).put("netfilter", j);
  }
  if (cfg.bootstrap.retention_days > 0)
    db::SettingsRepo(db).put("recording_defaults", nlohmann::json{{"retention_days", cfg.bootstrap.retention_days}});
  if (index)
    for (size_t i = 0; i < cfg.volumes.size() && i < cfg.volume_max_use_pct.size(); ++i) {
      if (cfg.volume_max_use_pct[i] <= 0) continue;
      for (const auto& row : index->volumes())
        if (fromU8(row.path) == cfg.volumes[i]) index->setVolumeLimits(row.id, cfg.volume_max_use_pct[i], row.reserve_gb);
    }
  return true;
}

std::string takeBootstrapPassword(const fs::path& data_dir) {
  std::error_code ec;
  if (const fs::path given = data_dir / "admin-password.txt"; fs::exists(given, ec)) {
    std::string pw = readFile(given);
    wipeFile(given);
    std::string out(trimSecret(pw));
    std::fill(pw.begin(), pw.end(), '\0');
    return out;
  }
  if (const fs::path one = data_dir / "bootstrap-admin-password.txt"; fs::exists(one, ec))
    return std::string(trimSecret(readFile(one)));
  return {};
}

}  // namespace nvr::server::app
