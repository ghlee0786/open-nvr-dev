#include "onvif/parsers.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>

#include "onvif/xml.h"

namespace nvr::server::onvif {

using nlohmann::json;
using pugi::xml_node;

namespace {

// Body 아래 응답 요소(로컬 이름이 name 이 아니면 빈 노드)
xml_node response(const pugi::xml_document& doc, std::string_view name) {
  return xml::child(xml::find(doc, "Body"), name);
}

int toInt(const std::string& s) {
  try {
    return s.empty() ? 0 : static_cast<int>(std::stod(s));
  } catch (const std::exception&) {
    return 0;
  }
}

double toDouble(const std::string& s) {
  try {
    return s.empty() ? 0 : std::stod(s);
  } catch (const std::exception&) {
    return 0;
  }
}

json numberOrText(const std::string& s) {
  if (s.empty()) return s;
  char* end = nullptr;
  double d = std::strtod(s.c_str(), &end);
  return end && *end == 0 ? json(d) : json(s);
}

// 요소를 JSON 으로: 속성과 자식 요소를 로컬 이름 키로, 같은 이름이 여럿이면 배열. 잎은 문자열.
json toJson(xml_node n) {
  json j = json::object();
  for (auto a : n.attributes()) {
    auto name = xml::localName(a.name());
    if (std::string_view(a.name()).starts_with("xmlns")) continue;
    j[std::string(name)] = a.value();
  }
  for (auto c : n.children()) {
    if (c.type() != pugi::node_element) continue;
    std::string key(xml::localName(c.name()));
    bool leaf = !c.first_attribute() && !c.find_child([](xml_node x) { return x.type() == pugi::node_element; });
    json v = leaf ? json(xml::text(c)) : toJson(c);
    if (!j.contains(key)) {
      j[key] = std::move(v);
    } else {
      if (!j[key].is_array()) j[key] = json::array({j[key]});
      j[key].push_back(std::move(v));
    }
  }
  return j;
}

json range(xml_node n) {
  if (!n) return nullptr;
  return {{"min", toDouble(xml::text(xml::child(n, "Min")))}, {"max", toDouble(xml::text(xml::child(n, "Max")))}};
}

std::vector<std::string> texts(xml_node n, std::string_view name) {
  std::vector<std::string> out;
  for (auto c : xml::children(n, name)) out.push_back(xml::text(c));
  return out;
}

std::string codecOf(std::string enc) {
  for (auto& c : enc) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  if (enc == "H264") return "h264";
  if (enc == "H265" || enc == "HEVC") return "h265";
  if (enc == "JPEG" || enc == "MJPEG") return "mjpeg";
  for (auto& c : enc) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return enc;
}

// ONVIF 서비스 네임스페이스 → PRD R5.3 services 키
const std::map<std::string, std::string, std::less<>> kServiceKeys = {
    {"http://www.onvif.org/ver10/device/wsdl", "device"},
    {"http://www.onvif.org/ver10/media/wsdl", "media"},
    {"http://www.onvif.org/ver20/media/wsdl", "media2"},
    {"http://www.onvif.org/ver20/ptz/wsdl", "ptz"},
    {"http://www.onvif.org/ver10/events/wsdl", "events"},
    {"http://www.onvif.org/ver20/imaging/wsdl", "imaging"},
    {"http://www.onvif.org/ver10/deviceIO/wsdl", "deviceio"},
    {"http://www.onvif.org/ver10/recording/wsdl", "recording"},
    {"http://www.onvif.org/ver10/search/wsdl", "search"},
    {"http://www.onvif.org/ver10/replay/wsdl", "replay"},
    {"http://www.onvif.org/ver20/analytics/wsdl", "analytics"},
};

// GetCapabilities 의 요소 이름 → services 키
const std::map<std::string, std::string, std::less<>> kCapabilityKeys = {
    {"Analytics", "analytics"}, {"Device", "device"},       {"Events", "events"},   {"Imaging", "imaging"},
    {"Media", "media"},         {"PTZ", "ptz"},             {"DeviceIO", "deviceio"}, {"Recording", "recording"},
    {"Search", "search"},       {"Replay", "replay"},
};

ProfileInfo profileBase(xml_node p) {
  ProfileInfo info;
  info.profile.token = xml::attr(p, "token");
  info.profile.name = xml::text(xml::child(p, "Name"));
  return info;
}

void fillEncoder(nvr::dto::MediaProfile& m, xml_node enc) {
  m.codec = codecOf(xml::text(xml::child(enc, "Encoding")));
  m.width = toInt(xml::text(xml::path(enc, {"Resolution", "Width"})));
  m.height = toInt(xml::text(xml::path(enc, {"Resolution", "Height"})));
  auto rc = xml::child(enc, "RateControl");
  m.fps = toDouble(xml::text(xml::child(rc, "FrameRateLimit")));
  m.bitrate_kbps = toInt(xml::text(xml::child(rc, "BitrateLimit")));
}

}  // namespace

std::optional<int64_t> parseSystemDateAndTime(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto utc = xml::find(response(doc, "GetSystemDateAndTimeResponse"), "UTCDateTime");
  if (!utc) return std::nullopt;
  auto d = xml::child(utc, "Date"), t = xml::child(utc, "Time");
  using namespace std::chrono;
  year_month_day ymd{year(toInt(xml::text(xml::child(d, "Year")))),
                     month(static_cast<unsigned>(toInt(xml::text(xml::child(d, "Month"))))),
                     day(static_cast<unsigned>(toInt(xml::text(xml::child(d, "Day")))))};
  if (!ymd.ok()) return std::nullopt;
  auto tp = sys_days(ymd) + hours(toInt(xml::text(xml::child(t, "Hour")))) +
            minutes(toInt(xml::text(xml::child(t, "Minute")))) + seconds(toInt(xml::text(xml::child(t, "Second"))));
  return duration_cast<microseconds>(tp.time_since_epoch()).count();
}

std::optional<DeviceInfo> parseDeviceInformation(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "GetDeviceInformationResponse");
  if (!r) return std::nullopt;
  return DeviceInfo{xml::text(xml::child(r, "Manufacturer")), xml::text(xml::child(r, "Model")),
                    xml::text(xml::child(r, "FirmwareVersion")), xml::text(xml::child(r, "SerialNumber")),
                    xml::text(xml::child(r, "HardwareId"))};
}

