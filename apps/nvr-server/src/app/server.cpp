#include "app/server.h"

#include <kcrypto/kcrypto.h>

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <stdexcept>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "auth/auth.h"
#include "cluster/cluster_service.h"
#include "db/database.h"
#include "db/repos.h"
#include "ingest/camera_session_manager.h"
#include "ingest/routes.h"
#include "integrity/config_mac.h"
#include "integrity/integrity_monitor.h"
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/endpoint_routes.h"
#include "media/media_server.h"
#include "media/ticket.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
#include "nvrtls/cert_store.h"
#include "nvrtls/tls_provider.h"
#include "onvif/onvif_manager.h"
#include "playback/routes.h"
#include "record/recorder.h"
#include "record/storage_manager.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr auto kStorageInterval = 60s;
constexpr std::string_view kAuditKeyAad = "nvr-audit-key";

// 작은 비밀(카메라 비밀번호 · 티켓 키)을 KEK 로 감싼다.
class KeyStoreSecretBox : public ISecretBox {
 public:
  explicit KeyStoreSecretBox(nvr::store::KeyStore& ks) : ks_(ks) {}
  std::vector<uint8_t> seal(std::string_view aad, std::span<const uint8_t> plain) override { return ks_.wrap(aad, plain); }
  std::optional<std::vector<uint8_t>> open(std::string_view aad, std::span<const uint8_t> sealed) override {
    return ks_.unwrap(aad, sealed);
  }

 private:
  nvr::store::KeyStore& ks_;
};

// TLS 개인 키(CertStore)를 서버의 현재 KEK 로 감싼다.
// AAD 는 "nvr-tls-key/2/<node_id>/<용도>" — 노드 id 가 바뀌면 키를 풀 수 없다.
class KekTlsKeyWrap : public nvr::tls::IKeyWrap {
 public:
  KekTlsKeyWrap(nvr::store::KeyStore& ks, const std::string& node_id)
      : ks_(ks), aad_("nvr-tls-key/2/" + node_id + "/server") {}
  std::vector<uint8_t> wrap(std::span<const uint8_t> plain) override { return ks_.wrap(aad_, plain); }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> wrapped) override {
    auto plain = ks_.unwrap(aad_, wrapped);
    if (!plain) throw std::runtime_error("TLS 개인 키를 풀 수 없다(KEK 나 노드 id 가 다르다)");
    kcrypto::SecretBytes out(plain->data(), plain->size());
    kc_secure_zero(plain->data(), plain->size());
    return out;
  }

 private:
  nvr::store::KeyStore& ks_;
  std::string aad_;
};

// 패스프레이즈로 여는 KEK(runServer · runCertCommand 공용).
std::unique_ptr<nvr::store::KeyStore> openKeyStore(const Config& cfg, const std::string& passphrase) {
  fs::create_directories(cfg.data_dir / "keys");
  return nvr::store::KeyStore::openOrCreate(cfg.data_dir / "keys" / "kek.bin", passphrase, cfg.kek_iterations);
}

struct NodeIdentity {
  std::string uuid, id;
};

// 노드 UUID 는 .nvb 헤더의 node 로 쓰고, node.id 를 정하지 않았으면 노드 이름으로도 쓴다.
NodeIdentity nodeIdentity(const Config& cfg, db::Database& db) {
  std::string node_uuid = db.localGet("node.uuid");
  if (!nvr::Uuid::parse(node_uuid)) {
    node_uuid = nvr::Uuid::generate().str();
    db.localSet("node.uuid", node_uuid);
  }
  return {node_uuid, cfg.node_id.empty() ? node_uuid : cfg.node_id};
}

std::string readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw std::runtime_error("파일을 열 수 없다: " + p.string());
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// 감사 로그는 노드 로컬이라 키도 복제되는 settings 가 아닌 <data_dir>/keys/audit.key 에 KEK 로 감싸 둔다.
std::vector<uint8_t> loadAuditKey(nvr::store::KeyStore& ks, const fs::path& file) {
  if (fs::exists(file)) {
    std::ifstream in(file, std::ios::binary);
    std::vector<uint8_t> sealed((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto key = ks.unwrap(kAuditKeyAad, sealed);
    if (!key || key->size() != 32) throw std::runtime_error("audit.key 를 풀 수 없다(KEK 가 다르거나 파일이 깨졌다)");
    return *key;
  }
  std::vector<uint8_t> key(32);
  if (kc_random(key.data(), key.size()) != KC_OK) throw std::runtime_error("감사 키를 만들 수 없다(kc_random)");
  const auto sealed = ks.wrap(kAuditKeyAad, key);
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(sealed.data()), static_cast<std::streamsize>(sealed.size()));
  if (!out.flush()) throw std::runtime_error("audit.key 를 쓸 수 없다");
  return key;
}

std::string hostFor(const std::string& bind) { return bind == "0.0.0.0" ? "127.0.0.1" : bind; }

// 구독 콜백(쓰기 스레드 · 복제 스레드)과 역할 콜백(클러스터 스레드)은 표시만 하고, 실제 처리는 주 루프가 한다 —
// 콜백 안에서 수집 관리자나 DB 잠금을 잡아 서로 기다리는 일을 피하려는 것이다.
struct Pending {
  std::mutex mu;
  std::condition_variable cv;
  bool cameras = false;
  bool all_cameras = false;
  std::set<std::string> camera_ids;
  bool role = false;
};

}  // namespace

