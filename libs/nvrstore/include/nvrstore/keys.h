#pragma once
// 키 계층 · 키 저장소(PRD R1.5 · R2.6 · R17.2).
//   KWK 공급자(IKwkProvider) ─▶ KEK(<data>/keys/kek-<id>.bin + keys.db kek) ─┬▶ DEK(keys.db dek, 카메라 × UTC 날짜 · 클립)
//                                                                           └▶ 노드 키(keys.db node_keys: audit · ticket · config · config_mac)
// keys.db 는 노드 로컬이고 WAL · synchronous=FULL · secure_delete=ON · foreign_keys=ON 으로 연다. KEK 는 kcrypto 컨텍스트
// 안에만 두고, 평문 DEK 는 KeyRing 의 잠금 메모리(LRU)에만 둔다.
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <kcrypto/aead_context.hpp>
#include <kcrypto/secret_bytes.hpp>

#include "nvrstore/recindex.h"

namespace nvr::store {

// ---------------------------------------------------------------- KWK 공급자

struct KwkScope {
  std::filesystem::path keys_dir;  // <data>/keys
  std::string node_id;
};

class IKwkProvider {
 public:
  virtual ~IKwkProvider() = default;
  // keys.db kek.kwk_provider 값: "dpapi-machine" · "systemd-creds" · "test-passphrase"
  virtual std::string name() const = 0;
  // 새 KWK(32B)를 만들어 공급자에 넣는다. kdf 에는 kek-<id>.bin 의 "kdf" 로 남길 JSON 을 쓴다(없으면 빈 문자열 → null).
  virtual kcrypto::SecretBytes create(const KwkScope& scope, std::string& kdf) = 0;
  // 넣어 둔 KWK. 없거나 풀 수 없으면 std::runtime_error.
  virtual kcrypto::SecretBytes load(const KwkScope& scope, const std::string& kdf) = 0;
  // 넣어 둔 KWK 를 지운다(rotateKwk 로 다른 공급자로 옮긴 뒤).
  virtual void destroy(const KwkScope& scope) = 0;
};

#ifdef _WIN32
// DPAPI 머신 범위 블롭 <keys_dir>/kwk.dpapi(보조 엔트로피 "nvr-kwk/2/<node_id>", ACL 은 SYSTEM 과 현재 계정만).
std::unique_ptr<IKwkProvider> makeDpapiKwkProvider();
#else
// systemd-creds 자격 nvr-kwk-<node_id>(/etc/credstore.encrypted/nvr-kwk-<node_id>, 노드마다 따로). 이름은 kdf
// {"cred":"<이름>"} 로 남고, kdf 에 cred 가 없으면(옛 설치) nvr-kwk 다. 읽기는 $CREDENTIALS_DIRECTORY/<이름> 이 먼저다.
std::unique_ptr<IKwkProvider> makeSystemdKwkProvider();
#endif
#ifdef NVR_INSECURE_DEV
// 시험 모드 전용: KWK = PBKDF2-HMAC-SHA256(passphrase, salt 16B, 600,000회). salt · 반복 수는 kek-<id>.bin 의 kdf 에 둔다.
std::unique_ptr<IKwkProvider> makeTestKwkProvider(std::string passphrase);
#endif

namespace detail {
// 패스프레이즈 KWK 공급자(이름 "test-passphrase"). 옛 openOrCreate 어댑터와 makeTestKwkProvider 가 같이 쓴다 —
// 어댑터를 지울 때(c38) kwk_test.cpp 로 옮긴다.
std::unique_ptr<IKwkProvider> makePassphraseKwkProvider(std::string passphrase, uint32_t iterations);
}  // namespace detail

// ---------------------------------------------------------------- KeyStore

enum class DekScope { Rec, Clip };
enum class ShredReason { Retention, VolumeFull, Manual, CameraDeleted };
enum class NodeKeyKind { Audit, Ticket, Config, ConfigMac };

struct NodeKey {
  NodeKeyKind kind = NodeKeyKind::Audit;
  std::string aud;  // ticket: 이 키로 티켓을 검증하는 노드 id. 그 밖은 ""
  int version = 0;
  std::string state;  // active · verify_only
  int64_t created_us = 0;
  kcrypto::SecretBytes key;  // 32B
};

// KEK 교체 상태(PUT /keys/kek 응답 R12.5). state: idle · rewrapping · escrow_required · done
struct KekRotation {
  std::string state = "idle";
  std::string kek_id;      // 활성(새) KEK
  std::string old_kek_id;  // retiring KEK(없으면 "")
  int64_t done_rows = 0, total_rows = 0;
};

struct KeyBackup {
  std::filesystem::path path;  // <dir>/keys-<node>-<yyyymmddThhmmss>.nkb
  int64_t created_us = 0, expires_us = 0;
};

// 키 상태(GET /keys 응답 R12.5) — 키 값은 담지 않는다.
struct KeyStoreStatus {
  struct Kek {
    std::string id, state;  // state: active · retiring · retired
    int64_t created_us = 0;
    std::optional<int64_t> escrowed_us;
  };
  std::string kwk_provider;
  std::vector<Kek> keks;  // created_us 차례
  int64_t dek_active = 0, dek_shredded = 0;
};

class KeyRing;

class KeyStore {
 public:
  // <data_dir>/keys 의 keys.db 를 연다(없으면 첫 KEK 를 만든다): KWK → kek-<id>.bin(또는 keys.db 행) → KCV 대조 →
  // KEK 컨텍스트 → KWK 제로화. KCV 가 다르거나 KEK 를 풀 수 없거나 node_uuid 가 keys.db 와 다르면 std::runtime_error.
  // 운영 빌드(NVR_INSECURE_DEV 없음)는 "test-passphrase" 공급자를 거부한다. provider 는 KeyStore 보다 오래 살아야 한다.
  static std::unique_ptr<KeyStore> open(const std::filesystem::path& data_dir, IKwkProvider& provider,
                                        const std::string& node_uuid);
  // 빈 <data_dir>/keys 에 에스크로(복구 패스프레이즈) + 키 백업(.nkb)으로 keys.db 를 만들고 KEK 를 provider 의 새 KWK 로
  // 다시 감싼 뒤 연다(R1.5 복원).
  static std::unique_ptr<KeyStore> restore(const std::filesystem::path& data_dir, IKwkProvider& provider,
                                           const std::filesystem::path& escrow_file, std::string_view recovery_passphrase,
                                           const std::filesystem::path& backup_file);

