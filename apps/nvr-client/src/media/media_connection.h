#pragma once
// Media 프로토콜 클라이언트(계약 8, PRD R13) — TCP 7081 연결 하나. 프레이밍은 nvrcore/media_protocol.h.
//   TLS: 주소가 TLS 로 적혀 있으면(net::TlsTrust::mediaTls — tls:// 또는 https 서버) TLS 로 붙고 서버 인증서는
//   TlsTrust 규칙(CA 파일 · 지문 고정)으로 믿는다. 핸드셰이크가 끝난 뒤 HELLO 를 보낸다.
//   연결 → HELLO(ticket 우선, 아니면 token) → HELLO_OK 면 ready. 그 전에 부른 openLive/openPlayback 은 대기열에 두었다 보낸다.
//   수신: STREAM_INFO · FRAME(frame times 확장) · GAP · EOS · ERROR · PING(→ PONG).
//   생존: PING 을 주기마다 보내고, 한도 동안 아무것도 못 받으면 끊는다. 재접속은 하지 않는다(위에서 정한다).
//   공용 함수는 어느 스레드에서 불러도 된다(자기 스레드로 넘겨 실행). 소켓 · 타이머는 자기 스레드에서 만든다.
#include <atomic>
#include <cstdint>
#include <vector>

#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

#include "common/media_types.h"
#include "nvrcore/media_protocol.h"

class QTcpSocket;
class QTimer;

namespace nvr::client::media {

// ticket 이 있으면 ticket 을, 없으면 token 을 HELLO 에 싣는다.
struct MediaAuth {
  QString ticket, token;
};

class MediaConnection : public QObject {
  Q_OBJECT
 public:
  explicit MediaConnection(QObject* parent = nullptr);
  ~MediaConnection() override;

  // 이미 연결돼 있으면 조용히 끊고 새로 연결한다.
  void connectTo(const QString& host, quint16 port, const MediaAuth& auth);
  // 스스로 끊을 때는 disconnected 를 내지 않는다(재접속 판단을 부르지 않게).
  void disconnectFromServer();
  bool isReady() const { return ready_; }

  // stream_id 는 연결마다 1부터. tile_px 가 비면 tile_px 키를 넣지 않는다.
  // prefetch 면 서버가 채널 · GOP 캐시만 준비하고 play(stream_id) 까지 프레임을 보내지 않는다.
  uint32_t openLive(const QString& camera, const QString& stream = QStringLiteral("auto"), QSize tile_px = {},
                    bool prefetch = false);
  uint32_t openPlayback(const QStringList& cameras, int64_t start_us, double speed);
  // value 가 null 이면 value 키를 넣지 않는다(play · pause).
  void control(uint32_t stream_id, const QString& op, const nlohmann::json& value = nullptr);
  // 재생 CONTROL — 서버 op 이름 그대로(play · pause · seek(value=ts_us) · speed(value=배속) · step(value=+1|−1)).
  void play(uint32_t stream_id) { control(stream_id, QStringLiteral("play")); }
  void pause(uint32_t stream_id) { control(stream_id, QStringLiteral("pause")); }
  void seek(uint32_t stream_id, int64_t ts_us) { control(stream_id, QStringLiteral("seek"), ts_us); }
  void setSpeed(uint32_t stream_id, double speed) { control(stream_id, QStringLiteral("speed"), speed); }
  void step(uint32_t stream_id, int dir) { control(stream_id, QStringLiteral("step"), dir < 0 ? -1 : 1); }
  void close(uint32_t stream_id);

  // 서버가 모르는 CONTROL op 에 답한 ERROR 인가(서버에 아직 없는 명령 — 화면은 '서버 준비 중' 으로 보인다).
  // 서버는 bad_request + "모르는 op …" 로 답한다. not_implemented · unsupported 도 같은 뜻으로 받는다.
  static bool isUnsupportedOp(const QString& code, const QString& message);

  // PING 간격 · 무응답 한도(기본 5초 · 15초). 시험이 줄여 쓴다. 다음 connectTo 부터 적용된다.
  void setKeepAliveMs(int ping_ms, int timeout_ms);

 signals:
  void ready(QString session);
  void streamInfo(nvr::client::StreamInfo info);
  // 재생 STREAM_INFO 의 추가 필드 — streamInfo 바로 뒤에 같은 메시지로 낸다. 동기 재생은 카메라마다 하위 stream_id 로
  // 알리므로 parent 로 어느 OPEN_PLAYBACK 것인지 안다(없으면 0). display_from_us 는 seek 뒤 이 시각 전 프레임을
  // 표시하지 않는다는 뜻(없으면 -1).
  void playbackInfo(uint32_t stream_id, uint32_t parent_stream_id, qint64 display_from_us);
  void frame(nvr::client::EncodedFrame frame);
  void gap(uint32_t stream_id, qint64 from_us, qint64 next_us /* -1 = null */);
  void eos(uint32_t stream_id);
  void serverError(QString code, QString message, uint32_t stream_id);
  // 서버 인증서를 믿지 못했거나 TLS 핸드셰이크가 깨졌다 — 다시 붙어도 풀리지 않는다. 바로 뒤에 disconnected(reason)도 낸다.
  void trustFailed(QString reason);
  // HELLO_OK 를 받기 전에 끊겼다(거부 · 인증서 전에 끊김 · 무응답) — 서버 ERROR 로 거절된 것은 serverError 다. 바로 뒤에
  // disconnected(reason)도 낸다. 로그인한 세션과는 상관없는 실패라 장애 조치 · 재로그인의 까닭이 되지 않는다.
  void connectFailed(QString reason);
  void disconnected(QString reason);

 private:
  struct Pending {
    uint32_t stream_id;
    std::vector<uint8_t> bytes;
  };

  template <class F>
  void inOwnThread(F&& f);
  void startConnect(const QString& host, quint16 port, const MediaAuth& auth);
  void onConnected();
  void failTrust(const QString& reason);
  void onReadyRead();
  void handle(nvr::media::Message m);
  void handleFrame(nvr::media::Message m);
  void sendOrQueue(uint32_t stream_id, std::vector<uint8_t> bytes);
  void write(const std::vector<uint8_t>& bytes);
  // 연결 상태를 모두 지운다. reason 이 비어 있지 않으면 그 뒤 disconnected(reason).
  void teardown(const QString& reason);

  QTcpSocket* socket_ = nullptr;
  QTimer* ping_timer_ = nullptr;
  QTimer* idle_timer_ = nullptr;
  int ping_ms_ = 5000, timeout_ms_ = 15000;
  MediaAuth auth_;
  QString host_;  // 지금 붙는 주소(신뢰 실패 코드를 찾는 데)
  quint16 port_ = 0;
  nvr::media::Decoder decoder_;
  std::vector<uint8_t> chunk_;  // 소켓에서 읽어 Decoder 에 넣는 재사용 버퍼
  std::vector<Pending> pending_;
  std::atomic<bool> ready_{false};
  std::atomic<uint32_t> next_id_{1};
  uint64_t gen_ = 0;  // teardown 마다 증가 — 신호 처리 중 끊기 · 재연결이 일어났는지 본다
};

}  // namespace nvr::client::media
