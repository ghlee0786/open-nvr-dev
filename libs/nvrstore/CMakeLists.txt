# nvrstore — .nvb 블록 파일 · 복구 스캔 · recindex.db · 키 계층(PRD R2 · R1.5, 계약 4)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

add_library(nvrstore STATIC
  src/block.cpp
  src/recovery.cpp
  src/recindex.cpp
  src/keys.cpp
)
target_include_directories(nvrstore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nvrstore PUBLIC kcrypto nvrcore unofficial::sqlite3::sqlite3)
target_compile_features(nvrstore PUBLIC cxx_std_20)

if(NVR_BUILD_TESTS)
  add_subdirectory(tests)
endif()