  // 옛 API(c38 까지): kek_bin 의 폴더를 keys 폴더로 쓰고 패스프레이즈 KWK 로 연다. kek_bin 에는 kek-<id>.bin 과 같은
  // 내용을 두고, keys.db 없이 kek_bin 만 있으면 그 KEK 를 들여온다(1판처럼 kek.bin 을 복사해 KEK 를 나눠 쓰는 경우).
  [[deprecated("KeyStore::open(data_dir, IKwkProvider&, node_uuid) 를 쓴다")]]
  static std::unique_ptr<KeyStore> openOrCreate(const std::filesystem::path& kek_bin, std::string_view passphrase,
                                                uint32_t iterations = 600000);

  ~KeyStore();
  KeyStore(const KeyStore&) = delete;
  KeyStore& operator=(const KeyStore&) = delete;

  const std::string& nodeId() const;
  // 활성 KEK id(kek-<node 8hex>-<n>)
  std::string kekId() const;
  const std::filesystem::path& keysDir() const;

  // 활성 KEK 로 ARIA-256-GCM: nonce(12) ‖ ct ‖ tag(16). aad 는 부른 쪽이 R1.5 형식("nvr-…/2/…")으로 만든다.
  std::vector<uint8_t> wrap(std::string_view aad, std::span<const uint8_t> plain);
  // 살아 있는 KEK(active · retiring)로 차례로 풀어 본다. 풀 수 없으면 nullopt.
  std::optional<std::vector<uint8_t>> unwrap(std::string_view aad, std::span<const uint8_t> sealed);

  // node_keys(R1.5). ticket 은 aud(검증 노드 id)가 있어야 하고, 그 밖은 aud 가 "" 여야 한다.
  // 활성 버전. 없으면 DRBG 로 버전 1 을 만들어 FULL 커밋한 뒤 돌려준다.
  NodeKey nodeKey(NodeKeyKind kind, const std::string& aud = {});
  // 그 버전(active · verify_only). 없거나 retired 면 nullopt.
  std::optional<NodeKey> nodeKey(NodeKeyKind kind, const std::string& aud, int version);
  // 새 버전을 active 로 만들고 이전 active 는 verify_only 로 둔다. value 가 있으면 그 값(다른 노드에서 받은 CK · ticket 키).
  NodeKey addNodeKeyVersion(NodeKeyKind kind, const std::string& aud = {}, std::span<const uint8_t> value = {});
  // retired 로 두고 감싼 값을 지운다.
  void retireNodeKey(NodeKeyKind kind, const std::string& aud, int version);

