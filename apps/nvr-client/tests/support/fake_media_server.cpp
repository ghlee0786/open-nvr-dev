#include "support/fake_media_server.h"

#include <algorithm>
#include <cmath>

#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>

#include "common/clock.h"
#include "common/json_util.h"
#include "common/media_types.h"
#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"
#include "support/qt_test_util.h"
#include "support/test_tls.h"

namespace nvr::client::test {

namespace proto = nvr::media;
using nlohmann::json;

namespace {

void putI64(uint8_t* p, int64_t v) {
  for (size_t i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(static_cast<uint64_t>(v) >> (8 * i));
}

void writeAll(QTcpSocket* sock, const std::vector<uint8_t>& bytes) {
  sock->write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
}

// 라이브 FRAME 확장에서 tx_us 의 자리(메시지 처음부터)
constexpr size_t kTxOffset = proto::kHeaderSize + proto::kFrameMetaSize + 8;

}  // namespace

struct FakeMediaServer::Conn {
  QTcpSocket* sock = nullptr;
  proto::Decoder decoder;
  bool authed = false;
  std::map<uint32_t, QTimer*> streams;  // 타이머는 소켓의 자식 — 소켓과 함께 지워진다
};

FakeMediaServer::FakeMediaServer(QObject* parent) : QObject(parent), server_(new TlsTcpServer(this)) {
  connect(server_, &QTcpServer::newConnection, this, &FakeMediaServer::onNewConnection);
}

FakeMediaServer::~FakeMediaServer() { close(); }

bool FakeMediaServer::listen(quint16 port) {
  if (!server_->plain()) trustTestServers();
  return listenLocal(*server_, port);
}

void FakeMediaServer::setPlain() { server_->setPlain(true); }

quint16 FakeMediaServer::port() const { return server_->serverPort(); }

QString FakeMediaServer::url() const { return QStringLiteral("%1://127.0.0.1:%2").arg(server_->plain() ? QStringLiteral("tcp") : QStringLiteral("tls")).arg(port()); }

void FakeMediaServer::setStream(const Stream& stream, const QString& camera) {
  streams_[camera] = std::make_shared<const Stream>(stream);
}

void FakeMediaServer::setSessionLock(const QString& mode) {
  if (lock_ == mode) return;
  lock_ = mode;
  if (!mode.isEmpty())
    sendJson(proto::MsgType::Error, 0, {{"code", "session_locked"}, {"message", "세션이 잠겼다. 잠금을 풀어야 한다"}, {"stream_id", 0},
                                        {"fatal", false}, {"details", {{"lock_mode", ss(mode)}}}});
}

std::vector<FakeMediaServer::Received> FakeMediaServer::receivedOf(proto::MsgType type) const {
  std::vector<Received> out;
  std::copy_if(received_.begin(), received_.end(), std::back_inserter(out),
               [&](const Received& r) { return r.type == type; });
  return out;
}

void FakeMediaServer::sendJson(proto::MsgType type, uint32_t stream_id, const json& payload) {
  const auto bytes = proto::encodeJson(type, stream_id, payload);
  for (auto& [sock, c] : conns_)
    if (c->authed) writeAll(sock, bytes);
}

void FakeMediaServer::sendRaw(std::span<const uint8_t> bytes) {
  for (auto& [sock, c] : conns_) {
    sock->write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    sock->flush();
  }
}

void FakeMediaServer::dropConnections() {
  auto conns = std::move(conns_);
  conns_.clear();
  for (auto& [sock, c] : conns) {
    sock->disconnect(this);
    sock->abort();
    sock->deleteLater();
  }
}

void FakeMediaServer::close() {
  server_->close();
  dropConnections();
}

std::vector<uint8_t> FakeMediaServer::frameMessage(uint32_t stream_id, const proto::FrameMeta& meta,
                                                   std::span<const uint8_t> annexb,
                                                   std::optional<std::pair<int64_t, int64_t>> times) {
  auto msg = proto::encodeFrame(stream_id, meta, annexb);
  if (!times) return msg;
  // 메타 16B 뒤에 rx_us · tx_us 16B 를 끼운다(서버 media_server 의 라이브 FRAME 과 같은 모양).
  std::vector<uint8_t> payload;
  payload.reserve(proto::kFrameMetaSize + 16 + annexb.size());
  const auto meta_begin = msg.begin() + static_cast<std::ptrdiff_t>(proto::kHeaderSize);
  payload.insert(payload.end(), meta_begin, meta_begin + static_cast<std::ptrdiff_t>(proto::kFrameMetaSize));
  payload.resize(proto::kFrameMetaSize + 16);
  putI64(payload.data() + proto::kFrameMetaSize, times->first);
  putI64(payload.data() + proto::kFrameMetaSize + 8, times->second);
  payload.insert(payload.end(), annexb.begin(), annexb.end());
  return proto::encode(proto::MsgType::Frame, stream_id, payload, kMsgFlagFrameTimes);
}

void FakeMediaServer::onNewConnection() {
  while (QTcpSocket* sock = server_->nextPendingConnection()) {
    sock->setParent(this);
    sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    auto c = std::make_unique<Conn>();
    c->sock = sock;
    conns_[sock] = std::move(c);
    connect(sock, &QTcpSocket::readyRead, this, [this, sock] { onReadyRead(sock); });
    connect(sock, &QTcpSocket::disconnected, this, [this, sock] {
      conns_.erase(sock);
      sock->deleteLater();
    });
  }
}

void FakeMediaServer::onReadyRead(QTcpSocket* sock) {
  auto it = conns_.find(sock);
  if (it == conns_.end()) return;
  Conn& c = *it->second;
  const QByteArray bytes = sock->readAll();
  c.decoder.feed(reinterpret_cast<const uint8_t*>(bytes.constData()), static_cast<size_t>(bytes.size()));
  while (auto m = c.decoder.next()) {
    handle(c, *m);
    if (!conns_.count(sock)) return;
  }
  if (c.decoder.failed()) sock->abort();
}

void FakeMediaServer::handle(Conn& c, const proto::Message& m) {
  const json j = m.json();
  received_.push_back({m.header.type, m.header.stream_id, m.header.flags, j});
  const uint32_t sid = j.is_object() ? j.value("stream_id", 0u) : 0u;
  if (!c.authed) {
    if (m.header.type != proto::MsgType::Hello) return;
    const QString token = j.is_object() && j.contains("token") && j["token"].is_string() ? qs(j["token"].get<std::string>()) : QString();
    const QString ticket =
        j.is_object() && j.contains("ticket") && j["ticket"].is_string() ? qs(j["ticket"].get<std::string>()) : QString();
    const bool any = tokens_.isEmpty() && tickets_.isEmpty();
    const bool ok = !ticket.isEmpty() ? (any || tickets_.contains(ticket)) : (any || tokens_.contains(token));
    if (!ok) {
      writeAll(c.sock, proto::encodeJson(proto::MsgType::Error, 0,
                                         {{"code", "unauthorized"}, {"message", "토큰 · 티켓이 틀렸다"}, {"stream_id", 0}}));
      c.sock->disconnectFromHost();  // 쓴 것을 다 보낸 뒤 끊는다
      return;
    }
    if (!lock_.isEmpty()) {
      writeAll(c.sock, proto::encodeJson(proto::MsgType::Error, 0,
                                         {{"code", "session_locked"}, {"message", "세션이 잠겼다. 잠금을 풀어야 한다"}, {"stream_id", 0}, {"fatal", true}}));
      c.sock->disconnectFromHost();
      return;
    }
    c.authed = true;
    writeAll(c.sock, proto::encodeJson(proto::MsgType::HelloOk, 0, {{"session", "fake-" + std::to_string(++sessions_)}}));
    return;
  }
  if ((m.header.type == proto::MsgType::OpenLive && lock_ == QLatin1String("screen")) ||
      (m.header.type == proto::MsgType::OpenPlayback && !lock_.isEmpty()))
    return writeAll(c.sock, proto::encodeJson(proto::MsgType::Error, sid,
                                              {{"code", "session_locked"}, {"message", "세션이 잠겼다. 잠금을 풀어야 한다"}, {"stream_id", sid}, {"fatal", false}}));
  switch (m.header.type) {
    case proto::MsgType::OpenLive: return openLive(c, sid, qs(j.value("camera", "")));
    case proto::MsgType::Close:
      if (auto t = c.streams.find(sid); t != c.streams.end()) {
        t->second->deleteLater();
        c.streams.erase(t);
      }
      return;
    case proto::MsgType::Ping:
      if (!ignore_ping_) writeAll(c.sock, proto::encode(proto::MsgType::Pong, 0, {}));
      return;
    default: return;  // OPEN_PLAYBACK · CONTROL · PONG 은 기록만 한다
  }
}

void FakeMediaServer::openLive(Conn& c, uint32_t sid, const QString& camera) {
  auto it = streams_.find(camera);
  if (it == streams_.end()) it = streams_.find(QString());
  if (it == streams_.end()) {
    writeAll(c.sock, proto::encodeJson(proto::MsgType::Error, 0,
                                       {{"code", "not_found"}, {"message", "카메라가 없다"}, {"stream_id", sid}}));
    return;
  }
  const std::shared_ptr<const Stream> s = it->second;
  json info{{"stream_id", sid},
            {"camera", ss(camera)},
            {"codec", nvr::codecName(s->codec)},
            {"width", s->width},
            {"height", s->height},
            {"extradata", nvr::base64Encode(s->extradata)}};
  if (!s->profile.isEmpty()) info["profile"] = ss(s->profile);
  writeAll(c.sock, proto::encodeJson(proto::MsgType::StreamInfo, sid, info));
  if (s->aus.empty()) return;

  auto* timer = new QTimer(c.sock);
  timer->setInterval(std::max(1, static_cast<int>(std::lround(1000.0 / s->fps))));
  QTcpSocket* sock = c.sock;
  const int64_t base_ts = wallUs();
  auto index = std::make_shared<size_t>(0);
  auto tick = [this, sock, sid, s, base_ts, index, timer] {
    if (!s->loop && *index >= s->aus.size()) return timer->stop();
    sendFrame(sock, sid, *s, (*index)++, base_ts);
  };
  connect(timer, &QTimer::timeout, this, tick);
  c.streams[sid] = timer;
  tick();  // 첫 프레임은 STREAM_INFO 바로 뒤에(실제 서버의 GOP 캐시처럼)
  timer->start();
}

void FakeMediaServer::sendFrame(QTcpSocket* sock, uint32_t sid, const Stream& s, size_t index, int64_t base_ts) {
  if (lock_ == QLatin1String("screen")) return;
  const auto& au = s.aus[index % s.aus.size()];
  proto::FrameMeta meta;
  meta.ts_us = base_ts + static_cast<int64_t>(std::llround(static_cast<double>(index) * 1e6 / s.fps));
  meta.codec = s.codec;
  if (nvr::nal::isKeyframe(s.codec, au)) meta.frame_flags |= proto::kFrameKey;
  if (index < static_cast<size_t>(std::max(0, s.catch_up))) meta.frame_flags |= kFrameCatchUp;
  std::vector<uint8_t> msg;
  if (s.frame_times) {
    msg = frameMessage(sid, meta, au, std::pair<int64_t, int64_t>{monoUs(), 0});
    putI64(msg.data() + kTxOffset, monoUs());  // tx_us 는 소켓에 쓰기 직전
  } else {
    msg = frameMessage(sid, meta, au);
  }
  writeAll(sock, msg);
  ++frames_sent_;
}

}  // namespace nvr::client::test
