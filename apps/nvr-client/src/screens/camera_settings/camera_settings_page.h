#pragma once
// 카메라 설정 — 설정 작업 공간의 페이지 "camera"(objectName S10). 와이어프레임 CameraSettings.dc.html.
//   머리줄: 설정 › 카메라 › <지역 경로> › [카메라 ▾] · ? · 저장 상태(✓ 저장됨 · ● 저장 안 됨 n · ✕ 저장 실패 · 읽기 전용 · 저장 잠김)
//          · [되돌리기] [저장]. 카메라 칸은 바꾼 것이 있으면 저장하거나 되돌릴 때까지 잠긴다.
//   저장 실패 띠: 원인 · 변경 n개 유지 + [다시 시도] [버리기]
//   왼쪽 설정 메뉴(CameraNav, S10-01): 스트림 · 녹화(기본) · 보안 · 계정 · 일반 · 장치는 이 페이지 안 묶음, 그 밖은 다른 화면으로.
//   스트림 · 녹화: 머리 카드(이름 · ID · 모델 · 주소 · REC · [장치 교체]) · 채널(녹화 · 라이브 프로파일, 사다리 · 빠른 시작
//   스위치, 전송) · 세그먼트 길이(+ 그룹에 적용) · 녹화 모드 · 주간 스케줄 · 버퍼 · 보존 · 녹음 잠금([해제 요청…]) · 암호 · 이중
//   녹화 · 이벤트 저장(대상 · 업로드 대기) · 예상 사용량. 보안 · 계정: 계정 · 비밀번호 · 인증 방식 · Basic 허용 스위치(+ 경고 띠).
// 저장은 PUT /cameras/{id} 한 번(바뀐 필드 + 녹화 설정 전체)이라 일부만 반영되지 않는다. 녹화 끄기는 위험 확인을 거친다.
// 계약에 있으나 서버가 아직 돌려주지 않는 필드(allow_basic_auth · fast_start · ladder_large_record)는 카메라 JSON 에 그 키가
// 있을 때만 바꿀 수 있고, 없으면 비활성 + "서버 준비 중" 툴팁이다. 이벤트 저장 대상은 GET /storage/event-targets 로 판정한다.
#include <functional>

#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/camera_settings/camera_settings_logic.h"

class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDialog;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace nvr::client::net {
class RestClient;
class SessionManager;
struct ApiResult;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class DangerConfirm;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::camera_settings {

class CameraNav;
class ScheduleGrid;
class SwitchButton;

class CameraSettingsPage : public QWidget {
  Q_OBJECT
 public:
  // 다른 화면(의도 · 인자)을 열 수 있는가 — 설정 메뉴 · 링크가 등록되지 않은 화면으로 가지 않게. 없으면 모두 연다.
  using LinkCheck = std::function<bool(const QString& intent, const QVariantMap& args)>;
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 권한(camera.manage) · 서버 전환 중 저장 잠금. 없으면 둘 다 보지 않는다.
    LinkCheck can_open;
  };

  explicit CameraSettingsPage(Deps deps, QWidget* parent = nullptr);

  // 카메라 목록을 다시 받는다(고른 카메라는 그대로)
  void refreshCameras();
  // 바꾼 것이 있으면 무시한다(저장하거나 되돌린 뒤 고른다)
  void setCamera(const QString& id);
  QString camera() const { return camera_; }

  const nlohmann::json& base() const { return base_; }
  const nlohmann::json& draft() const { return draft_; }
  int dirtyCount() const;
  bool readOnly() const;
  bool saveFailed() const { return failed_; }
  bool groupPending() const { return group_pending_; }

  void save();
  void revert();
  // 녹화 모드 [끄기] — 위험 확인(사유 · 카메라 이름). 확인하면 초안만 끈다(저장할 때 반영).
  ui::kit::DangerConfirm* askRecordingOff();
  // [그룹에 적용…] — 같은 그룹 카메라 목록(현재 값 → 새 값) 확인
  QDialog* askGroupApply();
  // [장치 교체]
  QDialog* askReplace();
  // 녹음 [해제 요청…] — 근거 · 사유 · 비밀번호 재확인 → PUT /cameras/{id} {site_type, audio_policy, audio_basis,
  // current_password}(PRD R8.10 계약). 페이지 초안과 따로 바로 보내고, 성공이면 닫고 카메라를 다시 불러온다.
  QDialog* askAudioUnlock();