  // KEK 교체(R1.5 1~6단계). retiring KEK 가 있으면(중단된 교체) 새 KEK 를 만들지 않고 3단계부터 잇는다.
  // batch_rows 행마다 FULL 커밋하고 progress 를 부른다. 새 KEK 의 에스크로가 없으면 escrow_required 에서 멈춘다 —
  // exportEscrow 뒤 다시 부르면 마무리한다(옛 KEK retired · kek-<옛 id>.bin 지움 · 옛 컨텍스트 해제).
  // progress 는 키 잠금 밖에서 부른다(콜백이 다른 잠금을 기다려도 다른 스레드의 wrap · nodeKey 가 막히지 않는다).
  KekRotation rotateKek(const std::function<void(const KekRotation&)>& progress = {}, size_t batch_rows = 500);
  // keys.db 밖에서 wrap() 으로 감싼 비밀(TLS 개인 키 등)을 활성 KEK 로 다시 감싸는 훅(R1.5 교체 3단계). rotateKek 가
  // dek · node_keys 를 옮긴 뒤 · 옛 KEK 를 retired 로 두기 전에 매번 부른다(키 잠금 밖 — 훅 안에서 wrap · unwrap 을 쓴다).
  // 다시 불러도 같은 결과여야 한다(중단된 교체를 이을 때 처음부터 다시 한다). 던지면 교체는 retiring 에서 멈추고 그
  // 예외를 그대로 던진다 — 옛 KEK 는 그 비밀들이 모두 옮겨진 뒤에만 retired 로 간다.
  void setExternalRewrap(std::function<void(KeyStore&)> rewrap);
  KekRotation kekRotation();
  // 새 KWK 를 next 에 만들고 모든 kek-*.bin · kek 행을 다시 감싼다. 공급자 이름이 바뀌면 옛 공급자의 KWK 를 지운다.
  // next 는 이후 이 KeyStore 의 공급자가 되므로 KeyStore 보다 오래 살아야 한다.
  void rotateKwk(IKwkProvider& next);
  // 활성 KEK 를 복구 패스프레이즈(20자 이상)로 감싼 kek-<id>.escrow 를 쓴다(out 이 폴더면 그 안에). 쓴 경로를 돌려준다.
  std::filesystem::path exportEscrow(const std::filesystem::path& out, std::string_view recovery_passphrase,
                                     uint32_t iterations = 600000);
  // SQLite 온라인 백업 API 로 keys.db 를 <dir>/keys-<node>-<yyyymmddThhmmss>.nkb 로 복사한다. dir 이 비면 <keys>/backup.
  // retention_days(B)는 0~35 로 자른다.
  KeyBackup backup(int retention_days, const std::filesystem::path& dir = {});
  // 이름의 시각 + B 가 now_us 이전인 .nkb 를 지운다. 지운 개수.
  size_t pruneBackups(int retention_days, int64_t now_us, const std::filesystem::path& dir = {});
  // 폴더의 .nkb 목록(이름의 시각 차례, expires_us = 시각 + B). dir 이 비면 <keys>/backup.
  std::vector<KeyBackup> backups(int retention_days, const std::filesystem::path& dir = {});
  KeyStoreStatus status();

 private:
  friend class KeyRing;
  struct Impl;
  explicit KeyStore(std::unique_ptr<Impl> impl);
  // node_uuid 가 비면 keys.db 의 값(없으면 새로 만든다). import_kek 는 옛 어댑터의 kek.bin(keys.db 가 없을 때 들여온다).
  static std::unique_ptr<KeyStore> openKeysDir(const std::filesystem::path& keys_dir, IKwkProvider& provider,
                                               const std::string& node_uuid, bool allow_test_passphrase,
                                               const std::filesystem::path& import_kek = {});

  std::unique_ptr<Impl> impl_;
};

// ---------------------------------------------------------------- KeyRing

struct KeyRingOptions {
  size_t capacity = 256;                                     // 평문 DEK 캐시(LRU)
  std::chrono::milliseconds idle = std::chrono::minutes(15);  // 이만큼 안 쓰면 캐시에서 빼고 제로화
};

class KeyRing {
 public:
  struct DataKey {
    int64_t key_id = 0;  // keys.db dek.id = .nvb key_id
    uint16_t suite = 0;  // 1=ARIA256-GCM, 2=LEA256-GCM
    DekScope scope = DekScope::Rec;
    std::string camera_id, day, ref;
    kcrypto::SecretBytes dek;  // 평문 DEK 사본(32B, 잠금 메모리) — 다 쓰면 버린다(소멸 때 제로화)
    // 옛 KeyRing(RecIndex&, KeyStore&) 만 채운다(옛 BlockWriter · BlockReader 용, c38 이 지운다). 컨텍스트는 그 KeyRing 이
    // 파기 · clear 때까지 들고 있어 원시 포인터로 써도 된다.
    std::shared_ptr<kcrypto::AeadContext> aead;
  };

