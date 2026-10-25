#include "onvif/probe.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <tuple>

#include "nvrcore/time.h"
#include "onvif/parsers.h"
#include "onvif/soap.h"

namespace nvr::server::onvif {

using nlohmann::json;

namespace {

constexpr const char* kStepNames[] = {"time", "device",  "services", "media", "encoder_options",
                                      "ptz",  "imaging", "events",   "io",    "recording"};

// 카메라가 알려 주는 주소에는 카메라 쪽 IP(NAT · 다른 망 주소)가 들어 있을 수 있다. host 는 우리가 실제로 닿은
// device_service 의 host 로 바꾸고, 카메라가 스스로 알린 device 주소와 host:port 가 같은 주소(같은 HTTP 서버의 서비스 ·
// 스냅샷)는 포트도 우리가 닿은 포트로 바꾼다. RTSP 처럼 다른 포트는 그대로 둔다.
std::string onDevice(const std::string& url, const Url& dev, const std::optional<Url>& self) {
  auto u = parseUrl(url);
  if (!u) return url;
  if (self && u->host == self->host && u->port == self->port) u->port = dev.port;
  u->host = dev.host;
  return urlString(*u);
}

std::string esc(const std::string& s) { return xmlEscape(s); }

class Prober {
 public:
  Prober(const ProbeTarget& t, const ProgressFn& progress)
      : t_(t), progress_(progress), soap_(t.username, t.password) {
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
    if (progress_) progress_(prog_);
  }
  bool failed(int step) const { return prog_["steps"][step - 1]["status"] == "failed"; }
  std::string url(const char* key) const {
    return services_.contains(key) ? services_[key].get<std::string>() : std::string();
  }
  SoapResult call(const std::string& u, const std::string& body) { return soap_.call(u, body); }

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

  const ProbeTarget& t_;
  const ProgressFn& progress_;
  SoapClient soap_;
  Url dev_;
  std::optional<Url> self_;  // 카메라가 GetServices · GetCapabilities 로 알린 자기 device 주소
  json prog_;
  json out_ = json::object();
  json caps_ = json::object();
  json services_ = json::object();
  std::vector<std::string> scopes_;
  std::vector<ProfileInfo> profiles_;
  bool media2_ = false;
  std::string record_token_, video_source_, video_source_config_;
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
    return r.http_status != 0;  // 연결조차 안 되면 나머지 단계는 부르지 않는다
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
    if (info->urls.contains("device")) self_ = parseUrl(info->urls["device"].get<std::string>());
    for (auto& [k, v] : info->urls.items()) services_[k] = onDevice(v.get<std::string>(), dev_, self_);
    caps_["services"] = {{"versions", info->versions}, {"capabilities", info->capabilities}};
  }
  services_["device"] = t_.device_url;
  out_["services"] = services_;
  // PullPoint 지원 · 슬롯 수(R5.4). 못 얻으면 키를 두지 않는다 — 구독기는 ws_pullpoint 가 true 인 카메라만 구독한다.
  if (!url("events").empty())
    if (auto e = call(url("events"), "<tev:GetServiceCapabilities/>"); e.ok)
      if (auto ec = parseEventServiceCapabilities(e.body)) caps_["events"] = *ec;

