#include "onvif/probe.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <optional>
#include <tuple>

#include "nvrcore/time.h"
#include "onvif/parsers.h"
#include "onvif/soap.h"
#include "onvif/xml.h"
#include "rtsp/rtsp_client.h"

#include <asio/io_context.hpp>

namespace nvr::server::onvif {

using nlohmann::json;

namespace {

constexpr const char* kStepNames[] = {"time", "device",  "services", "media", "encoder_options",
                                      "ptz",  "imaging", "events",   "io",    "recording"};

bool iequal(const std::string& a, const std::string& b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
           return std::tolower(x) == std::tolower(y);
         });
}

std::string esc(const std::string& s) { return xmlEscape(s); }

class Prober {
 public:
  Prober(const ProbeTarget& t, const ProgressFn& progress)
      : t_(t), progress_(progress), soap_(t.username, t.password), device_url_(t.device_url) {
    soap_.setSecurity(t.security);
    json steps = json::array();
    for (int i = 0; i < 10; ++i) steps.push_back({{"step", i + 1}, {"name", kStepNames[i]}, {"status", "pending"}});
    prog_ = {{"state", "running"}, {"steps", steps}};
  }

  json run();

 private:
  void mark(int step, const std::string& status, const std::string& error = {}) {
    auto& s = prog_["steps"][step - 1];
    s["status"] = status;
    if (!error.empty()) s["error"] = error;
    // 걸린 ms(U-054 K6) — running 으로 시작한 단계만. 부르지 않고 끝낸 단계(skipped · 앞 단계 때문에 failed)는 없다.
    const int64_t now = nvr::monotonicUs();
    if (status == "running")
      started_[step - 1] = now;
    else if (started_[step - 1] > 0)
      s["ms"] = (now - started_[step - 1]) / 1000;
    if (progress_) progress_(prog_);
  }
  bool failed(int step) const { return prog_["steps"][step - 1]["status"] == "failed"; }
  std::string url(const char* key) const {
    return services_.contains(key) ? services_[key].get<std::string>() : std::string();
  }
  SoapResult call(const std::string& u, const std::string& body) { return soap_.call(u, body); }

  // 카메라가 알린 주소를 검사한다(R15). 호스트가 우리가 닿은 device_service 의 호스트와 다르면(NAT · 다른 망 주소 ·
  // 가로챈 응답) 조용히 고쳐 쓰지 않고 거부한다 — uri_rejected 에 남기고 nullopt. 호스트가 같고 카메라가 스스로 알린
  // device 주소와 host:port 가 같은 주소(같은 HTTP 서버의 서비스 · 스냅샷)는 포트를 우리가 닿은 포트로 바꾼다.
  std::optional<std::string> checkOnDevice(const std::string& url, const std::string& kind) {
    auto u = parseUrl(url);
    if (!u || !iequal(u->host, dev_.host)) {
      out_["uri_rejected"].push_back({{"kind", kind}, {"uri", url}});
      return std::nullopt;
    }
    if (self_ && u->port == self_->port && u->scheme == dev_.scheme) u->port = dev_.port;
    return urlString(*u);
  }
  bool identityBeforeAuth();
  bool identityAfterAuth();
  void identityMismatch(const std::string& field, const std::string& expected, const std::string& got) {
    out_["identity_mismatch"] = {{"field", field}, {"expected", expected}, {"got", got}};
  }

  void stepTime();
  bool stepDevice();
  void stepServices();
  void stepMedia();
  void stepEncoderOptions();
  void stepPtz();
  void stepImaging();
  void stepEvents();
  void stepIo();
  void stepRecording();
  std::optional<std::string> rtspAuthScheme(const std::string& uri);

  const ProbeTarget& t_;
  const ProgressFn& progress_;
  SoapClient soap_;
  std::string device_url_;  // 처음엔 t_.device_url, 카메라가 https device 주소를 알리면 그것(V10)
  Url dev_;
  std::optional<Url> self_;  // 카메라가 GetServices · GetCapabilities 로 알린 자기 device 주소
  json prog_;
  int64_t started_[10] = {};  // 단계마다 running 이 된 단조 시각(µs, 0 = 부르지 않음)
  json out_ = json::object();
  json caps_ = json::object();
  json services_ = json::object();
  std::vector<std::string> scopes_;
  std::vector<ProfileInfo> profiles_;
  bool media2_ = false;
  std::string record_token_, video_source_;
  std::string date_time_type_;
};

