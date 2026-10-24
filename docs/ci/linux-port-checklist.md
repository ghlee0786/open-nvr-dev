# Linux 이식 점검표 — 첫 Linux CI 전에 미리 찾은 문제

## 머리말

- **목적**: 첫 Linux CI(ubuntu-24.04 · GCC 13 · Ninja · vcpkg `x64-linux` · Qt 6.8.3 `gcc_64` · FFmpeg 8.1 BtbN linux64 lgpl shared · mediamtx linux_amd64)에서 드러날 컴파일 · 링크 · 실행 · 시험 문제를 미리 목록으로 만든다.
- **고치지 않고 목록만 적는다.** 소스 담당 작업이 이 표를 보고 고친다. 이 문서를 쓰면서 소스는 한 줄도 바꾸지 않았다.
- **기준 커밋**: `6da032b` (`git rev-parse --short HEAD`)
- **범위**: `git ls-files` 기준, `.harness/` · `harness/` 는 뺐다. C++ 소스 189개(`apps/` · `libs/` · `tests/` 의 `*.cpp` · `*.h` · `*.hpp`. `libs/kcrypto/tools` · `libs/kcrypto/bench` 도 포함하고, 최상위 `tools/` 폴더는 없다)와 CMake 파일 39개(`CMakeLists.txt` · `*.cmake`).
  `scripts/check.ps1` 은 PowerShell 이라 범위 밖이다.
- **점검 방법**
  1. 검색(ripgrep · grep): `_WIN32|_MSC_VER|windows\.h|winsock|ws2tcpip|iphlpapi|pdh\.h|Pdh[A-Z]|dxgi|d3d11|JobObject|CreateProcess|HANDLE|GetModuleFileName|_wgetenv|_wfopen|_wsystem|_popen|_fileno|_isatty|_setmode|_stricmp|_snprintf|localtime_s|gmtime_s|strcpy_s|…_s\(|SecureZeroMemory|BCrypt|CryptGenRandom|RtlGenRandom|SetConsole|WSAStartup|WSA[A-Z]|closesocket|SOCKET|MAX_PATH|wstring|wchar_t|__declspec|#pragma (comment|warning)|__forceinline|__int64|intrin\.h|_BitScan|__cpuid|_byteswap|__assume|_In_|_Out_|DWORD|TCHAR|Sleep\(` 등.
  2. 경로 · 확장자: `"X:\` 꼴의 드라이브 문자, `\\`, `.exe` · `.dll` · `.lib` · `.so`, `NUL` · `/dev/null` · `ComSpec`.
  3. LP64 차이: `long` · `long long` · `stoll` · `%lld` · `LL` 접미사 · `std::min/max/clamp` 의 인자 타입.
  4. CMake: `if(MSVC)` · `if(WIN32)` 로 감쌌는지, `/W4` 같은 MSVC 옵션, Windows 라이브러리, `TARGET_RUNTIME_DLLS` · `copy_if_different`, `Threads` · `dl`, RPATH.
  5. 스크립트 점검(임시 폴더에서 돌렸고 저장소에 남기지 않았다)
     - `#include "…"` · `<…>` 의 대소문자를 추적 중인 파일 이름과 비교했다.
     - 시험이 읽는 데이터 파일 이름(`onvif/data/**`)을 실제 파일과 비교했다.
     - 표준 헤더 직접 포함 여부: 기호를 쓰는 파일과 그 파일이 포함하는 저장소 헤더 전체에서, 그 기호의 헤더(`<cstdint>` · `<cstring>` · `<algorithm>` · `<stdexcept>` 등 25종)를 포함하는지 보았다.
     - `git ls-files --eol`
  6. 걸린 곳은 모두 직접 열어 줄 번호를 확인했다. 표의 `파일:줄` 은 확인한 것만 적었다.
- `cmake/NvrDeps.cmake`(Qt `gcc_64` · FFmpeg `lib*.so` 가져오기)는 CI 작업이 따로 고치고 있다. 이 표에서는 **"CI 작업에서 처리"** 라고만 적는다.
- 표기: **[추측]** 은 코드만 읽고 짐작한 것이고 Linux 에서 실제로 돌려 확인하지 않았다.

## 요약

