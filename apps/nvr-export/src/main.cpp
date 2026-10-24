// nvr-export — .nvb 블록 파일을 복호화해 MP4 로 리먹스(재인코딩 없음)하고 무결성 보고 JSON 을 쓴다(계약 11).
//
//   nvr-export [--data-dir <dir>] [--recindex <db>] [--kek <kek.bin>] [--passphrase <p>]
//              [--from <us>] [--to <us>] -o <out.mp4> [--report <json>] <in.nvb>...
//
// --data-dir 이면 <dir>/recindex.db 와 <dir>/keys/kek.bin 을 쓴다(--recindex · --kek 가 앞선다).
// 패스프레이즈는 --passphrase 가 없으면 환경 변수 NVR_KEK_PASSPHRASE 에서 얻는다(PRD R1.5).
// 범위는 UTC 마이크로초 [from, to) 이고, 내보내기는 범위 안 첫 키프레임부터 시작한다.
// 보고 JSON 기본 경로는 <out>.report.json 이다.
// 종료 코드: 0 = 내보냄 · 무결성 이상 없음, 3 = 내보냈지만 무결성 문제(header_mac · 레코드 인증 실패 · 잘림),
//           1 = 실패(인자 · 키 · 패스프레이즈 · 입출력 · 내보낼 프레임 없음).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <kcrypto/kcrypto.h>
#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"
#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

// FFmpeg 헤더는 /W4 에서 경고를 내므로 그 범위만 끈다.
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace fs = std::filesystem;
using nvr::store::BlockReader;
using nvr::store::ReadStatus;

namespace {

constexpr int kExitOk = 0, kExitFail = 1, kExitIntegrity = 3;
constexpr AVRational kTimeBase{1, 90000};

std::string toUtf8(const fs::path& p) {
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}
fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

struct Options {
  fs::path recindex, kek, output, report;
  std::optional<std::string> passphrase;
  int64_t from_us = std::numeric_limits<int64_t>::min();
  int64_t to_us = std::numeric_limits<int64_t>::max();
  std::vector<fs::path> inputs;
};

const char* const kUsage =
    "사용법: nvr-export [--data-dir <dir>] [--recindex <db>] [--kek <kek.bin>] [--passphrase <p>]\n"
    "                  [--from <us>] [--to <us>] -o <out.mp4> [--report <json>] <in.nvb>...\n";

int64_t parseUs(const std::string& name, const std::string& v) {
  size_t used = 0;
  int64_t us = 0;
  try {
    us = std::stoll(v, &used);
  } catch (const std::exception&) {
    used = 0;
  }
  if (used == 0 || used != v.size()) throw std::invalid_argument(name + " 는 UTC 마이크로초 정수여야 한다: " + v);
  return us;
}

Options parseArgs(const std::vector<std::string>& args) {
  Options o;
  fs::path data_dir;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto value = [&]() -> const std::string& {
      if (i + 1 >= args.size()) throw std::invalid_argument(a + " 에 값이 없다");
      return args[++i];
    };
    if (a == "--data-dir") data_dir = fromUtf8(value());
    else if (a == "--recindex") o.recindex = fromUtf8(value());
    else if (a == "--kek") o.kek = fromUtf8(value());
    else if (a == "--passphrase") o.passphrase = value();
    else if (a == "--from") o.from_us = parseUs(a, value());
    else if (a == "--to") o.to_us = parseUs(a, value());
    else if (a == "-o" || a == "--output") o.output = fromUtf8(value());
    else if (a == "--report") o.report = fromUtf8(value());
    else if (a.size() > 1 && a[0] == '-') throw std::invalid_argument("모르는 옵션: " + a);
    else o.inputs.push_back(fromUtf8(a));
  }
  if (o.output.empty()) throw std::invalid_argument("출력 파일(-o)이 없다");
  if (o.inputs.empty()) throw std::invalid_argument("입력 .nvb 파일이 없다");
  if (o.from_us >= o.to_us) throw std::invalid_argument("--from 은 --to 보다 앞이어야 한다");
  if (!data_dir.empty()) {
    if (o.recindex.empty()) o.recindex = data_dir / "recindex.db";
    if (o.kek.empty()) o.kek = data_dir / "keys" / "kek.bin";
  }
  if (o.report.empty()) o.report = fs::path(o.output).concat(".report.json");
  return o;
}

std::optional<std::string> envPassphrase() {
#ifdef _WIN32
  // getenv 는 ANSI 코드 페이지로 주므로 넓은 문자로 읽어 UTF-8 로 바꾼다.
  const wchar_t* w = _wgetenv(L"NVR_KEK_PASSPHRASE");
  if (w == nullptr) return std::nullopt;
  return toUtf8(fs::path(w));
#else
  const char* e = std::getenv("NVR_KEK_PASSPHRASE");
  if (e == nullptr) return std::nullopt;
  return std::string(e);
#endif
}

