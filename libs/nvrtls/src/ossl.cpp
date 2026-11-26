#include "ossl.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <openssl/bn.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

namespace nvr::tls::detail {

void fail(const std::string& what) {
  std::string msg = "nvrtls: " + what;
  char buf[256];
  while (unsigned long e = ERR_get_error()) {
    ERR_error_string_n(e, buf, sizeof buf);
    msg += " | ";
    msg += buf;
  }
  throw std::runtime_error(msg);
}

PkeyPtr generateP256() {
  PkeyPtr key(EVP_EC_gen("P-256"));
  if (!key) fail("P-256 키 생성 실패");
  return key;
}

PkeyPtr readKey(std::span<const uint8_t> pem) {
  BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
  if (!bio) fail("BIO 생성 실패");
  PkeyPtr key(PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr));
  if (!key) fail("개인 키 PEM 을 읽지 못했다");
  return key;
}

kcrypto::SecretBytes keyToPem(EVP_PKEY* key) {
  // secmem BIO 는 해제할 때 버퍼를 지운다 — 평문 키가 힙에 남지 않게.
  BioPtr bio(BIO_new(BIO_s_secmem()));
  if (!bio || PEM_write_bio_PrivateKey(bio.get(), key, nullptr, nullptr, 0, nullptr, nullptr) != 1)
    fail("개인 키 PEM 쓰기 실패");
  char* data = nullptr;
  const long n = BIO_get_mem_data(bio.get(), &data);
  return kcrypto::SecretBytes(reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(n));
}

std::vector<X509Ptr> readCerts(std::string_view pem) {
  std::vector<X509Ptr> out;
  BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
  if (!bio) fail("BIO 생성 실패");
  while (X509* c = PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr)) out.emplace_back(c);
  ERR_clear_error();  // 끝에 닿으면 PEM_R_NO_START_LINE 이 남는다
  return out;
}

std::string certToPem(X509* cert) {
  BioPtr bio(BIO_new(BIO_s_mem()));
  if (!bio || PEM_write_bio_X509(bio.get(), cert) != 1) fail("인증서 PEM 쓰기 실패");
  char* data = nullptr;
  const long n = BIO_get_mem_data(bio.get(), &data);
  return std::string(data, static_cast<size_t>(n));
}

std::array<uint8_t, 32> certSha256(X509* cert) {
  std::array<uint8_t, 32> md{};
  unsigned int len = 0;
  if (X509_digest(cert, EVP_sha256(), md.data(), &len) != 1 || len != md.size()) fail("인증서 지문 계산 실패");
  return md;
}

namespace {

GENERAL_NAMES* sanNames(X509* cert) {
  return static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(cert, NID_subject_alt_name, nullptr, nullptr));
}

std::string asn1Text(const ASN1_STRING* s) {
  return std::string(reinterpret_cast<const char*>(ASN1_STRING_get0_data(s)), static_cast<size_t>(ASN1_STRING_length(s)));
}

std::string ipText(const ASN1_OCTET_STRING* ip) {
  const unsigned char* p = ASN1_STRING_get0_data(ip);
  const int n = ASN1_STRING_length(ip);
  char buf[64];
  if (n == 4) {
    std::snprintf(buf, sizeof buf, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
    return buf;
  }
  std::string out;
  for (int i = 0; i + 1 < n; i += 2) {
    std::snprintf(buf, sizeof buf, "%s%x", i ? ":" : "", (p[i] << 8) | p[i + 1]);
    out += buf;
  }
  return out;
}

}  // namespace

std::vector<std::string> sanOf(X509* cert) {
  std::vector<std::string> out;
  GENERAL_NAMES* names = sanNames(cert);
  if (!names) return out;
  for (int i = 0; i < sk_GENERAL_NAME_num(names); ++i) {
    const GENERAL_NAME* g = sk_GENERAL_NAME_value(names, i);
    if (g->type == GEN_DNS) out.push_back("DNS:" + asn1Text(g->d.dNSName));
    else if (g->type == GEN_URI) out.push_back("URI:" + asn1Text(g->d.uniformResourceIdentifier));
    else if (g->type == GEN_IPADD) out.push_back("IP:" + ipText(g->d.iPAddress));
  }
  GENERAL_NAMES_free(names);
  return out;
}

std::optional<std::string> nodeIdOf(X509* cert) {
  static constexpr std::string_view kPrefix = "URI:urn:nvr:node:";
  for (const auto& s : sanOf(cert)) {
    if (s.size() > kPrefix.size() && s.compare(0, kPrefix.size(), kPrefix) == 0) return s.substr(kPrefix.size());
  }
  return std::nullopt;
}

int64_t timeUs(const ASN1_TIME* t) {
  std::unique_ptr<ASN1_TIME, decltype(&ASN1_TIME_free)> epoch(ASN1_TIME_set(nullptr, 0), &ASN1_TIME_free);
  int days = 0, secs = 0;
  if (!epoch || ASN1_TIME_diff(&days, &secs, epoch.get(), t) != 1) fail("인증서 시각을 읽지 못했다");
  return (static_cast<int64_t>(days) * 86400 + secs) * 1000000;
}

