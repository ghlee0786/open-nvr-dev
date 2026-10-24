// 시험용 PKI(nvrtls_testing 대상에만 들어간다).
#include "nvrtls/test_pki.h"

#include "ossl.h"

namespace nvr::tls::testing {

using namespace detail;

namespace {

// 부하가 큰 시험 PC 의 시계 차이에도 바로 쓸 수 있게 하루 전부터 유효하게 만든다.
constexpr long kBackdate = 86400;
constexpr int kDays = 30;

void writeKey(const std::filesystem::path& path, EVP_PKEY* key) {
  const auto pem = keyToPem(key);
  writeFileAtomic(path, std::string_view(reinterpret_cast<const char*>(pem.data()), pem.size()));
}

PemPair issue(const std::filesystem::path& dir, const std::string& name, const std::vector<std::string>& san,
              CertKind kind, X509* ca, EVP_PKEY* ca_key) {
  const auto key = generateP256();
  const auto cert = makeCert(key.get(), name, san, ca, ca_key, kDays, kind, kBackdate);
  PemPair pair{dir / (name + ".crt"), dir / (name + ".key")};
  writeFileAtomic(pair.cert, certToPem(cert.get()) + certToPem(ca));
  writeKey(pair.key, key.get());
  return pair;
}

}  // namespace

Pki makePki(const std::filesystem::path& dir, const std::vector<std::string>& node_ids) {
  std::filesystem::create_directories(dir);
  const auto ca_key = generateP256();
  const auto ca = makeCert(ca_key.get(), "NVR Test CA", {}, nullptr, ca_key.get(), kDays, CertKind::Ca, kBackdate);
  Pki pki;
  pki.ca_cert = dir / "ca.crt";
  pki.ca_key = dir / "ca.key";
  writeFileAtomic(pki.ca_cert, certToPem(ca.get()));
  writeKey(pki.ca_key, ca_key.get());
  pki.server = issue(dir, "server", {"DNS:localhost", "IP:127.0.0.1"}, CertKind::Leaf, ca.get(), ca_key.get());
  for (const auto& id : node_ids) {
    pki.nodes[id] = issue(dir, "node-" + id, {"URI:urn:nvr:node:" + id, "DNS:localhost", "IP:127.0.0.1"},
                          CertKind::NodeLeaf, ca.get(), ca_key.get());
  }
  return pki;
}

TlsConfig loadConfig(const PemPair& pair, const std::filesystem::path& ca) {
  TlsConfig cfg;
  cfg.cert_pem = readFile(pair.cert);
  const std::string key = readFile(pair.key);
  cfg.key_pem = kcrypto::SecretBytes(reinterpret_cast<const uint8_t*>(key.data()), key.size());
  if (!ca.empty()) cfg.ca_pem = readFile(ca);
  return cfg;
}

}  // namespace nvr::tls::testing
