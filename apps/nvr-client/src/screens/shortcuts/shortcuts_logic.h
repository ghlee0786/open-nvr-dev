#pragma once
// S15 단축키 · 명령 팔레트의 화면 없는 규칙 — 시험이 위젯 없이 본다.
//   범위 위계(S15-03): 전역 ⊃ 라이브 ⊃ 그리드 ⊃ PTZ, 재생 · 알람(· 그리드 편집 · 설정)은 전역 바로 아래.
//   같은 범위이거나 한쪽이 다른 쪽 안이면 같은 키 금지, 나란한 범위(라이브 · 재생)는 허용. Esc 는 단계별 처리라 예외.
//   ActionRegistry 의 충돌 규칙(같은 범위 · 한쪽 전역)보다 넓다 — 이 검사를 통과한 키맵은 레지스트리도 받아들인다.
//   명령 팔레트 미리보기(S15-01): 동작 · 카메라 · 그룹 · 탭 · 시각 표현을 한 검색으로 묶어 무리(group)로 낸다.
#include <map>
#include <optional>
#include <string>

#include <QDateTime>
#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include "actions/action_registry.h"

namespace nvr::client::screens::shortcuts {

// ---------------------------------------------------------------- 범위 위계

// 바로 위 범위(전역이면 nullopt)
std::optional<actions::Scope> parentScope(actions::Scope s);
// 자기부터 전역까지(PTZ → PTZ · 그리드 · 라이브 · 전역)
QList<actions::Scope> scopeChain(actions::Scope s);
// 같은 범위이거나 한쪽이 다른 쪽 안
bool scopesRelated(actions::Scope a, actions::Scope b);
// 표의 범위 칸 — 위계 경로. 전역은 "전역", 그 밖은 전역을 빼고 바깥부터("라이브 › 그리드 › PTZ").
QString scopePath(actions::Scope s);
// 범위 필터 단추 순서: 전역 · 라이브 · 그리드 · PTZ · 재생 · 알람
QList<actions::Scope> scopeOrder();
// 필터 단추 이름 9개(전체 + 위계 8개). 레지스트리에 아직 없는 범위(그리드 편집 · 설정)도 이름은 있다.
QStringList scopeFilterNames();
// 필터 이름 → 범위. "전체" 와 레지스트리에 없는 범위는 nullopt.
std::optional<actions::Scope> scopeFromName(const QString& name);

// ---------------------------------------------------------------- 키

// Esc — 한 단계씩 닫는 순서로 처리하므로 충돌 검사에서 뺀다
bool isStepwise(const QKeySequence& key);
// 화면에 보이는 키 이름("Ctrl+Shift+S" · "Enter" · "PgDn" · "숫자패드 8"). 빈 키는 "키 없음".
QString keyLabel(const QKeySequence& key);

struct KeyConflict {
  QString a, b;  // 동작 id(등록 순서로 a 가 먼저)
  QKeySequence key;
  friend bool operator==(const KeyConflict&, const KeyConflict&) = default;
};

// keys = 동작 id → 지금(초안) 키. 없는 id 는 키 없음으로 본다.
QList<KeyConflict> findConflicts(const QList<actions::ActionDef>& defs, const QHash<QString, QKeySequence>& keys);
// id 의 키를 key 로 바꾸면 부딪힐 상대 id 들(자기 · 빈 키 · Esc 는 없음)
QStringList conflictsFor(const QList<actions::ActionDef>& defs, const QHash<QString, QKeySequence>& keys,
                         const QString& id, const QKeySequence& key);
// [바꾸기] 가 고칠 쪽 — 더 깊은 범위(같으면 b)
QString deeperOf(const QList<actions::ActionDef>& defs, const KeyConflict& c);

// 기본 키와 다른 동작만 → layout.shortcuts(PortableText, 키 없음은 "")
std::map<std::string, std::string> overridesFrom(const QList<actions::ActionDef>& defs,
                                                 const QHash<QString, QKeySequence>& keys);
// 기본 키와 다른 동작 수
int changedCount(const QList<actions::ActionDef>& defs, const QHash<QString, QKeySequence>& keys);

// 인쇄용 요약(HTML 표) — 범위 순서대로 범위 · 동작 · 키
QString summaryHtml(const QList<actions::ActionDef>& defs, const QHash<QString, QKeySequence>& keys);

// ---------------------------------------------------------------- 시각 표현

// "어제 14:30" · "오늘 9:05" · "14:30" · "-15m" · "-2h" · "-30s" · "10/21 02:41" · "2026-10-21 02:41(:05)".
// 시각이 아니면 nullopt. now 와 같은 표준시로 돌려준다.
std::optional<QDateTime> parseTimeExpression(const QString& text, const QDateTime& now);

// ---------------------------------------------------------------- 명령 팔레트 미리보기

struct PaletteSources {
  struct Action {
    QString id, name;
    actions::Scope scope = actions::Scope::Global;
    QKeySequence key;
    bool enabled = true;
  };
  struct Camera {
    QString id, name, address, region;  // region = 지역 경로("주차장 › 지상 A구역")
  };
  struct Group {
    QString id, name;
    QStringList members;
  };
  struct Tab {
    QString id, name;
    bool in_rotation = false;
    int dwell_s = 0;
    QKeySequence key;  // tab.goto.N 의 키(9번째 뒤는 없음)
  };
  QList<Action> actions;
  QList<Camera> cameras;
  QList<Group> groups;
  QList<Tab> tabs;
  QStringList grid_cameras;  // 지금 탭 그리드의 카메라
  QDateTime now;
};

struct PaletteEntry {
  enum class Kind { Action, CameraLive, CameraPlayback, GroupPlayback, Tab, TimePlayback, TimeEvents };
  Kind kind = Kind::Action;
  QString id;  // 동작 · 카메라 · 그룹 · 탭 id(시각은 비움)
  QString label, meta;
  QKeySequence key;
  bool enabled = true;
  QDateTime at;          // 시각 항목
  QStringList cameras;   // 재생 · 검색 대상
};

struct PaletteGroup {
  QString title;  // 시각 · 카메라 · 동작 · 탭
  QList<PaletteEntry> entries;
};

// 무리 순서: 시각 → 카메라(그룹 포함) → 동작 → 탭. 무리마다 최대 per_group 개.
// 끝말 " 재생" · " 라이브" 는 카메라 · 그룹을 그 모드로 고른다("주차 재생" = 주차 카메라 재생 + 재생 동작).
QList<PaletteGroup> paletteGroups(const QString& query, const PaletteSources& src, int per_group = 3);

// 팔레트 항목을 고르면 부를 화면 의도(id 와 인자). 동작 · 탭은 의도가 아니므로 빈 id.
QPair<QString, QVariantMap> paletteIntent(const PaletteEntry& e);

}  // namespace nvr::client::screens::shortcuts
