#pragma once
// 프라이버시 마스킹 · PTZ 제한 — 설정 작업 공간의 페이지 "privacy"(objectName S22). 와이어프레임 Privacy.dc.html.
//   머리줄: 설정 › 카메라 › [카메라] › PTZ · 마스킹 · ? · 저장 상태 · [되돌리기] [저장]
//   해상도 변경 띠(S22-06): ▲ 해상도 바뀜 a → b · 마스크 위치 확인 전 · 내보내기 막힘 + [위치 확인 완료]
//   왼쪽: 설정 메뉴(CameraNav — PTZ · 마스킹 고름)
//   가운데: 마스크 도구(선택 · 사각형 · 다각형 · 지우기) · 라이브 영상 위 마스크 편집 · 적용 범위(라이브 · 재생 · 내보내기 스위치
//          · 원본에 입히기)
//   오른쪽: 마스크 목록 · 마스크 해제(UNMASK · 라이브 해제 스위치 · 최근 해제) · PTZ 제한(팬 · 틸트 · 홈 복귀 · 허용 프리셋 칩)
//          · 녹음 잠금.
// 서버 판정: 카메라 JSON 에 privacy_masks · ptz_limits 필드가 없으면 그 저장은 서버 준비 중 — 그린 영역은 이 화면에만 남고
// 저장은 잠긴다(서버가 모르는 키를 조용히 버리므로 200 을 성공으로 보지 않는다). 원본에 입히기는 위험 확인을 거친다.
#include <functional>

#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/camera_settings/camera_settings_logic.h"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
class SessionManager;
struct ApiResult;
}  // namespace nvr::client::net

namespace nvr::client::gridview {
class ILiveSource;
class LiveHandle;
}  // namespace nvr::client::gridview

namespace nvr::client::ui::kit {
class DangerConfirm;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::camera_settings {

class CameraNav;
class MaskCanvas;
class SwitchButton;
class VideoStage;

class PrivacyPage : public QWidget {
  Q_OBJECT
 public:
  // 다른 화면(의도 · 인자)을 열 수 있는가 — 설정 메뉴 · 링크가 등록되지 않은 화면으로 가지 않게. 없으면 모두 연다.
  using LinkCheck = std::function<bool(const QString& intent, const QVariantMap& args)>;
  struct Deps {
    net::RestClient* rest = nullptr;
    gridview::ILiveSource* live = nullptr;   // 마스크 밑 라이브 영상. 없으면 빈 영상 판.
    net::SessionManager* session = nullptr;  // camera.manage 권한 · 서버 전환 중 잠금. 없으면 보지 않는다.
    LinkCheck can_open;
  };

  explicit PrivacyPage(Deps deps, QWidget* parent = nullptr);
  ~PrivacyPage() override;

  void refreshCameras();
  // 바꾼 것이 있으면 무시한다
  void setCamera(const QString& id);
  QString camera() const { return camera_; }

  const PrivacyDraft& draft() const { return draft_; }
  const PtzLimits& ptz() const { return ptz_; }
  // 마스크(·PTZ 카메라면 PTZ 제한) 저장 필드가 서버에 없다
  bool serverPending() const;
  int dirtyCount() const;
  bool readOnly() const;
  MaskCanvas* canvas() const { return canvas_; }

  void save();
  void revert();
  // [원본 녹화에 입히기…] — 되돌릴 수 없음 · 사유 · 카메라 이름
  ui::kit::DangerConfirm* askBurnIn();

  // [위치 확인 완료](S22-06) — 해상도 변경 재확인을 초안에서 지운다(저장할 때 반영 · 감사)
  void confirmResolution();

  // 서버 전환 중(SessionManager Reconnecting) — 칸을 잠그고, 그동안 누른 저장은 전환이 끝나면 다시 보낸다
  void setServerSwitching(bool on);
  bool serverSwitching() const { return switching_; }
  bool resendPending() const { return resend_pending_; }

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  void notice(const QString& text);
  // 설정 메뉴의 카메라 묶음(스트림 · 녹화 · 보안 · 계정 · 일반) 또는 [카메라 설정] — 이 카메라로 카메라 설정을 연다
  void cameraSettingsRequested(const QString& camera, const QString& section);

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildPending();
  QWidget* buildMain(QWidget* parent);
  QWidget* buildSide(QWidget* parent);
  QWidget* buildPtz(QWidget* parent);

  void loadCamera(const QString& id);
  void fillFields();
  void fillPresets();
  void refreshState();
  void refreshList();
  void openLive();
  void closeLive();
  void pickNav(const QString& id);
  void loadUnmaskAudit();
  // UNMASK 보유자 수(S22-03 "UNMASK · n명") — GET /users 의 사용자마다 GET /users/{id}/effective?camera= 의 effective_perms 에
  // UNMASK(256) 비트가 있는 수. user.manage · role.manage 가 없거나 하나라도 실패하면 수 대신 "역할 · 권한" 링크 글.
  void loadUnmaskHolders();

  Deps deps_;
  nlohmann::json cameras_ = nlohmann::json::array();
  QString camera_;
  nlohmann::json camera_json_;
  bool loaded_ = false;
  bool filling_ = false;
  bool saving_ = false;
  bool has_ptz_ = false;
  QString fail_reason_;
  QString burn_reason_;
  int generation_ = 0;
  PrivacyDraft base_draft_, draft_;
  PtzLimits base_ptz_, ptz_;
  QPointer<gridview::LiveHandle> live_;

  int unmask_holders_ = -1;        // UNMASK 보유자 수(모르면 -1)
  bool review_confirmed_ = false;  // 이번에 [위치 확인 완료] 를 눌렀다 — 영상 판 표시 "· 확인됨"
  bool switching_ = false;         // 서버 전환 중
  bool resend_pending_ = false;    // 전환 중에 누른 저장 — 전환 뒤 다시 보낸다
  QPushButton* roles_link_ = nullptr;
  QLabel* audio_lock_ = nullptr;

  CameraNav* nav_ = nullptr;
  QFrame* review_ = nullptr;
  QLabel* review_text_ = nullptr;
  SwitchButton* live_unmask_ = nullptr;
  QLabel* live_unmask_label_ = nullptr;
  QLabel* unmask_recent_ = nullptr;
  QComboBox* camera_box_ = nullptr;
  QLabel* status_ = nullptr;
  QPushButton* revert_ = nullptr;
  QPushButton* save_ = nullptr;
  QFrame* pending_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QButtonGroup* tools_ = nullptr;
  QToolButton* delete_ = nullptr;
  VideoStage* stage_ = nullptr;
  MaskCanvas* canvas_ = nullptr;
  SwitchButton* scope_live_ = nullptr;
  SwitchButton* scope_playback_ = nullptr;
  SwitchButton* scope_export_ = nullptr;
  QLabel* export_warn_ = nullptr;
  QPushButton* burn_ = nullptr;
  QWidget* burn_on_ = nullptr;
  QLabel* mask_count_ = nullptr;
  QListWidget* mask_list_ = nullptr;
  QLabel* no_masks_ = nullptr;
  ui::kit::ScreenState* ptz_state_ = nullptr;
  QSpinBox* pan_min_ = nullptr;
  QSpinBox* pan_max_ = nullptr;
  QSpinBox* tilt_min_ = nullptr;
  QSpinBox* tilt_max_ = nullptr;
  QComboBox* home_ = nullptr;
  QVBoxLayout* presets_box_ = nullptr;
  QWidget* presets_ = nullptr;
  QList<QWidget*> editors_;
};

}  // namespace nvr::client::screens::camera_settings
