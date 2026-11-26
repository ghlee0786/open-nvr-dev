// nvr-server 의 판 분리(PRD R22.14): 개발 판은 --data-dir · --port-base 로 기본값을 덮어써 뜨고 첫 실행에 자체 서명 인증서를
// 만든다. 다른 판의 경로 · 포트 · 서비스 등록 인자는 시작 전에 거부한다(설치판은 --config 만 받는다).
#include <gtest/gtest.h>

#include <asio.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrcore/edition.h"
#include "support/port_slot.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using nlohmann::json;
using nvr::test::utf8Path;

namespace {

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// 데이터 폴더 · 포트를 적지 않은 설정 — 그 값은 판의 기본값이나 실행 인자에서 와야 한다.
fs::path writeConfig(const fs::path& dir, const json& extra = json::object()) {
  json cfg = {{"bind", "127.0.0.1"},
              {"password_iterations", 1000},
              {"bootstrap_admin_password", "Edition-Test-Pw-2026!"},
              {"bootstrap", {{"admin_username", "edition.admin"}}}};
#ifdef NVR_INSECURE_DEV
  // 개발 빌드는 시험 모드의 패스프레이즈 KWK, 그 밖은 플랫폼 기본 공급자(시험 모드를 거부한다, PRD R1.5).
  cfg.update({{"test_mode", true}, {"key_store", {{"provider", "test-passphrase"}, {"test_passphrase", "시험 패스프레이즈"}}}});
#endif
  cfg.update(extra);
  fs::create_directories(dir);
  const fs::path f = dir / "nvr-server.json";
  std::ofstream(f, std::ios::binary) << cfg.dump(2);
  return f;
}

// 끝날 때까지 기다린 종료 코드와 출력(표준 출력 · 오류).
std::pair<int, std::string> runToEnd(const fs::path& dir, const std::vector<std::string>& args) {
  fs::create_directories(dir);
  const fs::path out = dir / "run.out";
  int rc = -1;
  {
    nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, out);
    rc = p.wait(120000).value_or(-1);
  }
  return {rc, readAll(out)};
}

bool listening(uint16_t port) {
  asio::io_context io;
  asio::ip::tcp::socket s(io);
  asio::error_code ec;
  s.connect({asio::ip::make_address("127.0.0.1"), port}, ec);
  return !ec;
}

// --port-base 의 포트(base + 80 · 81 · 443 · 444)는 한 블록(50개)에 다 들어가지 않으므로 allocatePort 로 받을 수 없다.
// 그 포트가 걸친 슬롯 블록들의 잠금을 이 시험이 직접 쥔다 — 다른 시험 · worktree 는 그 블록을 받지 못한다.
struct PortBaseLease {
  int base = 0;
  std::vector<nvr::test::slots::FileLock> locks;
};

// 후보 base = 각 블록 시작 - 가장 낮은 판 오프셋. cursor 는 다음에 볼 후보(다시 부르면 그다음부터 본다).
std::optional<PortBaseLease> leasePortBase(const nvr::Edition& ed, size_t& cursor) {
  namespace slots = nvr::test::slots;
  const nvr::EditionPorts off = ed.portsFromBase(0);
  std::vector<int> offsets = {off.rest, off.media, off.peer};
  if (off.plain) offsets.push_back(off.plain);
  const int lowest = *std::min_element(offsets.begin(), offsets.end());
  auto blockOf = [](int port) -> std::optional<std::pair<int, int>> {
    const int rel = port - slots::kFirstPort, in_slot = rel % slots::kSlotSize;
    if (rel < 0 || rel / slots::kSlotSize >= slots::kSlotCount || in_slot < slots::kScriptPorts) return std::nullopt;
    return std::pair{rel / slots::kSlotSize, (in_slot - slots::kScriptPorts) / slots::kBlockSize};
  };
  for (; cursor < size_t{slots::kSlotCount} * slots::kBlocksPerSlot; ++cursor) {
    const int s = static_cast<int>(cursor) / slots::kBlocksPerSlot, b = static_cast<int>(cursor) % slots::kBlocksPerSlot;
    PortBaseLease lease{slots::blockBase(s, b) - lowest, {}};
    std::set<std::pair<int, int>> blocks;
    bool fits = true;
    for (int o : offsets) {
      auto blk = blockOf(lease.base + o);
      if (!blk) fits = false;
      else blocks.insert(*blk);
    }
    if (!fits) continue;
    for (auto [bs, bb] : blocks) {
      // 이름 규칙은 support/port_slot.cpp 의 blockLockPath 와 같다(계약 1: slot-NN-block-B.lock).
      char name[32];
      std::snprintf(name, sizeof name, "slot-%02d-block-%d.lock", bs, bb);
      auto lock = slots::FileLock::tryAcquire(slots::lockDir() / "port-slots" / name);
      if (!lock) break;
      lease.locks.push_back(std::move(*lock));
    }
    if (lease.locks.size() != blocks.size()) continue;
    ++cursor;
    return lease;
  }
  return std::nullopt;
}

}  // namespace

