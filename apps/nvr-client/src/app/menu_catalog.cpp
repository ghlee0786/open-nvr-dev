#include "app/menu_catalog.h"

#include <QHash>

namespace nvr::client::app {
namespace {

MenuItem item(const char* id, const char* icon = "") { return {QString::fromLatin1(id), QString::fromLatin1(icon), {}, {}}; }

MenuItem submenu(const char* title, const char* icon, MenuGroups groups) {
  return {{}, QString::fromLatin1(icon), QString::fromUtf8(title), std::move(groups)};
}

// 번호가 붙은 같은 꼴의 동작(그리드 n×n · PTZ 프리셋 · 모니터로 보내기). 등록되지 않은 번호는 buildMenu 가 건너뛴다.
std::vector<MenuItem> numbered(const char* pattern, int from, int to, const char* icon = "") {
  std::vector<MenuItem> out;
  for (int n = from; n <= to; ++n) out.push_back({QString::fromLatin1(pattern).arg(n), QString::fromLatin1(icon), {}, {}});
  return out;
}

std::vector<MenuSpec> build() {
  const std::vector<MenuItem> screen = {{kScreenItems, {}, {}, {}}};
  std::vector<MenuItem> grids = {item("grid.layout.1x1", "square"), item("grid.layout.2x2", "grid-four"),
                                 item("grid.layout.3x3", "grid-nine")};
  for (const MenuItem& m : numbered("grid.layout.%1x%1", 4, 8)) grids.push_back(m);
  return {
      {QStringLiteral("파일"),
       {{item("export.open", "export"), item("download.open", "download-simple"), item("export.requests", "clipboard-text")},
        screen,
        {item("app.lock", "lock-simple"), item("alarm.logout", "sign-out")},
        {item("app.quit", "power")}}},
      {QStringLiteral("보기"),
       {{item("workspace.live", "video-camera"), item("workspace.playback", "play-circle"),
         item("workspace.events", "magnifying-glass"), item("workspace.settings", "gear"),
         item("workspace.diagnostics", "pulse")},
        {item("app.palette", "command"), item("app.fullscreen", "corners-out"), item("theme.toggle", "circle-half")},
        {item("live.events.toggle", "sidebar-simple"), item("live.latency_overlay", "gauge")},
        {submenu("그리드", "grid-four", {grids, {item("grid.merge"), item("grid.unmerge")}}),
         submenu("탭", "app-window",
                 {{item("tab.new", "plus"), item("tab.close", "x"), item("tab.rename", "pencil-simple")},
                  {item("tab.next", "caret-right"), item("tab.prev", "caret-left")},
                  {item("tab.rotation.toggle", "arrows-clockwise"), item("live.undo", "arrow-counter-clockwise")}})},
        screen}},
      {QStringLiteral("카메라"),
       {{item("camera.add", "plus-circle"), item("tree.search", "magnifying-glass")},
        {item("live.snapshot", "camera"), item("live.replay", "clock-counter-clockwise"), item("live.audio", "speaker-high"),
         item("live.zoom", "magnifying-glass-plus")},
        {item("tile.maximize", "arrows-out"), item("tile.restore", "arrows-in"), item("tile.clear", "eraser")},
        {submenu("PTZ", "",
                 {{item("ptz.up", "arrow-up"), item("ptz.down", "arrow-down"), item("ptz.left", "arrow-left"),
                   item("ptz.right", "arrow-right")},
                  {item("ptz.zoom_in", "magnifying-glass-plus"), item("ptz.zoom_out", "magnifying-glass-minus")},
                  numbered("ptz.preset.%1", 1, 9)})},
        screen}},
      {QStringLiteral("재생"),
       {{item("playback.toggle", "play-pause"), item("playback.reverse", "rewind"), item("playback.stop", "stop"),
         item("playback.forward", "play")},
        {item("playback.frame.prev", "skip-back"), item("playback.frame.next", "skip-forward")},
        {item("playback.speed.down", "caret-double-left"), item("playback.speed.up", "caret-double-right")},
        {item("playback.event.prev"), item("playback.event.next"), item("playback.day.start", "arrow-line-left"),
         item("playback.day.end", "arrow-line-right")},
        {item("playback.goto_time", "clock"), item("playback.date", "calendar")},
        {item("timeline.zoom_in", "magnifying-glass-plus"), item("timeline.zoom_out", "magnifying-glass-minus")},
        {item("playback.bookmark", "bookmark-simple"), item("playback.snapshot_panel", "images"),
         item("playback.export", "export")},
        screen}},
      {QStringLiteral("이벤트"),
       {{item("workspace.events", "magnifying-glass")},
        {item("alarm.ack", "check"), item("alarm.ack_all", "checks"), item("alarm.done", "check-circle"),
         item("alarm.false_alarm", "x-circle"), item("alarm.next", "arrow-down")},
        {item("alarm.handover", "handshake")},
        screen}},
      // 도구 = 명령 팔레트로 이미 닿는 도구 성격의 동작. '보기' · '창' 과 같은 QAction 을 함께 쓴다.
      {QStringLiteral("도구"),
       {{item("app.palette", "command"), item("settings.page.shortcuts", "keyboard")},
        {item("live.latency_overlay", "gauge"), item("workspace.diagnostics", "pulse"), item("window.tool.health", "heartbeat")},
        screen}},
      // 관리 = 설정 페이지(ScreenHost::addSettingsPage 가 settings.page.<id> 를 등록해 설정 묶음 이름으로 넣는다)
      {QStringLiteral("관리"), {screen}},
      {QStringLiteral("창"),
       {{item("window.detach.new", "app-window"), item("window.detach.next", "arrow-right"),
         item("window.detach.prev", "arrow-left")},
        [] {
          std::vector<MenuItem> send = numbered("window.send.%1", 1, 9, "monitor");
          // 체크 항목은 아이콘 칸에 체크 표시가 그려지므로 아이콘을 두지 않는다
          send.push_back(item("window.send.fullscreen"));
          return send;
        }(),
        {item("monitors.arrange", "layout")},
        screen}},
      {QStringLiteral("도움말"), {{item("help.shortcuts", "keyboard")}, {item("help.about", "info")}, screen}},
  };
}

// 화면 모듈이 만드는 동작 id 의 아이콘(설정 페이지 · 도구 창)
const QHash<QString, QString>& dynamicIcons() {
  static const QHash<QString, QString> icons = {
      {QStringLiteral("settings.page.camera"), QStringLiteral("video-camera")},
      {QStringLiteral("settings.page.privacy"), QStringLiteral("eye-slash")},
      {QStringLiteral("settings.page.discovery"), QStringLiteral("plus-circle")},
      {QStringLiteral("settings.page.region_group"), QStringLiteral("tree-structure")},
      {QStringLiteral("settings.page.roles"), QStringLiteral("users")},
      {QStringLiteral("settings.page.rules"), QStringLiteral("lightning")},
      {QStringLiteral("settings.page.shortcuts"), QStringLiteral("keyboard")},
      {QStringLiteral("settings.page.storage"), QStringLiteral("hard-drives")},
      {QStringLiteral("settings.page.cluster"), QStringLiteral("stack")},
      {QStringLiteral("settings.page.audit"), QStringLiteral("list-checks")},
      {QStringLiteral("window.tool.alarm"), QStringLiteral("bell")},
      {QStringLiteral("window.tool.emap"), QStringLiteral("map-trifold")},
      {QStringLiteral("window.tool.health"), QStringLiteral("heartbeat")},
  };
  return icons;
}

void collectIcons(const MenuGroups& groups, QHash<QString, QString>& out) {
  for (const auto& group : groups)
    for (const MenuItem& m : group) {
      if (!m.submenu.isEmpty()) collectIcons(m.groups, out);
      else if (!m.icon.isEmpty() && !out.contains(m.id)) out.insert(m.id, m.icon);
    }
}

}  // namespace

const std::vector<MenuSpec>& menuCatalog() {
  static const std::vector<MenuSpec> catalog = build();
  return catalog;
}

QString menuIcon(const QString& action_id) {
  static const QHash<QString, QString> icons = [] {
    QHash<QString, QString> out = dynamicIcons();
    for (const MenuSpec& spec : menuCatalog()) collectIcons(spec.groups, out);
    return out;
  }();
  return icons.value(action_id);
}

}  // namespace nvr::client::app
