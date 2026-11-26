# 실 카메라 강제 종료 반복 시험(scripts/real-camera-crash.ps1)의 측정 도우미 — 하위 명령마다 결과를 JSON 한 줄로 낸다.
#   selftest  알려진 .nvb(저장소의 kdf 0x80 표본)로 이 파서가 레코드 수 · seq 를 맞게 세는지 먼저 확인한다(형식이 바뀌면 멈춘다)
#   scan      볼륨의 rec/**/*.nvb 헤더(평문)만 읽어 ① file_salt 중복 ② 파일마다 (논스 영역, seq) 중복 ③ 덮어쓰기(처음 본 헤더
#             4096B 해시가 바뀜)를 센다. 복호하지 않는다 — 키 · 계정이 필요 없다.
#   rows      recindex.db 의 rec_files 와 디스크의 .nvb 를 맞춘다(누락 · 행만 있음 · 재시동 전 시각의 open 행)
#   gaps      카메라마다 spans 사이 공백이 허용 창(종료 시각 ~ 재시동 + 첫 IDR 여유) 안에만 있는지
# 형식은 PRD R2.2 그대로: 파일 헤더 4096B(file_salt = 80..112), 레코드 헤더 32B — magic "NVRR" · type · flags(bit1 ENCRYPTED ·
# bit4 RECOVERED = 논스 영역 1) · codec · track · payload_len · ts_us · seq · seg_no · header_crc32(bytes[0..28)), 그 뒤 암호문과
# ENCRYPTED 면 태그 16B. FILE_END 뒤 Tail 16B("NVRE").
import argparse
import hashlib
import json
import os
import sqlite3
import struct
import sys
import zlib

FILE_HEADER = 4096
REC = struct.Struct("<IBBBBIqIII")  # magic · type · flags · codec · track · payload_len · ts_us · seq · seg_no · crc
REC_MAGIC = 0x5252564E
TAIL_MAGIC = 0x4552564E
FLAG_ENCRYPTED, FLAG_RECOVERED = 0x02, 0x10
MAX_PAYLOAD = 16 << 20


def out(obj):
    print(json.dumps(obj, ensure_ascii=False))


def records(path):
    """(논스 영역, seq) 목록과 끝 상태(end · truncated · bad)."""
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < FILE_HEADER or data[:8] != b"NVRB0002":
        return data[:FILE_HEADER], [], "bad_header"
    at, seen, end = FILE_HEADER, [], "truncated"
    while at + REC.size <= len(data):
        magic, rtype, flags, _codec, _track, plen, _ts, seq, _seg, crc = REC.unpack_from(data, at)
        if magic == TAIL_MAGIC:
            end = "end"
            break
        if magic != REC_MAGIC or zlib.crc32(data[at:at + 28]) != crc or plen > MAX_PAYLOAD:
            end = "bad_record"
            break
        size = REC.size + plen + (16 if flags & FLAG_ENCRYPTED else 0)
        if at + size > len(data):
            break  # 꼬리 잘림
        seen.append((1 if flags & FLAG_RECOVERED else 0, seq))
        at += size
        if rtype == 4 and at + 16 <= len(data):  # FILE_END 뒤 Tail
            if struct.unpack_from("<I", data, at + 8)[0] == TAIL_MAGIC:
                end = "end"
                break
    return data[:FILE_HEADER], seen, end


def rec_files(volume):
    for d, _dirs, names in os.walk(os.path.join(volume, "rec")):
        for n in names:
            if n.endswith(".nvb"):
                yield os.path.join(d, n)


def cmd_selftest(a):
    _h, seen, end = records(a.file)
    seqs = [s for _d, s in seen]
    ok = end == "end" and len(seen) == a.expect and seqs == list(range(len(seqs)))
    out({"ok": ok, "records": len(seen), "expect": a.expect, "end": end})


def cmd_scan(a):
    state = json.load(open(a.state, encoding="utf-8")) if os.path.exists(a.state) else {"headers": {}}
    salts, salt_dups, nonce_dups, overwritten, files, ends = {}, [], [], [], 0, {}
    for p in rec_files(a.volume):
        files += 1
        header, seen, end = records(p)
        ends[end] = ends.get(end, 0) + 1
        rel = os.path.relpath(p, a.volume)
        salt = header[80:112].hex() if len(header) >= 112 else ""
        if salt in salts:
            salt_dups.append([salts[salt], rel])
        salts[salt] = rel
        if len(seen) != len(set(seen)):
            nonce_dups.append(rel)
        h = hashlib.sha256(header).hexdigest()
        if rel in state["headers"] and state["headers"][rel] != h:
            overwritten.append(rel)
        state["headers"].setdefault(rel, h)
    json.dump(state, open(a.state, "w", encoding="utf-8"))
    out({"ok": not salt_dups and not nonce_dups and not overwritten, "files": files, "ends": ends,
         "salt_dups": salt_dups, "nonce_dups": nonce_dups, "overwritten": overwritten})


def cmd_rows(a):
    db = sqlite3.connect(f"file:{a.db}?mode=ro", uri=True, timeout=10)
    rows = db.execute("SELECT id, path, state, start_us FROM rec_files").fetchall()
    on_disk = {os.path.normcase(os.path.abspath(p)) for p in rec_files(a.volume)}
    in_db = {os.path.normcase(os.path.abspath(r[1])) for r in rows}
    stale_open = [r[0] for r in rows if r[2] == "open" and r[3] < a.before_us]
    states = {}
    for r in rows:
        states[r[2]] = states.get(r[2], 0) + 1
    missing_rows = sorted(on_disk - in_db)
    missing_files = sorted(in_db - on_disk)
    out({"ok": not missing_rows and not missing_files and not stale_open, "rows": len(rows), "states": states,
         "orphans_not_indexed": missing_rows[:20], "rows_without_file": missing_files[:20], "stale_open": stale_open})


def cmd_gaps(a):
    windows = json.load(open(a.windows, encoding="utf-8"))  # [[kill_us, restart_us], …]
    db = sqlite3.connect(f"file:{a.db}?mode=ro", uri=True, timeout=10)
    bad, total = [], 0
    for (cam,) in db.execute("SELECT DISTINCT camera_id FROM spans WHERE stream=0"):
        spans = db.execute("SELECT start_us, end_us FROM spans WHERE camera_id=? AND stream=0 ORDER BY start_us",
                           (cam,)).fetchall()
        for (_s0, e0), (s1, _e1) in zip(spans, spans[1:]):
            total += 1
            # 공백 [e0, s1] 이 어느 창 [kill − 여유, restart + 여유] 안에 들어야 한다.
            if not any(e0 >= k - a.slack_us and s1 <= r + a.slack_us for k, r in windows):
                bad.append({"camera": cam, "from_us": e0, "to_us": s1})
    out({"ok": not bad, "gaps": total, "outside_windows": bad[:20]})


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("selftest")
    s.add_argument("--file", required=True)
    s.add_argument("--expect", type=int, required=True)
    s = sub.add_parser("scan")
    s.add_argument("--volume", required=True)
    s.add_argument("--state", required=True)
    s = sub.add_parser("rows")
    s.add_argument("--db", required=True)
    s.add_argument("--volume", required=True)
    s.add_argument("--before-us", type=int, required=True)
    s = sub.add_parser("gaps")
    s.add_argument("--db", required=True)
    s.add_argument("--windows", required=True)
    s.add_argument("--slack-us", type=int, default=12_000_000)
    a = ap.parse_args()
    {"selftest": cmd_selftest, "scan": cmd_scan, "rows": cmd_rows, "gaps": cmd_gaps}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
