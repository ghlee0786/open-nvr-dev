#!/bin/bash
# 병렬 부하에서 monitors · multimonitor 시험을 여러 번 돌려 시간에 민감한 실패를 찾는다.
#   bash .harness/t-20261025-042840-20ab/stress.sh   (scripts/check.ps1 로 build/check 를 만든 뒤)
export PATH="/d/workspace_cpp/nvr-deps/ffmpeg/bin:/d/workspace_cpp/nvr-deps/Qt/6.8.3/msvc2022_64/bin:$PATH"
export QT_QPA_PLATFORM=offscreen
B=/d/workspace_cpp/nvr/.harness-worktrees/t-20261025-042840-20ab/build/check/bin/Release
OUT=/d/workspace_cpp/nvr/.harness-worktrees/t-20261025-042840-20ab/build/check/stress
mkdir -p "$OUT"
for i in 1 2 3 4 5 6; do
  "$B/nvr_client_screens_multimonitor_test.exe" --gtest_repeat=5 > "$OUT/mm$i.log" 2>&1 &
  "$B/nvr_client_monitors_test.exe" --gtest_repeat=5 > "$OUT/mo$i.log" 2>&1 &
done
wait
grep -h "\[  FAILED  \]\|Failure" "$OUT"/*.log | sort | uniq -c
grep -c "PASSED" "$OUT"/*.log
