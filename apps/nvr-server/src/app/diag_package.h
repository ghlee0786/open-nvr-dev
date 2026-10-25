#pragma once
// 진단 패키지 만드는 논리(PRD R22.3 · 작업 목록 O14). 라우트(POST /api/v1/system/diagnostics)는 diagnostics.cpp 다.
//
// 패키지 = 무압축(stored) zip. vcpkg 의존에 압축 라이브러리가 없어 직접 쓴다(새 의존성 금지). 이름은 UTF-8(일반 비트 11),
// ZIP64 는 쓰지 않는다 — 항목 하나 · 전체가 4 GiB 를 넘으면 std::runtime_error. 항목:
//   manifest.json            자기 파일 목록 {created, files:[{path, size, sha256}]}(자신은 빠진다)
//   status/health.json       /system/health 와 같은 상태
//   status/doctor.json       doctorSnapshot(ctx)(자가 진단이 아직 없으면 null)
//   status/selftest.json     kcrypto 자가시험 항목별 결과
//   config.json              비밀 필드를 지운 설정(nvr::log::mask)
//   cameras.json             카메라 목록(주소 · 모델 · 펌웨어 — 자격 증명 · URL userinfo 없음)
//   logs/<파일>              로그 폴더의 최근 7일 로그(*.jsonl · *.log · *.txt)를 nvr::log::maskText 로 한 번 더 거른 것
//   release/<파일>           실행 파일 폴더의 형상 표(configuration.json · .md) · SBOM(nvr-*.spdx.json) — 있으면
// 모든 항목은 제외 패턴 표(excludeRules)를 지나야 들어간다.
//
// 비밀번호를 주면 zip 전체를 아래 형식으로 감싼다(kcrypto C API):
//   offset  크기  내용
//   0       8    매직 "NVRDIAG1"
//   8       1    suite(kc_suite — 지금은 KC_SUITE_ARIA256_GCM)
//   9       4    PBKDF2 반복 수(빅 엔디언)
//   13      16   salt(kc_random)
//   29      12   nonce(kc_random)
//   41      n    암호문(zip 과 같은 길이)
//   41+n    16   GCM tag
// 키 = kc_pbkdf2_sha256(비밀번호(UTF-8), salt, 반복 수) 32바이트. AAD = 앞 41바이트(헤더 전부).
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "app/config.h"
#include "nvrcore/dto.h"

namespace nvr::server::app::diag {

// 제외 패턴 하나. pattern 은 패키지 안 경로('/' 구분)에 대소문자 없이 맞춘다 — '*' 는 '/' 를 넘지 않고, '**' 는 넘으며,
// "**/" 는 폴더 0개에도 맞는다. 시험도 이 표를 그대로 쓴다.
struct ExcludeRule {
  std::string_view pattern;
  std::string_view what;  // 사람용 — 무엇을 막는가
};
std::span<const ExcludeRule> excludeRules();
bool globMatch(std::string_view pattern, std::string_view path);
// path 가 맞는 첫 규칙(없으면 nullptr). 경로의 '\' 는 '/' 로 본다.
const ExcludeRule* excludedBy(std::string_view path);

struct Entry {
  std::string path;
  std::string data;
};

// 패키지 재료. 상태 JSON 은 부르는 쪽(diagnostics.cpp)이 RouteContext 에서 모은다.
struct Inputs {
  nlohmann::json health, doctor, selftest, config, cameras;
  std::filesystem::path log_dir;                     // 비면 로그를 넣지 않는다
  std::vector<std::filesystem::path> release_dirs;  // 형상 표 · SBOM 을 찾을 폴더
  int log_days = 7;
  int64_t created_us = 0;
};

struct Package {
  std::string zip;
  std::vector<Entry> entries;  // manifest.json 을 포함한 들어간 항목(zip 과 같은 차례)
};

// 재료로 항목을 모으고 manifest.json 을 더해 zip 을 만든다.
Package build(const Inputs& in);

// 비밀 필드를 지운 설정 JSON — Config 의 모든 필드를 같은 이름으로 옮긴 뒤 nvr::log::mask 를 거친다.
nlohmann::json configJson(const Config& cfg);
// 카메라 목록 — id · 이름 · 주소(host · http_port · ONVIF 주소 · 프로파일 RTSP 주소, 모두 userinfo 를 지운 것) · 제조사 ·
// 모델 · 펌웨어 · 상태. username · password 는 넣지 않는다.
nlohmann::json camerasJson(const std::vector<dto::Camera>& cams);
// kcrypto 자가시험 항목별 결과 [{name, result: "pass"|"fail"|"not_run"}]
nlohmann::json selftestJson();

// ---- 저수준(시험도 쓴다) ----

// 무압축 zip. 같은 path 를 두 번 주지 않는다.
std::string writeZip(const std::vector<Entry>& entries, int64_t mtime_us);
// writeZip 이 쓴 형식(stored · 데이터 기술자 없음)만 읽는다. CRC · 크기가 틀리거나 형식이 다르면 nullopt.
std::optional<std::vector<Entry>> readZip(std::string_view zip);

// 위 형식으로 감싼다. kcrypto 가 APPROVED 가 아니거나 실패하면 std::runtime_error.
std::string encrypt(std::string_view plain, std::string_view password, uint32_t iterations);
// 형식이 틀리거나 비밀번호 · 무결성이 틀리면 nullopt.
std::optional<std::string> decrypt(std::string_view blob, std::string_view password);
inline constexpr std::string_view kEncryptedMagic = "NVRDIAG1";

std::string sha256Hex(std::string_view data);

// 실행 파일이 있는 폴더(diag_package_win.cpp · diag_package_linux.cpp). 모르면 빈 경로.
std::filesystem::path executableDir();

}  // namespace nvr::server::app::diag
