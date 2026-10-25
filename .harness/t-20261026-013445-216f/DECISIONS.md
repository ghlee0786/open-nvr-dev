# DECISIONS — t-20261026-013445-216f

## 1. main 과 합칠 때 `--reseal-config` · `--set-profile` 의 키 저장소 여는 방식
- options: (a) 브랜치 방식(KEK 패스프레이즈 · `KeyStore::openOrCreate` · keys/audit.key)을 되살린다 / (b) main 의 KWK 공급자 방식(`app::openKeys` · node_keys.audit)에 맞춘다
- chosen: (b). main.cpp 가 `openKeys` 와 `migrateAuditKeyFile` 로 키를 연다. 그런 다음 `integrity::runResealConfig(cfg, db, keys)` · `runSetProfile(cfg, db, keys, profile)` 에 넘긴다. `integrity/audit_key` 는 `nodeKey(Audit)` 를 읽게 바꿨다.
- why: main 은 패스프레이즈 경로(`passphrase` 변수 · `kek_passphrase` 설정)를 없앴다. 서버 시동(server.cpp)도 같은 길로 키를 연다. integrity 영역이 nvrsrv_app 을 링크하면 순환이 생기므로(app/CMakeLists.txt 주석), 여는 일은 main.cpp 에 둔다. (pattern: reuse, follow-recommended)
- effect: 두 명령의 감사 기록은 서버와 같은 감사 체인(node_keys.audit)에 남는다. 실패하면 `integrity.reseal_failed` · `integrity.set_profile_failed` 이벤트로 끝난다. 되돌리려면 main.cpp 의 `withKeys` 와 integrity 두 명령의 시그니처를 고친다.

## 2. 무결성 명령과 다른 명령을 함께 줄 때
- options: 앞에 온 것을 실행 / usage 로 거부
- chosen: usage 로 거부한다. `--reseal-config` · `--set-profile` · 인증서 명령 · 하위 명령 가운데 둘 이상이면 종료 코드 2.
- why: 브랜치는 셋을 서로 배타로, main 은 인증서와 하위 명령을 배타로 다뤘다. 둘을 합친 규칙이다. (pattern: follow-recommended)
- effect: main.cpp 의 조건식 한 줄에서 바꿀 수 있다.
