#pragma once
// 캔버스(docs/designs/wireframes/Roles.dc.html)와 같은 가짜 데이터 — 사용자 8명 · 프로파일 6종 · 지역 트리 · 그룹 1개.
// 권한 맵 행 순서도 캔버스와 같다: 0 전체 · 1 본관동 · 2 정문 · 3 정문 PTZ-01 · 4 101호 · BulletCam1 · 5 1층 로비 ·
// 6 로비 DomeCam1 · 7 별관동 · 8 주차장 · 9 그룹 · Group1 정문 감시.
// 저장 · 잠금 해제 · 비밀번호 초기화는 받은 본문을 그대로 반영한다(서버처럼 role.update 뒤 새 값을 돌려준다).
#include <map>
#include <string>

#include <QDateTime>
#include <nlohmann/json.hpp>

#include "support/fake_http_server.h"

namespace nvr::client::test::roles_canvas {

using nlohmann::json;
using Response = FakeHttpServer::Response;

// 캔버스 base: 본관동 = 라이브 · 재생 · PTZ · 이벤트 · 북마크 허용, BulletCam1 재생 거부, 그룹 = 라이브 · 이벤트 허용
constexpr int kRegionAllow = 1 | 2 | 8 | 64 | 512;
constexpr int kGroupAllow = 1 | 64;

struct Data {
  std::map<std::string, json> roles;
  json users = json::array();
  bool lock_policy = true;   // 프로파일 JSON 에 lock_mode 를 돌려준다
  bool lock_state = true;    // 사용자 JSON 에 locked_until_us 를 돌려준다
  int put_status = 200;

  Data() {
    const qint64 now_us = QDateTime::currentMSecsSinceEpoch() * 1000;
    auto builtin = [](const char* id, const char* name, json global, json rules) {
      return json{{"id", id}, {"name", name}, {"builtin", true}, {"global", std::move(global)}, {"camera_rules", std::move(rules)},
                  {"playback_limit_hours", 0}, {"ptz_priority", 50}, {"session_limit", 0}, {"allowed_ips", json::array()},
                  {"lock_mode", "screen"}, {"idle_lock_minutes", 30}, {"work_hours", "always"}};
    };
    const json all_bits = json::array({{{"scope", "all"}, {"target", ""}, {"allow", 1023}, {"deny", 0}}});
    roles["sysadmin"] = builtin("sysadmin", "시스템관리자", {"system.config", "user.manage", "role.manage"}, all_bits);
    roles["secadmin"] = builtin("secadmin", "보안관리자", {"user.manage", "role.manage"}, json::array());
    roles["operator"] = builtin("operator", "운영자", json::array(),
                                json::array({{{"scope", "all"}, {"target", ""}, {"allow", 1 | 2 | 4 | 8 | 64 | 512}, {"deny", 0}}}));
    roles["viewer"] = builtin("viewer", "관제요원", json::array(),
                              json::array({{{"scope", "all"}, {"target", ""}, {"allow", 1 | 8 | 64}, {"deny", 0}}}));
    roles["gate"] = {{"id", "gate"},
                     {"name", "정문 관제요원"},
                     {"builtin", false},
                     {"global", {"camera.discover"}},
                     {"camera_rules", json::array({{{"scope", "region"}, {"target", "r1"}, {"allow", kRegionAllow}, {"deny", 0}},
                                                   {{"scope", "camera"}, {"target", "c2"}, {"allow", 0}, {"deny", 2}},
                                                   {{"scope", "group"}, {"target", "g1"}, {"allow", kGroupAllow}, {"deny", 0}}})},
                     {"playback_limit_hours", 72},
                     {"ptz_priority", 50},
                     {"session_limit", 1},
                     {"allowed_ips", {"10.0.1.0/24"}},
                     {"lock_mode", "operation"},
                     {"idle_lock_minutes", 30},
                     {"work_hours", "shift"}};
    roles["auditor"] = builtin("auditor", "감사자", {"audit.view"}, json::array());

    auto user = [](const char* id, const char* username, const char* name, json roles_of) {
      return json{{"id", id}, {"username", username}, {"display_name", name}, {"roles", std::move(roles_of)}, {"enabled", true},
                  {"must_change_password", false}, {"locked_until_us", 0}};
    };
    users.push_back(user("u-admin", "admin", "관리자", {"sysadmin"}));
    users.push_back(user("u-lee", "lee.sec", "이보안", {"secadmin"}));
    users.push_back(user("u-kim", "kim.operator", "김관제", {"operator"}));
    users.push_back(user("u-park", "park.op", "박관제", {"gate", "viewer"}));
    users.push_back(user("u-yoon", "yoon.op", "윤관제", {"gate"}));
    json choi = user("u-choi", "choi.op", "최관제", {"gate"});
    choi["locked_until_us"] = now_us + 600'000'000LL;  // 10분 잠금
    choi["failed_count"] = 5;
    users.push_back(choi);
    users.push_back(user("u-jung", "jung.audit", "정감사", {"auditor"}));
    json vendor = user("u-vendor", "vendor01", "외부업체", {"viewer"});
    vendor["expires_us"] = now_us + 6LL * 86'400'000'000LL;  // 6일 뒤 만료
    users.push_back(vendor);
  }