int runCertCommand(const Config& cfg, const std::string& passphrase, const CertCommand& cmd) {
  try {
    auto keystore = openKeyStore(cfg, passphrase);
    auto db = db::Database::open(cfg.data_dir / "nvr.db");
    const auto node = nodeIdentity(cfg, *db);
    KekTlsKeyWrap wrap(*keystore, node.id);
    nvr::tls::CertStore store(cfg.data_dir / "tls", wrap);
    nvr::tls::CertBundle bundle;
    if (cmd.import_chain.empty()) {
      nvr::tls::CertRequest req{cmd.common_name.empty() ? node.id : cmd.common_name, cmd.san};
      if (req.san.empty()) {
        req.san = {"localhost", "127.0.0.1"};
        if (cfg.bind != "0.0.0.0" && cfg.bind != "127.0.0.1") req.san.push_back(cfg.bind);
      }
      bundle = store.selfSign(req, cmd.days);
    } else {
      const std::string key = cmd.import_key.empty() ? std::string() : readFile(cmd.import_key);
      bundle = store.importPem(readFile(cmd.import_chain),
                               std::span(reinterpret_cast<const uint8_t*>(key.data()), key.size()));
    }
    store.stage(bundle);
    const auto info = store.activate();
    nvr::log::json({{"event", "tls.certificate_activated"},
                    {"subject", info.subject},
                    {"issuer", info.issuer},
                    {"san", info.san},
                    {"not_after_us", info.not_after_us},
                    {"sha256", nvr::hexEncode(info.sha256)}});
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "tls.certificate_failed"}, {"error", e.what()}});
    return 1;
  }
}

