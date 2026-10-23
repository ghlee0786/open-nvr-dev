// kcrypto_cavp — 시험 벡터 요청 파일을 읽어 응답 파일을 쓴다(PRD R17.2 "시험 벡터 도구").
//   kcrypto_cavp [--alg <ALG>] <요청 파일> <응답 파일>
//
// 형식은 NIST CAVP · KCMVP 요청 파일과 같은 "이름 = 값" 블록 형식이다(docs/kcmvp/cavp-format.md 에 대조표).
//  - 빈 줄로 블록을 나눈다. # 줄(주석)과 [ … ] 줄(머리 줄)은 그대로 옮긴다. 블록의 입력 줄도 그대로 옮기고
//    그 뒤에 결과 줄을 붙인다. 블록이 틀리면 ERROR = <사유>, 종료 코드 1.
//  - 머리 줄 [이름 = 값] · [이름] 은 다음 머리 줄 묶음이 나올 때까지 아래 블록들의 공통 값이다
//    (예: [ENCRYPT] · [PRF=HMAC_SHA256] · [P-256] · [ReturnedBitsLen = 1024]).
//  - 알고리즘(ALG)은 블록의 ALG 줄 > 머리 줄 [ALG = …] > --alg > 요청 파일 이름(ARIA128(ECB)KAT.req ·
//    HMAC_DRBG.req · KAS_ECC_CDH_PrimitiveTest.req · KDFCTR_gen.req · SigVer.req …) 순으로 정한다.
//  - 이름은 대소문자를 가리지 않고, CAVP 이름을 같은 뜻의 이름으로 받는다(EntropyInput → ENTROPY 등, 표 kAliases).
//
//   ARIA-ECB · LEA-ECB    KEY, PT(16의 배수)      → CT     (PT 대신 CT 를 주면 복호 → PT)
//   ARIA-CTR · LEA-CTR    KEY, IV|CTR(16B), PT    → CT     (CT 를 주면 → PT, 128비트 빅 엔디언 카운터)
//   ARIA-GCM · LEA-GCM    KEY, IV(12B), AAD, PT   → CT, Tag
//                         KEY, IV, AAD, CT, Tag   → PT     (태그가 틀리면 FAIL)
//   SHA-256               MSG, [LEN(비트)]        → MD
//   HMAC-SHA256           KEY, MSG, [TLEN(바이트)] → Mac
//   HMAC-DRBG             ENTROPY, NONCE, PERS, [ENTROPYRESEED, ADDLRESEED], ADDL1, ADDL2,
//                         RETURNEDBITSLEN(비트) 또는 RETURNEDLEN(바이트) → ReturnedBits
//                         (CAVP 절차: 인스턴스화 → (재시드) → 생성 → 생성, 두 번째 출력)
//   PBKDF2                PASSWORD, SALT, ITER, DKLEN(바이트)  → DK   (PRF HMAC-SHA256)
//   ECDH-P256             QCAVSx, QCAVSy, dIUT    → QIUTx, QIUTy, ZIUT   (SP 800-56A ECC CDH)
//   KBKDF                 KI, FixedInputData, L(비트) → KO  (카운터 모드, HMAC-SHA256, 카운터 32비트 앞)
//   ECDSA-SIGVER          Msg, Qx, Qy, R, S       → Result = P | F   (P-256, Msg 를 SHA-256 으로 해시해 검증,
//                         머리 줄 [P-256,SHA-256]. CAVP 응답의 괄호 사유는 쓰지 않는다)
// 알고리즘은 모듈과 같은 목적 파일(kcrypto_algo)을 쓴다 — 검증 기관 벡터의 원시 블록 · 모드 연산 · 외부 엔트로피
// DRBG 는 C API 에 없다.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <kcrypto/detail/aria.hpp>
#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/detail/hmac.hpp>
#include <kcrypto/detail/hmac_drbg.hpp>
#include <kcrypto/detail/lea.hpp>
#include <kcrypto/detail/p256.hpp>
#include <kcrypto/detail/sha256.hpp>

