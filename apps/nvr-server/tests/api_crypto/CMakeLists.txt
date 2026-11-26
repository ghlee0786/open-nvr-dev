# 암호 모듈 실패 주입 → REST(crypto_error · /system/crypto/*) 시험. 주입 훅은 kcrypto_testhooks 에만 있다 — 운영 kcrypto 보다
# 먼저 링크해 이 실행 파일의 kc_* 가 모두 훅 모듈로 풀리게 한다(주입이 다른 시험 프로세스와 섞이지 않게 실행 파일을 따로 둔다).
find_package(asio CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
if(TARGET kcrypto_testhooks)
  nvr_server_test(nvrsrv_api_crypto_test DEPS kcrypto_testhooks nvrsrv_app nvrsrv_api nvrsrv_media nvr_playback_synth asio::asio
    unofficial::sqlite3::sqlite3)
  # MSVC 링커는 정적 라이브러리(nvrstore …)가 부르는 기호를 그 라이브러리 뒤에서 먼저 찾는다 — 앞에 둔 훅 모듈 대신 운영
  # kcrypto.lib 로 풀려 두 DLL 이 섞인다. 공개 함수(kcrypto.h)를 처음부터 찾게 해 맨 앞의 훅 모듈 하나로 풀리게 한다.
  if(MSVC)
    file(STRINGS ${PROJECT_SOURCE_DIR}/libs/kcrypto/include/kcrypto/kcrypto.h _kc_decls REGEX "^KC_API ")
    foreach(_d IN LISTS _kc_decls)
      if(_d MATCHES "[ *](kc_[a-z0-9_]+)\\(")
        target_link_options(nvrsrv_api_crypto_test PRIVATE "/INCLUDE:${CMAKE_MATCH_1}")
      endif()
    endforeach()
  endif()
endif()
