#pragma once
// 저장소 · 이벤트 저장 · 암호 키 — 설정 작업 공간의 페이지 "storage"(objectName S13). 와이어프레임 Storage.dc.html.
//   머리줄: 설정 › 저장소 · 키 · ? · 노드 고르기(볼륨이 있는 노드 · 역할) / 노드 연결 안 됨 띠(마지막 값 · [이중화 보기]) / 서버 전환 중 띠
//   왼쪽: S13-01 볼륨(경로 · 역할 · 사용률 막대 + 쓰기 상한선 · 상태 · 제거 · [볼륨 추가])
//         아래 두 칸: S13-02 보존 예측(카메라 · 평균 · 설정 · 예상 · 합계) · S13-03 이벤트 저장 대상(상자 · [다시 시도])
//   오른쪽: S13-04 암호 모듈 · S13-05 키([KEK 교체] 3단계 · [키 백업] 만들기 → 시험 복호화) · S13-06 파기 기록
// 구역마다 ScreenState 로 감싸 서버에 없는 엔드포인트(404 · 405 · 501)는 그 구역만 "서버 준비 중"으로 보인다.
// 위험 동작(볼륨 제거 · KEK 교체)은 영향 · 사유 · 2차 확인(경로 입력 · 노드 준비 단계)을 거친다.
// 권한: 볼륨 · 이벤트 저장 대상 · 파기 기록 = storage.manage, 암호 모듈 · 키 = system.config. 없으면 버튼을 숨기지 않고 비활성 + 툴팁.
// 보존 일수 · 사전/사후 · 이벤트 저장 대상 고르기는 카메라 설정(S10-06 · S10-08)에서 한다 — 이 화면은 예측만 본다.
#include <functional>

#include <QList>
#include <QMap>
#include <QPointer>
#include <QString>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/storage_cluster/storage_cluster_logic.h"

class QDialog;
class QFrame;
class QGridLayout;
class QLabel;
class QPushButton;
class QToolButton;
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

class PanelDialog;

class StoragePage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 권한 · 서버 전환 중 판정. 없으면(시험) 모두 허용 · 전환 없음.
  };

  explicit StoragePage(Deps deps, QWidget* parent = nullptr);

  void reload();
  bool can(const QString& perm) const;
  bool switching() const;
  const QList<Volume>& volumes() const { return volumes_; }

  // 노드 고르기(n.pick) — 볼륨 목록이 그 노드 것으로 바뀌고, 연결 안 된 노드면 띠 + 흐림
  QStringList nodes() const { return nodes_; }
  QString node() const { return node_; }
  void setNode(const QString& node);
  bool nodeDown() const;

  // 대화 상자(조건이 안 되면 nullptr). 닫힐 때 스스로 지워진다.
  QDialog* askAddVolume();
  QDialog* askRemoveVolume(const QString& id);  // v.remove
  QDialog* askSelftest();                       // runSelftest — APPROVED 면 재인증 후 재시험, ERROR 면 재초기화(사유 + 비밀번호)
  QDialog* askChangeKek();                      // openPass — 1 입력 · 2 노드 준비 · 3 적용
  QDialog* askBackup();                         // openBackup — 만들기 → 시험 복호화

 signals:
  void notice(const QString& text);
  void openCluster();  // [이중화 보기]

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildBands();
  QWidget* buildVolumes(QWidget* parent);
  QWidget* buildRetention(QWidget* parent);
  QWidget* buildTargets(QWidget* parent);
  QWidget* buildCrypto(QWidget* parent);
  QWidget* buildKeys(QWidget* parent);
  QWidget* buildShred(QWidget* parent);

  void loadVolumes();
  void loadCluster();
  void loadRetention();
  void loadTargets();
  void loadCrypto();
  void loadKeys();
  void loadShred();
  void fillNodes();
  void fillVolumes();
  void fillRetention();
  void fillTargets();
  void fillCrypto();
  void fillKeys();
  void fillShred();
  void refreshState();
  void retryTarget(const QString& id);
  void setMessage(QLabel* label, const QString& text, bool bad);
  QString peerDownName() const;  // 연결 안 된 이중화 피어 이름(없으면 빈 값)
  // 비밀번호(재인증) · 사유를 받는 작은 확인 창 — 서버 selftest · reinit 가 { password[, reason] } 를 받는다
  QDialog* passwordDialog(const QString& name, const QString& title, const QString& body, bool need_reason,
                          const QString& action, std::function<void(const QString& password, const QString& reason)> done);

  Deps deps_;
  bool loaded_ = false;
  int generation_ = 0;

  QList<Volume> volumes_;
  bool volumes_known_ = false;
  QStringList nodes_;
  QString node_;
  nlohmann::json cluster_;  // GET /cluster/status(단일 구성이면 없음)
  QStringList order_;
  QMap<QString, QString> names_;
  QMap<QString, int> days_;
  QMap<QString, double> kbps_;
  nlohmann::json targets_ = nlohmann::json::array();
  nlohmann::json crypto_, keys_, shred_;
  QString tested_backup_;     // 이 화면에서 시험 복호화를 통과한 백업 이름
  qint64 kek_changed_us_ = 0;  // 이 화면에서 KEK 교체를 적용한 시각 — 그 전에 만든 백업은 옛 KEK 백업

  QLabel* node_label_ = nullptr;
  QFrame* node_seg_ = nullptr;
  QList<QToolButton*> node_buttons_;
  QFrame* node_band_ = nullptr;
  QLabel* node_band_text_ = nullptr;
  QLabel* node_band_detail_ = nullptr;
  QFrame* switch_band_ = nullptr;
  QWidget* body_ = nullptr;

  ui::kit::ScreenState* vol_state_ = nullptr;
  QLabel* vol_node_ = nullptr;
  QVBoxLayout* vol_rows_ = nullptr;
  QPushButton* vol_add_ = nullptr;
  QLabel* vol_msg_ = nullptr;
  QList<QToolButton*> vol_remove_;

  ui::kit::ScreenState* ret_state_ = nullptr;
  QWidget* ret_grid_host_ = nullptr;
  QGridLayout* ret_grid_ = nullptr;
  QLabel* ret_total_ = nullptr;

  ui::kit::ScreenState* tgt_state_ = nullptr;
  QVBoxLayout* tgt_rows_ = nullptr;
  QLabel* tgt_msg_ = nullptr;
  QList<QPushButton*> tgt_retry_;

  ui::kit::ScreenState* cm_state_ = nullptr;
  QLabel* cm_state_label_ = nullptr;
  QLabel* cm_module_ = nullptr;
  QLabel* cm_selftest_ = nullptr;
  QLabel* cm_suite_ = nullptr;
  QLabel* cm_throughput_ = nullptr;
  QLabel* cm_note_ = nullptr;
  QPushButton* cm_run_ = nullptr;
  QLabel* cm_msg_ = nullptr;
  QString cm_manual_at_;  // 이 화면에서 돌린 수동 자가시험 시각

  ui::kit::ScreenState* key_state_ = nullptr;
  QLabel* key_kek_ = nullptr;
  QLabel* key_kek_state_ = nullptr;
  QLabel* key_dek_ = nullptr;
  QLabel* key_store_ = nullptr;
  QLabel* key_backup_ = nullptr;
  QPushButton* key_pass_ = nullptr;
  QPushButton* key_backup_btn_ = nullptr;
  QLabel* key_msg_ = nullptr;

  ui::kit::ScreenState* shred_state_ = nullptr;
  QVBoxLayout* shred_rows_ = nullptr;
};

}  // namespace nvr::client::screens::storage_cluster
