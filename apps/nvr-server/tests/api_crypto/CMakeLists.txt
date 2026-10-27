# 암호 모듈 실패 주입 → REST(crypto_error · /system/crypto/*) 시험. 주입 훅은 kcrypto_testhooks 에만 있다 — 운영 kcrypto 보다
# 먼저 링크해 이 실행 파일의 kc_* 가 모두 훅 모듈로 풀리게 한다(주입이 다른 시험 프로세스와 섞이지 않게 실행 파일을 따로 둔다).
if(TARGET kcrypto_testhooks)
  nvr_server_test(nvrsrv_api_crypto_test DEPS kcrypto_testhooks nvrsrv_api)
endif()
