#pragma once
// 카메라 추가 마법사 — 설정 작업 공간의 페이지 "discovery"(camera.add · Ctrl+Shift+D 가 연다).
//   머리: 카메라 추가 · ? · 요약 · [닫기] / 단계: 1 검색 → 2 인증 · 기능 조사 → 3 지역 · 그룹 → 4 녹화 설정 → 5 완료
//   S8 검색: 자동 검색(서버 WS-Discovery) · IP 범위 · 직접 입력(둘 다 서버 조사 요청) → 한 결과 표 → 공통 계정 · Basic 허용
//   S9 기능 조사: 고른 카메라를 서버가 조사 → 단계 표 · 인증 실패 / 카메라 잠김 · 프로파일 사다리(녹화 · 라이브 · 3단계) ·
//   권고(그대로 두기 ↔ 되돌리기) · 기능 요약 · 조사 원본.
//   [다음: 지역 · 그룹] = 등록(POST /cameras) 뒤 settings.open {page:"region_group"}.
// 3단계부터는 지역 · 그룹 화면이 맡는다 — 이 마법사는 1 · 2단계만 그린다.
// 와이어프레임: docs/designs/wireframes/Discovery.dc.html · Probe.dc.html, 대조 기록: docs/designs/fidelity/s8-discovery.md
#include <functional>
#include <optional>
#include <vector>

#include <QHash>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/discovery/discovery_logic.h"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QStackedWidget;
class QStandardItemModel;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
struct ApiResult;
}  // namespace nvr::client::net

namespace nvr::client::ui {
class HelpButton;
}

namespace nvr::client::ui::kit {
class DataTable;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::discovery {

class ProgressStrip;
class StepDot;
class Switch;

class DiscoveryWizard : public QWidget {
  Q_OBJECT
 public:
  enum class Step { Search, Probe };
  enum class Mode { Auto, Range, Manual };

  struct Deps {
    net::RestClient* rest = nullptr;
    int poll_ms = 500;  // 검색 결과를 다시 묻는 간격(시험은 짧게)
    // 전역 권한 판정(camera.discover · camera.manage). 비면 모두 허용 — 서버가 다시 거른다.
    std::function<bool(const QString&)> allowed;
  };

  explicit DiscoveryWizard(Deps deps, QWidget* parent = nullptr);

  Step step() const { return step_; }
  Mode mode() const { return mode_; }
  void setMode(Mode mode);
  // 지금 방식으로 검색(자동 검색 · IP 범위 · 직접 입력)
  void startSearch();
  void stopSearch();
  // 처음 상태로(결과 · 조사 · 입력 비움, S8)
  void reset();
  // 로그인 · 권한이 바뀌면 다시 판정한다(권한 없는 버튼은 비활성 + "권한: … 필요")
  void refreshPermissions();

  const std::vector<Found>& found() const { return found_; }
  QStandardItemModel* results() const { return results_; }
  QStringList selectedKeys() const;
  void setSelected(const QString& key, bool on);
  // [다음: 기능 조사] — 고른 카메라로 S9 를 열고 조사를 시작한다(고른 것이 없으면 아무것도 하지 않는다)
  void goProbe();
  // [이전]
  void goSearch();

