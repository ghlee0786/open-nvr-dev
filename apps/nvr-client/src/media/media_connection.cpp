#include "media/media_connection.h"

#include <span>
#include <utility>

#include <QMetaObject>
#include <QSslSocket>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include "common/clock.h"
#include "common/json_util.h"
#include "net/tls_trust.h"
#include "nvrcore/edition.h"
#include "nvrcore/encoding.h"

namespace nvr::client::media {

namespace proto = nvr::media;
using nlohmann::json;

namespace {

constexpr const char* kClientName = "nvr-client/0.1";
constexpr size_t kReadChunk = 256 * 1024;

int64_t getI64(const uint8_t* p) {
  uint64_t v = 0;
  for (size_t i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i);
  return static_cast<int64_t>(v);
}

// 서버 JSON 은 모양이 틀려도 예외 없이 읽는다(find 는 객체가 아니면 end).
QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

int64_t jint(const json& j, const char* key, int64_t def) {
  auto it = j.find(key);
  return it != j.end() && it->is_number_integer() ? it->get<int64_t>() : def;
}

// 메시지 헤더보다 JSON 의 stream_id 를 믿는다(서버 ERROR 는 헤더에 0 을 싣는다).
uint32_t jsid(const json& j, const proto::Message& m) {
  return static_cast<uint32_t>(jint(j, "stream_id", m.header.stream_id));
}

QString socketReason(QAbstractSocket::SocketError e, const QString& detail) {
  switch (e) {
    case QAbstractSocket::RemoteHostClosedError: return QStringLiteral("서버가 연결을 끊었다");
    case QAbstractSocket::ConnectionRefusedError: return QStringLiteral("연결이 거부되었다");
    case QAbstractSocket::HostNotFoundError: return QStringLiteral("서버를 찾지 못했다");
    case QAbstractSocket::SocketTimeoutError: return QStringLiteral("응답 없음");
    case QAbstractSocket::SslHandshakeFailedError: return QStringLiteral("서버 인증서를 믿을 수 없다: %1").arg(detail);
    default: return QStringLiteral("소켓 오류: %1").arg(detail);
  }
}

}  // namespace

MediaConnection::MediaConnection(QObject* parent) : QObject(parent), chunk_(kReadChunk) {}

MediaConnection::~MediaConnection() {
  // 자식 소켓이 소멸하며 내는 신호가 반쯤 소멸한 this 로 오지 않게 먼저 끊는다.
  if (socket_) {
    socket_->disconnect(this);
    socket_->abort();
  }
}

template <class F>
void MediaConnection::inOwnThread(F&& f) {
  if (QThread::currentThread() == thread())
    f();
  else
    QMetaObject::invokeMethod(this, std::forward<F>(f), Qt::QueuedConnection);
}

void MediaConnection::connectTo(const QString& host, quint16 port, const MediaAuth& auth) {
  inOwnThread([this, host, port, auth] { startConnect(host, port, auth); });
}

void MediaConnection::disconnectFromServer() {
  inOwnThread([this] { teardown({}); });
}

void MediaConnection::setKeepAliveMs(int ping_ms, int timeout_ms) {
  inOwnThread([this, ping_ms, timeout_ms] {
    ping_ms_ = ping_ms;
    timeout_ms_ = timeout_ms;
  });
}

uint32_t MediaConnection::openLive(const QString& camera, const QString& stream, QSize tile_px, bool prefetch) {
  const uint32_t sid = next_id_++;
  json j{{"stream_id", sid}, {"camera", ss(camera)}, {"stream", ss(stream)}};
  if (!tile_px.isEmpty()) j["tile_px"] = {{"w", tile_px.width()}, {"h", tile_px.height()}};
  if (prefetch) j["prefetch"] = true;
  auto bytes = proto::encodeJson(proto::MsgType::OpenLive, sid, j);
  inOwnThread([this, sid, bytes = std::move(bytes)]() mutable { sendOrQueue(sid, std::move(bytes)); });
  return sid;
}

uint32_t MediaConnection::openPlayback(const QStringList& cameras, int64_t start_us, double speed) {
  const uint32_t sid = next_id_++;
  json cams = json::array();
  for (const auto& c : cameras) cams.push_back(ss(c));
  auto bytes = proto::encodeJson(proto::MsgType::OpenPlayback, sid,
                                 {{"stream_id", sid}, {"cameras", cams}, {"start_us", start_us}, {"speed", speed}});
  inOwnThread([this, sid, bytes = std::move(bytes)]() mutable { sendOrQueue(sid, std::move(bytes)); });
  return sid;
}

void MediaConnection::control(uint32_t stream_id, const QString& op, const json& value) {
  json j{{"stream_id", stream_id}, {"op", ss(op)}};
  if (!value.is_null()) j["value"] = value;
  auto bytes = proto::encodeJson(proto::MsgType::Control, stream_id, j);
  inOwnThread([this, stream_id, bytes = std::move(bytes)]() mutable { sendOrQueue(stream_id, std::move(bytes)); });
}

void MediaConnection::close(uint32_t stream_id) {
  inOwnThread([this, stream_id] {
    // 아직 보내지 않은 스트림이면 대기열에서 빼는 것으로 끝낸다(서버는 모르는 stream_id 의 CLOSE 에 오류를 낸다).
    const auto removed = std::erase_if(pending_, [&](const Pending& p) { return p.stream_id == stream_id; });
    if (removed > 0) return;
    sendOrQueue(stream_id, proto::encodeJson(proto::MsgType::Close, stream_id, {{"stream_id", stream_id}}));
  });
}

bool MediaConnection::isUnsupportedOp(const QString& code, const QString& message) {
  if (code == QLatin1String("not_implemented") || code == QLatin1String("unsupported")) return true;
  return code == QLatin1String("bad_request") && message.startsWith(QStringLiteral("모르는 op"));
}

void MediaConnection::startConnect(const QString& host, quint16 port, const MediaAuth& auth) {
  if (socket_) teardown({});
  auth_ = auth;
  if (!ping_timer_) {
    ping_timer_ = new QTimer(this);
    connect(ping_timer_, &QTimer::timeout, this, [this] { write(proto::encode(proto::MsgType::Ping, 0, {})); });
    idle_timer_ = new QTimer(this);
    idle_timer_->setSingleShot(true);
    connect(idle_timer_, &QTimer::timeout, this, [this] { teardown(QStringLiteral("응답 없음")); });
  }
  ping_timer_->setInterval(ping_ms_);
  idle_timer_->setInterval(timeout_ms_);

  // TLS 여부는 주소를 읽은 SessionManager 가 TlsTrust 에 적어 두었다(tls:// · https 서버) — 부르는 쪽은 신경 쓰지 않는다.
  const bool tls = net::TlsTrust::instance().mediaTls(host, port);
  if (tls) {
    auto* s = new QSslSocket(this);
    net::TlsTrust::instance().attach(s, net::TlsTrust::hostPort(host, port), [this, s](bool trusted) {
      if (socket_ != s) return;  // 이미 끊고 버린 소켓(teardown 은 this 로 맺은 연결만 끊는다)
      if (!trusted) return teardown(QStringLiteral("서버 인증서 지문이 기억한 것과 다르다"));
      onConnected();
    });
    socket_ = s;
  } else {
    socket_ = new QTcpSocket(this);
    connect(socket_, &QTcpSocket::connected, this, &MediaConnection::onConnected);
  }
  connect(socket_, &QTcpSocket::readyRead, this, &MediaConnection::onReadyRead);
  connect(socket_, &QTcpSocket::errorOccurred, this, [this, host, port](QAbstractSocket::SocketError e) {
    // 연결은 됐는데 서버가 TLS 를 말하지 않고 끊은 경우만 평문 재시도 대상이다(거부 · 시간 초과는 아니다).
    const bool closed = e == QAbstractSocket::RemoteHostClosedError || e == QAbstractSocket::SslHandshakeFailedError;
    if (!closed || !plainFallback(host, port)) teardown(socketReason(e, socket_->errorString()));
  });
  connect(socket_, &QTcpSocket::disconnected, this, [this, host, port] {
    if (!plainFallback(host, port)) teardown(QStringLiteral("서버가 연결을 끊었다"));
  });
  // 연결 · HELLO 응답 대기도 무응답 한도에 든다.
  idle_timer_->start();
  if (tls)
    static_cast<QSslSocket*>(socket_)->connectToHostEncrypted(host, port);
  else
    socket_->connectToHost(host, port);
}

bool MediaConnection::plainFallback(const QString& host, quint16 port) {
  // 개발 판 전용: 서버가 Media 주소를 tls:// 로 알리면서 Media 리스너는 아직 평문인 판(서버 보안 2차 — server.cpp 가
  // MediaDeps 에 TLS 공급자를 넘기지 않는다)이 있다. TLS 를 말하지 않는 서버(인증서를 받기 전에 끊김)면 이 주소를
  // 평문으로 적고 한 번 다시 붙는다 — 대기열(OPEN 등)은 그대로 둔다. 인증서를 받았는데 믿지 못한 경우나 설치판은
  // 평문으로 내려가지 않는다(내려가기 공격 · PRD R17.4).
  auto* s = qobject_cast<QSslSocket*>(socket_);
  if (!nvr::Edition::current().isDev() || !s || s->isEncrypted() || !s->peerCertificate().isNull()) return false;
  net::TlsTrust::instance().setMediaTls(host, port, false);
  ++gen_;
  socket_->disconnect(this);
  socket_->abort();
  socket_->deleteLater();
  socket_ = nullptr;
  decoder_ = {};
  const MediaAuth auth = auth_;
  QMetaObject::invokeMethod(this, [this, host, port, auth] { startConnect(host, port, auth); }, Qt::QueuedConnection);
  return true;
}

void MediaConnection::onConnected() {
  socket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
  json hello{{"client", kClientName}};
  if (!auth_.ticket.isEmpty())
    hello["ticket"] = ss(auth_.ticket);
  else
    hello["token"] = ss(auth_.token);
  write(proto::encodeJson(proto::MsgType::Hello, 0, hello));
}

void MediaConnection::onReadyRead() {
  const uint64_t gen = gen_;
  idle_timer_->start();
  while (socket_ && socket_->bytesAvailable() > 0) {
    const qint64 n = socket_->read(reinterpret_cast<char*>(chunk_.data()), static_cast<qint64>(chunk_.size()));
    if (n <= 0) break;
    decoder_.feed(chunk_.data(), static_cast<size_t>(n));
    while (auto m = decoder_.next()) {
      handle(std::move(*m));
      // 신호를 받은 쪽이 끊거나 다시 연결했으면 이 소켓의 나머지는 버린다.
      if (gen != gen_) return;
    }
    if (decoder_.failed()) return teardown(QStringLiteral("프로토콜 오류"));
  }
}

void MediaConnection::handle(proto::Message m) {
  switch (m.header.type) {
    case proto::MsgType::Frame: return handleFrame(std::move(m));
    case proto::MsgType::HelloOk: {
      if (ready_) return;
      ready_ = true;
      ping_timer_->start();
      for (const auto& p : std::exchange(pending_, {})) write(p.bytes);
      return emit ready(jstr(m.json(), "session"));
    }
    case proto::MsgType::Error: {
      const json j = m.json();
      const uint64_t gen = gen_;
      const QString code = jstr(j, "code"), message = jstr(j, "message");
      emit serverError(code, message, jsid(j, m));
      // HELLO 거절이면 이 연결은 쓸 수 없다.
      if (!ready_ && gen == gen_) teardown(message.isEmpty() ? code : message);
      return;
    }
    case proto::MsgType::StreamInfo: {
      const json j = m.json();
      StreamInfo info;
      info.stream_id = jsid(j, m);
      info.camera = jstr(j, "camera");
      info.codec = nvr::codecFromName(ss(jstr(j, "codec")));
      info.width = static_cast<int>(jint(j, "width", 0));
      info.height = static_cast<int>(jint(j, "height", 0));
      info.profile = jstr(j, "profile");
      if (auto extra = nvr::base64Decode(ss(jstr(j, "extradata"))))
        info.extradata = QByteArray(reinterpret_cast<const char*>(extra->data()), static_cast<qsizetype>(extra->size()));
      const uint64_t gen = gen_;
      emit streamInfo(info);
      if (gen != gen_ || (!j.contains("parent_stream_id") && !j.contains("display_from_us"))) return;
      return emit playbackInfo(info.stream_id, static_cast<uint32_t>(jint(j, "parent_stream_id", 0)),
                               jint(j, "display_from_us", -1));
    }
    case proto::MsgType::Gap: {
      const json j = m.json();
      return emit gap(jsid(j, m), jint(j, "from_us", 0), jint(j, "next_us", -1));
    }
    case proto::MsgType::Eos: return emit eos(jsid(m.json(), m));
    case proto::MsgType::Ping: return write(proto::encode(proto::MsgType::Pong, 0, {}));
    default: return;  // PONG 은 받은 것만으로 생존 확인이 된다. 모르는 메시지는 무시한다.
  }
}

void MediaConnection::handleFrame(proto::Message m) {
  const auto f = proto::decodeFrame(m.payload);
  if (!f) return teardown(QStringLiteral("프로토콜 오류"));
  EncodedFrame out;
  out.stream_id = m.header.stream_id;
  out.ts_us = f->first.ts_us;
  out.frame_flags = f->first.frame_flags;
  out.codec = f->first.codec;
  out.key = (out.frame_flags & proto::kFrameKey) != 0;
  out.catch_up = (out.frame_flags & kFrameCatchUp) != 0;
  size_t prefix = proto::kFrameMetaSize;
  if (m.header.flags & kMsgFlagFrameTimes) {
    if (f->second.size() < 16) return teardown(QStringLiteral("프로토콜 오류"));
    out.timing.server_rx_us = getI64(f->second.data());
    out.timing.server_tx_us = getI64(f->second.data() + 8);
    prefix += 16;
  }
  out.timing.recv_us = monoUs();
  // payload 를 그대로 Annex-B 버퍼로 넘긴다 — 앞 메타만 당기므로(memmove 한 번) 새 할당 · 두 번째 복사가 없다.
  m.payload.erase(m.payload.begin(), m.payload.begin() + static_cast<std::ptrdiff_t>(prefix));
  out.data = std::make_shared<const std::vector<uint8_t>>(std::move(m.payload));
  emit frame(out);
}

void MediaConnection::sendOrQueue(uint32_t stream_id, std::vector<uint8_t> bytes) {
  if (ready_ && socket_)
    write(bytes);
  else
    pending_.push_back({stream_id, std::move(bytes)});
}

void MediaConnection::write(const std::vector<uint8_t>& bytes) {
  if (socket_) socket_->write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
}

void MediaConnection::teardown(const QString& reason) {
  ++gen_;
  if (socket_) {
    socket_->disconnect(this);
    socket_->abort();
    // 소켓 자신의 신호 처리 중일 수 있으므로 바로 지우지 않는다.
    socket_->deleteLater();
    socket_ = nullptr;
  }
  if (ping_timer_) ping_timer_->stop();
  if (idle_timer_) idle_timer_->stop();
  decoder_ = {};
  pending_.clear();
  ready_ = false;
  next_id_ = 1;
  if (!reason.isEmpty()) emit disconnected(reason);
}

}  // namespace nvr::client::media
