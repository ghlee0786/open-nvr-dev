#pragma once
// 시험용 레이아웃 원격 저장소 — PUT 을 받으면 판 번호를 하나 올려 그대로 돌려준다. setOnline(false) 면 올리지 않는다
// (LayoutSync 가 dirty 로 남긴다 — 서버 전환 중 "저장 대기 n건").
#include <QTimer>

#include "common/layout_remote.h"

namespace nvr::client::test {

class MemoryLayoutRemote : public ILayoutRemote {
 public:
  using ILayoutRemote::ILayoutRemote;

  void fetch(std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, done] {
      ++fetches_;
      LayoutRemoteResult r;
      r.status = online_ ? LayoutRemoteResult::Status::Ok : LayoutRemoteResult::Status::Offline;
      r.layout = stored_.is_object() ? stored_ : nlohmann::json{{"version", 0}};
      done(r);
    });
  }
  void put(const nlohmann::json& layout, int64_t, std::function<void(LayoutRemoteResult)> done) override {
    ++puts_;
    QTimer::singleShot(0, this, [this, layout, done] {
      LayoutRemoteResult r;
      if (!online_) {
        r.status = LayoutRemoteResult::Status::Offline;
        return done(r);
      }
      stored_ = layout;
      stored_["version"] = ++version_;
      r.status = LayoutRemoteResult::Status::Ok;
      r.layout = stored_;
      done(r);
    });
  }
  bool online() const override { return online_; }
  void setOnline(bool on) {
    if (online_ == on) return;
    online_ = on;
    emit onlineChanged(on);
  }
  int puts() const { return puts_; }
  int fetches() const { return fetches_; }
  // 서버에 이미 있는 판(처음 받기 결과)
  void seed(nlohmann::json layout) {
    stored_ = std::move(layout);
    stored_["version"] = ++version_;
  }

 private:
  bool online_ = true;
  int64_t version_ = 0;
  int puts_ = 0, fetches_ = 0;
  nlohmann::json stored_;
};

}  // namespace nvr::client::test
