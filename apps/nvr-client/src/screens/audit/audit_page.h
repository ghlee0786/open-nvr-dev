#pragma once
// 감사 · 대장 조회 — 설정 작업 공간의 페이지 "audit"(objectName S20, 관리 › 감사). 감사자(audit.view) 전용 · 조회만.
//   머리: 감사 · "조회 전용" · 감사자 이름 · ? · 탭(감사 로그 · 열람 대장 · 반출 대장 · 파기 대장)
//   조건 줄: 기간 · 사용자 · 분류 · [실패 · 반려만] · 체인 검증 상태 · ? · [지금 검증] · [CSV 내려받기]
//   표(S20-01) · 기록 상세(S20-03 — 행 전체 · 행 번호 · 이전 해시 · 이 행 HMAC · 검증) · 처리 안내(S20-04)
// 서버: GET /api/v1/audit(조회 — 조회 자체도 감사됨) · POST /api/v1/audit/verify · GET /api/v1/audit/export(CSV +
// X-Content-SHA256 · X-NVR-Audit-Checkpoint). 고치거나 처리하는 버튼은 없다(반출 결재 · 열람 요구 종결은 S5 · S21 · S23).
// 권한: audit.view 가 없으면(로그인 정보 또는 403) 권한 없음 카드만 보인다.
#include <functional>

#include <QList>
#include <QString>
#include <QTimeZone>
#include <QWidget>

#include "screens/audit/audit_logic.h"

class QComboBox;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QPushButton;
class QStackedWidget;
class QStandardItemModel;

namespace nvr::client::net {
class RestClient;
class SessionManager;
}  // namespace nvr::client::net

namespace nvr::client::ui {
class HelpButton;
}
namespace nvr::client::ui::kit {
class DataTable;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::audit {

class AuditPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 이름 · audit.view 판정 · 서버 전환. 없으면 서버 응답(403)으로만 판정한다.
    QTimeZone zone = QTimeZone::systemTimeZone();
    // CSV 저장 위치를 고른다(빈 값 = 취소). 없으면 파일 대화 상자.
    std::function<QString(const QString& suggested)> pick_save_path;
    qint64 now_us = 0;  // 기간 기본값 · D-n 기준(시험용, 0 = 지금)
    // [지금 검증] 한 번에 보낼 행 수 — 구간마다 진행 "n / N" 을 갱신한다(서버는 구간마다 audit.verify 행을 남김)
    qint64 verify_chunk = 20000;
  };

  explicit AuditPage(Deps deps, QWidget* parent = nullptr);

  // ---- 캔버스 DCLogic 핸들러와 같은 전환
  void setTab(Tab tab);       // t.pick — 탭 · 고른 행 0
  void toggleFail();          // toggleFail — 실패 · 반려만
  void selectRow(int index);  // r.pick — 대장 줄 번호(거르기 전)
  void verify();              // verify — 검증 중 → 통과 / 끊김(검증 중이면 무시)
  void clearFilters();        // [필터 풀기] — 실패 · 반려만 · 기간(기본 7일) · 사용자 · 분류를 풀고 다시 불러온다
  // [CSV 내려받기] — 저장 위치를 고르고 받는다(.sig 함께). 빈 path 면 pick_save_path / 대화 상자.
  void downloadCsv(const QString& path = {});

  void reload();
  // 기간 칸 글("2026-10-17 ~ 2026-10-23"). 틀리면 false(칸에 오류 표시, 다시 불러오지 않음).
  bool setPeriod(const QString& text);

  Tab tab() const { return tab_; }
  bool failOnly() const { return fail_; }
  int selected() const { return sel_; }
  const QList<LedgerRow>& rows() const { return rows_; }
  QList<int> visibleRows() const;
  const Verify& verifyState() const { return verify_; }
  bool permitted() const;

 signals:
  void notice(const QString& text);

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildHead();
  QWidget* buildFilters();
  QWidget* buildTable(QWidget* parent);
  QWidget* buildDetail(QWidget* parent);
  QFrame* buildFailoverBand();

  void fetchLastVerify();
  void verifyNext(int index);
  QString defaultPeriod() const;
  void applyRows();
  void refreshTabs();
  void refreshTable();
  void syncSelection();  // 표의 현재 행을 sel_ 에 맞춘다(모델을 다시 만들지 않음)
  void refreshDetail();
  void refreshVerify();
  void refreshUsers();
  void refreshPermission();
  void setCsvState(const QString& text, Mark mark);
  void setOnline(bool online);
  Query query() const;

  Deps deps_;
  Tab tab_ = Tab::Log;
  bool fail_ = false;
  int sel_ = 0;
  qint64 sel_seq_ = 0;  // 사람이 고른 기록(행 번호) — 다시 받아도 그 기록을 따라간다(V4)
  bool loaded_ = false;
  bool loading_ = false;
  bool requested_ = false;
  bool filling_ = false;
  bool online_ = true;
  int generation_ = 0;
  qint64 from_us_ = 0, to_us_ = 0;
  QList<AuditRow> audit_;
  QList<LedgerRow> rows_;
  QStringList users_;  // 사용자 콤보에 보인 이름(전체 제외)
  Verify verify_;
  Verify verify_acc_;                           // 검증 중 — 끝난 구간을 합친 결과
  QList<QPair<qint64, qint64>> verify_chunks_;  // 검증 중 — 구간 {from_seq, to_seq}
  int verify_gen_ = 0;
  QNetworkAccessManager* nam_ = nullptr;

  QLabel* who_ = nullptr;
  QList<QPushButton*> tabs_;
  QLineEdit* period_ = nullptr;
  QComboBox* user_ = nullptr;
  QComboBox* category_ = nullptr;
  QPushButton* fail_btn_ = nullptr;
  // V4 · R8.12 — 조건 결합(감사 로그 탭) · 정렬(표 머리글, 감사 로그 탭). 비면 서버 기본(ts · desc)
  QComboBox* match_ = nullptr;
  QString sort_, order_;
  QLabel* verify_text_ = nullptr;
  QLabel* verify_sub_ = nullptr;
  QPushButton* verify_btn_ = nullptr;
  QPushButton* csv_btn_ = nullptr;
  QLabel* csv_state_ = nullptr;
  QFrame* failover_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;

  QLabel* tab_title_ = nullptr;
  QLabel* count_ = nullptr;
  QWidget* tab_help_slot_ = nullptr;
  ui::HelpButton* tab_help_ = nullptr;
  QFrame* card_ = nullptr;
  QStackedWidget* table_stack_ = nullptr;
  ui::kit::DataTable* table_ = nullptr;
  QStandardItemModel* model_ = nullptr;
  QWidget* empty_ = nullptr;

  QWidget* detail_ = nullptr;
  QGridLayout* detail_grid_ = nullptr;
  QLabel* none_ = nullptr;
  QLabel* chain_seq_ = nullptr;
  QLabel* chain_prev_ = nullptr;
  QLabel* chain_self_ = nullptr;
  QLabel* chain_mark_ = nullptr;
};

}  // namespace nvr::client::screens::audit
