#pragma once
// S15 단축키 · 명령 팔레트의 화면 없는 규칙 — 시험이 위젯 없이 본다.
//   범위 위계(S15-03): 전역 ⊃ 라이브 ⊃ 그리드 ⊃ PTZ, 재생 · 알람(· 그리드 편집 · 설정)은 전역 바로 아래.
//   같은 범위이거나 한쪽이 다른 쪽 안이면 같은 키(앞부분이 겹치는 키도 — P 와 P 다음 숫자) 금지, 나란한 범위(라이브 · 재생)는 허용. Esc 는 단계별 처리라 예외.
//   ActionRegistry 의 충돌 규칙(같은 범위 · 한쪽 전역)보다 범위가 넓다 — 이 검사를 통과한 키맵은 레지스트리도 받아들인다.
//   명령 팔레트 미리보기(S15-01): 동작 · 카메라 · 그룹 · 지역 · 탭 · 북마크 · 시각 표현을 한 검색으로 묶어 무리(group)로 낸다.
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
// 필터 단추 이름 9개(전체 + 위계 8개). 레지스트리에 아직 없는 범위(그리드 편집 · 설정)도 이름은 있다 — 고르면
// 표가 비고 "이 범위에 등록된 동작 없음" 을 보인다.
QStringList scopeFilterNames();
// 필터 이름 → 범위. "전체" 와 레지스트리에 없는 범위는 nullopt.
std::optional<actions::Scope> scopeFromName(const QString& name);

// 이름으로 본 범위 위계(설계의 8개 범위 — 레지스트리에 없는 그리드 편집 · 설정 포함). 모르는 이름은 전역 바로 아래.
QStringList designScopeChain(const QString& scope);
bool designScopesRelated(const QString& a, const QString& b);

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

// ---------------------------------------------------------------- 키맵 표의 행(와이어프레임 defs 한 줄)
//   레지스트리는 키마다 동작이 하나지만(grid.layout.1x1 … 8x8) 와이어프레임 표는 한 줄로 묶는다("분할 프리셋 1~8번째 ·
//   Ctrl+1…8"). 묶음은 멤버가 둘 이상 등록돼 있을 때만 만든다. 충돌 · 바꾼 키 수 · 고르기는 이 줄 단위로 센다.

// 와이어프레임 이름(있으면). "작업 공간: 재생" → "재생 작업 공간" 처럼 표 · 팔레트에 보이는 이름.
QString displayName(const actions::ActionDef& d);

struct KeymapEntry {
  QString id;            // 묶음 id(grid.layout · ptz.preset …) 또는 동작 id
  QString name;          // 표에 보이는 이름
  actions::Scope scope = actions::Scope::Global;
  QStringList members;   // 동작 id(묶음이 아니면 자기 하나)
  bool isGroup() const { return members.size() > 1; }
};

// 줄을 만든다(묶음은 첫 멤버 자리에). 순서 = 범위(scopeOrder) → 와이어프레임 defs 순서(designKeymap) → 등록 순서.
QList<KeymapEntry> keymapEntries(const QList<actions::ActionDef>& defs);
// 동작 id → 그 동작이 든 줄 id(없으면 빈 문자열)
QString entryIdOf(const QList<KeymapEntry>& entries, const QString& action_id);
const KeymapEntry* findEntry(const QList<KeymapEntry>& entries, const QString& id);
// 줄의 멤버 키(멤버 순서)
QList<QKeySequence> entryKeys(const KeymapEntry& e, const QHash<QString, QKeySequence>& keys);
QList<QKeySequence> entryDefaults(const KeymapEntry& e, const QList<actions::ActionDef>& defs);
// 줄 키 이름: "Ctrl+1…8" · "Alt+1…9" · "방향키" · "숫자패드 8 2 4 6" · "J K L" · "P 다음 숫자" · "Ctrl+Shift+→ / ←"
QString entryKeyLabel(const QList<QKeySequence>& keys);

struct EntryConflict {
  QString a, b;               // 줄 id(표 순서로 a 가 먼저)
  QList<QKeySequence> keys;   // 겹치는 키
  friend bool operator==(const EntryConflict&, const EntryConflict&) = default;
};
QList<EntryConflict> findEntryConflicts(const QList<KeymapEntry>& entries, const QHash<QString, QKeySequence>& keys);
// 줄 id 의 키를 candidate 로 바꾸면 부딪힐 다른 줄 id 들
QStringList entryConflictsFor(const QList<KeymapEntry>& entries, const QHash<QString, QKeySequence>& keys,
                              const QString& entry_id, const QList<QKeySequence>& candidate);
// 충돌 띠의 키 이름 — 와이어프레임처럼 셋 이상이면 "Ctrl+1…8", 아니면 " · " 로 잇는다
QString conflictKeyLabel(const QList<QKeySequence>& keys);
// [바꾸기] 가 고칠 줄 — 더 깊은 범위(같으면 b)
QString deeperEntry(const QList<KeymapEntry>& entries, const EntryConflict& c);
// 기본 키와 다른 줄 수(와이어프레임 "바꾼 키 n")
int changedEntryCount(const QList<KeymapEntry>& entries, const QList<actions::ActionDef>& defs,
                      const QHash<QString, QKeySequence>& keys);

