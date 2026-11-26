#pragma once
// 레이아웃 서버 동기화(계약 10 · PRD R11) — 0.5초 디바운스 저장 · If-Match · 409 탭 단위 병합 · 오프라인 캐시.
//
// 로컬 캐시(cache_path) = {"base":<마지막으로 동기화된 서버 판>,"local":<로컬 판>,"dirty":bool}.
// 모델이 바뀔 때마다 임시 파일 + rename(QSaveFile)으로 통째로 다시 쓴다 — 저장 도중 꺼져도 앞 판이 남는다.
//
// 흐름: start() → 캐시를 모델에 올림 → fetch. 깨끗하면 서버 판을 모델에, dirty 면 base 기준으로 put.
//   모델 changed → 디바운스 → put(If-Match = base.version)
//   200 → base = 응답 · 모델 version 만 갱신(저장 중 생긴 변경 보존) · saved
//   409 → mergeLayouts(base, 모델, 서버) 를 모델에 넣고 서버 version 으로 다시 put · conflictMerged
//   Offline → dirty 로 남겨 두고 onlineChanged(true) 때 올림. Error → 다음 변경 · 재접속 때 다시.
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <nlohmann/json.hpp>

#include "common/layout_remote.h"
#include "layout/layout_model.h"

namespace nvr::client::layout {

class LayoutSync : public QObject {
  Q_OBJECT
 public:
  LayoutSync(LayoutModel* model, ILayoutRemote* remote, QString cache_path, QObject* parent = nullptr);

  void start();
  // 로그아웃 — 대기 중 저장을 취소하고 모델 · 판을 비운다(앞 사용자 탭 · 카메라가 남지 않게). 걸려 있던 받기 · 저장의 응답은
  // 버린다. 캐시 파일은 그 사용자 것이라 그대로 둔다. 모델 변경 · 연결 신호를 끊고 캐시 경로를 비운다(다음 start 전에
  // setCachePath). 다시 start() 하면 dirty 를 내리고 그 사용자 캐시 · 서버 판부터.
  void stop();
  // 사용자마다 캐시를 따로 둔다 — start() 전에 정한다.
  void setCachePath(QString path) { cache_path_ = std::move(path); }
  void setDebounceMs(int ms) { debounce_.setInterval(ms); }
  // 서버에 아직 올리지 못한 로컬 변경이 있는가
  bool dirty() const { return dirty_; }
  // 디바운스를 기다리지 않고 지금 올린다(종료 직전 등)
  void flush();

 signals:
  void saved(qint64 version);
  void conflictMerged(QStringList tabs);  // 409 병합 뒤 — 양쪽에서 바뀌어 로컬 판을 고른 탭 id(없으면 빈 목록)
  void pendingChanged(bool pending);      // dirty() 가 바뀔 때

 private:
  void onModelChanged();
  void onOnlineChanged(bool online);
  void fetch();
  void onFetched(const LayoutRemoteResult& r);
  void save();
  void onPutDone(const LayoutRemoteResult& r, const nlohmann::json& sent);
  void applyToModel(const Layout& l);
  void setDirty(bool dirty);
  void loadCache();
  void writeCache();

  QPointer<LayoutModel> model_;
  QPointer<ILayoutRemote> remote_;
  QString cache_path_;
  QTimer debounce_;
  nlohmann::json base_;  // 마지막으로 동기화된 서버 판(모르면 null)
  bool dirty_ = false;
  bool fetched_ = false, fetching_ = false;
  bool saving_ = false, again_ = false;
  bool applying_ = false;  // 우리가 모델을 바꾸는 중 — 그 changed() 는 저장 트리거가 아니다
  int conflicts_in_row_ = 0;
  int gen_ = 0;  // stop() 마다 +1 — 앞 세대의 받기 · 저장 응답은 버린다
};

}  // namespace nvr::client::layout
