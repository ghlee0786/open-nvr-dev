#pragma once
// 위험 동작 2차 확인 — 되돌릴 수 없거나 범위가 큰 동작(녹화 끄기 · 원본 마스킹 · 파기 · 권한 축소 …)에만.
// 영향 범위 + 사유 + 대상 이름 입력. 실행 버튼(위험 모양)은 이름이 정확히 같고 사유가 있을 때만 켜진다.
// 기본 버튼 = 취소(Enter 로 실행되지 않게), Esc = 취소. 덮는 막(scrim)은 없다 — 영상 · 알람은 계속 보인다.
// 감사 기록은 서버가 남긴다 — 호출자는 reason() 을 요청에 싣는다.
#include <QDialog>
#include <QString>

class QLineEdit;
class QPushButton;

namespace nvr::client::ui::kit {

class DangerConfirm : public QDialog {
  Q_OBJECT
 public:
  // impact = 영향 범위 문장("○ 끄는 동안 녹화 공백 …"), target = 입력해야 하는 대상 이름, action = 실행 버튼 글자
  DangerConfirm(const QString& title, const QString& impact, const QString& target, const QString& action,
                QWidget* parent = nullptr);

  // 사유를 받지 않는 동작(예: 볼륨 제거처럼 서버가 사유를 받지 않는 것)이면 false
  void setReasonRequired(bool required);
  QString reason() const;
  QLineEdit* reasonEdit() const { return reason_; }
  QLineEdit* nameEdit() const { return name_; }
  QPushButton* executeButton() const { return execute_; }
  QPushButton* cancelButton() const { return cancel_; }

 private:
  void refresh();

  QString target_;
  bool reason_required_ = true;
  QWidget* reason_row_;
  QLineEdit* reason_;
  QLineEdit* name_;
  QPushButton* execute_;
  QPushButton* cancel_;
};

}  // namespace nvr::client::ui::kit
