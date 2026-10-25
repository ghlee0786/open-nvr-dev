#pragma once
// 저장소 · 이벤트 저장 · 암호 키 — 설정 작업 공간의 페이지 "storage"(objectName S13).
//   머리줄: 제목 · 알림 칩 · 저장 상태 · [되돌리기] [저장] / 저장 실패 띠 / 서버 전환 중 띠
//   왼쪽 열: S13-01 볼륨(사용률 · 상태 · [볼륨 추가] · 행마다 [제거]) · S13-02 카메라별 보존 정책 · 예측(보존 일수 · 사전/사후 녹화 ·
//            이벤트 저장 대상 · 평균 비트레이트 · 예상) · S13-03 이벤트 저장 대상
//   오른쪽 열: S13-04 암호 모듈 · S13-05 키(KEK 목록 · DEK 수 · 백업 · [KEK 회전] · [키 백업] · 키 내보내기 금지 안내)
// 구역마다 ScreenState 로 감싸 서버에 없는 엔드포인트(404 · 405 · 501)는 그 구역만 "서버 준비 중"으로 보인다.
// 위험 동작(볼륨 제거 · KEK 회전 · 보존 기간 단축)은 DangerConfirm(영향 · 사유 · 대상 이름 입력)을 거친다.
// 권한: 볼륨 · 이벤트 저장 대상 = storage.manage, 카메라 보존 정책 = camera.manage(서버 PUT /cameras/{id}/recording),
// 암호 모듈 · 키 = system.config. 없으면 버튼을 숨기지 않고 비활성 + 툴팁.
#include <functional>

#include <QList>
#include <QMap>
#include <QString>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/storage_cluster/storage_cluster_logic.h"

class QComboBox;
class QDialog;
class QFrame;
class QGridLayout;
class QLabel;
class QPushButton;
class QSpinBox;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
class SessionManager;
struct ApiResult;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::storage_cluster {

class StoragePage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 권한 · 서버 전환 중 판정. 없으면(시험) 모두 허용 · 전환 없음.
  };

  // 카메라 보존 정책 한 줄(서버 recording 의 일부)
  struct Policy {
    int retention_days = 30, pre_event_s = 5, post_event_s = 10;
    QString event_storage;
    bool operator==(const Policy& o) const = default;
  };

  explicit StoragePage(Deps deps, QWidget* parent = nullptr);

  void reload();
  bool can(const QString& perm) const;
  bool switching() const;
  const QList<Volume>& volumes() const { return volumes_; }
  int dirtyCount() const;
  QStringList cameras() const { return order_; }
  Policy policy(const QString& camera) const { return draft_.value(camera); }
  void setPolicy(const QString& camera, const Policy& p);
  void revert();

  // 확인 창을 연다(조건이 안 되면 nullptr). 창은 닫힐 때 스스로 지워진다.
  QDialog* askAddVolume();
  QDialog* askRemoveVolume(const QString& id);
  // 보존 기간을 줄이는 변경이 있으면 위험 확인, 아니면 바로 저장하고 nullptr
  QDialog* askSave();
  QDialog* askRotateKek();
  QDialog* askBackup();
  QDialog* askSelftest();  // 모듈이 ERROR 면 재초기화(사유 + 비밀번호)

 signals:
  void notice(const QString& text);

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildBands();
  QWidget* buildVolumes(QWidget* parent);
  QWidget* buildPolicy(QWidget* parent);
  QWidget* buildTargets(QWidget* parent);
  QWidget* buildCrypto(QWidget* parent);
  QWidget* buildKeys(QWidget* parent);

  void loadVolumes();
  void loadPolicy();
  void loadTargets();
  void loadCrypto();
  void loadKeys();
  void fillVolumes();
  void fillPolicy();
  void fillTargets();
  void fillCrypto();
  void fillKeys();
  void refreshEstimate();
  void refreshState();
  void save(const QString& reason);
  void finishSave();
  void retryTarget(const QString& id);
  void setMessage(QLabel* label, const QString& text, bool bad);
  // 비밀번호(재인증) · 사유를 받는 작은 확인 창 — 서버 selftest · reinit · backup 이 { password[, reason] } 를 받는다
  QDialog* passwordDialog(const QString& name, const QString& title, const QString& body, bool need_reason,
                          const QString& action, std::function<void(const QString& password, const QString& reason)> done);

  Deps deps_;
  bool loaded_ = false;
  int generation_ = 0;

  QList<Volume> volumes_;
  bool volumes_known_ = false;
  nlohmann::json cameras_ = nlohmann::json::array();
  QStringList order_;
  QMap<QString, QString> names_;
  QMap<QString, double> kbps_;
  QMap<QString, Policy> base_, draft_;
  nlohmann::json targets_ = nlohmann::json::array();
  nlohmann::json crypto_, keys_;
  bool saving_ = false;
  int save_left_ = 0;
  QStringList save_failed_;
  QString fail_reason_;
  bool filling_ = false;

  QLabel* notice_ = nullptr;
  QLabel* status_ = nullptr;
  QPushButton* revert_ = nullptr;
  QPushButton* save_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  QFrame* switch_band_ = nullptr;

  ui::kit::ScreenState* vol_state_ = nullptr;
  QVBoxLayout* vol_rows_ = nullptr;
  QPushButton* vol_add_ = nullptr;
  QLabel* vol_msg_ = nullptr;
  QList<QPushButton*> vol_remove_;

  ui::kit::ScreenState* pol_state_ = nullptr;
  QWidget* pol_grid_host_ = nullptr;
  QGridLayout* pol_grid_ = nullptr;
  QLabel* pol_total_ = nullptr;
  QMap<QString, QSpinBox*> days_, pre_, post_;
  QMap<QString, QComboBox*> target_;
  QMap<QString, QLabel*> est_, avg_;

  ui::kit::ScreenState* tgt_state_ = nullptr;
  QVBoxLayout* tgt_rows_ = nullptr;
  QLabel* tgt_msg_ = nullptr;
  QList<QPushButton*> tgt_retry_;

  ui::kit::ScreenState* cm_state_ = nullptr;
  QLabel* cm_state_label_ = nullptr;
  QLabel* cm_module_ = nullptr;
  QLabel* cm_selftest_ = nullptr;
  QLabel* cm_note_ = nullptr;
  QPushButton* cm_run_ = nullptr;
  QLabel* cm_msg_ = nullptr;

  ui::kit::ScreenState* key_state_ = nullptr;
  QLabel* key_kek_ = nullptr;
  QLabel* key_list_ = nullptr;
  QLabel* key_dek_ = nullptr;
  QLabel* key_store_ = nullptr;
  QLabel* key_backup_ = nullptr;
  QLabel* key_job_ = nullptr;
  QPushButton* key_rotate_ = nullptr;
  QPushButton* key_backup_btn_ = nullptr;
  QLabel* key_msg_ = nullptr;
};

}  // namespace nvr::client::screens::storage_cluster
