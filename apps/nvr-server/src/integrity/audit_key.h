#pragma once
// 감사 키 도우미 — server.cpp 의 loadAuditKey 와 같은 규칙: <data_dir>/keys/audit.key 에 KEK 로 감싸 두고(AAD
// "nvr-audit-key") 없으면 kc_random 32B 로 만든다. 서버 밖에서 감사를 남기는 로컬 CLI(--reseal-config 등)가 쓴다.
#include <cstdint>
#include <filesystem>
#include <vector>

namespace nvr::store {
class KeyStore;
}

namespace nvr::server::integrity {

// 풀 수 없거나(KEK 가 다름 · 파일 깨짐) 쓸 수 없으면 std::runtime_error.
std::vector<uint8_t> loadAuditKey(nvr::store::KeyStore& ks, const std::filesystem::path& file);

}  // namespace nvr::server::integrity
