#pragma once
// 반출 패키지(PRD R2.2 "반출 패키지" · R16 format:"nvb_player") 만들기 · 열기 · 검증.
//
//   <export_id>/export.json   — {v:2, export_id, cameras, from_us, to_us, files:[{n, name, camera, from_us, to_us, sha256}],
//                                integrity:{…}, manifest_tag}
//   <export_id>/export.key    — {v:2, suite, kdf:{alg:"pbkdf2-sha256", iter:600000, salt}, nonce, wrapped}
//                                AAD = "nvr-export-key/2/<export_id>"
//   <export_id>/files/<n>.nvb — kind=3 · key_id=0 · ref_uuid=export_id. 요청 구간 레코드만 반출 키로 다시 쓴 v2 파일
//
// 반출 키는 작업마다 kc_random(DRBG)으로 새로 만든다. 저장 DEK · 파일 키는 패키지에 넣지 않는다.
// manifest_tag = HMAC-SHA256(KBKDF(반출 키, "nvr-export-manifest/2", export_id 16B), manifest_tag 를 뺀 export.json 의
// 정렬된 JSON) — 목록에서 파일을 빼거나 구간 · 카메라 표시를 바꾸는 것을 잡는다.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrstore/block.h"

namespace nvr::exporter {

// 기계가 읽는 오류 코드(weak_password · bad_password · bad_package · tampered)를 함께 싣는다.
struct PackageError : std::runtime_error {
  PackageError(std::string code, const std::string& what) : std::runtime_error(what), code(std::move(code)) {}
  std::string code;
};

// R8.5 를 반출 비밀번호에 적용한 규칙(길이 · 문자 종류 · 반복 · 순차 — ID · 재사용 규칙은 계정이 없어 빠진다).
// 서버 auth::passwordPolicy 와 같은 판정 · 같은 규칙 이름("length" · "upper" · "lower" · "digit" · "special" ·
// "repeat" · "sequence")이다. 어긴 규칙이 없으면 빈 목록.
std::vector<std::string> exportPasswordViolations(std::string_view pw);

// 반출할 원본 하나. 순서는 호출자가 정한다(파일 시작 시각, file_id).
struct PackageSource {
  std::filesystem::path path;
};

struct PackageResult {
  std::filesystem::path dir;  // <parent>/<export_id>
  std::string export_id;
  nlohmann::json manifest;    // export.json 내용
};

// 원본을 resolver 의 DEK 로 읽어 [from_us, to_us) 의 인증된 레코드만 새 반출 키로 다시 쓴다. 출력 세그먼트는 원본
// 세그먼트마다 범위 안 첫 키프레임에서 시작한다. 범위 안 프레임이 없는 원본은 파일을 만들지 않는다(하나도 없으면 실패).
// integrity 는 export.json 의 integrity 에 그대로 싣는다. 실패하면 만들던 패키지 폴더를 지운다.
PackageResult writePackage(const std::filesystem::path& parent, const std::vector<PackageSource>& sources,
                           const nvr::store::KeyResolver& resolver, int64_t from_us, int64_t to_us,
                           std::string_view password, const nlohmann::json& integrity);

// export.key 를 비밀번호로 풀고 manifest_tag 를 대조한 패키지. key 는 반출 파일을 읽는 DataKey(key_id 0).
struct OpenedPackage {
  std::string export_id;
  nlohmann::json manifest;
  std::shared_ptr<const nvr::store::DataKey> key;
  nvr::store::KeyResolver resolver() const;
};

// 비밀번호가 틀리거나 export.key 가 바뀌었으면 bad_password, 형식이 틀리면 bad_package, manifest_tag 가 틀리면 tampered.
OpenedPackage openPackage(const std::filesystem::path& dir, std::string_view password);

// 패키지 검증: openPackage → 파일마다 sha256 · 헤더(kind=3 · key_id=0 · ref_uuid=export_id) · 모든 레코드 태그 · FILE_END.
// 목록에 없는 파일 · 없는 파일도 잡는다. 돌려준 보고의 "ok" 가 true 면 모두 정상이다. openPackage 의 오류는 던진다.
nlohmann::json verifyPackage(const std::filesystem::path& dir, std::string_view password);

}  // namespace nvr::exporter
