#include "gridview/live_source.h"

#include <utility>

namespace nvr::client::gridview {

QString tileStateId(TileState state) {
  switch (state) {
    case TileState::T0Connecting: return QStringLiteral("T0");
    case TileState::T1Recording: return QStringLiteral("T1");
    case TileState::T2Selected: return QStringLiteral("T2");
    case TileState::T3Event: return QStringLiteral("T3");
    case TileState::T3sCritical: return QStringLiteral("T3s");
    case TileState::T4Reconnecting: return QStringLiteral("T4");
    case TileState::T5AuthFailed: return QStringLiteral("T5");
    case TileState::T6Forbidden: return QStringLiteral("T6");
    case TileState::T7MainSwitch: return QStringLiteral("T7");
    case TileState::T8DecoderOverload: return QStringLiteral("T8");
    case TileState::T9DropTarget: return QStringLiteral("T9");
    case TileState::T10NotRecording: return QStringLiteral("T10");
    case TileState::T11RecordingGap: return QStringLiteral("T11");
    case TileState::T12Failover: return QStringLiteral("T12");
    case TileState::T13Locked: return QStringLiteral("T13");
  }
  return {};
}

LiveHandle::LiveHandle(QObject* parent)
    : QObject(parent), pipeline_(new video::LivePipeline(video::LivePipeline::Mode::Live, this)) {}

void LiveHandle::setStatus(LiveStatus status) {
  if (status == status_) return;
  status_ = std::move(status);
  emit statusChanged();
}

}  // namespace nvr::client::gridview
