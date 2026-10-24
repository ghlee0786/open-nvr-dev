#pragma once
// 제품 무결성 매니페스트 검증(PRD R21.7 · R21.8, 작업 목록 O6).
// 설치 폴더의 manifest.json(파일별 상대 경로 · SHA-256 · 크기, 제품 버전 · 키 id · 채널)과
// manifest.sig(manifest.json 바이트의 SHA-256 에 대한 ECDSA P-256 서명, r || s 64바이트)를 검증한다.
// 해시 · 서명 검증은 kcrypto C API(kc_sha256 · kc_ecdsa_p256_verify)로만 한다 — 호출 전에 kc_init() 이 APPROVED 를 만들어 둔다.
// 서명은 출시 머신의 apps/nvr-sign 이 만든다(형식은 그 도구의 머리 주석과 같다).
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace nvr::integrity {

constexpr char kManifestFile[] = "manifest.json";
constexpr char kSignatureFile[] = "manifest.sig";

// 서명 키의 쓰임. 매니페스트의 "channel" 값("dev" · "release")과 같아야 한다.
enum class KeyRole { Release, Dev };

struct TrustedKey {
  KeyRole role;
  std::array<uint8_t, 65> pub;  // 0x04 || x || y
};

// 개발 키 서명을 받을지. Strict = 출시 바이너리(개발 키 서명 매니페스트를 거부, PRD R21.8).
enum class Mode { Strict, Dev };

// kc_module_info() 끝 낱말("strict" · "dev")로 판단한다 — KC_STRICT_INTEGRITY(Release · strict) 빌드가 Strict.
Mode modeFromModuleInfo();

// 실행 파일에 내장한 공개키(출시 키 · 개발 키). 출시 키가 빌드에 들어 있지 않으면 개발 키만 있다.
std::vector<TrustedKey> embeddedKeys();

// 키 id = SHA-256(pub 65바이트) 앞 8바이트의 소문자 hex. kcrypto 가 APPROVED 가 아니면 빈 문자열.
std::string keyId(const std::array<uint8_t, 65>& pub);

struct Report {
  bool ok = false;
  std::vector<std::string> failures;  // 사람이 읽는 사유(경로 포함). ok 이면 비어 있다.
};

class IntegrityService {
 public:
  // 운영: 내장 공개키 · kc_module_info 판정.
  IntegrityService();
  // 시험 · 도구용: 믿는 키와 모드를 직접 준다.
  IntegrityService(std::vector<TrustedKey> keys, Mode mode);

  // dir = 설치 폴더(manifest.json · manifest.sig 가 있는 곳). 서명이 틀리면 파일 검사를 하지 않는다.
  // 매니페스트에 없는 파일이 폴더에 있어도 실패다(심어 둔 DLL 등).
  Report verifyInstall(const std::filesystem::path& dir) const;

 private:
  std::vector<TrustedKey> keys_;
  Mode mode_;
};

}  // namespace nvr::integrity
