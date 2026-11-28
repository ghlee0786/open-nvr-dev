#include "app/setup_command.h"

#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>

#include "app/setup_checks.h"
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

  ojson c = ojson::object();
  if (fs::exists(config_file)) {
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
    for (const auto& [n, path] : vols) list.push_back({{"path", path}});
    c["volumes"] = list;
  }
  const std::pair<const char*, const char*> ports[] = {{"ApiPort", "api_port"}, {"MediaPort", "media_port"}, {"PeerPort", "peer_port"}};
  for (const auto& [key, field] : ports)
    if (has(key)) c[field] = std::stoi(v[key]);
  if (has("AdminUser") && !witness) obj("bootstrap")["admin_username"] = v["AdminUser"];
  if (v.count("MgmtIps") && !witness) obj("bootstrap")["mgmt_ips"] = splitList(v["MgmtIps"]);
  if (has("KeyProvider")) obj("key_store")["provider"] = v["KeyProvider"];
  if (has("NodeName")) obj("node")["name"] = v["NodeName"];
  if (has("Priority")) obj("cluster")["priority"] = std::stoi(v["Priority"]);
  if (has("AutoFailback")) obj("cluster")["auto_failback"] = v["AutoFailback"] == "1" || v["AutoFailback"] == "true";
  if (v.count("NtpServers")) obj("time")["ntp_servers"] = splitList(v["NtpServers"]);
  if (has("LogLevel")) obj("log")["level"] = v["LogLevel"];
  c.erase("bootstrap_admin_password");  // 비밀번호는 설정 파일에 두지 않는다(R22.13)

  const fs::path data = c.contains("data_dir") && c["data_dir"].is_string() ? fromU8(c["data_dir"].get<std::string>())
                                                                            : nvr::Edition::current().defaultDataDir();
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
      const bool ok = writeFile(data / "admin-password.txt", pw);
      std::fill(pw.begin(), pw.end(), '\0');
      wipeFile(src);
      if (!ok) {
        result["error"] = "관리자 비밀번호를 데이터 폴더로 넘기지 못했다";
        return finish(1);
      }
    } else if (!fs::exists(data / "admin-password.txt") && !fs::exists(data / "bootstrap-admin-password.txt")) {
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
  result["applied"] = true;
  result["config"] = toU8(config_file);
  return finish(0);
}

std::string takeBootstrapPassword(const fs::path& data_dir) {
  std::error_code ec;
  if (const fs::path given = data_dir / "admin-password.txt"; fs::exists(given, ec)) {
    std::string pw = readFile(given);
    wipeFile(given);
    return pw;
  }
  if (const fs::path one = data_dir / "bootstrap-admin-password.txt"; fs::exists(one, ec)) return readFile(one);
  return {};
}

}  // namespace nvr::server::app
