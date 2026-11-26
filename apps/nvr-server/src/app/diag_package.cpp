#include "app/diag_package.h"

#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <stdexcept>

#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "record/paths.h"

namespace nvr::server::app::diag {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

// 패키지는 우리가 만든 JSON · 로그 · 형상 표만 담으므로 이 표에 걸리는 항목은 원래 없어야 한다 — 표는 실수로 원본
// 파일을 넣는 길(로그 폴더를 데이터 폴더로 잡은 설정 · 형상 표 폴더의 엉뚱한 파일 등)을 막는 마지막 문이다.
constexpr ExcludeRule kRules[] = {
    {"**/keys/**", "<data>/keys 전체(keys.db · kek-*.bin · kwk.dpapi · 에스크로 · 키 백업)"},
    {"**/keys.db*", "키 저장소"},
    {"**/kek-*.bin", "KEK 파일"},
    {"**/kwk.dpapi", "KWK(DPAPI 봉투)"},
    {"**/*escrow*", "KEK 에스크로"},
    {"**/*.nkb", "키 백업"},
    {"**/kek.bin", "1판 KEK"},
    {"**/audit.key", "1판 감사 키"},
    {"**/nvr.db*", "nvr.db 원본(-wal · -shm 포함)"},
    {"**/recindex.db*", "recindex.db 원본"},
    {"**/events.db*", "events.db 원본"},
    {"**/audit.db*", "audit.db 원본"},
    {"**/*.nvb", "녹화 블록 파일"},
    {"**/snapshots/**", "스냅샷 폴더"},
    {"**/*snapshot*", "스냅샷"},
    {"**/exports/**", "내보내기 폴더"},
    {"**/*.mp4", "내보내기 파일(MP4)"},
    {"**/*.nvmx", "내보내기 파일(NVMX)"},
    {"**/*user*", "사용자 목록"},
    {"**/*password*", "비밀번호 해시"},
    {"**/tls/**", "TLS 슬롯(인증서와 감싼 개인키가 한 파일)"},
    {"**/*.key", "개인키 파일"},
    {"**/*session*", "세션 표"},
};

bool matchAt(std::string_view p, std::string_view s) {
  while (!p.empty()) {
    if (p.substr(0, 2) == "**") {
      std::string_view rest = p.substr(2);
      if (!rest.empty() && rest.front() == '/' && matchAt(rest.substr(1), s)) return true;
      for (size_t i = 0; i <= s.size(); ++i)
        if (matchAt(rest, s.substr(i))) return true;
      return false;
    }
    if (p.front() == '*') {
      for (size_t i = 0; i <= s.size(); ++i) {
        if (matchAt(p.substr(1), s.substr(i))) return true;
        if (i < s.size() && s[i] == '/') break;
      }
      return false;
    }
    if (s.empty()) return false;
    if (p.front() == '?') {
      if (s.front() == '/') return false;
    } else if (std::tolower(static_cast<unsigned char>(p.front())) != std::tolower(static_cast<unsigned char>(s.front()))) {
      return false;
    }
    p.remove_prefix(1);
    s.remove_prefix(1);
  }
  return s.empty();
}

void put16(std::string& o, uint32_t v) {
  o.push_back(static_cast<char>(v & 0xff));
  o.push_back(static_cast<char>((v >> 8) & 0xff));
}
void put32(std::string& o, uint32_t v) {
  put16(o, v & 0xffff);
  put16(o, v >> 16);
}
uint32_t get16(std::string_view s, size_t at) {
  return static_cast<uint8_t>(s[at]) | static_cast<uint32_t>(static_cast<uint8_t>(s[at + 1])) << 8;
}
uint32_t get32(std::string_view s, size_t at) { return get16(s, at) | get16(s, at + 2) << 16; }

constexpr uint32_t kLocalSig = 0x04034b50, kCentralSig = 0x02014b50, kEndSig = 0x06054b50;
constexpr uint32_t kUtf8Flag = 0x0800;
constexpr size_t kHeaderSize = 41;

uint32_t crcOf(std::string_view d) { return nvr::crc32(reinterpret_cast<const uint8_t*>(d.data()), d.size()); }

// zip 의 MS-DOS 시각(2초 단위, 1980년부터). 시험 · 감사가 시각대를 따지지 않게 UTC 로 쓴다.
std::pair<uint32_t, uint32_t> dosTime(int64_t us) {
  using namespace std::chrono;
  const sys_time<microseconds> t{microseconds(us)};
  const auto day = floor<days>(t);
  const year_month_day ymd{day};
  const hh_mm_ss hms{floor<seconds>(t - day)};
  const int y = std::clamp(static_cast<int>(ymd.year()), 1980, 2107);
  const uint32_t date = static_cast<uint32_t>((y - 1980) << 9 | static_cast<unsigned>(ymd.month()) << 5 |
                                              static_cast<unsigned>(ymd.day()));
  const uint32_t time = static_cast<uint32_t>(hms.hours().count() << 11 | hms.minutes().count() << 5 |
                                              hms.seconds().count() / 2);
  return {time, date};
}

std::optional<std::string> readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return std::nullopt;
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string maskedUrl(const std::string& url) { return nvr::log::maskText(url); }

class Builder {
 public:
  void add(std::string path, std::string data) {
    // 제외 표에 맞는 항목 · 같은 이름은 넣지 않는다.
    if (excludedBy(path) || !names_.insert(lower(path)).second) {
      nvr::log::json({{"level", "warn"}, {"event", "diagnostics.entry_skipped"}, {"path", path}});
      return;
    }
    entries_.push_back({std::move(path), std::move(data)});
  }
  void addJson(std::string path, const json& j) { add(std::move(path), j.dump(2)); }
  std::vector<Entry>& entries() { return entries_; }

