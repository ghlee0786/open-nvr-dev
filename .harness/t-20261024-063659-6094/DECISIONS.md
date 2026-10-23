# c07 결정 기록

## 1. 옛 KeyRing 어댑터가 recindex keys 표에 메타 행을 비출지
- options: ① 목표 문구대로 recindex keys 표를 전혀 읽고 쓰지 않는다 ② 옛 생성자 `KeyRing(RecIndex&, KeyStore&)` 로 만든 KeyRing 만 키 자료 없는 메타 행(id = keys.db dek.id, camera · day · suite · kek_id, wrapped 는 빈 값)을 비춘다
- chosen: ②
- why: 소유 밖 코드가 아직 recindex 의 키 행을 직접 읽는다 — `apps/nvr-server/src/record/storage_manager.cpp:74`(`index_.keyById` 로 camera · day 를 얻어 shred), `apps/nvr-server/tests/record/storage_manager_test.cpp` · `recorder_test.cpp`(`index->keyFor/keyById`). ①이면 보존 삭제가 DEK 를 파기하지 못하고 그 시험들이 깨져 병합 직후 전체 검사가 실패한다. 키(감싼 DEK 포함)는 keys.db 에만 있고 recindex 에는 비밀이 없다.
- effect: 비추기는 `src/keys_legacy.cpp` 의 `mirrorLegacy/unmirrorLegacy` 뿐이고 `RecIndex::handle()` 로 SQL 을 직접 쓴다. keys 표가 없어지면(c08) 준비 단계에서 실패해 아무 일도 하지 않는다. c08 은 storage_manager 를 `KeyRing::byId(key_id)`(DataKey 에 camera_id · day 가 있다) + `shred(DekScope::Rec, camera, day, "", reason)` 로, record 시험의 `index->keyFor/keyById` 를 `KeyRing` 조회로 옮기면 된다. c08 이 `handle()` 을 지우면 이 두 함수 본문도 지워야 하는데 keys_legacy.cpp 는 c07/c38 소유다 — c08 은 `handle()` 을 c38 까지 [[deprecated]] 로 남기거나 c38 에 넘긴다.

## 2. rotateKek · rotateKwk · exportEscrow · restore · backup 을 어느 클래스에 두나
- options: ① 계약 문장 순서대로 KeyRing ② KEK 와 keys.db 를 가진 KeyStore
- chosen: ②
- why: 이 연산들은 KEK(컨텍스트) · KWK 공급자 · kek-*.bin · keys.db kek/node_keys 를 다룬다. KeyRing 은 평문 DEK 캐시일 뿐이고(교체해도 DEK 평문은 같다) 노드 키 · TLS 키처럼 DEK 가 아닌 것도 함께 다시 감싸야 한다. restore 는 KeyStore 를 새로 여는 static 함수다.
- effect: c25(`nvr-server keys …`) · c32(`PUT /keys/kek` · `POST /keys/backup`)는 `KeyStore` 에서 부른다. 계약 이름이 꼭 KeyRing 에 있어야 하면 KeyRing 에 store_ 로 넘기는 한 줄짜리 함수를 더하면 된다.

## 3. IKwkProvider 의 모양(create · load · destroy)
- options: ① KWK 만 주고받기 ② `create(KwkScope, std::string& kdf)` · `load(KwkScope, const std::string& kdf)` · `destroy(KwkScope)` — kdf 는 kek-<id>.bin 의 "kdf" JSON
- chosen: ②
- why: test-passphrase 의 salt · 반복 수는 PRD 상 kek-<id>.bin 의 kdf 에 있다. 공급자가 그 값을 만들고 다시 받아야 한다. keys.db kek 표에는 kdf 열이 없어(PRD 스키마 그대로) 같은 값을 `meta.kwk_kdf` 에도 둔다(kek-<id>.bin 이 깨져도 행으로 풀기 위해).
- effect: DPAPI · systemd 공급자는 kdf 를 비운다. 공급자를 이름으로 고르는 함수(설정 `key_store.provider` → 공급자)는 계약에 없어 만들지 않았다 — c25 가 `makeDpapiKwkProvider()` 등을 직접 고른다.

## 4. 옛 `openOrCreate(kek_bin, passphrase)` 어댑터가 무엇을 흉내 내나
- options: ① kek.bin(v1)을 그대로 두고 KEK 만 keys.db 로 ② kek_bin 의 폴더를 keys 폴더로 쓰고 test-passphrase(PBKDF2) KWK 로 keys.db · kek-<id>.bin 을 만들며, kek_bin 에는 kek-<id>.bin 과 같은 내용을 쓴다. keys.db 없이 kek_bin 만 있으면 그 KEK 를 들여온다
- chosen: ② (1판 v1 kek.bin 은 들여오지 않고 오류로 알린다)
- why: 서버 · 시험은 `<data>/keys/kek.bin` 을 넘기므로 keys.db 가 PRD 자리(`<data>/keys/`)에 생긴다. `apps/nvr-server/tests/integration/cluster_test.cpp:42` 는 A 의 kek.bin 을 B 로 복사해 같은 KEK 로 카메라 비밀번호를 나눠 쓰고, nvr-export 는 `--kek` 파일이 있는지 본다. 1판 DEK 는 recindex 에 옛 AAD 로 있어 옮겨도 쓸 수 없다(recindex 를 읽지 않기로 했다).
- effect: 어댑터는 운영 빌드에서도 test-passphrase 이름을 쓴다(소유 밖 server.cpp 가 아직 패스프레이즈를 넘긴다). c25 가 server.cpp 를 `KeyStore::open(data_dir, DPAPI, node_uuid)` 로 바꾸고 c38 이 어댑터를 지우면 운영 빌드에서 test-passphrase 경로가 사라진다. 1판 data 폴더는 새로 시작해야 한다.

