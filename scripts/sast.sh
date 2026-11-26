#!/usr/bin/env bash
# 정적 분석(Linux · 인증 기준 V9 · 34장 10.1.1): clang-tidy 의 cert-* · bugprone-* · clang-analyzer-* 를 서버 · libs 에 돌려
# build/sast/clang-tidy.sarif 에 남기고, 기준선 docs/cert/sast/baseline.json 대비 새 경고가 있으면 종료 코드 1.
# 규칙 · 도구 대응은 docs/cert/secure-coding.md. scripts/check.sh 에는 넣지 않는다(시간) — 야간 CI(nightly.yml)가 돌린다.
#   bash scripts/sast.sh [--build-dir <폴더>] [--paths <정규식>] [--jobs <n>] [--update-baseline]
# --build-dir(또는 NVR_SAST_BUILD_DIR): 빌드를 마친 폴더. compile_commands.json 이 없으면 CMAKE_EXPORT_COMPILE_COMMANDS=ON 으로
#   다시 구성해 만든다(빌드 플래그는 그대로). 주지 않으면 build/sast-build 를 스스로 구성 · 빌드한다 — 그때 덧붙일 구성 인자는
#   NVR_SAST_CMAKE_ARGS(예: 의존 위치 · 모듈 경로), 의존 폴더는 check.sh 와 같이 NVR_DEPS 또는 위 폴더의 nvr-deps.
# --paths: 분석할 번역 단위(저장소 기준 경로 정규식, 기본 서버 · libs). tests · fuzz 폴더는 늘 뺀다.
# --update-baseline: 지금 결과로 기준선을 다시 쓴다(남은 항목의 status · note 는 옮긴다). 같은 --paths 로 돌린다.
# 환경: CLANG_TIDY(실행 파일, 기본 clang-tidy) · NVR_SAST_JOBS(동시 수, 기본 논리 CPU 수).
# 종료 코드: 0 새 경고 없음 · 1 새 경고 있음 · 2 인자 · 도구 오류.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

build_dir=${NVR_SAST_BUILD_DIR:-}
paths='^(apps/nvr-server/src|libs)/'
jobs=${NVR_SAST_JOBS:-$(nproc)}
update=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) build_dir=${2:?}; shift 2 ;;
    --paths) paths=${2:?}; shift 2 ;;
    --jobs) jobs=${2:?}; shift 2 ;;
    --update-baseline) update=(--update-baseline); shift ;;
    *) echo "사용법: scripts/sast.sh [--build-dir <폴더>] [--paths <정규식>] [--jobs <n>] [--update-baseline]" >&2; exit 2 ;;
  esac
done

# 검사 묶음 — 바꾸면 docs/cert/secure-coding.md 의 대응표와 기준선을 함께 고친다.
# 뺀 것: bugprone-easily-swappable-parameters(같은 형의 인자가 이웃한 함수 모양 경고 — 보안약점 항목이 아니고 수가 많다).
checks='-*,cert-*,bugprone-*,clang-analyzer-*,-bugprone-easily-swappable-parameters'
clang_tidy=${CLANG_TIDY:-clang-tidy}
command -v "$clang_tidy" >/dev/null || { echo "sast: $clang_tidy 가 없다 — clang-tidy 를 설치하거나 CLANG_TIDY 로 알려 준다" >&2; exit 2; }

if [[ -z "$build_dir" ]]; then
  build_dir=build/sast-build
  if [[ ! -f "$build_dir/CMakeCache.txt" ]]; then
    find_deps() {
      if [[ -n "${NVR_DEPS:-}" && -d "$NVR_DEPS" ]]; then (cd "$NVR_DEPS" && pwd); return; fi
      local d=$root
      for _ in 1 2 3 4 5 6; do
        d=$(dirname "$d")
        if [[ -d "$d/nvr-deps" ]]; then echo "$d/nvr-deps"; return; fi
        [[ "$d" == / ]] && break
      done
      echo "sast: nvr-deps 폴더를 찾지 못했다 — NVR_DEPS 환경 변수로 알려 준다" >&2
      return 1
    }
    deps=$(find_deps) || exit 2
    # shellcheck disable=SC2086 # NVR_SAST_CMAKE_ARGS 는 여러 인자다
    cmake -S . -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DNVR_DEPS=$deps" -DNVR_BUILD_CLIENT=OFF \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON ${NVR_SAST_CMAKE_ARGS:-}
  fi
  # 생성 헤더 · 소스가 있어야 분석이 컴파일 오류 없이 돈다
  cmake --build "$build_dir" --parallel
fi
[[ -f "$build_dir/CMakeCache.txt" ]] || { echo "sast: $build_dir 은 구성된 빌드 폴더가 아니다" >&2; exit 2; }
if [[ ! -f "$build_dir/compile_commands.json" ]]; then
  cmake -B "$build_dir" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON >/dev/null
fi

python3 -I "$root/scripts/sast.py" --root "$root" --build-dir "$build_dir" --out "$root/build/sast" \
  --baseline "$root/docs/cert/sast/baseline.json" "--checks=$checks" --paths "$paths" \
  --header-filter "^$root/(apps/nvr-server/src|libs)/" --clang-tidy "$clang_tidy" --jobs "$jobs" "${update[@]}"
