#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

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

// 로그 지점이 직접 가리지 않아도 파일에 비밀이 남지 않는다(PRD R22.3 '로그').
TEST(Log, MasksSecretsInJsonAndTextLines) {
  auto dir = std::filesystem::temp_directory_path() / ("nvrcore-log-" + Uuid::generate().str());
  log::init(dir, "info", "m.jsonl");
  const std::string hex(64, 'c');
  log::json({{"event", "login"},
             {"admin_password", "Pw-Planted-1"},
             {"req", {{"headers", {"Authorization: Basic UGxhbnRlZA==", "Host: h"}}}},
             {"url", "rtsp://admin:Cam-Planted-2@10.0.0.9:554/s"}});
  log::get()->info("open rtsp://admin:{}@10.0.0.9/s kek {} Authorization: Bearer {}", "Cam-Planted-3", hex,
                   "Tok-Planted-4");
  log::get()->info("clean line {}", 7);
  log::get()->flush();

  std::ifstream in(dir / "m.jsonl");
  std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  for (auto planted : {"Pw-Planted-1", "UGxhbnRlZA==", "Cam-Planted-2", "Cam-Planted-3", "Tok-Planted-4"})
    EXPECT_EQ(all.find(planted), std::string::npos) << planted;
  EXPECT_EQ(all.find(hex), std::string::npos);

  in.seekg(0);
  in.clear();
  std::string line;
  std::vector<std::string> lines;
  while (std::getline(in, line)) lines.push_back(line);
  ASSERT_EQ(lines.size(), 3u);
  auto j = nlohmann::json::parse(lines[0]);  // 가린 뒤에도 올바른 JSON 이다
  EXPECT_EQ(j["admin_password"], "***");
  EXPECT_EQ(j["req"]["headers"][0], "Authorization: ***");
  EXPECT_EQ(j["req"]["headers"][1], "Host: h");
  EXPECT_EQ(j["url"], "rtsp://10.0.0.9:554/s");
  EXPECT_EQ(lines[1], "open rtsp://10.0.0.9/s kek cccc\xE2\x80\xA6 Authorization: ***");
  EXPECT_EQ(lines[2], "clean line 7");

  log::get()->sinks().clear();
  in.close();
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}