// 암호 파일을 만났을 때에만 recindex.db · kek.bin 을 연다(평문 파일만이면 필요 없다).
// openOrCreate 는 kek.bin 이 없으면 새 KEK 를 만들므로, 내보내기에서는 파일이 있는지 먼저 본다.
class Keys {
 public:
  explicit Keys(const Options& o) : o_(o) {}

  std::shared_ptr<kcrypto::AeadContext> dek(uint64_t key_id) {
    if (!ring_) open();
    auto dk = ring_->byId(static_cast<int64_t>(key_id));
    if (!dk) throw std::runtime_error("key_id " + std::to_string(key_id) + " 의 DEK 를 recindex.db 에서 찾거나 풀 수 없다");
    return dk->aead;
  }

 private:
  void open() {
    if (o_.recindex.empty() || o_.kek.empty())
      throw std::runtime_error("암호화된 .nvb 이다 — --data-dir(또는 --recindex · --kek)가 필요하다");
    if (!fs::is_regular_file(o_.recindex)) throw std::runtime_error("recindex.db 가 없다: " + toUtf8(o_.recindex));
    if (!fs::is_regular_file(o_.kek)) throw std::runtime_error("kek.bin 이 없다: " + toUtf8(o_.kek));
    std::optional<std::string> pass = o_.passphrase ? o_.passphrase : envPassphrase();
    if (!pass) throw std::runtime_error("패스프레이즈가 없다 — --passphrase 또는 NVR_KEK_PASSPHRASE");
    store_ = nvr::store::KeyStore::openOrCreate(o_.kek, *pass);
    index_ = nvr::store::RecIndex::open(o_.recindex);
    ring_ = std::make_unique<nvr::store::KeyRing>(*index_, *store_);
  }

  const Options& o_;
  std::unique_ptr<nvr::store::KeyStore> store_;
  std::unique_ptr<nvr::store::RecIndex> index_;
  std::unique_ptr<nvr::store::KeyRing> ring_;
};

struct FileReport {
  fs::path path;
  nvr::store::FileHeaderInfo header;
  bool header_mac_ok = false;
  uint32_t records = 0, auth_failed = 0;
  bool truncated = false;
  uint64_t truncated_at = 0;
};

struct VideoFrame {
  int64_t ts_us = 0;
  bool key = false;
  nvr::Codec codec = nvr::Codec::Unknown;
  std::vector<uint8_t> data;
};

// 레코드를 차례로 읽어 범위 안의 영상 FRAME 을 frames 에 더한다. 인증 실패 레코드는 세고 건너뛴다.
FileReport readFile(const fs::path& path, Keys& keys, const Options& o, std::vector<VideoFrame>& frames) {
  FileReport fr;
  fr.path = path;
  const auto peek = BlockReader::peekHeader(path);
  if (!peek) throw std::runtime_error(".nvb 파일 헤더를 읽을 수 없다: " + toUtf8(path));
  std::shared_ptr<kcrypto::AeadContext> aead;
  if (peek->cipher_suite != 0) aead = keys.dek(peek->key_id);

  BlockReader reader(path, aead.get());
  fr.header = reader.header();
  fr.header_mac_ok = reader.headerMacOk();
  nvr::store::Record rec;
  uint64_t pos = nvr::store::kFileHeaderSize;  // 다음 레코드 위치(마지막으로 읽은 레코드의 끝)
  for (;;) {
    const ReadStatus st = reader.nextRecord(rec);
    if (st == ReadStatus::Eof) break;
    // 헤더 CRC 가 틀리면 길이를 믿을 수 없어 그 뒤를 읽지 못한다 — 잘린 것과 같이 보고한다.
    if (st == ReadStatus::Truncated || st == ReadStatus::BadHeader) {
      fr.truncated = true;
      fr.truncated_at = pos;
      break;
    }
    pos = rec.offset + rec.length;
    ++fr.records;
    if (st == ReadStatus::AuthFailed) {
      ++fr.auth_failed;
      continue;
    }
    if (rec.type != nvr::store::RecordType::Frame || rec.track != nvr::Track::Video) continue;
    if (rec.codec != nvr::Codec::H264 && rec.codec != nvr::Codec::H265) continue;
    if (rec.ts_us < o.from_us || rec.ts_us >= o.to_us) continue;
    frames.push_back({rec.ts_us, (rec.flags & nvr::store::kFlagKey) != 0, rec.codec, std::move(rec.payload)});
  }
  return fr;
}

