#pragma once
// 미디어 티켓(PRD R19.5 · R19.9):
//   base64url(JSON{u, sid, cam, ops, from, to, exp, rv}) + "." + base64url(HMAC-SHA256(ticket_key, 앞부분))
// rv 는 발급 때의 perm_epoch(R8.8) — 받는 쪽은 지금 perm_epoch 와 다르면 티켓을 믿지 않고 지금 권한으로 다시 판정한다(결정 Q · PRD R19.5).
// ops 는 카메라 권한 비트(R8.2, LIVE=1 · PLAYBACK=2), from · to · exp 는 UTC 마이크로초이다.
// sid 는 티켓을 받은 세션 id 다 — 세션 저장소가 있는 노드는 HELLO 에서 그 세션의 잠금 · 종료를 본다(R13.1). sid 가 없는 옛
// 형식은 받지 않는다. 녹화 · 중계 노드는 서명과 만료만 확인하고 관리 서버에 묻지 않는다. HMAC 은 kcrypto C API 로만 계산한다.
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common/interfaces.h"
#include "db/database.h"

namespace nvr::server::media {

inline constexpr int64_t kTicketLifetimeUs = 60'000'000;  // 유효 60초(세션을 열 때만 검사)

struct MediaTicket {
  std::string user;
  std::string camera;
  uint32_t ops = 0;
  int64_t from_us = 0, to_us = 0;
  int64_t exp_us = 0;
  std::string session;  // sid
  int64_t rv = -1;      // 발급 때 perm_epoch. 없으면(-1, 옛 형식) 늘 지금 권한으로 다시 판정한다
};

std::string issueTicket(const MediaTicket& t, std::span<const uint8_t> key);
// 서명이 틀리거나 형식이 틀리면 error="bad_signature"|"malformed", sid 가 없으면 "no_session", 만료면 "expired" 를 두고 nullopt.
std::optional<MediaTicket> verifyTicket(std::string_view ticket, std::span<const uint8_t> key, int64_t now_us,
                                        std::string* error = nullptr);

// ticket_key 를 얻는 곳. 1단계는 노드 하나라 자기 키이고, 확장 때 관리가 배포한 키로 바꾼다.
struct ITicketKeys {
  virtual ~ITicketKeys() = default;
  virtual std::vector<uint8_t> current() = 0;
};

class StaticTicketKeys : public ITicketKeys {
 public:
  explicit StaticTicketKeys(std::vector<uint8_t> key) : key_(std::move(key)) {}
  std::vector<uint8_t> current() override { return key_; }

 private:
  std::vector<uint8_t> key_;
};

// nvr.db 의 노드 로컬 값(cluster_state "media.ticket_key")에 KEK 로 감싸 둔다. 없으면 kc_random 32B 로 만든다.
class DbTicketKeys : public ITicketKeys {
 public:
  DbTicketKeys(db::Database& db, ISecretBox& secrets) : db_(db), secrets_(secrets) {}
  std::vector<uint8_t> current() override;

 private:
  db::Database& db_;
  ISecretBox& secrets_;
  std::mutex mu_;  // REST 스레드와 Media 스레드가 함께 부른다
  std::vector<uint8_t> cached_;
};

}  // namespace nvr::server::media