 private:
  std::vector<Entry> entries_;
  std::set<std::string> names_;
};

void addLogs(Builder& b, const fs::path& dir, int log_days) {
  if (dir.empty()) return;
  static const std::set<std::string> kExt = {".jsonl", ".log", ".txt"};
  const auto since = fs::file_time_type::clock::now() - std::chrono::hours(24) * log_days;
  std::vector<fs::path> files;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    std::error_code fe;
    if (!e.is_regular_file(fe) || !kExt.count(lower(record::utf8Path(e.path().extension())))) continue;
    const auto mtime = e.last_write_time(fe);
    if (!fe && mtime >= since) files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  for (const auto& f : files)
    // 로거가 이미 마스킹해 썼지만, 다른 프로세스(설치 관리자 · 옛 판)가 쓴 줄이 섞여 있을 수 있어 한 번 더 거른다.
    if (auto text = readFile(f)) b.add("logs/" + record::utf8Path(f.filename()), nvr::log::maskText(*text));
}

void addReleaseFiles(Builder& b, const std::vector<fs::path>& dirs) {
  for (const auto& dir : dirs) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
      std::error_code fe;
      if (!e.is_regular_file(fe)) continue;
      const std::string name = record::utf8Path(e.path().filename());
      if (!globMatch("configuration.json", name) && !globMatch("configuration.md", name) &&
          !globMatch("nvr-*.spdx.json", name))
        continue;
      if (auto data = readFile(e.path())) b.add("release/" + name, std::move(*data));
    }
  }
}

}  // namespace

std::span<const ExcludeRule> excludeRules() { return kRules; }

bool globMatch(std::string_view pattern, std::string_view path) { return matchAt(pattern, path); }

const ExcludeRule* excludedBy(std::string_view path) {
  std::string p(path);
  std::replace(p.begin(), p.end(), '\\', '/');
  for (const auto& r : kRules)
    if (globMatch(r.pattern, p)) return &r;
  return nullptr;
}

Package build(const Inputs& in) {
  Builder b;
  b.addJson("status/health.json", in.health);
  b.addJson("status/doctor.json", in.doctor);
  b.addJson("status/selftest.json", in.selftest);
  b.addJson("config.json", in.config);
  b.addJson("cameras.json", in.cameras);
  addLogs(b, in.log_dir, in.log_days);
  addReleaseFiles(b, in.release_dirs);

  json files = json::array();
  for (const auto& e : b.entries())
    files.push_back({{"path", e.path}, {"size", e.data.size()}, {"sha256", sha256Hex(e.data)}});
  Package out;
  out.entries = std::move(b.entries());
  out.entries.insert(out.entries.begin(),
                     Entry{"manifest.json", json{{"format", 1}, {"created", nvr::isoUtc(in.created_us)}, {"files", files}}
                                                .dump(2)});
  out.zip = writeZip(out.entries, in.created_us);
  return out;
}

