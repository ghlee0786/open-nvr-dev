#pragma once
// 한 줄 JSON 로그(JSONL). 단계 플래그 로그(PRD R3.3)도 여기로 쓴다.
#include <filesystem>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace nvr::log {

// <dir>/<file_name> 회전 파일(10 MiB × 5)과 콘솔에 쓴다. level: trace|debug|info|warn|error|critical|off
// 다시 부르면 앞의 설정을 바꾼다.
void init(const std::filesystem::path& dir, const std::string& level, const std::string& file_name = "nvr-server.jsonl");
// line 의 키를 그대로 한 줄로 쓰고 "ts"(ISO-8601 UTC)를 더한다. init 전에는 콘솔에만 쓴다.
void json(const nlohmann::json& line);
std::shared_ptr<spdlog::logger> get();

}  // namespace nvr::log