  json rolesJson() const {
    json out = json::array();
    for (const char* id : {"sysadmin", "secadmin", "operator", "viewer", "gate", "auditor"}) {
      json r = roles.at(id);
      if (!lock_policy) r.erase("lock_mode"), r.erase("idle_lock_minutes"), r.erase("work_hours");
      out.push_back(r);
    }
    return out;
  }
  json usersJson() const {
    json out = users;
    if (!lock_state)
      for (json& u : out) u.erase("locked_until_us"), u.erase("failed_count");
    return out;
  }

  void install(FakeHttpServer& http) {
    http.route("GET", "/api/v1/roles", [this](const auto&) { return Response::json(200, rolesJson()); });
    http.route("GET", "/api/v1/users", [this](const auto&) { return Response::json(200, usersJson()); });
    http.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "r1"}, {"parent_id", ""}, {"name", "본관동"}, {"sort", 1}},
                                              {{"id", "r2"}, {"parent_id", "r1"}, {"name", "정문"}, {"sort", 1}},
                                              {{"id", "r3"}, {"parent_id", "r1"}, {"name", "1층 로비"}, {"sort", 2}},
                                              {{"id", "r4"}, {"parent_id", ""}, {"name", "별관동"}, {"sort", 2}},
                                              {{"id", "r5"}, {"parent_id", ""}, {"name", "주차장"}, {"sort", 3}}}));
    });
    http.route("GET", "/api/v1/groups", [](const auto&) {
      return Response::json(200, json::array({{{"id", "g1"}, {"name", "Group1 정문 감시"}, {"members", {"c1", "c2"}}}}));
    });
    http.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "c1"}, {"name", "정문 PTZ-01"}, {"region_id", "r2"}, {"sort", 1}},
                                              {{"id", "c2"}, {"name", "101호 · BulletCam1"}, {"region_id", "r2"}, {"sort", 2}},
                                              {{"id", "c3"}, {"name", "로비 DomeCam1"}, {"region_id", "r3"}, {"sort", 3}}}));
    });
    http.route("PUT", "/api/v1/roles/gate", [this](const FakeHttpServer::Request& req) {
      if (put_status != 200) return Response::error(put_status, QStringLiteral("conflict"), QStringLiteral("충돌"));
      json patch = req.json();
      patch.erase("reason");
      roles["gate"].update(patch);
      return Response::json(200, roles["gate"]);
    });
    http.route("POST", "/api/v1/users/", [this](const FakeHttpServer::Request& req) {
      // /api/v1/users/{id}/unlock · /password-reset
      const QString rest = req.path.mid(QStringLiteral("/api/v1/users/").size());
      const QString id = rest.section(QLatin1Char('/'), 0, 0);
      const QString op = rest.section(QLatin1Char('/'), 1);
      for (json& u : users) {
        if (QString::fromStdString(u.value("id", "")) != id) continue;
        if (op == QLatin1String("unlock")) u["locked_until_us"] = 0, u["failed_count"] = 0;
        else if (op == QLatin1String("password-reset")) u["must_change_password"] = true, u["locked_until_us"] = 0;
        else return Response::error(404, QStringLiteral("not_found"), QStringLiteral("x"));
        return Response::json(200, {{"ok", true}});
      }
      return Response::error(404, QStringLiteral("not_found"), QStringLiteral("사용자가 없다"));
    }, true);
  }
};

}  // namespace nvr::client::test::roles_canvas
