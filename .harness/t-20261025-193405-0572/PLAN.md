# PLAN — t-20261025-193405-0572: Windows 시험 · 앱 exe 를 PATH 없이 직접 실행

## 목표
ctest · scripts/check.ps1 의 PATH 없이 bin/<Config> 의 exe 를 직접 돌려도 Qt · FFmpeg · vcpkg(OpenSSL 등) DLL 과 Qt 플러그인을
찾게 한다. 지금은 DLL 이 없으면 '시스템 오류: Qt6Widgets.dll …' 모달 창이 떠 무인 작업자의 프로세스가 멈춘다.
제약: cmake/ · tests/runtime_dlls/ 만 고친다(루트 · 모듈 CMakeLists.txt, scripts/check.ps1 은 다른 작업이 고치는 중).
완료 조건: `scripts/check.ps1` 종료 코드 0.

## 진행
- [x] 구조 파악: 루트 CMakeLists.txt 가 project() 앞에서 cmake/NvrDeps.cmake 를 include, 실행 파일은 bin/<Config>
      (CMAKE_RUNTIME_OUTPUT_DIRECTORY), 예외는 libs/kcrypto 의 kcrypto_integrity_gen(…/kcrypto/tools/<Config>).
      tests/CMakeLists.txt 는 CMakeLists.txt 가 있는 하위 폴더를 모두 넣으므로 tests/runtime_dlls/ 는 등록 없이 들어간다.
- [x] cmake/NvrRuntimeDlls.cmake(새로): 루트 처리 끝(cmake_language DEFER — NvrBuildInfo.cmake 와 같은 EVAL 방식)에
      `_nvr_collect_targets`(NvrBuildInfo.cmake 재사용)로 모든 EXECUTABLE 을 모아 출력 폴더별로 묶고, 폴더마다
      `nvr_runtime_dlls_<n>` 대상 하나 + `file(GENERATE)` 목록 파일(build/runtime_dlls/<n>-<Config>.txt,
      그 폴더 exe 들의 $<TARGET_RUNTIME_DLLS>)을 만든다. 폴더의 exe 마다 add_dependencies.
- [x] cmake/NvrRuntimeDllsCopy.cmake(새로, cmake -P): 목록 중복 제거 → 출력 폴더 안 파일은 건너뜀 → FFmpeg bin 의 DLL 전부
      (avcodec → swresample 간접 의존) → Qt6Core.dll 이 있으면 d3dcompiler_47 · opengl32sw + plugins 의
      platforms · styles · imageformats · iconengines · tls · networkinformation(구성에 맞는 판) → `file(COPY)`(시각 같으면 건너뜀).
- [x] cmake/NvrDeps.cmake 끝에서 include. Linux 는 함수가 바로 return(RUNPATH 로 이미 됨).
- [x] tests/runtime_dlls/: ctest `runtime_dlls.no_path` — run_without_path.ps1 이 SetErrorMode 로 모달 창을 끄고 PATH="" ·
      QT_PLUGIN_PATH 없이 `nvr_client_common_test --gtest_filter=JsonUtil.RoundTrip`(QT_QPA_PLATFORM=offscreen) 와
      `nvr_export_test --gtest_filter=ExportTest.ShreddedDekIsKeyMissingFailure` 를 직접 실행, 종료 코드 0 과
      platforms\qwindows.dll · qoffscreen.dll 존재를 본다.
- [x] check.ps1 전체 통과 확인(아래 '검증')
- [x] run_without_path.ps1 은 자식 출력을 파이프로 받는다 — 콘솔 없이 띄우면 Qt 가 '플랫폼 플러그인 없음' 치명 오류를
      메시지 창으로 띄워 멈추는 것을 음성 대조에서 봤다. 자식 대기 한도 120초(정상 1초 안팎).

## 발견
- vcpkg 는 manifest 모드라 DLL 이 빌드 폴더 안(build/check/vcpkg_installed/x64-windows/bin)에 있다 → '빌드 폴더 안은 제외'
  규칙은 vcpkg DLL 까지 빼 버린다. 제외 기준을 '이미 출력 폴더에 있는 파일' 로 바꿨다(DECISIONS 3).
- OpenSSL(libssl · libcrypto)은 vcpkg 의 OpenSSL::SSL 이 UNKNOWN 가져온 대상이라 $<TARGET_RUNTIME_DLLS> 에 없다.
  vcpkg 의 applocal(VCPKG_APPLOCAL_DEPS, exe 마다 POST_BUILD 로 dumpbin 의존 복사)이 이미 bin/<Config> 에 둔다.
- nvr-server 자체는 FFmpeg 를 링크하지 않는다 — 서버 쪽 FFmpeg 사용자는 nvr-export · nvr_export_test.
- nvr-export 의 기존 POST_BUILD(FFmpeg DLL 복사)는 그대로 둔다(모듈 CMakeLists.txt 는 건드리지 않는다, 중복이지만 무해).

- 플러그인이 없을 때 Qt 의 abort(0xC0000409)는 SetErrorMode 와 상관없이 Windows 오류 보고를 거쳐 끝나는 데 수 분이 걸린다
  (창은 없음). 그래서 시험 스크립트가 120초에서 자식을 끊는다.

## 검증
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`
  - 1회(처음 빌드, 첫 판 복사 스크립트): EXIT=0, `100% tests passed, 0 tests failed out of 978`, `runtime_dlls.no_path Passed 1.05 sec`
  - 2회(최종 코드): EXIT=8 — `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`(SEH 0xc0000005) ·
    `EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate`(--port-base 대역에서 안 뜸) 실패. 이 변경과 무관한 간헐 실패:
    exe 는 그대로였고 1회에선 통과, `ctest -R … --repeat until-fail:3` 로 두 시험 · runtime_dlls 모두 3회 연속 통과.
  - 3회(최종 코드): EXIT=0, `100% tests passed, 0 tests failed out of 978`, `runtime_dlls.no_path Passed 1.34 sec`
- 구성 결과: build/check/runtime_dlls/{0,1}-<Config>.txt 생성, 대상 nvr_runtime_dlls_0(kcrypto tools) · _1(bin) 두 개.
  bin/Release 에 Qt6*.dll · av*/sw*.dll(swresample · avfilter 포함) · d3dcompiler_47 · opengl32sw · vcpkg DLL(fmt · spdlog · libssl …)
  + platforms(qwindows · qoffscreen · qminimal · qdirect2d, 릴리스 판만) · styles · imageformats · iconengines · tls · networkinformation.
- 음성 대조(빈 $TEMP\neg 폴더에 exe 만 복사, run_without_path.ps1): 0.6초 만에 두 exe 모두 `0xC0000135 — DLL 을 찾지 못했다`, 종료 코드 4,
  모달 창 없음. DLL 은 두고 플러그인만 뺐을 때: 클라이언트 시험 0xC0000409 로 실패 + platforms\*.dll 없음 보고(종료 코드 3).

## 남은 일
- 없음(검증 통과 뒤). 출력 폴더를 따로 쓰는 exe 가 빌드 DLL 을 쓰게 되면 DECISIONS 3 참고.
