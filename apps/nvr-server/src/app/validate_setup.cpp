#include "app/validate_setup.h"

namespace nvr::server::app {

// 결과 파일을 만들지 않고 2 — 설치 관리자는 이것을 "지원하지 않음"으로 보고 기본 검사로 돌아간다.
int runValidateSetup(const std::vector<std::string>&) { return 2; }

}  // namespace nvr::server::app
