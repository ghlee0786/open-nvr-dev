# 실 카메라 강제 종료 반복 시험(scripts/real-camera-crash.ps1)의 측정 도우미 — 하위 명령마다 결과를 JSON 한 줄로 낸다.
#   selftest  알려진 .nvb(저장소의 kdf 0x80 표본)로 이 파서가 레코드 수 · seq 를 맞게 세는지 먼저 확인한다(형식이 바뀌면 멈춘다)
#   scan      볼륨의 rec/**/*.nvb 헤더(평문)만 읽어 ① file_salt 중복 ② 파일마다 (논스 영역, seq) 중복 ③ 덮어쓰기(처음 본 헤더
#             4096B 해시가 바뀜)를 센다. 복호하지 않는다 — 키 · 계정이 필요 없다.
#   rows      recindex.db 의 rec_files 와 디스크의 .nvb 를 맞춘다(누락 · 행만 있음 · 재시동 전 시각의 open 행)
#   fresh     카메라마다 재시동 뒤에 시작한 rec_files 행이 있는지(크래시 뒤 녹화가 다시 붙음)
#   gaps      카메라마다 spans 사이 공백이 허용 창(종료 시각 ~ 재시동 + 첫 IDR 여유) 안에만 있는지. 앞 · 꼬리도 공백이다:
#             첫 span 시작 ≤ 첫 종료, 마지막 span 끝 ≥ 기준 시각 − 여유. span 이 없는 카메라는 실패.
#   recovery  복구 도중 종료 시도들(앞 열린 행:뒤 열린 행:REST 열림 0/1, 쉼표로)을 판정 — 마지막 시도의 다음 할 일(during ·
#             late · early)과 회차 ok(어느 시도든 during 이어야 — 0 < 뒤 < 앞 이고 REST 안 열림)
#   selftest-judge  판정 자체 시험 — 빈 볼륨이면 scan 실패, 재개 없는 카메라면 fresh · gaps 실패, 복구 도중 0회면 실패
#                   (빈 측정이 통과가 되지 않게)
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
import tempfile
from types import SimpleNamespace
import zlib

FILE_HEADER = 4096
REC = struct.Struct("<IBBBBIqIII")  # magic · type · flags · codec · track · payload_len · ts_us · seq · seg_no · crc
REC_MAGIC = 0x5252564E
TAIL_MAGIC = 0x4552564E
FLAG_ENCRYPTED, FLAG_RECOVERED = 0x02, 0x10
MAX_PAYLOAD = 16 << 20


QUIET = False