void Prober::stepTime() {
  mark(1, "running");
  // 인증 없이 부른다 — 시각이 맞지 않으면 WS-Security Created 가 거절되므로 이것부터 알아야 한다.
  auto r = soap_.call(t_.device_url, "<tds:GetSystemDateAndTime/>", false);
  auto cam = r.ok ? parseSystemDateAndTime(r.body) : std::nullopt;
  int64_t offset = 0;
  if (cam) offset = (*cam - nvr::nowUs()) / 1000;
  soap_.setTimeOffsetMs(offset);
  out_["time_offset_ms"] = offset;
  if (r.ok) date_time_type_ = parseDateTimeSettings(r.body).type;
  if (cam)
    mark(1, "ok");
  else
    mark(1, "failed", r.ok ? "UTCDateTime 이 없다" : r.error);
}

bool Prober::stepDevice() {
  mark(2, "running");
  auto r = call(t_.device_url, "<tds:GetDeviceInformation/>");
  auto info = r.ok ? parseDeviceInformation(r.body) : std::nullopt;
  if (!info) {
    mark(2, "failed", r.ok ? "GetDeviceInformation 응답을 해석하지 못했다" : r.error);
    // 자격 증명이 거절됐으면 나머지 단계도 같은 계정으로 거절된다 — 더 부르면 카메라 계정이 잠긴다(조사 한 번 자격 증명 ≤ 2:
    // WS-Security 1 + HTTP Digest 1, R5.2). 연결조차 안 되면 마찬가지로 멈춘다.
    if (!r.ok && authRejected(r)) {
      out_["auth_failed"] = true;
      return false;
    }
    return r.http_status != 0;
  }
  out_["vendor"] = info->manufacturer;
  out_["model"] = info->model;
  out_["firmware"] = info->firmware;
  out_["serial"] = info->serial;
  out_["hardware_id"] = info->hardware_id;

  json dev = json::object();
  if (auto h = call(t_.device_url, "<tds:GetHostname/>"); h.ok) dev["hostname"] = parseHostname(h.body).value_or("");
  json nics = json::array();
  if (auto n = call(t_.device_url, "<tds:GetNetworkInterfaces/>"); n.ok) nics = parseNetworkInterfaces(n.body);
  dev["network_interfaces"] = nics;
  // 켜진 인터페이스의 MAC 을 먼저, 없으면 처음 보이는 MAC
  std::string mac;
  for (const auto& ni : nics) {
    std::string m = ni.value("mac", "");
    if (m.empty()) continue;
    if (mac.empty()) mac = m;
    if (ni.value("enabled", false)) {
      mac = m;
      break;
    }
  }
  std::transform(mac.begin(), mac.end(), mac.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  out_["mac"] = mac;
  if (auto s = call(t_.device_url, "<tds:GetScopes/>"); s.ok) scopes_ = parseScopes(s.body);
  dev["scopes"] = scopes_;
  if (!date_time_type_.empty()) dev["date_time_type"] = date_time_type_;  // NTP · Manual(S9-04 시각 권고)
  caps_["device"] = dev;
  mark(2, "ok");
  return true;
}

void Prober::stepServices() {
  mark(3, "running");
  std::optional<ServicesInfo> info;
  std::string error;
  auto r = call(t_.device_url, "<tds:GetServices><tds:IncludeCapability>true</tds:IncludeCapability></tds:GetServices>");
  if (r.ok) info = parseServices(r.body);
  if (!info) {
    error = r.error;
    auto c = call(t_.device_url, "<tds:GetCapabilities><tds:Category>All</tds:Category></tds:GetCapabilities>");
    if (c.ok) info = parseCapabilities(c.body);
    if (!info && !c.error.empty()) error = c.error;
  }
  if (info) {
    if (info->urls.contains("device"))
      if (auto s = parseUrl(info->urls["device"].get<std::string>()); s && iequal(s->host, dev_.host)) self_ = s;
    for (auto& [k, v] : info->urls.items())
      if (auto u = checkOnDevice(v.get<std::string>(), "xaddr." + k)) services_[k] = *u;
    if (out_.contains("uri_rejected"))
      error = "host_mismatch: 카메라가 알린 서비스 주소의 호스트가 등록한 카메라 호스트와 달라 쓰지 않았다";
    caps_["services"] = {{"versions", info->versions}, {"capabilities", info->capabilities}};
    // 평문으로 닿았는데 카메라가 https device 주소를 알렸다 — 그 뒤로는 https 로 부른다(카메라 구간 암호화, V10).
    if (self_ && self_->scheme == "https" && dev_.scheme != "https" && services_.contains("device")) {
      device_url_ = services_["device"].get<std::string>();
      out_["onvif_url"] = device_url_;
    }
  }
  services_["device"] = device_url_;
  out_["services"] = services_;
  // PullPoint 지원 · 슬롯 수(R5.4). 못 얻으면 키를 두지 않는다 — 구독기는 ws_pullpoint 가 true 인 카메라만 구독한다.
  if (!url("events").empty())
    if (auto e = call(url("events"), "<tev:GetServiceCapabilities/>"); e.ok)
      if (auto ec = parseEventServiceCapabilities(e.body)) caps_["events"] = *ec;

  std::vector<std::string> found = profilesFromScopes(scopes_), est = estimateProfiles(services_), profiles;
  for (const char* p : {"S", "T", "G", "M"})
    if (std::count(found.begin(), found.end(), p) || std::count(est.begin(), est.end(), p)) profiles.push_back(p);
  out_["onvif_profiles"] = profiles;
  if (info && !out_.contains("uri_rejected"))
    mark(3, "ok");
  else
    mark(3, "failed", error.empty() ? "서비스 목록을 해석하지 못했다" : error);
}

void Prober::stepMedia() {
  mark(4, "running");
  std::string error;
  // Media2 를 먼저, 없거나 실패하면 Media1(서비스 목록을 못 얻었으면 device_service 주소로 시도)
  if (!url("media2").empty()) {
    auto r = call(url("media2"), "<tr2:GetProfiles><tr2:Type>All</tr2:Type></tr2:GetProfiles>");
    auto p = r.ok ? parseMedia2Profiles(r.body) : std::nullopt;
    if (p && !p->empty()) {
      profiles_ = std::move(*p);
      media2_ = true;
    } else {
      error = r.ok ? "Media2 프로파일이 없다" : r.error;
    }
  }
  std::string media = media2_ ? url("media2") : !url("media").empty() ? url("media") : device_url_;
  if (!media2_) {
    auto r = call(media, "<trt:GetProfiles/>");
    auto p = r.ok ? parseMedia1Profiles(r.body) : std::nullopt;
    if (p) profiles_ = std::move(*p);
    if (!p || p->empty()) error = r.ok ? "Media1 프로파일이 없다" : r.error;
  }

  json list = json::array();
  int with_uri = 0;
  for (auto& pi : profiles_) {
    auto& m = pi.profile;
    std::string tok = esc(m.token);
    auto s = media2_ ? call(media, "<tr2:GetStreamUri><tr2:Protocol>RTSP</tr2:Protocol><tr2:ProfileToken>" + tok +
                                       "</tr2:ProfileToken></tr2:GetStreamUri>")
                     : call(media,
                            "<trt:GetStreamUri><trt:StreamSetup><tt:Stream>RTP-Unicast</tt:Stream><tt:Transport>"
                            "<tt:Protocol>RTSP</tt:Protocol></tt:Transport></trt:StreamSetup><trt:ProfileToken>" +
                                tok + "</trt:ProfileToken></trt:GetStreamUri>");
    if (auto u = s.ok ? parseMediaUri(s.body) : std::nullopt; u && !u->empty()) {
      if (auto ok = checkOnDevice(*u, "stream_uri")) {
        m.rtsp_uri = *ok;
        ++with_uri;
      } else if (error.empty()) {
        error = "host_mismatch: GetStreamUri(" + m.token + ") 의 호스트가 등록한 카메라 호스트와 다르다";
      }
    } else if (error.empty()) {
      error = "GetStreamUri(" + m.token + "): " + s.error;
    }
    auto snap = call(media, media2_ ? "<tr2:GetSnapshotUri><tr2:ProfileToken>" + tok + "</tr2:ProfileToken></tr2:GetSnapshotUri>"
                                    : "<trt:GetSnapshotUri><trt:ProfileToken>" + tok + "</trt:ProfileToken></trt:GetSnapshotUri>");
    if (auto u = snap.ok ? parseMediaUri(snap.body) : std::nullopt; u && !u->empty())
      if (auto ok = checkOnDevice(*u, "snapshot_uri")) m.snapshot_uri = *ok;
    list.push_back(m);
  }
  std::vector<nvr::dto::MediaProfile> plain;
  for (const auto& pi : profiles_) plain.push_back(pi.profile);
  auto [rec, live] = selectProfiles(plain);
  record_token_ = rec;
  for (const auto& pi : profiles_)
    if (pi.profile.token == rec) video_source_ = pi.video_source_token;
  out_["media_profiles"] = list;
  out_["record_profile"] = rec;
  out_["live_profile"] = live;
  caps_["media"] = {{"api", media2_ ? "media2" : "media"}};
  for (const auto& pi : profiles_)
    if (pi.profile.token == rec && !pi.profile.rtsp_uri.empty())
      if (auto scheme = rtspAuthScheme(pi.profile.rtsp_uri)) {
        out_["rtsp_auth"] = *scheme;
        out_["basic_only"] = *scheme == "basic";
      }
  if (with_uri > 0)
    mark(4, "ok");
  else
    mark(4, "failed", error.empty() ? "RTSP 주소를 얻지 못했다" : error);
}

void Prober::stepEncoderOptions() {
  if (record_token_.empty()) return mark(5, "skipped");
  mark(5, "running");
  std::string tok = esc(record_token_);
  auto r = media2_ ? call(url("media2"), "<tr2:GetVideoEncoderConfigurationOptions><tr2:ProfileToken>" + tok +
                                             "</tr2:ProfileToken></tr2:GetVideoEncoderConfigurationOptions>")
                   : call(url("media").empty() ? device_url_ : url("media"),
                          "<trt:GetVideoEncoderConfigurationOptions><trt:ProfileToken>" + tok +
                              "</trt:ProfileToken></trt:GetVideoEncoderConfigurationOptions>");
  caps_["encoder_options"] = r.ok ? parseVideoEncoderOptions(r.body) : json::array();
  if (r.ok)
    mark(5, "ok");
  else
    mark(5, "failed", r.error);
}

void Prober::stepPtz() {
  json ptz = {{"supported", false}};
  if (url("ptz").empty()) {
    caps_["ptz"] = ptz;
    return mark(6, "skipped");
  }
  mark(6, "running");
  auto n = call(url("ptz"), "<tptz:GetNodes/>");
  if (n.ok) {
    ptz["nodes"] = parsePtzNodes(n.body);
    ptz["supported"] = !ptz["nodes"].empty();
  }
  if (auto c = call(url("ptz"), "<tptz:GetConfigurations/>"); c.ok) ptz["configurations"] = parsePtzConfigurations(c.body);
  if (!record_token_.empty())
    if (auto p = call(url("ptz"), "<tptz:GetPresets><tptz:ProfileToken>" + esc(record_token_) +
                                      "</tptz:ProfileToken></tptz:GetPresets>");
        p.ok)
      ptz["presets"] = parsePtzPresets(p.body);
  caps_["ptz"] = ptz;
  if (n.ok)
    mark(6, "ok");
  else
    mark(6, "failed", n.error);
}

void Prober::stepImaging() {
  if (url("imaging").empty() || video_source_.empty()) return mark(7, "skipped");
  mark(7, "running");
  std::string tok = "<timg:VideoSourceToken>" + esc(video_source_) + "</timg:VideoSourceToken>";
  json img = {{"video_source", video_source_}};
  auto o = call(url("imaging"), "<timg:GetOptions>" + tok + "</timg:GetOptions>");
  if (auto j = o.ok ? parseImagingOptions(o.body) : std::nullopt) img["options"] = *j;
  auto s = call(url("imaging"), "<timg:GetImagingSettings>" + tok + "</timg:GetImagingSettings>");
  if (auto j = s.ok ? parseImagingSettings(s.body) : std::nullopt) img["settings"] = *j;
  caps_["imaging"] = img;
  if (img.contains("options"))
    mark(7, "ok");
  else
    mark(7, "failed", o.ok ? "ImagingOptions 가 없다" : o.error);
}

void Prober::stepEvents() {
  if (url("events").empty()) return mark(8, "skipped");
  mark(8, "running");
  auto r = call(url("events"), "<tev:GetEventProperties/>");
  auto topics = r.ok ? parseEventTopics(r.body) : std::nullopt;
  if (!topics) return mark(8, "failed", r.ok ? "TopicSet 을 해석하지 못했다" : r.error);
  auto any = [&](std::initializer_list<const char*> keys) {
    for (const auto& t : *topics)
      for (const char* k : keys)
        if (t.find(k) != std::string::npos) return true;
    return false;
  };
  // 3단계가 넣은 ws_pullpoint · max_pullpoints 는 둔다.
  caps_["events"].update({{"topics", *topics},
                          {"motion", any({"Motion"})},
                          {"tamper", any({"Tamper"})},
                          {"io", any({"DigitalInput", "Relay", "IO/"})},
                          {"analytics", any({"RuleEngine/", "Analytics"})}});
  mark(8, "ok");
}

void Prober::stepIo() {
  if (url("deviceio").empty()) return mark(9, "skipped");
  mark(9, "running");
  std::string u = url("deviceio");
  json io = json::object();
  bool any_ok = false;
  std::string error;
  auto get = [&](const char* body) {
    auto r = call(u, body);
    any_ok |= r.ok;
    if (!r.ok && error.empty()) error = r.error;
    return r;
  };
  auto v = get("<tmd:GetVideoSources/>");
  io["video_sources"] = v.ok ? parseIoTokens(v.body) : std::vector<std::string>{};
  auto d = get("<tmd:GetDigitalInputs/>");
  io["digital_inputs"] = d.ok ? parseDigitalInputs(d.body) : json::array();
  auto o = get("<tmd:GetRelayOutputs/>");
  io["relay_outputs"] = o.ok ? parseRelayOutputs(o.body) : json::array();
  auto a = get("<tmd:GetAudioSources/>");
  auto audio = a.ok ? parseIoTokens(a.body) : std::vector<std::string>{};
  caps_["io"] = io;
  caps_["audio"] = {{"sources", audio}, {"supported", !audio.empty()}};
  if (any_ok)
    mark(9, "ok");
  else
    mark(9, "failed", error);
}

void Prober::stepRecording() {
  // 10단계는 호출 없이 서비스 유무로 판단한다(Profile G 엣지 녹화 백필 가능 여부).
  if (failed(3)) return mark(10, "skipped");  // 서비스 목록을 못 얻었으면 유무를 알 수 없다
  mark(10, "running");  // 판단한 단계도 steps[].ms 를 싣는다(U-054 K6)
  bool rec = !url("recording").empty(), search = !url("search").empty(), replay = !url("replay").empty();
  caps_["recording"] = {{"recording", rec}, {"search", search}, {"replay", replay}, {"edge_backfill", rec && search && replay}};
  mark(10, "ok");
}

// 인증 없는 EPR(유니캐스트 WS-Discovery)을 저장값과 대조한다. 답이 없으면 대조하지 않는다.
bool Prober::identityBeforeAuth() {
  if (t_.expected.endpoint_ref.empty() || !t_.lookup_epr) return true;
  auto epr = t_.lookup_epr();
  if (!epr || *epr == t_.expected.endpoint_ref) return true;
  identityMismatch("endpoint_ref", t_.expected.endpoint_ref, *epr);
  return false;
}

// 인증 뒤(GetDeviceInformation · GetNetworkInterfaces) 시리얼 · HW ID · MAC 을 저장값과 대조한다.
bool Prober::identityAfterAuth() {
  const std::pair<const char*, const std::string*> fields[] = {
      {"serial", &t_.expected.serial}, {"hardware_id", &t_.expected.hardware_id}, {"mac", &t_.expected.mac}};
  for (const auto& [key, want] : fields) {
    const std::string got = out_.value(key, "");
    if (want->empty() || got.empty() || iequal(*want, got)) continue;  // 대소문자는 같다고 본다(MAC)
    identityMismatch(key, *want, got);
    return false;
  }
  return true;
}

// 녹화 프로파일 RTSP 주소에 자격 증명 없이 DESCRIBE 해 카메라가 내놓는 인증 방식을 본다(U-054 K6 · E2E-S9-01):
// Digest 가 있으면 "digest", Basic 뿐이면 "basic", 인증 없이 받으면 "none". 자격 증명을 싣지 않으므로 카메라 계정 잠금 횟수에
// 들지 않는다. 닿지 못하거나 5초 안에 답이 없으면 nullopt. 주소는 checkOnDevice 를 거친 것(등록 호스트)만 온다.
std::optional<std::string> Prober::rtspAuthScheme(const std::string& uri) {
  asio::io_context io;
  rtsp::RtspOptions o;
  o.url = uri;
  o.tls = t_.security.tls;
  o.require_tls = t_.security.certified;  // 인증 구성은 평문 rtsp:// 에 연결하지 않는다(V10)
  o.check_address = t_.security.check_address;
  o.connect_timeout_ms = 3000;
  std::optional<std::string> scheme;
  rtsp::RtspClient c(io, o);
  c.on_challenge = [&](const std::vector<rtsp::Challenge>& offered) {
    bool digest = false, basic = false;
    for (const auto& ch : offered) {
      digest = digest || ch.scheme == "digest";
      basic = basic || ch.scheme == "basic";
    }
    // 401 인데 Basic · Digest 가 아닌 방식만(파서가 버려 비어 있다) — 받을 수 없는 인증(리뷰 7254 MINOR)
    scheme = digest ? "digest" : basic ? "basic" : "other";
    io.stop();
  };
  c.on_stage = [&](const rtsp::StageEvent& e) {
    if (e.stage == rtsp::Stage::Describe && e.ok && e.detail != "AUTH_CHALLENGE") {
      scheme = "none";  // 인증 없이 SDP 를 받았다
      io.stop();
    }
  };
  c.on_closed = [&](const std::string&, const std::string&) { io.stop(); };
  c.start();
  io.run_for(std::chrono::seconds(5));
  c.stop();
  return scheme;
}

json Prober::run() {
  const int64_t started = nvr::monotonicUs();
  auto d = parseUrl(t_.device_url);
  if (d) dev_ = *d;
  stepTime();
  std::string stop;  // 나머지 단계를 부르지 않는 까닭
  if (!d)
    stop = "device_url 이 잘못됐다";
  else if (!identityBeforeAuth())
    stop = "identity_mismatch: 장치 EPR 이 저장값과 달라 자격 증명을 보내지 않았다";
  else if (!stepDevice())
    stop = out_.value("auth_failed", false) ? "auth_failed: 카메라가 자격 증명을 거절해 조사를 멈췄다(계정 잠금 방지)"
                                            : "장치에 연결하지 못했다";
  else if (!identityAfterAuth())
    stop = "identity_mismatch: 장치 지문(시리얼 · HW ID · MAC)이 저장값과 달라 조사를 멈췄다";
  if (!stop.empty()) {
    for (int i = 2; i <= 10; ++i)
      if (prog_["steps"][i - 1]["status"] == "pending") mark(i, "failed", stop);
  } else {
    stepServices();
    stepMedia();
    stepEncoderOptions();
    stepPtz();
    stepImaging();
    stepEvents();
    stepIo();
    stepRecording();
  }
  bool any_failed = false;
  for (int i = 1; i <= 10; ++i) any_failed |= failed(i);
  std::string state = failed(4) ? "failed" : any_failed ? "partial" : "ok";
  out_["capabilities"] = caps_;
  out_["probe_state"] = state;
  out_["probed_us"] = nvr::nowUs();
  out_["steps"] = prog_["steps"];
  out_["elapsed_ms"] = (nvr::monotonicUs() - started) / 1000;
  prog_["state"] = "done";
  prog_["probe_state"] = state;
  if (progress_) progress_(prog_);
  return out_;
}

}  // namespace