| 범주 | 건수(문제 / 확인만) | 심각도 |
|---|---|---|
| 1. Windows 전용 API · 헤더 | 0 / 13개 파일 | — (모두 `#ifdef _WIN32` + 정상 `#else`) |
| 2. MSVC 전용 확장 | 0 / 5 | — (모두 `_MSC_VER` · `_WIN32` · `if(MSVC)` 로 감쌈) |
| 3. GCC · LP64 에서 깨지는 코드 | 1 / 0 | **컴파일 실패** |
| 4. 표준 헤더 간접 포함 | 9 / 0 | 동작 차이(경고) — 지금은 컴파일됨, 낮음 |
| 5. 경로 · 대소문자 · CRLF | 0 / 4 | — |
| 6. CMake | 3 / 3 | 실행 · 시험 실패 1(공유 라이브러리 경로, CI 작업에서 처리) · 동작 차이 2 |
| 7. 시험 코드의 Windows 가정 | 5 / 2 | **실행 · 시험 실패 1** · 실행 · 시험 실패 가능 1[추측] · 동작 차이 3 |
| 8. 제품 코드의 동작 차이 | 5 / 2 | 동작 차이(경고) |

정리하면 다음과 같다.
- 확실한 **컴파일 실패**는 1건이다(`database.cpp:440`).
- 확실한 **시험 실패**는 1건이다(`Process.BadExecutableThrows`).
- **링크 실패**는 찾지 못했다. Windows 라이브러리(`bcrypt`)는 `if(WIN32)` 안에 있고, `dl` 은 `CMAKE_DL_LIBS` 로 걸려 있다.
- `windows.h` 를 포함하는 곳은 모두 `#ifdef _WIN32` 로 감쌌고 `#else` 쪽이 실제로 구현되어 있다. `#else` 가 없어서 Linux 에서 컴파일 오류가 나는 곳은 **없다**.

## 1. Windows 전용 API · 헤더 (`#ifdef _WIN32` 로 갈라진 곳)

`#else` 쪽이 비었거나 `throw` · TODO 인 곳은 없었다. 아래는 모두 "갈라짐 — 확인만"이다.

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| `apps/nvr-export/src/main.cpp:121-130` | `_wgetenv(L"NVR_KEK_PASSPHRASE")` → UTF-8 | 갈라짐 — 확인만(`std::getenv`) |
| `apps/nvr-export/src/main.cpp:392-401` | `wmain(int, wchar_t**)` | 갈라짐 — 확인만(`main(int, char**)`) |
| `apps/nvr-server/src/app/main.cpp:10-21, 38-55, 62-69, 107-110` | `windows.h`, `GetStdHandle` · `SetConsoleMode`(에코 끄기), `_wgetenv`, `SetConsoleCtrlHandler` | 갈라짐 — 확인만(`termios` · `tcsetattr`, `getenv`, 마지막 것은 Windows 에만 있음) |
| `apps/nvr-server/tests/support/process.cpp:8-19, 23-192, 194-277` | `CreateProcessW` + Job 객체(`CreateJobObjectW` · `AssignProcessToJobObject` · `TerminateJobObject`), `HANDLE` · `DWORD` · `wstring`, `_wcsnicmp` | 갈라짐. POSIX 는 `fork` · `execve` · `setpgid` · `prctl(PR_SET_PDEATHSIG)`. **동작 차이는 7절 참고** |
| `apps/nvr-server/tests/support/test_support.cpp:20-22, 31-35, 87-97, 101-108` | `windows.h`, `kExeSuffix=".exe"`, `GetModuleFileNameW` · `MAX_PATH`, `_wgetenv(L"NVR_DEPS")` | 갈라짐 — 확인만(`""`, `/proc/self/exe`, `getenv`) |
| `apps/nvr-server/tests/support/test_support_test.cpp:14-20, 36-41, 56-61, 64-78, 80-86` | `windows.h`, `_putenv_s`, `GetCurrentProcessId`, `OpenProcess` · `WaitForSingleObject`, `ComSpec` · `cmd.exe` | 갈라짐 — 확인만(`setenv` · `unsetenv`, `getpid`, `kill(pid,0)`, `/bin/sh -c`) |
| `libs/kcrypto/include/kcrypto/kcrypto.h:13-21` | `__declspec(dllexport/dllimport)` | 갈라짐 — 확인만(`__attribute__((visibility("default")))`) |
| `libs/kcrypto/src/entropy.cpp:8-14, 63-82` | `BCryptGenRandom` | 갈라짐 — 확인만(`getrandom`, glibc 2.25 이상 · EINTR 재시도 있음) |
| `libs/kcrypto/src/integrity.cpp:11-15, 22-41` | `GetModuleHandleExW` · `GetModuleFileNameW` · `MAX_PATH` | 갈라짐 — 확인만(`dladdr`). 8절의 심볼 끼어들기 참고 |
| `libs/kcrypto/src/ghash.cpp:5-16, 26-33` | `intrin.h` · `__cpuid` | 갈라짐 — 확인만(`cpuid.h` · `__get_cpuid`, `__attribute__((target("pclmul,ssse3")))`) |
| `libs/kcrypto/tests/test_integrity.cpp:12-16, 23-35, 45-51, 58-62` | `GetModuleHandleExW` · `LoadLibraryW` · `GetProcAddress` · `FreeLibrary` | 갈라짐(`dladdr` · `dlopen` · `dlsym` · `dlclose`). 7절의 PIE 의존 참고 |
| `libs/nvrstore/src/block.cpp:14-21, 124-129, 136-140` | `io.h` · `windows.h`, `_fseeki64`, `_wfopen`, `FlushFileBuffers(_get_osfhandle(_fileno(f)))` | 갈라짐 — 확인만(`fseeko`, `fopen`, `fdatasync(fileno(f))`) |
| `apps/nvr-server/src/rtsp/rtsp_client.cpp:704-706` | Windows 의 UDP ICMP 도달 불가(`connection_reset` · `connection_refused`)를 무시 | 이식 가능한 코드 — 확인만. Linux 의 연결 안 한 UDP 소켓에는 이 오류가 오지 않는다 |