int runServer(const Config& cfg, const std::string& passphrase, const std::atomic<bool>& stop) {
  auto keystore = openKeyStore(cfg, passphrase);
  KeyStoreSecretBox secrets(*keystore);

  auto db = db::Database::open(cfg.data_dir / "nvr.db");
  auto index = nvr::store::RecIndex::open(cfg.data_dir / "recindex.db");
  nvr::store::KeyRing keyring(*index, *keystore);

  const auto node = nodeIdentity(cfg, *db);
  const std::string& node_uuid = node.uuid;
  const std::string& node_id = node.id;

  // REST 는 TLS 로만 연다. tls.enabled=false 는 loadConfig 가 NVR_INSECURE_DEV 빌드에서만 받는다.
  std::shared_ptr<nvr::tls::TlsProvider> tls;
  if (cfg.tls.enabled) {
    KekTlsKeyWrap wrap(*keystore, node_id);
    nvr::tls::CertStore certs(cfg.data_dir / "tls", wrap);
    if (!certs.active()) {
      nvr::log::json({{"level", "error"},
                      {"event", "server.tls_no_certificate"},
                      {"hint", "nvr-server --config <파일> --gen-cert 또는 --import-cert <chain.pem> --key <key.pem>"}});
      return 1;
    }
    auto tc = certs.loadActive();
    tc.allow_tls13 = cfg.tls.allow_tls13;
    tls = nvr::tls::TlsProvider::create(tc);
  }

  const std::string host = hostFor(cfg.bind);
  const std::string self_url = cfg.cluster.self_url.empty()
                                   ? (tls ? "https://" : "http://") + host + ":" + std::to_string(cfg.api_port)
                                   : cfg.cluster.self_url;
  // 클라이언트에 알리는 Media 주소는 TLS 방식(tls://)이다 — Media 리스너 자체의 TLS 는 따로 붙는다.
  const std::string media_url =
      cfg.cluster.media_url.empty() ? "tls://" + host + ":" + std::to_string(cfg.media_port) : cfg.cluster.media_url;

  auth::AuthOptions auth_opts;
  auth_opts.password_iterations = cfg.password_iterations;
  auth::AuthService auth(*db, auth_opts);
  auth::PermissionEvaluator perms(*db);
  auth::AuditLog audit(*db, loadAuditKey(*keystore, cfg.data_dir / "keys" / "audit.key"));

  // 설정 MAC(PRD R21.8) — 서버 밖에서 고친 보호 테이블 · 설정 파일이면 시동을 거부한다.
  integrity::ConfigMacGuard config_mac(*db, integrity::loadConfigMacKey(*keystore), cfg.config_file);
  // 제품 무결성(PRD R21.7 · R21.8) — 변조된 코드로 REST 를 열지 않는다. 판정 · 로그 · 감사는 IntegrityMonitor 가 한다.
  integrity::IntegrityMonitor::Options integrity_opts;
  integrity_opts.profile = *nvr::integrity::parseProfile(cfg.product.profile);
  integrity::IntegrityMonitor integrity_monitor(integrity_opts, &config_mac, &audit);
  if (integrity_monitor.startupCheck() == nvr::integrity::Verdict::Refuse) {
    nvr::log::get()->flush();
    return 1;
  }
  auto integrityFailed = [&](const integrity::ConfigMacResult& r) {
    auth::AuditEvent ev;
    ev.action = "integrity.failed";
    ev.target = "config";
    ev.result = "failed";
    ev.detail = {{"mismatched", r.mismatched}};
    audit.write(ev);
  };
  if (const auto r = config_mac.startupCheck(); !r.ok) {
    nvr::log::json({{"level", "critical"},
                    {"event", "server.config_integrity_failed"},
                    {"mismatched", r.mismatched},
                    {"hint", "의도한 변경이면 로컬 콘솔에서 관리자로 nvr-server --config <파일> --reseal-config"}});
    integrityFailed(r);
    nvr::log::get()->flush();
    return 1;
  }
  config_mac.start([&](const integrity::ConfigMacResult& r) { integrity_monitor.onConfigTamper(r); });
  integrity_monitor.start();

  api::ApiServer api(auth, tls);
  api.setIntegrityGuard([&] { return integrity_monitor.writesAllowed(); });
  cluster::ClusterConfig cc;
  cc.role = cfg.cluster.role;
  cc.node_id = node_id;
  cc.node_name = cfg.node_name.empty() ? node_id : cfg.node_name;
  cc.self_url = self_url;
  cc.media_url = media_url;
  cc.peers = cfg.cluster.peers;
  cc.witness = cfg.cluster.witness;
  cc.secret = cfg.cluster.secret;
  // 피어 REST 인증서를 tls.ca 로 검증한다. 노드 간 통신이 전용 포트(peer_port)의 상호 인증 TLS 로 옮겨 가면
  // 없어질 임시 경로다.
  if (!cfg.tls.ca.empty()) cc.ca_pem = readFile(cfg.tls.ca);
  cluster::ClusterService cluster(*db, api, cc);
  // 라우트는 요청 때 포인터를 읽는다 — 뒤에서 만드는 서비스는 만든 자리에서 채운다.
  api::RouteContext routes;
  routes.db = db.get();
  routes.auth = &auth;
  routes.perms = &perms;
  routes.audit = &audit;
  routes.secrets = &secrets;
  routes.cluster = &cluster;
  routes.config = &cfg;
  routes.keys = keystore.get();
  routes.keyring = &keyring;
  routes.recindex = index.get();
  routes.integrity_monitor = &integrity_monitor;
  api::registerCoreRoutes(api, routes);

  onvif::OnvifManager onvif(*db, &secrets);
  onvif::registerRoutes(api, onvif);

  ingest::IngestOptions ingest_opts;
  ingest_opts.secrets = &secrets;
  ingest_opts.live_linger_s = cfg.live_linger_s;
  ingest::CameraSessionManager sessions(*db, index.get(), ingest_opts);
  ingest::registerRoutes(api, sessions);
  routes.sessions = &sessions;
  routes.onvif = &onvif;

  record::Recorder recorder(*db, *index, keyring, record::RecorderOptions{cfg.volumes, *nvr::Uuid::parse(node_uuid)});
  record::StorageManager storage(*index, keyring, *db);
  live::LiveHub hub(sessions);
  routes.recorder = &recorder;
  routes.storage = &storage;
  routes.live = &hub;
  sessions.addSink(&recorder);
  sessions.addSink(&hub);

  media::DbTicketKeys tickets(*db, secrets);
  live::DbLadderSource ladder(*db);
  media::MediaServer media(media::MediaDeps{auth, perms, hub, *index, keyring, &tickets, &ladder});
  routes.media = &media;
  media::registerEndpointRoutes(api, perms, tickets, {media_url, node_id});
  playback::registerRoutes(api, *index, perms);

  // Standby 는 녹화 채널을 열지 않는다. dual_record 카메라가 있으면 두 노드가 함께 녹화한다(PRD R7.3).
  // setRecordingAllowed 는 카메라별이 아니라서 dual_record 카메라가 하나라도 있으면 Standby 도 녹화를 연다.
  auto recordingAllowed = [&] {
    if (cluster.isActive()) return true;
    for (const auto& c : db::CameraRepo(*db).list())
      if (c.enabled && c.recording.dual_record) return true;
    return false;
  };
  // 조사 결과는 복제 테이블(cameras)에 쓰므로 active 일 때만 조사한다.
  auto probeIfNeeded = [&](const std::string& id) {
    auto c = db::CameraRepo(*db).get(id);
    if (c && !c->onvif_url.empty() && c->probe_state.empty()) onvif.probeAsync(id);
  };
  // users 를 쓰므로 active 일 때만 — Standby 가 따로 만들면 복제되는 admin 과 username 이 부딪친다.
  auto bootstrap = [&] {
    if (cfg.bootstrap_admin_password.empty()) return;
    try {
      auth.bootstrapAdmin(cfg.bootstrap_admin_password);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "server.bootstrap_admin_failed"}, {"error", e.what()}});
    }
  };

  Pending pending;
  const int sub = db->subscribe([&pending](const db::Change& ch) {
    if (ch.table != "cameras") return;
    std::lock_guard lk(pending.mu);
    pending.cameras = true;
    if (ch.pk.is_object() && ch.pk.contains("id"))
      pending.camera_ids.insert(ch.pk["id"].get<std::string>());
    else
      pending.all_cameras = true;
    pending.cv.notify_all();
  });
  cluster.on_role_change = [&pending](bool) {
    std::lock_guard lk(pending.mu);
    pending.role = true;
    pending.cv.notify_all();
  };

  auto shutdown = [&] {
    api.stop();
    media.stop();
    sessions.stop();
    recorder.stop();
    cluster.stop();
    db->unsubscribe(sub);
    integrity_monitor.stop();
    config_mac.stop();
  };

  recorder.start();
  // 역할을 정하고 admin 을 만든 뒤에 REST 를 연다 — 첫 하트비트가 닿지 않는 피어를 기다리는 동안 들어온 로그인이
  // 아직 없는 admin 때문에 실패하지 않게.
  cluster.start();
  if (cluster.isActive()) {
    bootstrap();
    onvif.startupCheck();
  }
  if (!api.start(cfg.bind, cfg.api_port)) {
    nvr::log::json({{"level", "error"}, {"event", "server.api_listen_failed"}, {"bind", cfg.bind}, {"port", cfg.api_port}});
    shutdown();
    return 1;
  }
  if (!media.start(cfg.bind, cfg.media_port)) {
    nvr::log::json(
        {{"level", "error"}, {"event", "server.media_listen_failed"}, {"bind", cfg.bind}, {"port", cfg.media_port}});
    shutdown();
    return 1;
  }
  sessions.setRecordingAllowed(recordingAllowed());
  sessions.start();
  nvr::log::json({{"event", "server.start"},
                  {"node", node_id},
                  {"role", cluster.isActive() ? "active" : "standby"},
                  {"epoch", cluster.epoch()},
                  {"api", self_url},
                  {"media", media_url}});

  auto next_storage = std::chrono::steady_clock::now();
  while (!stop) {
    bool cameras = false, all_cameras = false, role = false;
    std::set<std::string> ids;
    {
      // 시그널 처리기는 cv 를 깨울 수 없으므로 짧게 깨어 stop 을 본다.
      std::unique_lock lk(pending.mu);
      pending.cv.wait_for(lk, 200ms, [&] { return pending.cameras || pending.role; });
      std::swap(cameras, pending.cameras);
      std::swap(all_cameras, pending.all_cameras);
      std::swap(role, pending.role);
      ids.swap(pending.camera_ids);
    }
    if (role) {
      const bool active = cluster.isActive();
      nvr::log::json({{"event", "server.role"}, {"role", active ? "active" : "standby"}, {"epoch", cluster.epoch()}});
      if (active) {
        bootstrap();
        onvif.startupCheck();
      }
    }
    if (role || cameras) {
      // setRecordingAllowed 는 값이 같아도 reconcile 하므로 카메라 변경도 이것으로 맞춘다.
      sessions.setRecordingAllowed(recordingAllowed());
    }
    if (cameras && !role && cluster.isActive()) {
      if (all_cameras)
        onvif.startupCheck();
      else
        for (const auto& id : ids) probeIfNeeded(id);
    }
    if (std::chrono::steady_clock::now() >= next_storage) {
      next_storage = std::chrono::steady_clock::now() + kStorageInterval;
      try {
        storage.enforce(nvr::nowUs());
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"event", "storage.enforce_failed"}, {"error", e.what()}});
      }
    }
    // 단계 플래그 로그(info)를 곧바로 파일에서 볼 수 있게 자주 내보낸다.
    nvr::log::get()->flush();
  }

  nvr::log::json({{"event", "server.stop"}, {"node", node_id}});
  shutdown();
  nvr::log::get()->flush();
  return 0;
}

}  // namespace nvr::server::app