namespace {

using Bytes = std::vector<uint8_t>;
using Fields = std::map<std::string, std::string>;

struct BadBlock {
  std::string why;
};

// CAVP · KCMVP 요청 파일의 이름 → 이 도구의 이름(대문자).
const std::map<std::string, std::string> kAliases = {
    {"PLAINTEXT", "PT"},
    {"CIPHERTEXT", "CT"},
    {"CTR", "IV"},
    {"ADATA", "AAD"},
    {"T", "TAG"},
    {"MESSAGE", "MSG"},
    {"ENTROPYINPUT", "ENTROPY"},
    {"PERSONALIZATIONSTRING", "PERS"},
    {"ENTROPYINPUTRESEED", "ENTROPYRESEED"},
    {"ADDITIONALINPUTRESEED", "ADDLRESEED"},
    {"ADDITIONALINPUT", "ADDL1"},  // 두 번째로 나오면 ADDL2
    {"PW", "PASSWORD"},
    {"ITERATIONS", "ITER"},
    {"ITERATIONCOUNT", "ITER"},
    {"FIXEDINPUTDATA", "FIXED"},
};

std::string trim(const std::string& s) {
  const size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(" \t\r") - b + 1);
}

std::string upper(std::string s) {
  for (char& c : s) c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c);
  return s;
}

Bytes unhex(const std::string& name, const std::string& s) {
  auto nib = [&](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') return (c | 0x20) - 'a' + 10;
    throw BadBlock{name + " 가 16진수가 아니다"};
  };
  if (s.size() % 2 != 0) throw BadBlock{name + " 의 길이가 홀수다"};
  Bytes v(s.size() / 2);
  for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<uint8_t>(nib(s[2 * i]) << 4 | nib(s[2 * i + 1]));
  return v;
}

std::string hex(const uint8_t* p, size_t n) {
  static constexpr char d[] = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    s += d[p[i] >> 4];
    s += d[p[i] & 15];
  }
  return s;
}
std::string hex(const Bytes& v) { return hex(v.data(), v.size()); }

// 블록 값을 먼저 보고, 없으면 머리 줄 값을 본다.
class Block {
 public:
  Block(const Fields& f, const Fields& ctx) : f_(f), ctx_(ctx) {}
  const std::string* find(const std::string& k) const {
    auto it = f_.find(k);
    if (it != f_.end()) return &it->second;
    it = ctx_.find(k);
    return it != ctx_.end() ? &it->second : nullptr;
  }
  bool has(const std::string& k) const { return find(k) != nullptr; }
  bool hasHeader(const std::string& k) const { return ctx_.count(k) != 0; }
  Bytes bytes(const std::string& k) const {
    const std::string* v = find(k);
    if (v == nullptr) throw BadBlock{k + " 가 없다"};
    return unhex(k, *v);
  }
  Bytes bytesOr(const std::string& k) const { return has(k) ? bytes(k) : Bytes{}; }
  size_t number(const std::string& k) const {
    const std::string* v = find(k);
    if (v == nullptr) throw BadBlock{k + " 가 없다"};
    if (v->empty() || v->find_first_not_of("0123456789") != std::string::npos) throw BadBlock{k + " 가 10진수가 아니다"};
    return static_cast<size_t>(std::stoull(*v));
  }
  // 머리 줄에 prefix 로 시작하는 이름이 있으면 그것이 want 인지(예: [SHA-1] · [P-384] 거부).
  void requireHeaderFamily(const std::string& prefix, const std::string& want) const {
    for (const auto& [k, v] : ctx_)
      if (k.rfind(prefix, 0) == 0 && k != want) throw BadBlock{"지원하지 않는 매개변수 [" + k + "]"};
  }
  void requireHeader(const std::string& k, const std::string& want) const {
    auto it = ctx_.find(k);
    if (it != ctx_.end() && upper(it->second) != want) throw BadBlock{"지원하지 않는 매개변수 [" + k + "=" + it->second + "]"};
  }

 private:
  const Fields& f_;
  const Fields& ctx_;
};

