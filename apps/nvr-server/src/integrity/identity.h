#pragma once
// 제품 · 구성요소 식별 정보(V5, PRD R21.3 — 34장 6.1.2 "수정 · 변경 불가"). GET /api/v1/system/version(로그인 뒤) 과
// nvr-server --version 이 같은 값을 낸다. 처음 부를 때 한 번 계산해 프로세스가 끝날 때까지 그대로 쓴다(서버는 시동 때 부른다).
// 해시는 kcrypto(kc_sha256)로 계산하므로 kc_init 뒤에 부른다 — 계산하지 못한 값은 null.
#include <nlohmann/json.hpp>

namespace nvr::server::integrity {

// {product, version, build:"bNNNN", commit, build_time_utc, preset,
//  binaries:[{name, version, sha256}],   — 실행 중인 exe · kcrypto 공유 라이브러리(찾으면)
//  manifest_sha256,                      — 설치 폴더의 manifest.json(없으면 null)
//  openssl:{version_text, version_num},  — OpenSSL_version(OPENSSL_VERSION) · OpenSSL_version_num()
//  kcrypto:{module_info}}
const nlohmann::json& productIdentity();
// 로그인 전 응답 — {product, version} 만
nlohmann::json publicIdentity();

}  // namespace nvr::server::integrity
