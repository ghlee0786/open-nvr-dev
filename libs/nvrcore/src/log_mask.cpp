// 로그 비밀 마스킹(PRD R22.3 '로그'). 규칙은 nvrcore/log.h 의 mask · maskText 주석에 있다.
#include <array>

#include "nvrcore/log.h"

namespace nvr::log {

namespace {

constexpr std::string_view kMasked = "***";
constexpr std::string_view kEllipsis = "\xE2\x80\xA6";  // '…'(UTF-8)
constexpr size_t kHexKeyLen = 64;                      // 32바이트
constexpr size_t kHexKeep = 4;

constexpr std::array<std::string_view, 8> kSecretWords = {"password", "passphrase", "token",  "ticket",
                                                          "authorization", "cookie", "secret", "private_key"};
constexpr std::array<std::string_view, 3> kKeyWords = {"key", "kek", "dek"};

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
bool isUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool isLowerOrDigit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
bool isAlpha(char c) { return isUpper(c) || (c >= 'a' && c <= 'z'); }
bool isHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// b 는 소문자다.
bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != b[i]) return false;
  return true;
}
bool iendsWith(std::string_view s, std::string_view w) {
  return s.size() >= w.size() && iequals(s.substr(s.size() - w.size()), w);
}
bool istartsWith(std::string_view s, std::string_view w) {
  return s.size() >= w.size() && iequals(s.substr(0, w.size()), w);
}

enum class Hit { none, secret, key };

Hit classify(std::string_view name) {
  for (auto w : kSecretWords) {
    if (iendsWith(name, w)) return Hit::secret;
    if (name.size() > w.size() && istartsWith(name, w) && (name[w.size()] == '_' || name[w.size()] == '-'))
      return Hit::secret;
  }
  for (auto w : kKeyWords) {
    if (iequals(name, w)) return Hit::key;
    if (name.size() > w.size() && iendsWith(name, w)) {
      char before = name[name.size() - w.size() - 1];
      char first = name[name.size() - w.size()];
      if (before == '_' || before == '-' || before == '.' || (isLowerOrDigit(before) && isUpper(first))) return Hit::key;
    }
  }
  return Hit::none;
}

// 바꿀 곳을 만나야 out 에 복사를 시작한다 — 마스킹이 필요 없는 줄은 할당 없이 지나간다.
class Rewriter {
 public:
  Rewriter(std::string_view in, std::string& out) : in_(in), out_(out) {}
  void replace(size_t from, size_t to, std::string_view with) {
    if (!dirty_) {
      out_.clear();
      out_.reserve(in_.size());
      dirty_ = true;
    }
    out_.append(in_.substr(copied_, from - copied_));
    out_.append(with);
    copied_ = to;
  }
  bool finish() {
    if (dirty_) out_.append(in_.substr(copied_));
    return dirty_;
  }

 private:
  std::string_view in_;
  std::string& out_;
  size_t copied_ = 0;
  bool dirty_ = false;
};

// in[i..] 가 "://" 일 때. userinfo 를 지웠으면 권한부 끝을, 아니면 i+1 을 돌려준다.
size_t maskUrl(std::string_view in, size_t i, Rewriter& w) {
  size_t s = i;
  while (s > 0 && isAlpha(in[s - 1])) --s;
  std::string_view scheme = in.substr(s, i - s);
  if (!iequals(scheme, "rtsp") && !iequals(scheme, "rtsps") && !iequals(scheme, "http") && !iequals(scheme, "https"))
    return i + 1;
  size_t start = i + 3;
  size_t end = in.find_first_of("/?#\"'<> \t\r\n", start);
  if (end == std::string_view::npos) end = in.size();
  size_t at = in.substr(start, end - start).rfind('@');
  if (at == std::string_view::npos) return i + 1;
  w.replace(start, start + at + 1, {});
  return start + at + 1;
}

