#pragma once
// nvr-server [--config <nvr-server.json>] --setup --answers <값 JSON>(PRD R22.13 · R22.12 새 설치 PostInstall). 설치판의 값(키 =
// 응답 파일 키, 값은 문자열)을 --validate-setup 과 같은 검사(checkSetup)로 보고, error 가 하나라도 있으면 아무것도 바꾸지 않는다.
// 통과하면 nvr-server.json 의 키를 채운다(파일의 다른 키는 그대로).
//   Profile → product.profile · InstallType → cluster.role(witness · 그 밖은 member) · DataDir → data_dir · Volume<n>
//   ("경로;할당") → volumes[{path}] · ApiPort · MediaPort · PeerPort · AdminUser → bootstrap.admin_username · MgmtIps →
//   bootstrap.mgmt_ips · KeyProvider → key_store.provider · NodeName → node.name · Priority · AutoFailback → cluster ·
//   NtpServers → time.ntp_servers · LogLevel → log.level
// 첫 관리자 비밀번호(증인은 없음): AdminPasswordFile 을 읽고 지운 뒤 <data>/admin-password.txt 로 넘긴다(서버가 첫 시동에 쓰고
// 지운다). 없으면 일회용 비밀번호를 만들어 <data>/bootstrap-admin-password.txt 에 둔다(첫 로그인 때 바꾼다). 비밀번호는 설정
// 파일 · 결과 · 로그에 넣지 않는다. 나머지 항목(보존 기본 · 대역 · TLS · 이중화 상대)은 다음 카드다.
#include <filesystem>
#include <ostream>
#include <string>

#include <nlohmann/json.hpp>

#include "app/config.h"
#include "cluster/join_token.h"
#include "db/database.h"
#include "nvrstore/recindex.h"

namespace nvr::server::app {

// 결과 JSON {items:[{key, result, reason}], applied, config} 를 out 에. 적용 0 · 검사 실패 · 쓰기 실패 1 · 인자 · 값 JSON 오류 2.
int runSetupCommand(const std::filesystem::path& config_file, const std::filesystem::path& answers, std::ostream& out);

// 서버 첫 시동의 첫 관리자 비밀번호: <data>/admin-password.txt(운영자가 준 것)는 읽고 지운다. 없으면
// <data>/bootstrap-admin-password.txt(일회용)를 읽기만 한다. 둘 다 없으면 "".
std::string takeBootstrapPassword(const std::filesystem::path& data_dir);

// 서버 첫 시동(users 0행 — Active 에서만 부른다)에 --setup 이 남긴 bootstrap 값을 적용한다: camera_subnets →
// settings.camera_subnets, client_cidrs → netfilter allow(클라이언트 대역 + 관리 단말 IP + 루프백 — 설치판의 상태 확인),
// volume_max_use_pct → 볼륨 한도(index 가 있을 때). 사용자가 이미 있으면 아무것도 바꾸지 않고 false.
bool applyFirstStartSettings(const Config& cfg, db::Database& db, nvr::store::RecIndex* index);

// 합류 노드 · 증인(J3): 등록 응답을 설정에 옮긴다 — cluster.peers = 첫 노드(토큰 주소) + 응답의 node_id 가 있는 다른 피어(자기
// self_id 는 뺌), cluster.witness = 응답의 증인(주소가 있을 때). c 의 다른 키는 그대로.
void applyJoinedCluster(nlohmann::ordered_json& c, const cluster::JoinToken& t, const cluster::JoinOutcome& o,
                        const std::string& self_id);
// --probe-peer 주소: addr(host[:port] 또는 https://…) — 포트가 없으면 토큰 주소의 포트, 비면 토큰 주소.
std::string probeUrl(const std::string& addr, const std::string& token_url);
// nvr-server --probe-peer <addr> --join-token-file <f> --out <결과 JSON>(설치 마법사 창 7 [연결 시험]): 토큰 지문으로 첫 노드를
// 고정 확인만 한다(토큰을 쓰지 않는다). 결과 {result: ok · fail, reason}. 0 ok · 1 fail · 2 인자 오류.
int runProbePeerCommand(const std::vector<std::string>& args);

// 데이터 폴더를 관리자(· SYSTEM · 이미 있는 서비스 계정)만 쓰게 잠근다 — 비밀번호 파일을 쓰기 전에(플랫폼 부분 setup_acl_*.cpp).
bool restrictDataDir(const std::filesystem::path& dir, std::string* why);

}  // namespace nvr::server::app