std::optional<std::string> parseHostname(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "GetHostnameResponse");
  if (!r) return std::nullopt;
  return xml::text(xml::path(r, {"HostnameInformation", "Name"}));
}

json parseNetworkInterfaces(std::string_view text) {
  json out = json::array();
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  for (auto ni : xml::children(response(doc, "GetNetworkInterfacesResponse"), "NetworkInterfaces")) {
    auto ipv4 = xml::child(ni, "IPv4");
    auto cfg = xml::child(ipv4, "Config");
    std::string addr = xml::text(xml::path(cfg, {"Manual", "Address"}));
    if (addr.empty()) addr = xml::text(xml::path(cfg, {"FromDHCP", "Address"}));
    out.push_back({{"token", xml::attr(ni, "token")},
                   {"name", xml::text(xml::path(ni, {"Info", "Name"}))},
                   {"enabled", xml::text(xml::child(ni, "Enabled")) == "true"},
                   {"mac", xml::text(xml::path(ni, {"Info", "HwAddress"}))},
                   {"ipv4", addr}});
  }
  return out;
}

std::vector<std::string> parseScopes(std::string_view text) {
  std::vector<std::string> out;
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  for (auto s : xml::children(response(doc, "GetScopesResponse"), "Scopes"))
    out.push_back(xml::text(xml::child(s, "ScopeItem")));
  return out;
}

std::vector<std::string> profilesFromScopes(const std::vector<std::string>& scopes) {
  std::set<std::string> found;
  for (const auto& s : scopes) {
    auto p = s.find("onvif.org/Profile/");
    if (p == std::string::npos) continue;
    std::string name = s.substr(p + 18);
    if (name == "Streaming") name = "S";
    if (name == "S" || name == "T" || name == "G" || name == "M") found.insert(name);
  }
  std::vector<std::string> out;
  for (const char* k : {"S", "T", "G", "M"})
    if (found.count(k)) out.push_back(k);
  return out;
}

std::optional<ServicesInfo> parseServices(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "GetServicesResponse");
  if (!r) return std::nullopt;
  ServicesInfo info;
  for (auto s : xml::children(r, "Service")) {
    auto it = kServiceKeys.find(xml::text(xml::child(s, "Namespace")));
    if (it == kServiceKeys.end()) continue;
    const std::string& key = it->second;
    info.urls[key] = xml::text(xml::child(s, "XAddr"));
    auto ver = xml::child(s, "Version");
    if (ver)
      info.versions[key] = xml::text(xml::child(ver, "Major")) + "." + xml::text(xml::child(ver, "Minor"));
    // <tds:Capabilities><trt:Capabilities …/></tds:Capabilities> — 안쪽 요소가 서비스 기능이다.
    auto caps = xml::child(s, "Capabilities");
    if (auto inner = xml::child(caps, "Capabilities")) info.capabilities[key] = toJson(inner);
  }
  return info;
}

