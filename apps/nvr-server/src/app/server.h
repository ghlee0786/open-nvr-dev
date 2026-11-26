#pragma once
// 서버 조립과 수명(계약 10): 영역 객체를 만들어 잇고, stop 이 true 가 될 때까지 돌다가 거꾸로 멈춘다.
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

#include "app/config.h"

namespace nvr::server::app {

// nvr::log::init 과 kc_init 은 이미 끝났어야 한다. 정상 종료면 0, 띄우지 못하면 1 을 돌려준다(servicePreflight 가 거부하면
// 그 값). KEK 는 cfg.key_store 의 KWK 공급자로 연다(<data_dir>/keys, 없으면 만든다). 1판의 keys/audit.key · cluster_state
// "media.ticket_key" 는 node_keys 로 옮기고, KEK 로 감싼 카메라 비밀번호는 Active 일 때 CK 봉투로 다시 감싼다.
// TLS 를 켠 설정(기본)은 <data_dir>/tls 에 활성 인증서가 있어야 뜬다(없으면 1 — runCertCommand 로 만든다).
int runServer(const Config& cfg, const std::atomic<bool>& stop);

// nvr-server --gen-cert · --import-cert: REST 서버 인증서를 <data_dir>/tls 의 CertStore 에 넣고 활성으로 한다.
// 개인 키는 서버의 KEK 로 감싼다. import_chain 이 비면 자체 서명(P-256)을 만든다. 로컬 콘솔의 OS 관리자만 하고
// (integrity::checkLocalAdmin) 성공 · 실패 · 거부를 감사 tls.import · tls.self_signed · tls.activate 에 지문으로 남긴다.
struct CertCommand {
  std::filesystem::path import_chain;  // 인증서 체인 PEM(끝 인증서 먼저)
  std::filesystem::path import_key;    // 개인 키 PEM. 비면 CSR 로 서명받은 대기 키와 짝을 맞춘다
  std::string common_name;             // 자체 서명 CN(비면 노드 id)
  std::vector<std::string> san;        // 자체 서명 SAN(비면 localhost · 127.0.0.1 · bind 주소)
  int days = 825;
  bool automatic = false;  // 개발 판 첫 실행의 자동 생성 — 사람이 친 명령이 아니라 관리자 확인 없이 하고 감사는 시스템으로 남긴다
};
// 성공하면 0, 실패하면 오류를 로그에 남기고 1.
int runCertCommand(const Config& cfg, const CertCommand& cmd);

// nvr-server keys <init|rotate-kek|rotate-kwk|escrow-export|backup|restore> [인자…](PRD R1.5 키 관리, keys_command.cpp).
// 로컬 콘솔의 OS 관리자만 돌린다(localAdminConsole — 시험 모드는 확인을 건너뛴다). 복구 패스프레이즈는 콘솔에서만 읽는다.
// 성공 0, 실패 · 거부 1, 인자 오류 2.
int runKeysCommand(const Config& cfg, const std::vector<std::string>& args);

}  // namespace nvr::server::app