TEST(EditionServer, DevServerUsesArgumentsAndMakesSelfSignedCertificate) {
  const nvr::Edition& ed = nvr::Edition::current();
  if (!ed.isDev()) GTEST_SKIP() << "개발 판 빌드에서만 --data-dir · --port-base 를 받는다";
  nvr::test::TempDir tmp;
  const fs::path cfg = writeConfig(tmp.path());
  const fs::path data = tmp.path() / "data";

  // --port-base 의 포트는 슬롯 블록(PortBaseLease)의 잠금을 쥔 동안만 쓴다. 슬롯 규칙 밖 프로그램과 겹쳐 못 뜨면
  // 다른 블록으로 다시 해 본다.
  size_t cursor = 0;
  for (int attempt = 0; attempt < 5; ++attempt) {
    const std::optional<PortBaseLease> lease = leasePortBase(ed, cursor);
    ASSERT_TRUE(lease) << "--port-base 포트가 모두 들어가는 빈 슬롯 블록이 없다";
    const int base = lease->base;
    ASSERT_FALSE(ed.rejectPortBase(base)) << *ed.rejectPortBase(base);
    const nvr::EditionPorts ports = ed.portsFromBase(static_cast<uint16_t>(base));
    const fs::path out = tmp.path() / ("server" + std::to_string(attempt) + ".out");
    nvr::test::Process p(fs::path(NVR_SERVER_EXE),
                         {"--config", utf8Path(cfg), "--data-dir", utf8Path(data), "--port-base", std::to_string(base)},
                         out);
    const bool up = nvr::test::waitUntil(
        [&] { return !p.running() || (listening(ports.rest) && listening(ports.media)); }, std::chrono::seconds(90));
    if (!up || !p.running()) continue;
    // 설치 마법사 없이 첫 실행에 데이터 폴더에 자체 서명 인증서가 생기고, 로그도 --data-dir 아래로 간다.
    EXPECT_TRUE(fs::exists(data / "tls" / "active.pem"));
    EXPECT_TRUE(fs::exists(data / "logs"));
    EXPECT_NE(readAll(out).find("server.dev_self_signed"), std::string::npos) << readAll(out);
    return;
  }
  FAIL() << "nvr-server 가 --port-base 대역에서 뜨지 않았다";
}

TEST(EditionServer, DevServerRejectsInstalledNamespace) {
  const nvr::Edition& ed = nvr::Edition::current();
  if (!ed.isDev()) GTEST_SKIP() << "개발 판 빌드 시험";
  const nvr::Edition installed(nvr::EditionKind::Installed);
  nvr::test::TempDir tmp;

  {
    auto [rc, out] = runToEnd(tmp.path() / "svc", {"--install-service"});
    EXPECT_EQ(rc, 2) << out;
    EXPECT_NE(out.find("--install-service"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "a", {{"data_dir", "data"}});
    auto [rc, out] =
        runToEnd(tmp.path() / "a", {"--config", utf8Path(cfg), "--port-base", std::to_string(installed.portBase())});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 포트"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "b", {{"data_dir", utf8Path(installed.defaultDataDir())}});
    auto [rc, out] = runToEnd(tmp.path() / "b", {"--config", utf8Path(cfg)});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 폴더"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "c", {{"data_dir", "data"}, {"api_port", installed.defaultPorts().rest}});
    auto [rc, out] = runToEnd(tmp.path() / "c", {"--config", utf8Path(cfg)});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 포트"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "d");
    auto [rc, out] = runToEnd(tmp.path() / "d", {"--config", utf8Path(cfg), "--instance", "../up"});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("인스턴스"), std::string::npos) << out;
  }
}

TEST(EditionServer, InstalledServerAcceptsOnlyConfig) {
  const nvr::Edition& ed = nvr::Edition::current();
  if (ed.isDev()) GTEST_SKIP() << "설치판 빌드 시험";
  nvr::test::TempDir tmp;
  for (const char* opt : {"--data-dir", "--instance", "--port-base"}) {
    auto [rc, out] = runToEnd(tmp.path() / (std::string(opt).substr(2)), {opt, "x"});
    EXPECT_EQ(rc, 2) << opt << "\n" << out;
    EXPECT_NE(out.find(opt), std::string::npos) << out;
  }
}
