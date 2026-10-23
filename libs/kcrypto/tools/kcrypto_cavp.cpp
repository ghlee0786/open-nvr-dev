// kcrypto_cavp — 시험 벡터 요청 파일을 읽어 응답 파일을 쓴다(PRD R17.2 "시험 벡터 도구").
//   kcrypto_cavp <요청 파일> <응답 파일>
//
// 형식: 빈 줄로 나뉜 블록, 한 줄에 "이름 = 16진수"(# 로 시작하면 주석, 그대로 옮긴다). 블록마다 ALG 를 둔다.
//   ARIA-ECB · LEA-ECB    KEY, PT(16의 배수)        → CT     (PT 대신 CT 를 주면 복호 → PT)
//   ARIA-CTR · LEA-CTR    KEY, IV(16B), PT          → CT     (128비트 빅 엔디언 카운터)
//   ARIA-GCM · LEA-GCM    KEY, IV(12B), AAD, PT     → CT, TAG
//                         KEY, IV, AAD, CT, TAG     → PT     (태그가 틀리면 RESULT = FAIL)
//   SHA-256               MSG                       → MD
//   HMAC-SHA256           KEY, MSG                  → MAC
//   HMAC-DRBG             ENTROPY, NONCE, PERS, [ENTROPYRESEED, ADDLRESEED], ADDL1, ADDL2, RETURNEDLEN(바이트)
//                         → RETURNED  (CAVP 절차: 인스턴스화 → (재시드) → 생성 → 생성, 두 번째 출력)
// 입력 줄을 그대로 쓰고 그 뒤에 결과 줄을 붙인다. 블록이 틀리면 ERROR = <사유>.
// 알고리즘은 모듈과 같은 목적 파일(kcrypto_algo)을 쓴다 — 검증 기관 벡터의 원시 블록 · 모드 연산은 C API 에 없다.
#include <cstdio>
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
#include <kcrypto/detail/sha256.hpp>

namespace {

using Bytes = std::vector<uint8_t>;

struct BadBlock {
  std::string why;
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

class Block {
 public:
  explicit Block(const std::map<std::string, std::string>& f) : f_(f) {}
  bool has(const std::string& k) const { return f_.count(k) != 0; }
  Bytes bytes(const std::string& k) const {
    auto it = f_.find(k);
    if (it == f_.end()) throw BadBlock{k + " 가 없다"};
    return unhex(k, it->second);
  }
  Bytes bytesOr(const std::string& k) const { return has(k) ? bytes(k) : Bytes{}; }
  size_t number(const std::string& k) const {
    auto it = f_.find(k);
    if (it == f_.end()) throw BadBlock{k + " 가 없다"};
    return static_cast<size_t>(std::stoul(it->second));
  }