  struct Target {
    Found found;
    nlohmann::json probe;           // null = 아직(조사 중이면 응답을 기다린다 — 조사는 동기, PRD R12)
    nlohmann::json previous_probe;  // 재조사 전 결과(S9-06 전후 비교) — 처음 조사면 null
    bool running = false;
    qint64 started_ms = 0;    // 조사 요청을 보낸 시각(경과 시간 「조사 중 · n초」)
    int probe_seq = 0;        // 조사 요청 번호 — 다시 조사하면 앞 요청의 늦은 응답을 버린다
    bool place_only = false;  // 인증 실패 · 응답 없음 → 접속 정보만 등록
    QString user, password;   // 이 카메라만 다르게 넣은 계정(비면 공통 계정)
    QString record, live;     // 고른 프로파일(비면 자동)
    QString third;            // 3단계 프로파일 — "none" 이면 안 씀
    bool allow_basic = false; // RTSP Basic 허용(S8-06 스위치 또는 basic_only 카메라별 허용)
    // 401 받은 횟수(같은 계정으로 연달아) — 1회면 한 번 더 자동으로 묻고 2회면 멈춘다(설계 S9-02 '401 2회면 자동 재시도 중지')
    int auth_failures = 0;
    QString tried_user, tried_password;  // auth_failures 를 센 계정 — 바뀌면 다시 센다
    // 조사 요청 자체가 실패한 까닭: "" · server_pending(404) · no_permission(403) · error(500 · 연결) · timeout(클라이언트
    // 시간 초과) · cancelled([조사 취소]) — error_text 에 원인
    QString error_kind, error_text;
    QString registered_id;
    QString register_error;
  };
  const std::vector<Target>& targets() const { return targets_; }
  int currentTarget() const { return current_; }
  void setCurrentTarget(int index);
  QStandardItemModel* probeRows() const { return probe_rows_; }
  QStandardItemModel* profileRows() const { return profile_rows_; }
  // 프로파일 사다리에서 녹화 · 라이브를 고른다
  void pickProfile(const QString& token, bool record);
  // 3단계 — token 이 비거나 "none" 이면 안 씀
  void pickThird(const QString& token);
  // [다시 조사] · [재조사] — index 의 카메라를 (새 계정으로) 다시 조사
  void reprobe(int index);
  // [다음: 지역 · 그룹] — 아직 등록하지 않은 카메라를 등록하고, 모두 되면 지역 · 그룹으로.
  // 조사가 아직 끝나지 않았거나 실패한 카메라는 접속 정보만 등록한다(배치만).
  void registerAll();
  // 권고 상태(S9-04): gop = "todo" · "applied" · "kept", time = "todo" · "set"
  QString recommendation(const QString& kind) const;
  // [카메라에 적용](undo=false) · 적용 뒤 [되돌리기](undo=true) — POST /discovery/encoder(DCLogic applyGop · resetGop)
  void applyGop(bool undo = false);
  // [NTP 를 서버 … 으로] — POST /discovery/ntp(DCLogic setNtp)
  void setNtp();
  // 검색 위치(S8-03) — 서버 NIC 이름(목록을 못 받았으면 빈 글자 = 서버 기본 경로)
  QString nic() const;
  void setNic(const QString& name);

 signals:
  void notice(const QString& text);
  void intentRequested(const QString& id, const QVariantMap& args);
  void closeRequested();

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildHeader();
  QWidget* buildSteps();
  QWidget* buildSearchPage();
  QWidget* buildProbePage();
  QWidget* buildSearchBar(QWidget* parent);
  QWidget* buildEmpty(QWidget* parent);
  QWidget* buildAccount(QWidget* parent);
  QWidget* buildAuth(QWidget* parent);
  QWidget* buildSide(QWidget* parent);

  void setStep(Step step);
  // 검색 상태 줄: phase = idle · running · done, tone = okt · tx2 · evt · rect, word = 굵은 낱말, detail = 흐린 글
  void setPhase(const QString& phase, const QString& text = {});
  void setStatus(const QString& icon, const QString& tone, const QString& word, const QString& detail);
  void loadCameras(std::function<void()> then);
  void beginRun();
  // 이번 검색이 모은 줄을 결과에 합친다(등록 여부 · 비고를 다시 정하고 run_keys_ 에 남긴다)
  void mergeRun(std::vector<Found> rows);
  // 조사 화면의 카메라 이름 — 같은 기종이 둘 이상이면 위치로 가른다(displayName twin)
  QString targetName(const Target& t) const;
  void pollScan(const QString& scan_id, int generation, qint64 started_ms);
  void finishScan(const net::ApiResult& result, int generation);
  void probeNextRange(int generation);
  void probeHost(const QString& host, int port, int generation, bool keep_unreached);
  void probeTarget(int index);
  // 끝난 결과(또는 실패)를 target 에 넣는다
  void finishProbe(int index, const net::ApiResult& result);
  void cancelProbes();  // [조사 취소] — 조사 중인 카메라의 기다리기를 멈춘다(늦은 응답은 probe_seq 로 버린다)
  void tickProbe();     // 1초마다 조사 중 상태 칸의 경과 시간만 고친다
  // 서버 NIC 목록 · 카메라 대역(GET /system/nics) — 없으면 검색 위치는 서버 준비 중
  void loadNics();
  // 망 다름 줄 · 빈 상태 글(응답 0 이고 고른 NIC 이 카메라 대역에 닿지 않을 때)
  void refreshNet();
  QString nicLabel() const;  // "서버 NODE-A · eth1 10.0.0.0/16"(모르면 "서버 · 기본 경로")
  // 권고 적용 요청 본문의 카메라 접속 정보
  nlohmann::json targetAccess(const Target& t) const;
  // [NTP 를 서버 … 으로] 의 주소 — 지금 카메라에 닿는 서버 NIC 주소, 모르면 접속한 서버 주소
  QString ntpServerAddress() const;
  bool failSearch(const net::ApiResult& result);
  void refreshResults();
  void refreshSelection();
  void refreshProbe();
  void refreshTargetDetail();
  void refreshRecommendations();
  void refreshBasicBar();
  void refreshStepBar();
  void refreshBasic();
  void refreshIcons();
  void emptyAction(const QString& action);
  void registerNext(int generation);
  QString targetUser(const Target& t) const;
  QString targetPassword(const Target& t) const;
  bool allowed(const QString& perm) const { return !deps_.allowed || deps_.allowed(perm); }

