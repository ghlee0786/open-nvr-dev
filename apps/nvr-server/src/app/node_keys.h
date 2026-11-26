#pragma once
// 서버의 키 저장소 조립(PRD R1.5): KWK 공급자 고르기 · KeyStore 열기 · 1판 노드 키 이전 · 미디어 티켓 키 ·
// 카메라 비밀번호 봉투(CK).
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "app/config.h"
#include "common/common/interfaces.h"
#include "db/database.h"
#include "media/ticket.h"
#include "nvrstore/keys.h"
#include "nvrtls/cert_store.h"

namespace nvr::server::app {

// cfg.key_store.provider 의 KWK 공급자. 이 빌드 · 플랫폼에 없는 공급자면 std::runtime_error.
std::unique_ptr<nvr::store::IKwkProvider> makeKwkProvider(const KeyStoreConfig& ks);

// nvr.db · KWK 공급자 · KeyStore 를 함께 연다(서버 · --gen-cert · keys 명령 공용). KeyStore 는 provider 를 참조하므로
// 멤버 순서(provider 다음 keys)를 지켜 거꾸로 닫는다.
struct OpenedKeys {
  std::unique_ptr<db::Database> db;
  std::unique_ptr<nvr::store::IKwkProvider> provider;
  std::unique_ptr<nvr::store::KeyStore> keys;
  std::string node_uuid;  // nvr.db 의 노드 UUID(.nvb 헤더의 node · node.id 를 정하지 않았을 때의 노드 이름)
};
// KEK 교체(rotateKek — REST · 로컬 콘솔) 때 <data>/tls 의 개인 키도 새 KEK 로 옮기도록 KeyStore 에 훅을 건다.
OpenedKeys openKeys(const Config& cfg);

// 노드 이름: node.id 를 정하지 않았으면 노드 UUID(.nvb 헤더의 node 는 언제나 UUID).
std::string nodeIdOf(const Config& cfg, const OpenedKeys& o);

// TLS 개인 키(CertStore)를 서버의 현재 KEK 로 감싼다. AAD 는 "nvr-tls-key/2/<node_id>/<용도>"(server = REST 서버 인증서,
// node = 노드 간 mTLS 노드 인증서) — 노드 id 가 바뀌면 키를 풀 수 없다.
class KekTlsKeyWrap : public nvr::tls::IKeyWrap {
 public:
  KekTlsKeyWrap(nvr::store::KeyStore& ks, const std::string& node_id, const std::string& purpose = "server")
      : ks_(ks), aad_("nvr-tls-key/2/" + node_id + "/" + purpose) {}
  std::vector<uint8_t> wrap(std::span<const uint8_t> plain) override;
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> wrapped) override;

 private:
  nvr::store::KeyStore& ks_;
  std::string aad_;
};

// KeyStore::open 에 줄 노드 UUID. 보통은 nvr.db 의 node_uuid 다. 1판의 옛 어댑터(KeyStore::openOrCreate — keys/kek.bin, S3 에서 지움)는
// keys.db 의 node_id 를 nvr.db 와 따로 만들었고 KEK 의 AAD 에 node_id 가 들어가 바꿀 수 없으므로, 그 데이터 폴더만
// keys.db 의 값을 쓴다. 그 밖에 다르면 node_uuid 를 돌려주어 KeyStore::open 이 거부하게 둔다.
std::string keyStoreNodeUuid(const std::filesystem::path& data_dir, const std::string& node_uuid);

// 1판의 <data_dir>/keys/audit.key(KEK 로 감싼 32B, AAD "nvr-audit-key")를 node_keys.audit 로 옮기고 파일을 지운다.
// 옮긴 값이 활성 버전이 되므로 1판에서 쓴 감사 체인이 그대로 검증된다. 파일이 없으면 아무것도 하지 않는다.
// 옮겼으면 true. 파일을 풀 수 없으면 std::runtime_error(지우지 않는다).
bool migrateAuditKeyFile(nvr::store::KeyStore& keys, const std::filesystem::path& data_dir);

// 1판의 nvr.db 노드 로컬 값(cluster_state "media.ticket_key", KEK 로 감쌈)을 node_keys.ticket(aud)로 옮기고 행을 지운다.
// 행이 없으면 아무것도 하지 않는다. 옮겼으면 true. 풀 수 없으면 std::runtime_error(행을 지우지 않는다).
bool migrateLegacyTicketKey(db::Database& db, nvr::store::KeyStore& keys, const std::string& aud);

// 미디어 티켓 키: 노드 키 node_keys.ticket(aud = 이 키로 티켓을 검증하는 노드 id, PRD R1.5 · R19.6)의 활성 버전.
// 없으면 KeyStore 가 만든다.
class NodeTicketKeys : public media::ITicketKeys {
 public:
  NodeTicketKeys(nvr::store::KeyStore& keys, std::string aud) : keys_(keys), aud_(std::move(aud)) {}
  std::vector<uint8_t> current() override;

 private:
  nvr::store::KeyStore& keys_;
  const std::string aud_;
  std::mutex mu_;  // REST 스레드와 Media 스레드가 함께 부른다
  std::vector<uint8_t> cached_;
};

// 카메라 비밀번호 봉투: 클러스터 공용 설정 키 CK(node_keys.config)로 ARIA-256-GCM, AAD "nvr-cred/2/<camera_id>".
// 부르는 쪽(수집 · ONVIF · 카메라 라우트)은 ISecretBox 의 옛 용도 문자열 "nvr-cred|<camera_id>" 를 그대로 준다 — 여기서
// 새 AAD 로 바꾼다. 봉투 형식: 0x02 ‖ CK 버전(u32 BE) ‖ nonce(12) ‖ 암호문 ‖ tag(16).
class ConfigSecretBox : public ISecretBox {
 public:
  explicit ConfigSecretBox(nvr::store::KeyStore& keys) : keys_(keys) {}
  std::vector<uint8_t> seal(std::string_view aad, std::span<const uint8_t> plain) override;
  std::optional<std::vector<uint8_t>> open(std::string_view aad, std::span<const uint8_t> sealed) override;

  // "nvr-cred|<id>" → "nvr-cred/2/<id>"(그 밖은 그대로)
  static std::string credAad(std::string_view aad);

 private:
  nvr::store::KeyStore& keys_;
};

// 1판에서 KEK 로 직접 감싼(AAD "nvr-cred|<id>") 카메라 비밀번호를 CK 봉투로 다시 감싼다. 이미 CK 봉투인 값은 그대로 둔다.
// cameras 는 복제 테이블이므로 Active 노드만 부른다. 다시 감싼 카메라 수.
int rewrapCameraSecrets(db::Database& db, nvr::store::KeyStore& keys, ConfigSecretBox& box);

}  // namespace nvr::server::app