template <class Cipher>
void setKey(Cipher& c, const Bytes& key) {
  if (!c.setKey(key.data(), key.size())) throw BadBlock{"KEY 길이가 16 · 24 · 32 바이트가 아니다"};
}

template <class Cipher>
void ecb(const Block& b, std::vector<std::string>& out) {
  Cipher c;
  setKey(c, b.bytes("KEY"));
  const bool enc = b.has("PT");
  Bytes in = b.bytes(enc ? "PT" : "CT");
  if (in.size() % 16 != 0) throw BadBlock{"ECB 입력이 16 바이트의 배수가 아니다"};
  for (size_t i = 0; i < in.size(); i += 16) {
    if (enc) {
      c.encryptBlock(in.data() + i, in.data() + i);
    } else {
      c.decryptBlock(in.data() + i, in.data() + i);
    }
  }
  out.push_back((enc ? "CT = " : "PT = ") + hex(in));
}

template <class Cipher>
void ctr(const Block& b, std::vector<std::string>& out) {
  Cipher c;
  setKey(c, b.bytes("KEY"));
  const bool enc = b.has("PT");
  Bytes iv = b.bytes("IV");
  const Bytes in = b.bytes(enc ? "PT" : "CT");
  if (iv.size() != 16) throw BadBlock{"CTR IV 는 16 바이트다"};
  Bytes res(in.size());
  kcrypto::ctrXor(c, iv.data(), in.data(), in.size(), res.data());
  out.push_back((enc ? "CT = " : "PT = ") + hex(res));
}

template <class Cipher>
void gcm(const Block& b, std::vector<std::string>& out) {
  kcrypto::Gcm<Cipher> g;
  const Bytes key = b.bytes("KEY"), iv = b.bytes("IV"), aad = b.bytesOr("AAD");
  if (!g.setKey(key.data(), key.size())) throw BadBlock{"KEY 길이가 16 · 24 · 32 바이트가 아니다"};
  if (iv.size() != 12) throw BadBlock{"GCM IV 는 12 바이트만 지원한다"};
  if (b.has("TAGLEN") && b.number("TAGLEN") != 128) throw BadBlock{"GCM 태그는 128 비트만 지원한다"};
  if (b.has("PT")) {
    const Bytes pt = b.bytes("PT");
    Bytes ct(pt.size());
    uint8_t tag[16];
    g.seal(iv.data(), aad.data(), aad.size(), pt.data(), pt.size(), ct.data(), tag);
    out.push_back("CT = " + hex(ct));
    out.push_back("Tag = " + hex(tag, 16));
  } else {
    const Bytes ct = b.bytes("CT"), tag = b.bytes("TAG");
    if (tag.size() != 16) throw BadBlock{"TAG 는 16 바이트다"};
    Bytes pt(ct.size());
    if (g.open(iv.data(), aad.data(), aad.size(), ct.data(), ct.size(), pt.data(), tag.data())) {
      out.push_back("PT = " + hex(pt));
    } else {
      out.push_back("FAIL");
    }
  }
}

void sha256(const Block& b, std::vector<std::string>& out) {
  Bytes m = b.bytesOr("MSG");
  if (b.has("LEN")) {  // CAVP: Len = 0 이면 Msg = 00 이 빈 메시지다
    const size_t bits = b.number("LEN");
    if (bits % 8 != 0 || bits / 8 > m.size()) throw BadBlock{"LEN 이 바이트 단위가 아니거나 MSG 보다 길다"};
    m.resize(bits / 8);
  }
  uint8_t md[32];
  kcrypto::Sha256::hash(m.data(), m.size(), md);
  out.push_back("MD = " + hex(md, 32));
}

void hmac(const Block& b, std::vector<std::string>& out) {
  b.requireHeader("L", "32");  // CAVP HMAC.rsp 의 [L=32] = SHA-256
  const Bytes k = b.bytes("KEY"), m = b.bytesOr("MSG");
  uint8_t mac[32];
  kcrypto::Hmac::compute(k.data(), k.size(), m.data(), m.size(), mac);
  const size_t tlen = b.has("TLEN") ? b.number("TLEN") : 32;
  if (tlen == 0 || tlen > 32) throw BadBlock{"TLEN 은 1 ~ 32 바이트다"};
  out.push_back("Mac = " + hex(mac, tlen));
}

