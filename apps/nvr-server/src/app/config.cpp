#include "app/config.h"

#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "app/keys_platform.h"
#include "auth/auth_service.h"
#include "nvrcore/edition.h"
#include "record/paths.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;

bool insecureDevBuild() {
#ifdef NVR_INSECURE_DEV
  return true;
#else
  return false;
#endif
}

std::optional<std::string> testModeRefusal(const Config& c, bool insecure_dev) {
  const bool test_provider = c.key_store.provider == kTestPassphraseProvider;
  if (!insecure_dev) {
    if (c.test_mode || c.key_store.test_passphrase || test_provider)
      return "운영 빌드는 시험 모드(test_mode · key_store.test_passphrase · test-passphrase 공급자)를 받지 않는다";
    return std::nullopt;
  }
  if ((test_provider || c.key_store.test_passphrase) && !c.test_mode)
    return "test-passphrase 공급자 · key_store.test_passphrase 는 시험 모드(test_mode: true)에서만 받는다";
  if (test_provider && (!c.key_store.test_passphrase || c.key_store.test_passphrase->empty()))
    return "test-passphrase 공급자에는 key_store.test_passphrase 가 있어야 한다";
  return std::nullopt;
}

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
    if (auto cl = j.find("cluster"); cl != j.end()) c.cluster = cluster::parseClusterConfig(*cl);
    if (auto v = j.find("volumes"); v != j.end() && v->is_array())
      for (const auto& vol : *v) c.volumes.push_back(path(vol.is_string() ? vol.get<std::string>() : vol.value("path", "")));
    if (c.volumes.empty()) c.volumes.push_back(c.data_dir / "vol0");
    if (auto l = j.find("log"); l != j.end() && l->is_object()) {
      c.log_dir = path(l->value("dir", ""));
      c.log_level = l->value("level", c.log_level);
    }
    if (c.log_dir.empty()) c.log_dir = ed.logDirFor(c.data_dir);
    // 1판의 kek_passphrase · kek_iterations 는 읽지 않는다 — KEK 는 key_store 의 KWK 공급자로 연다(PRD R1.5).
    c.test_mode = j.value("test_mode", false);
    if (auto k = j.find("key_store"); k != j.end() && k->is_object()) {
      c.key_store.provider = k->value("provider", "");
      if (auto tp = k->find("test_passphrase"); tp != k->end() && !tp->is_null())
        c.key_store.test_passphrase = tp->get<std::string>();
    }
    if (c.key_store.provider.empty())
      c.key_store.provider = c.test_mode && c.key_store.test_passphrase ? kTestPassphraseProvider : platformKwkProvider();
    if (c.key_store.provider != kTestPassphraseProvider && c.key_store.provider != platformKwkProvider())
      throw std::runtime_error("key_store.provider 는 이 플랫폼에서 " + std::string(platformKwkProvider()) +
                               " 또는 test-passphrase 여야 한다: " + c.key_store.provider);
    if (auto t = j.find("time"); t != j.end() && t->is_object())
      c.time.ntp_servers = t->value("ntp_servers", std::vector<std::string>{});
    c.password_iterations = j.value("password_iterations", c.password_iterations);
    c.bootstrap_admin_password = j.value("bootstrap_admin_password", "");
    if (auto a = j.find("account"); a != j.end() && a->is_object())
      c.account.reserved_names = a->value("reserved_names", std::vector<std::string>{});
    if (auto b = j.find("bootstrap"); b != j.end() && b->is_object())
      c.bootstrap.admin_username = b->value("admin_username", "");
    c.live_linger_s = j.value("live_linger_s", c.live_linger_s);
    if (auto a = j.find("audit"); a != j.end() && a->is_object()) {
      c.audit.max_mb = a->value("max_mb", c.audit.max_mb);
      c.audit.retention_days = a->value("retention_days", c.audit.retention_days);
      c.audit.perm_retention_days = a->value("perm_retention_days", c.audit.perm_retention_days);
      c.audit.checkpoint_rows = a->value("checkpoint_rows", c.audit.checkpoint_rows);
      c.audit.checkpoint_interval_s = a->value("checkpoint_interval_s", c.audit.checkpoint_interval_s);
      if (auto sl = a->find("syslog"); sl != a->end() && sl->is_object()) {
        c.audit.syslog.host = sl->value("host", "");
        c.audit.syslog.port = sl->value("port", c.audit.syslog.port);
        c.audit.syslog.ca = path(sl->value("ca", ""));
      }
    }
    if (auto p = j.find("product"); p != j.end() && p->is_object()) c.product.profile = p->value("profile", c.product.profile);
    c.discovery = onvif::parseDiscoveryOptions(j.value("onvif", json()), ed);
  } catch (const json::exception& e) {
    throw std::runtime_error(std::string("설정 값의 형식이 틀렸다: ") + e.what());
  }
  if (!c.bootstrap.admin_username.empty())
    if (auto why = auth::usernameViolation(c.bootstrap.admin_username, c.account.reserved_names); !why.empty())
      throw std::runtime_error("bootstrap.admin_username 이 계정 이름 규칙을 어긴다(" + why +
                               ") — 3~32자 영문 · 숫자 · . _ - 이고 금지 이름이 아니어야 한다");
  if (!(c.audit.max_mb > 0)) throw std::runtime_error("audit.max_mb 는 0 보다 커야 한다");
  if (c.audit.checkpoint_rows < 1 || c.audit.checkpoint_rows > 1000 || c.audit.checkpoint_interval_s < 1 ||
      c.audit.checkpoint_interval_s > 600)
    throw std::runtime_error("audit.checkpoint_rows 는 1~1000, audit.checkpoint_interval_s 는 1~600 이다(PRD R8.11 보다 길게 둘 수 없다)");
  if (!c.audit.syslog.host.empty() && (c.audit.syslog.port == 0 || c.audit.syslog.ca.empty()))
    throw std::runtime_error("audit.syslog 는 host · port · ca(서버 인증서를 검증할 CA PEM)가 필요하다");
  // cluster.role 검사는 cluster::parseClusterConfig 가 한다.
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