std::optional<ServicesInfo> parseCapabilities(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto caps = xml::child(response(doc, "GetCapabilitiesResponse"), "Capabilities");
  if (!caps) return std::nullopt;
  ServicesInfo info;
  auto add = [&](xml_node n) {
    auto it = kCapabilityKeys.find(xml::localName(n.name()));
    if (it == kCapabilityKeys.end()) return;
    std::string xaddr = xml::text(xml::child(n, "XAddr"));
    if (!xaddr.empty()) info.urls[it->second] = xaddr;
    info.capabilities[it->second] = toJson(n);
  };
  for (auto c : caps.children()) {
    if (c.type() != pugi::node_element) continue;
    if (xml::localName(c.name()) == "Extension") {
      for (auto e : c.children())
        if (e.type() == pugi::node_element) add(e);
    } else {
      add(c);
    }
  }
  return info;
}

std::vector<std::string> estimateProfiles(const json& urls) {
  auto has = [&](const char* k) { return urls.contains(k) && urls[k].is_string() && !urls[k].get<std::string>().empty(); };
  std::vector<std::string> out;
  if (has("media")) out.push_back("S");
  if (has("media2")) out.push_back("T");
  if (has("recording") && has("search") && has("replay")) out.push_back("G");
  if (has("media2") && has("analytics")) out.push_back("M");
  return out;
}

std::optional<std::vector<ProfileInfo>> parseMedia2Profiles(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "GetProfilesResponse");
  if (!r) return std::nullopt;
  std::vector<ProfileInfo> out;
  for (auto p : xml::children(r, "Profiles")) {
    auto cfg = xml::child(p, "Configurations");
    auto enc = xml::child(cfg, "VideoEncoder");
    if (!enc) continue;  // 오디오 · 메타데이터 전용 프로파일
    auto info = profileBase(p);
    fillEncoder(info.profile, enc);
    info.profile.gov = toInt(xml::attr(enc, "GovLength"));
    info.video_source_token = xml::text(xml::path(cfg, {"VideoSource", "SourceToken"}));
    info.video_source_config_token = xml::attr(xml::child(cfg, "VideoSource"), "token");
    out.push_back(std::move(info));
  }
  return out;
}

std::optional<std::vector<ProfileInfo>> parseMedia1Profiles(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "GetProfilesResponse");
  if (!r) return std::nullopt;
  std::vector<ProfileInfo> out;
  for (auto p : xml::children(r, "Profiles")) {
    auto enc = xml::child(p, "VideoEncoderConfiguration");
    if (!enc) continue;
    auto info = profileBase(p);
    fillEncoder(info.profile, enc);
    // GOP 는 코덱별 하위 요소(H264/GovLength, 확장 H265/GovLength)에 있다.
    for (const char* k : {"H264", "H265", "MPEG4"})
      if (auto c = xml::child(enc, k)) info.profile.gov = toInt(xml::text(xml::child(c, "GovLength")));
    info.video_source_token = xml::text(xml::path(p, {"VideoSourceConfiguration", "SourceToken"}));
    info.video_source_config_token = xml::attr(xml::child(p, "VideoSourceConfiguration"), "token");
    out.push_back(std::move(info));
  }
  return out;
}

std::optional<std::string> parseMediaUri(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto body = xml::find(doc, "Body");
  auto uri = xml::find(body, "Uri");
  if (!uri || xml::find(body, "Fault")) return std::nullopt;
  return xml::text(uri);
}

std::optional<int> parseVideoEncoderInstances(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  std::string total;
  if (auto r = response(doc, "GetVideoEncoderInstancesResponse"))
    total = xml::text(xml::path(r, {"Info", "Total"}));
  else if (auto r1 = response(doc, "GetGuaranteedNumberOfVideoEncoderInstancesResponse"))
    total = xml::text(xml::child(r1, "TotalNumber"));
  const int n = toInt(total);
  if (n < 1) return std::nullopt;  // 없거나 숫자가 아니다
  return n;
}

