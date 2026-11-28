// CertStore — 인증서 · 감싼 개인 키 저장(PRD R17.4 · R12.5).
#include "nvrtls/cert_store.h"

#include <chrono>

#include <algorithm>
#include <ctime>
#include <mutex>
#include <stdexcept>

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/pkcs12.h>
#include <openssl/x509v3.h>

#include "ossl.h"

namespace nvr::tls {

using namespace detail;

namespace {

// 인증서 블록 뒤에 붙이는 감싼 키 블록의 PEM 이름. OpenSSL 의 인증서 읽기는 이 블록을 건너뛴다.
constexpr const char* kWrappedKeyPem = "NVR WRAPPED KEY";

struct Slot {
  std::vector<X509Ptr> chain;
  std::vector<uint8_t> wrapped_key;
};

std::optional<Slot> readSlot(const std::filesystem::path& path) {
  if (!std::filesystem::exists(path)) return std::nullopt;
  const std::string text = readFile(path);
  Slot slot;
  slot.chain = readCerts(text);
  BioPtr bio(BIO_new_mem_buf(text.data(), static_cast<int>(text.size())));
  char* name = nullptr;
  char* header = nullptr;
  unsigned char* data = nullptr;
  long len = 0;
  while (PEM_read_bio(bio.get(), &name, &header, &data, &len) == 1) {
    if (std::string_view(name) == kWrappedKeyPem) slot.wrapped_key.assign(data, data + len);
    OPENSSL_free(name);
    OPENSSL_free(header);
    OPENSSL_free(data);
  }
  ERR_clear_error();
  return slot;
}

void writeSlot(const std::filesystem::path& path, const std::vector<X509Ptr>& chain,
               std::span<const uint8_t> wrapped_key) {
  std::string text;
  for (const auto& c : chain) text += certToPem(c.get());
  if (!wrapped_key.empty()) {
    BioPtr bio(BIO_new(BIO_s_mem()));
    if (!bio || PEM_write_bio(bio.get(), kWrappedKeyPem, "", wrapped_key.data(), static_cast<long>(wrapped_key.size())) <= 0)
      fail("감싼 키 쓰기 실패");
    char* data = nullptr;
    const long n = BIO_get_mem_data(bio.get(), &data);
    text.append(data, static_cast<size_t>(n));
  }
  writeFileAtomic(path, text);
}

CertInfo infoOf(X509* cert) {
  auto nameText = [](const X509_NAME* name) {
    BioPtr bio(BIO_new(BIO_s_mem()));
    X509_NAME_print_ex(bio.get(), name, 0, XN_FLAG_RFC2253);
    char* data = nullptr;
    const long n = BIO_get_mem_data(bio.get(), &data);
    return std::string(data, static_cast<size_t>(n));
  };
  CertInfo info;
  info.subject = nameText(X509_get_subject_name(cert));
  info.issuer = nameText(X509_get_issuer_name(cert));
  info.san = sanOf(cert);
  info.not_before_us = timeUs(X509_get0_notBefore(cert));
  info.not_after_us = timeUs(X509_get0_notAfter(cert));
  info.sha256 = certSha256(cert);
  info.self_signed = X509_self_signed(cert, 0) == 1;
  return info;
}

std::string chainPem(const std::vector<X509Ptr>& chain) {
  std::string out;
  for (const auto& c : chain) out += certToPem(c.get());
  return out;
}

// PRD R12.5: 키 쌍 일치 · 유효기간 · 서명 SHA-256 이상 · 키 종류(R17.4: P-256 또는 RSA 3072 이상).
void validate(X509* cert, EVP_PKEY* key) {
  if (X509_check_private_key(cert, key) != 1) fail("인증서와 개인 키가 짝이 아니다");
  if (X509_cmp_current_time(X509_get0_notAfter(cert)) <= 0) throw std::runtime_error("nvrtls: 만료된 인증서");
  // 시계가 조금 늦은 노드에서도 막 발급한 인증서를 받도록 5분 여유를 둔다.
  time_t soon = time(nullptr) + 300;
  if (X509_cmp_time(X509_get0_notBefore(cert), &soon) > 0) throw std::runtime_error("nvrtls: 아직 유효하지 않은 인증서");
  int secbits = 0;
  if (X509_get_signature_info(cert, nullptr, nullptr, &secbits, nullptr) != 1 || secbits < 128)
    throw std::runtime_error("nvrtls: 인증서 서명이 SHA-256 보다 약하다");
  char group[64] = {};
  const bool p256 = EVP_PKEY_is_a(key, "EC") &&
                    EVP_PKEY_get_utf8_string_param(key, "group", group, sizeof group, nullptr) == 1 &&
                    (std::string_view(group) == "prime256v1" || std::string_view(group) == "P-256");
  const bool rsa3072 = EVP_PKEY_is_a(key, "RSA") && EVP_PKEY_get_bits(key) >= 3072;
  if (!p256 && !rsa3072) throw std::runtime_error("nvrtls: 키는 ECDSA P-256 또는 RSA 3072 이상이어야 한다");
}

}  // namespace

CertStore::CertStore(std::filesystem::path dir, IKeyWrap& wrap) : dir_(std::move(dir)), wrap_(wrap) {
  std::filesystem::create_directories(dir_);
}

namespace {

// 저장소 파일을 고치는 함수를 줄 세운다 — KEK 교체의 rewrapKeys 는 다른 CertStore 객체로 같은 폴더를 고친다(감싸기와 쓰기
// 사이에 끼면 옛 KEK 로 감싼 키가 남거나 방금 올린 인증서를 옛 내용으로 덮는다).
std::mutex& writeMutex() {
  static std::mutex m;
  return m;
}

}  // namespace

int CertStore::rewrapKeys() {
  std::lock_guard lk(writeMutex());
  int n = 0;
  for (const char* name : {"pending.pem", "staged.pem", "active.pem", "ca.pem"}) {
    const auto path = dir_ / name;
    const auto slot = readSlot(path);
    if (!slot || slot->wrapped_key.empty()) continue;
    const auto pem = wrap_.unwrap(slot->wrapped_key);
    // 이 뒤에 옛 KEK 를 지운다 — writeFileAtomic 이 새 내용을 디스크에 내린 뒤 이름을 바꾼다.
    writeSlot(path, slot->chain, wrap_.wrap(pem.span()));
    ++n;
  }
  return n;
}

void CertStore::discardUnactivated() {
  std::lock_guard lk(writeMutex());
  std::error_code ec;
  for (const char* name : {"pending.pem", "staged.pem"}) std::filesystem::remove(dir_ / name, ec);
}

std::vector<std::filesystem::path> CertStore::quarantineUnreadable() {
  std::lock_guard lk(writeMutex());
  std::vector<std::filesystem::path> moved;
  for (const char* name : {"pending.pem", "staged.pem"}) {
    const auto path = dir_ / name;
    const auto slot = readSlot(path);
    if (!slot || slot->wrapped_key.empty()) continue;
    try {
      wrap_.unwrap(slot->wrapped_key);
      continue;
    } catch (const std::exception&) {
    }
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    auto to = path;
    to += ".unreadable-" + std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
    std::filesystem::rename(path, to);
    moved.push_back(to);
  }
  return moved;
}

void CertStore::generateKey() {
  std::lock_guard lk(writeMutex());
  const auto pem = keyToPem(generateP256().get());
  writeSlot(dir_ / "pending.pem", {}, wrap_.wrap(pem.span()));
}

namespace {

PkeyPtr slotKey(IKeyWrap& wrap, const std::optional<Slot>& slot, const char* what) {
  if (!slot || slot->wrapped_key.empty()) throw std::runtime_error(std::string("nvrtls: ") + what + " 키가 없다");
  const auto pem = wrap.unwrap(slot->wrapped_key);
  return readKey(pem.span());
}

}  // namespace

std::string CertStore::makeCsr(const CertRequest& req) {
  const auto key = slotKey(wrap_, readSlot(dir_ / "pending.pem"), "대기");
  std::unique_ptr<X509_REQ, decltype(&X509_REQ_free)> csr(X509_REQ_new(), &X509_REQ_free);
  if (!csr || X509_REQ_set_version(csr.get(), X509_REQ_VERSION_1) != 1) fail("CSR 생성 실패");
  X509_NAME* name = X509_REQ_get_subject_name(csr.get());
  if (X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8,
                                 reinterpret_cast<const unsigned char*>(req.common_name.c_str()), -1, -1, 0) != 1)
    fail("CSR 주체 설정 실패");
  if (!req.san.empty()) {
    STACK_OF(X509_EXTENSION)* exts = sk_X509_EXTENSION_new_null();
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, sanConfig(req.san).c_str());
    if (!exts || !ext) fail("CSR SAN 생성 실패");
    sk_X509_EXTENSION_push(exts, ext);
    const int ok = X509_REQ_add_extensions(csr.get(), exts);
    sk_X509_EXTENSION_pop_free(exts, X509_EXTENSION_free);
    if (ok != 1) fail("CSR SAN 추가 실패");
  }
  if (X509_REQ_set_pubkey(csr.get(), key.get()) != 1 || X509_REQ_sign(csr.get(), key.get(), EVP_sha256()) <= 0)
    fail("CSR 서명 실패");
  BioPtr bio(BIO_new(BIO_s_mem()));
  if (!bio || PEM_write_bio_X509_REQ(bio.get(), csr.get()) != 1) fail("CSR PEM 쓰기 실패");
  char* data = nullptr;
  const long n = BIO_get_mem_data(bio.get(), &data);
  return std::string(data, static_cast<size_t>(n));
}