void drbg(const Block& b, std::vector<std::string>& out) {
  b.requireHeaderFamily("SHA-", "SHA-256");
  b.requireHeader("PREDICTIONRESISTANCE", "FALSE");
  const Bytes e = b.bytes("ENTROPY"), n = b.bytes("NONCE"), p = b.bytesOr("PERS");
  const Bytes a1 = b.bytesOr("ADDL1"), a2 = b.bytesOr("ADDL2");
  size_t len;
  if (b.has("RETURNEDBITSLEN")) {
    const size_t bits = b.number("RETURNEDBITSLEN");
    if (bits % 8 != 0) throw BadBlock{"RETURNEDBITSLEN 이 바이트 단위가 아니다"};
    len = bits / 8;
  } else {
    len = b.number("RETURNEDLEN");
  }
  kcrypto::HmacDrbg d;
  d.instantiate(e.data(), e.size(), n.data(), n.size(), p.data(), p.size());
  if (b.has("ENTROPYRESEED")) {
    const Bytes er = b.bytes("ENTROPYRESEED"), ar = b.bytesOr("ADDLRESEED");
    d.reseed(er.data(), er.size(), ar.data(), ar.size());
  }
  Bytes r(len);
  if (!d.generate(r.data(), r.size(), a1.data(), a1.size()) || !d.generate(r.data(), r.size(), a2.data(), a2.size()))
    throw BadBlock{"반환 길이가 한 번에 만들 수 있는 길이를 넘는다"};
  out.push_back("ReturnedBits = " + hex(r));
}

void pbkdf2(const Block& b, std::vector<std::string>& out) {
  const Bytes pw = b.bytesOr("PASSWORD"), salt = b.bytesOr("SALT");
  const size_t iter = b.number("ITER"), len = b.number("DKLEN");
  if (iter == 0 || iter > 0xffffffffu || len == 0) throw BadBlock{"ITER · DKLEN 은 1 이상이다"};
  Bytes dk(len);
  kcrypto::pbkdf2Sha256(pw.data(), pw.size(), salt.data(), salt.size(), static_cast<uint32_t>(iter), dk.data(),
                        dk.size());
  out.push_back("DK = " + hex(dk));
}

void ecdh(const Block& b, std::vector<std::string>& out) {
  b.requireHeaderFamily("P-", "P-256");
  for (const char* other : {"K-", "B-"}) b.requireHeaderFamily(other, "");
  const Bytes qx = b.bytes("QCAVSX"), qy = b.bytes("QCAVSY"), d = b.bytes("DIUT");
  if (qx.size() != 32 || qy.size() != 32 || d.size() != 32) throw BadBlock{"P-256 좌표 · 개인키는 32 바이트다"};
  uint8_t peer[65], pub[65], z[32];
  peer[0] = 0x04;
  std::memcpy(peer + 1, qx.data(), 32);
  std::memcpy(peer + 33, qy.data(), 32);
  if (!kcrypto::p256::publicKey(d.data(), pub)) throw BadBlock{"dIUT 가 [1, n-1] 밖이다"};
  out.push_back("QIUTx = " + hex(pub + 1, 32));
  out.push_back("QIUTy = " + hex(pub + 33, 32));
  if (!kcrypto::p256::sharedSecret(d.data(), peer, z)) {
    out.push_back("FAIL");  // 상대 공개키 검증 실패
    return;
  }
  out.push_back("ZIUT = " + hex(z, 32));
}