json parseVideoEncoderOptions(std::string_view text) {
  json out = json::array();
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  auto r = response(doc, "GetVideoEncoderConfigurationOptionsResponse");
  auto resolutions = [](xml_node n) {
    json a = json::array();
    for (auto res : xml::children(n, "ResolutionsAvailable"))
      a.push_back({toInt(xml::text(xml::child(res, "Width"))), toInt(xml::text(xml::child(res, "Height")))});
    return a;
  };
  auto split = [](const std::string& s) {
    std::vector<double> v;
    std::istringstream in(s);
    for (double d; in >> d;) v.push_back(d);
    return v;
  };
  for (auto opt : xml::children(r, "Options")) {
    if (auto enc = xml::child(opt, "Encoding")) {
      // Media2: 인코딩마다 Options 하나, 범위는 속성("1 400" · "25 20 15")
      json e = {{"encoding", codecOf(xml::text(enc))}, {"resolutions", resolutions(opt)}};
      auto gov = split(xml::attr(opt, "GovLengthRange"));
      if (gov.size() == 2) e["gov_min"] = gov[0], e["gov_max"] = gov[1];
      auto fps = split(xml::attr(opt, "FrameRatesSupported"));
      if (!fps.empty()) e["fps_min"] = *std::min_element(fps.begin(), fps.end()), e["fps_max"] = *std::max_element(fps.begin(), fps.end());
      if (auto br = range(xml::child(opt, "BitrateRange")); !br.is_null())
        e["bitrate_min"] = br["min"], e["bitrate_max"] = br["max"];
      std::istringstream ps(xml::attr(opt, "ProfilesSupported"));
      std::vector<std::string> profiles;
      for (std::string p; ps >> p;) profiles.push_back(p);
      e["profiles"] = profiles;
      out.push_back(std::move(e));
      continue;
    }
    // Media1: Options 하나에 코덱별 하위 요소, 비트레이트는 Extension/<코덱>/BitrateRange
    auto ext = xml::child(opt, "Extension");
    for (const char* codec : {"JPEG", "MPEG4", "H264"}) {
      auto c = xml::child(opt, codec);
      if (!c) continue;
      json e = {{"encoding", codecOf(codec)}, {"resolutions", resolutions(c)}};
      if (auto g = range(xml::child(c, "GovLengthRange")); !g.is_null()) e["gov_min"] = g["min"], e["gov_max"] = g["max"];
      if (auto f = range(xml::child(c, "FrameRateRange")); !f.is_null()) e["fps_min"] = f["min"], e["fps_max"] = f["max"];
      if (auto br = range(xml::path(ext, {codec, "BitrateRange"})); !br.is_null())
        e["bitrate_min"] = br["min"], e["bitrate_max"] = br["max"];
      e["profiles"] = texts(c, std::string(codec) + "ProfilesSupported");
      out.push_back(std::move(e));
    }
  }
  return out;
}

json parsePtzNodes(std::string_view text) {
  json out = json::array();
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  for (auto n : xml::children(response(doc, "GetNodesResponse"), "PTZNode")) {
    std::vector<std::string> spaces;
    for (auto s : xml::child(n, "SupportedPTZSpaces").children()) {
      std::string name(xml::localName(s.name()));
      if (s.type() == pugi::node_element && std::find(spaces.begin(), spaces.end(), name) == spaces.end())
        spaces.push_back(name);
    }
    out.push_back({{"token", xml::attr(n, "token")},
                   {"name", xml::text(xml::child(n, "Name"))},
                   {"spaces", spaces},
                   {"max_presets", toInt(xml::text(xml::child(n, "MaximumNumberOfPresets")))},
                   {"home_supported", xml::text(xml::child(n, "HomeSupported")) == "true"}});
  }
  return out;
}

json parsePtzConfigurations(std::string_view text) {
  json out = json::array();
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  for (auto c : xml::children(response(doc, "GetConfigurationsResponse"), "PTZConfiguration"))
    out.push_back({{"token", xml::attr(c, "token")},
                   {"name", xml::text(xml::child(c, "Name"))},
                   {"node_token", xml::text(xml::child(c, "NodeToken"))}});
  return out;
}

json parsePtzPresets(std::string_view text) {
  json out = json::array();
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  for (auto p : xml::children(response(doc, "GetPresetsResponse"), "Preset"))
    out.push_back({{"token", xml::attr(p, "token")}, {"name", xml::text(xml::child(p, "Name"))}});
  return out;
}