  Deps deps_;
  Step step_ = Step::Search;
  Mode mode_ = Mode::Auto;
  bool searched_ = false;
  int generation_ = 0;  // 검색 · 조사 · 등록마다 올린다 — 앞 요청의 늦은 응답을 버린다
  nlohmann::json cameras_ = nlohmann::json::array();
  std::vector<Found> found_;
  QStringList selected_;
  QStringList range_queue_;
  int range_inflight_ = 0;
  QTimer poll_timer_;
  QTimer probe_tick_;  // 조사 중 경과 시간(1초)
  std::vector<Target> targets_;
  int current_ = -1;
  bool registering_ = false;
  bool hide_registered_ = true;
  bool search_failed_ = false;  // 서버 준비 중 · 권한 없음 · 오류 카드를 표가 덮지 않게
  bool syncing_ = false;        // 표 체크를 선택에 맞추는 중(itemChanged 를 다시 받지 않는다)
  QStringList run_keys_;        // 이번 검색이 모은 줄 — 검색 중에는 이것만 표에 쌓는다(캔버스 '수집 중 · n')
  bool empty_dismissed_ = false;  // 빈 상태에서 [IP 범위로 검색] · [직접 입력] — 결과 보기로(DCLogic view='result')
  bool stale_ = false;          // 다시 검색이 오류 — 직전 결과를 흐리게 남긴다(화면 상태: 오류)
  // 숨기려는 위젯이 포커스를 갖고 있으면 to 로 옮긴다 — Qt 가 다음 위젯으로 Tab 이동시켜 포커스 링이 뜨지 않게
  void moveFocusOff(QWidget* leaving, QWidget* to);
  QHash<QString, QString> rec_state_;  // "<key>/gop" → applied · kept, "<key>/time" → set
  QHash<QString, int> gop_original_;   // "<key>" → 적용 전 GOP(되돌리기)
  QHash<QString, QString> ntp_text_;   // "<key>" → "NTP 10.0.0.10 · 오차 0.1초"
  QString rec_busy_;                   // 적용 요청 중인 "<key>/gop" · "<key>/time"
  // 검색 위치
  std::vector<Nic> nics_;
  QStringList camera_subnets_;
  QString nic_node_;
  bool nics_loaded_ = false;
  bool nics_pending_ = false;                       // NIC 목록을 묻는 중 — 자동 검색은 답을 받은 뒤 고른 NIC 으로
  std::vector<std::function<void()>> nic_waiters_;  // 답을 기다리는 검색
  std::optional<NetMismatch> mismatch_;  // 마지막 검색이 응답 0 · 망 다름

