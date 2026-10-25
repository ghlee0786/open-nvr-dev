#pragma once
// 한 줄 JSON 로그(JSONL). 단계 플래그 로그(PRD R3.3)도 여기로 쓴다.
// 비밀 마스킹(PRD R22.3 '로그'): json() 은 mask() 를, get() 의 일반 문자열 로그는 maskText() 를 거쳐 쓴다.
// 그래서 로그 지점에서 따로 지우지 않아도 비밀이 파일 · 콘솔에 나가지 않는다.
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace nvr::log {

// <dir>/<file_name> 회전 파일(10 MiB × 5)과 콘솔에 쓴다. level: trace|debug|info|warn|error|critical|off
// 다시 부르면 앞의 설정을 바꾼다.
void init(const std::filesystem::path& dir, const std::string& level, const std::string& file_name = "nvr-server.jsonl");
// line 의 키를 그대로 한 줄로 쓰고 "ts"(ISO-8601 UTC)를 더한다. init 전에는 콘솔에만 쓴다. 쓰기 전에 mask() 를 거친다.
void json(const nlohmann::json& line);
// 일반 문자열 로그(get()->info(...) 등)도 포매터에서 maskText() 를 거친다.
std::shared_ptr<spdlog::logger> get();

// 필드 이름 기준 차단 + 값 기준 정규화. 중첩 객체 · 배열까지 본다(객체의 키 자체는 바꾸지 않는다).
// 이름 규칙(대소문자 무시):
//  - password · passphrase · token · ticket · authorization · cookie · secret · private_key:
//    이름이 그 낱말이거나, 그 낱말로 끝나거나(admin_password · sessionToken · newpassword),
//    그 낱말 + '_' 또는 '-' 로 시작하면(password_hash · token-value) 값을 통째로 "***" 로 바꾼다.
//  - key · kek · dek(짧아서 다른 낱말에 섞이고 식별자 필드가 많다):
//    이름이 그 낱말이거나, 낱말 경계('_' · '-' · '.' · 소문자→대문자)에서 그 낱말로 끝날 때만 본다
//    (api_key · node_kek · wrappedDek). key_id · kek_id · keys_count · hotkey · monkey 는 보지 않는다.
//    또 값이 숫자 · 불리언이면 두고(has_key: true · min_key: 3) 문자열 · 객체 · 배열만 "***" 로 바꾼다.
//  - 차단되지 않은 문자열 값은 모두 maskText() 를 거친다.
void mask(nlohmann::json& line);

// 값 기준 정규화:
//  - rtsp:// · rtsps:// · http:// · https:// URL 의 userinfo(user:pw@)를 지운다. 권한부는 '/' '?' '#' 공백 따옴표
//    '<' '>' 에서 끝나고 그 안의 마지막 '@' 까지를 지운다(비밀번호에 인코딩하지 않은 '@' 가 있어도 지운다).
//  - SOAP UsernameToken 의 <*:Password …>…</*:Password> · <*:Nonce …>…</*:Nonce> 본문을 "***" 로 바꾼다.
//  - 'Authorization:'(대소문자 무시, Proxy-Authorization 포함) 뒤 줄 끝(\r · \n)까지의 본문을 "***" 로 바꾼다.
//  - 16진수 64자(32바이트) 이상 연속 문자열은 앞 4자 + '…' 만 남긴다(63자 이하는 둔다).
std::string maskText(std::string_view text);
// 할당을 줄이는 형태: 바꿀 것이 있으면 out 에 결과를 쓰고 true, 없으면 out 을 건드리지 않고 false.
bool maskText(std::string_view text, std::string& out);

}  // namespace nvr::log
