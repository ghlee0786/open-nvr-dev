#!/usr/bin/env python3
"""정적 분석 실행 · 기준선 대조(인증 기준 V9 — scripts/sast.sh 가 부른다).

compile_commands.json 의 번역 단위 중 --paths 에 맞는 것에 clang-tidy 를 병렬로 돌려 경고를 모으고,
  - <out>/<도구>.sarif(SARIF 2.1.0 — 결과마다 baselineState new · unchanged)
  - <out>/<도구>-summary.json(전체 · 새 경고 수, 새 경고 목록)
을 쓴다. 기준선(--baseline)과 지문별 개수로 대조해 기준선보다 많은 지문이 있으면 종료 코드 1.
--update-baseline 은 지금 결과로 기준선을 다시 쓴다(남은 항목의 status · note 는 옮긴다).
--from-sarif <폴더> 는 clang-tidy 를 돌리지 않고 그 폴더의 *.sarif(MSVC /analyze — scripts/sast.ps1)를 모아 같은 방식으로
대조한다(<out>/<tool>.sarif).

지문 = (저장소 기준 경로, 검사 이름, 메시지, 경고 줄의 코드 — 공백을 줄인 것). 줄 번호를 넣지 않아 위쪽 코드가 바뀌어도
같은 경고는 같은 지문이다. 같은 지문이 늘면 늘어난 만큼이 새 경고다.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import subprocess
import sys
import urllib.parse
from datetime import datetime, timezone

DIAG = re.compile(r"^(?P<file>.+?):(?P<line>\d+):(?P<col>\d+): (?P<sev>warning|error): (?P<msg>.*?) \[(?P<check>[^\]]+)\]$")
EXCLUDE_DEFAULT = r"(^|/)(tests?|fuzz|third_party)/"


def parse_args():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--root", required=True)
    p.add_argument("--build-dir")
    p.add_argument("--out", required=True)
    p.add_argument("--baseline", required=True)
    p.add_argument("--checks", default="")
    p.add_argument("--paths", required=True, help="번역 단위를 고르는 정규식(저장소 기준 경로)")
    p.add_argument("--exclude", default=EXCLUDE_DEFAULT)
    p.add_argument("--header-filter", default="")
    p.add_argument("--from-sarif", help="clang-tidy 대신 이 폴더의 *.sarif 결과를 읽는다")
    p.add_argument("--tool", default="clang-tidy", help="결과 파일 · 기준선에 적을 도구 이름")
    p.add_argument("--clang-tidy", default="clang-tidy")
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    p.add_argument("--timeout", type=int, default=1800, help="번역 단위 하나의 상한(초)")
    p.add_argument("--update-baseline", action="store_true")
    return p.parse_args()


def rel(root, path):
    try:
        r = os.path.relpath(os.path.realpath(path), root)
    except ValueError:
        return None
    return None if r.startswith("..") else r.replace(os.sep, "/")


def units(args, root):
    with open(os.path.join(args.build_dir, "compile_commands.json"), encoding="utf-8") as f:
        db = json.load(f)
    inc, exc = re.compile(args.paths), re.compile(args.exclude)
    build = os.path.realpath(args.build_dir)
    seen = []
    for e in db:
        full = os.path.realpath(os.path.join(e.get("directory", ""), e["file"]))
        if full.startswith(build + os.sep):
            continue  # 생성 소스
        r = rel(root, full)
        if r and inc.search(r) and not exc.search(r) and full not in seen:
            seen.append(full)
    return sorted(seen)


def run_one(args, path):
    cmd = [args.clang_tidy, "-p", args.build_dir, "--quiet", f"--checks={args.checks}",
           f"--header-filter={args.header_filter}", "--extra-arg=-Wno-unknown-warning-option", path]
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=args.timeout)
        return path, p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return path, -1, "", f"시간 초과({args.timeout}s)"


def source_line(root, relpath, line, cache={}):
    if relpath not in cache:
        try:
            with open(os.path.join(root, relpath), encoding="utf-8", errors="replace") as f:
                cache[relpath] = f.read().splitlines()
        except OSError:
            cache[relpath] = []
    lines = cache[relpath]
    return " ".join(lines[line - 1].split()) if 0 < line <= len(lines) else ""


def fingerprint(f):
    key = "\x1f".join((f["file"], f["check"], f["message"], f["code"]))
    return hashlib.sha256(key.encode("utf-8")).hexdigest()[:32]


def collect(args, root, files):
    found = {}
    failures = []
    done = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as ex:
        for path, rc, out, err in ex.map(lambda p: run_one(args, p), files):
            done += 1
            if rc == -1:
                failures.append(f"{rel(root, path)}: {err}")
            for raw in out.splitlines():
                m = DIAG.match(raw.strip())
                if not m:
                    continue
                r = rel(root, m["file"])
                if r is None:
                    continue  # 저장소 밖(시스템 · 의존 헤더)
                f = {"file": r, "line": int(m["line"]), "col": int(m["col"]), "check": m["check"],
                     "severity": m["sev"], "message": m["msg"]}
                # 헤더의 같은 경고는 그 헤더를 포함한 번역 단위마다 나온다 — 위치로 하나만 둔다.
                found.setdefault((r, f["line"], f["col"], f["check"], f["message"]), f)
            print(f"[{done}/{len(files)}] {rel(root, path)}", file=sys.stderr, flush=True)
    findings = sorted(found.values(), key=lambda f: (f["file"], f["line"], f["col"], f["check"]))
    for f in findings:
        f["code"] = source_line(root, f["file"], f["line"])
        f["fingerprint"] = fingerprint(f)
    return findings, failures


def from_sarif(args, root):
    """MSVC /analyze SARIF(번역 단위마다 하나)를 모은다. 위치가 --paths 밖이면 뺀다."""
    inc, exc = re.compile(args.paths), re.compile(args.exclude)
    found = {}
    for d, _, names in os.walk(args.from_sarif):
        for n in names:
            if not n.endswith(".sarif"):
                continue
            with open(os.path.join(d, n), encoding="utf-8-sig") as fh:
                doc = json.load(fh)
            for run in doc.get("runs", []):
                for res in run.get("results", []):
                    for loc in res.get("locations", [])[:1]:
                        pl = loc.get("physicalLocation", {})
                        uri = pl.get("artifactLocation", {}).get("uri", "")
                        path = urllib.parse.unquote(urllib.parse.urlparse(uri).path) if uri.startswith("file:") else uri
                        if re.match(r"^/[A-Za-z]:/", path):
                            path = path[1:]
                        r = rel(root, path)
                        if not r or not inc.search(r) or exc.search(r):
                            continue
                        region = pl.get("region", {})
                        f = {"file": r, "line": int(region.get("startLine", 0)), "col": int(region.get("startColumn", 0)),
                             "check": res.get("ruleId", "?"),
                             "severity": "error" if res.get("level") == "error" else "warning",
                             "message": res.get("message", {}).get("text", "")}
                        found.setdefault((r, f["line"], f["col"], f["check"], f["message"]), f)
    findings = sorted(found.values(), key=lambda f: (f["file"], f["line"], f["col"], f["check"]))
    for f in findings:
        f["code"] = source_line(root, f["file"], f["line"])
        f["fingerprint"] = fingerprint(f)
    return findings


def load_baseline(path):
    if not os.path.exists(path):
        return {"findings": []}
    with open(path, encoding="utf-8") as fh:
        return json.load(fh)


def compare(findings, baseline):
    allowed = {b["fingerprint"]: b.get("count", 1) for b in baseline.get("findings", [])}
    new = []
    for f in findings:
        if allowed.get(f["fingerprint"], 0) > 0:
            allowed[f["fingerprint"]] -= 1
            f["baselineState"] = "unchanged"
        else:
            f["baselineState"] = "new"
            new.append(f)
    return new


def write_baseline(path, findings, old, args, version):
    keep = {b["fingerprint"]: b for b in old.get("findings", [])}
    grouped = {}
    for f in findings:
        g = grouped.setdefault(f["fingerprint"], {
            "fingerprint": f["fingerprint"], "file": f["file"], "line": f["line"], "check": f["check"],
            "message": f["message"], "code": f["code"], "count": 0,
            "status": keep.get(f["fingerprint"], {}).get("status", "미검토"),
            "note": keep.get(f["fingerprint"], {}).get("note", "")})
        g["count"] += 1
    doc = {
        "tool": args.tool,
        "tool_version": version,
        "checks": args.checks,
        "paths": args.paths,
        "generated_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "status_values": ["미검토", "조치 완료", "오탐", "위험 수용"],
        "findings": sorted(grouped.values(), key=lambda g: (g["file"], g["line"], g["check"], g["fingerprint"])),
    }
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(doc, fh, ensure_ascii=False, indent=1)
        fh.write("\n")


def write_sarif(path, findings, tool, version):
    rules = sorted({f["check"] for f in findings})
    sarif = {
        "$schema": "https://json.schemastore.org/sarif-2.1.0.json",
        "version": "2.1.0",
        "runs": [{
            "tool": {"driver": {"name": tool, "version": version,
                                "rules": [{"id": r} for r in rules]}},
            "originalUriBaseIds": {"SRCROOT": {"description": {"text": "저장소 루트"}}},
            "results": [{
                "ruleId": f["check"],
                "level": "error" if f["severity"] == "error" else "warning",
                "message": {"text": f["message"]},
                "baselineState": f.get("baselineState", "new"),
                "partialFingerprints": {"nvrSast/v1": f["fingerprint"]},
                "locations": [{"physicalLocation": {
                    "artifactLocation": {"uri": f["file"], "uriBaseId": "SRCROOT"},
                    "region": {"startLine": f["line"], "startColumn": f["col"]}}}],
            } for f in findings],
        }],
    }
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(sarif, fh, ensure_ascii=False, indent=1)


def main():
    args = parse_args()
    root = os.path.realpath(args.root)
    if args.from_sarif:
        version = "?"
        files = []
        findings = from_sarif(args, root)
    else:
        if not args.build_dir or not args.checks or not args.header_filter:
            print("sast: --build-dir · --checks · --header-filter 가 필요하다(--from-sarif 가 아닐 때)", file=sys.stderr)
            return 2
        try:
            version = subprocess.run([args.clang_tidy, "--version"], capture_output=True, text=True).stdout
            version = (re.search(r"version (\S+)", version) or [None, "?"])[1]
        except OSError as e:
            print(f"sast: clang-tidy 를 실행할 수 없다 — {e}", file=sys.stderr)
            return 2
        files = units(args, root)
        if not files:
            print(f"sast: --paths '{args.paths}' 에 맞는 번역 단위가 없다", file=sys.stderr)
            return 2
        print(f"sast: clang-tidy {version} · 번역 단위 {len(files)}개 · 동시 {args.jobs}", file=sys.stderr)
        findings, failures = collect(args, root, files)
        if failures:
            print("sast: 분석하지 못한 번역 단위:\n  " + "\n  ".join(failures), file=sys.stderr)
            return 2

    old = load_baseline(args.baseline)
    new = compare(findings, old)
    os.makedirs(args.out, exist_ok=True)
    sarif_out = os.path.join(args.out, f"{args.tool}.sarif")
    write_sarif(sarif_out, findings, args.tool, version)
    with open(os.path.join(args.out, f"{args.tool}-summary.json"), "w", encoding="utf-8", newline="\n") as fh:
        json.dump({"tool_version": version, "units": len(files), "total": len(findings), "new": len(new),
                   "new_findings": new}, fh, ensure_ascii=False, indent=1)
    errors = sum(1 for f in findings if f["check"] == "clang-diagnostic-error")
    if errors:
        print(f"sast: 컴파일 오류 {errors}건(clang-diagnostic-error) — 그 번역 단위의 분석은 불완전하다", file=sys.stderr)

    if args.update_baseline:
        write_baseline(args.baseline, findings, old, args, version)
        print(f"sast: 기준선을 다시 썼다 — {args.baseline}(경고 {len(findings)}건)")
        return 0
    print(f"sast: 경고 {len(findings)}건 · 기준선 대비 새 경고 {len(new)}건 — {sarif_out}")
    for f in new:
        print(f"  새 경고 {f['file']}:{f['line']}:{f['col']} [{f['check']}] {f['message']}")
    return 1 if new else 0


if __name__ == "__main__":
    sys.exit(main())
