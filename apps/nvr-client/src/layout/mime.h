#pragma once
// 드래그 앤 드롭 MIME 형식(계약 10). 본문은 UTF-8 JSON.
//   application/x-nvr-camera {"cameras":["id",…]}
//   application/x-nvr-tile   {"tab":"t1","r":0,"c":0,"camera":"id"|null,"window":"main"|"<window id>"}
//   application/x-nvr-tab    {"tab":"t1"}
// make* 는 새 QMimeData 를 돌려준다(QDrag::setMimeData 가 소유권을 가져간다).
// parse* 는 형식이 없거나 JSON · 필드가 틀리면 nullopt.
#include <optional>

#include <QMimeData>
#include <QString>
#include <QStringList>

namespace nvr::client::layout {

inline constexpr char kCameraMimeType[] = "application/x-nvr-camera";
inline constexpr char kTileMimeType[] = "application/x-nvr-tile";
inline constexpr char kTabMimeType[] = "application/x-nvr-tab";

struct TileMime {
  QString tab;
  int r = 0, c = 0;
  std::optional<QString> camera;  // 빈 타일이면 nullopt
  QString window = QStringLiteral("main");
  friend bool operator==(const TileMime&, const TileMime&) = default;
};

// cameras 는 비어 있지 않은 id 1개 이상
QMimeData* makeCameraMime(const QStringList& cameras);
std::optional<QStringList> parseCameraMime(const QMimeData* mime);

QMimeData* makeTileMime(const TileMime& tile);
std::optional<TileMime> parseTileMime(const QMimeData* mime);

QMimeData* makeTabMime(const QString& tab);
std::optional<QString> parseTabMime(const QMimeData* mime);

}  // namespace nvr::client::layout
