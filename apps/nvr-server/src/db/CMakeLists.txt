# nvr.db — SQLite 연결 · 마이그레이션 · oplog · 저장소(계약 5)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# migrations/NNNN_<slug>.sql 을 실행 파일에 넣는다 — 바이트 배열로 적어 MSVC 문자열 리터럴 길이 제한(약 16 KiB)을
# 피한다. SQL 을 고치거나 파일을 더하면 CMake 가 다시 구성되며 내용이 바뀐 경우에만 생성 파일을 다시 쓴다.
file(GLOB _nvr_migrations CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/migrations/*.sql)
list(SORT _nvr_migrations)
set(_arrays "")
set(_entries "")
foreach(f IN LISTS _nvr_migrations)
  get_filename_component(_name ${f} NAME_WE)
  if(NOT _name MATCHES "^([0-9]+)_[a-z0-9_]+$")
    message(FATAL_ERROR "마이그레이션 파일 이름은 NNNN_<slug>.sql 이어야 한다: ${f}")
  endif()
  # 앞의 0 을 떼어 C++ 8진 리터럴이 되지 않게 한다.
  string(REGEX REPLACE "^0+" "" _id "${CMAKE_MATCH_1}")
  if(_id STREQUAL "")
    message(FATAL_ERROR "마이그레이션 번호는 1 이상이어야 한다: ${f}")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${f})
  file(READ ${f} _hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hex "${_hex}")
  string(APPEND _arrays "const unsigned char kSql${_id}[] = {${_hex}0};\n")
  string(APPEND _entries "      {${_id}, \"${_name}\", sql(kSql${_id})},\n")
endforeach()
set(NVR_MIGRATIONS_CPP "// 생성 파일 — apps/nvr-server/src/db/CMakeLists.txt 가 migrations/*.sql 로 만든다. 고치지 않는다.
#include \"db/migrate.h\"

#include <cstddef>

namespace nvr::server::db {
namespace {
template <std::size_t N>
std::string_view sql(const unsigned char (&a)[N]) {
  return {reinterpret_cast<const char*>(a), N - 1};
}
${_arrays}}  // namespace

std::span<const Migration> builtinMigrations() {
  static const Migration kMigrations[] = {
${_entries}  };
  return kMigrations;
}

}  // namespace nvr::server::db
")
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/migrations_gen.cpp CONTENT "@NVR_MIGRATIONS_CPP@" @ONLY)

nvr_server_module(db
  SOURCES ${CMAKE_CURRENT_BINARY_DIR}/migrations_gen.cpp
  DEPS nvrcore nlohmann_json::nlohmann_json unofficial::sqlite3::sqlite3)
