#include "app/config.h"

#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "nvrcore/edition.h"
#include "record/paths.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;

Config loadConfig(const fs::path& file) { return loadConfig(file, ConfigOverrides{}); }

Config loadConfig(const fs::path& file, const ConfigOverrides& overrides) {
  const nvr::Edition& ed = nvr::Edition::current();
  json j = json::object();
  if (!file.empty()) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("설정 파일을 열 수 없다: " + record::utf8Path(file));
    j = json::parse(in, nullptr, false);
    if (!j.is_object()) throw std::runtime_error("설정 파일이 JSON 객체가 아니다: " + record::utf8Path(file));
  }

  const fs::path base = file.empty() ? fs::current_path() : fs::absolute(file).parent_path();
  auto path = [&](const std::string& s) { return s.empty() ? fs::path() : base / record::fromUtf8(s); };

  Config c;
  if (!file.empty()) c.config_file = fs::absolute(file);
  try {
    if (!overrides.instance.empty())
      if (auto why = ed.rejectInstance(overrides.instance)) throw std::runtime_error(*why);
    // 우선순위: 실행 인자 > 설정 파일 > 판 기본값.
    c.data_dir = !overrides.data_dir.empty() ? fs::absolute(overrides.data_dir) : path(j.value("data_dir", ""));
    if (c.data_dir.empty())
      c.data_dir = ed.defaultDataDir(overrides.instance.empty() ? nvr::Edition::kDefaultInstance : overrides.instance);
    c.bind = j.value("bind", c.bind);
    if (auto t = j.find("tls"); t != j.end() && t->is_object()) {
      c.tls.enabled = t->value("enabled", c.tls.enabled);
      c.tls.ca = path(t->value("ca", ""));
      c.tls.allow_tls13 = t->value("allow_tls13", c.tls.allow_tls13);
    }
    if (overrides.port_base)
      if (auto why = ed.rejectPortBase(*overrides.port_base)) throw std::runtime_error(*why);
    const nvr::EditionPorts ports =
        overrides.port_base ? ed.portsFromBase(static_cast<uint16_t>(*overrides.port_base)) : ed.defaultPorts();
    c.api_port = ports.rest;
    c.media_port = ports.media;
    c.peer_port = ports.peer;
    if (!c.tls.enabled) {
#ifdef NVR_INSECURE_DEV
      c.api_port = ports.plain;
#else
      throw std::runtime_error("tls.enabled=false(평문 REST)는 개발 빌드(NVR_INSECURE_DEV)에서만 받는다");
#endif
    }
    // --port-base 는 설정 파일의 포트보다 앞선다(같은 설정 파일로 개발 판 노드 여럿을 띄운다).
    if (!overrides.port_base) {
      c.api_port = j.value("api_port", c.api_port);
      c.media_port = j.value("media_port", c.media_port);
      c.peer_port = j.value("peer_port", c.peer_port);
    }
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
    if (c.log_dir.empty()) c.log_dir = ed.logDirFor(c.data_dir);
    c.kek_passphrase = j.value("kek_passphrase", "");
    c.kek_iterations = j.value("kek_iterations", c.kek_iterations);
    c.password_iterations = j.value("password_iterations", c.password_iterations);
    c.bootstrap_admin_password = j.value("bootstrap_admin_password", "");
    c.live_linger_s = j.value("live_linger_s", c.live_linger_s);
    if (auto p = j.find("product"); p != j.end() && p->is_object()) c.product.profile = p->value("profile", c.product.profile);
  } catch (const json::exception& e) {
    throw std::runtime_error(std::string("설정 값의 형식이 틀렸다: ") + e.what());
  }
  if (c.cluster.role != "primary" && c.cluster.role != "standby" && c.cluster.role != "archive")
    throw std::runtime_error("cluster.role 은 primary|standby|archive 중 하나여야 한다");
  if (c.product.profile != "standard" && c.product.profile != "certified")
    throw std::runtime_error("product.profile 은 standard|certified 중 하나여야 한다");
  // 한 PC 에서 설치판과 개발 판이 함께 돌아도 서로의 데이터 · 포트를 건드리지 않게 다른 판의 이름 공간을 거부한다.
  std::vector<fs::path> dirs = {c.data_dir, c.log_dir};
  dirs.insert(dirs.end(), c.volumes.begin(), c.volumes.end());
  for (const auto& d : dirs)
    if (auto why = ed.rejectDataDir(d)) throw std::runtime_error(*why);
  for (int port : {int{c.api_port}, int{c.media_port}, int{c.peer_port}})
    if (auto why = ed.rejectPort(port)) throw std::runtime_error(*why);
  return c;
}

}  // namespace nvr::server::app
