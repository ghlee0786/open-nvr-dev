#pragma once
// 시동 자체시험(PRD R21.7 · R21.8) — kc_init 과 자기 패키지 무결성(매니페스트, nvrintegrity — 서버와 같은 검증 · 판정).
//   Refuse  = 로그인 화면에서 멈추고 사유를 보인다 · 서버로 로그인하지 않는다(서명 · own 파일 문제, 인증 구성의 LGPL 문제,
//             kc_init 실패, 설치판인데 매니페스트 없음)
//   Modified = LGPL 라이브러리(Qt · FFmpeg)만 바뀌었고 일반 구성 — 경고 · 「비평가 구성」 을 보이고 계속
//   Unverified = 개발 판이라 매니페스트가 없다(빌드 폴더에서 바로 돈다) — 그대로 계속
//   Pass
// 프로파일은 기계 설정 client-machine.json 의 최상위 profile(PRD 2913 · 설치 관리자 MachineJson, 없으면 standard).
#include <filesystem>

#include <QString>
#include <QStringList>

#include "nvrintegrity/integrity_service.h"

namespace nvr::client::app {

struct StartupCheck {
  enum class Result { Pass, Unverified, Modified, Refuse };
  Result result = Result::Pass;
  QString message;  // 로그인 화면에 보일 한 줄(Pass · Unverified 는 비어 있다)
};

// 기계 설정 파일의 프로파일 — 파일이 없거나 profile 이 없으면 standard, 모르는 값 · 문자열이 아니면 nullopt(설정 오류 → 거부).
std::optional<integrity::Profile> machineProfileFrom(const QString& path);

// 순수 판정(시험용). manifest_found 가 false 면 report 는 보지 않는다.
StartupCheck judgeStartup(bool kc_ok, bool manifest_found, bool require_manifest, const integrity::Report& report,
                          integrity::Profile profile);

// 운영: kc_init · 실행 파일 폴더(없으면 그 부모)의 매니페스트 · client-machine.json 의 프로파일 · 판(개발 판은 매니페스트 없어도 됨)
// Manual = 정보 창의 [지금 검증] — kc_init 대신 kc_selftest(운영 중 재시험)로 돈다. 작업 스레드에서 불러도 된다(kcrypto 는 스레드 안전).
enum class StartupRun { Startup, Manual };
StartupCheck runStartupCheck(StartupRun run = StartupRun::Startup);

// 마지막 runStartupCheck 결과(정보 창의 무결성 구성 줄 — V5). 아직 돌지 않았으면 nullopt.
std::optional<StartupCheck> lastStartupCheck();

// manifest.json 이 있는 설치 폴더 — 실행 파일 폴더, 거기 없고 부모에 있으면 부모
std::filesystem::path installDir();

}  // namespace nvr::client::app
