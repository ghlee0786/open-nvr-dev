#pragma once
// 카메라 검색 범위(PRD R15 "카메라 검색 범위" · R8.7 — SSRF 방지). 시스템 설정 settings.camera_subnets(복제 대상)
//   {"subnets":["10.20.0.0/16", …], "ports":[8899, …]}
// 조사(POST /discovery/probe) · 수동 등록(POST /cameras · host 를 바꾸는 PUT)의 대상 호스트는 subnets 안이어야 한다.
// 루프백 · 링크 로컬 · 멀티캐스트 · 미지정 · 브로드캐스트 · 서버 자신의 관리 주소는 늘 거부하고, ONVIF(HTTP) 포트는
// 80 · 443 · 8000 · 8080 과 설정 ports 만 받는다. subnets 가 비면 멀티캐스트 검색만 허용한다(조사 · 수동 등록은 거부, Q35).
// 거부는 400 out_of_camera_subnet 이다.
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "db/database.h"

namespace nvr::server::onvif {

struct CameraSubnets {
  std::vector<std::string> subnets;  // 정규형 CIDR(net::normalizeCidr)
  std::vector<int> ports;            // 기본 포트(kCameraPorts) 밖에 더 받을 ONVIF 포트
};
void to_json(nlohmann::json& j, const CameraSubnets& s);

inline constexpr int kCameraPorts[] = {80, 443, 8000, 8080};
inline constexpr size_t kMaxCameraSubnets = 256;
inline constexpr size_t kMaxCameraPorts = 32;

// 요청 본문 · 저장 값을 검사하고 정규형으로 바꾼다(겹친 값은 하나로). 모르는 키 · CIDR 가 아님 · /0 · 범위 밖 포트 ·
// 항목이 너무 많으면 std::invalid_argument(무엇이 틀렸는지).
CameraSubnets parseCameraSubnets(const nlohmann::json& j);
// settings.camera_subnets(없거나 틀리면 빈 값)
CameraSubnets loadCameraSubnets(db::Database& db);
void saveCameraSubnets(db::Database& db, const CameraSubnets& s);

// 업그레이드 때 한 번(마이그레이션 0303 이 남긴 upgrade_tasks 'camera_subnets_seed' 가 있을 때만): settings.camera_subnets 가
// 없으면(있으면 — 비운 목록 포함 — 표시만 지운다) 등록된
// 카메라 host 중 IP 리터럴(루프백 · 링크 로컬 등 늘 거부하는 주소 제외)을 /32 · /128 로 넣고 감사 camera_subnets.change
// (reason upgrade_seed) · 로그를 남긴 뒤 표시를 지운다(결정 P(2) — 기존 설치가 멈추지 않게). 이름 host 는 넣지 않고 로그에 남긴다.
// 넣은 대역을 돌려준다(할 일이 없으면 빈 목록). audit 이 nullptr 이면 감사 없이.
std::vector<std::string> seedCameraSubnets(db::Database& db, auth::AuditLog* audit);

struct CameraScopeOptions {
  // 개발 판 시험용(설정 onvif.discovery.allow_loopback) — 루프백 주소를 대역 · 포트 검사 없이 받는다. 설치판은 늘 false.
  bool allow_loopback = false;
  // 서버 자신의 관리 주소(설정 bind 등) — 늘 거부한다. 이 PC 의 인터페이스 주소와 미지정 주소(0.0.0.0 · ::)는 넣지 않아도 늘
  // 거부한다.
  std::vector<std::string> self_addresses;
};

class CameraScope {
 public:
  explicit CameraScope(db::Database& db, CameraScopeOptions opts = {});

  // host(IP 또는 이름 — 이름은 풀어서 나온 주소가 모두 맞아야 한다) · port(0 이면 보지 않는다)가 범위 안이면 nullopt,
  // 아니면 까닭(사람이 읽는 한국어).
  std::optional<std::string> check(const std::string& host, int port) const;
  // "scheme://host[:port]/…" 의 host · port(빠지면 scheme 기본 포트). URL 이 아니면 거부.
  std::optional<std::string> checkUrl(const std::string& url) const;

 private:
  db::Database& db_;
  CameraScopeOptions opts_;
};

}  // namespace nvr::server::onvif
