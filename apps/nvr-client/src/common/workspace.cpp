#include "common/workspace.h"

namespace nvr::client {

namespace {
constexpr Workspace kAll[] = {Workspace::Live, Workspace::Playback, Workspace::Events, Workspace::Settings,
                              Workspace::Diagnostics};
}  // namespace

QString workspaceId(Workspace w) {
  switch (w) {
    case Workspace::Live: return QStringLiteral("live");
    case Workspace::Playback: return QStringLiteral("playback");
    case Workspace::Events: return QStringLiteral("events");
    case Workspace::Settings: return QStringLiteral("settings");
    case Workspace::Diagnostics: return QStringLiteral("diagnostics");
  }
  return {};
}

std::optional<Workspace> workspaceFromId(const QString& id) {
  for (Workspace w : kAll)
    if (workspaceId(w) == id) return w;
  return std::nullopt;
}

QString workspaceName(Workspace w) {
  switch (w) {
    case Workspace::Live: return QStringLiteral("라이브");
    case Workspace::Playback: return QStringLiteral("재생");
    case Workspace::Events: return QStringLiteral("이벤트 검색");
    case Workspace::Settings: return QStringLiteral("설정");
    case Workspace::Diagnostics: return QStringLiteral("진단");
  }
  return {};
}

}  // namespace nvr::client
