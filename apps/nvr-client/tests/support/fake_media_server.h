#pragma once
// 가짜 Media 서버(계약 8 시험용). #include "support/fake_media_server.h"
//   127.0.0.1 의 TLS 서버(support/test_tls.h — 제품은 평문으로 붙지 않는다). HELLO 를 검사하고, 받은 메시지를 모두 기록하고, OPEN_LIVE 에 STREAM_INFO 로 답한 뒤
//   시험이 준 Annex-B AU 목록을 fps 로 FRAME 송신한다. 호출 스레드(보통 시험 main)의 이벤트 루프에서 돈다.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

#include "nvrcore/media_protocol.h"
#include "nvrcore/types.h"

class QTcpSocket;

namespace nvr::client::test {

class TlsTcpServer;

class FakeMediaServer : public QObject {
  Q_OBJECT
 public:
  // 클라이언트가 보낸 메시지 하나
  struct Received {
    nvr::media::MsgType type{};
    uint32_t stream_id = 0;
    uint8_t flags = 0;
    nlohmann::json json;  // payload 가 JSON 이 아니면 null
  };

  // OPEN_LIVE 에 내보낼 스트림. FRAME 의 key 는 nal::isKeyframe(codec, au) 로 정한다.
  struct Stream {
    nvr::Codec codec = nvr::Codec::H264;
    int width = 0, height = 0;
    std::vector<uint8_t> extradata;  // STREAM_INFO 에 base64 로
    QString profile;                 // 비면 STREAM_INFO 에 넣지 않는다
    std::vector<std::vector<uint8_t>> aus;
    double fps = 25;
    bool frame_times = true;  // 헤더 flags bit0 + rx_us · tx_us(tx 는 송신 직전)
    int catch_up = 0;         // 처음 n 프레임에 catch_up 플래그
    bool loop = true;         // aus 를 다 보내면 처음부터 다시(false 면 한 번만)
  };

  explicit FakeMediaServer(QObject* parent = nullptr);
  ~FakeMediaServer() override;

  // port 0 이면 포트 슬롯 블록 포트(listenLocal).
  bool listen(quint16 port = 0);
  // listen 전에 부르면 평문으로 듣는다(url() 은 tcp) — TLS 를 말하지 않는 서버.
  void setPlain();
  quint16 port() const;
  // media-endpoint 응답에 쓰는 "tls://127.0.0.1:<port>"
  QString url() const;

  // 둘 다 비어 있으면 어떤 HELLO 든 받는다. 아니면 목록에 있는 token · ticket 만, 틀리면 ERROR unauthorized 후 끊는다.
  void setAllowedTokens(const QStringList& tokens) { tokens_ = tokens; }
  void setAllowedTickets(const QStringList& tickets) { tickets_ = tickets; }
  // camera 가 비면 목록에 없는 모든 카메라에 쓴다. 맞는 스트림이 없으면 OPEN_LIVE 에 ERROR not_found.
  void setStream(const Stream& stream, const QString& camera = {});
  // 세션 잠금(PRD R8.6 · R13.6) — "screen" · "operation", 빈 값이면 해제. 서버(media_server.cpp)처럼: 열린 연결에
  // ERROR{session_locked, fatal:false} 를 보내고 화면 잠금이면 FRAME 을 멈춘다. 잠긴 동안 HELLO 는 ERROR 뒤 닫고,
  // OPEN 은 그 스트림만 거절한다(OPEN_LIVE 는 화면 잠금만).
  void setSessionLock(const QString& mode);
  // 켜면 PING 에 PONG 하지 않는다(무응답 시험).
  void setIgnorePing(bool ignore) { ignore_ping_ = ignore; }

  // HELLO 를 통과한 모든 연결에 보낸다.
  void sendJson(nvr::media::MsgType type, uint32_t stream_id, const nlohmann::json& payload);
  // 모든 연결에 바이트 그대로 보낸다(인증 여부와 상관없이).
  void sendRaw(std::span<const uint8_t> bytes);
  void dropConnections();
  // 더 받지 않고 모든 연결을 끊는다.
  void close();

  int connectionCount() const { return static_cast<int>(conns_.size()); }
  const std::vector<Received>& received() const { return received_; }
  std::vector<Received> receivedOf(nvr::media::MsgType type) const;
  void clearReceived() { received_.clear(); }
  int framesSent() const { return frames_sent_; }

  // FRAME 메시지 하나. times = (rx_us, tx_us) 면 헤더 flags bit0 와 메타 뒤 확장을 싣는다.
  static std::vector<uint8_t> frameMessage(uint32_t stream_id, const nvr::media::FrameMeta& meta,
                                           std::span<const uint8_t> annexb,
                                           std::optional<std::pair<int64_t, int64_t>> times = std::nullopt);

 private:
  struct Conn;
  void onNewConnection();
  void onReadyRead(QTcpSocket* sock);
  void handle(Conn& c, const nvr::media::Message& m);
  void openLive(Conn& c, uint32_t sid, const QString& camera);
  void sendFrame(QTcpSocket* sock, uint32_t sid, const Stream& s, size_t index, int64_t base_ts);

  TlsTcpServer* server_ = nullptr;
  std::map<QTcpSocket*, std::unique_ptr<Conn>> conns_;
  std::map<QString, std::shared_ptr<const Stream>> streams_;
  QStringList tokens_, tickets_;
  bool ignore_ping_ = false;
  QString lock_;
  std::vector<Received> received_;
  int frames_sent_ = 0;
  int sessions_ = 0;
};

}  // namespace nvr::client::test
