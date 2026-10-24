#include "layout/mime.h"

#include "common/json_util.h"
#include "layout/grid_engine.h"

namespace nvr::client::layout {
namespace {

using nlohmann::json;

QMimeData* makeMime(const char* type, const json& body) {
  auto* mime = new QMimeData;
  mime->setData(QString::fromLatin1(type), toBytes(body));
  return mime;
}

// 그 형식이 있고 JSON 객체일 때만
std::optional<json> readMime(const QMimeData* mime, const char* type) {
  if (!mime || !mime->hasFormat(QString::fromLatin1(type))) return std::nullopt;
  auto j = parseJson(mime->data(QString::fromLatin1(type)));
  if (!j || !j->is_object()) return std::nullopt;
  return j;
}

bool nonEmptyString(const json& v) { return v.is_string() && !v.get<std::string>().empty(); }

}  // namespace

QMimeData* makeCameraMime(const QStringList& cameras) {
  json ids = json::array();
  for (const QString& id : cameras) ids.push_back(ss(id));
  return makeMime(kCameraMimeType, {{"cameras", std::move(ids)}});
}

std::optional<QStringList> parseCameraMime(const QMimeData* mime) {
  auto j = readMime(mime, kCameraMimeType);
  if (!j) return std::nullopt;
  auto it = j->find("cameras");
  if (it == j->end() || !it->is_array() || it->empty()) return std::nullopt;
  QStringList out;
  for (const json& id : *it) {
    if (!nonEmptyString(id)) return std::nullopt;
    out << qs(id.get<std::string>());
  }
  return out;
}

QMimeData* makeTileMime(const TileMime& tile) {
  return makeMime(kTileMimeType, {{"tab", ss(tile.tab)},
                                  {"r", tile.r},
                                  {"c", tile.c},
                                  {"camera", tile.camera ? json(ss(*tile.camera)) : json(nullptr)},
                                  {"window", ss(tile.window)}});
}

std::optional<TileMime> parseTileMime(const QMimeData* mime) {
  auto j = readMime(mime, kTileMimeType);
  if (!j) return std::nullopt;
  const json tab = j->value("tab", json()), r = j->value("r", json()), c = j->value("c", json());
  const json camera = j->value("camera", json()), window = j->value("window", json("main"));
  if (!nonEmptyString(tab) || !r.is_number_integer() || !c.is_number_integer()) return std::nullopt;
  auto inGrid = [](const json& v) { return v.get<int64_t>() >= 0 && v.get<int64_t>() < kMaxGridDim; };
  if (!inGrid(r) || !inGrid(c)) return std::nullopt;
  if (!camera.is_null() && !nonEmptyString(camera)) return std::nullopt;
  if (!nonEmptyString(window)) return std::nullopt;
  TileMime t;
  t.tab = qs(tab.get<std::string>());
  t.r = r.get<int>();
  t.c = c.get<int>();
  if (camera.is_string()) t.camera = qs(camera.get<std::string>());
  t.window = qs(window.get<std::string>());
  return t;
}

QMimeData* makeTabMime(const QString& tab) { return makeMime(kTabMimeType, {{"tab", ss(tab)}}); }

std::optional<QString> parseTabMime(const QMimeData* mime) {
  auto j = readMime(mime, kTabMimeType);
  if (!j) return std::nullopt;
  const json tab = j->value("tab", json());
  if (!nonEmptyString(tab)) return std::nullopt;
  return qs(tab.get<std::string>());
}

}  // namespace nvr::client::layout