  // 머리 · 단계
  QWidget* card_ = nullptr;
  ui::HelpButton* help_s8_ = nullptr;
  ui::HelpButton* help_s9_ = nullptr;
  QLabel* summary_ = nullptr;
  std::vector<StepDot*> step_dots_;
  std::vector<QLabel*> step_labels_;
  QStackedWidget* pages_ = nullptr;
  // S8
  QButtonGroup* modes_ = nullptr;
  QWidget* range_box_ = nullptr;
  QLineEdit* range_from_ = nullptr;
  QLineEdit* range_to_ = nullptr;
  QWidget* manual_box_ = nullptr;
  QLineEdit* manual_host_ = nullptr;
  QLineEdit* manual_port_ = nullptr;
  QPushButton* scan_ = nullptr;
  QPushButton* stop_ = nullptr;
  QLabel* status_icon_ = nullptr;
  QLabel* status_word_ = nullptr;
  QLabel* status_ = nullptr;
  ProgressStrip* progress_ = nullptr;
  QComboBox* nic_ = nullptr;
  QWidget* net_bar_ = nullptr;        // "⚠ 망 다름 · eth1 … · 대상 … · [eth2 로 다시 검색] [IP 범위로 검색]"
  QLabel* net_text_ = nullptr;
  QPushButton* net_switch_ = nullptr;
  QWidget* results_head_ = nullptr;  // "결과 · n 표시 · ? · 등록됨 숨기기" — 빈 상태에서는 숨긴다(캔버스 '0대')
  QLabel* count_ = nullptr;
  QCheckBox* hide_ = nullptr;
  QCheckBox* all_ = nullptr;
  ui::kit::ScreenState* result_state_ = nullptr;
  QStackedWidget* result_body_ = nullptr;
  ui::kit::DataTable* result_table_ = nullptr;
  QLabel* waiting_ = nullptr;
  QStandardItemModel* results_ = nullptr;
  QWidget* empty_ = nullptr;
  QLabel* empty_title_ = nullptr;
  QLabel* empty_sub_ = nullptr;
  QPushButton* empty_primary_ = nullptr;
  QPushButton* empty_secondary_ = nullptr;
  QLabel* account_count_ = nullptr;
  QLineEdit* user_ = nullptr;
  QLineEdit* password_ = nullptr;
  Switch* basic_ = nullptr;
  QLabel* basic_icon_ = nullptr;
  QLabel* basic_label_ = nullptr;
  QPushButton* next_ = nullptr;
  // S9
  ui::kit::DataTable* probe_table_ = nullptr;
  QStandardItemModel* probe_rows_ = nullptr;
  QPushButton* reprobe_ = nullptr;
  QPushButton* cancel_probe_ = nullptr;
  QWidget* auth_ = nullptr;
  QLabel* auth_icon_ = nullptr;
  QLabel* auth_title_ = nullptr;
  QLabel* auth_target_ = nullptr;
  QLabel* auth_host_ = nullptr;
  QHBoxLayout* auth_top_ = nullptr;   // 잠김이면 버튼도 이 줄에(캔버스 한 줄)
  QHBoxLayout* auth_row_ = nullptr;   // 인증 실패: 계정 칸 + 버튼
  QWidget* auth_buttons_ = nullptr;
  QLabel* auth_chip_ = nullptr;
  ui::HelpButton* auth_help_fail_ = nullptr;
  ui::HelpButton* auth_help_lock_ = nullptr;
  QWidget* auth_fields_ = nullptr;
  QLineEdit* auth_user_ = nullptr;
  QLineEdit* auth_password_ = nullptr;
  QPushButton* auth_retry_ = nullptr;
  QPushButton* auth_place_ = nullptr;
  ui::kit::ScreenState* probe_state_ = nullptr;  // 모든 카메라의 조사 요청이 서버 준비 중 · 권한 없음이면 카드
  QWidget* basic_bar_ = nullptr;                 // basic_only 카메라 — 카메라별 Basic 허용
  QLabel* basic_bar_target_ = nullptr;
  QLabel* basic_bar_host_ = nullptr;
  QLabel* basic_bar_state_ = nullptr;
  QPushButton* basic_bar_allow_ = nullptr;
  QLabel* ladder_camera_ = nullptr;
  QLabel* sessions_ = nullptr;
  struct LadderCard {
    QFrame* box = nullptr;
    QLabel* role = nullptr;
    QLabel* res = nullptr;
    QLabel* sub = nullptr;
  };
  LadderCard ladder_[3];
  QWidget* ladder_box_ = nullptr;
  ui::kit::DataTable* profile_table_ = nullptr;
  QStandardItemModel* profile_rows_ = nullptr;
  QRadioButton* third_none_ = nullptr;
  QLabel* no_profile_ = nullptr;
  QLabel* rec_camera_ = nullptr;
  QWidget* gop_card_ = nullptr;
  QLabel* gop_icon_ = nullptr;
  QLabel* gop_text_ = nullptr;
  QPushButton* gop_apply_ = nullptr;
  QPushButton* gop_keep_ = nullptr;
  QPushButton* gop_reset_ = nullptr;
  QWidget* time_card_ = nullptr;
  QLabel* time_icon_ = nullptr;
  QLabel* time_text_ = nullptr;
  QPushButton* time_apply_ = nullptr;
  QLabel* no_rec_ = nullptr;
  QWidget* features_ = nullptr;
  QPushButton* raw_ = nullptr;
  QLabel* probe_note_ = nullptr;
  QPushButton* register_ = nullptr;
};

}  // namespace nvr::client::screens::discovery
