#!/usr/bin/env bash
# 의존 준비(Linux): cmake/NvrDeps.cmake 가 찾는 nvr-deps 배치를 만든다 — CI 와 새 개발 PC 에서 쓴다.
#   scripts/ci/setup-deps.sh [<폴더>]
# 위치: 첫 인자 → 환경 변수 NVR_DEPS. 만드는 것: <deps>/vcpkg · <deps>/Qt/<ver>/gcc_64 · <deps>/ffmpeg · <deps>/mediamtx
# 고정값은 scripts/ci/deps.env(vcpkg 커밋은 vcpkg.json 의 builtin-baseline). 구성 요소마다 .nvr-ci-stamp 가
# 고정값과 같으면 건너뛰고, 다르면 그 폴더만 지우고 다시 만든다(CI 캐시에서 되살린 폴더를 그대로 쓰기 위해).
# 같은 일을 하는 Windows 판은 setup-deps.ps1 — 둘을 함께 고친다.
# 시스템 패키지(git · curl · python3-venv · 컴파일러 · ninja-build · Qt 용 libgl-dev 등)는 따로 깐다 — docs/ci/README.md.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../.." && pwd)
deps=${1:-${NVR_DEPS:-}}
if [[ -z "$deps" ]]; then
  echo "의존 폴더가 없다 — 첫 인자 또는 환경 변수 NVR_DEPS 로 알려 준다" >&2
  exit 1
fi
mkdir -p "$deps"
deps=$(cd "$deps" && pwd)

# deps.env 는 KEY=VALUE 만 있는 파일이라 source 하지 않고 읽는다.
while IFS='=' read -r key value; do
  if [[ "$key" =~ ^[A-Z0-9_]+$ ]]; then printf -v "$key" '%s' "${value%$'\r'}"; fi
done < "$here/deps.env"
vcpkg_commit=$(grep -o '"builtin-baseline"[[:space:]]*:[[:space:]]*"[0-9a-f]*"' "$root/vcpkg.json" | grep -o '[0-9a-f]\{40\}')

# get_verified 는 결과(파일 경로)를 표준 출력으로 돌려주므로 기록은 표준 오류로 낸다.
log() { echo "[setup-deps] $*" >&2; }

stamp_ok() { [[ -f "$1/.nvr-ci-stamp" && "$(cat "$1/.nvr-ci-stamp")" == "$2" ]]; }

reset_dir() { rm -rf "$1"; mkdir -p "$1"; }

# 받은 파일은 sha256 이 맞을 때만 푼다. <deps>/dl 에 남겨 두어 다시 받지 않는다.
get_verified() {
  local url=$1 sha=$2 file
  mkdir -p "$deps/dl"
  file="$deps/dl/$(basename "$url")"
  if ! echo "$sha  $file" | sha256sum -c --status 2>/dev/null; then
    log "받기: $url"
    curl -fsSL --retry 3 -o "$file" "$url"
    if ! echo "$sha  $file" | sha256sum -c --status; then
      echo "sha256 불일치: $url" >&2
      echo "  고정: $sha" >&2
      echo "  실제: $(sha256sum "$file" | cut -d' ' -f1)" >&2
      rm -f "$file"
      exit 1
    fi
  fi
  echo "$file"
}

install_archive() {
  local name=$1 url=$2 sha=$3 strip=$4 dir file
  dir="$deps/$name"
  if stamp_ok "$dir" "$url $sha"; then log "$name 최신 — 건너뛴다"; return; fi
  file=$(get_verified "$url" "$sha")
  reset_dir "$dir"
  log "$name 풀기 → $dir"
  tar -xf "$file" -C "$dir" --strip-components="$strip"
  echo "$url $sha" > "$dir/.nvr-ci-stamp"
}

# ---------------------------------------------------------------- vcpkg
# builtin-baseline 커밋까지의 이력을 내용 없이(blob:none) 받는다 — 버전 제약이 있는 포트(예: openssl)는
# vcpkg 가 과거 포트 트리를 git 에서 꺼내므로 얕은 복제로는 실패한다. 파일 내용은 필요할 때만 내려받는다.
vcpkg_dir="$deps/vcpkg"
vcpkg_stamp="$vcpkg_commit+history"
if stamp_ok "$vcpkg_dir" "$vcpkg_stamp"; then
  log "vcpkg 최신 — 건너뛴다"
else
  reset_dir "$vcpkg_dir"
  log "vcpkg $vcpkg_commit 받기(이력 포함)"
  git -C "$vcpkg_dir" init -q
  git -C "$vcpkg_dir" remote add origin https://github.com/microsoft/vcpkg.git
  git -C "$vcpkg_dir" fetch -q --filter=blob:none origin "$vcpkg_commit"
  git -C "$vcpkg_dir" checkout -q --force FETCH_HEAD
  # 부트스트랩은 scripts/vcpkg-tool-metadata.txt 의 SHA512 로 vcpkg 실행 파일을 확인한다.
  "$vcpkg_dir/bootstrap-vcpkg.sh" -disableMetrics
  echo "$vcpkg_stamp" > "$vcpkg_dir/.nvr-ci-stamp"
fi

# ---------------------------------------------------------------- Qt
# aqtinstall 의 linux_gcc_64 는 <Qt>/<ver>/gcc_64 에 깐다.
qt_dir="$deps/Qt/$QT_VERSION/gcc_64"
qt_stamp="$QT_VERSION linux_gcc_64 aqtinstall==$AQT_VERSION"
if stamp_ok "$qt_dir" "$qt_stamp"; then
  log "Qt $QT_VERSION 최신 — 건너뛴다"
else
  # aqtinstall 은 저장소 밖 임시 venv 에 고정 판으로 깐다(Ubuntu 24.04 는 전역 pip 설치를 막는다 — PEP 668).
  venv="${TMPDIR:-/tmp}/nvr-aqt-$AQT_VERSION"
  [[ -x "$venv/bin/python" ]] || python3 -m venv "$venv"
  "$venv/bin/python" -m pip install -q --disable-pip-version-check "aqtinstall==$AQT_VERSION"
  rm -rf "$qt_dir"
  log "Qt $QT_VERSION linux_gcc_64 받기"
  # aqtinstall.log 가 현재 폴더에 생기므로 venv 폴더에서 돌린다. download.qt.io 가 돌려보내는 지역 미러가
  # 읽기 시간 초과로 끊기면 aqt 는 다시 시도하지 않는다 — 기본 다음에 QT_FALLBACK_BASES 의 미러를 차례로 쓴다.
  read -r -a bases <<< "$QT_FALLBACK_BASES"
  bases=("" "${bases[@]}")
  for ((i = 0; ; i++)); do
    base_arg=()
    [[ -z "${bases[$i]}" ]] || base_arg=(--base "${bases[$i]}")
    if (cd "$venv" && bin/python -m aqt install-qt linux desktop "$QT_VERSION" linux_gcc_64 --outputdir "$deps/Qt" "${base_arg[@]}"); then
      break
    fi
    (( i + 1 < ${#bases[@]} )) || exit 1
    log "Qt 받기 실패 — 다음 미러 ${bases[$((i + 1))]} 로 다시 시도"
  done
  echo "$qt_stamp" > "$qt_dir/.nvr-ci-stamp"
fi

# ---------------------------------------------------------------- FFmpeg · mediamtx
install_archive ffmpeg "$FFMPEG_LINUX_URL" "$FFMPEG_LINUX_SHA256" 1
install_archive mediamtx "$MEDIAMTX_LINUX_URL" "$MEDIAMTX_LINUX_SHA256" 0

log "완료: $deps"
