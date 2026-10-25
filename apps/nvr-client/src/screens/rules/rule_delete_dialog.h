#pragma once
// S19-06 규칙 삭제 확인 창 — 캔버스 EventRules.dc.html 의 delOpen 대화 상자와 같은 모양.
//   주 창 전체를 흐리게 덮는 판(토큰 sh) 위 가운데에 카드(pn · 테두리 ln3 · 둥글기 10 · 그림자 sh):
//     규칙 삭제
//     'NAME' 규칙을 삭제합니다.
//     ┌ 영향(bb · bl) ─ 최근 7일 발동 N회 · 대응 절차 N개 연결 / 지난 이벤트 · 알람 기록은 남습니다.
//     잠시 멈추려면 삭제 대신 끄기를 쓰세요.
//     [삭제](빨강) [끄기만]            [취소]
// 규칙 삭제는 설계 문서의 위험 동작 목록(녹화 끄기 · 파기 · 권한 축소 · 일괄 적용 …)에 들지 않아 사유 · 이름 입력 없이
// 이 한 번의 확인으로 지운다(감사 기록은 서버). 창은 주 창 안의 자식 판이라 주 창과 함께 움직이고 grab 에 함께 찍힌다.
// 결과: accepted = 삭제, offRequested = 끄기만, rejected = 취소(Esc 포함).
#include <QDialog>
#include <QString>

class QPushButton;

namespace nvr::client::screens::rules {

class RuleDeleteDialog : public QDialog {
  Q_OBJECT
 public:
  // host = 덮을 창(보통 주 창). impact = 영향 첫 줄("최근 7일 발동 212회 · 대응 절차 1개 연결")
  RuleDeleteDialog(QWidget* host, const QString& name, const QString& impact, bool can_turn_off);

  QPushButton* deleteButton() const { return delete_; }
  QPushButton* offButton() const { return off_; }
  QPushButton* cancelButton() const { return cancel_; }

 signals:
  void offRequested();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

 private:
  QPushButton* delete_;
  QPushButton* off_;
  QPushButton* cancel_;
};

}  // namespace nvr::client::screens::rules