검색했지만 **0건**이었던 것: `winsock2` · `ws2tcpip` · `iphlpapi` · PDH · DXGI · D3D11 · `_wsystem` · `_popen` · `_isatty` · `_setmode` · `_stricmp` · `_snprintf` · `localtime_s` · `gmtime_s` · `strcpy_s` 류 · `SecureZeroMemory`(주석 1곳뿐; `secure_zero.cpp` 는 volatile 쓰기를 쓰고 모든 플랫폼이 같은 코드다) · `CryptGenRandom` · `RtlGenRandom` · `SetConsoleOutputCP` · `WSAStartup` · `closesocket` · `SOCKET`. 소켓은 모두 asio · cpp-httplib 를 쓴다.

## 2. MSVC 전용 확장

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| `CMakeLists.txt:14-19` | `/W4 /permissive- /utf-8 /Zc:__cplusplus /MP`, `_WIN32_WINNT` · `NOMINMAX` · `_CRT_SECURE_NO_WARNINGS` | 갈라짐 — `if(MSVC)` 안에 있다. `else()` 는 `-Wall -Wextra -Wpedantic` |
| `apps/nvr-export/src/main.cpp:38-48`, `apps/nvr-export/tests/export_test.cpp:23-31` | `#pragma warning(push, 0)` · `pop`(FFmpeg 헤더 경고 끄기) | 갈라짐 — `#ifdef _MSC_VER`. GCC 에서 끄려면 `#pragma GCC diagnostic` 이나 FFmpeg include 를 `SYSTEM` 으로 둔다(선택) |
| `libs/kcrypto/include/kcrypto/kcrypto.h:15,17` | `__declspec` | 갈라짐 — 1절 |
| `libs/kcrypto/src/ghash.cpp:8-10, 26-29` | `intrin.h` · `__cpuid` | 갈라짐 — 1절 |
| `libs/kcrypto/src/lea.cpp:8` | `emmintrin.h`(SSE2)를 조건 없이 포함 | x86-64 에서는 기본 명령이라 CI 에는 문제없다. ARM64 로 빌드할 때만 깨진다(이번 범위 밖) |

`#pragma comment(lib…)` · `__forceinline` · `__int64` · `__assume` · `_BitScanForward` · `_byteswap_*` · SAL 주석은 0건이다.

## 3. GCC · LP64 에서 깨지는 코드

Windows(LLP64)에서는 `int64_t` 가 `long long` 이지만, Linux(LP64)에서는 `long` 이다. 그래서 `int64_t` 와 `long long` 을 섞어 템플릿 인자를 추론하면 GCC 에서만 실패한다.

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| `apps/nvr-server/src/db/database.cpp:438-440` | `int64_t s` 와 `std::max(s, base.empty() ? int64_t{0} : std::stoll(base))` → 두 인자가 `long` · `long long` 이라 `std::max<T>` 추론이 충돌한다. **GCC 컴파일 오류**이고 `nvrsrv_db` 를 쓰는 서버 대상 거의 전부가 빌드되지 않는다 | `std::max<int64_t>(…)` 로 쓰거나 `static_cast<int64_t>(std::stoll(base))` 로 맞춘다 |