void ecdsaSigVer(const Block& b, std::vector<std::string>& out) {
  // CAVP SigVer 는 곡선과 해시를 한 머리 줄([P-256,SHA-256])에 적는다.
  b.requireHeaderFamily("P-", "P-256,SHA-256");
  for (const char* other : {"K-", "B-"}) b.requireHeaderFamily(other, "");
  const Bytes msg = b.bytesOr("MSG"), qx = b.bytes("QX"), qy = b.bytes("QY"), r = b.bytes("R"), s = b.bytes("S");
  if (qx.size() != 32 || qy.size() != 32 || r.size() != 32 || s.size() != 32)
    throw BadBlock{"P-256 좌표 · 서명 값은 32 바이트다"};
  uint8_t pub[65], sig[64], h[32];
  pub[0] = 0x04;
  std::memcpy(pub + 1, qx.data(), 32);
  std::memcpy(pub + 33, qy.data(), 32);
  std::memcpy(sig, r.data(), 32);
  std::memcpy(sig + 32, s.data(), 32);
  kcrypto::Sha256::hash(msg.data(), msg.size(), h);
  // 공개키 검증 실패(곡선 밖 등)도 CAVP 에서는 F 다.
  out.push_back(std::string("Result = ") + (kcrypto::p256::ecdsaVerify(pub, h, sig) ? "P" : "F"));
}

void kbkdf(const Block& b, std::vector<std::string>& out) {
  b.requireHeader("PRF", "HMAC_SHA256");
  b.requireHeader("CTRLOCATION", "BEFORE_FIXED");
  b.requireHeader("RLEN", "32_BITS");
  const Bytes ki = b.bytes("KI"), fixed = b.bytesOr("FIXED");
  const size_t bits = b.number("L");
  if (bits == 0 || bits % 8 != 0) throw BadBlock{"L 이 바이트 단위가 아니다"};
  Bytes ko(bits / 8);
  kcrypto::kbkdfHmacSha256Fixed(ki.data(), ki.size(), fixed.data(), fixed.size(), ko.data(), ko.size());
  out.push_back("KO = " + hex(ko));
}

// 요청 파일 이름에서 알고리즘을 짐작한다(NIST · KCMVP 파일 이름 관례). 모르면 빈 문자열.
std::string algFromFileName(std::string path) {
  const size_t slash = path.find_last_of("/\\");
  std::string n = upper(slash == std::string::npos ? path : path.substr(slash + 1));
  auto has = [&](const char* s) { return n.find(s) != std::string::npos; };
  for (const char* cipher : {"ARIA", "LEA"}) {
    if (!has(cipher)) continue;
    for (const char* mode : {"ECB", "CTR", "GCM"})
      if (has(mode)) return std::string(cipher) + "-" + mode;
  }
  if (has("DRBG")) return "HMAC-DRBG";
  if (has("PBKDF")) return "PBKDF2";
  if (has("KBKDF") || has("KDFCTR")) return "KBKDF";
  if (has("ECDH") || has("CDH")) return "ECDH-P256";
  if (has("SIGVER")) return "ECDSA-SIGVER";
  if (has("HMAC")) return "HMAC-SHA256";
  if (has("SHA256") || has("SHA-256") || has("SHA2")) return "SHA-256";
  return {};
}

void process(const Block& b, const std::string& defaultAlg, std::vector<std::string>& out) {
  const std::string* given = b.find("ALG");
  const std::string alg = upper(given != nullptr ? *given : defaultAlg);
  if (alg.empty()) throw BadBlock{"ALG 를 정할 수 없다(ALG 줄 · --alg · 파일 이름)"};
  if (alg == "ARIA-ECB") return ecb<kcrypto::Aria>(b, out);
  if (alg == "LEA-ECB") return ecb<kcrypto::Lea>(b, out);
  if (alg == "ARIA-CTR") return ctr<kcrypto::Aria>(b, out);
  if (alg == "LEA-CTR") return ctr<kcrypto::Lea>(b, out);
  if (alg == "ARIA-GCM") return gcm<kcrypto::Aria>(b, out);
  if (alg == "LEA-GCM") return gcm<kcrypto::Lea>(b, out);
  if (alg == "SHA-256") return sha256(b, out);
  if (alg == "HMAC-SHA256") return hmac(b, out);
  if (alg == "HMAC-DRBG") return drbg(b, out);
  if (alg == "PBKDF2") return pbkdf2(b, out);
  if (alg == "ECDH-P256" || alg == "ECDH") return ecdh(b, out);
  if (alg == "KBKDF") return kbkdf(b, out);
  if (alg == "ECDSA-SIGVER") return ecdsaSigVer(b, out);
  throw BadBlock{"지원하지 않는 ALG: " + alg};
}

