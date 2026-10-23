#pragma once
// 시험용 PKI(대상 nvrtls_testing — 시험 빌드에만 있다). 운영 코드는 쓰지 않는다.
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "nvrtls/tls_provider.h"

namespace nvr::tls::testing {

struct PemPair {
  std::filesystem::path cert;  // 끝 인증서 + CA 인증서
  std::filesystem::path key;   // 평문 P-256 키 PEM(시험용)
};

struct Pki {
  std::filesystem::path ca_cert;
  std::filesystem::path ca_key;
  PemPair server;                         // SAN DNS:localhost · IP:127.0.0.1
  std::map<std::string, PemPair> nodes;   // SAN URI:urn:nvr:node:<id> · DNS:localhost · IP:127.0.0.1
};

// dir 아래에 CA · 서버 · 노드 인증서 PEM 파일을 만든다(유효 1일 전부터 30일). 부를 때마다 새 CA 다.
Pki makePki(const std::filesystem::path& dir, const std::vector<std::string>& node_ids = {});

// PEM 파일들로 TlsConfig 를 채운다(ca 는 비워도 된다).
TlsConfig loadConfig(const PemPair& pair, const std::filesystem::path& ca = {});

}  // namespace nvr::tls::testing
