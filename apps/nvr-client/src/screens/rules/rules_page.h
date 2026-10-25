#pragma once
// 이벤트 규칙 — 설정 작업 공간의 페이지 "rules"(objectName S19). 와이어프레임 EventRules.dc.html.
//   머리줄: 이벤트 규칙 · ? · 저장 상태(저장됨 HH:mm · ● 저장 안 됨 · ✓ 저장됨 HH:mm …) · [되돌리기] [시험 실행] [저장]
//           (그 아래 저장 실패 · 고칠 곳 · 알림 띠)
//   왼쪽(S19-01): 규칙 목록(우선순위 기호 · 이름 · 사용/꺼짐 · 요약) · [+ 규칙]. rules.open {camera} 로 열면 그 카메라 거르기 칩.
//   가운데: 이름 · 사용 · 우선순위 → 트리거(S19-02, 하나라도) → 조건(S19-03, 카메라 · 시간 · 객체 · 지속 · 억제 · 무장, 모두)
//           → 동작(S19-04, 순서대로) · 시험 실행(S19-05, 모의 / 실제 출력 포함) · 최근 7일 통계 · [전후 비교] · [규칙 삭제](S19-06)
// 캔버스 r.pick 처럼 규칙을 고르면 언제나 바뀐다 — 저장하지 않은 편집본은 규칙마다 따로 남아(목록에 ● 표시) 다시 고르면 이어서 고친다.
// [+ 트리거] · [+ 조건] · [+ 동작] 은 누르면 그 자리에 고르기(콤보 · 더하기 · 취소)가 펼쳐진다(평소에는 캔버스처럼 글자 버튼만).
// 규칙 삭제는 캔버스 모양의 확인 창(RuleDeleteDialog — 영향 · [삭제] [끄기만] [취소])으로 한 번 확인한다.
// 실제 출력 포함 시험은 "경광등 · 웹훅 · 메일이 실제로 나갑니다" 확인 줄의 [실제로 실행] 을 눌러야만 보낸다(실행마다 확인).
// 서버 판정: GET /api/v1/event-rules 가 404 · 405 · 501 이면 목록은 '서버 준비 중' 이고, 새 규칙 초안 · 시험 실행은 되지만
// 저장은 '저장 실패 · 서버 준비 중' 으로 남는다(편집 유지). 403 이면 권한 없음 카드, 그 밖의 오류는 오류 카드 + 다시 시도.
// event.rule.manage 가 없으면 같은 화면을 읽기 전용으로 연다 — 입력 잠김 · [저장] · [되돌리기] 숨김(설계 S19 상태 줄),
// 삭제 · 실제 출력 시험은 비활성 + 툴팁.
// 서버 전환 중(SessionManager Reconnecting)에는 입력이 잠기고, [저장] 을 누르면(또는 저장이 연결 끊김으로 실패하면) 전환이 끝난 뒤
// 다시 보낸다(공통 규칙 '전환 뒤 다시 보냄').
// 통계(S19-06)는 GET /api/v1/alarms?from=&to=(최근 7일)의 rule_id · count · state 로 센다. 못 받으면 그 줄만 '통계 없음'.
#include <functional>

#include <QHash>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "screens/rules/rules_logic.h"