json configJson(const Config& cfg) {
  auto paths = [](const std::vector<fs::path>& v) {
    json a = json::array();
    for (const auto& p : v) a.push_back(record::utf8Path(p));
    return a;
  };
  json j = {{"data_dir", record::utf8Path(cfg.data_dir)},
            {"bind", cfg.bind},
            {"api_port", cfg.api_port},
            {"media_port", cfg.media_port},
            {"peer_port", cfg.peer_port},
            {"tls", {{"enabled", cfg.tls.enabled}, {"ca", record::utf8Path(cfg.tls.ca)}, {"allow_tls13", cfg.tls.allow_tls13}}},
            {"live", {{"gop_cache_max_ms", cfg.live.gop_cache_max_ms}}},
            {"node", {{"id", cfg.node_id}, {"name", cfg.node_name}}},
            {"cluster",
             {{"role", cfg.cluster.role},
              {"peers", cfg.cluster.peers},
              {"peer_ids", cfg.cluster.peer_ids},
              {"witness", cfg.cluster.witness},
              {"witness_id", cfg.cluster.witness_id},
              {"self_url", cfg.cluster.self_url},
              {"media_url", cfg.cluster.media_url}}},
            {"volumes", paths(cfg.volumes)},
            {"log", {{"dir", record::utf8Path(cfg.log_dir)}, {"level", cfg.log_level}}},
            {"key_store",
             {{"provider", cfg.key_store.provider},
              {"test_passphrase", cfg.key_store.test_passphrase ? json(*cfg.key_store.test_passphrase) : json(nullptr)}}},
            {"test_mode", cfg.test_mode},
            {"time", {{"ntp_servers", cfg.time.ntp_servers}}},
            {"password_iterations", cfg.password_iterations},
            {"bootstrap_admin_password", cfg.bootstrap_admin_password},
            {"live_linger_s", cfg.live_linger_s}};
  // 비밀 필드(secret · test_passphrase · bootstrap_admin_password)는 이름 규칙으로, 주소의 userinfo 는 값 규칙으로 지운다.
  nvr::log::mask(j);
  return j;
}

json camerasJson(const std::vector<dto::Camera>& cams) {
  json out = json::array();
  for (const auto& c : cams) {
    json profiles = json::array();
    for (const auto& p : c.media_profiles)
      profiles.push_back({{"token", p.token},
                          {"codec", p.codec},
                          {"width", p.width},
                          {"height", p.height},
                          {"fps", p.fps},
                          {"rtsp_uri", maskedUrl(p.rtsp_uri)}});
    out.push_back({{"id", c.id},
                   {"name", c.name},
                   {"enabled", c.enabled},
                   {"host", c.host},
                   {"http_port", c.http_port},
                   {"onvif_url", maskedUrl(c.onvif_url)},
                   {"vendor", c.vendor},
                   {"model", c.model},
                   {"firmware", c.firmware},
                   {"probe_state", c.probe_state},
                   {"media_profiles", profiles}});
  }
  return out;
}

json selftestJson() {
  std::vector<kc_selftest_item> items(kc_selftest_report(nullptr, 0));
  items.resize(kc_selftest_report(items.data(), items.size()));
  json out = json::array();
  for (const auto& it : items)
    out.push_back({{"name", it.name ? it.name : ""}, {"result", it.result == 1 ? "pass" : it.result == 0 ? "fail" : "not_run"}});
  return out;
}

std::string writeZip(const std::vector<Entry>& entries, int64_t mtime_us) {
  if (entries.size() > 0xffff) throw std::runtime_error("zip 항목이 너무 많다");
  const auto [time, date] = dosTime(mtime_us);
  constexpr uint64_t kMax = std::numeric_limits<uint32_t>::max();
  std::string out, central;
  for (const auto& e : entries) {
    if (e.data.size() >= kMax || out.size() >= kMax || e.path.size() > 0xffff)
      throw std::runtime_error("zip 항목이 너무 크다(ZIP64 는 쓰지 않는다): " + e.path);
    const uint32_t crc = crcOf(e.data), size = static_cast<uint32_t>(e.data.size());
    const uint32_t offset = static_cast<uint32_t>(out.size());
    auto common = [&](std::string& o) {
      put16(o, 20);  // 풀기에 필요한 판 2.0
      put16(o, kUtf8Flag);
      put16(o, 0);  // stored
      put16(o, time);
      put16(o, date);
      put32(o, crc);
      put32(o, size);
      put32(o, size);
      put16(o, static_cast<uint32_t>(e.path.size()));
      put16(o, 0);  // extra
    };
    put32(out, kLocalSig);
    common(out);
    out += e.path;
    out += e.data;

    put32(central, kCentralSig);
    put16(central, 20);  // 만든 판
    common(central);
    put16(central, 0);  // 주석
    put16(central, 0);  // 디스크
    put16(central, 0);  // 내부 속성
    put32(central, 0);  // 외부 속성
    put32(central, offset);
    central += e.path;
  }
  if (out.size() + central.size() >= kMax) throw std::runtime_error("zip 이 너무 크다(ZIP64 는 쓰지 않는다)");
  const uint32_t cd_offset = static_cast<uint32_t>(out.size());
  out += central;
  put32(out, kEndSig);
  put16(out, 0);
  put16(out, 0);
  put16(out, static_cast<uint32_t>(entries.size()));
  put16(out, static_cast<uint32_t>(entries.size()));
  put32(out, static_cast<uint32_t>(central.size()));
  put32(out, cd_offset);
  put16(out, 0);
  return out;
}