## 5. KeyRing 캐시 메모리와 DataKey 모양
- options: ① 키마다 SecretBytes(페이지 하나씩 잠금) ② capacity × 32B 한 덩어리(SecretBytes)를 칸으로 나눠 쓰고, 돌려줄 때는 DataKey 마다 SecretBytes 사본
- chosen: ②
- why: 256개 키를 페이지마다 잠그면 1 MiB 를 잠가야 해 Windows 기본 작업 집합 한도에서 VirtualLock 이 실패한다. 한 덩어리면 2페이지다. 축출 · 유휴 · clear · 파기 때 그 칸을 kc_secure_zero 한다.
- effect: `DataKey{key_id, suite, scope, camera_id, day, ref, dek(SecretBytes), aead}` — move 전용. `aead` 는 옛 생성자로 만든 KeyRing 만 채우고(옛 BlockWriter/Reader 가 원시 포인터로 쓰므로 그 KeyRing 이 파기 · clear 때까지 든다) LRU 와 상관없다. 유휴 만료는 호출마다 + 공개 `expireIdle()` 로 하고 별도 스레드는 두지 않았다(서버의 주기 작업이 부르면 된다).

## 6. 끝난 KEK 교체 뒤 옛 KEK 행 · retired 노드 키
- options: ① PRD 문구대로 state 만 retired ② retired 로 두며 nonce · wrapped 도 비운다(secure_delete)
- chosen: ②
- why: 4단계의 목적은 옛 KEK 를 쓸 수 없게 하는 것이다. kek-<옛 id>.bin 만 지우면 keys.db 행에 KWK 로 감싼 KEK 가 남는다. 노드 키 retired 도 같다.
- effect: 이력(행 · retired_us)은 남는다. 되돌릴 일이 없으면 그대로 둔다.

## 7. KWK 교체(rotateKwk) 중 전원 차단
- options: ① 공급자 인터페이스에 2단계 커밋(staging)을 더한다 ② 새 kek-*.bin 을 먼저 쓰고 keys.db 를 한 트랜잭션으로 고친다(열 때 파일 · 행 중 풀리는 쪽을 쓰고 다른 쪽을 고친다)
- chosen: ②
- why: 계약의 IKwkProvider 는 {name, create, load, destroy} 뿐이다. 공급자를 바꾸는 경우(시험 → DPAPI)는 옛 공급자의 KWK 를 마지막에 지우므로 어느 지점에서 끊겨도 풀린다.
- effect: 같은 공급자 안의 교체(DPAPI → DPAPI)는 `create` 가 kwk.dpapi 를 바꾼 직후 · kek 파일을 쓰기 전에 끊기면 풀 수 없다 — 그때는 에스크로 + 키 백업으로 복원한다(R1.5). 막으려면 공급자에 commit/rollback 을 더하는 계약 변경이 필요하다.

## 8. 시험 구성
- options: ctest 라벨 · 시험 공급자
- chosen: "DPAPI 왕복(Windows 전용 라벨)" 은 `#ifdef _WIN32` 안의 `StoreTest.DpapiKwkRoundTripWindowsOnly` 로 했다(시험별 ctest 라벨은 c01 소유 CMake 를 고쳐야 한다). 나머지 시험은 KWK 를 파일에 두는 시험용 공급자(`FileKwk`, 이름은 "systemd-creds" 를 빌림)로 플랫폼과 상관없이 돈다. 강제 종료는 같은 실행 파일을 자식으로 띄워(`KeysChild.DISABLED_*`, test_support 의 Process) 자식이 `TerminateProcess`/`_exit` 한다.
- why: 운영 빌드(check.ps1 기본)에서는 test-passphrase 공급자를 만들 수 없고, DPAPI 는 Windows 에만 있다.
- effect: 라벨이 필요하면 c01/c38 이 `nvr_glob_tests` 에 시험 이름 → 라벨 규칙을 더한다.

## 9. 작업 목록의 `src/keys_db.cpp`
- options: ① keys_db.cpp 로 나누고 내부 헤더를 둔다 ② keys.cpp 에 둔다
- chosen: ②
- why: 이 카드의 쓰기 허용 경로에 내부 헤더(`src/*.h`)가 없다. 옛 어댑터 중 keys.db 와 상관없는 것(KeyRing 옛 생성자 · 오버로드 · 패스프레이즈 공급자)은 `src/keys_legacy.cpp` 로 나눠 c38 이 파일째 지울 수 있게 했다(`openOrCreate` · kek.bin 들여오기는 Impl 을 만지므로 keys.cpp).
- effect: 나중에 나누려면 `src/keys_internal.h` 를 소유한 카드가 Impl · Stmt 를 옮긴다.

## 10. 키 백업 파일(.nkb) 내용
- options: ① kek · dek · node_keys 표만 ② keys.db 전체(SQLite 온라인 백업 API 그대로)
- chosen: ②
- why: PRD 가 "SQLite 온라인 백업 API" 를 지정했고 API 는 DB 단위로 복사한다. meta(node_id · kek_seq · kwk_kdf) 와 dek_shredded 도 복원에 쓰인다(kek_seq 가 있어야 다음 KEK id 가 겹치지 않는다). 비밀은 모두 KEK(또는 KWK)로 감싼 값이다. 결과 파일은 롤백 저널 모드로 바꿔 -wal 없는 파일 하나로 둔다.
- effect: 복원은 백업 안의 살아 있는 KEK 가 에스크로의 KEK 하나뿐이어야 한다(교체 도중 백업은 옛 KEK 의 에스크로가 없으면 거부).
