#include "app/server.h"
#include "app/setup_command.h"
#include "app/upgrade_commands.h"
#include "cluster/join_token.h"

#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <thread>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "api/alarms.h"
#include "api/rule_engine.h"
#include "api/sse_events.h"
#include "api/sse_hub.h"
#include "api/volume_space.h"
#include "app/crypto_recovery.h"
#include "app/crypto_reinit_command.h"
#include "app/diagnostics.h"
#include "app/doctor.h"
#include "app/media_address.h"
#include "app/mgmt_ip_command.h"
#include "app/node_audit.h"
#include "app/node_keys.h"
#include "app/node_load.h"
#include "app/service_host.h"
#include "auth/auth.h"
#include "clock/clock_monitor.h"
#include "cluster/checkpoint_sink.h"
#include "cluster/cluster_service.h"
#include "cluster/peer_fault_log.h"
#include "cluster/peer_link.h"
#include "cluster/witness_node.h"
#include "config_backup/config_backup.h"
#include "db/database.h"
#include "db/repos.h"
#include "ingest/audio_policy.h"
#include "ingest/camera_session_manager.h"
#include "ingest/recording_gap.h"
#include "ingest/recording_handover.h"
#include "ingest/routes.h"
#include "integrity/config_mac.h"
#include "integrity/identity.h"
#include "integrity/integrity_monitor.h"
#include "integrity/reseal_command.h"
#include "integrity/selftest.h"
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/endpoint_routes.h"
#include "media/media_server.h"
#include "media/selftest.h"
#include "media/ticket.h"
#include "net/netfilter.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
#include "nvrtls/cert_store.h"
#include "nvrtls/tls_provider.h"
#include "onvif/onvif_manager.h"
#include "onvif/ptz.h"
#include "playback/routes.h"
#include "record/event_snapshot.h"
#include "record/event_snapshot_taker.h"
#include "record/paths.h"
#include "record/recorder.h"
#include "locations/recording_locations.h"
#include "record/selftest.h"
#include "record/storage_manager.h"
#include "record/volume_watch.h"
#include "selftest/builtin.h"
#include "selftest/registry.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr auto kStorageInterval = 60s;
constexpr int64_t kSpaceMaxAgeUs = 30'000'000;  // 볼륨 공간 캐시(5초마다 잼)가 이보다 오래되면 모름
constexpr auto kStorageSseInterval = 5s;  // SSE storage(R12.4) — 볼륨 상태 · 남은 공간을 다시 보는 주기

std::string readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw std::runtime_error("파일을 열 수 없다: " + p.string());
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string hostFor(const std::string& bind) { return bind == "0.0.0.0" ? "127.0.0.1" : bind; }

// 노드 인증서 저장소(노드 간 mTLS) — REST 서버 인증서(<data>/tls)와 따로 둔다.
fs::path nodeCertDir(const Config& cfg) { return cfg.data_dir / "tls" / "node"; }

// --print-routes(PRD R21.5): 수신 포트(설정 키 이름 · 전송)와 리스너별 라우트를 정렬해 쓴다. 포트 번호는 쓰지 않는다 —
// 구성이 같으면 판 · 포트가 달라도 같은 목록이다.
void printRoutes(std::ostream& out, const api::ApiServer* rest, const char* media_transport,
                 const api::ApiServer* peer) {
  if (rest) out << "listen api_port " << (rest->tls() ? "tls" : "plain") << "\n";
  if (media_transport) out << "listen media_port " << media_transport << "\n";
  if (peer) out << "listen peer_port mtls\n";
  auto list = [&](const char* name, const api::ApiServer* s) {
    if (!s) return;
    auto r = s->routes();
    std::sort(r.begin(), r.end());
    for (const auto& line : r) out << name << " " << line << "\n";
  };
  list("api", rest);
  list("peer", peer);
  out.flush();
}

// audit.start 의 구성 — 다음 시동이 time.* 변경(time.config)을 이것과 견준다.
json startConfig(const Config& cfg, const std::string& node_id) {
  json vols = json::array();
  for (const auto& v : cfg.volumes) vols.push_back(record::utf8Path(v));
  return {{"node", node_id},
          {"profile", cfg.product.profile},
          {"bind", cfg.bind},
          {"api_port", cfg.api_port},
          {"media_port", cfg.media_port},
          {"tls", cfg.tls.enabled},
          {"cluster_role", cfg.cluster.role},
          {"volumes", vols},
          {"time", {{"ntp_servers", cfg.time.ntp_servers}}}};
}

// 마지막 audit.start 행의 detail(없으면 null). 옛 nvr.db 표는 detail 을 {result, reason, detail} 문자열로 싣는다.
json lastStartDetail(auth::AuditLog& audit) {
  auth::AuditQuery q;
  q.action = "audit.start";
  q.limit = 1;
  const json rows = audit.list(q);
  if (rows.empty()) return nullptr;
  json d = rows[0].value("detail", json(nullptr));
  if (d.is_string()) d = json::parse(d.get<std::string>(), nullptr, false);
  if (d.is_object() && d.contains("result") && d.contains("detail")) d = d["detail"];
  return d.is_object() ? d : json(nullptr);
}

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

int runCertCommand(const Config& cfg, const CertCommand& cmd) {
  try {
    const auto opened = openKeys(cfg);
    const std::string node_id = nodeIdOf(cfg, opened);
    // 서버 인증서는 클라이언트가 확인하는 신뢰의 뿌리다 — 로컬 콘솔의 OS 관리자만 바꾸고 성공 · 실패 · 거부를 감사에 남긴다(지문만).
    migrateAuditKeyFile(*opened.keys, cfg.data_dir);
    const auto audit_owner = openCommandAudit(cfg, *opened.db, *opened.keys);  // 서버와 같은 audit.db · 체인(ⓐ2)
    auth::AuditLog& audit = *audit_owner;
    const std::string action = cmd.import_chain.empty() ? "tls.self_signed" : "tls.import";
    const integrity::LocalAdmin who = cmd.automatic ? integrity::LocalAdmin{true, ""} : integrity::checkLocalAdmin();
    auto record = [&](const std::string& act, const std::string& result, json detail, const std::string& reason) {
      auth::AuditEvent ev;
      ev.action = act;
      if (!cmd.automatic) ev.username = osUserName();
      ev.target = node_id;
      ev.result = result;
      ev.reason = reason;
      detail["kind"] = cmd.node ? "node" : "server";
      detail["local"] = true;
      if (cmd.automatic)
        detail["automatic"] = true;
      else
        detail["local_admin"] = who.ok ? json(who.how) : json(nullptr);
      ev.detail = std::move(detail);
      audit.write(ev);
    };
    if (!who.ok) {
      record(action, "denied", json::object(), who.how);
      nvr::log::json({{"level", "error"},
                      {"event", "tls.import_denied"},
                      {"reason", who.how},
                      {"hint", "로컬 콘솔에서 관리자 권한(Windows: 관리자 권한으로 실행 · Linux: root)으로 실행한다"}});
      return 1;
    }
    try {
      // --import-node-cert 는 노드 간 mTLS 노드 인증서(<data>/tls/node, 감싸기 용도 node)와 클러스터 CA(카드 H, R7.9 · R17.4).
      KekTlsKeyWrap wrap(*opened.keys, node_id, cmd.node ? "node" : "server");
      nvr::tls::CertStore store(cmd.node ? nodeCertDir(cfg) : cfg.data_dir / "tls", wrap);
      if (cmd.node && (cmd.import_chain.empty() || cmd.cluster_ca.empty()))
        throw std::runtime_error("--import-node-cert 에는 인증서 체인과 --cluster-ca 가 있어야 한다");
      // 옛 KEK 로 감싼 채 남은 대기 키 · 인증서(이미 교체를 겪은 설치)는 옆으로 옮기고 감사한다 — 새 인증서를 막지 않게(결정 J).
      for (const auto& moved : store.quarantineUnreadable()) {
        record("tls.key_quarantine", "ok", {{"moved_to", nvr::server::record::utf8Path(moved)}}, "unwrap_failed");
        nvr::log::json({{"level", "warn"}, {"event", "tls.key_quarantine"}, {"moved_to", nvr::server::record::utf8Path(moved)},
                        {"hint", "지금 KEK 로 풀 수 없는 TLS 키 파일을 옮겼다 — 키 백업에 옛 KEK 가 있으면 그것으로 되살릴 수 있다"}});
      }
      nvr::tls::CertBundle bundle;
      if (cmd.import_chain.empty()) {
        nvr::tls::CertRequest req{cmd.common_name.empty() ? node_id : cmd.common_name, cmd.san};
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
      const auto staged = store.stage(bundle);
      if (cmd.node) {
        // 받는 쪽은 인증서의 node_id 로 노드를 가린다 — 이 노드의 id 가 아닌 인증서는 넣지 않는다.
        const std::string want = "URI:urn:nvr:node:" + node_id;
        if (std::find(staged.san.begin(), staged.san.end(), want) == staged.san.end())
          throw std::runtime_error("노드 인증서의 URI SAN 에 " + want + " 가 없다");
        store.trustClusterCa(readFile(cmd.cluster_ca));
      }
      json fingerprint{{"subject", staged.subject}, {"sha256", nvr::hexEncode(staged.sha256)},
                       {"not_after_us", staged.not_after_us}};
      if (cmd.node) fingerprint["ca_sha256"] = nvr::hexEncode(store.clusterCa()->sha256);  // 카드 H 리뷰 H3
      record(action, "ok", fingerprint, "");
      const auto info = store.activate();
      record("tls.activate", "ok", fingerprint, "");
      nvr::log::json({{"event", "tls.certificate_activated"},
                      {"subject", info.subject},
                      {"issuer", info.issuer},
                      {"san", info.san},
                      {"not_after_us", info.not_after_us},
                      {"sha256", nvr::hexEncode(info.sha256)}});
    } catch (const std::exception& e) {
      record(action, "failed", {{"error", e.what()}}, "");
      throw;
    }
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "tls.certificate_failed"}, {"error", e.what()}});
    return 1;
  }
}

