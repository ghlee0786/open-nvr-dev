#pragma once
// nvr-server --restore-upgrade <백업>(PRD R22.12 업그레이드 6). 설치판이 새 판 확인(--verify-install · --migrate · 서비스 시작 ·
// 상태 확인)에 실패하면 백업해 둔 **옛 판** 실행 파일(<백업>\program\nvr-server.exe)로 부른다 — 새 판 코드에 기대지 않는다.
// 백업 모양(설치판 BackupForUpgrade): <data>\upgrade\<옛 판>-<UTC>\{program\ · config\nvr-server.json · db\*.db(recindex 빼고) · keys\}.
// 순서: 백업 확인(program · config · db 가 없으면 아무것도 안 하고 1) → 지울 대상 확인(프로그램 폴더에 nvr-server 실행 파일 ·
// 데이터 폴더에 nvr-server.json 이 없거나 빈 경로 · 드라이브 뿌리면 program_dir_unsafe · data_dir_unsafe 로 1) → 서비스 정지(실패하면 1) → 프로그램 폴더를 백업과 같게
// (새 판에만 있던 파일 지움) → 설정 · DB(WAL · SHM 포함 — 새 판 것은 지움) · keys 되돌림 · recindex 지움(옛 판이 다시 만든다) →
// on_restored(감사 system.upgrade{result: rolled_back}) → 서비스 시작. 출력 JSON {result, reason?, backup}.
#include <filesystem>
#include <functional>
#include <ostream>

namespace nvr::server::app {

struct RestoreServiceOps {
  std::function<bool()> stop;                            // 서비스 정지(이미 멈췄으면 true)
  std::function<bool()> start;                           // 서비스 시작
  std::function<std::filesystem::path()> program_dir;    // 되돌릴 프로그램 폴더(서비스 등록의 실행 파일 폴더)
  std::function<void(const std::filesystem::path& data_dir)> on_restored;  // 감사(서비스 시작 전, 비면 없음)
};
// 플랫폼 서비스 조작(restore_upgrade_win.cpp · _linux.cpp)
RestoreServiceOps platformRestoreOps();

int restoreUpgrade(const std::filesystem::path& backup, const RestoreServiceOps& ops, std::ostream& out);

}  // namespace nvr::server::app
