#pragma once
// 동작 · 단축키(계약 11, PRD R10). 동작마다 QAction 하나(objectName = id)를 만들어 보관한다.
// 단축키가 실제로 눌리려면 조립(c11)이 창에 addAction 해야 한다 — 레지스트리는 위젯을 모른다.
// 충돌 = 같은 키(또는 앞부분이 겹치는 키)가 같은 범위에 있거나 한쪽이 Global. 비전역 범위끼리는 같은 키를 써도 된다.
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

class QAction;

namespace nvr::client::actions {

// QAction 의 동적 속성 — 지금 키(key(id), QKeySequence). 범위가 겹쳐 단축키를 떼어도(setActiveScopes) 남아 메뉴가 글자로 보인다.
inline constexpr char kMenuKeyProperty[] = "registryKey";

// 순서가 우선순위다: 비전역 범위 여럿이 함께 켜져 같은 키를 쓰면 뒤쪽(더 좁은 상황) 범위가 키를 갖는다.
enum class Scope { Global, Grid, Live, Playback, Ptz, Alarm, GridEdit, Settings };

// 전역 · 그리드 · 라이브 · 재생 · PTZ · 알람 · 그리드 편집 · 설정(그리드 편집 · 설정은 전역 바로 아래, 디자인 S15-03 · 결정 G)
QString scopeName(Scope scope);

struct ActionDef {
  QString id, name;
  QKeySequence default_key;
  Scope scope = Scope::Global;
  // 처리 안 된 키 동작(S15 — 앱 전체 Esc · 설정 저장 Ctrl+S): 단축키(QShortcut)로 걸지 않고, 안쪽 위젯이 받지 않아 주 창까지
  // 올라온 키만 실행한다(unhandledAction). 팝업 · 편집 · 페이지가 같은 키를 먼저 쓰고, 단축키 모호함이 생기지 않는다.
  bool when_unhandled = false;
};

// 같은 키이거나 한쪽이 다른 쪽의 앞부분("P" 와 "P, 1") — 짧은 쪽이 먼저 눌려 긴 쪽을 쓸 수 없다. 빈 키는 겹치지 않는다.
bool keysOverlap(const QKeySequence& a, const QKeySequence& b);

class ActionRegistry : public QObject {
  Q_OBJECT
 public:
  explicit ActionRegistry(QObject* parent = nullptr);

 protected:
  // 콤보 · 입력 칸 · 스핀 박스 · 글 편집기에 포커스가 있으면 그 위젯이 쓰는 키(화살표 · Home/End · PageUp/Down · Return/Enter · Space ·
  // Backspace · Delete, 수정키 없이)는 위젯이 먼저 받는다 — 창 단축키(tile.select.* · tile.maximize …)가 가로채지 않게(총괄 23:12)
  bool eventFilter(QObject* watched, QEvent* event) override;

 public:
  // QAction(objectName=id · text=name · shortcut=유효 키)을 만든다. Global 은 ApplicationShortcut, 나머지는
  // WindowShortcut. 이미 있는 id 면 새로 만들지 않고 있던 것을 돌려준다.
  QAction* add(const ActionDef& def);
  QAction* action(const QString& id) const;
  // 등록 순서. default_key 는 등록한 기본 키 그대로다 — 지금 키는 key(id).
  QList<ActionDef> all() const;
  // 사용자 키가 있으면 그것, 없으면 기본 키. 모르는 id 면 빈 키.
  QKeySequence key(const QString& id) const;

