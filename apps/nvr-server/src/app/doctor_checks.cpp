#include "app/doctor_checks.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string_view>

#include "record/paths.h"

namespace nvr::server::app {
namespace {

namespace fs = std::filesystem;

bool iequals(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

std::string join(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& s : items) out += (out.empty() ? "" : "; ") + s;
  return out;
}

// reason 은 원격 데스크톱 항목과 같은 꼴: "<제목>: <본 것>" · 문제면 " — <고칠 것>" 을 붙인다(PRD 2537 계약).
DoctorItem pass(std::string key, const std::string& title, const std::string& detail = {}) {
  return {std::move(key), "ok", title + (detail.empty() ? "" : ": " + detail)};
}

DoctorItem problem(std::string key, const std::string& title, std::string result, const std::string& detail,
                   const std::string& fix) {
  return {std::move(key), std::move(result), title + ": " + detail + (fix.empty() ? "" : " — " + fix)};
}

// ---- 실행 계정(R22.1) ----

DoctorItem checkAccount(const DoctorInput& in, IHostProbe& probe) {
  const char* id = "service_account";
  const char* title = "실행 계정";
  const char* fix = "서비스를 전용 가상 서비스 계정으로 실행한다(nvr-server --install-service 로 다시 등록)";
  const HostAccount acc = probe.account();
  if (in.console)
    return problem(id, title, "warn", "콘솔 실행(" + acc.name + ") — 서비스 실행 계정은 시동 진단이 본다",
                   "서비스 시동 뒤 S18 운영 환경 카드에서 확인한다");
  if (acc.local_system) return problem(id, title, "fail", "LocalSystem 으로 실행 중: " + acc.name, fix);
  if (acc.admin) return problem(id, title, "fail", "관리자 권한으로 실행 중: " + acc.name, fix);
#ifdef _WIN32
  // Windows 는 가상 서비스 계정만 받는다(R22.1). Linux 는 서비스 사용자를 패키지가 정하므로 root 가 아니면 된다.
  if (!acc.service_account || !iequals(acc.name, in.service_account))
    return problem(id, title, "fail", "전용 서비스 계정이 아니다: " + acc.name + " (기대 " + in.service_account + ")", fix);
#endif
  return pass(id, title, acc.name);
}

// ---- 폴더 ACL(R22.1 — 설치 명령과 같은 planFolderAcls 표와 견준다) ----

// 넓은 차례. "other"(알 수 없는 조합)는 가장 넓게 본다.
int accessRank(const std::string& a) {
  static const char* order[] = {"read", "read_execute", "write", "modify", "full"};
  for (int i = 0; i < 5; ++i)
    if (a == order[i]) return i;
  return 5;
}

// Windows: 표 밖 principal(Users · Everyone · Authenticated Users …) · 표보다 넓은 권한 · 상속 켜짐.
std::vector<std::string> windowsAclProblems(const FolderAcl& acl, const FolderAclPlan& plan) {
  std::vector<std::string> bad;
  if (acl.inherits) bad.push_back("상속 켜짐");
  for (const auto& e : acl.entries) {
    const auto it = std::find_if(plan.entries.begin(), plan.entries.end(),
                                 [&](const AclEntry& p) { return iequals(p.principal, e.principal); });
    if (it == plan.entries.end())
      bad.push_back("표 밖 principal " + e.principal + "(" + e.access + ")");
    else if (accessRank(e.access) > accessRank(it->access))
      bad.push_back(e.principal + " 에 " + e.access + "(표는 " + it->access + ")");
  }
  return bad;
}

// Linux 는 principal 이 소유자 · 그룹 · other 셋뿐이라 모드 비트로 본다 — other 쓰기(keys 는 그룹 · other 모두)가 없어야 한다.
std::vector<std::string> linuxAclProblems(const FolderAcl& acl, uint32_t forbidden) {
  if (!(acl.mode & forbidden)) return {};
  char buf[8];
  std::snprintf(buf, sizeof(buf), "%04o", static_cast<unsigned>(acl.mode));
  return {std::string("모드 ") + buf + " (소유자 " + acl.owner + ")"};
}

DoctorItem checkAcl(IHostProbe& probe, const char* id, const char* title, const FolderAclPlan* plan, const char* level,
                     uint32_t linux_forbidden) {
  const char* fix = "R22.1 의 폴더 ACL 로 되돌린다(nvr-server --install-service 를 다시 실행)";
  if (!plan || plan->dir.empty()) return problem(id, title, "warn", "폴더를 정하지 못했다", fix);
  const FolderAcl acl = probe.folderAcl(plan->dir);
  const std::string where = record::utf8Path(plan->dir);
  if (!acl.exists) return problem(id, title, level, "폴더 없음: " + where, fix);
  // Windows 조회는 mode 를 0 으로 둔다(host_probe.h) — 플랫폼 갈림 없이 같은 코드로 시험한다.
  const auto bad = acl.mode != 0 ? linuxAclProblems(acl, linux_forbidden) : windowsAclProblems(acl, *plan);
  if (!bad.empty()) return problem(id, title, level, where + ": " + join(bad), fix);
  return pass(id, title, where);
}

// ---- 금지 설정 · 남은 비밀 · 암호 모듈 ----

DoctorItem checkForbidden(const DoctorInput& in) {
  std::vector<std::string> hit;
  if (!in.tls_enabled) hit.push_back("TLS 끔(tls.enabled=false)");
  if (in.test_mode) hit.push_back("test_mode");
  if (in.test_passphrase) hit.push_back("key_store.test_passphrase");
  if (hit.empty()) return pass("forbidden_config", "금지 설정");
  return problem("forbidden_config", "금지 설정", "fail", join(hit),
                 "출시 구성에서 금지된 설정을 끈다(nvr-server.json 의 tls · test_mode · key_store)");
}

DoctorItem checkBootstrapFiles(const DoctorInput& in) {
  std::vector<std::string> hit = in.leftover_files;
  if (in.bootstrap_password_in_config) hit.push_back("nvr-server.json 의 bootstrap_admin_password");
  if (hit.empty()) return pass("bootstrap_files", "남은 부트스트랩 비밀");
  return problem("bootstrap_files", "남은 부트스트랩 비밀", "fail", join(hit),
                 "첫 관리자 비밀번호를 바꾼 뒤 남은 비밀 파일 · 설정 값을 지운다(R22.13)");
}

DoctorItem checkKcrypto(const DoctorInput& in) {
  if (in.kc_approved) return pass("kcrypto", "암호 모듈", "APPROVED");
  return problem("kcrypto", "암호 모듈", "fail", "kc_get_state() 가 APPROVED 가 아니다",
                 "자체시험 실패 원인을 로그(server.kcrypto_failed)에서 보고 프로그램을 다시 설치한다");
}

const FolderAclPlan* planAt(const DoctorInput& in, size_t i) { return i < in.acl_plan.size() ? &in.acl_plan[i] : nullptr; }

}  // namespace

std::vector<DoctorItem> runDoctorChecks(const DoctorInput& in, IHostProbe& probe) {
  std::vector<DoctorItem> r;
  r.push_back(checkAccount(in, probe));
  // R22.2: keys 는 실패, 나머지 폴더는 경고. Linux 금지 비트: 프로그램 · data · logs 는 other 쓰기, keys 는 그룹 · other 모두.
  r.push_back(checkAcl(probe, "acl.program", "프로그램 폴더 ACL", planAt(in, 0), "warn", 0002));
  r.push_back(checkAcl(probe, "acl.data", "데이터 폴더 ACL", planAt(in, 1), "warn", 0002));
  r.push_back(checkAcl(probe, "acl.keys", "키 폴더 ACL", planAt(in, 2), "fail", 0077));
  r.push_back(checkAcl(probe, "acl.logs", "로그 폴더 ACL", planAt(in, 3), "warn", 0002));
  r.push_back(checkForbidden(in));
  r.push_back(checkBootstrapFiles(in));
  r.push_back(checkKcrypto(in));
  return r;
}

}  // namespace nvr::server::app