// in[i] 가 '<' 일 때. <prefix:Password …>본문</prefix:Password> · Nonce 의 본문을 가린다.
size_t maskSoap(std::string_view in, size_t i, Rewriter& w) {
  size_t j = i + 1;
  while (j < in.size() && (isAlpha(in[j]) || isLowerOrDigit(in[j]) || in[j] == ':' || in[j] == '_' || in[j] == '-' ||
                           in[j] == '.'))
    ++j;
  std::string_view qname = in.substr(i + 1, j - i - 1);
  std::string_view local = qname.substr(qname.rfind(':') == std::string_view::npos ? 0 : qname.rfind(':') + 1);
  if (local != "Password" && local != "Nonce") return i + 1;
  size_t gt = in.find('>', j);
  if (gt == std::string_view::npos || in[gt - 1] == '/') return i + 1;
  size_t body = gt + 1;
  size_t end = body;
  for (;;) {
    end = in.find("</", end);
    if (end == std::string_view::npos) {
      end = in.size();  // 잘린 줄 — 끝까지 가린다
      break;
    }
    if (in.substr(end + 2, qname.size()) == qname) break;
    end += 2;
  }
  if (in.substr(body, end - body) != kMasked) w.replace(body, end, kMasked);
  return end;
}

constexpr std::string_view kAuthorization = "authorization:";

// in[i..] 가 'authorization:'(대소문자 무시)일 때. 줄 끝까지의 본문을 가린다.
size_t maskAuthorization(std::string_view in, size_t i, Rewriter& w) {
  size_t body = i + kAuthorization.size();
  while (body < in.size() && (in[body] == ' ' || in[body] == '\t')) ++body;
  size_t end = in.find_first_of("\r\n", body);
  if (end == std::string_view::npos) end = in.size();
  if (end > body && in.substr(body, end - body) != kMasked) w.replace(body, end, kMasked);
  return end;
}

}  // namespace

bool maskText(std::string_view in, std::string& out) {
  Rewriter w(in, out);
  size_t i = 0;
  while (i < in.size()) {
    char c = in[i];
    if (c == ':' && in.substr(i, 3) == "://") {
      i = maskUrl(in, i, w);
    } else if (c == '<') {
      i = maskSoap(in, i, w);
    } else if ((c == 'a' || c == 'A') && iequals(in.substr(i, kAuthorization.size()), kAuthorization)) {
      i = maskAuthorization(in, i, w);
    } else if (isHex(c)) {
      size_t k = i;
      while (k < in.size() && isHex(in[k])) ++k;
      if (k - i >= kHexKeyLen) w.replace(i + kHexKeep, k, kEllipsis);
      i = k;
    } else {
      ++i;
    }
  }
  return w.finish();
}

std::string maskText(std::string_view text) {
  std::string out;
  if (!maskText(text, out)) out.assign(text);
  return out;
}

void mask(nlohmann::json& line) {
  if (line.is_object()) {
    for (auto it = line.begin(); it != line.end(); ++it) {
      auto& v = it.value();
      switch (classify(it.key())) {
        case Hit::secret:
          if (!v.is_null()) v = kMasked;
          break;
        case Hit::key:
          // 키 계열 이름의 숫자 · 불리언은 개수 · 여부라서 둔다(키 자료는 문자열 · 바이트 배열로만 나온다).
          if (!v.is_null() && !v.is_number() && !v.is_boolean()) v = kMasked;
          break;
        case Hit::none:
          mask(v);
          break;
      }
    }
  } else if (line.is_array()) {
    for (auto& v : line) mask(v);
  } else if (line.is_string()) {
    // 스레드마다 버퍼 하나를 돌려 쓴다 — swap 으로 바꾸므로 값마다 새로 할당하지 않는다.
    thread_local std::string scratch;
    auto& s = line.get_ref<std::string&>();
    if (maskText(s, scratch)) s.swap(scratch);
  }
}

}  // namespace nvr::log
