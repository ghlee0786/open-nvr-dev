#pragma once
// 설치 관리자 즉시 검사의 규칙(PRD R22.13 "검사 코드는 하나"). 입력 키 · 결과 등급 · 사유는 설치 관리자의 기본 검사
// (installer/server/open-nvr-server.iss BuiltinServerChecks · installer/common/messages.iss V_*)와 같은 뜻이다.
// 설정 파일 · 키 저장소 없이 돈다 — 값은 설치 관리자가 넘긴 문자열뿐이고, 비밀(비밀번호)은 파일 경로로만 받아
// 결과 사유에 그 내용을 넣지 않는다.
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nvr::server::app {

struct SetupItem {
  std::string key;
  std::string result;  // "ok" · "warn" · "error"
  std::string reason;  // "<항목 이름>: <사유>"(ok 는 빈 문자열)
};

// values 의 "Scope"(쉼표 키 목록 또는 "*", 없으면 "*")에 든 키만 검사한다. 검사한 키마다 문제가 없으면 ok 항목
// 하나, 있으면 문제마다 warn · error 항목 하나.
std::vector<SetupItem> checkSetup(const std::map<std::string, std::string>& values);

// 비밀 파일 내용에서 쓰는 부분 — 앞의 UTF-8 BOM 과 앞뒤 공백 · 줄바꿈(0x20 이하)을 뺀다(설치 관리자 TakeSecretFile 과 같은
// 규칙). 검사(readSecret) · --setup · 서버 첫 시동이 같은 규칙으로 읽는다(리뷰 dba1 M2).
std::string_view trimSecret(std::string_view raw);

// ---- 플랫폼 부분(setup_checks_win.cpp · setup_checks_linux.cpp)

// 경로가 있는 볼륨의 파일 시스템 이름(예 "NTFS"). NTFS 를 요구하지 않는 플랫폼이거나 모르면 nullopt.
std::optional<std::string> requiredFsMismatch(const std::filesystem::path& existing);
// 두 경로(가장 가까운 있는 상위 폴더)가 같은 드라이브 · 장치에 있는가. 모르면 false.
bool sameVolume(const std::filesystem::path& a, const std::filesystem::path& b);
// OS 가 깔린 드라이브의 루트(Windows "C:\"). 그런 구분이 없는 플랫폼은 nullopt.
std::optional<std::filesystem::path> systemVolumeRoot();
// main 이 받은 인자는 Windows 에서 ANSI 코드 페이지라 한글 경로가 깨진다 — 같은 인자를 UTF-8 로 다시 얻는다.
// 프로세스 명령줄에 "--validate-setup" 이 없으면(프로세스 안 시험) args 를 그대로 돌려준다.
std::vector<std::string> utf8ValidateArgs(const std::vector<std::string>& args);

}  // namespace nvr::server::app
