#include "app/restore_upgrade.h"

#include <nlohmann/json.hpp>

#include "nvrcore/log.h"

namespace nvr::server::app {

namespace fs = std::filesystem;

namespace {

std::string u8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

// dst 를 src 와 같게(파일 · 폴더를 모두 지우고 복사)
void mirror(const fs::path& src, const fs::path& dst) {
  if (fs::exists(dst))
    for (const auto& e : fs::directory_iterator(dst)) fs::remove_all(e.path());
  fs::create_directories(dst);
  fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
}

bool isDbFile(const fs::path& p) {
  const std::string n = p.filename().string();
  for (const char* ext : {".db", ".db-wal", ".db-shm"})
    if (n.size() > std::char_traits<char>::length(ext) && n.ends_with(ext)) return true;
  return false;
}

// 지워도 되는 설치 폴더인가 — 비었거나 드라이브 뿌리거나 표식 파일(markers 중 하나)이 없으면 아니다. 따옴표 없는 서비스 등록에서
// 잘린 경로("...\Program" ← "...\Program Files\...")는 표식이 없어 걸린다(리뷰 bcfc MINOR).
bool installDir(const fs::path& p, std::initializer_list<const char*> markers) {
  std::error_code ec;
  if (p.empty() || !p.has_relative_path()) return false;
  for (const char* m : markers)
    if (fs::is_regular_file(p / m, ec)) return true;
  return false;
}

}  // namespace

int restoreUpgrade(const fs::path& backup, const RestoreServiceOps& ops, std::ostream& out) {
  auto finish = [&](const char* result, const std::string& reason, int rc) {
    nlohmann::json j = {{"result", result}, {"backup", u8(backup)}};
    if (!reason.empty()) j["reason"] = reason;
    nvr::log::json({{"level", rc == 0 ? "warn" : "error"}, {"event", "system.upgrade_restore"}, {"detail", j}});
    out << j.dump() << "\n";
    return rc;
  };
  std::error_code ec;
  if (!fs::is_directory(backup / "program", ec) || !fs::exists(backup / "config" / "nvr-server.json", ec) ||
      !fs::is_directory(backup / "db", ec))
    return finish("failed", "backup_incomplete", 1);
  const fs::path data = backup.parent_path().parent_path();  // <data>\upgrade\<이름>
  const fs::path program = ops.program_dir ? ops.program_dir() : fs::path();
  if (program.empty()) return finish("failed", "program_dir_unknown", 1);
  if (!installDir(program, {"nvr-server.exe", "nvr-server"})) return finish("failed", "program_dir_unsafe", 1);
  if (!installDir(data, {"nvr-server.json"})) return finish("failed", "data_dir_unsafe", 1);
  if (!ops.stop || !ops.stop()) return finish("failed", "service_stop_failed", 1);
  try {
    mirror(backup / "program", program);
    fs::copy_file(backup / "config" / "nvr-server.json", data / "nvr-server.json", fs::copy_options::overwrite_existing);
    // 새 판의 DB · WAL · SHM 을 지우고(옛 DB 에 새 WAL 이 섞이지 않게) 옛 것을 놓는다. recindex 는 캐시 — 옛 판이 다시 만든다.
    for (const auto& e : fs::directory_iterator(data))
      if (e.is_regular_file() && isDbFile(e.path())) fs::remove(e.path());
    for (const auto& e : fs::directory_iterator(backup / "db"))
      if (e.is_regular_file()) fs::copy_file(e.path(), data / e.path().filename(), fs::copy_options::overwrite_existing);
    if (fs::is_directory(backup / "keys")) mirror(backup / "keys", data / "keys");
  } catch (const std::exception& e) {
    return finish("failed", std::string("restore_failed: ") + e.what(), 1);
  }
  if (ops.on_restored) {
    try {
      ops.on_restored(data);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "system.upgrade_audit_failed"}, {"error", e.what()}});
    }
  }
  if (!ops.start || !ops.start()) return finish("failed", "service_start_failed", 1);
  return finish("rolled_back", "", 0);
}

}  // namespace nvr::server::app
