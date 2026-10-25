#pragma once
// 저장소 · 이중화 페이지가 함께 쓰는 작은 부품 — 고정 폭 글꼴(경로 · 노드 주소 · 키 id) · 레이아웃 비우기 · 줄바꿈 값 칸 ·
// 사용률 막대 · 와이어프레임 대화 상자 틀(.dlg) · 분할 버튼(.seg) · 이름/값 격자 · 두 페이지 공통 QSS.
#include <QDialog>
#include <QFont>
#include <QString>
#include <QWidget>

class QFrame;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLayout;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::net {
struct ApiResult;
}

namespace nvr::client::screens::storage_cluster {

// 동작 실패 한 줄(연결 · 권한 · 재인증 · 서버 준비 중 · 서버 글)
QString failReason(const net::ApiResult& r, const QString& perm);
// "이름 · 값" 한 줄(이름 칸 고정 폭)
QHBoxLayout* kv(const QString& key, QWidget* value, QWidget* parent);
// 이름(tx3) · 값 두 칸 격자(와이어프레임 .kv — 세로 6 · 가로 12)
QGridLayout* kvGrid();
QLabel* addKv(QGridLayout* grid, const QString& key, const QString& object_name, QWidget* parent);

// IBM Plex Mono(없으면 Consolas) — 요소 ID · 키 · IP 표기(공통 규칙 "글꼴")
QFont monoFont(int px);
QLabel* monoLabel(const QString& text, const QString& object_name, QWidget* parent);
QLabel* valueLabel(const QString& object_name, QWidget* parent);
// 구역 머리줄에 붙이는 "▲ 서버 준비 중" + ? (body · detail 에 기다리는 서버 항목). property screenState = server_pending.
QWidget* pendingMark(const QString& object_name, const QString& body, const QString& detail, QWidget* parent);
// 안의 위젯을 바로 지운다(deleteLater 아님) — 다시 채운 같은 objectName 을 시험 · E2E 가 옛 위젯과 헷갈리지 않게
void clearLayout(QLayout* layout);

// 글자 색 — ok(okt) · warn(evt) · bad(rect) · idle(tx3) · muted(tx4) · normal. 동적 속성 tone 으로 QSS 가 칠한다.
void setLabelTone(QWidget* w, const QString& tone);

// 저장소 · 이중화 페이지 공통 QSS(설정 화면 QSS 뒤에 붙인다) — 분할 버튼 · 대화 상자 · 단계 칩 · 상자 · 띠
QString storageClusterStyle();

// S13-01 사용률 막대 — 높이 10 · rs 바탕 · 사용(ac, 85% 넘으면 ev, 쓰기 상한 이상 rec) · 상한 자리에 2px 세로선(tx).
class UsageBar : public QWidget {
 public:
  explicit UsageBar(QWidget* parent = nullptr);
  void setValue(double pct, int limit_pct);
  double value() const { return pct_; }
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  double pct_ = 0;
  int limit_ = 95;
};

// 와이어프레임 대화 상자(.dlg) — 제목(15 600) · 닫기(✕ 고스트 아이콘, reject) 줄 + 본문(간격 12). 닫힐 때 스스로 지워진다.
class PanelDialog : public QDialog {
 public:
  PanelDialog(const QString& title, const QString& object_name, int width, QWidget* parent);
  QVBoxLayout* body() const { return body_; }
  QLabel* titleLabel() const { return title_; }
  QToolButton* closeButton() const { return close_; }

 protected:
  // 열릴 때 첫 입력 칸에 초점(사유 · 경로 · 비밀번호) — 닫기(✕)가 초점을 먼저 가져가지 않게
  void showEvent(QShowEvent* event) override;

 private:
  QLabel* title_;
  QToolButton* close_;
  QVBoxLayout* body_;
};

// 분할 버튼(.seg) — 바탕(bg) · 테두리(ln2) 안에 붙은 checkable 버튼들. 고른 것은 acb · act · 600.
QFrame* segFrame(const QString& object_name, QWidget* parent);
QToolButton* segItem(QFrame* seg, const QString& text, const QString& object_name);

}  // namespace nvr::client::screens::storage_cluster
