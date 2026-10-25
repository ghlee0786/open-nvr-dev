#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "nvrcore/log.h"
#include "nvrcore/uuid.h"

using namespace nvr;

TEST(Log, WritesOneJsonLinePerCall) {
  auto dir = std::filesystem::temp_directory_path() / ("nvrcore-log-" + Uuid::generate().str());
  log::init(dir, "info", "t.jsonl");
  log::json({{"cam", "c1"}, {"stage", "PLAY"}, {"t_ms", 184}, {"ok", true}});
  log::json({{"msg", "디버그는 걸러진다"}, {"level", "debug"}});
  log::json({{"msg", "두 번째 줄"}});
  log::get()->flush();

  std::ifstream in(dir / "t.jsonl");
  std::string line;
  std::vector<nlohmann::json> lines;
  while (std::getline(in, line)) lines.push_back(nlohmann::json::parse(line));
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines[0]["cam"], "c1");
  EXPECT_EQ(lines[0]["t_ms"], 184);
  EXPECT_TRUE(lines[0]["ts"].get<std::string>().ends_with("Z"));
  EXPECT_EQ(lines[1]["msg"], "두 번째 줄");

  // 파일을 닫아야 지울 수 있다(Windows). 싱크를 떼어 회전 파일을 닫는다.
  log::get()->sinks().clear();
  in.close();
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}
