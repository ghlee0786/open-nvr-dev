#!/bin/bash
# GCC 문법 검사(Linux 빌드 대용) — docker run gcc:14 안에서 /src 기준으로 돈다.
cd /src
INC="-Iapps/nvr-server/src -Iapps/nvr-server/tests -Iapps/nvr-server/tests/integration -Ibuild/check/vcpkg_installed/x64-windows/include"
for d in libs/*/include; do INC="$INC -I$d"; done
for d in $(find build/check -maxdepth 3 -type d -name generated -o -maxdepth 3 -type d -name include | grep -v vcpkg); do INC="$INC -I$d"; done
DEF="-DNVR_SOURCE_DIR=\"/src\" -DNVR_SERVER_EXE=\"/x\" -DASIO_STANDALONE -DSQLITE_API= -DCPPHTTPLIB_OPENSSL_SUPPORT"
rc=0
for f in apps/nvr-server/src/app/*.cpp apps/nvr-server/src/api/routes_system.cpp apps/nvr-server/tests/app/*_test.cpp \
         apps/nvr-server/tests/integration/{node_keys,test_mode}_test.cpp apps/nvr-server/tests/integration/server_env.cpp \
         tests/edition/edition_server_test.cpp; do
  case "$f" in *_win.cpp|*_win_test.cpp) continue;; esac
  for dev in "" "-DNVR_INSECURE_DEV=1"; do
    if ! g++ -std=c++20 -fsyntax-only -Wall -Wextra -Wpedantic $dev $INC $DEF "$f" 2> /tmp/err.txt; then rc=1; echo "== $f $dev"; head -20 /tmp/err.txt; 
    else grep -E "warning" /tmp/err.txt | grep -v "deprecated\|missing-field-initializers" | sed "s|^|WARN |" | head -5; fi
  done
done
echo "gcc rc=$rc"
