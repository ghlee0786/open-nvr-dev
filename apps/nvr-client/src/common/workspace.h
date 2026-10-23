#pragma once
// 작업 공간(AppBar 전환 · 중앙 화면). id 는 설정 · 레이아웃 JSON 에 쓰는 문자열.
#include <optional>

#include <QString>

namespace nvr::client {

enum class Workspace { Live, Playback, Events, Settings, Diagnostics };

// "live"|"playback"|"events"|"settings"|"diagnostics"
QString workspaceId(Workspace w);
// 모르는 id 면 nullopt
std::optional<Workspace> workspaceFromId(const QString& id);
// 화면에 보이는 이름(라이브 · 재생 · 이벤트 검색 · 설정 · 진단)
QString workspaceName(Workspace w);

}  // namespace nvr::client
