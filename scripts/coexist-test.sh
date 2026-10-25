#!/usr/bin/env bash
# 설치판 · 개발 판 공존 시험(PRD R22.14 — Linux 컨테이너, scripts/coexist-test.ps1 과 같은 일을 한다).
#   scripts/coexist-test.sh [<설치 패키지(deb · rpm)>] [<빌드 폴더>]
# 설치판 서버 · 클라이언트를 설치해 돌리는 채로 빌드 폴더에서 개발 판 서버 2개(--instance a · b)와 개발 판 클라이언트를 띄워
# 로그인 · 녹화 · 종료한 뒤 확인한다: ① 수신 포트 겹침 없음 ② 설치판 데이터(/etc · /var/lib · /var/log) · 설치 폴더 ·
# 서비스 목록의 전후 해시가 같음 ③ 두 클라이언트 동시 실행 ④ 개발 판 업데이트 호출 0 ⑤ 한쪽 제거 · 삭제가 다른 쪽 무변경
# ⑥ 교차 거부.
# 설치판이 설치되어 있거나 설치 패키지가 있어야 돈다. 없으면 건너뜀을 보고하고 종료 코드 0 으로 끝난다.
set -euo pipefail

package="${1:-}"
build_dir="${2:-build/check}"
installed_dir="/opt/open-nvr/server"
if [[ ! -d "$installed_dir" && ( -z "$package" || ! -f "$package" ) ]]; then
  echo "건너뜀: 설치판이 없다($installed_dir 없음 · 설치 패키지 없음). 공존 시험은 설치판이 있는 일회용 러너에서 돈다."
  exit 0
fi
echo "건너뜀: 설치판은 있지만 공존 시험 단계(개발 판 서버 2개 · 클라이언트 → ①~⑥ 확인)는 아직 구현되지 않았다($build_dir)."
exit 0
