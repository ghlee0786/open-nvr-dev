#pragma once
// 녹음 · 청취 정책(PRD R8.10 · R15 "녹음 · 청취 기본 잠금")과 카메라 보안 필드(R5.3)의 검사 · 감사.
// 라우트(api/routes_cameras.cpp)는 여기 함수를 부르기만 한다.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::ingest {

// 400 으로 돌려줄 오류(code 는 dto::kErrorCodes 의 값)
struct CameraFieldError {
  std::string code, message;
};

// site_type · audio_policy · audio_basis · max_sessions · identity_state 를 검사한다.
// public 카메라의 오디오는 audio_forbidden_public, non_public 에서 근거(audio_basis) 없이 켜면 bad_request.
std::optional<CameraFieldError> checkCameraSecurity(const dto::Camera& c);

// 자격 증명이 가는 카메라 주소(R15 ② · 결정 P(1)) — media_profiles[].rtsp_uri · snapshot_uri · onvif_url · services 의
// 호스트는 카메라 host 와 같아야 한다. 다르면 그 주소로 자격 증명을 보내지 않고(수집 · 조사 · PullPoint) 저장도 거절한다.
// url 의 호스트(userinfo 앞부분을 떼지 않는다 — userinfo 가 있으면 false, IPv6 괄호는 벗긴다)가 host 와 대소문자 무시로
// 같으면 true. 꼴이 틀리면 false.
bool sameCameraHost(const std::string& url, const std::string& host);
// url 의 호스트가 from 이면 to 로 바꾼 url(스킴 · 포트 · 경로는 그대로). 아니면 url 그대로.
std::string replaceCameraHost(const std::string& url, const std::string& from, const std::string& to);
// 자격 증명을 실어도 되는 주소인가 — 호스트가 카메라 host 이거나, 관리자가 허용한 credential_hosts 에 있다(사용자 결정 U-006).
bool credentialHostAllowed(const std::string& url, const std::string& host, const std::vector<std::string>& allowed);
// 카메라 계정 잠금 방지(R3.4-5) — 인증 실패가 kAuthFailLimit 번 이어지면 kAuthLockMs 쉰다. RTSP 재연결 · PullPoint 구독이
// 같은 값을 쓴다.
inline constexpr int kAuthFailLimit = 3;
inline constexpr int64_t kAuthLockMs = 5 * 60 * 1000;
// 위 주소 중 비지 않은 것이 하나라도 host · credential_hosts 밖이면 bad_request("host_mismatch: …").
std::optional<CameraFieldError> checkCameraUriHosts(const dto::Camera& c);
// credential_hosts 를 검사하고 정규형(소문자 · IPv6 괄호 없음 · 겹침 없음, host 와 같은 것은 뺀다)으로 바꾼다. 호스트 이름 ·
// IP 만(스킴 · 경로 · 포트 · 계정 없음), 최대 kMaxCredentialHosts.
inline constexpr size_t kMaxCredentialHosts = 8;
std::optional<CameraFieldError> normalizeCredentialHosts(dto::Camera& c);

// 카메라 구간 전송(V10): tls_trust(pinned|ca|tofu) · tls_fingerprint(pinned 는 필수) · tls_ca_pem 을 검사한다.
// certified(product.profile=certified)면 평문 전송(insecureTransports 가 비지 않음)을 camera_transport_insecure 로 거부한다.
// tls_fingerprint 는 "AB:CD:…" 꼴도 받아 소문자 hex 로 고친다.
std::optional<CameraFieldError> checkCameraTransport(dto::Camera& c, bool certified);
// 평문 전송: onvif_url 이 http:// 면 "onvif_http", media_profiles 에 rtsp:// 가 있으면 "rtsp".
std::vector<std::string> insecureTransports(const dto::Camera& c);

// before → after 에서 바뀐 보안 필드의 감사 행(audio.policy · camera.basic_auth · camera.tls_trust ·
// camera.insecure_transport — 평문 전송이 새로 생겼을 때). before 가 nullptr(새 카메라)이면
// 기본값과 비교한다. 사용자 · IP 는 writeCameraSecurityAudits 가 채운다.
std::vector<auth::AuditEvent> cameraSecurityAudits(const dto::Camera* before, const dto::Camera& after);
// audio.policy 가 있으면 실효 권한(AUDIO 비트)이 바뀐다 — 쓰기와 같은 트랜잭션에서 perm_epoch 를 올린다(R8.8).
bool changesPermissions(const std::vector<auth::AuditEvent>& audits);
// 감사 행을 남기고, Basic 인증을 켠 카메라 · 평문 전송 카메라는 경고 로그를 남긴다(끌 때는 감사만).
void writeCameraSecurityAudits(auth::AuditLog& audit, std::vector<auth::AuditEvent> audits, const std::string& user_id,
                               const std::string& username, const std::string& ip);

// 카메라 구간 TLS(V10) 의 결과를 cameras 에 남긴다 — RTSPS(수집)와 HTTPS ONVIF(onvif)가 함께 쓴다.
// tofu 첫 연결: 저장된 지문이 없고 신뢰 규칙이 tofu 일 때만 tls_fingerprint 를 넣는다.
void storeLearnedFingerprint(db::Database& db, const std::string& camera_id, const std::string& fingerprint);
// 서버 인증서가 신뢰 규칙에 맞지 않았다: identity_state=mismatch 로 두고, ok 에서 바뀔 때만 감사
// camera.identity_mismatch(security · denied · {channel, trust, expected, got})를 남긴다(재시도마다 쌓지 않는다).
// 새로 mismatch 가 되었으면 true. audit 이 nullptr 이면 감사 없이 상태만 바꾼다.
bool recordIdentityMismatch(db::Database& db, auth::AuditLog* audit, const std::string& camera_id,
                            const std::string& channel, const std::string& peer_fingerprint);

// 옛 녹화 설정의 record_audio 를 없앤다(서버 시작 때 한 번). cameras.recording 원본 JSON 에서 키를 지우고, 값이
// true 였던 카메라는 audio_policy 를 disabled 로 두고 감사 audio.policy(reason record_audio_removed)를 남긴다.
// audit 이 nullptr 이면 감사 없이 지운다.
void retireRecordAudio(db::Database& db, auth::AuditLog* audit);

}  // namespace nvr::server::ingest