int runServer(const Config& cfg, const std::atomic<bool>& stop, std::ostream* print_routes) {
  if (const int rc = servicePreflight(cfg); rc != 0) return rc;
  auto opened = openKeys(cfg);
  auto& db = opened.db;
  auto& keystore = opened.keys;
  const std::string& node_uuid = opened.node_uuid;
  const std::string node_id = nodeIdOf(cfg, opened);
  if (cfg.test_mode)
    nvr::log::json({{"level", "warn"}, {"event", "security.test_mode"}, {"kwk_provider", cfg.key_store.provider}});

  // 1판이 KEK 로 직접 감싸 따로 두던 노드 키를 node_keys 로 옮기고 옛 파일 · 행을 지운다(PRD R1.5).
  migrateAuditKeyFile(*keystore, cfg.data_dir);
  migrateLegacyTicketKey(*db, *keystore, node_id);
  // 설치판의 --upgrade-precheck 가 판 차이(N-1)를 본다 — 노드 로컬 값(복제 · oplog 없음, PRD R22.12)
  db->localSet(kProductVersionKey, binaryProductVersion());
  ConfigSecretBox secrets(*keystore);

  auto index = nvr::store::RecIndex::open(cfg.data_dir / "recindex.db");
  // 이벤트 저장소(events.db)는 RecIndex 가 연 것을 함께 쓴다 — 재생 라우트가 index.events() 로 같은 연결을 본다.
  nvr::store::EventIndex& events = index->events();
  // 녹화기 · 재생 · 보존이 함께 쓰는 DEK 캐시(PRD R1.5). 녹화기는 BlockWriter::create(kdf 1)로 쓴다(S5 R3).
  nvr::store::KeyRing keyring(*keystore);

  // REST 는 TLS 로만 연다. tls.enabled=false 는 loadConfig 가 NVR_INSECURE_DEV 빌드에서만 받는다.
  // 인증서 저장소는 /system/tls/* 라우트도 쓰므로 서버가 끝날 때까지 둔다.
  KekTlsKeyWrap tls_wrap(*keystore, node_id);
  nvr::tls::CertStore certs(cfg.data_dir / "tls", tls_wrap);
  std::shared_ptr<nvr::tls::TlsProvider> tls;
  if (cfg.tls.enabled) {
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
  // 클라이언트에 알리는 Media 주소는 TLS 방식(tls://)이다 — 리스너는 REST 와 같은 공급자(tls)로 연다(PRD R17.4).
  const std::string media_url =
      cfg.cluster.media_url.empty() ? "tls://" + host + ":" + std::to_string(cfg.media_port) : cfg.cluster.media_url;

  auth::AuthOptions auth_opts;
  auth_opts.password_iterations = cfg.password_iterations;
  auth_opts.reserved_names = cfg.account.reserved_names;
  auth_opts.certified = cfg.product.profile == "certified";
  auth::AuthService auth(*db, auth_opts);
  // 고정 admin 은 없다 — 첫 관리자를 만들어야 하는데 이름이 없으면 시작을 거부한다(이름 규칙은 loadConfig 가 봤다).
  if (cfg.cluster.role != "witness" && !cfg.bootstrap_admin_password.empty() && cfg.bootstrap.admin_username.empty() &&
      db::UserRepo(*db).empty()) {
    nvr::log::json({{"level", "error"},
                    {"event", "server.bootstrap_admin_username_missing"},
                    {"hint", "설정 bootstrap.admin_username 에 첫 관리자 계정 이름을 둔다"}});
    return 1;
  }
  auth::PermissionEvaluator perms(*db);
  std::vector<uint8_t> audit_key;
  {
    const auto k = keystore->nodeKey(nvr::store::NodeKeyKind::Audit);
    audit_key.assign(k.key.data(), k.key.data() + k.key.size());
  }
  // audit.db(R8.11) — 1판 nvr.db 옛 표는 감사 객체를 라우트 · Media · 클러스터에 넘기기 전에 여기서 옮긴다.
  const auto audit_owner = openNodeAudit(cfg.data_dir, *db, audit_key, node_id, cfg.product.profile == "certified");
  kc_secure_zero(audit_key.data(), audit_key.size());
  if (!audit_owner) return 1;  // 인증 구성 — audit.db 없이는 뜨지 않는다(audit.open_failed)
  auth::AuditLog& audit = *audit_owner;
  // kcrypto 호출 실패(crypto.op_failed · keygen_failed)를 이 감사 로그에 모은다 — 감사 로그보다 먼저 뗀다.
  auth::setCryptoFailureAudit(&audit);
  struct CryptoAuditDetach {
    ~CryptoAuditDetach() { auth::setCryptoFailureAudit(nullptr); }
  } crypto_audit_detach;
  // 식별 정보(V5)는 시동 때 한 번 계산한다 — /system/version 은 이 값을 그대로 낸다.
  integrity::productIdentity();

  clock::ClockMonitorOptions clock_opts;
  clock_opts.ntp_servers = cfg.time.ntp_servers;
  clock::ClockMonitor clock(clock_opts);
  clock.on_unsynced = [&](const json& data) {
    nvr::dto::Event ev;
    ev.id = nvr::Uuid::generate().str();
    ev.type = "system.clock_unsynced";
    ev.severity = 3;
    ev.start_us = nvr::nowUs();
    ev.source = "server";
    ev.data = data;
    try {
      events.insert(ev);
      auth::AuditEvent ae;
      ae.action = "system.clock_unsynced";
      ae.detail = data;
      audit.write(ae);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "clock.unsynced_record_failed"}, {"error", e.what()}});
    }
  };
  clock.on_step = [&](const json& data) {
    nvr::log::json({{"level", "warn"}, {"event", "clock.step"}, {"data", data}});
    try {
      auth::AuditEvent ae;
      ae.action = "clock.step";
      ae.target = "server";
      ae.detail = data;
      audit.write(ae);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "clock.step_record_failed"}, {"error", e.what()}});
    }
  };
  api::SseHub sse(*db, auth, perms);  // api 보다 먼저 만든다 — 스트림 스레드가 api.stop 까지 허브를 쓴다
  // 저장되는 이벤트(수집 · ONVIF PullPoint · 녹화 · 저장소 · 시스템)를 SSE event 로 낸다(R12.4 — 알람 콘솔 · 순환 멈춤 ·
  // 실시간). 허브가 이벤트 저장소보다 먼저 사라지므로 가드가 허브 소멸 전에 콜백을 뗀다.
  // 이벤트 규칙 실행(S19 E1) — 저장된 이벤트마다 평가한다. cluster 는 아래에서 만들어 rules_cluster 에 걸고,
  // cluster 가 먼저 사라질 때 가드가 떼어 낸다(그사이 이벤트는 평가하지 않는다).
  std::atomic<cluster::ClusterService*> rules_cluster{nullptr};
  // webhook 동작(S19 E2)은 이 큐의 작업 스레드가 보낸다 — 엔진보다 먼저 만들어 엔진보다 늦게 사라진다
  api::WebhookSender webhooks(*db, &secrets, &audit, {});
  api::RuleEngine rules(*db, &audit, [&rules_cluster] {
    auto* c = rules_cluster.load();
    return c && c->isActive();
  });
  rules.setWebhooks(&webhooks);
  api::AlarmStore alarms(*db);  // S16 — 규칙 계약(S19) 전까지의 기본 규칙(severity ≥ 2 · 60초 묶음)
  // 알람 생성은 작업 큐로 — 이벤트를 저장한 스레드(수집 · PullPoint · 녹화)를 nvr.db 쓰기로 막지 않는다
  api::AlarmQueue alarm_queue(alarms, [&sse](const json& a) {
    sse.publish("alarm", a, {a["camera_id"].get<std::string>(), std::nullopt, std::nullopt});
  });
  events.setInsertListener([&sse, &rules, &alarm_queue](const nvr::dto::Event& ev) {
    sse.publishEvent(ev);
    alarm_queue.push(ev);
    rules.push(ev);  // 넣기만 한다 — 평가는 엔진 작업 스레드
  });
  // 다른 운영자 화면의 미확인(T3) 표시를 풀도록 처음 확인을 SSE event_acked 로(R12.4, U-046 backlog 477 ①)
  events.setAckListener([&sse](const nvr::dto::Event& ev) { sse.publishEventAcked(ev); });
  sse.watchAuditCapacity(audit);  // SSE audit_capacity(R12.4 · R8.11)
  struct EventFeedGuard {
    nvr::store::EventIndex& e;
    ~EventFeedGuard() {
      e.setInsertListener({});
      e.setAckListener({});  // 확인 콜백도 sse 보다 먼저 뗀다(리뷰 4d0d 권고 — 앞으로 다른 스레드가 ack 를 불러도 안전)
    }
  } event_feed_guard{events};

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

  // 접속 허용 · 차단 목록(V6) — REST · Media 의 TCP 수락 직후 · TLS 전. 노드 간 리스너(peer_port)에는 걸지 않는다.
  // api 가 수락 훅으로 부르므로 api 보다 먼저 만든다(나중에 사라진다).
  net::NetFilter netfilter(*db);
  netfilter.setAudit(&audit);
  api::ApiServer api(auth, tls);
  api.setIntegrityGuard([&] { return integrity_monitor.writesAllowed(); });
  api.setAcceptFilter([&netfilter](const std::string& ip) { return netfilter.admit(ip, "rest"); });

  // 노드 간 리스너(peer_port, mTLS — PRD R7.9 · R17.4): 클러스터 CA 가 서명하고 node_id 가 피어 목록(증인은 member 목록)에
  // 있는 노드 인증서만 받는다. 거는 쪽도 같은 노드 인증서를 낸다. 단일 구성은 만들지 않는다(R21.5).
  const bool clustered = cfg.cluster.role == "witness" || cfg.cluster.role == "archive" || !cfg.cluster.peers.empty() ||
                         !cfg.cluster.witness.empty();
  std::unique_ptr<api::ApiServer> peer_api;
  cluster::PeerTls peer_tls;
  if (clustered) {
    KekTlsKeyWrap wrap(*keystore, node_id, "node");
    nvr::tls::CertStore node_certs(nodeCertDir(cfg), wrap);
    if (!node_certs.active() || !node_certs.clusterCa()) {
      nvr::log::json({{"level", "error"},
                      {"event", "server.node_cert_missing"},
                      {"hint", "nvr-server --config <파일> --import-node-cert <chain.pem> --key <key.pem> --cluster-ca <ca.pem>"}});
      return 1;
    }
    auto tc = node_certs.loadActive();
    tc.mtls = true;
    tc.allow_tls13 = cfg.tls.allow_tls13;
    tc.allowed_node_ids = cfg.cluster.peer_ids;
    // 조인 토큰이 살아 있는 동안만 인증서 없는 등록 핸드셰이크를 받는다(R17.4 예외 · Q51 「가」)
    tc.enroll_open = [&db] { return cluster::JoinTokenStore(*db).anyLive(); };
    tc.on_peer_rejected = [](const std::string& reason, const std::optional<std::string>& node) {
      const auto colon = reason.find(": ");  // "cert_untrusted: <사유>"
      cluster::PeerFaultLog::instance().fault("in", node.value_or("-"), reason.substr(0, colon),
                                              colon == std::string::npos ? "" : reason.substr(colon + 2));
    };
    peer_tls = {nvr::tls::TlsProvider::create(tc), tc.ca_pem};
    peer_api = std::make_unique<api::ApiServer>(auth, peer_tls.provider);
    peer_api->requirePeerCert({"POST /api/v1/cluster/join"});  // 피어 문 한 곳(Q51) — 등록 경로 말고는 노드 인증서 필수
  }
  if (cfg.cluster.role == "witness") {
    std::function<void(const api::ApiServer&)> print;
    if (print_routes) print = [&](const api::ApiServer& p) { printRoutes(*print_routes, nullptr, nullptr, &p); };
    return cluster::runWitness(
        *peer_api, {cfg.data_dir / "witness.db", cfg.cluster.peer_ids, cfg.cluster.lease_ms, cfg.cluster.grace_ms},
        cfg.bind, cfg.peer_port, stop, print);
  }
  cluster::ClusterConfig cc;
  cc.role = cfg.cluster.role;
  cc.priority = cfg.cluster.priority;
  cc.auto_failback = cfg.cluster.auto_failback;
  cc.lease_ms = cfg.cluster.lease_ms;
  // 반동기 보관함 항목은 클러스터 공용 설정 키(CK)로 AEAD(R7.4) — 증인은 내용을 모른다.
  cc.hold_seal = [&secrets](std::string_view aad, const std::vector<uint8_t>& plain) { return secrets.seal(aad, plain); };
  cc.hold_open = [&secrets](std::string_view aad, const std::vector<uint8_t>& blob) { return secrets.open(aad, blob); };
  // CK 합류 배포(R1.5) — 내 CK 버전들을 내주고, Active 에서 받은 것은 같은 버전으로 내 KEK 에 감싼다.
  cc.ck_export = [&keystore] {
    json keys = json::array();
    const auto active = keystore->nodeKey(nvr::store::NodeKeyKind::Config);
    for (int v = 1; v <= active.version; ++v)
      if (const auto k = keystore->nodeKey(nvr::store::NodeKeyKind::Config, "", v)) {
        std::vector<uint8_t> raw(k->key.data(), k->key.data() + k->key.size());
        keys.push_back({{"version", v}, {"state", k->state}, {"key", nvr::base64Encode(raw)}});
        kc_secure_zero(raw.data(), raw.size());
      }
    return json{{"keys", keys}};
  };
  cc.ck_import = [&keystore](const json& got) {
    for (const auto& k : got.at("keys")) {
      auto key = nvr::base64Decode(k.at("key").get<std::string>()).value_or(std::vector<uint8_t>{});
      keystore->putNodeKeyVersion(nvr::store::NodeKeyKind::Config, "", k.at("version").get<int>(), key,
                                  k.at("state").get<std::string>());
      kc_secure_zero(key.data(), key.size());
    }
  };
  // 받은 CK 로 열리지 않는 카메라 비밀번호 봉인 수(자기 CK 로 감쌌던 값 — 다시 입력해야 한다)
  cc.ck_check = [&db, &secrets] {
    int n = 0;
    db::CameraRepo repo(*db);
    for (const auto& c : repo.list())
      if (const auto enc = repo.passwordEnc(c.id); enc && !enc->empty()) {
        auto plain = secrets.open("nvr-cred|" + c.id, *enc);
        if (!plain) ++n;
        else kc_secure_zero(plain->data(), plain->size());
      }
    return n;
  };
  cc.heartbeat_ms = cfg.cluster.heartbeat_ms;
  cc.grace_ms = cfg.cluster.grace_ms;
  cc.cold_start_wait_ms = cfg.cluster.cold_start_wait_ms;
  cc.node_id = node_id;
  cc.node_name = cfg.node_name.empty() ? node_id : cfg.node_name;
  cc.self_url = self_url;
  cc.media_url = media_url;
  for (size_t i = 0; i < cfg.cluster.peers.size(); ++i) cc.peers.push_back({cfg.cluster.peer_ids[i], cfg.cluster.peers[i]});
  cc.witness = {cfg.cluster.witness_id, cfg.cluster.witness};
  cc.tls = peer_tls;
  cluster::ClusterService cluster(*db, api, peer_api.get(), cc);
  // 7444 등록 처리기(R17.4 예외 · Q51 「가」) — 클러스터 CA 키가 있는 노드(첫 노드)가 합류 노드에 노드 인증서를 발급한다.
  // 성공하면 그 노드를 실행 중에 받고(allowPeer — 다시 시작 없음) nvr-server.json 에 남긴 뒤 설정 MAC 을 다시 봉인한다.
  // 하트비트 · 임대 대상은 설정 cluster.peers(설치 때 적은 주소)를 다시 시작할 때 읽는다.
  std::unique_ptr<cluster::JoinTokenStore> join_store;
  std::unique_ptr<KekTlsKeyWrap> join_wrap;
  std::unique_ptr<nvr::tls::CertStore> join_certs;
  if (peer_api) {
    join_store = std::make_unique<cluster::JoinTokenStore>(*db);
    join_wrap = std::make_unique<KekTlsKeyWrap>(*keystore, node_id, "node");
    join_certs = std::make_unique<nvr::tls::CertStore>(nodeCertDir(cfg), *join_wrap);
    cluster::JoinRouteDeps jd;
    jd.store = join_store.get();
    jd.certs = join_certs.get();
    jd.cluster_info = [&cfg, node_id] {
      json peers = json::array();
      for (size_t i = 0; i < cfg.cluster.peers.size(); ++i)
        peers.push_back({{"node_id", i < cfg.cluster.peer_ids.size() ? cfg.cluster.peer_ids[i] : ""}, {"url", cfg.cluster.peers[i]}});
      return json{{"node_id", node_id},
                  {"peers", peers},
                  {"witness", {{"node_id", cfg.cluster.witness_id}, {"url", cfg.cluster.witness}}}};
    };
    jd.on_joined = [&](const std::string& id, const std::string& url, const std::string& role) {
      cluster.allowPeer(id);
      if (!cfg.config_file.empty() && cluster::rememberJoinedPeer(cfg.config_file, id, url, role))
        config_mac.resealAll();
      else
        nvr::log::json({{"level", "error"}, {"event", "cluster.join_config_failed"}, {"node", id}});
    };
    jd.audit = [&audit](const auth::AuditEvent& e) { audit.write(e); };
    cluster::registerJoinRoute(*peer_api, jd);
  }
  rules_cluster = &cluster;  // Active 노드만 규칙을 실행한다
  // cluster 가 사라지기 전에 규칙 엔진을 멈추고 합류한다 — 작업 스레드가 사라진 cluster 를 보지 않게(리뷰 7a92 MINOR 1)
  struct RulesClusterGuard {
    api::RuleEngine& rules;
    std::atomic<cluster::ClusterService*>& c;
    ~RulesClusterGuard() {
      rules.stop();
      c = nullptr;
    }
  } rules_cluster_guard{rules, rules_cluster};
  // 감사 체크포인트를 피어로 보낼 곳을 걸어 둔다(R8.11 노드 밖 앵커). 미완: 서버가 아직 옛 nvr.db 감사 표(AuditLog 의 legacy
  // 생성자)를 쓰는 동안은 체크포인트를 만들지 않아 실제로는 아무것도 보내지 않는다 — AuditLog::open(audit.db)으로 옮겨야 돈다.
  if (!cc.peers.empty()) audit.setCheckpointSink("peer", std::make_shared<cluster::PeerCheckpointSink>(cc.peers, peer_tls));
  // 라우트는 요청 때 포인터를 읽는다 — 뒤에서 만드는 서비스는 만든 자리에서 채운다.
  api::RouteContext routes;
  routes.db = db.get();
  routes.auth = &auth;
  routes.perms = &perms;
  routes.audit = &audit;
  routes.secrets = &secrets;
  routes.webhooks = &webhooks;
  routes.cluster = &cluster;
  routes.config = &cfg;
  routes.keys = keystore.get();
  routes.keyring = &keyring;
  routes.recindex = index.get();
  // 볼륨 남은 공간은 작업 스레드가 5초마다 잰다 — SSE storage · health 는 캐시만(끊긴 볼륨이 주 루프 · 요청을 막지 않게)
  api::VolumeSpace volume_space(std::chrono::seconds(5));
  routes.volume_space = &volume_space;
  routes.integrity_monitor = &integrity_monitor;
  routes.events = &events;
  // 이벤트 스냅샷(R6 — 클립 DEK 로 암호화해 둔 것)을 복호화해 GET /events/{id}/snapshot 에 준다. 쓰는 쪽(받기)은 다음 장.
  routes.event_snapshots = [&keyring](const nvr::dto::Event& ev) -> std::optional<api::RouteContext::EventSnapshot> {
    auto s = nvr::server::record::readEventSnapshot(keyring, ev);
    if (!s) return std::nullopt;
    return api::RouteContext::EventSnapshot{std::move(s->data), s->content_type};
  };
  routes.clock = &clock;
  routes.sse = &sse;
  routes.alarms = &alarms;
  routes.netfilter = &netfilter;
  routes.certs = &certs;
  routes.node_id = node_id;
  routes.media_url = media_url;
  // 클라이언트에는 로그인한 이름 · 닿은 주소로 알린다 — 모든 주소로 열었을 때 다른 PC 에 자기 루프백을 알리지 않게.
  routes.media_url_for = [&cfg, san = certs.active() ? certs.active()->san : std::vector<std::string>{}](
                             const httplib::Request& req) { return advertisedMediaUrl(cfg, san, req); };
  config_backup::ConfigBackup cfg_backup(*db, &secrets,
                                         {node_id, cfg.config_file, config_backup::kIterations,
                                          [&config_mac] { config_mac.resealAll(); },
                                          integrity::loadConfigMacKey(*keystore)});
  routes.config_backup = &cfg_backup;
  api::registerCoreRoutes(api, routes);
  auth.reportReservedNames();  // 감사는 registerCoreRoutes 가 붙였다
  registerDoctorRoutes(api, routes);
  registerDiagnosticsRoutes(api, routes);

  onvif::OnvifManager onvif(*db, &secrets, cfg.discovery);
  onvif.setSecurity(cfg.product.profile == "certified", &audit);  // V10 — 카메라 구간 인증 방식 · TLS 신뢰
  // 카메라 검색 범위(R15) — 조사 · 등록 대상은 settings.camera_subnets 안이어야 한다(루프백은 개발 판 시험 설정만).
  onvif::CameraScope camera_scope(*db, {cfg.discovery.allow_loopback, {cfg.bind}});
  onvif.setCameraScope(&camera_scope);
  routes.camera_scope = &camera_scope;
  onvif::registerRoutes(api, onvif);
  onvif::PtzOptions ptz_opts;
  ptz_opts.active = [&rules_cluster] {  // 홈 복귀는 Active 노드만(이벤트 규칙과 같은 판정)
    auto* c = rules_cluster.load();
    return c && c->isActive();
  };
  auto ptz = onvif::registerPtzRoutes(api, onvif, perms, ptz_opts);  // S22 P2 — PTZ 제어(감사는 onvif 의 감사 기록)
  // S22 P3a 홈 복귀 — 1초마다 기한이 된 카메라를 홈으로. onvif 뒤에 만들어 onvif 보다 먼저 멈춘다.
  std::jthread ptz_home([ptz](std::stop_token stop) {
    std::mutex mu;
    std::condition_variable_any cv;
    std::unique_lock lk(mu);
    while (!stop.stop_requested()) {
      cv.wait_for(lk, stop, std::chrono::seconds(1), [] { return false; });  // 멈춤 요청이면 곧바로 깬다
      if (stop.stop_requested()) break;
      try {
        ptz->returnHome();
      } catch (const std::exception& e) {  // DB 읽기 실패 등 — 다음 차례에 다시
        nvr::log::json({{"level", "error"}, {"event", "ptz.home_return_failed"}, {"error", e.what()}});
      }
    }
  });

  ingest::IngestOptions ingest_opts;
  ingest_opts.secrets = &secrets;
  ingest_opts.live_linger_s = cfg.live_linger_s;
  ingest_opts.certified = cfg.product.profile == "certified";
  // 이름 host 는 연결 때 풀린 주소가 카메라 대역 · 자기 주소 규칙을 다시 지나야 한다(DNS 재바인딩, R15).
  ingest_opts.check_address = [&camera_scope](const std::string& ip) { return camera_scope.check(ip, 0); };  // V10 — 평문 RTSP · MD5 Digest 거부
  // 재연결 앞 인증 없는 장치 대조(R15 ③ · P3a) — 조사 경로와 같은 불일치 처리(onvif)를 쓴다.
  ingest_opts.pre_connect_check = [&onvif](const std::string& id) { return onvif.preConnectCheck(id); };
  ingest::CameraSessionManager sessions(*db, &events, ingest_opts);
  // 카메라 세션 예산(R20.2) — 모든 노드의 세션 합: 하트비트로 자기 세션 수를 알리고 피어 값을 실측 한도에 더한다.
  cluster.camera_sessions = [&sessions] { return sessions.sessionCounts(); };
  cluster.recording_digest = [&sessions] {
    json a = json::array();
    for (const auto& c : sessions.recordingDigest()) a.push_back(c);
    return a;
  };
  cluster.record_blocked = [&sessions] {  // H5-4 — 세션 한도로 녹화가 막힌 카메라(옛 노드가 보고 양보한다)
    json a = json::array();
    for (const auto& c : sessions.recordBlocked()) a.push_back(c);
    return a;
  };
  sessions.setPeerSessions(
      [&cluster](const std::string& cam, int64_t max_age_us) { return cluster.peerCameraSessions(cam, max_age_us); });
  sessions.setAudit(&audit);
  ingest::retireRecordAudio(*db, &audit);
  // 진단 화면의 서버 내부 지연(R18.4) — Media 는 아래에서 만들어 routes.media 에 건다. 마지막 녹화 조각은 색인에서(S10).
  ingest::registerRoutes(
      api, sessions,
      [&routes](const std::string& id) {
        return routes.media ? media::latencyJson(routes.media->liveLatency(id)) : nlohmann::json(nullptr);
      },
      [&routes](const std::string& id) {
        return routes.media ? media::liveStartJson(routes.media->liveStart(id)) : nlohmann::json(nullptr);
      },
      index.get());
  routes.sessions = &sessions;
  routes.onvif = &onvif;

  record::RecorderOptions rec_opts{cfg.volumes, *nvr::Uuid::parse(node_uuid)};
  rec_opts.spare_volumes = cfg.spare_volumes;
  rec_opts.audit = &audit;
  // 녹화 상태(S5 R6) — 카메라 끊김(reason camera)은 SseHub 가 채널 오르내림으로 이미 알리므로 그 밖의 까닭만 SSE 로 낸다
  rec_opts.on_recording_state = [&sse](const json& j) {
    if (j.value("reason", "") == "camera") return;
    sse.publish("recording_state", j, {j["camera"].get<std::string>(), std::nullopt, std::nullopt});
  };
  record::Recorder recorder(*db, *index, keyring, rec_opts);
  // 이중화 화면의 노드 수 · 부하(S14 — 하트비트 · status). 부하는 수신 · 녹화 쓰기 바이트와 CPU 를 앞 표본과의 차이로.
  NodeLoadMeter node_load([&sessions] { return sessions.rxBytes(); }, [&recorder] { return recorder.writtenBytes(); });
  routes.node_load = [&node_load] { return node_load.sample(); };  // health cpu(U-054 K3)
  cluster.node_load = [&sessions, &node_load] {
    json j = sessions.channelCounts();
    j.update(node_load.sample());
    return j;
  };
  record::StorageManager storage(*index, keyring, *db, &audit, node_uuid);
  // 저장 정리(주 루프 60초)도 공간을 직접 재지 않는다 — 캐시가 30초보다 오래됐으면 모름(그 볼륨은 공간으로 지우지 않는다)
  storage.setSpace([&volume_space](const std::filesystem::path& p) -> std::optional<std::pair<uint64_t, uint64_t>> {
    const auto e = volume_space.fresh(p, kSpaceMaxAgeUs);
    if (!e || !e->space) return std::nullopt;
    return std::pair{e->space->total, e->space->free};
  });
  // 격리(fenced) 노드는 용량 보호만 — 기간 만료 삭제 · DEK 파기는 미룬다(PRD R7.3 · S5 R8a)
  storage.setFenced([&cluster] { return cluster.state() == cluster::State::Fenced; });
  storage.setClockTrusted([&clock] { return clock.trustedForExpiry(); });  // 시계 도약 · 동기화 깨짐이면 만료 · 파기를 미룬다
  live::LiveHub hub(sessions, cfg.live.gop_cache_max_ms);
  routes.recorder = &recorder;
  routes.storage = &storage;
  routes.live = &hub;
  sessions.addSink(&recorder, /*records=*/true);
  sessions.addSink(&hub);
  // 녹화(주)가 세션 한도에 걸리면 라이브 단계의 시청자를 녹화 채널 팬아웃(stream 0)으로 옮긴다(R20.2 · H5-3)
  sessions.setLivePreempt([&hub](const std::string& cam, int stream) { hub.moveSubscribers(cam, stream, 0); });
  sessions.addSink(&sse);
  // 이벤트 스냅샷(R6 934): 카메라 이벤트가 저장되면 카메라 JPEG(없으면 마지막 IDR)을 clip DEK 로 암호화해 첫 녹화 볼륨의
  // events/ 아래에 두고 snapshot_path 를 채운다. 보존 · 파기는 StorageManager(카메라 retention_days · 그날 녹화 DEK 파기 때
  // .snap 삭제 + clip DEK 파기). 프라이버시 마스크가 걸린 카메라(privacy_masks.masks 가 비지 않음)는 받지 않는다(R8.9 1단계).
  record::EventSnapshotTakerDeps snap_deps;
  snap_deps.keys = &keyring;
  snap_deps.events = &events;
  snap_deps.root = cfg.volumes.empty() ? cfg.data_dir : std::filesystem::path(cfg.volumes.front());
  snap_deps.camera = [&db](const std::string& id) { return db::CameraRepo(*db).get(id); };
  snap_deps.masked = record::hasPrivacyMasks;
  snap_deps.fetch_jpeg = [&onvif](const nvr::dto::Camera& c) -> std::optional<record::EventSnapshotData> {
    auto r = onvif.fetchSnapshot(c, 4u << 20, 3000);
    if (!r.ok || r.body.size() < 4 || static_cast<uint8_t>(r.body[0]) != 0xFF || static_cast<uint8_t>(r.body[1]) != 0xD8)
      return std::nullopt;  // JPEG 이 아니면 IDR 로 대신한다
    return record::EventSnapshotData{std::vector<uint8_t>(r.body.begin(), r.body.end()), "image/jpeg"};
  };
  snap_deps.latest_idr = [&hub](const std::string& id) -> std::optional<record::EventSnapshotData> {
    auto f = hub.latestKeyframe(id);
    if (!f || f->data.empty()) return std::nullopt;
    return record::EventSnapshotData{f->data, f->codec == nvr::Codec::H265 ? "video/h265" : "video/h264"};
  };
  record::EventSnapshotTaker snapshots(std::move(snap_deps));
  snapshots.start();
  // PullPoint 이벤트 구독(R5.4) — 임대를 가진 Active 만 · 녹화 대상 카메라만 구독하고, 받은 알림과
  // camera.event_unavailable 은 events.db 에 둔다(GET /events). 저장한 뒤 스냅샷을 받는다 — 종료 때는 shutdown 이
  // onvif.stopPullPoints 로 구독기를 먼저 멈춘 뒤 snapshots 가 파괴된다(리뷰2 88be M1).
  onvif::wirePullPoint(onvif, *db, events, [&cluster] { return cluster.isActive(); },
                       [&snapshots](const nvr::dto::Event& e) { snapshots.onEvent(e); });

  NodeTicketKeys tickets(*keystore, node_id);
  routes.tickets = &tickets;
  // 라이브 사다리는 세션 예산 한도에서 다른 노드가 그 카메라에 연 세션(살아 있는 피어 하트비트 3초 안)을 뺀다(R20.2)
  live::DbLadderSource ladder(*db, [&cluster](const std::string& cam) { return cluster.peerCameraSessions(cam, 3'000'000); });
  media::MediaDeps media_deps{auth, perms, hub, *index, keyring, &tickets, &ladder};
  // REST 를 평문으로 연 개발 빌드(tls.enabled=false)도 Media 는 저장된 인증서로 TLS 로만 연다 — 인증서가 없으면 열지 않는다
  // (결정 H · PRD 140, 개발 평문은 7080 REST 만).
  media_deps.tls = tls;
  if (!media_deps.tls && certs.active()) {
    auto tc = certs.loadActive();
    tc.allow_tls13 = cfg.tls.allow_tls13;
    media_deps.tls = nvr::tls::TlsProvider::create(tc);
  }
  if (!media_deps.tls)
    nvr::log::json({{"level", "error"},
                    {"event", "server.media_needs_tls"},
                    {"media_port", cfg.media_port},
                    {"hint", "Media 포트는 평문으로 열지 않는다 — nvr-server --config <파일> --gen-cert"}});
  media_deps.accept_filter = [&netfilter](const std::string& ip) { return netfilter.admit(ip, "media"); };
  media_deps.audit = &audit;
  media_deps.token_reject_reason = [&auth](const std::string& token_hash) { return auth.tokenRejectReason(token_hash); };
  media::MediaServer media(media_deps);
  routes.user_streams = [&media](const std::string& user_id) { return media.userStreams(user_id); };  // S12-07
  routes.media = &media;
  // 노드를 넘는 재생 endpoint(R7.5 · H4-4): 녹화 위치 표(다른 노드) + 자기 recindex span 으로 나누고, 다른 노드의 티켓은 그 노드에
  // 노드 간 POST /cluster/tickets 로 받는다(그 노드 키 — aud 가 노드마다 다르다, R19.6)
  media::EndpointOptions endpoint_opts{media_url, node_id, routes.media_url_for, [&auth] { return auth.permEpoch(); }};
  endpoint_opts.locations = [&](const std::string& cam, int64_t from, int64_t to) {
    std::vector<media::PlaybackLocation> out;
    for (const auto& r : db->query("SELECT node_id, from_us, to_us, reason FROM recording_locations WHERE camera_id=? AND "
                                   "stream=0 AND node_id<>? AND from_us<=? AND (to_us IS NULL OR to_us>=?)",
                                   {cam, node_id, to, from}))
      out.push_back({r["node_id"].get<std::string>(), r["from_us"].get<int64_t>(), r["to_us"].is_null() ? int64_t{-1} : r["to_us"].get<int64_t>(),
                     !r["to_us"].is_null(), r["reason"] == "active"});
    if (out.empty()) return out;  // 다른 노드 녹화가 없으면 자기 endpoint 하나(지금과 같다)
    const int64_t now = nvr::nowUs();
    const bool active = cluster.isActive();
    for (const auto& s : index->spans(cam, 0, from, to))  // 녹화 중(끝에서 2초 안)은 열린 구간 — span 보고와 같은 규칙
      out.push_back({node_id, s.start_us, s.end_us, now - s.end_us > locations::kOpenGapUs, active});
    return out;
  };
  endpoint_opts.node_media_url = [&](const std::string& node) {
    for (const auto& n : cluster.nodes())
      if (n.id == node) return n.media;
    return std::string();
  };
  endpoint_opts.peer_ticket = [&](const std::string& node, const json& body) -> std::optional<std::string> {
    for (const auto& p : cc.peers) {
      if (p.node_id != node) continue;
      const auto r = cluster::peerRequest(peer_tls, p.url, node, "POST", "/api/v1/cluster/tickets", body.dump(), 500, 2000);
      const json j = r.status == 200 ? json::parse(r.body, nullptr, false) : json();
      if (j.is_object() && j.contains("ticket") && j["ticket"].is_string()) return j["ticket"].get<std::string>();
      return std::nullopt;
    }
    return std::nullopt;
  };
  media::registerEndpointRoutes(api, perms, tickets, endpoint_opts);
  if (peer_api)
    peer_api->publicRoute("POST", "/api/v1/cluster/tickets", [&](const httplib::Request& req, httplib::Response& res) {
      if (!cluster::requirePeer(req, res, cfg.cluster.peer_ids)) return;
      const auto t = media::issuePeerTicket(json::parse(req.body, nullptr, false), tickets, auth.permEpoch());
      if (!t) return api::sendError(res, 400, "bad_request", "본문은 {u, sid, cam, ops, from, to} 이다");
      api::sendJson(res, 200, {{"ticket", *t}});
    });
  // 노드를 넘는 타임라인(R7.5 · H4-3): 녹화 위치 표의 다른 노드 구간은 그 노드에 노드 간 GET /cluster/spans 로 묻는다
  playback::PeerTimeline peer_timeline;
  peer_timeline.self = node_id;
  peer_timeline.locations = [&db](const std::string& cam, int64_t from, int64_t to) {
    std::vector<std::tuple<std::string, int64_t, int64_t>> out;
    for (const auto& r : db->query("SELECT node_id, from_us, to_us FROM recording_locations WHERE camera_id=? AND stream=0 "
                                   "AND from_us<=? AND (to_us IS NULL OR to_us>=?)",
                                   {cam, to, from}))
      out.emplace_back(r["node_id"], r["from_us"], r["to_us"].is_null() ? int64_t{-1} : r["to_us"].get<int64_t>());
    return out;
  };
  peer_timeline.fetch = [&](const std::string& node, const std::string& cam, int64_t from,
                            int64_t to) -> std::optional<json> {
    for (const auto& p : cc.peers) {
      if (p.node_id != node) continue;
      const auto r = cluster::peerRequest(peer_tls, p.url, node, "GET",
                                          "/api/v1/cluster/spans?camera=" + cam + "&from=" + std::to_string(from) +
                                              "&to=" + std::to_string(to),
                                          "", 500, 2000);
      const json b = r.status == 200 ? json::parse(r.body, nullptr, false) : json();
      if (b.is_object() && b.contains("spans")) return std::optional<json>(b["spans"]);
      return std::nullopt;
    }
    return std::nullopt;
  };
  playback::registerRoutes(api, *index, perms, &peer_timeline, &alarms, [&db](const std::string& id) {
    const auto c = db::CameraRepo(*db).get(id);
    return c ? c->recording.retention_days : nvr::dto::RecordingSettings{}.retention_days;
  });
  if (peer_api)
    peer_api->publicRoute("GET", "/api/v1/cluster/spans", [&](const httplib::Request& req, httplib::Response& res) {
      if (!cluster::requirePeer(req, res, cfg.cluster.peer_ids)) return;
      int64_t from = 0, to = 0;
      try {
        from = std::stoll(req.get_param_value("from"));
        to = std::stoll(req.get_param_value("to"));
      } catch (...) {
        return api::sendError(res, 400, "bad_request", "camera · from · to 가 필요하다");
      }
      const std::string cam = req.get_param_value("camera");
      if (cam.empty() || from >= to) return api::sendError(res, 400, "bad_request", "camera · from < to 가 필요하다");
      api::sendJson(res, 200, {{"spans", playback::localSpans(*index, cam, from, to)}});
    });

  // Active 는 모두 녹화한다. Standby 는 dual_record 카메라만 녹화한다(PRD R7.5 — 카메라별 판정은 세션 관리자가 한다).
  // fenced 는 하던 녹화를 계속한다(영상 보존 우선).
  auto recordingAllowed = [&] { return cluster.isActive() || cluster.state() == cluster::State::Fenced; };
  // 조사 결과는 복제 테이블(cameras)에 쓰므로 active 일 때만 조사한다.
  auto probeIfNeeded = [&](const std::string& id) {
    auto c = db::CameraRepo(*db).get(id);
    if (c && !c->onvif_url.empty() && c->probe_state.empty()) onvif.probeAsync(id);
  };
  // users 를 쓰므로 active 일 때만 — Standby 가 따로 만들면 복제되는 admin 과 username 이 부딪친다.
  auto bootstrap = [&] {
    // 설치판 --setup 이 넘긴 파일(<data>/admin-password.txt — 읽고 지운다 · 일회용 bootstrap-admin-password.txt — 읽기만) 또는
    // 개발 판 설정의 bootstrap_admin_password(R22.13)
    const std::string password =
        cfg.bootstrap_admin_password.empty() ? takeBootstrapPassword(cfg.data_dir) : cfg.bootstrap_admin_password;
    if (password.empty()) return;
    try {
      // 첫 시동(users 0행)이면 설치 때 받은 첫 관리 단말 IP 를 함께 넣는다(R8.7 · R22.13). 그 뒤에는 관리자가 고친
      // 목록을 되살리지 않게 다시 넣지 않는다.
      if (db::UserRepo(*db).empty()) {
        applyFirstStartSettings(cfg, *db, index.get());  // --setup 의 대역 · 볼륨 할당(R22.13)
        for (const auto& ip : cfg.bootstrap.mgmt_ips)
          if (auto err = auth.addMgmtTerminal(ip, "설치"); !err.empty())
            nvr::log::json({{"level", "error"}, {"event", "server.bootstrap_mgmt_ip_failed"}, {"ip", ip}, {"error", err}});
        if (cfg.bootstrap.mgmt_ips.empty())
          nvr::log::json({{"level", "warn"},
                          {"event", "server.bootstrap_mgmt_ip_missing"},
                          {"hint", "설정 bootstrap.mgmt_ips 에 첫 관리 단말 IP 를 둔다(로컬 복구: nvr-server admin mgmt-ip add <ip>)"}});
      }
      auth.bootstrapAdmin(cfg.bootstrap.admin_username, password, cfg.bootstrap.admin_must_change);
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
  // SSE config_changed(R12.4) — 설정 표의 행이 바뀌면(이 노드의 쓰기 · 복제 적용 모두) {table, id}
  const int config_sub = db->subscribe([&sse](const db::Change& ch) {
    if (auto e = api::configChangedEvent(ch)) sse.publish("config_changed", e->data, e->scope);
  });
  // fenced 면 isActive()(임대) 가 false 라 아래 처리가 ONVIF 조사를 멈추고 녹화는 이어 간다(PRD R7.3).
  cluster.on_state_change = [&pending, &media, &cluster, grace_s = cfg.cluster.fenced_media_grace_s](cluster::State s) {
    {
      std::lock_guard lk(pending.mu);
      pending.role = true;
      pending.cv.notify_all();
    }
    // 임대를 잃은 노드(fenced)는 새 영상을 받지 않고 열린 것은 유예 뒤 닫는다(R7.3). Standby 는 영상을 그대로 제공한다.
    std::string active_url;
    for (const auto& n : cluster.nodes())
      if (n.role == "active") active_url = n.url;
    media.setFenced(s == cluster::State::Fenced, std::chrono::seconds(grace_s), active_url);
  };
  cluster.on_audit = [&audit](const auth::AuditEvent& e) { audit.write(e); };
  cluster.on_event = [&sse](const json& e) { sse.publish("cluster", e); };  // SSE cluster(R12.4) — 로그인한 연결 모두

  // 1판이 KEK 로 직접 감싼 카메라 비밀번호를 CK 봉투로 다시 감싼다. cameras 는 복제 테이블이라 Active 만 쓴다.
  auto rewrapSecrets = [&] {
    try {
      rewrapCameraSecrets(*db, *keystore, secrets);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "keys.camera_secret_rewrap_failed"}, {"error", e.what()}});
    }
  };

  // 업그레이드 때 한 번 — 기존 카메라 호스트로 빈 카메라 대역을 채운다(결정 P(2)). settings 는 복제 테이블이라 Active 만 쓴다
  // (정확성 재리뷰 N2). Standby 의 표시는 남아 있다가, Active 가 되었을 때 대역이 이미 복제되어 있으면 채우지 않고 지운다.
  auto seedSubnets = [&] {
    try {
      onvif::seedCameraSubnets(*db, &audit);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "camera_subnets.upgrade_seed_failed"}, {"error", e.what()}});
    }
  };

  // 탈부착 감시도 주 루프에서는 캐시만 — 오래되면 모름(앞 상태 그대로 — 끊긴 볼륨을 '뽑힘'으로 남기지 않는다).
  // 시동 한 번(주 루프 전)은 지금처럼 그 자리에서 잰다 — 시동 감사 storage.volume_attach 가 첫 정리 주기(60초)로 밀리지 않게.
  bool watch_direct = true;
  record::VolumeWatch volume_watch(cfg.volumes, &audit,
                                   [&volume_space, &watch_direct](const std::filesystem::path& p) -> std::optional<record::VolumeWatch::Reading> {
                                     if (watch_direct) {
                                       std::error_code ec;
                                       const auto s = std::filesystem::is_directory(p, ec) ? api::VolumeSpace::diskSpace(p) : std::nullopt;
                                       if (!s) return record::VolumeWatch::Reading{};
                                       return record::VolumeWatch::Reading{true, static_cast<int64_t>(s->total), static_cast<int64_t>(s->free)};
                                     }
                                     const auto e = volume_space.fresh(p, kSpaceMaxAgeUs);
                                     if (!e) return std::nullopt;
                                     if (!e->space) return record::VolumeWatch::Reading{};
                                     return record::VolumeWatch::Reading{true, static_cast<int64_t>(e->space->total),
                                                                         static_cast<int64_t>(e->space->free)};
                                   });

  // 자체시험(V8) — 시동 때 · 하루 1회(무결성 검사와 같은 주기) · POST /system/selftest. 항목을 더할 때는 add 한 줄.
  selftest::SelfTestRegistry selftests(&audit);
  selftests.add(selftest::kcryptoSelfTest());
  selftests.add(selftest::authSelfTest(*db, auth));
  selftests.add(selftest::auditSelfTest(audit));
  selftests.add(selftest::makeSelfTest("netfilter", [&netfilter] {
    auto n = netfilter.selfTest();
    return selftest::SelfTestResult{n.ok, n.detail};
  }));
  selftests.add(record::makeSelfTestProvider(recorder));
  selftests.add(media::makeSelfTestProvider(media));
  selftests.add(integrity::makeSelfTestProvider(integrity_monitor));
  selftests.add(selftest::tlsSelfTest(tls));
  // 암호(kcrypto) · 무결성 실패는 모듈의 기존 대응(ERROR · 관리 쓰기 제한)이 이미 돈다. 그 밖의 항목 실패는 경보(심각) —
  // 관리 쓰기는 막지 않는다(R21.7).
  selftests.on_failure = [&](const json& report) {
    json failed = json::array();
    for (const auto& i : report["items"])
      if (!i["ok"].get<bool>() && i["name"] != "kcrypto" && i["name"] != "integrity") failed.push_back(i);
    if (failed.empty()) return;
    nvr::log::json({{"level", "critical"}, {"event", "system.selftest_failed"}, {"items", failed}});
    try {
      nvr::dto::Event ev;
      ev.id = nvr::Uuid::generate().str();
      ev.type = "system.selftest_failed";
      ev.severity = 3;
      ev.start_us = nvr::nowUs();
      ev.source = "server";
      ev.data = {{"items", failed}, {"trigger", report["trigger"]}};
      events.insert(ev);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "system.selftest_event_failed"}, {"error", e.what()}});
    }
  };
  routes.selftest = &selftests;

  // 암호 모듈 ERROR 30초 뒤 kc_init() 자동 1회(PRD R1.2 · R15). 녹화기는 APPROVED 로 돌아오면 다음 IDR 부터 새 파일을 연다.
  // ERROR 동안은 감사 체인(HMAC)을 쓸 수 없어 로그 · SSE 로만 알리고, 돌아온 뒤 감사에 남긴다.
  auto publishCrypto = [&sse](const char* state) {
    json data{{"state", state}};
    if (std::string(state) != "APPROVED") data["last_error"] = kc_last_error();
    sse.publish("crypto", data);
  };
  // 로컬 콘솔 요청(nvr-server crypto reinit, 결정 I)은 nvr.db 로컬 값으로 받아 감시가 1초 안에 처리한다.
  CryptoRecovery::Options crypto_opts;
  crypto_opts.take_request = [&db] { return takeReinitRequest(*db); };
  CryptoRecovery crypto_recovery(crypto_opts, {[&] {
                                        nvr::log::json({{"level", "critical"}, {"event", "crypto.error"}, {"error", kc_last_error()}});
                                        publishCrypto("ERROR");
                                      },
                                      [&](bool ok) {
                                        nvr::log::json({{"level", ok ? "warn" : "critical"},
                                                        {"event", "crypto.auto_reinit"},
                                                        {"ok", ok},
                                                        {"error", ok ? "" : kc_last_error()}});
                                        publishCrypto(ok ? "APPROVED" : "ERROR");
                                        if (!ok) return;
                                        auth::AuditEvent ev;
                                        ev.action = "crypto.reinit";
                                        ev.target = "kcrypto";
                                        ev.detail = {{"trigger", "auto"}, {"before", "ERROR"}, {"after", "APPROVED"}};
                                        audit.write(ev);
                                      },
                                      [&](const std::string& result, const json& req) {
                                        const bool approved = kc_get_state() == KC_STATE_APPROVED;
                                        const std::string error = approved ? "" : kc_last_error();
                                        nvr::log::json({{"level", result == "ok" ? "warn" : "critical"},
                                                        {"event", "crypto.console_reinit"},
                                                        {"result", result},
                                                        {"os_user", req.value("os_user", "")},
                                                        {"error", error}});
                                        if (result != "not_needed") publishCrypto(approved ? "APPROVED" : "ERROR");
                                        writeReinitResult(*db, {{"requested_us", req.value("requested_us", int64_t{0})},
                                                                {"result", result},
                                                                {"state", approved ? "APPROVED" : "ERROR"},
                                                                {"done_us", nvr::nowUs()},
                                                                {"error", error}});
                                        // ERROR 에 남았으면 감사 체인(HMAC)을 쓸 수 없다 — 로그로만 남는다.
                                        if (!approved) return;
                                        auth::AuditEvent ev;
                                        ev.action = "crypto.reinit";
                                        ev.username = req.value("os_user", "");
                                        ev.target = "kcrypto";
                                        ev.result = result == "ok" ? "ok" : "denied";
                                        ev.reason = result == "ok" ? req.value("reason", "") : "not_needed";
                                        ev.detail = {{"trigger", "console"},
                                                     {"local_admin", req.value("local_admin", "")},
                                                     {"requested_reason", req.value("reason", "")},
                                                     {"before", result == "ok" ? "ERROR" : "APPROVED"},
                                                     {"after", "APPROVED"}};
                                        audit.write(ev);
                                      }});

  // 녹화 위치 보고 — 1초마다(R7.5). 노드 간 보고(접속 2초 · 응답 5초)가 주 루프의 역할 변경 · 전환 처리를 늦추지 않게 따로
  // 돈다(t183 5f12 리뷰 MINOR 3 · 총괄). 스레드는 span_reporter 뒤(주 루프 앞)에 만들어 먼저 파괴되고, shutdown 이 먼저 멈춘다.
  std::jthread* span_ticker = nullptr;

  auto shutdown = [&] {
    if (span_ticker && span_ticker->joinable()) {
      span_ticker->request_stop();
      span_ticker->join();
    }
    // PullPoint 구독기가 이벤트 싱크로 잡은 객체보다 먼저 멈춘다 — 지역 변수는 거꾸로 파괴되므로 onvif(먼저 선언)가 가장
    // 나중에 파괴된다(리뷰2 88be M1).
    onvif.stopPullPoints();
    crypto_recovery.stop();
    selftests.stop();
    sse.stop();
    api.stop();
    cluster.stop();  // 노드 간 API 를 멈추기 전에 — 기다리는 롱 폴링을 깨운다(H2 C4)
    if (peer_api) peer_api->stop();
    media.stop();
    sessions.stop();
    recorder.stop();
    clock.stop();
    db->unsubscribe(sub);
    db->unsubscribe(config_sub);
    integrity_monitor.stop();
    config_mac.stop();
  };

  // 녹화 위치 표(R7.5 · H4-2): 각 노드가 자기 span 을 Active 에 올리고(노드 간 POST /cluster/spans) Active 가 기록한다.
  // 단일 구성은 자기가 Active 라 바로 기록한다. 보낼 곳은 그 Active 의 노드 간 주소(설정 cluster.peers).
  locations::SpanReporter span_reporter({index.get(), db.get(), node_id, [&sessions] { return sessions.recordingCameras(); },
                                         [&cluster] { return cluster.isActive(); }, [&cluster] { return cluster.epoch(); },
                                         [&](const json& body) {
                                           for (const auto& n : cluster.nodes()) {
                                             if (n.role != "active" || n.id == node_id) continue;
                                             for (const auto& p : cc.peers)
                                               if (p.node_id == n.id)
                                                 return cluster::peerRequest(peer_tls, p.url, p.node_id, "POST",
                                                                             "/api/v1/cluster/spans", body.dump(), 2000, 5000)
                                                            .status == 200;
                                           }
                                           return false;
                                         },
                                         cfg.data_dir / "spans-queue.json"});
  if (peer_api)
    peer_api->publicRoute("POST", "/api/v1/cluster/spans", [&](const httplib::Request& req, httplib::Response& res) {
      const auto from = cluster::requirePeer(req, res, cfg.cluster.peer_ids);
      if (!from) return;
      json out;
      const int st = locations::acceptReport(*db, *from, cluster.epoch(), cluster.isActive(),
                                             json::parse(req.body, nullptr, false), &out);
      if (st != 200) {  // acceptReport 는 200 · 400 · 409 만 — 코드는 오류 표(R12.3)의 글자로 넘긴다(ErrorCodes 시험이 훑는다)
        const std::string message = out["error"]["message"];
        return api::sendError(res, st, st == 409 ? "not_active" : "bad_request", message);
      }
      api::sendJson(res, st, out);
    });

  if (print_routes) {
    printRoutes(*print_routes, &api, media_deps.tls ? "tls" : "plain", peer_api.get());
    shutdown();
    return 0;
  }
  recorder.start();
  volume_watch.poll();
  watch_direct = false;
  clock.start();
  // 역할을 정하고 admin 을 만든 뒤에 REST 를 연다 — 첫 하트비트가 닿지 않는 피어를 기다리는 동안 들어온 로그인이
  // 아직 없는 admin 때문에 실패하지 않게.
  cluster.start();
  if (cluster.isActive()) {
    rewrapSecrets();
    seedSubnets();
    bootstrap();
    onvif.startupCheck();
  }
  if (!api.start(cfg.bind, cfg.api_port)) {
    nvr::log::json({{"level", "error"}, {"event", "server.api_listen_failed"}, {"bind", cfg.bind}, {"port", cfg.api_port}});
    shutdown();
    return 1;
  }
  // 노드 간 리스너는 역할 · 표(cluster.start)를 읽은 뒤에 연다 — 저장된 표를 읽기 전의 임대 요청에 답하지 않게.
  if (peer_api && !peer_api->start(cfg.bind, cfg.peer_port)) {
    nvr::log::json(
        {{"level", "error"}, {"event", "server.peer_listen_failed"}, {"bind", cfg.bind}, {"port", cfg.peer_port}});
    shutdown();
    return 1;
  }
  if (!media.start(cfg.bind, cfg.media_port)) {
    nvr::log::json(
        {{"level", "error"}, {"event", "server.media_listen_failed"}, {"bind", cfg.bind}, {"port", cfg.media_port}});
    shutdown();
    return 1;
  }
  // make-before-break(R7.3 · R7.5): Active 에서 내려가면 녹화하던 카메라를 새 Active 가 녹화 중임을 본 뒤 30초 겹쳐 멈춘다.
  constexpr int64_t kHandoverOverlapUs = 30'000'000;
  constexpr int64_t kActiveDigestMaxAgeUs = 3'000'000;  // 하트비트 1초 — 세 번 못 받으면 확인할 수 없음(계속 녹화)
  ingest::RecordingHandover handover(kHandoverOverlapUs);
  ingest::RecordingGapMeter gap_meter;  // 전환 공백 실측 → 감사 cluster.failover(R7.6)
  // 녹화 위치 reason — 이 노드가 녹화를 맡은 까닭(R7.5): fenced · 전이 사유(failover · switchover · force) · 그 밖은 active
  auto recordingReason = [&] {
    if (cluster.state() == cluster::State::Fenced) return std::string("fenced");
    const std::string r = cluster.lastActivation().reason;
    return r == "failover" || r == "switchover" || r == "force" ? r : std::string("active");
  };
  bool was_allowed = recordingAllowed();
  sessions.setRecordingAllowed(was_allowed);
  sessions.start();
  nvr::log::json({{"event", "server.start"},
                  {"node", node_id},
                  {"state", cluster::stateName(cluster.state())},
                  {"epoch", cluster.epoch()},
                  {"api", self_url},
                  {"media", media_url}});
  // audit.start(V4) — 정상 종료 표지가 남아 있으면 앞 실행이 비정상 종료다(serviceStarted 가 표지를 새로 쓰기 전에 본다).
  // time.* 가 앞 시동과 다르면 time.config(이전 → 이후)를 먼저 남긴다 — time.* 는 서버 밖(설치 관리자 · 설정 파일)에서 바뀐다.
  try {
    std::error_code ec;
    const bool abnormal = fs::exists(cfg.data_dir / kRunMarkerFile, ec);
    const json config = startConfig(cfg, node_id);
    const json prev = lastStartDetail(audit);
    if (prev.is_object() && prev.contains("config") && prev["config"].value("time", json(nullptr)) != config["time"]) {
      auth::AuditEvent tc;
      tc.action = "time.config";
      tc.target = "time";
      tc.detail = {{"before", prev["config"].value("time", json(nullptr))}, {"after", config["time"]}};
      audit.write(tc);
    }
    const json& id = integrity::productIdentity();
    auth::AuditEvent as;
    as.action = "audit.start";
    as.target = node_id;
    as.detail = {{"version", id["version"]},
                 {"build", id["build"]},
                 {"commit", id["commit"]},
                 {"previous", abnormal ? "abnormal" : "normal"},
                 {"config", config}};
    audit.write(as);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "audit.start_record_failed"}, {"error", e.what()}});
  }
  serviceStarted(routes);
  doctorStartup(routes);
  selftests.run("startup");
  crypto_recovery.start();
  selftests.start(std::chrono::hours(24));

  std::jthread span_thread([&](std::stop_token stop) {
    std::mutex mu;
    std::condition_variable_any cv;
    std::unique_lock lk(mu);
    while (!stop.stop_requested()) {
      try {
        span_reporter.tick(nvr::nowUs());
        // 하트비트가 끊긴 노드(role unknown)의 열린 행은 마지막 알림 시각으로 닫는다 — 그 노드가 지금도 녹화한다고 보이지 않게
        // (타임라인 elsewhere · 재생 endpoint 고르기, 리뷰 M1 ③). 돌아와 녹화 중이면 그 노드의 다시 알림이 연다.
        if (cluster.isActive())
          for (const auto& n : cluster.nodes())
            if (n.id != node_id && n.role == "unknown") locations::closeOpenRows(*db, n.id);
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"event", "locations.tick_failed"}, {"error", e.what()}});
      }
      cv.wait_for(lk, stop, std::chrono::seconds(1), [] { return false; });  // 멈춤 요청이면 곧바로 깬다
    }
  });
  span_ticker = &span_thread;

  auto next_storage = std::chrono::steady_clock::now(), next_storage_sse = next_storage;
  api::StorageNotifier storage_sse([&volume_space](const std::filesystem::path& vol) -> std::optional<int> {
    const auto e = volume_space.get(vol);
    if (!e || !e->space || e->space->total == 0) return std::nullopt;
    return static_cast<int>(e->space->free * 100 / e->space->total);
  });
  auto next_handover = std::chrono::steady_clock::now();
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
      nvr::log::json({{"event", "server.role"}, {"state", cluster::stateName(cluster.state())}, {"epoch", cluster.epoch()}});
      if (active) {
        rewrapSecrets();
        seedSubnets();
        bootstrap();
        onvif.startupCheck();
      }
    }
    if (role || cameras) {
      // setRecordingAllowed 는 값이 같아도 reconcile 하므로 카메라 변경도 이것으로 맞춘다. 넘겨줄 카메라를 먼저 정해
      // 내려가는 순간 닫았다 다시 열지 않는다.
      const bool allowed = recordingAllowed();
      if (allowed)
        handover.clear();
      else if (was_allowed)
        handover.begin(sessions.recordingDigest());
      if (allowed && !was_allowed && cluster.isActive()) {
        const auto act = cluster.lastActivation();
        if ((act.reason == "failover" || act.reason == "switchover") && !act.from.empty())
          gap_meter.begin(act.reason, act.from, act.epoch, nvr::nowUs());
      }
      was_allowed = allowed;
      sessions.setRecordingKeep(handover.keep());
      sessions.setRecordingAllowed(allowed, recordingReason());
    }
    if (cameras && !role && cluster.isActive()) {
      if (all_cameras)
        onvif.startupCheck();
      else
        for (const auto& id : ids) probeIfNeeded(id);
    }
    if (std::chrono::steady_clock::now() >= next_storage_sse) {
      next_storage_sse = std::chrono::steady_clock::now() + kStorageSseInterval;
      try {
        api::SseScope scope;
        scope.perms_any = {"storage.manage", "system.config"};
        const auto rows = index->volumes();
        std::vector<std::filesystem::path> paths;
        for (const auto& r : rows) paths.push_back(record::fromUtf8(r.path));
        paths.insert(paths.end(), cfg.volumes.begin(), cfg.volumes.end());  // 탈부착 감시 대상(색인에 아직 없을 수 있다)
        volume_space.setVolumes(std::move(paths));
        for (const auto& j : storage_sse.poll(rows)) sse.publish("storage", j, scope);
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"event", "sse.storage_failed"}, {"error", e.what()}});
      }
    }
    if (std::chrono::steady_clock::now() >= next_storage) {
      next_storage = std::chrono::steady_clock::now() + kStorageInterval;
      volume_watch.poll();
      try {
        storage.enforce(nvr::nowUs());
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"event", "storage.enforce_failed"}, {"error", e.what()}});
      }
    }
    if (std::chrono::steady_clock::now() >= next_handover) {  // 녹화 넘겨주기(H5-1) — 1초마다(span 보고는 따로 스레드)
      next_handover = std::chrono::steady_clock::now() + 1s;
      // 양보(H5-4, R7.5 예외): 새 Active 가 세션 한도로 못 연다고 두 번 연속 알린 카메라는 겹치지 않고 곧바로 멈춘다
      const auto blocked = cluster.activeRecordBlocked(kActiveDigestMaxAgeUs);
      for (auto& d : handover.yieldBlocked(blocked ? std::optional(blocked->cameras) : std::nullopt,
                                           blocked ? blocked->heartbeat_us : 0)) {
        auth::AuditEvent ae;
        ae.action = "recording.handover_yield";
        ae.target = d["camera"].get<std::string>();
        ae.reason = "session_limit";
        ae.detail = std::move(d);
        audit.write(ae);
        nvr::log::json({{"level", "warn"}, {"event", "recording.handover_yield"}, {"detail", ae.detail}});
      }
      sessions.setRecordingKeep(handover.tick(cluster.activeRecordingDigest(kActiveDigestMaxAgeUs), nvr::monotonicUs()));
      if (gap_meter.active())
        if (auto d = gap_meter.tick(sessions.recordingDigest(), cluster.peerRecordingSeen(gap_meter.from()), nvr::nowUs())) {
          auth::AuditEvent ae;
          ae.action = "cluster.failover";
          ae.target = node_id;
          ae.reason = (*d)["reason"].get<std::string>();
          ae.detail = std::move(*d);
          audit.write(ae);
          nvr::log::json({{"event", "cluster.failover_gap"}, {"detail", ae.detail}});
          // SSE cluster(R12.4) — 같은 전환 event · epoch 에 잰 최대 공백을 실어 한 번 더(live.view 사용자의 배너)
          json ev = cluster.clusterEvent(ae.reason);
          ev["event"] = ae.reason;
          ev["max_gap_ms"] = ingest::sseMaxGapMs(ae.detail);
          sse.publish("cluster", ev);
        }
    }
    serviceTick();
    // 단계 플래그 로그(info)를 곧바로 파일에서 볼 수 있게 자주 내보낸다.
    nvr::log::get()->flush();
  }

  serviceStopping();
  nvr::log::json({{"event", "server.stop"}, {"node", node_id}});
  try {
    auth::AuditEvent ae;
    ae.action = "audit.stop";
    ae.target = node_id;
    ae.reason = "normal";
    audit.write(ae);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "audit.stop_record_failed"}, {"error", e.what()}});
  }
  shutdown();
  nvr::log::get()->flush();
  return 0;
}

}  // namespace nvr::server::app
