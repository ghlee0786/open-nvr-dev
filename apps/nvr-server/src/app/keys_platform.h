#pragma once
// 키 관리의 플랫폼 부분(PRD R1.5): 플랫폼 기본 KWK 공급자 · 로컬 콘솔 관리자 확인 · 콘솔 비밀 입력.
// 구현은 keys_platform_win.cpp · keys_platform_linux.cpp(nvr_server_glob 이 플랫폼별로 고른다).
#include <memory>
#include <string>

#include "nvrstore/keys.h"

namespace nvr::server::app {

inline constexpr const char* kTestPassphraseProvider = "test-passphrase";

// 이 플랫폼의 운영 KWK 공급자 이름 — Windows "dpapi-machine", Linux "systemd-creds".
const char* platformKwkProvider();
// platformKwkProvider() 의 공급자.
std::unique_ptr<nvr::store::IKwkProvider> makePlatformKwkProvider();

// 이 프로세스가 서버의 로컬 콘솔에서 OS 관리자(Windows 승격된 Administrators · Linux root)로 돌고 있는가.
// 원격 세션(RDP · SSH)은 로컬 콘솔이 아니다. 아니면 why 에 까닭을 둔다.
bool localAdminConsole(std::string* why);

// 콘솔(표준 입력)에서 화면에 보이지 않게 한 줄을 읽는다. prompt 는 표준 오류에 쓴다.
std::string readConsoleSecret(const char* prompt);

}  // namespace nvr::server::app