// 키 바꾸기 띠의 고르기 — 기본 키 다음에 설계한 대안 키(와이어프레임 defs[].opts). 예: 스냅샷 S / Ctrl+Shift+S,
// 탭 순환 Ctrl+R / Ctrl+Shift+R, 탭 닫기 Ctrl+W / Ctrl+F4.
struct KeyChoice {
  QList<QKeySequence> keys;
  bool is_default = false;
};
QList<KeyChoice> keyChoices(const KeymapEntry& e, const QList<actions::ActionDef>& defs);
// 키를 눌러 바꿀 수 있는 줄인가 — 하나짜리 줄 · 숫자 묶음(Ctrl+1…8 · Alt+1…9 · 프리셋)
bool acceptsKeyPress(const KeymapEntry& e, const QList<actions::ActionDef>& defs);
// 누른 키 → 그 줄의 새 키. 숫자 묶음은 숫자를 누르면 같은 수식 키 + 1…n, 다른 키를 누르면 "그 키 다음 숫자".
std::optional<QList<QKeySequence>> keysFromPress(const KeymapEntry& e, const QList<actions::ActionDef>& defs,
                                                 QKeyCombination press);

// 인쇄용 요약(HTML 표) — 범위 순서대로 범위 · 동작 · 키(표와 같은 줄 단위)
QString summaryHtml(const QList<actions::ActionDef>& defs, const QHash<QString, QKeySequence>& keys);

// ---------------------------------------------------------------- 설계 기본 키맵
//   와이어프레임 defs(56줄) + 스토리보드 기본 키맵 표의 지연 표시 겹치기(Ctrl+Shift+I). 스토리보드: "기본 키맵 — 범위 안에서
//   겹치는 키 없음 · 기본 키맵도 같은 검사를 단위 시험으로". 표 줄 순서와 설계 · 레지스트리 차이(designGaps)의 기준이다.

struct DesignRow {
  QString id;      // 와이어프레임 id(ws.live · live.rotate …)
  QString scope;   // 범위 이름(전역 · 라이브 · 그리드 · PTZ · 재생 · 그리드 편집 · 알람 · 설정)
  QString name;
  QList<QKeySequence> keys;  // 기본 키(묶음은 여러 개)
  bool stepwise = false;     // Esc — 한 단계씩
  QString entry;             // 이 클라이언트 키맵 표의 줄 id(레지스트리 · 묶음). 빈 문자열 = 대응하는 등록 동작 없음
};
const QList<DesignRow>& designKeymap();

struct DesignConflict {
  QString a, b;  // 설계 id(표 순서로 a 가 먼저)
  QList<QKeySequence> keys;
};
// overrides = 설계 id → 바꾼 키(와이어프레임 pick). 같은 위계 규칙 · Esc 제외.
QList<DesignConflict> findDesignConflicts(const QList<DesignRow>& rows, const QHash<QString, QList<QKeySequence>>& overrides = {});

// 설계와 레지스트리(지금 등록된 동작)의 차이 — 화면이 고칠 수 없는 공용 변경 요청의 근거.
struct DesignGap {
  enum class Kind { Missing, Key, Scope } kind = Kind::Missing;
  QString row;    // 설계 id
  QString entry;  // 표 줄 id(Missing 이면 빈 문자열)
  QString detail; // "설계 숫자패드 + − · 등록 + −" 처럼
};
QList<DesignGap> designGaps(const QList<KeymapEntry>& entries, const QList<actions::ActionDef>& defs);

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
  struct Region {
    QString id, path;     // path = "주차장 › 지상 A구역"
    QStringList cameras;  // 이 지역과 아래 지역의 카메라
  };
  struct Bookmark {
    QString id, title, camera, camera_name;
    QDateTime at;
  };
  QList<Action> actions;
  QList<Camera> cameras;
  QList<Group> groups;
  QList<Region> regions;
  QList<Bookmark> bookmarks;
  QList<Tab> tabs;
  QStringList grid_cameras;  // 지금 탭 그리드의 카메라
  QDateTime now;
};

struct PaletteEntry {
  enum class Kind {
    Action, CameraLive, CameraPlayback, GroupPlayback, RegionPlayback, Bookmark, Tab, TimePlayback, TimeEvents,
    Screen  // 동작으로 등록되지 않은 화면 진입(순환 규칙 편집 = grid.edit). id = 의도 id.
  };
  Kind kind = Kind::Action;
  QString id;  // 동작 · 카메라 · 그룹 · 지역 · 북마크 · 탭 id · 화면 의도 id(시각은 비움)
  QString label, meta;
  QKeySequence key;
  bool enabled = true;
  QDateTime at;          // 시각 항목
  QStringList cameras;   // 재생 · 검색 대상
};

struct PaletteGroup {
  QString title;  // 시각 · 카메라 · 북마크 · 동작 · 탭
  QList<PaletteEntry> entries;
};

// 무리 순서: 시각 → 카메라(카메라 → 그룹 → 지역) → 북마크 → 동작 → 탭. 무리마다 최대 per_group 개.
// 끝말 " 재생" · " 라이브" 는 카메라 · 그룹을 그 모드로 고른다("주차 재생" = 주차 카메라 재생 + 재생 동작).
// 재생 모드의 첫 카메라만 "· 재생 (오늘)" — Enter 가 여는 날을 보인다(와이어프레임 qdefs). 작업 공간 동작은
// "재생 작업 공간으로". 검색어가 "순환 · 규칙 · 그리드 편집" 에 맞으면 "순환 규칙 편집"(그리드 편집) 화면 항목.
QList<PaletteGroup> paletteGroups(const QString& query, const PaletteSources& src, int per_group = 3);

// 팔레트 항목을 고르면 부를 화면 의도(id 와 인자). 동작 · 탭은 의도가 아니므로 빈 id.
QPair<QString, QVariantMap> paletteIntent(const PaletteEntry& e);

}  // namespace nvr::client::screens::shortcuts