  std::vector<std::string> found = profilesFromScopes(scopes_), est = estimateProfiles(services_), profiles;
  for (const char* p : {"S", "T", "G", "M"})
    if (std::count(found.begin(), found.end(), p) || std::count(est.begin(), est.end(), p)) profiles.push_back(p);
  out_["onvif_profiles"] = profiles;
  if (info)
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
  std::string media = media2_ ? url("media2") : !url("media").empty() ? url("media") : t_.device_url;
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
      m.rtsp_uri = onDevice(*u, dev_, self_);
      ++with_uri;
    } else if (error.empty()) {
      error = "GetStreamUri(" + m.token + "): " + s.error;
    }
    auto snap = call(media, media2_ ? "<tr2:GetSnapshotUri><tr2:ProfileToken>" + tok + "</tr2:ProfileToken></tr2:GetSnapshotUri>"
                                    : "<trt:GetSnapshotUri><trt:ProfileToken>" + tok + "</trt:ProfileToken></trt:GetSnapshotUri>");
    if (auto u = snap.ok ? parseMediaUri(snap.body) : std::nullopt; u && !u->empty()) m.snapshot_uri = onDevice(*u, dev_, self_);
    list.push_back(m);
  }
  std::vector<nvr::dto::MediaProfile> plain;
  for (const auto& pi : profiles_) plain.push_back(pi.profile);
  auto [rec, live] = selectProfiles(plain);
  record_token_ = rec;
  for (const auto& pi : profiles_)
    if (pi.profile.token == rec) {
      video_source_ = pi.video_source_token;
      video_source_config_ = pi.video_source_config_token;
    }
  out_["media_profiles"] = list;
  out_["record_profile"] = rec;
  out_["live_profile"] = live;
  caps_["media"] = {{"api", media2_ ? "media2" : "media"}};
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
                   : call(url("media").empty() ? t_.device_url : url("media"),
                          "<trt:GetVideoEncoderConfigurationOptions><trt:ProfileToken>" + tok +
                              "</trt:ProfileToken></trt:GetVideoEncoderConfigurationOptions>");
  caps_["encoder_options"] = r.ok ? parseVideoEncoderOptions(r.body) : json::array();
  // 인코더 인스턴스 수는 참고용이다 — 세션 한도(R20.2)에는 쓰지 않고, 못 얻어도 5단계 결과를 바꾸지 않는다.
  if (!video_source_config_.empty()) {
    const std::string cfg = esc(video_source_config_);
    auto n = media2_ ? call(url("media2"), "<tr2:GetVideoEncoderInstances><tr2:ConfigurationToken>" + cfg +
                                               "</tr2:ConfigurationToken></tr2:GetVideoEncoderInstances>")
                     : call(url("media").empty() ? t_.device_url : url("media"),
                            "<trt:GetGuaranteedNumberOfVideoEncoderInstances><trt:ConfigurationToken>" + cfg +
                                "</trt:ConfigurationToken></trt:GetGuaranteedNumberOfVideoEncoderInstances>");
    if (auto total = n.ok ? parseVideoEncoderInstances(n.body) : std::nullopt) caps_["encoder_instances"] = *total;
  }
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
  bool rec = !url("recording").empty(), search = !url("search").empty(), replay = !url("replay").empty();
  caps_["recording"] = {{"recording", rec}, {"search", search}, {"replay", replay}, {"edge_backfill", rec && search && replay}};
  mark(10, failed(3) ? "skipped" : "ok");  // 서비스 목록을 못 얻었으면 유무를 알 수 없다
}

json Prober::run() {
  auto d = parseUrl(t_.device_url);
  if (d) dev_ = *d;
  stepTime();
  if (!d || !stepDevice()) {
    for (int i = 2; i <= 10; ++i)
      if (prog_["steps"][i - 1]["status"] == "pending") mark(i, "failed", d ? "장치에 연결하지 못했다" : "device_url 이 잘못됐다");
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
  prog_["state"] = "done";
  prog_["probe_state"] = state;
  if (progress_) progress_(prog_);
  return out_;
}

}  // namespace

json probeDevice(const ProbeTarget& target, const ProgressFn& progress) { return Prober(target, progress).run(); }

std::pair<std::string, std::string> selectProfiles(const std::vector<nvr::dto::MediaProfile>& profiles) {
  auto key = [](const nvr::dto::MediaProfile& p) {
    int codec = p.codec == "h265" ? 2 : p.codec == "h264" ? 1 : 0;
    return std::tuple(int64_t{p.width} * p.height, codec);
  };
  const nvr::dto::MediaProfile *rec = nullptr, *live = nullptr;
  for (const auto& p : profiles) {
    if (!rec || key(p) > key(*rec)) rec = &p;
    if (p.width <= 1280 && (!live || key(p) > key(*live))) live = &p;
  }
  if (!rec) return {};
  return {rec->token, (live ? live : rec)->token};
}

std::string deviceServiceUrl(const std::string& host, int port) {
  bool v6 = host.find(':') != std::string::npos;
  return "http://" + (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port) + "/onvif/device_service";
}

}  // namespace nvr::server::onvif
