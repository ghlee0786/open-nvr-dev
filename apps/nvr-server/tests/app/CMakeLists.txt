# 서버 조립 · 운영 명령 시험 — nvrsrv_app 을 링크해 프로세스 안에서 부른다. 폴더의 *_test.cpp(*_win_test.cpp ·
# *_linux_test.cpp 는 그 플랫폼만)를 모은다 — 시험 파일을 더할 때 이 파일을 고치지 않는다.
# 실행 파일을 자식 프로세스로 부르는 시험은 NVR_SERVER_EXE 를 쓴다.
nvr_server_test(nvr_server_app_test DEPS nvrsrv_app)
target_compile_definitions(nvr_server_app_test PRIVATE NVR_SERVER_EXE="$<TARGET_FILE:nvr-server>")
add_dependencies(nvr_server_app_test nvr-server)