std::optional<std::vector<Entry>> readZip(std::string_view zip) {
  std::vector<Entry> out;
  size_t at = 0;
  while (at + 4 <= zip.size() && get32(zip, at) == kLocalSig) {
    if (at + 30 > zip.size()) return std::nullopt;
    const uint32_t flags = get16(zip, at + 6), method = get16(zip, at + 8), crc = get32(zip, at + 14);
    const uint32_t csize = get32(zip, at + 18), usize = get32(zip, at + 22);
    const size_t nlen = get16(zip, at + 26), xlen = get16(zip, at + 28);
    if (method != 0 || (flags & 0x0008) || csize != usize) return std::nullopt;
    const size_t name_at = at + 30, data_at = name_at + nlen + xlen;
    if (data_at + csize > zip.size()) return std::nullopt;
    Entry e{std::string(zip.substr(name_at, nlen)), std::string(zip.substr(data_at, csize))};
    if (crcOf(e.data) != crc) return std::nullopt;
    out.push_back(std::move(e));
    at = data_at + csize;
  }
  if (at + 4 > zip.size() || get32(zip, at) != kCentralSig) {
    // 항목이 하나도 없는 zip 은 끝 레코드부터 시작한다.
    if (!(out.empty() && at + 4 <= zip.size() && get32(zip, at) == kEndSig)) return std::nullopt;
  }
  return out;
}

std::string encrypt(std::string_view plain, std::string_view password, uint32_t iterations) {
  std::string out(kHeaderSize + plain.size() + 16, '\0');
  auto* o = reinterpret_cast<uint8_t*>(out.data());
  std::copy(kEncryptedMagic.begin(), kEncryptedMagic.end(), out.begin());
  o[8] = static_cast<uint8_t>(KC_SUITE_ARIA256_GCM);
  for (int i = 0; i < 4; ++i) o[9 + i] = static_cast<uint8_t>(iterations >> (24 - 8 * i));
  std::array<uint8_t, 32> key{};
  kc_rc rc = kc_random(o + 13, 16 + 12);
  if (rc == KC_OK)
    rc = kc_pbkdf2_sha256(reinterpret_cast<const uint8_t*>(password.data()), password.size(), o + 13, 16, iterations,
                          key.data(), key.size());
  if (rc == KC_OK)
    rc = kc_aead_encrypt(KC_SUITE_ARIA256_GCM, key.data(), o + 29, o, kHeaderSize,
                         reinterpret_cast<const uint8_t*>(plain.data()), plain.size(), o + kHeaderSize,
                         o + kHeaderSize + plain.size());
  kc_secure_zero(key.data(), key.size());
  if (rc != KC_OK) throw std::runtime_error(std::string("진단 패키지를 암호화하지 못했다: ") + kc_last_error());
  return out;
}

std::optional<std::string> decrypt(std::string_view blob, std::string_view password) {
  if (blob.size() < kHeaderSize + 16 || blob.substr(0, kEncryptedMagic.size()) != kEncryptedMagic) return std::nullopt;
  const auto* b = reinterpret_cast<const uint8_t*>(blob.data());
  uint32_t iterations = 0;
  for (int i = 0; i < 4; ++i) iterations = iterations << 8 | b[9 + i];
  if (iterations == 0) return std::nullopt;
  const size_t n = blob.size() - kHeaderSize - 16;
  std::string out(n, '\0');
  std::array<uint8_t, 32> key{};
  kc_rc rc = kc_pbkdf2_sha256(reinterpret_cast<const uint8_t*>(password.data()), password.size(), b + 13, 16,
                              iterations, key.data(), key.size());
  if (rc == KC_OK)
    rc = kc_aead_decrypt(static_cast<kc_suite>(b[8]), key.data(), b + 29, b, kHeaderSize, b + kHeaderSize, n,
                         reinterpret_cast<uint8_t*>(out.data()), b + kHeaderSize + n);
  kc_secure_zero(key.data(), key.size());
  if (rc != KC_OK) return std::nullopt;
  return out;
}

std::string sha256Hex(std::string_view data) {
  std::array<uint8_t, 32> h{};
  if (kc_sha256(reinterpret_cast<const uint8_t*>(data.data()), data.size(), h.data()) != KC_OK)
    throw std::runtime_error(std::string("SHA-256 을 계산하지 못했다: ") + kc_last_error());
  return nvr::hexEncode(h);
}

}  // namespace nvr::server::app::diag
