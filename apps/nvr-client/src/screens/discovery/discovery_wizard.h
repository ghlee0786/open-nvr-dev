#pragma once
// 카메라 추가 마법사 — 설정 작업 공간의 페이지 "discovery"(camera.add · Ctrl+Shift+D 가 연다).
//   머리: 카메라 추가 · 요약 · [닫기] / 단계: 1 검색 → 2 인증 · 기능 조사 → 3 지역 · 그룹 → 4 녹화 설정 → 5 완료
//   S8 검색: 자동 검색(서버 WS-Discovery) · IP 범위 · 직접 입력(둘 다 서버 조사 요청) → 한 결과 표 → 공통 계정
//   S9 기능 조사: 고른 카메라를 서버가 조사 → 단계 표 · 인증 실패 · 프로파일 사다리(녹화 · 라이브 고르기) · 권고 · 기능 요약
//   [다음: 지역 · 그룹] = 등록(POST /cameras) 뒤 settings.open {page:"region_group"}.
// 3단계부터는 지역 · 그룹 화면이 맡는다 — 이 마법사는 1 · 2단계만 그린다.
#include <functional>
#include <vector>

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
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QStandardItemModel;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
struct ApiResult;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class DataTable;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::discovery {

class DiscoveryWizard : public QWidget {
  Q_OBJECT
 public:
  enum class Step { Search, Probe };
  enum class Mode { Auto, Range, Manual };

  struct Deps {
    net::RestClient* rest = nullptr;
    int poll_ms = 500;  // 검색 결과를 다시 묻는 간격(시험은 짧게)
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
    nlohmann::json probe;  // null = 아직(조사 중)
    bool running = false;
    bool place_only = false;  // 인증 실패 · 응답 없음 → 접속 정보만 등록
    QString user, password;   // 이 카메라만 다르게 넣은 계정(비면 공통 계정)
    QString record, live;     // 고른 프로파일(비면 자동)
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
  // [다시 조사] · [재조사] — index 의 카메라를 (새 계정으로) 다시 조사
  void reprobe(int index);
  // [다음: 지역 · 그룹] — 아직 등록하지 않은 카메라를 등록하고, 모두 되면 지역 · 그룹으로
  void registerAll();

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
  QWidget* buildAccount(QWidget* parent);
  QWidget* buildSide(QWidget* parent);

  void setStep(Step step);
  void setPhase(const QString& phase, const QString& text = {});
  void loadCameras(std::function<void()> then);
  void pollScan(const QString& scan_id, int generation, qint64 started_ms);
  void finishScan(const net::ApiResult& result, int generation);
  void probeNextRange(int generation);
  void probeHost(const QString& host, int port, int generation, bool keep_unreached);
  void probeTarget(int index);
  bool failSearch(const net::ApiResult& result);
  void refreshResults();
  void refreshSelection();
  void refreshProbe();
  void refreshTargetDetail();
  void refreshSummary();
  void refreshStepBar();
  void registerNext(int generation);
  QString targetUser(const Target& t) const;
  QString targetPassword(const Target& t) const;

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
  std::vector<Target> targets_;
  int current_ = -1;
  bool registering_ = false;
  bool hide_registered_ = true;

  // 머리 · 단계
  QLabel* summary_ = nullptr;
  std::vector<QLabel*> step_dots_;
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
  QLabel* status_ = nullptr;
  QLabel* count_ = nullptr;
  QCheckBox* hide_ = nullptr;
  QCheckBox* all_ = nullptr;
  ui::kit::ScreenState* result_state_ = nullptr;
  ui::kit::DataTable* result_table_ = nullptr;
  QStandardItemModel* results_ = nullptr;
  QLabel* account_count_ = nullptr;
  QLineEdit* user_ = nullptr;
  QLineEdit* password_ = nullptr;
  QPushButton* next_ = nullptr;
  // S9
  ui::kit::DataTable* probe_table_ = nullptr;
  QStandardItemModel* probe_rows_ = nullptr;
  QWidget* auth_ = nullptr;
  QLabel* auth_target_ = nullptr;
  QLineEdit* auth_user_ = nullptr;
  QLineEdit* auth_password_ = nullptr;
  QLabel* ladder_camera_ = nullptr;
  QLabel* sessions_ = nullptr;
  QLabel* record_card_ = nullptr;
  QLabel* live_card_ = nullptr;
  ui::kit::ScreenState* ladder_state_ = nullptr;
  ui::kit::DataTable* profile_table_ = nullptr;
  QStandardItemModel* profile_rows_ = nullptr;
  QLabel* rec_camera_ = nullptr;
  QWidget* gop_card_ = nullptr;
  QLabel* gop_text_ = nullptr;
  QWidget* time_card_ = nullptr;
  QLabel* time_text_ = nullptr;
  QLabel* no_rec_ = nullptr;
  QStringList kept_;  // [그대로 두기] 한 권고("<key>/gop" · "<key>/time")
  QVBoxLayout* features_box_ = nullptr;
  QWidget* features_ = nullptr;
  QPushButton* raw_ = nullptr;
  QLabel* probe_note_ = nullptr;
  QPushButton* register_ = nullptr;
};

}  // namespace nvr::client::screens::discovery
