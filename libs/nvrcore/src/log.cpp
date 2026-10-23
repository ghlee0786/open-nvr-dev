#include "nvrcore/log.h"

#include <mutex>

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "nvrcore/time.h"

namespace nvr::log {

namespace {

constexpr size_t kMaxFileBytes = 10u << 20;
constexpr size_t kMaxFiles = 5;

std::mutex g_mu;
std::shared_ptr<spdlog::logger> g_logger;

std::shared_ptr<spdlog::logger> makeConsoleLogger() {
  auto l = std::make_shared<spdlog::logger>("nvr", std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
  l->set_pattern("%v");  // 줄 자체가 JSON 이므로 spdlog 머리말을 붙이지 않는다
  return l;
}

}  // namespace

void init(const std::filesystem::path& dir, const std::string& level, const std::string& file_name) {
  std::filesystem::create_directories(dir);
  auto file = std::make_shared<spdlog::sinks::rotating_file_sink_mt>((dir / file_name).string(), kMaxFileBytes, kMaxFiles);
  auto console = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
  auto l = std::make_shared<spdlog::logger>("nvr", spdlog::sinks_init_list{file, console});
  l->set_pattern("%v");
  l->set_level(spdlog::level::from_str(level));
  // 단계 플래그 로그가 장애 분석의 근거라서 경고 이상은 곧바로 파일에 내보낸다.
  l->flush_on(spdlog::level::warn);
  std::lock_guard lk(g_mu);
  g_logger = std::move(l);
}

std::shared_ptr<spdlog::logger> get() {
  std::lock_guard lk(g_mu);
  if (!g_logger) g_logger = makeConsoleLogger();
  return g_logger;
}

void json(const nlohmann::json& line) {
  nlohmann::json j = line.is_object() ? line : nlohmann::json{{"msg", line}};
  j["ts"] = isoUtc(nowUs());
  // 줄에 "level" 이 있으면 그 수준으로 쓴다(없으면 info).
  auto lvl = spdlog::level::info;
  if (auto it = j.find("level"); it != j.end() && it->is_string())
    lvl = spdlog::level::from_str(it->get<std::string>());
  get()->log(lvl, j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

}  // namespace nvr::log