class QCheckBox;
class QComboBox;
class QDialog;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTimeEdit;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
class SessionManager;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::rules {

class SymbolLabel;

class RulesPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // event.rule.manage 권한 · 서버 전환. 없으면 편집 가능으로 본다.
    std::function<qint64()> now;             // UTC μs(시험용, 비면 지금)
  };

  explicit RulesPage(Deps deps, QWidget* parent = nullptr);

  void reload();
  // 불러오기 전이면 불러온 뒤 고른다
  void openRule(const QString& id);
  // 그 카메라가 범위에 드는 규칙만 보인다(빈 값 = 거르지 않음)
  void setCameraFilter(const QString& camera);
  void addRule();

  const Rule& draft() const { return draft_; }
  const QList<Rule>& rules() const { return rules_; }
  QList<Rule> visibleRules() const;
  bool hasDraft() const { return has_draft_; }
  bool dirty() const;
  // 지금 규칙 말고 저장하지 않은 편집본이 남은 규칙(새 규칙은 빈 id)
  QStringList unsavedOthers() const { return stash_.keys(); }
  bool readOnly() const;
  bool serverPending() const { return server_pending_; }
  bool saveQueued() const { return resend_; }
  QList<Issue> issues() const { return issues_; }
  // 최근 7일 통계를 받았나 · 그 규칙의 통계
  bool statsLoaded() const { return stats_ok_; }
  RuleStats stats(const QString& id) const { return stats_.value(id); }

  // 와이어프레임 DCLogic 핸들러와 같은 이름의 상태 전환
  void save();
  void revert();
  void runTest();     // 모의면 바로 실행, 실제 출력 포함이면 확인 줄(realAsk)을 띄운다
  void modeMock();    // 모의로 · 확인 줄 닫음
  void modeReal();    // 실제 출력 포함으로 · 확인 줄을 띄움(읽기 전용이면 무시)
  void realGo();      // 확인 줄의 [실제로 실행]
  void closeTest();   // 시험 결과 닫기
  void closeToast();  // 알림 닫기
  bool testReal() const { return test_real_; }
  bool realAsking() const { return real_ask_; }
  QDialog* askDelete();

 signals:
  void notice(const QString& text);
  // 다른 화면 열기(전후 비교 → events.search {cameras, from_us, to_us, type})
  void intentRequested(const QString& id, const QVariantMap& args);

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  // [+ …] 글자 버튼 → 누르면 그 자리에 고르기(콤보 · 더하기 · 취소)
  struct Picker {
    QPushButton* add = nullptr;
    QWidget* box = nullptr;
    QComboBox* pick = nullptr;
    QPushButton* ok = nullptr;
    QPushButton* cancel = nullptr;
  };
  Picker makePicker(const QString& prefix, const QString& text, const QString& accessible, QWidget* parent,
                    std::function<void(const QString&)> chosen);
  void closePicker(Picker& p);

  QWidget* buildToolbar();
  QWidget* buildBands();
  QWidget* buildList(QWidget* parent);
  QWidget* buildEditor(QWidget* parent);
  QWidget* buildTriggerCard(QWidget* parent);
  QWidget* buildConditionCard(QWidget* parent);
  QWidget* buildActionCard(QWidget* parent);
  QWidget* buildTestPanel(QWidget* parent);
  QWidget* buildStats(QWidget* parent);

  void applyLoaded();
  void selectRule(const QString& id);
  void stashCurrent();
  void setDraft(const Rule& base, const Rule& draft, bool fresh);
  void setDraft(const Rule& r, bool fresh) { setDraft(r, r, fresh); }
  void rebuildList();
  void fillEditor();
  void fillTriggers();
  void fillScope();
  void fillSchedule();
  void fillExtras();
  void applyCondOpen();
  void fillActions();
  void fillStats();
  void paintIcons();
  void edited();  // 입력이 draft_ 를 바꾼 뒤
  void refreshState();
  void refreshTest();
  void showIssues();
  void startTest(bool real);
  void deleteRule();
  void turnOff();
  void fail(const QString& head, const QString& reason, bool save);
  void showToast(const QString& text);
  qint64 now() const;

  Deps deps_;
  bool loaded_ = false;
  bool saving_ = false;
  bool switching_ = false;
  bool resend_ = false;  // 서버 전환이 끝나면 저장을 다시 보낸다
  bool server_pending_ = false;
  bool filling_ = false;
  bool just_saved_ = false;  // 이번에 저장함 → "✓ 저장됨 HH:mm"
  int generation_ = 0;
  int outstanding_ = 0;
  net::ApiResult list_result_;  // GET /event-rules
  nlohmann::json regions_, groups_, cameras_;
  Directory dir_;
  QList<Rule> rules_;
  Rule base_, draft_;
  bool has_draft_ = false;
  QHash<QString, Rule> stash_;  // 고르지 않은 규칙의 저장 안 한 편집본(빈 id = 새 규칙)
  QString want_;    // 불러온 뒤 고를 규칙
  QString camera_;  // 카메라 거르기
  QString fail_reason_;
  bool fail_save_ = false;  // 실패한 것이 저장이면 [다시 저장] 을 보인다(삭제는 창에서 다시)
  QList<Issue> issues_;
  QSet<int> expanded_;       // 값 입력을 펼친 동작 행
  QSet<QString> cond_open_;  // 값 입력을 펼친 조건 줄(camera · schedule · object · duration · suppress · armed)
  QSet<QString> trig_open_;  // 값 입력을 펼친 트리거 줄(camera.line · camera.io)

  QHash<QString, RuleStats> stats_;
  bool stats_ok_ = false;
  QString stats_reason_;

  bool test_real_ = false;  // 시험 방식: 실제 출력 포함
  bool real_ask_ = false;   // 실제 출력 확인 줄을 보이는 중
  int test_gen_ = 0;

  SymbolLabel* status_ = nullptr;
  SymbolLabel* switching_label_ = nullptr;
  QPushButton* revert_ = nullptr;
  QPushButton* test_ = nullptr;
  QPushButton* save_ = nullptr;
  QFrame* fail_band_ = nullptr;
  SymbolLabel* fail_head_ = nullptr;
  QLabel* fail_text_ = nullptr;
  QPushButton* retry_ = nullptr;
  QFrame* error_band_ = nullptr;
  QLabel* error_text_ = nullptr;
  QFrame* toast_ = nullptr;
  SymbolLabel* toast_text_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;

  QLabel* count_ = nullptr;
  QPushButton* add_ = nullptr;
  QPushButton* camera_chip_ = nullptr;
  ui::kit::ScreenState* list_state_ = nullptr;
  QWidget* rows_ = nullptr;
  QVBoxLayout* rows_box_ = nullptr;

  QWidget* editor_ = nullptr;
  QLabel* none_ = nullptr;
  QLineEdit* name_ = nullptr;
  QPushButton* on_ = nullptr;
  QList<QPushButton*> prio_;
  QVBoxLayout* triggers_box_ = nullptr;
  Picker trigger_picker_;
  QVBoxLayout* scope_box_ = nullptr;
  QComboBox* scope_pick_ = nullptr;
  QPushButton* scope_add_ = nullptr;
  QLabel* scope_text_ = nullptr;
  QCheckBox* always_ = nullptr;
  QCheckBox* holidays_ = nullptr;
  QWidget* schedule_edit_ = nullptr;
  QList<QPushButton*> days_;
  QTimeEdit* from_ = nullptr;
  QTimeEdit* to_ = nullptr;
  QLabel* schedule_text_ = nullptr;
  QVBoxLayout* extras_box_ = nullptr;
  Picker extra_picker_;
  QVBoxLayout* actions_box_ = nullptr;
  Picker action_picker_;
  QList<QWidget*> inputs_;  // 읽기 전용 · 저장 중 · 전환 중에 잠그는 입력(행 안의 것은 fill 때 다시 모은다)
  QList<QPointer<QWidget>> row_inputs_;

  QFrame* test_panel_ = nullptr;
  QPushButton* mode_mock_ = nullptr;
  QPushButton* mode_real_ = nullptr;
  QFrame* real_band_ = nullptr;
  QPushButton* real_go_ = nullptr;
  SymbolLabel* test_running_ = nullptr;
  QWidget* test_result_ = nullptr;
  QLabel* test_source_ = nullptr;
  QLabel* test_event_ = nullptr;
  SymbolLabel* test_verdict_ = nullptr;
  QLabel* test_note_ = nullptr;
  QVBoxLayout* test_steps_ = nullptr;
  QVBoxLayout* test_acts_ = nullptr;

  QLabel* stat_fired_ = nullptr;
  QLabel* stat_alarms_ = nullptr;
  SymbolLabel* stat_false_ = nullptr;
  QWidget* stat_values_ = nullptr;
  QLabel* stats_note_ = nullptr;
  QPushButton* compare_ = nullptr;
  QPushButton* delete_ = nullptr;
};

}  // namespace nvr::client::screens::rules
