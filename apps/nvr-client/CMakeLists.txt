# nvr-client — Qt 6.8 Widgets 클라이언트(계약 1).
# 카드는 src/<영역>/ 에 .cpp/.h 를, tests/<영역>/ 에 *_test.cpp 를 더하기만 한다 — 이 파일은 고치지 않는다.
# 모든 목록은 CONFIGURE_DEPENDS 로 모으므로 새 파일 · 폴더는 다음 빌드 때 다시 구성되며 들어간다.
if(NOT NVR_BUILD_CLIENT)
  return()
endif()

# Qt · FFmpeg 가 없는 PC 에서도 서버 쪽은 구성 · 빌드되어야 하므로 실패 대신 건너뛴다.
find_package(Qt6 6.8 COMPONENTS Core Gui Widgets Network OpenGL OpenGLWidgets Svg Test QUIET)
if(NOT Qt6_FOUND)
  message(STATUS "nvr-client: Qt 6.8(Core Gui Widgets Network OpenGL OpenGLWidgets Svg Test)을 찾지 못해 건너뜀")
  set(NVR_BUILD_CLIENT OFF CACHE BOOL "" FORCE)
  return()
endif()
nvr_import_ffmpeg()
if(NOT TARGET FFmpeg::avcodec)
  message(STATUS "nvr-client: FFmpeg 를 찾지 못해 건너뜀(NVR_DEPS=\"${NVR_DEPS}\")")
  set(NVR_BUILD_CLIENT OFF CACHE BOOL "" FORCE)
  return()
endif()

set(CMAKE_AUTOMOC ON)
set(NVR_CLIENT_DIR ${CMAKE_CURRENT_SOURCE_DIR})