json probeDevice(const ProbeTarget& target, const ProgressFn& progress) { return Prober(target, progress).run(); }

namespace {

// 카메라 쓰기 실패의 사유 코드(카메라 응답 글은 싣지 않는다)
std::string failureKind(const SoapResult& r) {
  const bool auth = r.http_status == 401 || (r.fault && r.fault->subcode.find("NotAuthorized") != std::string::npos);
  return r.http_status == 0 ? "unreachable" : auth ? "auth" : "rejected";
}

constexpr std::string_view kSchemaNs = "http://www.onvif.org/ver10/schema";

// 요소 접두사가 가리키는 네임스페이스(조상의 xmlns 선언)
std::string nsUri(pugi::xml_node n) {
  const std::string q = n.name();
  const auto c = q.find(':');
  const std::string decl = c == std::string::npos ? "xmlns" : "xmlns:" + q.substr(0, c);
  for (auto p = n; p; p = p.parent())
    if (auto a = p.attribute(decl.c_str())) return a.value();
  return {};
}

// 카메라가 준 설정 요소를 우리 봉투의 접두사로 다시 쓴다 — ONVIF 스키마는 tt, 그 밖의 네임스페이스는 원래 접두사에
// 그 요소에서 선언을 붙인다(카메라마다 접두사가 달라 응답을 그대로 옮기면 우리 봉투에서 풀리지 않는다).
void writeElement(pugi::xml_node n, const std::string& name, std::string& out) {
  out += "<" + name;
  for (auto a : n.attributes()) {
    const std::string an = a.name();
    if (an == "xmlns" || an.rfind("xmlns:", 0) == 0) continue;
    out += " " + an + "=\"" + xmlEscape(a.value()) + "\"";
  }
  const std::string uri = nsUri(n);
  if (name == n.name() && !uri.empty() && uri != kSchemaNs) {
    const auto c = name.find(':');
    out += (c == std::string::npos ? std::string(" xmlns") : " xmlns:" + name.substr(0, c)) + "=\"" + xmlEscape(uri) + "\"";
  }
  out += ">";
  for (auto c : n.children()) {
    if (c.type() == pugi::node_element)
      writeElement(c, nsUri(c) == kSchemaNs ? "tt:" + std::string(xml::localName(c.name())) : std::string(c.name()), out);
    else if (c.type() == pugi::node_pcdata || c.type() == pugi::node_cdata)
      out += xmlEscape(c.value());
  }
  out += "</" + name + ">";
}

}  // namespace

