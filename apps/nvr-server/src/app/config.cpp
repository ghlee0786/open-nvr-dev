#include "app/config.h"

#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "record/paths.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;

Config loadConfig(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) throw std::runtime_error("설정 파일을 열 수 없다: " + record::utf8Path(file));
  const json j = json::parse(in, nullptr, false);
  if (!j.is_object()) throw std::runtime_error("설정 파일이 JSON 객체가 아니다: " + record::utf8Path(file));

  const fs::path base = fs::absolute(file).parent_path();
  auto path = [&](const std::string& s) { return s.empty() ? fs::path() : base / record::fromUtf8(s); };

  Config c;
  try {
    c.data_dir = path(j.value("data_dir", ""));
    if (c.data_dir.empty()) throw std::runtime_error("data_dir 가 필요하다");
    c.bind = j.value("bind", c.bind);
    if (auto t = j.find("tls"); t != j.end() && t->is_object()) {
      c.tls.enabled = t->value("enabled", c.tls.enabled);
      c.tls.ca = path(t->value("ca", ""));
      c.tls.allow_tls13 = t->value("allow_tls13", c.tls.allow_tls13);
    }
    if (!c.tls.enabled) {
#ifdef NVR_INSECURE_DEV
      c.api_port = 7080;
#else
      throw std::runtime_error("tls.enabled=false(평문 REST)는 개발 빌드(NVR_INSECURE_DEV)에서만 받는다");
#endif
    }
    c.api_port = j.value("api_port", c.api_port);
    c.media_port = j.value("media_port", c.media_port);
    c.peer_port = j.value("peer_port", c.peer_port);
    if (auto l = j.find("live"); l != j.end() && l->is_object())
      c.live.gop_cache_max_ms = l->value("gop_cache_max_ms", c.live.gop_cache_max_ms);
    if (auto n = j.find("node"); n != j.end() && n->is_object()) {
      c.node_id = n->value("id", "");
      c.node_name = n->value("name", "");
    }
    if (auto cl = j.find("cluster"); cl != j.end() && cl->is_object()) {
      c.cluster.role = cl->value("role", c.cluster.role);
      c.cluster.peers = cl->value("peers", std::vector<std::string>{});
      c.cluster.witness = cl->value("witness", "");
      c.cluster.secret = cl->value("secret", "");
      c.cluster.self_url = cl->value("self_url", "");
      c.cluster.media_url = cl->value("media_url", "");
    }
    if (auto v = j.find("volumes"); v != j.end() && v->is_array())
      for (const auto& vol : *v) c.volumes.push_back(path(vol.is_string() ? vol.get<std::string>() : vol.value("path", "")));
    if (c.volumes.empty()) c.volumes.push_back(c.data_dir / "vol0");
    if (auto l = j.find("log"); l != j.end() && l->is_object()) {
      c.log_dir = path(l->value("dir", ""));
      c.log_level = l->value("level", c.log_level);
    }
    if (c.log_dir.empty()) c.log_dir = c.data_dir / "logs";
    c.kek_passphrase = j.value("kek_passphrase", "");
    c.kek_iterations = j.value("kek_iterations", c.kek_iterations);
    c.password_iterations = j.value("password_iterations", c.password_iterations);
    c.bootstrap_admin_password = j.value("bootstrap_admin_password", "");
    c.live_linger_s = j.value("live_linger_s", c.live_linger_s);
  } catch (const json::exception& e) {
    throw std::runtime_error(std::string("설정 값의 형식이 틀렸다: ") + e.what());
  }
  if (c.cluster.role != "primary" && c.cluster.role != "standby" && c.cluster.role != "archive")
    throw std::runtime_error("cluster.role 은 primary|standby|archive 중 하나여야 한다");
  return c;
}

}  // namespace nvr::server::app
