#pragma once
// 화면 모듈 설치 목록 — 모듈마다 screens/<모듈>/install.cpp 에 installX 하나를 둔다.
// installX 는 로그인 뒤 한 번 불리며 ctx.host(ScreenHost)로 화면 · 메뉴 · 의도를 등록한다.
// 화면 카드는 자기 모듈의 install.cpp 만 채운다 — 이 목록과 AppController 는 고치지 않는다.
#include "screens/screen_context.h"

namespace nvr::client::screens {

void installLogin(const ScreenContext& ctx);  // screens/login/install.cpp
void installCameraTree(const ScreenContext& ctx);  // screens/camera_tree/install.cpp
void installLive(const ScreenContext& ctx);  // screens/live/install.cpp
void installPlayback(const ScreenContext& ctx);  // screens/playback/install.cpp
void installGridEditor(const ScreenContext& ctx);  // screens/grid_editor/install.cpp
void installMultimonitor(const ScreenContext& ctx);  // screens/multimonitor/install.cpp
void installExport(const ScreenContext& ctx);  // screens/export/install.cpp
void installEventSearch(const ScreenContext& ctx);  // screens/event_search/install.cpp
void installHealth(const ScreenContext& ctx);  // screens/health/install.cpp
void installDiscovery(const ScreenContext& ctx);  // screens/discovery/install.cpp
void installCameraSettings(const ScreenContext& ctx);  // screens/camera_settings/install.cpp
void installRegionGroup(const ScreenContext& ctx);  // screens/region_group/install.cpp
void installRoles(const ScreenContext& ctx);  // screens/roles/install.cpp
void installStorageCluster(const ScreenContext& ctx);  // screens/storage_cluster/install.cpp
void installShortcuts(const ScreenContext& ctx);  // screens/shortcuts/install.cpp
void installAlarm(const ScreenContext& ctx);  // screens/alarm/install.cpp
void installEmap(const ScreenContext& ctx);  // screens/emap/install.cpp
void installAudit(const ScreenContext& ctx);  // screens/audit/install.cpp
void installRules(const ScreenContext& ctx);  // screens/rules/install.cpp

// AppController 가 부른다. 순서는 의미가 없어야 한다(의도는 invoke 할 때 찾는다).
inline void installAll(const ScreenContext& ctx) {
  installLogin(ctx);
  installCameraTree(ctx);
  installLive(ctx);
  installPlayback(ctx);
  installGridEditor(ctx);
  installMultimonitor(ctx);
  installExport(ctx);
  installEventSearch(ctx);
  installHealth(ctx);
  installDiscovery(ctx);
  installCameraSettings(ctx);
  installRegionGroup(ctx);
  installRoles(ctx);
  installStorageCluster(ctx);
  installShortcuts(ctx);
  installAlarm(ctx);
  installEmap(ctx);
  installAudit(ctx);
  installRules(ctx);
}

}  // namespace nvr::client::screens
