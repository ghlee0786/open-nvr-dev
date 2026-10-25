# 결정 기록 — t-20261025-193405-0572 (런타임 DLL 을 exe 옆에)

## 1. 복사 방식 — 명령줄에 DLL 목록을 직접 넣을지, 파일로 넘겨 cmake -P 스크립트가 복사할지
- options: (a) 출력 폴더당 custom target 에 `copy_if_different $<TARGET_RUNTIME_DLLS:…>…` 를 그대로 나열 (b) `file(GENERATE)` 로 구성별 목록 파일을 만들고 `cmake -P cmake/NvrRuntimeDllsCopy.cmake` 가 읽어 `file(COPY)` 로 복사
- chosen: (b)
- why: bin/<Config> 에 exe 가 수십 개라 (a) 는 VS 사용자 지정 빌드 단계(cmd 한 줄 8191자)를 넘는다. (b) 는 FFmpeg 간접 의존 · Qt 플러그인 · 디버그 판 가르기도 한곳에서 한다. `file(COPY)` 는 시각이 같은 파일을 건너뛰어 '바뀐 것만' 이 된다(pattern: follow-recommended · reuse).
- effect: 복사 규칙은 cmake/NvrRuntimeDllsCopy.cmake 한 파일에서 바꾼다.

## 2. 어떤 Qt 플러그인 · 추가 파일을 넣을지
- options: (a) platforms 만 (b) windeployqt 가 Widgets · Network · Svg 앱에 넣는 종류 — platforms · styles · imageformats · iconengines · tls · networkinformation + d3dcompiler_47 · opengl32sw (c) plugins 전부
- chosen: (b), 구성에 맞는 판(Release 는 <이름>.dll, Debug 는 <이름>d.dll)만
- why: 클라이언트가 TLS(QSslSocket → tls 플러그인) · SVG 아이콘 · 모던 Windows 스타일을 쓴다. (c) 는 designer · qmltooling · sqldrivers 등 쓰지 않는 것까지 들어온다(pattern: broad, 지어내지 않음).
- effect: 종류 목록은 NvrRuntimeDllsCopy.cmake 의 `foreach(_kind …)` 한 줄.

## 3. 빌드가 만드는 DLL(kcrypto 등)도 복사할지
- options: (a) 복사 (b) 빌드 폴더 안 경로는 건너뜀 (c) 이미 출력 폴더에 있는 경로만 건너뜀
- chosen: (c) — 처음에 (b) 로 했다가 vcpkg DLL(빌드 폴더 안 vcpkg_installed/x64-windows/bin)까지 빠지는 것을 보고 바꿨다
- why: 빌드 DLL 은 이미 같은 bin/<Config> 에 생긴다. 복사 대상은 exe 보다 먼저 돌 수 있어 (a) 는 아직 없는 파일을 복사하려다 실패한다.
- effect: 다른 출력 폴더의 exe 가 빌드 DLL 을 쓰게 되면(지금은 없음) 그 대상에 POST_BUILD 를 더하거나 이 규칙을 바꾼다.

## 4. 시험에 쓸 exe
- options: 클라이언트 시험 중 하나 · 서버 쪽 FFmpeg 시험 중 하나
- chosen: `nvr_client_common_test --gtest_filter=JsonUtil.RoundTrip`(Qt · FFmpeg 를 링크, QApplication 을 만들어 platforms\qoffscreen 을 싣는다), `nvr_export_test --gtest_filter=ExportTest.ShreddedDekIsKeyMissingFailure`(FFmpeg 링크 · nvr-export 자식 프로세스도 빈 PATH 를 물려받는다). nvr-server 는 FFmpeg 를 링크하지 않아 서버 쪽 FFmpeg 사용자는 nvr-export 뿐이다.
- why: 빠르고(각 1초 안팎) 외부 서버 · 카메라 없이 돈다(pattern: speed).
- effect: tests/runtime_dlls/CMakeLists.txt 의 인자만 바꾸면 된다.
