#pragma once
// 감사 키 도우미 — server.cpp 와 같은 규칙: 노드 키 node_keys.audit 의 활성 버전(없으면 KeyStore 가 만든다). 서버 밖에서
// 감사를 남기는 로컬 CLI(--reseal-config 등)가 서버와 같은 감사 체인에 쓰도록 쓴다.
#include <cstdint>
#include <vector>

namespace nvr::store {
class KeyStore;
}

namespace nvr::server::integrity {

std::vector<uint8_t> loadAuditKey(nvr::store::KeyStore& ks);

}  // namespace nvr::server::integrity