CertBundle CertStore::selfSign(const CertRequest& req, int days) {
  if (days < 1 || days > 825) throw std::runtime_error("nvrtls: 자체 서명 유효 기간은 1~825일");
  const auto key = generateP256();
  const auto cert = makeCert(key.get(), req.common_name, req.san, nullptr, key.get(), days, CertKind::Leaf);
  return CertBundle{certToPem(cert.get()), keyToPem(key.get())};
}

CertBundle CertStore::importPem(std::string_view chain_pem, std::span<const uint8_t> key_pem) {
  const auto chain = readCerts(chain_pem);
  if (chain.empty()) throw std::runtime_error("nvrtls: PEM 에 인증서가 없다");
  const auto key = key_pem.empty() ? slotKey(wrap_, readSlot(dir_ / "pending.pem"), "대기") : readKey(key_pem);
  if (X509_check_private_key(chain[0].get(), key.get()) != 1) fail("인증서와 개인 키가 짝이 아니다");
  return CertBundle{chainPem(chain), keyToPem(key.get())};
}

CertBundle CertStore::importPkcs12(std::span<const uint8_t> pkcs12, std::string_view password) {
  const unsigned char* p = pkcs12.data();
  std::unique_ptr<PKCS12, decltype(&PKCS12_free)> p12(d2i_PKCS12(nullptr, &p, static_cast<long>(pkcs12.size())),
                                                      &PKCS12_free);
  if (!p12) fail("PKCS#12 를 읽지 못했다");
  EVP_PKEY* key = nullptr;
  X509* cert = nullptr;
  STACK_OF(X509)* cas = nullptr;
  const std::string pw(password);
  if (PKCS12_parse(p12.get(), pw.c_str(), &key, &cert, &cas) != 1) fail("PKCS#12 를 풀지 못했다(비밀번호?)");
  PkeyPtr key_owner(key);
  std::vector<X509Ptr> chain;
  if (cert) chain.emplace_back(cert);
  for (int i = 0; i < sk_X509_num(cas); ++i) chain.emplace_back(sk_X509_value(cas, i));
  sk_X509_free(cas);  // 원소 소유권은 chain 으로 옮겼다
  if (chain.empty() || !key) throw std::runtime_error("nvrtls: PKCS#12 에 인증서 · 개인 키가 없다");
  if (X509_check_private_key(chain[0].get(), key) != 1) fail("인증서와 개인 키가 짝이 아니다");
  return CertBundle{chainPem(chain), keyToPem(key)};
}