std::optional<json> parseImagingOptions(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto o = xml::child(response(doc, "GetOptionsResponse"), "ImagingOptions");
  if (!o) return std::nullopt;
  json j = json::object();
  for (auto [key, name] : {std::pair{"brightness", "Brightness"}, {"color_saturation", "ColorSaturation"},
                           {"contrast", "Contrast"}, {"sharpness", "Sharpness"}})
    if (auto r = range(xml::child(o, name)); !r.is_null()) j[key] = r;
  j["ir_cut_modes"] = texts(o, "IrCutFilterModes");
  auto wdr = xml::child(o, "WideDynamicRange");
  j["wdr_modes"] = texts(wdr, "Mode");
  if (auto r = range(xml::child(wdr, "Level")); !r.is_null()) j["wdr_level"] = r;
  j["backlight_modes"] = texts(xml::child(o, "BacklightCompensation"), "Mode");
  return j;
}

std::optional<json> parseImagingSettings(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto s = xml::child(response(doc, "GetImagingSettingsResponse"), "ImagingSettings");
  if (!s) return std::nullopt;
  json j = json::object();
  for (auto [key, name] : {std::pair{"brightness", "Brightness"}, {"color_saturation", "ColorSaturation"},
                           {"contrast", "Contrast"}, {"sharpness", "Sharpness"}})
    if (auto c = xml::child(s, name)) j[key] = numberOrText(xml::text(c));
  if (auto c = xml::child(s, "IrCutFilter")) j["ir_cut"] = xml::text(c);
  if (auto w = xml::child(s, "WideDynamicRange")) {
    j["wdr_mode"] = xml::text(xml::child(w, "Mode"));
    if (auto l = xml::child(w, "Level")) j["wdr_level"] = numberOrText(xml::text(l));
  }
  if (auto b = xml::child(s, "BacklightCompensation")) j["backlight"] = xml::text(xml::child(b, "Mode"));
  return j;
}

std::optional<std::vector<std::string>> parseEventTopics(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "GetEventPropertiesResponse");
  if (!r) return std::nullopt;
  std::vector<std::string> out;
  // 토픽 트리: wstop:topic="true" 이거나 MessageDescription 을 가진 요소가 토픽이다.
  auto walk = [&](auto&& self, xml_node n, const std::string& prefix) -> void {
    for (auto c : n.children()) {
      if (c.type() != pugi::node_element) continue;
      std::string name(xml::localName(c.name()));
      if (name == "MessageDescription") continue;
      std::string p = prefix.empty() ? name : prefix + "/" + name;
      if (xml::attr(c, "topic") == "true" || xml::child(c, "MessageDescription")) out.push_back(p);
      self(self, c, p);
    }
  };
  walk(walk, xml::child(r, "TopicSet"), "");
  return out;
}

namespace {

// xs:dateTime("2026-10-25T08:15:30Z" · 소수 초 · "+09:00" 꼴 오프셋) → UTC µs. 오프셋이 없으면 UTC 로 본다.
std::optional<int64_t> parseXsDateTime(const std::string& s) {
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, n = 0;
  double sec = 0;
  if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%lf%n", &y, &mo, &d, &h, &mi, &sec, &n) != 6) return std::nullopt;
  using namespace std::chrono;
  year_month_day ymd{year(y), month(static_cast<unsigned>(mo)), day(static_cast<unsigned>(d))};
  if (!ymd.ok()) return std::nullopt;
  int64_t us = duration_cast<microseconds>((sys_days(ymd) + hours(h) + minutes(mi)).time_since_epoch()).count() +
               static_cast<int64_t>(sec * 1e6);
  std::string_view tz(s.c_str() + n);
  int oh = 0, om = 0;
  if (!tz.empty() && (tz[0] == '+' || tz[0] == '-') && std::sscanf(tz.data() + 1, "%d:%d", &oh, &om) == 2)
    us -= (tz[0] == '-' ? -1 : 1) * (int64_t{oh} * 3600 + om * 60) * 1'000'000;
  return us;
}

PullPointSubscription subscriptionTimes(xml_node r) {
  PullPointSubscription s;
  s.current_us = parseXsDateTime(xml::text(xml::child(r, "CurrentTime")));
  s.termination_us = parseXsDateTime(xml::text(xml::child(r, "TerminationTime")));
  return s;
}

// SimpleItem Name="…" Value="…" → {Name: Value}
json simpleItems(xml_node n) {
  json j = json::object();
  for (auto it : xml::children(n, "SimpleItem")) j[xml::attr(it, "Name")] = xml::attr(it, "Value");
  return j;
}

}  // namespace