std::string setCameraGov(const ProbeTarget& t, const std::string& profile, int gov) {
  SoapClient soap(t.username, t.password);
  soap.setSecurity(t.security);
  if (auto r = soap.call(t.device_url, "<tds:GetSystemDateAndTime/>", false); r.ok)
    if (auto cam = parseSystemDateAndTime(r.body)) soap.setTimeOffsetMs((*cam - nvr::nowUs()) / 1000);
  // 미디어 서비스 주소 — 카메라가 알린 주소 가운데 우리가 닿은 호스트와 같은 것만(R15, 자격 증명이 다른 호스트로 가지 않게)
  std::optional<ServicesInfo> info;
  auto services = soap.call(t.device_url, "<tds:GetServices><tds:IncludeCapability>false</tds:IncludeCapability></tds:GetServices>");
  if (services.http_status == 0) return "unreachable";
  // 거절된 계정으로 GetCapabilities · 인코더 호출을 더 부르지 않는다(R5.2 조사 인증 상한 — 계정 잠금 방지)
  if (!services.ok && authRejected(services)) return "auth";
  if (services.ok) info = parseServices(services.body);
  if (!info)
    if (auto r = soap.call(t.device_url, "<tds:GetCapabilities><tds:Category>All</tds:Category></tds:GetCapabilities>"); r.ok)
      info = parseCapabilities(r.body);
  const auto dev = parseUrl(t.device_url);
  auto onDevice = [&](const char* key) -> std::string {
    if (!info || !info->urls.contains(key) || !info->urls[key].is_string()) return {};
    const std::string u = info->urls[key].get<std::string>();
    auto p = parseUrl(u);
    return p && dev && iequal(p->host, dev->host) ? u : std::string();
  };
  const std::string media2 = onDevice("media2");
  const std::string media = onDevice("media").empty() ? t.device_url : onDevice("media");
  const std::string tok = esc(profile), value = std::to_string(gov);
  pugi::xml_document doc;
  std::string set;
  if (!media2.empty()) {
    auto r = soap.call(media2, "<tr2:GetVideoEncoderConfigurations><tr2:ProfileToken>" + tok +
                                   "</tr2:ProfileToken></tr2:GetVideoEncoderConfigurations>");
    if (!r.ok) return failureKind(r);
    auto cfg = xml::load(doc, r.body) ? xml::find(doc, "Configurations") : pugi::xml_node();
    if (!cfg) return "rejected";
    pugi::xml_attribute a;
    for (auto x : cfg.attributes())
      if (xml::localName(x.name()) == "GovLength") a = x;
    (a ? a : cfg.append_attribute("GovLength")).set_value(value.c_str());
    writeElement(cfg, "tr2:Configuration", set);
    set = "<tr2:SetVideoEncoderConfiguration>" + set + "</tr2:SetVideoEncoderConfiguration>";
  } else {
    auto r = soap.call(media, "<trt:GetProfile><trt:ProfileToken>" + tok + "</trt:ProfileToken></trt:GetProfile>");
    if (!r.ok) return failureKind(r);
    auto cfg = xml::load(doc, r.body) ? xml::path(xml::find(doc, "Profile"), {"VideoEncoderConfiguration"}) : pugi::xml_node();
    pugi::xml_node g;
    for (const char* codec : {"H264", "H265", "MPEG4"})
      if (!g) g = xml::child(xml::child(cfg, codec), "GovLength");
    if (!g) return "rejected";
    g.text().set(value.c_str());
    writeElement(cfg, "trt:Configuration", set);
    set = "<trt:SetVideoEncoderConfiguration>" + set +
          "<trt:ForcePersistence>true</trt:ForcePersistence></trt:SetVideoEncoderConfiguration>";
  }
  auto r = soap.call(media2.empty() ? media : media2, set);
  return r.ok ? std::string() : failureKind(r);
}