CertInfo CertStore::stage(const CertBundle& bundle) {
  std::lock_guard lk(writeMutex());
  const auto chain = readCerts(bundle.chain_pem);
  if (chain.empty()) throw std::runtime_error("nvrtls: 인증서가 없다");
  const auto key = readKey(bundle.key_pem.span());
  validate(chain[0].get(), key.get());
  writeSlot(dir_ / "staged.pem", chain, wrap_.wrap(bundle.key_pem.span()));
  // CSR 로 서명받은 대기 키는 이제 staged 에 있으니 사본을 남기지 않는다.
  // 풀 수 없는 대기 키(옛 KEK)는 이 인증서의 짝이 아니다 — 남겨 두고(quarantineUnreadable 이 옮긴다) 새 인증서는 막지 않는다.
  const auto pending = readSlot(dir_ / "pending.pem");
  bool same = false;
  if (pending && !pending->wrapped_key.empty()) try {
      same = EVP_PKEY_eq(slotKey(wrap_, pending, "대기").get(), key.get()) == 1;
    } catch (const std::exception&) {
    }
  if (same) std::filesystem::remove(dir_ / "pending.pem");
  return infoOf(chain[0].get());
}

CertInfo CertStore::describe(std::string_view chain_pem) {
  const auto chain = readCerts(chain_pem);
  if (chain.empty()) throw std::runtime_error("nvrtls: 인증서가 없다");
  return infoOf(chain[0].get());
}

