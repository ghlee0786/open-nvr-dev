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
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/endpoint_routes.h"
#include "media/media_server.h"
#include "media/ticket.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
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

const char* kcStateName(kc_state s) {
  switch (s) {
    case KC_STATE_POWER_OFF: return "POWER_OFF";
    case KC_STATE_SELF_TEST: return "SELF_TEST";
    case KC_STATE_APPROVED: return "APPROVED";
    case KC_STATE_ERROR: return "ERROR";
  }
  return "UNKNOWN";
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

int runServer(const Config& cfg, const std::string& passphrase, const std::atomic<bool>& stop) {
  fs::create_directories(cfg.data_dir / "keys");
  auto keystore = nvr::store::KeyStore::openOrCreate(cfg.data_dir / "keys" / "kek.bin", passphrase, cfg.kek_iterations);
  KeyStoreSecretBox secrets(*keystore);

  auto db = db::Database::open(cfg.data_dir / "nvr.db");
  auto index = nvr::store::RecIndex::open(cfg.data_dir / "recindex.db");
  nvr::store::KeyRing keyring(*index, *keystore);

  // 노드 UUID 는 .nvb 헤더의 node 로 쓰고, node.id 를 정하지 않았으면 노드 이름으로도 쓴다.
  std::string node_uuid = db->localGet("node.uuid");
  if (!nvr::Uuid::parse(node_uuid)) {
    node_uuid = nvr::Uuid::generate().str();
    db->localSet("node.uuid", node_uuid);
  }
  const std::string node_id = cfg.node_id.empty() ? node_uuid : cfg.node_id;
  const std::string host = hostFor(cfg.bind);
  const std::string self_url =
      cfg.cluster.self_url.empty() ? "http://" + host + ":" + std::to_string(cfg.api_port) : cfg.cluster.self_url;
  const std::string media_url =
      cfg.cluster.media_url.empty() ? "tcp://" + host + ":" + std::to_string(cfg.media_port) : cfg.cluster.media_url;

  auth::AuthOptions auth_opts;
  auth_opts.password_iterations = cfg.password_iterations;
  auth::AuthService auth(*db, auth_opts);
  auth::PermissionEvaluator perms(*db);
  auth::AuditLog audit(*db, loadAuditKey(*keystore, cfg.data_dir / "keys" / "audit.key"));

  api::ApiServer api(auth);
  cluster::ClusterConfig cc;
  cc.role = cfg.cluster.role;
  cc.node_id = node_id;
  cc.node_name = cfg.node_name.empty() ? node_id : cfg.node_name;
  cc.self_url = self_url;
  cc.media_url = media_url;
  cc.peers = cfg.cluster.peers;
  cc.witness = cfg.cluster.witness;
  cc.secret = cfg.cluster.secret;
  cluster::ClusterService cluster(*db, api, cc);
  api::registerCoreRoutes(api, {*db, auth, perms, audit, &secrets, [&cluster] { return cluster.nodes(); }});

  onvif::OnvifManager onvif(*db, &secrets);
  onvif::registerRoutes(api, onvif);

  ingest::IngestOptions ingest_opts;
  ingest_opts.secrets = &secrets;
  ingest_opts.live_linger_s = cfg.live_linger_s;
  ingest::CameraSessionManager sessions(*db, index.get(), ingest_opts);
  ingest::registerRoutes(api, sessions);

  record::Recorder recorder(*db, *index, keyring, record::RecorderOptions{cfg.volumes, *nvr::Uuid::parse(node_uuid)});
  record::StorageManager storage(*index, keyring, *db);
  live::LiveHub hub(sessions);
  sessions.addSink(&recorder);
  sessions.addSink(&hub);

  media::DbTicketKeys tickets(*db, secrets);
  live::DbLadderSource ladder(*db);
  media::MediaServer media(media::MediaDeps{auth, perms, hub, *index, keyring, &tickets, &ladder});
  media::registerEndpointRoutes(api, perms, tickets, {media_url, node_id});
  playback::registerRoutes(api, *index, perms);

  api.route("GET", "/api/v1/system/health", "",
            [&](const httplib::Request&, httplib::Response& res, const auth::Principal&) {
              const auto cams = db::CameraRepo(*db).list();
              int recording = 0;
              for (const auto& c : cams) {
                const json d = sessions.diagnostics(c.id);
                if (d.is_object() && d["channels"]["record"].value("state", "") == "streaming") ++recording;
              }
              api::sendJson(res, 200,
                            {{"kcrypto_state", kcStateName(kc_get_state())},
                             {"cameras", cams.size()},
                             {"recording", recording},
                             {"role", cluster.isActive() ? "active" : "standby"},
                             {"epoch", cluster.epoch()}});
            });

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