std::optional<json> parseEventServiceCapabilities(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto c = xml::child(response(doc, "GetServiceCapabilitiesResponse"), "Capabilities");
  if (!c) return std::nullopt;
  return json{{"ws_pullpoint", xml::attr(c, "WSPullPointSupport") == "true"},
              {"max_pullpoints", toInt(xml::attr(c, "MaxPullPoints"))}};
}

std::optional<PullPointSubscription> parseCreatePullPointSubscription(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "CreatePullPointSubscriptionResponse");
  auto ref = xml::child(r, "SubscriptionReference");
  auto s = subscriptionTimes(r);
  s.address = xml::text(xml::child(ref, "Address"));
  if (s.address.empty()) return std::nullopt;
  // 참조 매개변수는 응답 봉투에 선언된 접두사를 쓰므로 조상의 xmlns 선언을 옮겨 붙여 따로 떼어도 읽히게 한다.
  for (auto c : xml::child(ref, "ReferenceParameters").children()) {
    if (c.type() != pugi::node_element) continue;
    pugi::xml_document part;
    auto copy = part.append_copy(c);
    for (auto p = c.parent(); p; p = p.parent())
      for (auto a : p.attributes())
        if (std::string_view(a.name()).starts_with("xmlns") && !copy.attribute(a.name()))
          copy.append_attribute(a.name()) = a.value();
    std::ostringstream os;
    part.save(os, "", pugi::format_raw | pugi::format_no_declaration);
    s.reference_parameters += os.str();
  }
  return s;
}

std::optional<PullPointSubscription> parseRenew(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "RenewResponse");
  if (!r) return std::nullopt;
  return subscriptionTimes(r);
}

std::optional<std::vector<NotificationInfo>> parsePullMessages(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto r = response(doc, "PullMessagesResponse");
  if (!r) return std::nullopt;
  std::vector<NotificationInfo> out;
  for (auto nm : xml::children(r, "NotificationMessage")) {
    NotificationInfo n;
    // "tns1:RuleEngine/CellMotionDetector/Motion" — 마디마다 접두사를 뗀다.
    std::istringstream topic(xml::text(xml::child(nm, "Topic")));
    for (std::string part; std::getline(topic, part, '/');)
      n.topic += (n.topic.empty() ? "" : "/") + std::string(xml::localName(part.c_str()));
    auto m = xml::path(nm, {"Message", "Message"});
    n.utc_us = parseXsDateTime(xml::attr(m, "UtcTime"));
    n.property_operation = xml::attr(m, "PropertyOperation");
    n.source = simpleItems(xml::child(m, "Source"));
    n.data = simpleItems(xml::child(m, "Data"));
    out.push_back(std::move(n));
  }
  return out;
}

std::vector<std::string> parseIoTokens(std::string_view text) {
  std::vector<std::string> out;
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  // DeviceIO 는 <tmd:Token>, Media1 판은 <trt:VideoSources token="…"> 로 준다.
  auto r = xml::find(doc, "Body").find_child([](xml_node x) { return x.type() == pugi::node_element; });
  for (auto c : r.children()) {
    if (c.type() != pugi::node_element) continue;
    std::string t = xml::localName(c.name()) == "Token" ? xml::text(c) : xml::attr(c, "token");
    if (!t.empty()) out.push_back(t);
  }
  return out;
}

json parseDigitalInputs(std::string_view text) {
  json out = json::array();
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  for (auto d : xml::children(response(doc, "GetDigitalInputsResponse"), "DigitalInputs"))
    out.push_back({{"token", xml::attr(d, "token")}, {"idle_state", xml::attr(d, "IdleState")}});
  return out;
}

json parseRelayOutputs(std::string_view text) {
  json out = json::array();
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return out;
  for (auto r : xml::children(response(doc, "GetRelayOutputsResponse"), "RelayOutputs")) {
    auto p = xml::child(r, "Properties");
    out.push_back({{"token", xml::attr(r, "token")},
                   {"mode", xml::text(xml::child(p, "Mode"))},
                   {"idle_state", xml::text(xml::child(p, "IdleState"))},
                   {"delay", xml::text(xml::child(p, "DelayTime"))}});
  }
  return out;
}

}  // namespace nvr::server::onvif
