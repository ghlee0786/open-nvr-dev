#pragma once
// 설치 관리자 즉시 검사(PRD R22.13 · installer/common/code.iss 계약): <exe> --validate-setup <값 JSON> --out <결과 JSON>.
// 지금은 자리만 있다 — 본문은 --validate-setup 카드가 채운다(검사 논리는 setup_checks.h/.cpp).
#include <string>
#include <vector>

namespace nvr::server::app {

// args 는 "--validate-setup" 뒤의 인자. 설정 파일 · kc_init 없이 돈다. 종료 코드 0 통과 · 1 error 항목 · 2 인자 오류.
int runValidateSetup(const std::vector<std::string>& args);

}  // namespace nvr::server::app