  // 서버 전환 중(SessionManager Reconnecting) — 칸 · 스위치를 잠그고, 그동안 누른 저장은 전환이 끝나면 다시 보낸다.
  // session 의 stateChanged 가 이것을 부른다.
  void setServerSwitching(bool on);
  bool serverSwitching() const { return switching_; }
  bool resendPending() const { return resend_pending_; }

  // 설정 메뉴의 이 페이지 안 묶음: "stream"(기본) · "sec" · "general"
  QString section() const { return section_; }
  void setSection(const QString& id);

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  void notice(const QString& text);
  // [PTZ · 마스킹] — 이 카메라로 프라이버시 페이지를 연다
  void privacyRequested(const QString& camera);

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildFailBand();
  QWidget* buildNav();
  void pickNav(const QString& id);
  void loadRegions();
  void loadTargets();
  void fillTargets();
  // 계약 필드가 서버 JSON 에 있으면 스위치를 켜 두고 값을 넣는다(없으면 비활성 + 서버 준비 중)
  void fillSwitch(class SwitchButton* sw, const char* key, bool def);
  // 보존 일수 고르기(운영 방침 상한 · 방침 값 표시)
  void fillRetention(int days);
  // 비밀번호 칸 — 저장된 비밀번호가 있으면 ●●● 로 채워 두고(서버는 돌려주지 않는다) 누르면 비운다
  void showPasswordMask(bool on);
  // 머리 카드 REC 글(초안 모드 · 마지막 세그먼트 닫힌 시각) — 1초마다 다시 쓴다
  void refreshRec();
  // 이중 녹화 대기 노드 id(세션의 클러스터 노드 중 지금 노드가 아닌 것). 모르면 빈 글자.
  QString standbyNode() const;
  QWidget* buildDetail();
  QWidget* buildHead(QWidget* parent);
  QWidget* buildGeneral(QWidget* parent);
  QWidget* buildChannels(QWidget* parent);
  QWidget* buildSegment(QWidget* parent);
  QWidget* buildMode(QWidget* parent);
  QWidget* buildBuffer(QWidget* parent);
  QWidget* buildCipher(QWidget* parent);
  QWidget* buildEvents(QWidget* parent);
  QWidget* buildSecurity(QWidget* parent);

  void loadCamera(const QString& id);
  void loadGroups();
  void loadStats();
  // 초안 → 입력 칸(신호를 막고)
  void fillFields();
  // 초안 값을 바꾸고 표시를 새로 한다
  void setDraft(const QString& key, const nlohmann::json& value);
  void setRecording(const char* key, const nlohmann::json& value);
  void refreshState();
  void refreshSegment();
  void refreshMode();
  void refreshUsage();
  void finishSave(const net::ApiResult& r);
  void saveGroup(int index, int generation);
  void fail(const QString& reason);
  nlohmann::json cameraById(const QString& id) const;

  Deps deps_;
  nlohmann::json cameras_ = nlohmann::json::array();
  QString camera_;
  nlohmann::json base_ = nlohmann::json::object(), draft_ = nlohmann::json::object();
  bool loaded_ = false;
  bool filling_ = false;  // fillFields 중 — 칸의 변경 신호를 초안 변경으로 보지 않는다
  bool saving_ = false;
  bool failed_ = false;
  bool forbidden_ = false;  // 저장이 403 — 이 카메라는 읽기 전용
  QString fail_reason_;
  QString off_reason_;  // 녹화 끄기 사유 — 저장 본문에 싣는다
  int generation_ = 0;  // 카메라를 바꾸면 올린다 — 앞 카메라의 늦은 응답을 버린다
  double record_kbps_ = 0;
  QString record_state_;
  qint64 last_segment_us_ = 0;  // 진단 channels.record.last_segment_us(마지막 세그먼트를 닫은 시각, epoch µs)
  int rec_ticks_ = 0;           // 1초 틱 — 5번마다 진단을 다시 받는다
  bool password_mask_ = false;  // 비밀번호 칸이 저장된 비밀번호 표시(●●●)다
  // 같은 그룹(첫 그룹) · 적용 예정
  QString group_name_;
  QStringList group_members_;
  bool group_pending_ = false;
  int group_failed_ = 0;
  QString section_ = QStringLiteral("stream");
  nlohmann::json regions_ = nlohmann::json::array();
  // 이벤트 저장 대상(GET /storage/event-targets) — 판정 전 · 있음 · 서버 준비 중 · 권한 없음 · 오류
  nlohmann::json targets_ = nlohmann::json::array();
  QString targets_note_;  // 대상 목록을 못 받은 까닭(칸 툴팁)
  bool switching_ = false;              // 서버 전환 중
  bool resend_pending_ = false;         // 전환 중에 누른 저장 — 전환 뒤 다시 보낸다
  QAbstractButton* multicast_ = nullptr;