def out(obj):
    if not QUIET:
        print(json.dumps(obj, ensure_ascii=False))
    return obj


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
    # 파일 0개는 실패 — 잴 것이 없는 측정(볼륨 경로가 틀림 · 녹화 안 됨)을 통과로 보지 않는다(리뷰 8922 M1).
    return out({"ok": files > 0 and not salt_dups and not nonce_dups and not overwritten, "files": files, "ends": ends,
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


def cmd_fresh(a):
    db = sqlite3.connect(f"file:{a.db}?mode=ro", uri=True, timeout=10)
    stale = [c for c in a.cameras.split(",")
             if not db.execute("SELECT 1 FROM rec_files WHERE camera_id=? AND stream=0 AND start_us>=? LIMIT 1",
                               (c, a.after_us)).fetchone()]
    db.close()  # Windows 는 열린 파일을 못 지운다
    return out({"ok": not stale, "not_recording": stale})


def cmd_gaps(a):
    # [[kill_us, restart_us], …] — PowerShell 5.1 의 Set-Content -Encoding utf8 은 BOM 을 붙인다
    windows = json.load(open(a.windows, encoding="utf-8-sig"))
    db = sqlite3.connect(f"file:{a.db}?mode=ro", uri=True, timeout=10)
    bad, total = [], 0
    first_kill = min([k for k, _r in windows] or [a.until_us])
    for cam in a.cameras.split(","):
        spans = db.execute("SELECT start_us, end_us FROM spans WHERE camera_id=? AND stream=0 ORDER BY start_us",
                           (cam,)).fetchall()
        # 앞 · 꼬리 공백(리뷰 8922 M2): 재시동 뒤 영영 녹화하지 않는 카메라는 뒤따르는 span 이 없어 사이 공백으로는 안 잡힌다.
        if not spans or spans[0][0] > first_kill:
            bad.append({"camera": cam, "why": "no_span_before_first_kill"})
            continue
        if spans[-1][1] < a.until_us - a.slack_us:
            bad.append({"camera": cam, "why": "tail_gap", "last_end_us": spans[-1][1]})
        for (_s0, e0), (s1, _e1) in zip(spans, spans[1:]):
            total += 1
            # 공백 [e0, s1] 이 어느 창 [kill − 여유, restart + 여유] 안에 들어야 한다.
            if not any(e0 >= k - a.slack_us and s1 <= r + a.slack_us for k, r in windows):
                bad.append({"camera": cam, "from_us": e0, "to_us": s1})
    db.close()
    return out({"ok": not bad, "gaps": total, "outside_windows": bad[:20]})


def attempt_verdict(open0, open1, up):
    if not up and 0 < open1 < open0:
        return "during"
    return "late" if up or open1 == 0 else "early"


def cmd_recovery(a):
    verdicts = [attempt_verdict(*map(int, t.split(":"))) for t in a.attempts.split(",") if t]
    return out({"ok": "during" in verdicts, "next": verdicts[-1] if verdicts else "early", "verdicts": verdicts})


def cmd_selftest_judge(_a):
    # 가짜 색인(rec_files · spans)과 빈 볼륨으로 판정이 「실패」 를 내는지 본다. 카메라 c1 은 재시동 뒤 다시 붙고, c2 는 붙지 않는다.
    s = 1_000_000
    with tempfile.TemporaryDirectory() as d:
        db_path, vol, win = os.path.join(d, "recindex.db"), os.path.join(d, "vol0"), os.path.join(d, "windows.json")
        os.makedirs(os.path.join(vol, "rec"))
        db = sqlite3.connect(db_path)
        db.execute("CREATE TABLE rec_files(id INTEGER, camera_id TEXT, stream INTEGER, start_us INTEGER)")
        db.execute("CREATE TABLE spans(camera_id TEXT, stream INTEGER, start_us INTEGER, end_us INTEGER)")
        db.executemany("INSERT INTO rec_files VALUES(?,?,0,?)", [(1, "c1", 0), (2, "c1", 105 * s), (3, "c2", 0)])
        db.executemany("INSERT INTO spans VALUES(?,0,?,?)", [("c1", 0, 100 * s), ("c1", 105 * s, 300 * s),
                                                             ("c2", 0, 100 * s)])
        db.commit()
        db.close()
        json.dump([[100 * s, 103 * s]], open(win, "w", encoding="utf-8-sig"))  # ps1 이 쓰는 것처럼 BOM 을 붙여
        st = os.path.join(d, "state.json")
        empty = cmd_scan(SimpleNamespace(volume=vol, state=st))
        fresh_ok = cmd_fresh(SimpleNamespace(db=db_path, cameras="c1", after_us=103 * s))
        fresh_bad = cmd_fresh(SimpleNamespace(db=db_path, cameras="c1,c2", after_us=103 * s))
        gaps_ok = cmd_gaps(SimpleNamespace(db=db_path, windows=win, cameras="c1", until_us=300 * s, slack_us=12 * s))
        gaps_bad = cmd_gaps(SimpleNamespace(db=db_path, windows=win, cameras="c1,c2", until_us=300 * s,
                                            slack_us=12 * s))
    # 복구 도중 종료: REST 열림 · 열린 행 0 → late, 그대로 → early, 줄었지만 남음 → during. 8번 모두 during 이 아니면 실패.
    rec_bad = cmd_recovery(SimpleNamespace(attempts="3:0:1,3:3:0,3:0:0,3:3:0,3:0:1,3:3:0,3:0:0,3:3:0"))
    rec_ok = cmd_recovery(SimpleNamespace(attempts="3:0:1,3:3:0,3:1:0"))
    rec_next = [cmd_recovery(SimpleNamespace(attempts=t))["next"] for t in ("3:1:1", "3:0:0", "3:3:0", "3:2:0")]
    ok = (not empty["ok"] and fresh_ok["ok"] and not fresh_bad["ok"] and fresh_bad["not_recording"] == ["c2"]
          and gaps_ok["ok"] and not gaps_bad["ok"] and gaps_bad["outside_windows"][0]["camera"] == "c2"
          and not rec_bad["ok"] and rec_ok["ok"] and rec_next == ["late", "late", "early", "during"])
    return out({"ok": ok, "empty_volume": empty["ok"], "fresh": [fresh_ok["ok"], fresh_bad["ok"]],
                "gaps": [gaps_ok["ok"], gaps_bad["ok"]], "recovery": [rec_ok["ok"], rec_bad["ok"]],
                "recovery_next": rec_next})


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
    s = sub.add_parser("fresh")
    s.add_argument("--db", required=True)
    s.add_argument("--cameras", required=True)
    s.add_argument("--after-us", type=int, required=True)
    s = sub.add_parser("gaps")
    s.add_argument("--db", required=True)
    s.add_argument("--windows", required=True)
    s.add_argument("--cameras", required=True)
    s.add_argument("--until-us", type=int, required=True)
    s.add_argument("--slack-us", type=int, default=12_000_000)
    s = sub.add_parser("recovery")
    s.add_argument("--attempts", required=True)
    sub.add_parser("selftest-judge")
    a = ap.parse_args()
    if a.cmd == "selftest-judge":
        global QUIET
        QUIET = True
        res = cmd_selftest_judge(a)  # 안쪽 판정은 찍지 않고 요약 한 줄만
        QUIET = False
        out(res)
        return
    {"selftest": cmd_selftest, "scan": cmd_scan, "rows": cmd_rows, "fresh": cmd_fresh, "gaps": cmd_gaps,
     "recovery": cmd_recovery}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
