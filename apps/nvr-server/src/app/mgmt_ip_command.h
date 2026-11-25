#pragma once
// nvr-server [--config f] admin mgmt-ip list | add <ip> [--label <이름>] [--kind admin|readonly] | remove <ip>
// (PRD R8.7 관리 단말 IP 로컬 복구): 관리 단말 목록 때문에 관리 권한 계정이 들어오지 못할 때 서버 PC 의 로컬 콘솔에서
// 목록을 보고 고친다. admin netfilter off 와 같은 OS 관리자 · 로컬 콘솔 확인(integrity::checkLocalAdmin)을 하고 KEK
// 패스프레이즈는 받지 않는다. 추가는 감사 mgmt_ip.recover, 삭제는 mgmt_ip.remove 로 성공 · 거부를 남기고 행위자는 서비스
// 계정이 아닌 명령을 친 OS 사용자다. 단일 호스트 규칙 · 정규화는 REST(/system/mgmt-terminals)와 같은 AuthService 함수다.
// 설정 MAC 이 바꾸기 전에 맞았을 때만 다시 봉인한다(서버 밖에서 바뀐 설정을 함께 봉인해 덮지 않게). 서비스를 멈춘 채 부른다.
#include <string>
#include <vector>

#include "app/config.h"

namespace nvr::store {
class KeyStore;
}
namespace nvr::server::db {
class Database;
}

namespace nvr::server::app {

// 감사 행의 행위자 — 서비스 계정이 아닌 명령을 친 OS 사용자(R8.7). Linux 에서 sudo 로 올렸으면 원래 사용자다.
std::string osUserName();

// nvr::log::init · kc_init · 1판 감사 키 이전이 끝난 뒤에 부른다. args 는 "admin mgmt-ip" 뒤의 인자.
// 성공 0 · 거부 또는 실패 1 · 인자가 틀리면 2. list 는 목록 JSON 을 표준 출력에 낸다.
int runMgmtIpCommand(const Config& cfg, db::Database& db, nvr::store::KeyStore& keys,
                     const std::vector<std::string>& args);

}  // namespace nvr::server::app
