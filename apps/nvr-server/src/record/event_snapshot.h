#pragma once
// 이벤트 스냅샷 저장소(PRD R6 — 카메라 JPEG, 없으면 IDR 원본을 이벤트 클립과 같은 DEK(scope clip)로 암호화한다).
// 파일 <root>/events/<yyyymmdd>/<event_id>.snap — 머리(형식 · suite · key_id · salt32 · nonce · tag · content_type) + 암호문.
// DEK 는 키 유도 키로만 쓴다: 파일 키 = KBKDF(DEK, "nvr-snap/1", 카메라 ‖ 이벤트 ‖ content_type ‖ salt32)(kc_aead_new_derived).
// AAD 는 "nvr-snap/1/<camera>/<event>/<content_type>" 라 다른 이벤트 · 카메라 자리로 옮긴 파일은 열리지 않는다.
// 암호 연산은 kcrypto C API 로만 한다. 날짜는 서버 시계 기준 이벤트 시각(start_us)의 UTC 날짜다.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "nvrcore/dto.h"
#include "nvrstore/keys.h"

namespace nvr::server::record {

struct EventSnapshotData {
  std::vector<uint8_t> data;
  std::string content_type;  // "image/jpeg"(카메라 JPEG) · "video/h264" · "video/h265"(IDR 원본)
};

// 암호화해 쓰고 그 경로를 돌려준다(events.snapshot_path 에 넣는다). suite 는 1=ARIA256-GCM · 2=LEA256-GCM(카메라 녹화 설정).
// masked 면(프라이버시 마스크가 걸린 카메라 — 마스크는 2단계) 원본을 남기지 않으려 쓰지 않고 nullopt(PRD R8.9 1단계: 조용히
// 원본을 내보내지 않는다). 쓰기 · 키 실패는 std::runtime_error.
std::optional<std::filesystem::path> writeEventSnapshot(nvr::store::KeyRing& keys, const std::filesystem::path& root,
                                                        const nvr::dto::Event& ev, std::span<const uint8_t> data,
                                                        const std::string& content_type, uint16_t suite, bool masked);

// ev.snapshot_path 를 열어 복호화한다. 파일이 없거나 · 형식이 틀리거나 · DEK 가 파기됐거나 · 인증에 실패하면 nullopt.
std::optional<EventSnapshotData> readEventSnapshot(nvr::store::KeyRing& keys, const nvr::dto::Event& ev);

}  // namespace nvr::server::record