NtpResult setCameraNtp(const ProbeTarget& t, const std::string& ntp_server, bool ipv4) {
  SoapClient soap(t.username, t.password);
  soap.setSecurity(t.security);
  NtpResult out;
  // 인증 없이 시각을 재어 WS-Security Created 를 맞추고, 바꾸지 않을 DaylightSavings · TimeZone 을 읽는다.
  auto measure = [&](DateTimeSettings* settings) -> std::optional<int64_t> {
    auto r = soap.call(t.device_url, "<tds:GetSystemDateAndTime/>", false);
    auto cam = r.ok ? parseSystemDateAndTime(r.body) : std::nullopt;
    if (!cam) return std::nullopt;
    if (settings) *settings = parseDateTimeSettings(r.body);
    return (*cam - nvr::nowUs()) / 1000;
  };
  DateTimeSettings now;
  if (auto offset = measure(&now)) soap.setTimeOffsetMs(*offset);
  const std::string manual = ipv4 ? "<tt:Type>IPv4</tt:Type><tt:IPv4Address>" + esc(ntp_server) + "</tt:IPv4Address>"
                                  : "<tt:Type>DNS</tt:Type><tt:DNSname>" + esc(ntp_server) + "</tt:DNSname>";
  const std::string tz = now.tz.empty() ? "" : "<tds:TimeZone><tt:TZ>" + esc(now.tz) + "</tt:TZ></tds:TimeZone>";
  const std::string calls[] = {
      "<tds:SetNTP><tds:FromDHCP>false</tds:FromDHCP><tds:NTPManual>" + manual + "</tds:NTPManual></tds:SetNTP>",
      std::string("<tds:SetSystemDateAndTime><tds:DateTimeType>NTP</tds:DateTimeType><tds:DaylightSavings>") +
          (now.daylight_savings ? "true" : "false") + "</tds:DaylightSavings>" + tz + "</tds:SetSystemDateAndTime>"};
  for (const auto& body : calls) {
    auto r = soap.call(t.device_url, body);
    if (!r.ok) {
      out.error = failureKind(r);
      return out;
    }
    if (&body != &calls[0]) continue;
    // SetNTP 를 Fault 없이 받고 무시하는 기종이 있다(real-66 의 DNS 항목) — 다시 읽어 그 서버가 없으면 not_applied 이고
    // 시각 방식은 바꾸지 않는다. 값 끝 공백 · 줄바꿈은 무시한다(xml::text).
    auto g = soap.call(t.device_url, "<tds:GetNTP/>");
    if (!g.ok && g.fault && g.fault->subcode.find("ActionNotSupported") != std::string::npos) {
      out.verified = false;  // GetNTP 미구현 — 확인 못 함(실패로 보지 않는다)
      continue;
    }
    if (!g.ok) {
      out.error = failureKind(g);
      return out;
    }
    pugi::xml_document doc;
    bool applied = false;
    if (xml::load(doc, g.body))
      for (auto m : xml::findAll(doc, "NTPManual"))
        applied = applied || xml::text(xml::child(m, ipv4 ? "IPv4Address" : "DNSname")) == ntp_server;
    if (!applied) {
      out.error = "not_applied";
      return out;
    }
  }
  DateTimeSettings after;
  out.offset_ms = measure(&after).value_or(0);
  out.date_time_type = after.type.empty() ? "NTP" : after.type;
  return out;
}

