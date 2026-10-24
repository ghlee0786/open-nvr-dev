#include "common/json_util.h"

namespace nvr::client {

std::optional<nlohmann::json> parseJson(const QByteArray& bytes) {
  auto j = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
  if (j.is_discarded()) return std::nullopt;
  return j;
}

QByteArray toBytes(const nlohmann::json& j) {
  // 잘못된 UTF-8 이 섞인 문자열 하나 때문에 요청 · 저장 전체가 예외로 끊기지 않도록 U+FFFD 로 바꾼다.
  const std::string s = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  return QByteArray(s.data(), static_cast<qsizetype>(s.size()));
}

QString qs(const std::string& s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }

std::string ss(const QString& s) { return s.toStdString(); }

}  // namespace nvr::client