CertInfo CertStore::activate() {
  std::lock_guard lk(writeMutex());
  const auto staged_info = staged();
  if (!staged_info) throw std::runtime_error("nvrtls: staged 인증서가 없다");
  std::filesystem::rename(dir_ / "staged.pem", dir_ / "active.pem");
  return *staged_info;
}

std::optional<int64_t> CertStore::expiry() const {
  const auto info = active();
  if (!info) return std::nullopt;
  return info->not_after_us;
}

namespace {

std::optional<CertInfo> slotInfo(const std::filesystem::path& path) {
  const auto slot = readSlot(path);
  if (!slot || slot->chain.empty()) return std::nullopt;
  return infoOf(slot->chain[0].get());
}

}  // namespace

std::optional<CertInfo> CertStore::active() const { return slotInfo(dir_ / "active.pem"); }
std::optional<CertInfo> CertStore::staged() const { return slotInfo(dir_ / "staged.pem"); }
std::optional<CertInfo> CertStore::clusterCa() const { return slotInfo(dir_ / "ca.pem"); }

CertInfo CertStore::createClusterCa(std::string_view name, int days) {
  std::lock_guard lk(writeMutex());
  const auto key = generateP256();
  std::vector<X509Ptr> chain;
  chain.push_back(makeCert(key.get(), std::string(name), {}, nullptr, key.get(), days, CertKind::Ca));
  writeSlot(dir_ / "ca.pem", chain, wrap_.wrap(keyToPem(key.get()).span()));
  return infoOf(chain[0].get());
}

std::string CertStore::clusterCaPem() const {
  const auto ca = readSlot(dir_ / "ca.pem");
  return ca ? chainPem(ca->chain) : std::string();
}

void CertStore::trustClusterCa(std::string_view ca_pem) {
  std::lock_guard lk(writeMutex());
  auto chain = readCerts(ca_pem);
  if (chain.size() != 1 || X509_check_ca(chain[0].get()) < 1)
    throw std::runtime_error("nvrtls: CA 인증서 하나를 준다");
  writeSlot(dir_ / "ca.pem", chain, {});
}

std::string CertStore::issueNodeCert(std::string_view csr_pem, std::string_view node_id, int days) {
  // node_id 는 URI SAN 과 CN 에 그대로 들어간다 — 설정 문자열을 깨지 않는 글자만 받는다.
  if (node_id.empty() || node_id.size() > 64 ||
      !std::all_of(node_id.begin(), node_id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
               c == '.';
      }))
    throw std::runtime_error("nvrtls: 잘못된 node_id");
  const auto ca = readSlot(dir_ / "ca.pem");
  if (!ca || ca->chain.empty()) throw std::runtime_error("nvrtls: 클러스터 CA 가 없다");
  const auto ca_key = slotKey(wrap_, ca, "클러스터 CA");

  BioPtr bio(BIO_new_mem_buf(csr_pem.data(), static_cast<int>(csr_pem.size())));
  std::unique_ptr<X509_REQ, decltype(&X509_REQ_free)> csr(PEM_read_bio_X509_REQ(bio.get(), nullptr, nullptr, nullptr),
                                                          &X509_REQ_free);
  if (!csr) fail("CSR 을 읽지 못했다");
  EVP_PKEY* pub = X509_REQ_get0_pubkey(csr.get());
  if (!pub || X509_REQ_verify(csr.get(), pub) != 1) fail("CSR 서명이 맞지 않다");

  const std::string id(node_id);
  // 신원은 CA 가 정한다 — CSR 의 주체 · SAN 은 쓰지 않는다.
  const auto cert = makeCert(pub, id, {"URI:urn:nvr:node:" + id}, ca->chain[0].get(), ca_key.get(), days,
                             CertKind::NodeLeaf);
  return certToPem(cert.get()) + certToPem(ca->chain[0].get());
}

TlsConfig CertStore::loadActive() const {
  const auto slot = readSlot(dir_ / "active.pem");
  if (!slot || slot->chain.empty() || slot->wrapped_key.empty())
    throw std::runtime_error("nvrtls: active 인증서가 없다");
  TlsConfig cfg;
  cfg.cert_pem = chainPem(slot->chain);
  cfg.key_pem = wrap_.unwrap(slot->wrapped_key);
  cfg.ca_pem = clusterCaPem();
  return cfg;
}

}  // namespace nvr::tls
