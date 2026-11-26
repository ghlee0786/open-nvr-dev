#pragma once
// 재연결 앞 인증 없는 장치 대조(PRD R15 ③ · P3a). RTSP · PullPoint 가 자격 증명을 보내기 전에 저장된 EPR · MAC 을 인증 없이
// 얻은 값(유니캐스트 WS-Discovery Probe · ARP 표)과 견준다. EPR 이 다르면 자격 증명을 보내지 않는다(device_mismatch). MAC 은
// 같으면 확인으로 칠 뿐 달라도 막지 않는다(저장값은 카메라가 알린 NIC, ARP 는 관측값 — 출처가 달라 정상 카메라도 다를 수 있다). 하나도 얻지
// 못하면 연결은 하되(가용성 우선) 「확인 못함」을 카메라마다 1시간에 한 번 알린다. 성공한 대조는 5분 동안 다시 묻지 않는다
// (빠른 재연결 R3.4-1 을 늦추지 않게).
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace nvr::server::onvif {

struct DeviceIdentity {  // 저장된 지문(cameras.endpoint_ref · mac). 빈 값은 견주지 않는다.
  std::string endpoint_ref, mac;
};
struct ObservedIdentity {  // 인증 없이 얻은 값. 얻지 못하면 nullopt.
  std::optional<std::string> endpoint_ref, mac;
};

struct IdentityVerdict {
  enum class Kind { Ok, Mismatch, Unverified } kind = Kind::Ok;
  std::string field, expected, got;  // Mismatch 일 때
  bool report = false;               // Unverified 이고 이번에 camera.identity_unverified 를 낸다
};

// MAC 을 견줄 꼴로(16진 숫자만 · 소문자). "00-1A-2B-…" 와 "00:1a:2b:…" 가 같다.
std::string normalizeMac(const std::string& mac);
// ARP(이웃) 표에서 IPv4 의 MAC(Windows GetIpNetTable2 · Linux /proc/net/arp). 같은 L2 망이 아니거나 항목이 없으면 nullopt.
std::optional<std::string> arpMac(const std::string& ipv4);
// 기본 조회: 저장값이 있는 항목만 — EPR 은 host:3702 유니캐스트 Probe(1.5초, 일치 응답에서 바로 끝), MAC 은 ARP 표.
ObservedIdentity lookupIdentity(const std::string& host, const DeviceIdentity& want);

class IdentityGate {
 public:
  using Lookup = std::function<ObservedIdentity(const std::string& host, const DeviceIdentity& want)>;
  struct Options {
    Lookup lookup;                         // 없으면 lookupIdentity
    std::function<int64_t()> now_us;       // 없으면 nvr::nowUs
    int64_t cache_us = 300'000'000;        // 성공한 대조를 믿는 시간(5분)
    int64_t report_every_us = 3'600'000'000;  // 카메라마다 「확인 못함」 알림 간격(1시간)
  };
  explicit IdentityGate(Options o = {});

  // 스레드 안전. 조회(네트워크)는 잠금 밖에서 한다 — 호출 스레드를 길어야 조회 한 번 막는다.
  IdentityVerdict check(const std::string& camera_id, const std::string& host, const DeviceIdentity& want);
  // 지문이 바뀌었을 때(관리자 확인 · 재조사) 캐시를 버린다.
  void forget(const std::string& camera_id);

 private:
  Options o_;
  std::mutex mu_;
  std::map<std::string, int64_t> ok_until_, reported_at_;
};

}  // namespace nvr::server::onvif
