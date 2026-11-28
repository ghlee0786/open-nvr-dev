#include "layout/layout_sync.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include "common/json_util.h"
#include "layout/layout_merge.h"

namespace nvr::client::layout {
namespace {

using nlohmann::json;

// 서버가 계속 409 를 주면(다른 PC 가 쉬지 않고 저장) 여기서 멈추고 다음 변경 · 재접속 때 다시 한다
constexpr int kMaxConflictsInRow = 3;

int64_t versionOf(const json& j) {
  if (!j.is_object()) return 0;
  auto it = j.find("version");
  return it != j.end() && it->is_number_integer() ? it->get<int64_t>() : 0;
}

// 내용만 비교(version 은 동기화 정보)
json withoutVersion(json j) {
  if (j.is_object()) j.erase("version");
  return j;
}

}  // namespace

LayoutSync::LayoutSync(LayoutModel* model, ILayoutRemote* remote, QString cache_path, QObject* parent)
    : QObject(parent), model_(model), remote_(remote), cache_path_(std::move(cache_path)) {
  debounce_.setSingleShot(true);
  debounce_.setInterval(500);
  connect(&debounce_, &QTimer::timeout, this, &LayoutSync::save);
}

void LayoutSync::start() {
  if (!model_ || !remote_) return;
  setDirty(false);  // 앞 세대의 dirty 를 이 사용자에게 넘기지 않는다 — 이 사용자 캐시가 다시 정한다
  base_ = nullptr;
  loadCache();
  connect(model_, &LayoutModel::changed, this, &LayoutSync::onModelChanged, Qt::UniqueConnection);
  connect(remote_, &ILayoutRemote::onlineChanged, this, &LayoutSync::onOnlineChanged, Qt::UniqueConnection);
  fetch();
}

void LayoutSync::stop() {
  debounce_.stop();
  ++gen_;
  fetched_ = fetching_ = saving_ = again_ = false;
  conflicts_in_row_ = 0;
  base_ = nullptr;
  setDirty(false);
  // 다음 start 까지 모델 변경을 듣지 않고 캐시 경로도 비운다 — 그 사이 모델 쓰기가 앞 캐시를 덮거나 dirty 가 되지 않게
  if (model_) disconnect(model_, &LayoutModel::changed, this, &LayoutSync::onModelChanged);
  if (remote_) disconnect(remote_, &ILayoutRemote::onlineChanged, this, &LayoutSync::onOnlineChanged);
  cache_path_.clear();
  if (model_) applyToModel(fromJson(nlohmann::json::object()));  // 캐시는 쓰지 않는다(그 사용자 것)
}

void LayoutSync::flush() { save(); }

void LayoutSync::onModelChanged() {
  if (applying_) return;
  setDirty(true);
  writeCache();
  debounce_.start();
}

void LayoutSync::onOnlineChanged(bool online) {
  if (!online) return;
  if (!fetched_)
    fetch();  // 처음 받기에 실패했으면 받은 뒤(dirty 면 거기서 올린다)
  else
    save();
}

void LayoutSync::fetch() {
  if (fetching_ || !remote_) return;
  fetching_ = true;
  QPointer<LayoutSync> self(this);
  remote_->fetch([self, gen = gen_](LayoutRemoteResult r) {
    if (self && self->gen_ == gen) self->onFetched(r);
  });
}

void LayoutSync::onFetched(const LayoutRemoteResult& r) {
  fetching_ = false;
  // 오프라인 · 오류면 캐시 판으로 계속 쓰고 다시 연결될 때 받는다
  if (r.status != LayoutRemoteResult::Status::Ok || !r.layout.is_object() || !model_) return;
  fetched_ = true;
  if (dirty_) {
    // 올리지 못한 로컬 변경이 있다 — base 기준으로 올리고, 서버가 앞서 있으면 409 병합으로 합친다.
    // 캐시가 없어 base 를 모르면 로컬이 출발한 빈 판을 base 로 — 로컬이 건드리지 않은 섹션(windows · rotation 등)을
    // 기본값이 서버 값을 덮는 「양쪽 바뀜」 으로 보지 않게
    if (base_.is_null()) base_ = toJson(Layout{});
    save();
    return;
  }
  base_ = r.layout;
  applyToModel(fromJson(base_));
  writeCache();
}

void LayoutSync::save() {
  debounce_.stop();
  if (!dirty_ || !model_ || !remote_) return;
  if (!fetched_) return;  // 이 사용자의 서버 판을 받기 전에는 올리지 않는다(받은 뒤 onFetched 가 올린다)
  if (saving_) {
    again_ = true;  // 끝난 뒤 한 번 더
    return;
  }
  if (!remote_->online()) return;  // onlineChanged(true) 때 올린다
  saving_ = true;
  again_ = false;
  const json sent = toJson(model_->layout());
  QPointer<LayoutSync> self(this);
  remote_->put(sent, versionOf(base_), [self, sent, gen = gen_](LayoutRemoteResult r) {
    if (self && self->gen_ == gen) self->onPutDone(r, sent);
  });
}

void LayoutSync::onPutDone(const LayoutRemoteResult& r, const json& sent) {
  saving_ = false;
  if (!model_) return;
  using Status = LayoutRemoteResult::Status;
  if (r.status == Status::Ok && r.layout.is_object()) {
    conflicts_in_row_ = 0;
    base_ = r.layout;
    const int64_t version = versionOf(base_);
    // 저장하는 동안 생긴 변경을 덮지 않도록 내용은 그대로 두고 판 번호만 고친다
    model_->setVersion(version);
    setDirty(withoutVersion(toJson(model_->layout())) != withoutVersion(sent));
    writeCache();
    emit saved(version);
  } else if (r.status == Status::Conflict && r.layout.is_object()) {
    if (++conflicts_in_row_ > kMaxConflictsInRow) {
      conflicts_in_row_ = 0;
      return;
    }
    MergeResult m = mergeLayouts(fromJson(base_), model_->layout(), fromJson(r.layout));
    base_ = r.layout;
    applyToModel(m.layout);
    setDirty(true);
    writeCache();
    emit conflictMerged(m.conflicts);
    save();  // 서버 version 으로 다시
    return;
  } else {
    writeCache();  // Offline · Error — dirty 그대로
  }
  if (again_ && dirty_) save();
}

void LayoutSync::applyToModel(const Layout& l) {
  applying_ = true;
  model_->replace(l);
  applying_ = false;
}

void LayoutSync::setDirty(bool dirty) {
  if (dirty_ == dirty) return;
  dirty_ = dirty;
  emit pendingChanged(dirty);
}

void LayoutSync::loadCache() {
  if (cache_path_.isEmpty()) return;
  QFile f(cache_path_);
  if (!f.open(QIODevice::ReadOnly)) return;
  auto j = parseJson(f.readAll());
  if (!j || !j->is_object()) return;
  if (auto it = j->find("base"); it != j->end() && it->is_object()) base_ = *it;
  if (auto it = j->find("local"); it != j->end() && it->is_object()) applyToModel(fromJson(*it));
  if (auto it = j->find("dirty"); it != j->end() && it->is_boolean()) setDirty(it->get<bool>());
}

void LayoutSync::writeCache() {
  if (cache_path_.isEmpty() || !model_) return;
  QDir().mkpath(QFileInfo(cache_path_).absolutePath());
  const json j = {{"base", base_}, {"local", toJson(model_->layout())}, {"dirty", dirty_}};
  QSaveFile f(cache_path_);
  if (!f.open(QIODevice::WriteOnly)) return;
  f.write(toBytes(j));
  f.commit();
}

}  // namespace nvr::client::layout
