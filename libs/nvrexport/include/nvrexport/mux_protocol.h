#pragma once
// NVMX/1 — 서버가 복호화한 평문 액세스 유닛을 nvr-export --mux-stdio 하위 프로세스의 표준 입력으로 넘기는 형식(PRD R22.5).
// 리틀 엔디언. 머리 "NVMX" · u16 version=1 · u16 0, 이어서 메시지 반복: u8 type · u32 len · payload[len].
//   1 BEGIN_FILE : UTF-8 JSON {n, name, codec, creation_time_us, camera, subtitles, watermark, watermark_text, tz_offset_min}
//   2 FRAME      : i64 ts_us · u8 track · u8 flags(bit0 key, bit1 discontinuity) · Annex-B 바이트
//   3 END_FILE   : 빈 payload
//   0 END        : 빈 payload(정상 종료 — 그 뒤에 바이트가 있으면 오류)
// 순서: (BEGIN_FILE FRAME* END_FILE)* END. 메시지 하나(payload) ≤ 16 MiB. 넘거나 순서 · 형식이 틀리면 ProtocolError.
#include <cstdint>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "nvrcore/types.h"

namespace nvr::exports {

// 내보낼 프레임 하나(서버가 복호화한 평문). 프레임 읽기(frame_source, E3-6)와 NVMX/1 이 함께 쓴다.
struct ExportFrame {
  int64_t ts_us = 0;
  uint8_t track = 0;  // 0 video · 1 audio
  bool key = false;
  bool discontinuity = false;
  nvr::Codec codec = nvr::Codec::Unknown;
  std::vector<uint8_t> annexb;  // 영상은 Annex-B 액세스 유닛(키프레임은 앞에 파라미터셋)
};

}  // namespace nvr::exports

namespace nvr::exports::nvmx {

inline constexpr uint16_t kVersion = 1;
inline constexpr uint32_t kMaxMessage = 16u << 20;
inline constexpr uint8_t kFlagKey = 1, kFlagDiscontinuity = 2;

enum class MsgType : uint8_t { End = 0, BeginFile = 1, Frame = 2, EndFile = 3 };

struct ProtocolError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct BeginFile {
  int n = 0;
  std::string name;  // out-dir 안의 파일 이름 — safeFileName 이어야 한다
  nvr::Codec codec = nvr::Codec::H264;  // H264 · H265
  int64_t creation_time_us = 0;
  std::string camera;
  bool subtitles = true;           // 자막 트랙에 실제 시각
  std::string watermark = "none";  // "subtitle"(자막 · 메타데이터에 watermark_text) · "none"
  std::string watermark_text;      // 반출자 · 반출 시각
  int tz_offset_min = 0;           // 자막 시각의 서버 표준시 − UTC(분)
};

// 경로 구분자(/ \) · 드라이브(:) · ".." · 제어 문자가 없고 비어 있지 않은 이름. 그 밖의 이름은 출력 폴더 밖을 가리킬 수 있다.
bool safeFileName(std::string_view name);

// 바이트를 sink 로 내보낸다(sink 가 실패하면 던진다 — 예외는 그대로 올라간다). 순서 · 크기가 틀리면 ProtocolError.
class Writer {
 public:
  using Sink = std::function<void(std::span<const uint8_t>)>;
  explicit Writer(Sink sink);  // 머리를 바로 쓴다
  void beginFile(const BeginFile& b);
  void frame(const ExportFrame& f);  // f.codec 은 쓰지 않는다(BEGIN_FILE 의 codec)
  void endFile();
  void end();

 private:
  void message(MsgType type, std::span<const uint8_t> payload);
  Sink sink_;
  bool in_file_ = false, ended_ = false;
};

struct Message {
  MsgType type = MsgType::End;
  BeginFile begin;    // BeginFile
  ExportFrame frame;  // Frame(codec 은 그 파일의 BEGIN_FILE codec)
};

class Reader {
 public:
  // source(buf, n) 는 최대 n 바이트를 읽고 읽은 수를 돌려준다. 0 = 입력 끝.
  using Source = std::function<size_t(uint8_t* buf, size_t n)>;
  explicit Reader(Source source);
  // 다음 메시지. 머리는 처음 부를 때 읽는다. END 를 돌려준 뒤 입력 끝까지 확인하고, 다시 부르면 ProtocolError.
  Message next();

 private:
  void readExact(uint8_t* buf, size_t n, const char* what);
  Source source_;
  bool header_read_ = false, in_file_ = false, ended_ = false;
  nvr::Codec codec_ = nvr::Codec::Unknown;
};

}  // namespace nvr::exports::nvmx
