#include "nvrcore/log.h"

#include <mutex>

#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "nvrcore/time.h"

namespace nvr::log {

namespace {

constexpr size_t kMaxFileBytes = 10u << 20;
constexpr size_t kMaxFiles = 5;

std::mutex g_mu;
std::shared_ptr<spdlog::logger> g_logger;

// json() 이 이미 mask() 를 거친 줄을 쓰는 중이다. 로거는 동기식이라 포매터가 같은 스레드에서 돈다.
// 직렬화된 JSON 에 maskText 를 다시 걸면 'Authorization:' 규칙이 줄 끝까지 지워 JSON 이 깨지므로 건너뛴다.
thread_local bool t_premasked = false;

// 일반 문자열 로그를 maskText 로 정규화한 뒤 "%v" 로 쓴다(줄 자체가 JSON 이므로 spdlog 머리말을 붙이지 않는다).
// 싱크를 감싸지 않고 포매터에 둔 것은 init 이 싱크를 직접 만들고 시험이 sinks() 를 비우기 때문이다.
class MaskingFormatter final : public spdlog::formatter {
 public:
  void format(const spdlog::details::log_msg& msg, spdlog::memory_buf_t& dest) override {
    thread_local std::string scratch;
    if (t_premasked || !maskText(std::string_view(msg.payload.data(), msg.payload.size()), scratch))
      return inner_.format(msg, dest);
    spdlog::details::log_msg masked = msg;
    masked.payload = spdlog::string_view_t(scratch.data(), scratch.size());
    inner_.format(masked, dest);
  }
  std::unique_ptr<spdlog::formatter> clone() const override { return std::make_unique<MaskingFormatter>(); }

 private:
  spdlog::pattern_formatter inner_{"%v"};
};

std::shared_ptr<spdlog::logger> makeConsoleLogger() {
  auto l = std::make_shared<spdlog::logger>("nvr", std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
  l->set_formatter(std::make_unique<MaskingFormatter>());
  return l;
}

}  // namespace

void init(const std::filesystem::path& dir, const std::string& level, const std::string& file_name) {
  std::filesystem::create_directories(dir);
  auto file = std::make_shared<spdlog::sinks::rotating_file_sink_mt>((dir / file_name).string(), kMaxFileBytes, kMaxFiles);
  auto console = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
  auto l = std::make_shared<spdlog::logger>("nvr", spdlog::sinks_init_list{file, console});
  l->set_formatter(std::make_unique<MaskingFormatter>());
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
  mask(j);
  j["ts"] = isoUtc(nowUs());
  // 줄에 "level" 이 있으면 그 수준으로 쓴다(없으면 info).
  auto lvl = spdlog::level::info;
  if (auto it = j.find("level"); it != j.end() && it->is_string())
    lvl = spdlog::level::from_str(it->get<std::string>());
  auto text = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  t_premasked = true;
  get()->log(lvl, text);
  t_premasked = false;
}

}  // namespace nvr::log