# nvrcli = src/** 전부(main.cpp 제외). 헤더도 넣어야 AUTOMOC 가 Q_OBJECT 헤더를 찾는다.
file(GLOB_RECURSE _nvrcli_sources CONFIGURE_DEPENDS ${NVR_CLIENT_DIR}/src/*.cpp ${NVR_CLIENT_DIR}/src/*.h)
list(REMOVE_ITEM _nvrcli_sources ${NVR_CLIENT_DIR}/src/app/main.cpp)
# 플랫폼별 구현은 파일 이름 끝(*_win.cpp · *_linux.cpp)으로 가른다 — 다른 플랫폼 것은 뺀다.
if(WIN32)
  list(FILTER _nvrcli_sources EXCLUDE REGEX "_linux\\.cpp$")
else()
  list(FILTER _nvrcli_sources EXCLUDE REGEX "_win\\.cpp$")
endif()
# 앱 내장 시험 드라이버(src/e2e) — e2e 프리셋에서만 nvr-client 에 들어간다(꺼진 빌드에는 코드 · 포트가 없다).
# 드라이버 시험(tests/e2e_driver)은 옵션과 상관없이 이 소스를 직접 컴파일해 늘 돈다.
option(NVR_E2E_DRIVER "nvr-client 에 시험 드라이버(--e2e-port)를 넣는다 — scripts/e2e.ps1 전용" OFF)
set(_e2e_sources ${_nvrcli_sources})
list(FILTER _e2e_sources INCLUDE REGEX "/src/e2e/")
list(FILTER _nvrcli_sources EXCLUDE REGEX "/src/e2e/")
add_library(nvrcli STATIC ${_nvrcli_sources})
target_include_directories(nvrcli PUBLIC ${NVR_CLIENT_DIR}/src)
target_link_libraries(nvrcli PUBLIC
  nvrcore
  nvrintegrity  # 시동 자체시험 — 자기 패키지 매니페스트(R21.7 · R21.8)
  nvr_buildinfo  # 도움말 › 정보의 제품 버전 · 빌드 번호
  Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Svg
  FFmpeg::avcodec FFmpeg::avformat FFmpeg::avutil FFmpeg::swscale)
if(WIN32)
  # 이 PC 리소스(PDH) · GPU(DXGI/D3D11) · D3D11VA 디코딩
  target_link_libraries(nvrcli PUBLIC pdh dxgi d3d11 dxguid)
endif()

# 리소스: 상태 · 도구 아이콘(Phosphor SVG — res/icons) · 창 아이콘(assets/icons/client 의 hicolor PNG).
# 정적 라이브러리에 붙여도 Qt 6 의 qt_add_resources 가 오브젝트 라이브러리로 링크해 초기화까지 해 준다.
file(GLOB _nvrcli_icons CONFIGURE_DEPENDS ${NVR_CLIENT_DIR}/res/icons/*.svg)
qt_add_resources(nvrcli nvrcli_icons PREFIX "/icons" BASE ${NVR_CLIENT_DIR}/res/icons FILES ${_nvrcli_icons})
set(_app_icon_dir ${CMAKE_SOURCE_DIR}/assets/icons/client)
set(_app_icons)
foreach(px 16 32 48 64 128 256)
  set(_png ${_app_icon_dir}/hicolor/${px}x${px}/apps/open-nvr-client.png)
  set_source_files_properties(${_png} PROPERTIES QT_RESOURCE_ALIAS open-nvr-client-${px}.png)
  list(APPEND _app_icons ${_png})
endforeach()
qt_add_resources(nvrcli nvrcli_app_icon PREFIX "/app" FILES ${_app_icons})

add_executable(nvr-client WIN32 ${NVR_CLIENT_DIR}/src/app/main.cpp)
target_link_libraries(nvr-client PRIVATE nvrcli)
if(WIN32)
  set(NVR_CLIENT_ICO ${_app_icon_dir}/nvr-client.ico)
  configure_file(${NVR_CLIENT_DIR}/res/nvr-client.rc.in ${CMAKE_CURRENT_BINARY_DIR}/nvr-client.rc @ONLY)
  target_sources(nvr-client PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/nvr-client.rc)
endif()
if(NVR_E2E_DRIVER)
  target_sources(nvr-client PRIVATE ${_e2e_sources})
  target_link_libraries(nvr-client PRIVATE Qt6::Test)
  target_compile_definitions(nvr-client PRIVATE NVR_E2E_DRIVER=1)
endif()

if(NVR_BUILD_TESTS)
  # nvr_test_support 는 apps/nvr-server/tests/support 가 뒤에 정의한다 — 이름으로 링크하면 생성 단계에서 풀린다.
  file(GLOB _support_sources CONFIGURE_DEPENDS ${NVR_CLIENT_DIR}/tests/support/*.cpp ${NVR_CLIENT_DIR}/tests/support/*.h)
  list(REMOVE_ITEM _support_sources ${NVR_CLIENT_DIR}/tests/support/qt_gtest_main.cpp)
  add_library(nvrcli_test_support STATIC ${_support_sources})
  target_include_directories(nvrcli_test_support PUBLIC ${NVR_CLIENT_DIR}/tests)
  # 가짜 서버는 TLS 로 듣는다(tests/support/test_tls.cpp) — 인증서는 libs/nvrtls 의 시험용 PKI 로 실행 때 만든다.
  target_link_libraries(nvrcli_test_support PUBLIC nvrcli Qt6::Test GTest::gtest nvr_test_support PRIVATE nvrtls_testing)
  target_compile_definitions(nvrcli_test_support PUBLIC NVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

  # tests/<dir>(support 제외)마다 *.cpp 가 있으면 nvr_client_<dir>_test.
  # 빈 폴더도 glob 을 등록해 두어야 나중에 .cpp 가 생겼을 때 다시 구성된다.
  file(GLOB _test_dirs LIST_DIRECTORIES true CONFIGURE_DEPENDS ${NVR_CLIENT_DIR}/tests/*)
  list(SORT _test_dirs)
  foreach(dir IN LISTS _test_dirs)
    get_filename_component(name ${dir} NAME)
    if(NOT IS_DIRECTORY ${dir} OR name STREQUAL "support")
      continue()
    endif()
    file(GLOB _test_sources CONFIGURE_DEPENDS ${dir}/*.cpp ${dir}/*.h)
    set(_test_cpp ${_test_sources})
    list(FILTER _test_cpp INCLUDE REGEX "\\.cpp$")
    if(NOT _test_cpp)
      continue()
    endif()
    set(target nvr_client_${name}_test)
    add_executable(${target} ${_test_sources} ${NVR_CLIENT_DIR}/tests/support/qt_gtest_main.cpp)
    target_link_libraries(${target} PRIVATE nvrcli_test_support)
    # 종단 시험(e2e · e2e_driver)은 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1
    set(_labels)
    if(name MATCHES "^e2e")
      set(_labels LABELS net)
    endif()
    gtest_discover_tests(${target} DISCOVERY_MODE PRE_TEST
      PROPERTIES TIMEOUT 300 ENVIRONMENT QT_QPA_PLATFORM=offscreen ${_labels})
  endforeach()
  # TLS 시험(tests/net/tls_test.cpp)은 시험 인증서를 libs/nvrtls 의 시험용 PKI 로 실행 때 만든다 — 개인 키를 저장소에 두지 않는다.
  if(TARGET nvr_client_net_test)
    target_link_libraries(nvr_client_net_test PRIVATE nvrtls_testing)
  endif()
  if(TARGET nvr_client_e2e_driver_test)
    target_sources(nvr_client_e2e_driver_test PRIVATE ${_e2e_sources})
  endif()

  # 실서버 종단 시험(tests/e2e) — 실제 nvr-server 프로세스를 띄우는 서버 통합 시험의 도구(ServerProcess)를 함께 쓴다.
  # nvr-server 대상은 뒤에 정의되지만 생성식 · add_dependencies 는 생성 단계에서 풀린다.
  if(TARGET nvr_client_e2e_test)
    find_package(asio CONFIG REQUIRED)
    find_package(httplib CONFIG REQUIRED)
    set(_itest_dir ${CMAKE_SOURCE_DIR}/apps/nvr-server/tests/integration)
    target_sources(nvr_client_e2e_test PRIVATE ${_itest_dir}/server_env.cpp)
    target_include_directories(nvr_client_e2e_test PRIVATE ${_itest_dir})
    target_link_libraries(nvr_client_e2e_test PRIVATE httplib::httplib asio::asio)
    if(WIN32)
      target_link_libraries(nvr_client_e2e_test PRIVATE iphlpapi)  # server_env.cpp listeningPorts(GetExtendedTcpTable)
    endif()
    target_compile_definitions(nvr_client_e2e_test PRIVATE NVR_SERVER_EXE="$<TARGET_FILE:nvr-server>")
    add_dependencies(nvr_client_e2e_test nvr-server)
  endif()
endif()