 private:
  std::map<std::string, std::string> f_;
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
  Bytes iv = b.bytes("IV"), pt = b.bytes("PT");
  if (iv.size() != 16) throw BadBlock{"CTR IV 는 16 바이트다"};
  Bytes ct(pt.size());
  kcrypto::ctrXor(c, iv.data(), pt.data(), pt.size(), ct.data());
  out.push_back("CT = " + hex(ct));
}

template <class Cipher>
void gcm(const Block& b, std::vector<std::string>& out) {
  kcrypto::Gcm<Cipher> g;
  const Bytes key = b.bytes("KEY"), iv = b.bytes("IV"), aad = b.bytesOr("AAD");
  if (!g.setKey(key.data(), key.size())) throw BadBlock{"KEY 길이가 16 · 24 · 32 바이트가 아니다"};
  if (iv.size() != 12) throw BadBlock{"GCM IV 는 12 바이트만 지원한다"};
  if (b.has("PT")) {
    const Bytes pt = b.bytes("PT");
    Bytes ct(pt.size());
    uint8_t tag[16];
    g.seal(iv.data(), aad.data(), aad.size(), pt.data(), pt.size(), ct.data(), tag);
    out.push_back("CT = " + hex(ct));
    out.push_back("TAG = " + hex(tag, 16));
  } else {
    const Bytes ct = b.bytes("CT"), tag = b.bytes("TAG");
    if (tag.size() != 16) throw BadBlock{"TAG 는 16 바이트다"};
    Bytes pt(ct.size());
    if (g.open(iv.data(), aad.data(), aad.size(), ct.data(), ct.size(), pt.data(), tag.data())) {
      out.push_back("PT = " + hex(pt));
    } else {
      out.push_back("RESULT = FAIL");
    }
  }
}

void drbg(const Block& b, std::vector<std::string>& out) {
  const Bytes e = b.bytes("ENTROPY"), n = b.bytes("NONCE"), p = b.bytesOr("PERS");
  const Bytes a1 = b.bytesOr("ADDL1"), a2 = b.bytesOr("ADDL2");
  kcrypto::HmacDrbg d;
  d.instantiate(e.data(), e.size(), n.data(), n.size(), p.data(), p.size());
  if (b.has("ENTROPYRESEED")) {
    const Bytes er = b.bytes("ENTROPYRESEED"), ar = b.bytesOr("ADDLRESEED");
    d.reseed(er.data(), er.size(), ar.data(), ar.size());
  }
  Bytes r(b.number("RETURNEDLEN"));
  if (!d.generate(r.data(), r.size(), a1.data(), a1.size()) || !d.generate(r.data(), r.size(), a2.data(), a2.size()))
    throw BadBlock{"RETURNEDLEN 이 한 번에 만들 수 있는 길이를 넘는다"};
  out.push_back("RETURNED = " + hex(r));
}

void process(const std::map<std::string, std::string>& fields, std::vector<std::string>& out) {
  auto it = fields.find("ALG");
  if (it == fields.end()) throw BadBlock{"ALG 가 없다"};
  const Block b(fields);
  const std::string alg = upper(it->second);
  if (alg == "ARIA-ECB") return ecb<kcrypto::Aria>(b, out);
  if (alg == "LEA-ECB") return ecb<kcrypto::Lea>(b, out);
  if (alg == "ARIA-CTR") return ctr<kcrypto::Aria>(b, out);
  if (alg == "LEA-CTR") return ctr<kcrypto::Lea>(b, out);
  if (alg == "ARIA-GCM") return gcm<kcrypto::Aria>(b, out);
  if (alg == "LEA-GCM") return gcm<kcrypto::Lea>(b, out);
  if (alg == "SHA-256") {
    const Bytes m = b.bytesOr("MSG");
    uint8_t md[32];
    kcrypto::Sha256::hash(m.data(), m.size(), md);
    out.push_back("MD = " + hex(md, 32));
    return;
  }
  if (alg == "HMAC-SHA256") {
    const Bytes k = b.bytes("KEY"), m = b.bytesOr("MSG");
    uint8_t mac[32];
    kcrypto::Hmac::compute(k.data(), k.size(), m.data(), m.size(), mac);
    out.push_back("MAC = " + hex(mac, 32));
    return;
  }
  if (alg == "HMAC-DRBG") return drbg(b, out);
  throw BadBlock{"지원하지 않는 ALG: " + it->second};
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "사용법: kcrypto_cavp <요청 파일> <응답 파일>\n");
    return 2;
  }
  std::ifstream in(argv[1]);
  if (!in) {
    std::fprintf(stderr, "열 수 없다: %s\n", argv[1]);
    return 1;
  }
  std::ostringstream rsp;
  int blocks = 0, errors = 0;
  std::vector<std::string> lines;
  std::map<std::string, std::string> fields;
  std::string parseError;
  auto flush = [&] {
    if (lines.empty()) return;
    std::vector<std::string> result;
    if (!fields.empty() || !parseError.empty()) {  // 주석만 있는 블록은 그대로 옮긴다
      ++blocks;
      try {
        if (!parseError.empty()) throw BadBlock{parseError};
        process(fields, result);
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
    if (line[0] == '#') {
      lines.push_back(line);
      continue;
    }
    const size_t eq = line.find('=');
    if (eq == std::string::npos) {
      lines.push_back(line);
      parseError = "\"이름 = 값\" 형식이 아닌 줄: " + line;
      continue;
    }
    const std::string name = upper(trim(line.substr(0, eq))), value = trim(line.substr(eq + 1));
    fields[name] = value;
    lines.push_back(name + " = " + value);
  }
  flush();
  std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
  out << rsp.str();
  std::fprintf(stderr, "kcrypto_cavp: 블록 %d 개, 오류 %d 개\n", blocks, errors);
  return out.good() && errors == 0 ? 0 : 1;
}