같은 꼴의 다른 후보(`std::min/max/clamp` + `stoll` · `LL` · `sqlite3_column_int64`)도 모두 보았고 문제가 없었다.
- `core_routes.cpp:512-514` 는 람다가 `long long` 을 돌려주고 `std::clamp<int64_t>` 로 명시한다.
- `recindex.cpp:90` 의 `i64()` 는 `int64_t` 를 돌려준다.
- `e2e_test.cpp:35` 는 같은 폭이라 좁히기 변환이 아니다.

검색에 걸리지 않은 곳이 더 있을 수 있으니 첫 빌드 로그에서 `no matching function for call to 'max(long int&, long long int)'` 같은 꼴을 찾는다.

## 4. 표준 헤더 간접 포함

GCC 13 의 libstdc++ 는 `<string>` · `<vector>` 같은 헤더가 `<cstdint>` 를 더는 끌어오지 않는다. 그래서 `uint8_t` · `int64_t` 를 쓰는 파일을 모두 보았는데, `<cstdint>` · `<stdint.h>` 를 직접 포함하거나 저장소 헤더를 거쳐 포함하고 있었다. 빠진 곳은 0이다.

아래 9곳은 표준 헤더를 직접 포함하지 않는다. 대신 nlohmann/json · gtest · cpp-httplib 같은 큰 헤더가 그 헤더를 포함하는 데 기대고 있다. 지금은 컴파일되며 낮은 위험(참고)이다.

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| `apps/nvr-server/src/api/core_routes.cpp:76` | `std::runtime_error` — `<stdexcept>` 없음 | `#include <stdexcept>` 를 더한다(권장) |
| `apps/nvr-server/src/playback/routes.cpp:174` | `std::invalid_argument` — `<stdexcept>` 없음 | 같음 |
| `apps/nvr-server/tests/db/database_test.cpp:66` | `std::runtime_error` | 같음 |
| `apps/nvr-server/tests/support/test_support_test.cpp:128` | `std::runtime_error` | 같음 |
| `apps/nvr-server/tests/api/api_test.cpp:32` | `std::equal` — `<algorithm>` 없음 | `#include <algorithm>` |
| `apps/nvr-server/tests/onvif/probe_test.cpp:124` | `std::equal` | 같음 |
| `apps/nvr-server/tests/rtsp/rtsp_message_test.cpp:74` | `std::equal`(gtest 에만 기댄다) | 같음 |
| `apps/nvr-server/tests/db/repos_test.cpp:102` | `std::sort` | 같음 |
| `apps/nvr-server/tests/playback/playback_test.cpp:64` | `std::any_of` | 같음 |

`-Wall -Wextra -Wpedantic` 은 켜져 있지만 `-Werror` 는 없다. 그래서 경고(쓰지 않는 인자, 부호 비교, `[[noreturn]]` 이 없는 `fail()` 뒤의 `-Wreturn-type` 등)가 많이 나와도 실패하지는 않는다.

- `integrity.cpp:39` · `test_integrity.cpp:33` 의 `reinterpret_cast<void*>(&함수)` 는 조건부 지원이다. GCC 는 허용하고 경고만 낼 수 있다(참고).
- `char8_t` · `u8"…"` · `std::u8string` 변환(`main.cpp:59-63`, `record/paths.h:9-13`, `test_support.cpp:53,62-65`, `test_support_test.cpp:126,196`)은 C++20 표준이라 GCC 13 에서 문제없다.

