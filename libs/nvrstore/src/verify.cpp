#include "nvrstore/verify.h"

#include <memory>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "block_internal.h"

namespace nvr::store {

const char* verdictName(Verdict v) {
  switch (v) {
    case Verdict::Ok: return "ok";
    case Verdict::OkOpen: return "ok_open";
    case Verdict::Recovered: return "recovered";
    case Verdict::Incomplete: return "incomplete";
    case Verdict::Tampered: return "tampered";
    case Verdict::KeyMissing: return "key_missing";
  }
  return "tampered";
}

VerifyReport verifyFile(const std::filesystem::path& path, const KeyResolver& resolver, const FileAnchor* anchor) {
  VerifyReport rep;
  auto issue = [&rep](std::string s) { rep.issues.push_back(std::move(s)); };
  std::shared_ptr<const DataKey> key;
  std::unique_ptr<BlockReader> r;
  try {
    r = BlockReader::open(path, [&](uint64_t id) { return key = resolver ? resolver(id) : nullptr; });
  } catch (const KeyMissing& e) {
    rep.verdict = Verdict::KeyMissing;
    issue(e.what());
    return rep;
  } catch (const std::exception& e) {
    // 헤더 태그 · 형식 실패, 열 수 없음
    issue(e.what());
    return rep;
  }
  rep.header_ok = true;
  bool tampered = false;
  const FileHeaderInfo& h = r->header();
  // 헤더 필드가 keys.db 의 dek 행과 다르면 다른 날짜 · 다른 suite 의 키로 쓴 파일을 끼워 넣은 것이다.
  if (key && (key->suite != h.cipher_suite || (key->day != 0 && key->day != h.key_day))) {
    tampered = true;
    issue("헤더의 suite · key_day 가 DEK 행과 다르다");
  }

  struct Open {
    uint32_t seg_no = 0, frames = 0;
  };
  std::optional<Open> open;
  uint32_t expect_seq = 0, expect_seg = 0, closed_segments = 0;
  bool recovered_seen = false;
  std::optional<FileEnd> fe;
  Record rec;
  for (;;) {
    const ReadStatus st = r->nextRecord(rec);
    if (st == ReadStatus::End || st == ReadStatus::Eof) break;
    if (st == ReadStatus::Truncated || st == ReadStatus::BadHeader) {
      // FILE_END 가 없는 파일의 끝(쓰다 만 레코드). FILE_END 가 있는 파일은 여기에 오지 않는다(End).
      issue("오프셋 " + std::to_string(rep.valid_end) + " 뒤를 레코드로 읽을 수 없다");
      break;
    }
    if (st == ReadStatus::AuthFailed) {
      ++rep.auth_failed;
      issue("오프셋 " + std::to_string(rec.offset) + " 레코드 인증 실패");
      continue;
    }
    if (st == ReadStatus::Downgrade) {
      ++rep.downgrade;
      issue("오프셋 " + std::to_string(rec.offset) + " 레코드에 ENCRYPTED 가 없다(Downgrade)");
      continue;
    }
    // Ok, 또는 BadTail(FILE_END 는 인증됨)
    ++rep.records;
    if (rec.seq != expect_seq) {
      ++rep.seq_gaps;
      issue("seq " + std::to_string(expect_seq) + " 자리에 " + std::to_string(rec.seq));
    }
    expect_seq = rec.seq + 1;
    rep.last_seq = rec.seq;
    rep.valid_end = rec.offset + rec.length;
    const bool recovered = (rec.flags & kFlagRecovered) != 0;
    // 복구는 파일 끝에 SEG_END · FILE_END 만 덧붙인다.
    if ((recovered_seen && !recovered) ||
        (recovered && rec.type != RecordType::SegEnd && rec.type != RecordType::FileEnd)) {
      ++rep.pairing_errors;
      issue("seq " + std::to_string(rec.seq) + " 복구 레코드 위치가 틀리다");
    }
    recovered_seen = recovered_seen || recovered;
    switch (rec.type) {
      case RecordType::SegBegin:
        if (open || rec.seg_no != expect_seg) {
          ++rep.pairing_errors;
          issue("seg_no " + std::to_string(rec.seg_no) + " SEG_BEGIN 짝 · 순서 오류");
        }
        open = Open{rec.seg_no, 0};
        expect_seg = rec.seg_no + 1;
        break;
      case RecordType::Frame:
        if (!open || rec.seg_no != open->seg_no) {
          ++rep.pairing_errors;
          issue("seq " + std::to_string(rec.seq) + " FRAME 이 세그먼트 밖에 있다");
        } else {
          ++open->frames;
        }
        break;
      case RecordType::SegEnd: {
        const auto j = nlohmann::json::parse(rec.payload.begin(), rec.payload.end(), nullptr, false);
        const bool frames_ok = j.is_object() && j.contains("frames") && j["frames"].is_number_unsigned() &&
                               open && j["frames"].get<uint32_t>() == open->frames;
        if (!open || rec.seg_no != open->seg_no || !frames_ok) {
          ++rep.pairing_errors;
          issue("seg_no " + std::to_string(rec.seg_no) + " SEG_END 짝 · frames 오류");
        }
        open.reset();
        ++closed_segments;
        break;
      }
      case RecordType::FileEnd:
        fe = detail::parseFileEnd(rec);
        if (open || !fe || fe->last_seq != rec.seq || fe->segments.size() != closed_segments) {
          ++rep.pairing_errors;
          issue("FILE_END 내용이 레코드와 맞지 않는다");
        }
        if (st == ReadStatus::BadTail) {
          tampered = true;
          issue("Tail 이 틀리거나 Tail 뒤에 바이트가 있다(BadTail)");
        } else {
          rep.file_end_ok = true;
        }
        break;
    }
  }
  tampered = tampered || rep.auth_failed || rep.downgrade || rep.seq_gaps || rep.pairing_errors;

  if (anchor != nullptr && !anchor->open) {
    // 닫힌 파일의 앵커: FILE_END 를 잘라 내고 열린 파일인 척하거나 다른 FILE_END 로 바꾼 것을 잡는다.
    if (!rep.file_end_ok || !fe || fe->last_seq != anchor->last_seq || fe->tag != anchor->file_end_tag) {
      tampered = true;
      issue("앵커(rec.file_close)와 last_seq · FILE_END 태그가 다르다");
    }
  } else if (anchor != nullptr && (rep.records == 0 || rep.last_seq < anchor->last_seq)) {
    tampered = true;
    issue("앵커의 last_seq " + std::to_string(anchor->last_seq) + " 보다 짧다");
  }

  if (tampered) {
    rep.verdict = Verdict::Tampered;
  } else if (rep.file_end_ok) {
    rep.verdict = fe->recovered ? Verdict::Recovered : Verdict::Ok;
  } else if (anchor != nullptr && anchor->open && rep.valid_end >= anchor->durable_offset) {
    rep.verdict = Verdict::OkOpen;
  } else {
    rep.verdict = Verdict::Incomplete;
    issue("FILE_END 가 없다");
  }
  return rep;
}

}  // namespace nvr::store