  explicit KeyRing(KeyStore& store, KeyRingOptions opts = {});
  [[deprecated("KeyRing(KeyStore&) 를 쓴다 — 키는 keys.db 에 있다")]]
  KeyRing(RecIndex& index, KeyStore& store);
  ~KeyRing();
  KeyRing(const KeyRing&) = delete;
  KeyRing& operator=(const KeyRing&) = delete;

  // 그 (scope, camera, day, ref) 의 DEK. 없으면 DRBG 로 만들어 keys.db 에 FULL 커밋한 뒤에만 돌려준다. 이미 있으면 그 suite
  // 그대로(설정의 cipher_suite 변경은 다음 날 DEK 부터). day 는 UTC yyyymmdd, ref 는 clip 의 event_id(rec 는 "").
  DataKey getOrCreate(DekScope scope, const std::string& camera_id, const std::string& day, uint16_t suite,
                      const std::string& ref = {});
  // 행이 없거나(파기됨) 풀 수 없으면 nullopt.
  std::optional<DataKey> byId(int64_t key_id);
  // R2.6 절차: BEGIN IMMEDIATE → dek_shredded → dek 삭제 → COMMIT → wal_checkpoint(TRUNCATE) → 캐시 제로화.
  // 지운 key_id(감사 crypto.shred 용). 행이 없으면 nullopt.
  std::optional<int64_t> shred(DekScope scope, const std::string& camera_id, const std::string& day,
                               const std::string& ref, ShredReason reason);
  // 캐시를 모두 제로화한다(모듈 ERROR · 종료).
  void clear();
  // 유휴 시간이 지난 캐시를 제로화한다(호출마다 함께 하고, 주기 작업이 불러도 된다).
  void expireIdle();
  size_t cachedCount();

  [[deprecated("getOrCreate(DekScope::Rec, camera, day, suite) 를 쓴다")]]
  DataKey getOrCreate(const std::string& camera_id, const std::string& day, uint16_t suite);
  [[deprecated("shred(DekScope::Rec, camera, day, \"\", reason) 를 쓴다")]]
  void shred(const std::string& camera_id, const std::string& day);

 private:
  friend struct KeyRingTestPeer;
  using Name = std::tuple<DekScope, std::string, std::string, std::string>;
  struct Entry {
    int64_t key_id = 0;
    uint16_t suite = 0;
    Name name;
    size_t slot = 0;  // slab_ 안의 32B 칸
    std::chrono::steady_clock::time_point used;
    std::list<int64_t>::iterator lru;
  };

  DataKey copyOut(Entry& e);
  Entry& cache(int64_t key_id, uint16_t suite, Name name, std::span<const uint8_t> dek);
  void evict(int64_t key_id);
  void expireIdleLocked();
  // 옛 생성자만: recindex keys 표에 키 자료 없는 메타 행을 비춘다(keys_legacy.cpp, c08 이 표를 지울 때까지).
  void mirrorLegacy(const DataKey& k);
  void unmirrorLegacy(int64_t key_id);

  KeyStore& store_;
  KeyRingOptions opts_;
  RecIndex* legacy_index_ = nullptr;
  std::mutex mu_;
  kcrypto::SecretBytes slab_;  // capacity × 32B 를 한 덩어리로 잠근다(키마다 페이지를 잠그면 작업 집합 한도를 넘는다)
  std::vector<size_t> free_slots_;
  std::list<int64_t> lru_;  // 앞이 최근
  std::map<int64_t, Entry> by_id_;
  std::map<Name, int64_t> by_name_;
  std::map<int64_t, std::shared_ptr<kcrypto::AeadContext>> legacy_aead_;
};

// <volume>/rec/<camera_id>/<yyyymmdd>/<file_id:016x>.nvb
std::filesystem::path recFilePath(const std::filesystem::path& volume, const std::string& camera_id,
                                  const std::string& day, uint64_t file_id);

}  // namespace nvr::store
