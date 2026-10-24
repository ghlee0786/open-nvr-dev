#pragma once
// Qt ↔ nlohmann::json · std::string 변환. 문자열은 모두 UTF-8.
#include <optional>
#include <string>

#include <QByteArray>
#include <QString>
#include <nlohmann/json.hpp>

namespace nvr::client {

// JSON 이 아니면(빈 입력 포함) nullopt — 예외를 던지지 않는다.
std::optional<nlohmann::json> parseJson(const QByteArray& bytes);
QByteArray toBytes(const nlohmann::json& j);
QString qs(const std::string& s);
std::string ss(const QString& s);

}  // namespace nvr::client