std::string avError(int rc) {
  char buf[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(rc, buf, sizeof buf);
  return buf;
}

void check(int rc, const char* what) {
  if (rc < 0) throw std::runtime_error(std::string("FFmpeg ") + what + " 실패: " + avError(rc));
}

// mp4 muxer 는 Annex-B extradata 를 보고 avcC/hvcC 를 만들고 패킷을 길이 접두 형식으로 바꾼다 — 재인코딩은 없다.
void writeMp4(const fs::path& out, nvr::Codec codec, std::pair<int, int> size, const std::vector<uint8_t>& extradata,
              const std::vector<VideoFrame>& frames) {
  const std::string out_utf8 = toUtf8(out);  // FFmpeg 는 Windows 에서도 경로를 UTF-8 로 받는다.
  AVFormatContext* raw = nullptr;
  check(avformat_alloc_output_context2(&raw, nullptr, "mp4", out_utf8.c_str()), "mp4 출력 준비");
  auto close = [](AVFormatContext* oc) {
    if (oc->pb != nullptr) avio_closep(&oc->pb);
    avformat_free_context(oc);
  };
  std::unique_ptr<AVFormatContext, decltype(close)> oc(raw, close);

  AVStream* st = avformat_new_stream(oc.get(), nullptr);
  if (st == nullptr) throw std::runtime_error("FFmpeg 스트림을 만들 수 없다");
  st->time_base = kTimeBase;
  AVCodecParameters* par = st->codecpar;
  par->codec_type = AVMEDIA_TYPE_VIDEO;
  par->codec_id = codec == nvr::Codec::H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
  par->width = size.first;
  par->height = size.second;
  par->extradata = static_cast<uint8_t*>(av_mallocz(extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
  if (par->extradata == nullptr) throw std::bad_alloc();
  std::memcpy(par->extradata, extradata.data(), extradata.size());
  par->extradata_size = static_cast<int>(extradata.size());

  check(avio_open(&oc->pb, out_utf8.c_str(), AVIO_FLAG_WRITE), "출력 파일 열기");
  check(avformat_write_header(oc.get(), nullptr), "mp4 헤더 쓰기");

  // B 프레임이 없다고 보므로 pts = dts 이다. mp4 는 dts 가 늘어나야 하므로 같은 시각이면 1 tick 민다.
  std::vector<int64_t> pts(frames.size());
  const int64_t t0 = frames.front().ts_us;
  for (size_t i = 0; i < frames.size(); ++i) {
    pts[i] = av_rescale(frames[i].ts_us - t0, kTimeBase.den, 1'000'000);
    if (i > 0 && pts[i] <= pts[i - 1]) pts[i] = pts[i - 1] + 1;
  }
  auto pkt_free = [](AVPacket* p) { av_packet_free(&p); };
  std::unique_ptr<AVPacket, decltype(pkt_free)> pkt(av_packet_alloc(), pkt_free);
  if (!pkt) throw std::bad_alloc();
  int64_t last_duration = kTimeBase.den / 30;
  for (size_t i = 0; i < frames.size(); ++i) {
    const auto& f = frames[i];
    check(av_new_packet(pkt.get(), static_cast<int>(f.data.size())), "패킷 할당");
    std::memcpy(pkt->data, f.data.data(), f.data.size());
    pkt->stream_index = st->index;
    pkt->pts = pkt->dts = pts[i];
    if (i + 1 < frames.size()) last_duration = pts[i + 1] - pts[i];
    pkt->duration = last_duration;
    if (f.key) pkt->flags |= AV_PKT_FLAG_KEY;
    av_packet_rescale_ts(pkt.get(), kTimeBase, st->time_base);
    const int rc = av_write_frame(oc.get(), pkt.get());
    av_packet_unref(pkt.get());
    check(rc, "패킷 쓰기");
  }
  check(av_write_trailer(oc.get()), "mp4 끝맺기");
  check(avio_closep(&oc->pb), "출력 파일 닫기");
}

std::string fileSha256(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (!in.good() && !in.eof()) throw std::runtime_error("결과 파일을 읽을 수 없다: " + toUtf8(p));
  uint8_t digest[32];
  if (kc_sha256(bytes.data(), bytes.size(), digest) != KC_OK)
    throw std::runtime_error(std::string("kc_sha256 실패: ") + kc_last_error());
  return nvr::hexEncode(digest);
}

void writeReport(const fs::path& path, const nlohmann::json& j) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << j.dump(2) << '\n';
  if (!out) std::fprintf(stderr, "nvr-export: 보고 파일을 쓸 수 없다: %s\n", toUtf8(path).c_str());
}

int run(const std::vector<std::string>& args) {
  Options o;
  try {
    o = parseArgs(args);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nvr-export: %s\n%s", e.what(), kUsage);
    return kExitFail;
  }

  nlohmann::json report{{"ok", false}, {"output", toUtf8(o.output)}};
  bool output_started = false;
  try {
    if (kc_init() != KC_OK) throw std::runtime_error(std::string("kc_init 실패: ") + kc_last_error());
    av_log_set_level(AV_LOG_ERROR);

    Keys keys(o);
    std::vector<VideoFrame> frames;
    std::vector<FileReport> files;
    for (const auto& in : o.inputs) files.push_back(readFile(in, keys, o, frames));

    // 여러 파일 · 세그먼트를 시각 순으로 잇는다(같은 시각이면 읽은 순서).
    std::stable_sort(frames.begin(), frames.end(),
                     [](const VideoFrame& a, const VideoFrame& b) { return a.ts_us < b.ts_us; });
    auto first_key = std::find_if(frames.begin(), frames.end(), [](const VideoFrame& f) { return f.key; });
    if (first_key == frames.end()) throw std::runtime_error("범위 안에 키프레임이 없어 내보낼 것이 없다");
    frames.erase(frames.begin(), first_key);
    const nvr::Codec codec = frames.front().codec;
    // 가운데서 코덱이 바뀌면 한 트랙에 담을 수 없으므로 첫 키프레임의 코덱만 남긴다.
    std::erase_if(frames, [codec](const VideoFrame& f) { return f.codec != codec; });

    nvr::nal::ParamSets ps;
    nvr::nal::collectParamSets(codec, frames.front().data, ps);
    if (!ps.complete(codec)) throw std::runtime_error("첫 키프레임에 파라미터셋(SPS/PPS/VPS)이 없다");
    const auto size = nvr::nal::spsResolution(codec, ps.sps);
    if (!size) throw std::runtime_error("SPS 에서 해상도를 읽을 수 없다");

    output_started = true;
    writeMp4(o.output, codec, *size, nvr::nal::toAnnexB(ps, codec), frames);

    bool header_mac_ok = true, truncated = false;
    uint32_t auth_failed = 0;
    nlohmann::json jfiles = nlohmann::json::array();
    for (const auto& f : files) {
      header_mac_ok = header_mac_ok && f.header_mac_ok;
      truncated = truncated || f.truncated;
      auth_failed += f.auth_failed;
      nlohmann::json jf{{"path", toUtf8(f.path)},
                        {"camera_id", f.header.camera.str()},
                        {"file_id", f.header.file_id},
                        {"key_id", f.header.key_id},
                        {"cipher_suite", f.header.cipher_suite},
                        {"header_mac_ok", f.header_mac_ok},
                        {"records", f.records},
                        {"auth_failed", f.auth_failed},
                        {"truncated", f.truncated}};
      if (f.truncated) jf["truncated_at"] = f.truncated_at;
      jfiles.push_back(std::move(jf));
    }
    const bool ok = header_mac_ok && auth_failed == 0 && !truncated;
    const auto keyframes = std::count_if(frames.begin(), frames.end(), [](const VideoFrame& f) { return f.key; });
    report["ok"] = ok;
    report["output_sha256"] = fileSha256(o.output);
    report["codec"] = nvr::codecName(codec);
    report["width"] = size->first;
    report["height"] = size->second;
    report["frames"] = frames.size();
    report["keyframes"] = keyframes;
    report["start_us"] = frames.front().ts_us;
    report["end_us"] = frames.back().ts_us;
    report["header_mac_ok"] = header_mac_ok;
    report["auth_failed"] = auth_failed;
    report["truncated"] = truncated;
    report["files"] = std::move(jfiles);
    writeReport(o.report, report);
    if (!ok)
      std::fprintf(stderr, "nvr-export: 무결성 문제 — header_mac_ok=%s auth_failed=%u truncated=%s\n",
                   header_mac_ok ? "true" : "false", auth_failed, truncated ? "true" : "false");
    return ok ? kExitOk : kExitIntegrity;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nvr-export: %s\n", e.what());
    // 반쯤 쓴 mp4 를 남기지 않는다.
    std::error_code ec;
    if (output_started) fs::remove(o.output, ec);
    report["error"] = e.what();
    writeReport(o.report, report);
    return kExitFail;
  }
}

}  // namespace

#ifdef _WIN32
// 한글 경로 · 패스프레이즈를 잃지 않게 넓은 문자 인자를 UTF-8 로 바꾼다.
int wmain(int argc, wchar_t** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) args.push_back(toUtf8(fs::path(argv[i])));
  return run(args);
}
#else
int main(int argc, char** argv) { return run({argv + 1, argv + argc}); }
#endif