  // 머리줄 · 띠
  QLabel* path_name_ = nullptr;
  QComboBox* camera_box_ = nullptr;
  QLabel* status_ = nullptr;
  QPushButton* revert_ = nullptr;
  QPushButton* save_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  // 설정 메뉴 · 묶음
  class CameraNav* nav_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QWidget* stream_box_ = nullptr;
  QWidget* general_card_ = nullptr;
  QWidget* security_card_ = nullptr;
  QWidget* body_ = nullptr;
  // 상세
  QLabel* head_name_ = nullptr;
  QLabel* head_meta_ = nullptr;
  QLabel* head_rec_ = nullptr;
  QLineEdit* name_ = nullptr;
  QLineEdit* host_ = nullptr;
  QSpinBox* port_ = nullptr;
  QLabel* general_changed_ = nullptr;
  QComboBox* record_profile_ = nullptr;
  QComboBox* live_profile_ = nullptr;
  QLabel* ladder_small_ = nullptr;
  QLabel* ladder_big_ = nullptr;
  class SwitchButton* ladder_ = nullptr;
  class SwitchButton* fast_ = nullptr;
  QButtonGroup* transport_ = nullptr;
  QLabel* channels_changed_ = nullptr;
  QLabel* segment_value_ = nullptr;
  QLabel* segment_actual_ = nullptr;
  QLabel* segment_per_day_ = nullptr;
  QLabel* segment_index_ = nullptr;
  QButtonGroup* segment_presets_ = nullptr;
  QLabel* segment_changed_ = nullptr;
  QLabel* group_label_ = nullptr;
  QPushButton* group_apply_ = nullptr;
  QWidget* group_pending_box_ = nullptr;
  QLabel* group_pending_label_ = nullptr;
  QButtonGroup* modes_ = nullptr;
  QButtonGroup* brushes_ = nullptr;
  ScheduleGrid* grid_ = nullptr;
  QLabel* mode_changed_ = nullptr;
  QLabel* schedule_note_ = nullptr;
  QLabel* tz_ = nullptr;
  QComboBox* pre_ = nullptr;
  QComboBox* post_ = nullptr;
  QComboBox* retention_ = nullptr;
  QLabel* buffer_changed_ = nullptr;
  QLabel* audio_lock_ = nullptr;
  QPushButton* audio_request_ = nullptr;
  QComboBox* cipher_ = nullptr;
  class SwitchButton* dual_ = nullptr;
  QLabel* dual_label_ = nullptr;
  QLabel* cipher_changed_ = nullptr;
  QComboBox* event_target_ = nullptr;
  QPushButton* event_pending_ = nullptr;
  QLabel* usage_node_ = nullptr;
  QLabel* usage_total_ = nullptr;
  QLineEdit* user_ = nullptr;
  QLineEdit* password_ = nullptr;
  QLabel* security_changed_ = nullptr;
  QLabel* auth_label_ = nullptr;
  class SwitchButton* basic_ = nullptr;
  QLabel* basic_label_ = nullptr;
  QFrame* basic_warn_ = nullptr;
  QList<QWidget*> editors_;  // 읽기 전용 · 저장 중에 끄는 칸
};

}  // namespace nvr::client::screens::camera_settings
