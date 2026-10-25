#!/usr/bin/env bash
# 저장소 검사(Linux): 구성 → 빌드(Release) → ctest. scripts/check.ps1 과 같은 일을 Ninja 로 한다 — 둘을 함께 고친다.
#   scripts/check.sh [<빌드 폴더>=build/check] [<구성>=Release] [<perf>=exclude]
# <perf>: 성능 기준 시험(ctest 라벨 perf — 지연 · 처리량 상한을 고정값으로 단언) 처리. 다른 작업과 겹치면 흔들리므로
#   기본(exclude)은 뺀다. include 는 함께 돌리고(RUN_SERIAL 이라 혼자 돈다), only 는 perf 만 돌린다(야간 검사).
#   환경 변수 NVR_CHECK_PERF 로도 준다.
set -euo pipefail

build_dir=${1:-build/check}
config=${2:-Release}
perf=${3:-${NVR_CHECK_PERF:-exclude}}
case "$perf" in
  exclude) labels=(-LE perf) ;;
  include) labels=() ;;
  only) labels=(-L perf) ;;
  *) echo "perf 는 exclude · include · only 가운데 하나다: $perf" >&2; exit 2 ;;
esac
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

find_deps() {
  if [[ -n "${NVR_DEPS:-}" && -d "$NVR_DEPS" ]]; then (cd "$NVR_DEPS" && pwd); return; fi
  local d=$root
  for _ in 1 2 3 4 5 6; do
    d=$(dirname "$d")
    if [[ -d "$d/nvr-deps" ]]; then echo "$d/nvr-deps"; return; fi
    [[ "$d" == / ]] && break
  done
  echo "nvr-deps 폴더를 찾지 못했다 — NVR_DEPS 환경 변수로 알려 준다(docs/ci/README.md)" >&2
  return 1
}
deps=$(find_deps)

# 테스트 실행 때 Qt · FFmpeg 공유 라이브러리를 찾도록(시험이 띄우는 ffmpeg 실행 파일도 이 경로가 있어야 돈다)
qt=$(printf '%s\n' "$deps"/Qt/6.*/gcc_64 | sort -V | tail -n 1)
[[ -d "$qt" ]] || qt=
export LD_LIBRARY_PATH="$deps/ffmpeg/lib${qt:+:$qt/lib}${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_QPA_PLATFORM=offscreen

cmake -S . -B "$build_dir" -G Ninja "-DCMAKE_BUILD_TYPE=$config" "-DNVR_DEPS=$deps"
# -k 0: 첫 오류에서 멈추지 않고 실패한 대상을 모두 보인다(실패는 그대로 실패)
cmake --build "$build_dir" --config "$config" --parallel -- -k 0
# 시험은 포트 블록 잠금으로 격리되어 동시에 돈다(계약 8). 성능 · 시간 측정 · PC 전역 자원 시험은 RUN_SERIAL 이라 혼자 돈다.
# 동시 시험 수는 NVR_CTEST_JOBS(기본 논리 CPU 의 절반, 최소 2) — check.ps1 과 같다.
ctest_jobs=${NVR_CTEST_JOBS:-$(( $(nproc) / 2 > 2 ? $(nproc) / 2 : 2 ))}
ctest --test-dir "$build_dir" -C "$config" --output-on-failure --timeout 300 -j "$ctest_jobs" "${labels[@]}"
