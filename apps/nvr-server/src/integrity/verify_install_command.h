#pragma once
// nvr-server --verify-install(PRD R22.12 업그레이드 5 · R21.8): 설치 폴더의 매니페스트 서명 · 파일을 검증한다. 설치판이 새 판을
// 깐 직후에 부르고 0 이 아니면 업그레이드를 되돌린다. 설치판은 매니페스트를 늘 넣으므로 없으면 실패다.
#include <filesystem>
#include <ostream>

#include <nvrintegrity/integrity_service.h>

namespace nvr::server::integrity {

// 판정이 pass · modified(standard 구성의 LGPL 라이브러리 교체 — 서버도 시작한다)면 0, refuse 면 1. out 에 JSON
// {verdict: pass · modified · refuse, profile, product:{ok, signature_ok, issues}}.
int runVerifyInstall(const std::filesystem::path& install_dir, nvr::integrity::Mode mode, nvr::integrity::Profile profile,
                     std::ostream& out);

}  // namespace nvr::server::integrity
