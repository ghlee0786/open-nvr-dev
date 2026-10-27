#pragma once
// 녹음 · 청취 정책(PRD R8.10 · R15 "녹음 · 청취 기본 잠금")과 카메라 보안 필드(R5.3)의 검사 · 감사.
// 라우트(api/routes_cameras.cpp)는 여기 함수를 부르기만 한다.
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