  // 빈 키 = 키 없음. 모르는 id · 충돌이면 false(충돌이면 *conflict_with = 상대 id). 기본 키와 같으면 덮어쓰기를 지운다.
  bool setUserKey(const QString& id, const QKeySequence& key, QString* conflict_with = nullptr);
  // 덮어쓰기(S15 키 바꾸기에서 충돌을 확인한 뒤) — key 와 충돌하는 동작들의 키를 비우고 id 에 key 를 준다.
  // keysChanged 는 한 번만 낸다. 키를 잃은 동작 id 목록을 돌려준다(모르는 id 면 빈 목록 · 아무것도 바꾸지 않는다).
  QStringList forceUserKey(const QString& id, const QKeySequence& key);
  void resetUserKey(const QString& id);
  // 사용자 키(기본 키와 다른 덮어쓰기)가 있나
  bool isCustomized(const QString& id) const;
  // 모르는 id 면 빈 ActionDef
  ActionDef def(const QString& id) const;
  // → layout.shortcuts. id → QKeySequence::PortableText("Ctrl+Shift+L"), 키 없음은 "".
  std::map<std::string, std::string> userOverrides() const;
  // 지금 덮어쓰기를 모두 버리고 overrides 로 바꾼다. 모르는 id · 잘못된 키 · 충돌은 건너뛰고 그 id 목록을 돌려준다.
  // 단, 기본 키가 바뀐 동작(지연 표시 · PTZ 프리셋)의 새 기본 키와 겹치는 덮어쓰기는 지키고 그 동작이 옛 기본 키로 물러난다.
  QStringList applyUserOverrides(const std::map<std::string, std::string>& overrides);
  // 지금 키로 충돌하는 쌍(등록 순서). add 는 충돌을 막지 않으므로 기본 키끼리의 충돌도 여기 나온다.
  QList<QPair<QString, QString>> conflicts() const;

  // Global 은 늘 켜져 있다(넣지 않아도 된다). 범위 밖 동작은 setEnabled(false), 켜진 비전역 범위끼리 같은 키면
  // Scope 순서가 앞인 쪽의 단축키를 떼어 모호한 단축키가 생기지 않게 한다(key() 는 그대로).
  void setActiveScopes(QSet<Scope> scopes);
  QSet<Scope> activeScopes() const { return active_; }
  // 범위 안이어도 끈다(화면이 정하는 조건 — 예: 고른 카메라에 권한이 없다). 범위를 다시 정해도 꺼진 채다.
  void setBlocked(const QString& id, bool blocked);

  // 단축키 도움말(F1) 데이터 — 범위 순서대로, 동작이 있는 범위만. 제목은 scopeName.
  QList<QPair<QString, QList<ActionDef>>> groupedByScope() const;
  // 켜진 처리 안 된 키 동작 가운데 지금 키가 이 한 키인 것(없으면 nullptr)
  QAction* unhandledAction(QKeyCombination key) const;

 signals:
  void keysChanged();

 private:
  struct Entry {
    ActionDef def;
    QAction* action = nullptr;
    std::optional<QKeySequence> user;
    // 기본 키가 바뀐 동작이 사용자 키에 자리를 내준 키(옛 기본 키 · 없음) — 저장하지 않는 파생 상태(결정 K), deriveYields 가 정한다
    std::optional<QKeySequence> yielded;
  };
  QKeySequence effective(int index) const;
  // keys[i] 를 각 동작의 키로 볼 때 index 의 key 와 충돌하는 첫 동작, 없으면 -1. exact 면 앞부분 겹침은 보지 않는다.
  int findConflict(int index, const QKeySequence& key, const std::vector<QKeySequence>& keys, bool exact = false) const;
  std::vector<QKeySequence> effectiveKeys() const;
  // 사용자 키가 바뀐 뒤 물러난 동작을 다시 정한다
  void deriveYields();
  // 활성 상태 · 단축키를 QAction 에 다시 반영한다
  void applyState();

  std::vector<Entry> entries_;
  QHash<QString, int> index_;
  QSet<Scope> active_;
  QSet<QString> blocked_;
};

// 계약 11 의 동작 id 전부를 한국어 이름 · R10 기본 키와 함께 등록한다.
void registerDefaults(ActionRegistry& registry);

}  // namespace nvr::client::actions
