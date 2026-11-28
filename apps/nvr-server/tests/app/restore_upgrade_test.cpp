// nvr-server --restore-upgrade <백업>(PRD R22.12 업그레이드 6): 새 판 확인이 실패하면 설치판이 백업해 둔 **옛 판** 실행 파일로
// 부른다. 서비스를 멈추고 프로그램 폴더를 백업과 같게(새 판에만 있던 파일은 지움), 설정 · DB · 키를 되돌리고 recindex 는 지운
// 뒤(옛 판이 다시 만든다) 서비스를 다시 시작한다. 백업 모양이 틀리면 아무것도 바꾸지 않는다.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <vector>

#include "app/restore_upgrade.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using namespace nvr::server;

namespace {

void put(const fs::path& p, const std::string& body) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << body;
}
std::string get(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

struct Fixture {
  nvr::test::TempDir tmp;
  fs::path data = tmp.path() / "data", program = tmp.path() / "program", backup = data / "upgrade" / "1.2.0-20261128T000000Z";
  std::vector<std::string> calls;
  app::RestoreServiceOps ops() {
    app::RestoreServiceOps o;
    o.stop = [this] { calls.push_back("stop"); return true; };
    o.start = [this] { calls.push_back("start"); return true; };
    o.program_dir = [this] { return program; };
    return o;
  }
  void makeBackup() {
    put(backup / "program" / "nvr-server.exe", "old exe");
    put(backup / "program" / "kcrypto.dll", "old dll");
    put(backup / "config" / "nvr-server.json", R"({"log":{"level":"info"}})");
    put(backup / "db" / "nvr.db", "old nvr");
    put(backup / "db" / "audit.db", "old audit");
    put(backup / "keys" / "keys.db", "old keys");
  }
  void makeNewInstall() {
    put(program / "nvr-server.exe", "new exe");
    put(program / "kcrypto.dll", "new dll");
    put(program / "only-in-new.dll", "new only");
    put(data / "nvr-server.json", R"({"log":{"level":"debug"}})");
    put(data / "nvr.db", "new nvr");
    put(data / "nvr.db-wal", "new wal");
    put(data / "audit.db", "new audit");
    put(data / "recindex.db", "new recindex");
    put(data / "keys" / "keys.db", "new keys");
    put(data / "keys" / "only-new.bin", "x");
  }
};

}  // namespace

TEST(RestoreUpgrade, PutsTheOldProgramConfigDatabasesAndKeysBack) {
  Fixture f;
  f.makeBackup();
  f.makeNewInstall();
  std::ostringstream out;
  ASSERT_EQ(app::restoreUpgrade(f.backup, f.ops(), out), 0) << out.str();
  EXPECT_EQ(f.calls, (std::vector<std::string>{"stop", "start"}));
  EXPECT_EQ(get(f.program / "nvr-server.exe"), "old exe");
  EXPECT_EQ(get(f.program / "kcrypto.dll"), "old dll");
  EXPECT_FALSE(fs::exists(f.program / "only-in-new.dll")) << "새 판에만 있던 파일이 남았다";
  EXPECT_EQ(get(f.data / "nvr-server.json"), R"({"log":{"level":"info"}})");
  EXPECT_EQ(get(f.data / "nvr.db"), "old nvr");
  EXPECT_FALSE(fs::exists(f.data / "nvr.db-wal")) << "새 판의 WAL 이 옛 DB 에 섞인다";
  EXPECT_EQ(get(f.data / "audit.db"), "old audit");
  EXPECT_FALSE(fs::exists(f.data / "recindex.db")) << "recindex 는 옛 판이 다시 만든다";
  EXPECT_EQ(get(f.data / "keys" / "keys.db"), "old keys");
  EXPECT_FALSE(fs::exists(f.data / "keys" / "only-new.bin"));
  EXPECT_NE(out.str().find("rolled_back"), std::string::npos);
}

// 백업 모양이 틀리면(program · config · db 중 하나라도 없음) 서비스도 멈추지 않고 아무것도 바꾸지 않는다.
TEST(RestoreUpgrade, IncompleteBackupChangesNothing) {
  Fixture f;
  f.makeBackup();
  f.makeNewInstall();
  fs::remove_all(f.backup / "db");
  std::ostringstream out;
  EXPECT_EQ(app::restoreUpgrade(f.backup, f.ops(), out), 1);
  EXPECT_TRUE(f.calls.empty());
  EXPECT_EQ(get(f.program / "nvr-server.exe"), "new exe");
  EXPECT_EQ(get(f.data / "nvr.db"), "new nvr");
  EXPECT_NE(out.str().find("backup_incomplete"), std::string::npos);
}

// 서비스를 멈추지 못하면(파일이 잠김) 되돌리지 않는다.
TEST(RestoreUpgrade, StopFailureChangesNothing) {
  Fixture f;
  f.makeBackup();
  f.makeNewInstall();
  auto ops = f.ops();
  ops.stop = [] { return false; };
  std::ostringstream out;
  EXPECT_EQ(app::restoreUpgrade(f.backup, ops, out), 1);
  EXPECT_EQ(get(f.program / "nvr-server.exe"), "new exe");
}

// 리뷰 bcfc MINOR(총괄) — 지우기 전에 대상이 설치 폴더인지 본다. 빈 경로 · 드라이브 뿌리 · 따옴표 없는 서비스 등록에서 잘린
// 경로(설치 표식 nvr-server 실행 파일이 없음) · 데이터 폴더 표식(nvr-server.json)이 없으면 서비스를 멈추지도 지우지도 않고 1.
TEST(RestoreUpgrade, RefusesToWipeAProgramDirThatIsNotTheInstall) {
  for (const char* which : {"root", "truncated"}) {
    Fixture f;
    f.makeBackup();
    f.makeNewInstall();
    const fs::path truncated = f.tmp.path() / "pf" / "Program";  // f.program(소문자 program)과 Windows 에서 겹치지 않게  // "...\Program Files\Open NVR" 를 따옴표 없이 읽으면 잘린 꼴
    put(truncated / "other-app.dll", "남의 파일");
    const fs::path target = std::string(which) == "root" ? f.tmp.path().root_path() : truncated;
    auto ops = f.ops();
    ops.program_dir = [target] { return target; };
    std::ostringstream out;
    EXPECT_EQ(app::restoreUpgrade(f.backup, ops, out), 1) << which << " " << out.str();
    EXPECT_NE(out.str().find("program_dir_unsafe"), std::string::npos) << out.str();
    EXPECT_TRUE(f.calls.empty()) << which << " — 서비스를 멈췄다";
    EXPECT_EQ(get(truncated / "other-app.dll"), "남의 파일");
    EXPECT_EQ(get(f.data / "nvr.db"), "new nvr");
  }
}

TEST(RestoreUpgrade, RefusesWhenTheDataDirHasNoConfig) {
  Fixture f;
  f.makeBackup();
  f.makeNewInstall();
  fs::remove(f.data / "nvr-server.json");  // 백업이 데이터 폴더 밖으로 옮겨졌거나 엉뚱한 곳 — <백업>/../.. 가 데이터 폴더가 아니다
  std::ostringstream out;
  EXPECT_EQ(app::restoreUpgrade(f.backup, f.ops(), out), 1) << out.str();
  EXPECT_NE(out.str().find("data_dir_unsafe"), std::string::npos) << out.str();
  EXPECT_TRUE(f.calls.empty());
  EXPECT_EQ(get(f.data / "nvr.db"), "new nvr");
  EXPECT_EQ(get(f.program / "only-in-new.dll"), "new only");
}