std::pair<std::string, std::string> selectProfiles(const std::vector<nvr::dto::MediaProfile>& profiles) {
  auto key = [](const nvr::dto::MediaProfile& p) {
    int codec = p.codec == "h265" ? 2 : p.codec == "h264" ? 1 : 0;
    return std::tuple(int64_t{p.width} * p.height, codec, p.fps);
  };
  // 라이브는 프레임 수 하한을 먼저 본다 — 실 카메라(TRUEN TX-P5236N20R)는 1024×768 5fps 프로파일을 함께 알려
  // 해상도만 보면 그것이 라이브로 뽑혔다. FrameRateLimit 을 모르면(0) 하한을 넘는 것으로 본다.
  auto liveKey = [&](const nvr::dto::MediaProfile& p) { return std::tuple(p.fps <= 0 || p.fps >= kMinLiveFps, key(p)); };
  const nvr::dto::MediaProfile *rec = nullptr, *live = nullptr;
  for (const auto& p : profiles) {
    if (!rec || key(p) > key(*rec)) rec = &p;
    if (p.width <= 1280 && (!live || liveKey(p) > liveKey(*live))) live = &p;
  }
  if (!rec) return {};
  return {rec->token, (live ? live : rec)->token};
}

std::string deviceServiceUrl(const std::string& host, int port) {
  bool v6 = host.find(':') != std::string::npos;
  return "http://" + (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port) + "/onvif/device_service";
}

}  // namespace nvr::server::onvif
