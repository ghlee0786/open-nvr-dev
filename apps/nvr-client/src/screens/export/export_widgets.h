#pragma once
// S5 · S23 이 함께 쓰는 부품 — 카메라 레인(녹화 · 공백 ✕ · 권한 밖 · 다른 노드), 2겹 진행 막대(옅은 = 서버 준비,
// 진한 = 받은 양), 작업 한 줄(TaskRow: 제목 · 상태 · 막대 · 속도 · 남은 시간 · 일시정지/계속 · 취소(확인 줄) · 다시 시도 ·
// 지우기 · 지금 이어받기 · 노드 전환 확인 · 폴더 열기 · 반출 기록), 상태 글(StatusLabel — 기호 대신 SVG 아이콘 + 글자),
// 체크 단추(CheckChip — 캔버스의 ☐ 단추), 안내 상자(NoticeBox — 재인코딩 · 경고), 단계 알약(StepRow).
#include <functional>

#include <QLabel>
#include <QMap>
#include <QPointer>
#include <QToolButton>
#include <QWidget>

#include "screens/export/export_logic.h"

class QDateTimeEdit;
class QHBoxLayout;
class QLineEdit;
class QPushButton;
class QTimer;

namespace nvr::client::net {
class RestClient;
}

namespace nvr::client::screens::exporting {

class ExportTask;

// S5 · S23 화면의 모양(토큰 이름만) — 화면 뿌리 위젯에 setThemedStyle 로 준다. 속성 선택자:
//   QToolButton[seg] 세그먼트 안 단추 · QWidget#…[segbox] 세그먼트 틀 · QToolButton[choice] 형식 카드 · CheckChip ·
//   QToolButton[chip] 거름 알약 · QLabel[chip] 길이 알약 · QFrame[card] 카드(hot = 강조) · QLabel[muted] · QLabel[tone]
QString exportStyle();

// 상태 글 — "✓ 검증 완료" 처럼 기호로 시작하는 글을 받아 기호를 SVG 아이콘(12)으로 바꿔 그린다(디자인 시스템 3절).
// text() 는 받은 글 그대로(시험 · 접근 이름). tone 을 비우면 기호로 정한다(ok · bad · warn · run · muted).
class StatusLabel : public QWidget {
  Q_OBJECT
  Q_PROPERTY(QString text READ text)  // E2E 드라이버가 읽는다
  Q_PROPERTY(QString tone READ tone)
 public:
  explicit StatusLabel(QWidget* parent = nullptr);
  void setText(const QString& text, const QString& tone = {});
  QString text() const { return text_; }
  QString tone() const { return tone_; }
  // 기호 → 아이콘 이름 · 기본 색조(모르는 기호면 아이콘 없음)
  static QString iconFor(const QString& text, QString* tone = nullptr, QString* rest = nullptr);

 private:
  void repaintIcon();
  QString text_, tone_;
  QLabel* icon_;
  QLabel* label_;
};

// 한 줄 글 — 칸보다 길면 줄임표(…)로 그린다(text() 는 원문 그대로, 툴팁도 원문). 저장 위치(가운데 줄임) · 작업 제목.
class ElidedLabel : public QLabel {
  Q_OBJECT
 public:
  explicit ElidedLabel(Qt::TextElideMode mode, QWidget* parent = nullptr);
  QSize minimumSizeHint() const override;
  bool elided() const;

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  Qt::TextElideMode mode_;
};

// 체크 단추(캔버스 .b + 14px 상자) — 켜면 바탕 acb · 테두리 ac · 상자에 체크. 카메라 고르기 · 워터마크 · 옵션.
class CheckChip : public QToolButton {
  Q_OBJECT
 public:
  explicit CheckChip(const QString& text, QWidget* parent = nullptr);
  void setSmall(bool on);

 private:
  void refreshIcon();
};

// 안내 상자 — 굵은 머리 + 설명. tone: warn(wb · wl · evt, ▲ 아이콘) · ok(bg · ln · okt, ✓) · plain(bg · ln · tx2).
// text() = "머리 · 설명"(설명이 없으면 머리).
class NoticeBox : public QWidget {
  Q_OBJECT
  Q_PROPERTY(QString text READ text)
  Q_PROPERTY(QString tone READ tone)
 public:
  explicit NoticeBox(QWidget* parent = nullptr);
  void setNotice(const QString& tone, const QString& head, const QString& sub = {});
  QString text() const;
  QString head() const { return head_; }
  QString tone() const { return tone_; }