// "이름 = 값" · "이름=값" 에서 이름(대문자 · 별칭 풀기)과 값.
bool splitField(const std::string& s, std::string& name, std::string& value) {
  const size_t eq = s.find('=');
  if (eq == std::string::npos) return false;
  name = upper(trim(s.substr(0, eq)));
  value = trim(s.substr(eq + 1));
  auto it = kAliases.find(name);
  if (it != kAliases.end()) name = it->second;
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::string cliAlg;
  int argi = 1;
  if (argc == 5 && std::strcmp(argv[1], "--alg") == 0) {
    cliAlg = argv[2];
    argi = 3;
  }
  if (argc - argi != 2) {
    std::fprintf(stderr, "사용법: kcrypto_cavp [--alg <ALG>] <요청 파일> <응답 파일>\n");
    return 2;
  }
  const std::string reqPath = argv[argi], rspPath = argv[argi + 1];
  std::ifstream in(reqPath);
  if (!in) {
    std::fprintf(stderr, "열 수 없다: %s\n", reqPath.c_str());
    return 1;
  }
  const std::string defaultAlg = cliAlg.empty() ? algFromFileName(reqPath) : cliAlg;
  std::ostringstream rsp;
  int blocks = 0, errors = 0;
  std::vector<std::string> lines;
  Fields fields, context;
  bool lastWasHeader = false;
  std::string parseError;
  auto flush = [&] {
    if (lines.empty()) return;
    std::vector<std::string> result;
    if (!fields.empty() || !parseError.empty()) {  // 주석 · 머리 줄만 있는 블록은 그대로 옮긴다
      ++blocks;
      try {
        if (!parseError.empty()) throw BadBlock{parseError};
        process(Block(fields, context), defaultAlg, result);
      } catch (const BadBlock& e) {
        result = {"ERROR = " + e.why};
        ++errors;
      } catch (const std::exception& e) {
        result = {std::string("ERROR = ") + e.what()};
        ++errors;
      }
    }
    if (rsp.tellp() > 0) rsp << '\n';
    for (const auto& l : lines) rsp << l << '\n';
    for (const auto& l : result) rsp << l << '\n';
    lines.clear();
    fields.clear();
    parseError.clear();
  };
  std::string raw;
  while (std::getline(in, raw)) {
    const std::string line = trim(raw);
    if (line.empty()) {
      flush();
      continue;
    }
    lines.push_back(line);
    if (line[0] == '#') continue;
    if (line[0] == '[') {
      if (!lastWasHeader) context.clear();  // 새 머리 줄 묶음
      lastWasHeader = true;
      const std::string inner = trim(line.substr(1, line.find(']') == std::string::npos ? std::string::npos
                                                                                        : line.find(']') - 1));
      std::string name, value;
      if (!splitField(inner, name, value)) name = upper(inner);
      context[name] = value;
      continue;
    }
    lastWasHeader = false;
    std::string name, value;
    if (!splitField(line, name, value)) {
      parseError = "\"이름 = 값\" 형식이 아닌 줄: " + line;
      continue;
    }
    if (name == "ADDL1" && fields.count("ADDL1") != 0) name = "ADDL2";  // CAVP 는 AdditionalInput 을 두 번 쓴다
    fields[name] = value;
  }
  flush();
  std::ofstream out(rspPath, std::ios::binary | std::ios::trunc);
  out << rsp.str();
  std::fprintf(stderr, "kcrypto_cavp: 블록 %d 개, 오류 %d 개\n", blocks, errors);
  return out.good() && errors == 0 ? 0 : 1;
}