std::string sanConfig(const std::vector<std::string>& san) {
  std::string out;
  for (const auto& s : san) {
    if (s.empty() || s.find_first_of(",\r\n") != std::string::npos) throw std::runtime_error("nvrtls: 잘못된 SAN: " + s);
    std::string item;
    if (s.rfind("DNS:", 0) == 0 || s.rfind("IP:", 0) == 0 || s.rfind("URI:", 0) == 0) {
      item = s;
    } else {
      std::unique_ptr<ASN1_OCTET_STRING, decltype(&ASN1_OCTET_STRING_free)> ip(a2i_IPADDRESS(s.c_str()),
                                                                               &ASN1_OCTET_STRING_free);
      ERR_clear_error();
      item = (ip ? "IP:" : s.rfind("urn:", 0) == 0 ? "URI:" : "DNS:") + s;
    }
    if (!out.empty()) out += ',';
    out += item;
  }
  return out;
}

namespace {

void addExt(X509* x, X509V3_CTX* ctx, int nid, const std::string& value) {
  X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, ctx, nid, value.c_str());
  if (!ext) fail("인증서 확장 생성 실패: " + value);
  const int ok = X509_add_ext(x, ext, -1);
  X509_EXTENSION_free(ext);
  if (ok != 1) fail("인증서 확장 추가 실패");
}

}  // namespace

X509Ptr makeCert(EVP_PKEY* subject_key, const std::string& common_name, const std::vector<std::string>& san,
                 X509* issuer, EVP_PKEY* sign_key, int days, CertKind kind, long backdate_s) {
  X509Ptr x(X509_new());
  if (!x || X509_set_version(x.get(), X509_VERSION_3) != 1) fail("인증서 생성 실패");

  // 일련번호: 127비트 양의 난수(RFC 5280 — 20바이트 이하, 양수).
  std::unique_ptr<BIGNUM, decltype(&BN_free)> bn(BN_new(), &BN_free);
  if (!bn || BN_rand(bn.get(), 127, BN_RAND_TOP_ANY, BN_RAND_BOTTOM_ANY) != 1 ||
      !BN_to_ASN1_INTEGER(bn.get(), X509_get_serialNumber(x.get())))
    fail("일련번호 생성 실패");

  if (!X509_gmtime_adj(X509_getm_notBefore(x.get()), -backdate_s) ||
      !X509_time_adj_ex(X509_getm_notAfter(x.get()), days, -backdate_s, nullptr))
    fail("유효 기간 설정 실패");

  X509_NAME* name = X509_get_subject_name(x.get());
  if (X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(common_name.c_str()),
                                 -1, -1, 0) != 1)
    fail("주체 이름 설정 실패");
  if (X509_set_issuer_name(x.get(), issuer ? X509_get_subject_name(issuer) : name) != 1 ||
      X509_set_pubkey(x.get(), subject_key) != 1)
    fail("발급자 · 공개 키 설정 실패");

  X509V3_CTX ctx;
  X509V3_set_ctx(&ctx, issuer ? issuer : x.get(), x.get(), nullptr, nullptr, 0);
  if (kind == CertKind::Ca) {
    addExt(x.get(), &ctx, NID_basic_constraints, "critical,CA:TRUE,pathlen:0");
    addExt(x.get(), &ctx, NID_key_usage, "critical,keyCertSign,cRLSign");
  } else {
    addExt(x.get(), &ctx, NID_basic_constraints, "critical,CA:FALSE");
    addExt(x.get(), &ctx, NID_key_usage, "critical,digitalSignature");
    addExt(x.get(), &ctx, NID_ext_key_usage, kind == CertKind::NodeLeaf ? "serverAuth,clientAuth" : "serverAuth");
  }
  addExt(x.get(), &ctx, NID_subject_key_identifier, "hash");
  addExt(x.get(), &ctx, NID_authority_key_identifier, "keyid:always");
  if (!san.empty()) addExt(x.get(), &ctx, NID_subject_alt_name, sanConfig(san));

  if (X509_sign(x.get(), sign_key, EVP_sha256()) <= 0) fail("인증서 서명 실패");
  return x;
}

std::string readFile(const std::filesystem::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error("nvrtls: 파일을 열지 못했다: " + path.string());
  return std::string(std::istreambuf_iterator<char>(f), {});
}

namespace {

// 파일(Linux 는 폴더도)을 디스크에 내린다.
void syncToDisk(const std::filesystem::path& p) {
#ifdef _WIN32
  HANDLE h = ::CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  const bool ok = h != INVALID_HANDLE_VALUE && ::FlushFileBuffers(h);
  if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
#else
  const int fd = ::open(p.c_str(), O_RDONLY);
  const bool ok = fd >= 0 && ::fsync(fd) == 0;
  if (fd >= 0) ::close(fd);
#endif
  if (!ok) throw std::runtime_error("nvrtls: 디스크에 쓰지 못했다: " + p.string());
}

}  // namespace

void writeFileAtomic(const std::filesystem::path& path, std::string_view data,
                     const std::function<void(WriteStep)>& step) {
  auto tmp = path;
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("nvrtls: 파일을 만들지 못했다: " + tmp.string());
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    f.flush();
    if (!f) throw std::runtime_error("nvrtls: 파일 쓰기 실패: " + tmp.string());
  }
  syncToDisk(tmp);
  if (step) step(WriteStep::TempDurable);
#ifdef _WIN32
  if (!::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    throw std::runtime_error("nvrtls: 파일 이름을 바꾸지 못했다: " + path.string());
#else
  std::filesystem::rename(tmp, path);
  syncToDisk(path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path());
#endif
  if (step) step(WriteStep::Renamed);
}

}  // namespace nvr::tls::detail