 private:
  QString tone_, head_, sub_;
  QLabel* icon_;
  QLabel* head_label_;
  QLabel* sub_label_;
};

// 단계 알약(S5-07) — 지난 단계 ✓(okt) · 지금 단계 강조(acb · ac) · 남은 단계 흐림, 사이에 ›.
// text() = "✓ 요청 › ● 결재 › 만들기 › 받기 · 종결"
class StepRow : public QWidget {
  Q_OBJECT
  Q_PROPERTY(QString text READ text)
 public:
  explicit StepRow(QWidget* parent = nullptr);
  // current = 지금 단계 번호(-1 = 시작 전, names.size() = 모두 끝)
  void setSteps(const QStringList& names, int current);
  QString text() const { return text_; }

 private:
  QHBoxLayout* box_;
  QString text_;
};

// 레인 하나 — 구간 [from, to] 위에 녹화(lane) · 공백(rec 빗금) · 권한 밖(ln3) · 다른 노드(rs + 점선)를 칠한다.
class LaneView : public QWidget {
  Q_OBJECT
 public:
  explicit LaneView(QWidget* parent = nullptr);
  void setData(const CameraEstimate& e, qint64 from_us, qint64 to_us);
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  CameraEstimate e_;
  qint64 from_ = 0, to_ = 0;
};

// 시각 입력 — 칸은 날짜 · 시각만 들고, UTC μs 와는 zone(서버 표준시 · 시험은 고정)으로 바꾼다
QDateTimeEdit* timeEdit(const QString& id, QWidget* parent);
void setEditUs(QDateTimeEdit* edit, qint64 utc_us, const QTimeZone& zone);
qint64 editUs(const QDateTimeEdit* edit, const QTimeZone& zone);
// 받은 파일의 기본 자리(내려받기 폴더/NVRExport)
QString defaultFolder();
// 형식 고르기 카드(굵은 이름 + 흐린 설명) — 체크 가능(QToolButton[choice])
QToolButton* choiceButton(const QString& id, const QString& title, const QString& sub, QWidget* parent);
// 세그먼트 틀(QWidget[segbox]) 안에 체크 가능한 단추들 — 단추는 QToolButton[seg]
QWidget* segmentBox(const QList<QToolButton*>& buttons, QWidget* parent);
// 길이 알약(QLabel[chip]) — "5분"
QLabel* chipLabel(const QString& id, QWidget* parent);
// 흐린 글(QLabel[muted])
QLabel* mutedLabel(const QString& text, QWidget* parent, int px = 0);

// 묶음 머리 한 줄 — [굵은 제목(px, tx)] [덧붙임…] ─ 늘임 ─ [오른쪽 덧붙임…] [?]. ? 는 제목 줄 오른쪽 끝(공용 규칙).
QHBoxLayout* headRow(const QString& title, const QString& help_title, const QString& body, const QString& detail, QWidget* parent,
                     int px = 13);
void headAdd(QHBoxLayout* row, QWidget* w);       // 제목 바로 옆
void headAddRight(QHBoxLayout* row, QWidget* w);  // ? 바로 앞

// 레인 범례 한 줄(녹화 · 공백 ✕ · 권한 밖 · 다른 노드)
QWidget* laneLegend(QWidget* parent);

// 녹화 구간 미리보기(S5-01 · S23-03) — 조건이 바뀌면 debounce 뒤 POST /exports/estimate, 카메라별 레인 + 요약 + ▲ 경고.
// 계산 중… / 예상 불가 · [다시 계산]. objectName: id(전체) · id-lanes · id-status · id-recalc · id-warn · id-sum-n · id-lane-n.
//   Boxed(S5): bg 상자 안에 이름 120 | 레인 10 | 요약 120(오른쪽), 그 아래 범례 · 상태. 경고는 상자 밑.
//   Card(S23): 눈금(시각 5개) · 이름 위 요약 아래(150) | 레인 14. 범례는 카드 머리(화면이 laneLegend 로 둔다). 경고 상자.
class EstimateView : public QWidget {
  Q_OBJECT
 public:
  enum class Status { Idle, Busy, Ready, Failed };
  enum class Layout { Boxed, Card };