## 5. 경로 · 대소문자 · CRLF

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| (전체) `#include` 대소문자 | 스크립트로 대조한 결과 불일치 0, 역슬래시 경로 0 | 확인만 |
| (전체) 시험 데이터 이름 | `parsers_test` · `discovery_test` 등이 읽는 `onvif/data/**` 이름이 실제 파일과 모두 맞는다 | 확인만 |
| (전체) 줄바꿈 | `git ls-files --eol` 로 보면 색인은 전부 `i/lf` 이고(`.gitattributes` 없음), Windows 작업 트리만 `core.autocrlf` 로 CRLF 다. Linux 체크아웃은 LF 다. `libs/kcrypto/tests/cavp/run_cavp.cmake:10-11` 이 `\r\n` 을 맞춘 뒤 비교한다 | 확인만 |
| `libs/kcrypto/tools/kcrypto_cavp.cpp:295` | `find_last_of("/\\")` — 파일 이름에서 알고리즘을 짐작한다 | Linux 에서도 동작한다(`\` 가 든 파일 이름만 다르게 자른다). 확인만 |

하드코딩된 드라이브 문자 · `.dll` · `.lib` 는 `cmake/NvrDeps.cmake` 의 `WIN32` 쪽(CI 작업에서 처리)과 `test_support_test.cpp:81`(`_WIN32` 안) 말고는 없다.

## 6. CMake

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| `cmake/NvrDeps.cmake` | Qt `gcc_64` · FFmpeg `lib*.so` 가져오기 | **CI 작업에서 처리** |
| `cmake/NvrDeps.cmake:55-58` 의 주석 가정 | "빌드 트리 RPATH 로 avformat → avcodec → swresample 같은 간접 의존도 찾는다". 그런데 Ubuntu 의 ld 는 기본이 `--enable-new-dtags` 라서 CMake 의 `-rpath` 가 `DT_RUNPATH` 로 들어간다. `DT_RUNPATH` 는 실행 파일의 **직접** 의존에만 쓰이고, `libavcodec` → `libswresample` 같은 간접 의존 찾기에는 쓰이지 않는다. **확인함**: 고정한 BtbN 빌드의 `lib/libav*.so.*` 에는 RPATH · RUNPATH 가 없다(`libavcodec.so.62` 는 `libswresample.so.6` 을 NEEDED 로 가진다 — ELF 동적 구역을 직접 읽어 봤다). 그래서 `LD_LIBRARY_PATH` 없이는 `nvr-export` · `nvr_export_test` 가 `libswresample.so.6` 을 못 찾아 뜨지 않는다. 링크(`ld`)는 `-rpath` 폴더로 간접 의존을 찾으므로 빌드는 된다. `bin/ffmpeg` 는 RPATH `$ORIGIN/../lib` 가 있어 혼자 돈다 | **CI 작업에서 처리**(`scripts/check.sh` 가 `LD_LIBRARY_PATH` 에 `<deps>/ffmpeg/lib` 를 넣는다). `LD_LIBRARY_PATH` 없이도 돌게 하려면 `-Wl,--disable-new-dtags`(DT_RPATH 는 간접 의존에도 쓰인다)를 걸거나 `FFmpeg::avcodec` 의 `INTERFACE_LINK_LIBRARIES` 에 `FFmpeg::swresample` 를 더해 직접 의존으로 만든다 |
| `apps/nvr-export/tests/CMakeLists.txt:9`, `apps/nvr-server/CMakeLists.txt:27`, `libs/*/tests/CMakeLists.txt` | `gtest_discover_tests(… DISCOVERY_MODE PRE_TEST)` — ctest 가 시험 실행 파일을 띄워 목록을 얻는다 | 라이브러리를 못 찾으면 그 실행 파일의 시험 전부가 "발견 실패"로 끝난다. ctest 단계에 `LD_LIBRARY_PATH`(FFmpeg `lib`)를 준다(CI 작업에서 처리). `libkcrypto.so` 는 `build/bin` 의 빌드 RPATH 로 찾는다 |
| `apps/nvr-export/CMakeLists.txt:13-16` | `copy_if_different $<TARGET_RUNTIME_DLLS:nvr-export> $<TARGET_FILE:FFmpeg::swresample> …` | DLL 이 없는 플랫폼에서는 `TARGET_RUNTIME_DLLS` 가 빈 목록이다. 남은 인자 `libswresample.so`(심볼릭 링크를 따라간 실제 내용)만 `bin/` 에 복사된다. 실행에 쓰이는 이름(SONAME `libswresample.so.N`)이 아니라 쓸모는 없지만 해는 없다. 깔끔하게 하려면 `if(WIN32)` 로 감싼다(동작 차이) |
| (병렬 작업 f-20261024-041346-92f1 이 넣는 중) `deps/ffmpeg.lock` · `cmake/NvrFFmpegLock.cmake` | `nvr_import_ffmpeg()` 가 lock 의 `bin/*.dll` · `lib/*.lib` sha256 을 확인한다. 그 lock 에는 Windows 파일만 있어, 들어오면 **Linux 구성이 "FFmpeg 고정 파일에 적힌 파일이 없다" 로 실패한다**(그 브랜치의 코드를 읽고 짐작 — main 에는 아직 없다) | lock 을 OS 별로 나누거나(예: `deps/ffmpeg-linux.lock` 에 `lib/libav*.so.*` 해시) `WIN32` 일 때만 확인한다. Linux 파일 해시는 `scripts/ci/deps.env` 의 tar.xz 로 계산할 수 있다 |
| `libs/kcrypto/CMakeLists.txt:53-57`, `libs/kcrypto/tests/CMakeLists.txt:16` | `bcrypt` 는 `if(WIN32)` 안에 있고, 그 밖에는 `${CMAKE_DL_LIBS}` | 갈라짐 — 확인만 |
| (전체) `Threads::Threads` | 저장소의 어느 대상도 `Threads::Threads` 를 직접 걸지 않는다(`std::thread` · `std::jthread` 를 쓰는데도) | ubuntu-24.04 는 glibc 2.39 라서 pthread 가 libc 안에 있다. vcpkg 의 asio · gtest · spdlog · sqlite3 설정도 `Threads` 를 끌어온다. 링크 실패는 없을 것으로 본다 **[추측]**. 안전하게 하려면 `nvrcore` 등에 `find_package(Threads)` + `Threads::Threads` 를 단다 |
| `libs/kcrypto/CMakeLists.txt:62-65` | 빌드 후 `kcrypto_integrity_gen` 이 `$<TARGET_FILE:kcrypto>.hmac`(= `build/bin/libkcrypto.so.hmac`)을 기록한다 | Linux 에서도 같다. 단 `cmake --install` 이 RPATH 를 고쳐 쓰거나 strip 하면 HMAC 이 어긋난다. 지금은 install 규칙이 없어 문제가 아니다(확인만) |

## 7. 시험 코드의 Windows 가정

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| `apps/nvr-server/tests/support/test_support_test.cpp:194-197` + `apps/nvr-server/tests/support/process.cpp:231-247` | `Process.BadExecutableThrows`: 없는 실행 파일이면 생성자가 `throw` 하기를 기대한다. POSIX 쪽은 `fork` 가 성공하고 자식의 `execve` 만 실패해 `_exit(127)` 하므로 **예외가 나지 않는다 → 시험 실패** | 부모에서 `access(exe, X_OK)` 로 먼저 확인한다. 아니면 `O_CLOEXEC` 파이프로 자식의 `execve` errno 를 부모에 돌려준다(또는 `posix_spawn`). 로그 파일을 열지 못한 경우(239줄)도 Windows 는 `throw` 하지만 POSIX 는 조용히 넘어간다 |
| `apps/nvr-server/tests/support/test_support.cpp:239-248`(인코더 순서 246-247), `235` | `pickEncoder`: H.264 는 `libx264 → libopenh264 → h264_mf`, H.265 는 `libx265 → hevc_mf → libkvazaar` 순서다. lgpl 빌드에는 `libx264` · `libx265`(GPL)가 없고 `*_mf`(Media Foundation)는 Windows 전용이다. 그래서 Linux 에서는 H.264 = `libopenh264`, H.265 = `libkvazaar` 만 남는다. 특히 `libkvazaar` 경로는 Windows 에서 거의 쓰이지 않던 길이다. **확인함**: 고정한 BtbN linux64 lgpl 빌드의 configure 에 `--enable-libopenh264` · `--enable-libkvazaar` 가 있고 `--enable-libx265` 는 없다(`libavcodec.so` 문자열로 확인). 그러니 Linux 에서는 H.264 = `libopenh264`, H.265 = `libkvazaar` 로 돈다. 남은 위험은 `libkvazaar` 가 시험이 주는 옵션(GOP · 프로필 · 지연 등)을 받아들이는지다 **[추측]** | 실패하면 `ffmpeg` 시험 로그(`Testing/Temporary/LastTest.log`)에서 kvazaar 옵션 오류를 본다 |
| `apps/nvr-server/tests/support/process.cpp:233-237` + `test_support_test.cpp:199-217` | `KillTerminatesProcessTree`: 주석은 "kill 이 손자까지 닿도록 새 프로세스 그룹"이라고 한다. 그런데 손자도 `Process` 로 띄우므로 `setpgid(0,0)` 으로 **자기 그룹**에 들어가고, `kill(-pid)` 은 손자에게 닿지 않는다. 손자는 `PR_SET_PDEATHSIG(SIGKILL)`(부모 스레드가 죽을 때)로만 끝난다. `processGone` 은 `kill(pid,0)==ESRCH` 를 보므로 좀비가 init 에 거둬져야 통과한다 | GitHub 러너(VM, systemd)에서는 통과할 것으로 본다 **[추측]**. 컨테이너(init 없음)에서 돌리면 실패할 수 있다(동작 차이) |
| `apps/nvr-server/tests/support/process.cpp:231-247`(Windows 쪽은 121-140) | Windows 는 상속 핸들을 stdin · stdout 둘로 제한한다(`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`). POSIX 쪽은 `close-on-exec` 이 아닌 부모의 fd(듣는 소켓 · SQLite · 로그 파일)를 자식(mediamtx · ffmpeg · nvr-server)이 그대로 물려받는다 | 자식이 끝날 때까지 부모가 닫은 포트 · 파일이 살아 있을 수 있다(동작 차이 **[추측]** — asio 소켓이 기본으로 `FD_CLOEXEC` 를 안 거는 것으로 안다). `execve` 앞에서 `close_range(3, ~0U, 0)` 을 부른다 |
| `libs/kcrypto/tests/test_integrity.cpp:22-36` | `dladdr(&kc_init)` 으로 올라온 `libkcrypto.so` 경로를 얻는다. 실행 파일이 PIE 가 아니면 `&kc_init` 이 실행 파일 안의 정규 PLT 를 가리켜 `dli_fname` 이 시험 실행 파일이 된다 | Ubuntu GCC 는 PIE 가 기본이고 CMake(CMP0083 NEW, `POSITION_INDEPENDENT_CODE` 미설정)는 `-no-pie` 를 붙이지 않는다. 통과할 것으로 본다 **[추측]**. 확인만 |
| `apps/nvr-server/tests/support/test_support.cpp:147-155`, `apps/nvr-server/tests/ingest/ingest_test.cpp:73` | "열린 파일은 지울 수 없다(Windows)" 대비 재시도 · 싱크 떼기 | Linux 는 열린 파일도 지운다. 해는 없다 — 확인만 |
| `apps/nvr-server/tests/support/test_support.cpp:117-123` | `mediamtx` · `ffmpeg/bin/ffmpeg`(접미사 없음)이 일반 파일인지만 본다 | 실행 권한(`+x`)이 없으면 `execve` 가 실패한다. 그런데 위의 `BadExecutableThrows` 와 같은 이유로 예외가 나지 않고 "60초 안에 준비되지 않았다"로 늦게 실패한다. **확인함**: 고정한 mediamtx · FFmpeg tar 안의 `mediamtx` · `bin/ffmpeg` 는 `-rwxr-xr-x` 이고 `setup-deps.sh` 는 `tar -xf` 로 권한을 그대로 푼다(CI 작업에서 처리) |

## 8. 제품 코드의 동작 차이(경고)

| 파일:줄 | 무엇 | Linux 대응 |
|---|---|---|
| `libs/kcrypto/src/module.cpp:172-202`(196), `357-373` | ELF 심볼 끼어들기: `-fPIC` 공유 라이브러리 안에서 내보낸(default visibility) `kc_*` 끼리 부르는 호출(`kc_init` → `kc_secure_zero`, `kc_aead_encrypt` · `kc_aead_decrypt` → `kc_aead_new` · `kc_aead_seal` · `kc_aead_open` · `kc_aead_free`)은 PLT 를 거친다. 그래서 먼저 올라온 같은 이름 심볼이나 `LD_PRELOAD` 로 바뀔 수 있다. Windows DLL 은 모듈 안에서 바로 묶인다. `test_integrity` 가 사본을 `RTLD_LOCAL` 로 올리면, 사본 안의 이런 호출은 원본 모듈로 간다(지금 시험하는 `init` · `state` · `lastError` 경로에서는 상태가 없는 `kc_secure_zero` 뿐이라 통과할 것으로 본다 **[추측]**) | KCMVP 모듈 경계 관점에서 `-Wl,-Bsymbolic`(또는 `-Bsymbolic-functions`) 을 걸거나, 내부 호출은 hidden 구현 함수로 돌린다 |
| `libs/nvrstore/src/keys.cpp:105-112` | `kek.bin` 을 `std::ofstream` 으로 써서 이름만 바꾼다 | Linux 에서는 umask 에 따라 `0644`(남도 읽음)로 생긴다. Windows 는 상속된 ACL 이다. `open(…, 0600)` 이나 `fs::permissions(owner_read\|owner_write)` 를 쓴다 |
| `apps/nvr-server/src/record/storage_manager.cpp:67-70, 80` | `fs::remove(…, ec)` 결과를 보지 않고 색인 행을 지운다 | Windows 는 재생 중 열린 파일 지우기가 실패해 파일이 고아로 남는다. Linux 는 지워진다(읽는 쪽은 닫을 때까지 계속 읽는다). Linux 쪽이 의도에 가깝다 — 동작 차이로만 적는다 |
| `apps/nvr-server/src/app/main.cpp:111-112` | `SIGINT` · `SIGTERM` 만 잡고 `SIGPIPE` 는 그대로 둔다 | asio(`MSG_NOSIGNAL`) · cpp-httplib(Linux 에서 `MSG_NOSIGNAL`)라서 끊긴 소켓에 쓸 때 죽지는 않을 것으로 본다 **[추측]**. 안전하게 하려면 POSIX 에서 `std::signal(SIGPIPE, SIG_IGN)` 을 건다 |
| `apps/nvr-server/src/rtsp/rtsp_client.cpp:334, 339, 414, 707` 등 | `ec.message()` 를 오류 문구에 넣는다 | Windows 는 시스템 지역화 문구(코드 페이지), Linux 는 영어 UTF-8 이다. 문구를 비교하는 시험은 없다 — 확인만 |
| `apps/nvr-server/src/media/media_server.cpp:497` | `reuse_address(true)` | Windows 의 `SO_REUSEADDR` 는 남이 쓰는 포트도 빼앗을 수 있고, Linux 는 TIME_WAIT 재사용만 허용한다. Linux 쪽이 안전하다 — 확인만 |

## 첫 Linux CI 에서 먼저 막힐 것(우선순위 순)

1. **구성(configure)**: `cmake/NvrDeps.cmake` 의 Qt `gcc_64` · FFmpeg `lib*.so` 가져오기 — **CI 작업에서 처리**. `deps/ffmpeg.lock` 이 main 에 들어오면 Linux 용 해시가 없어 구성이 멈춘다(6절).
2. **컴파일 실패**: `apps/nvr-server/src/db/database.cpp:440` 의 `std::max(int64_t, long long)`. `nvrsrv_db` 가 깨지면 그것에 기대는 서버 영역 · 시험 대상이 줄줄이 빌드되지 않는다. 빌드 로그에서 같은 꼴이 더 있는지 함께 본다.
3. **실행 시 공유 라이브러리 경로**: FFmpeg `.so` 의 간접 의존(BtbN `.so` 에 RUNPATH 가 없음을 확인했다)과 `gtest_discover_tests(PRE_TEST)`. ctest · 시험 단계에 `LD_LIBRARY_PATH` 가 빠지면 `nvr_export_test` 가 발견 단계에서 통째로 실패한다(CI 작업에서 처리).
4. **mediamtx · ffmpeg 실행 권한과 위치**: `<deps>/mediamtx/mediamtx` · `<deps>/ffmpeg/bin/ffmpeg` 에 `+x` 가 있어야 한다(압축 안에 있고 그대로 풀린다 — 확인함). 없으면 시험카메라 시험 전부가 60초 × 3번씩 기다린 뒤 실패한다.
5. **H.265 인코더**: BtbN lgpl linux64 에는 `libkvazaar` · `libopenh264` 가 들어 있다(확인함). Windows 에서 거의 안 쓰던 `libkvazaar` 경로가 시험 옵션을 받는지는 첫 실행에서 본다 **[추측]**.
6. **시험 실패**: `Process.BadExecutableThrows`(`test_support_test.cpp:194-197`). POSIX `Process` 생성자가 없는 실행 파일에도 예외를 내지 않는다.
7. **kcrypto 무결성 시험**(`test_integrity.cpp`): PIE 와 ELF 심볼 끼어들기에 기댄다. 통과할 것으로 보지만 실패하면 여기부터 본다 **[추측]**.
8. **자식 프로세스 정리**: `KillTerminatesProcessTree` 는 프로세스 그룹이 아니라 `PR_SET_PDEATHSIG` 로 손자를 끝낸다. 자식에게 fd 가 샌다. 컨테이너로 옮기거나 포트 충돌이 보이면 본다.
9. **경고 홍수**: `-Wall -Wextra -Wpedantic`(FFmpeg 헤더는 MSVC 에서만 경고를 끈다). 실패는 아니다. 나중에 `-Werror` 를 켜기 전에 정리한다.
