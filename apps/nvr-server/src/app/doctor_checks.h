#pragma once
// 자가 진단 점검(PRD R22.2 · 작업 목록 O13). 순수 논리다 — OS 조회는 IHostProbe 로만 하고, 설정 · 파일 · kcrypto 에서
// 읽는 값은 호출 쪽(doctor.cpp)이 DoctorInput 에 채운다. 시험은 가짜 IHostProbe(tests/app/fake_host_probe.h)로 오설정을 넣는다.
// 결과는 doctor.h 의 DoctorItem{key, result: ok|warn|fail, reason}(PRD 2537 계약 그대로 — 고칠 방법은 reason 끝에 붙인다).
//
// key(고정 — S18 "운영 환경" 카드 · 시험이 본다). 첫 묶음(이 판): service_account · acl.program · acl.data · acl.keys ·
// acl.logs · forbidden_config · bootstrap_files · kcrypto(원격 데스크톱 remote_desktop 은 doctor.cpp). 다음 묶음: integrity ·
// tls_cert · mgmt_terminals · firewall · time_sync · update_policy · power · volume(그리고 GET /system/doctor · 시동 진단).
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "app/doctor.h"
#include "app/host_probe.h"
#include "app/service_host.h"

namespace nvr::server::app {

// 남아 있으면 실패인 부트스트랩 · 평문 비밀 파일(R22.2 · R22.13). <data> 기준 상대 경로.
inline const std::vector<std::string>& bootstrapSecretFiles() {
  static const std::vector<std::string> k = {"bootstrap-admin-password.txt", "admin-password.txt", "pfx-password.txt",
                                             "keys/passphrase.txt"};
  return k;
}

struct DoctorInput {
  // 콘솔(--doctor)에서 돌면 실행 계정은 서비스가 아니라 콘솔 사용자다 — 판정 대신 경고로 둔다.
  bool console = false;
  std::string service_account;          // "NT SERVICE\<서비스 이름>"(serviceAccountName)
  std::vector<FolderAclPlan> acl_plan;  // planFolderAcls — 차례: 프로그램 · <data> · <data>/keys · 로그

  // 금지 설정(출시 빌드)
  bool tls_enabled = true;
  bool test_mode = false;
  bool test_passphrase = false;               // key_store.test_passphrase · test-passphrase 공급자
  bool bootstrap_password_in_config = false;  // 설정의 bootstrap_admin_password 가 비어 있지 않다
  std::vector<std::string> leftover_files;    // bootstrapSecretFiles() 가운데 남아 있는 것

  bool kc_approved = false;  // kc_get_state() == KC_STATE_APPROVED
};

// 첫 묶음 점검 8개(차례 고정). reason 에 비밀 값은 넣지 않는다.
std::vector<DoctorItem> runDoctorChecks(const DoctorInput& in, IHostProbe& probe);

}  // namespace nvr::server::app