  EstimateView(net::RestClient* rest, const QString& id, int debounce_ms, QWidget* parent = nullptr, Layout layout = Layout::Boxed);

  // names = 카메라 id → 보일 이름
  void setQuery(const QStringList& cameras, const QMap<QString, QString>& names, qint64 from_us, qint64 to_us,
                const QString& stream);
  void recalc();
  Status status() const { return status_; }
  const Estimate& estimate() const { return estimate_; }
  // zone 은 눈금 시각(Card)
  void setZone(const QTimeZone& zone) { zone_ = zone; }

 signals:
  void changed();

 private:
  void send();
  void rebuildLanes();
  void setStatus(Status s, const QString& text);

  net::RestClient* rest_;
  QString id_;
  Layout layout_;
  QTimeZone zone_ = QTimeZone::systemTimeZone();
  QTimer* debounce_;
  QStringList cameras_;
  QMap<QString, QString> names_;
  qint64 from_ = 0, to_ = 0;
  QString stream_;
  Estimate estimate_;
  Status status_ = Status::Idle;
  quint64 gen_ = 0;
  QWidget* ticks_ = nullptr;
  QWidget* lanes_;
  QLabel* status_label_;
  QPushButton* recalc_;
  NoticeBox* warn_;
};

class DualProgress : public QWidget {
  Q_OBJECT
 public:
  explicit DualProgress(QWidget* parent = nullptr);
  // 0~1. failed 면 진한 막대를 위험 색으로, done 이면 정상 색으로
  void setValues(double server, double received, bool failed = false, bool done = false);
  double server() const { return server_; }
  double received() const { return received_; }
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  double server_ = 0, received_ = 0;
  bool failed_ = false, done_ = false;
};

// 작업 한 줄. Card(S23-08) = 카드(테두리 ln, 바쁜 작업은 ln3) · 범위 · 2겹 막대 6 · 단추 줄,
// Compact(S5-07 최근 작업) = 제목 · 상태 · 막대 5 · 설명 + 필요한 단추(다시 시도 · 폴더 열기 · 반출 기록 · 이어받기 · 전환 확인).
// 취소 · 지우기는 바로 하지 않고 확인 줄(▲ 안내 + [작업 취소 · 요청 취소 · 지우기] + [그만두기])을 연다.
class TaskRow : public QWidget {
  Q_OBJECT
 public:
  enum class Style { Card, Compact };
  // id = 행 objectName(예: "S23-08-job-0") — 단추 · 글자는 그 뒤에 "-pause" · "-retry" · "-state" …
  TaskRow(ExportTask* task, const QString& id, const QTimeZone& zone, QWidget* parent = nullptr, Style style = Style::Card);
  ExportTask* task() const;
  // 카메라 id → 보일 이름(제목 "정문 PTZ-01 10-21 22:00 · MP4"). 없으면 id.
  void setCameraNames(std::function<QString(const QString&)> names);
  void refresh();
  // 확인 줄 열기(cancel · remove) — 단추와 같다
  void askCancel();
  void askRemove();
  void clearAsk();
  QString asking() const { return ask_; }

 signals:
  // 반출 기록(export.requests)
  void ledgerRequested();
  // 대기열에서 지우기(확인 뒤)
  void removeRequested();

 private:
  QPushButton* button(const QString& text, const QString& suffix, const char* kind = nullptr);

  QPointer<ExportTask> task_;
  QString id_;
  QTimeZone zone_;
  Style style_;
  QString ask_;  // "" · "cancel" · "remove"
  std::function<QString(const QString&)> names_;
  QLabel* title_;
  StatusLabel* state_;
  QLabel* range_;
  DualProgress* bar_;
  QLabel* detail_;
  QWidget* recalc_box_;
  QLabel* recalc_text_;
  QWidget* ask_row_;
  StatusLabel* ask_text_;
  QPushButton* ask_ok_;
  QPushButton* ask_no_;
  QWidget* btn_row_;
  QPushButton* pause_;
  QPushButton* resume_;
  QPushButton* cancel_;
  QPushButton* retry_;
  QPushButton* remove_;
  QPushButton* folder_;
  QPushButton* confirm_;
  QPushButton* ledger_;
};

}  // namespace nvr::client::screens::exporting
