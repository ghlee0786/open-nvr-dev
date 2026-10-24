#include "gridview/live_source.h"

#include <utility>

namespace nvr::client::gridview {

LiveHandle::LiveHandle(QObject* parent)
    : QObject(parent), pipeline_(new video::LivePipeline(video::LivePipeline::Mode::Live, this)) {}

void LiveHandle::setStatus(LiveStatus status) {
  if (status == status_) return;
  status_ = std::move(status);
  emit statusChanged();
}

}  // namespace nvr::client::gridview
