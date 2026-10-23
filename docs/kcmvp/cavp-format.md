# 시험 벡터 응답 도구 `kcrypto_cavp` — 형식

```
kcrypto_cavp [--alg <ALG>] <요청 파일> <응답 파일>
```

검증 기관이 준 요청 파일(`*.req`)을 읽어 응답 파일(`*.rsp`)을 쓴다. 블록이 하나라도 처리되지 않으면 그 블록에 `ERROR = <사유>` 를
쓰고 종료 코드 1 이다. 알고리즘은 모듈과 같은 목적 파일(`kcrypto_algo`)로 계산한다.

## 형식 원칙

NCSC(국가사이버안보센터) 가 배포하는 KCMVP 시험 벡터 원본은 이 작업 환경에서 받을 수 없었다(웹 검색 · NCSC/KISA 페이지 접근 불가).
그래서 **같은 계열로 알려진 NIST CAVP 의 `.req/.rsp` 문법**을 기준으로 맞췄고, 실제 NIST 원본 파일로 응답이 원문과 같은지
확인했다(아래 "확인한 것"). KCMVP 형식이 이와 다른 곳은 파서의 이름 표(`kAliases`)와 결과 줄 이름만 바꾸면 된다.

- 빈 줄로 블록을 나눈다. 한 줄에 `이름 = 값`(공백 없이 `이름=값` 도 됨). 값은 16진수, 길이 · 횟수는 10진수.
- `#` 줄은 주석, `[ … ]` 줄은 머리 줄이다. 둘 다 응답에 그대로 옮긴다. 머리 줄 `[이름 = 값]` · `[이름]` 은 다음 머리 줄 묶음이
  나올 때까지 아래 블록의 공통 값이다(`[ENCRYPT]` · `[P-256]` · `[PRF=HMAC_SHA256]` · `[ReturnedBitsLen = 1024]` …).
- 응답은 요청 블록의 줄을 그대로(앞뒤 공백만 정리) 옮기고 결과 줄을 덧붙인다 — CAVP `.rsp` 와 같은 모양.
- 이름은 대소문자를 가리지 않는다. 알고리즘(ALG)은 블록의 `ALG =` 줄 > 머리 줄 `[ALG = …]` > `--alg` > 파일 이름 순으로 정한다.
  파일 이름 규칙: `ARIA`/`LEA` + `ECB`/`CTR`/`GCM`(예: `ARIA128(ECB)KAT.req`), `DRBG`, `PBKDF`, `KBKDF`/`KDFCTR`, `ECDH`/`CDH`, `SigVer`,
  `HMAC`, `SHA256`/`SHA2`.

## 알고리즘별 입력 · 결과

| ALG | 입력 이름(받는 별칭) | 결과 줄 |
|---|---|---|
| `ARIA-ECB` · `LEA-ECB` | `KEY`, `PT`(16 B 배수) 또는 `CT` | `CT = …` 또는 `PT = …` |
| `ARIA-CTR` · `LEA-CTR` | `KEY`, `IV`(`CTR`, 16 B 초기 카운터), `PT` 또는 `CT` | `CT = …` 또는 `PT = …` (128비트 빅 엔디언 증가) |
| `ARIA-GCM` · `LEA-GCM` | `KEY`, `IV`(12 B), `AAD`(`Adata`), `PT` / 또는 `CT` + `Tag`(`T`), 머리 줄 `[Taglen = 128]` | `CT = …` · `Tag = …` / `PT = …` 또는 `FAIL` |
| `SHA-256` | `Msg`(`Message`), `Len`(비트, 선택 — `Len = 0` 이면 `Msg = 00` 은 빈 메시지) | `MD = …` |
| `HMAC-SHA256` | `Key`, `Msg`, `Tlen`(바이트, 선택), `Klen`(무시), 머리 줄 `[L=32]` | `Mac = …`(Tlen 으로 자름) |
| `HMAC-DRBG` | `EntropyInput`(`ENTROPY`), `Nonce`, `PersonalizationString`(`PERS`), `EntropyInputReseed`, `AdditionalInputReseed`, `AdditionalInput` 두 번(`ADDL1` · `ADDL2`), 머리 줄 `[ReturnedBitsLen = …]` 또는 블록 `RETURNEDLEN`(바이트) | `ReturnedBits = …` |
| `PBKDF2` | `PASSWORD`(`PW`), `SALT`, `ITER`(`Iterations`), `DKLEN`(바이트) | `DK = …` |
| `ECDH-P256` | `QCAVSx`, `QCAVSy`, `dIUT`, 머리 줄 `[P-256]` | `QIUTx = …` · `QIUTy = …` · `ZIUT = …`, 상대 공개키 검증 실패면 `ZIUT` 대신 `FAIL` |
| `KBKDF` | `KI`, `FixedInputData`, `L`(비트), 머리 줄 `[PRF=HMAC_SHA256]` `[CTRLOCATION=BEFORE_FIXED]` `[RLEN=32_BITS]` | `KO = …` |
| `ECDSA-SIGVER` | `Msg`(해시 전 메시지 — 도구가 SHA-256 으로 해시), `Qx`, `Qy`, `R`, `S`, 머리 줄 `[P-256,SHA-256]` | `Result = P` 또는 `Result = F`(공개키 검증 실패도 `F`) |

DRBG 절차는 CAVP 와 같다: 인스턴스화 → (재시드) → 생성 → 생성, 두 번째 출력을 낸다.

## 확인한 것(이 저장소에서 돌린 결과)

- 견본 `libs/kcrypto/tests/cavp/sample.req` → `sample.rsp`(블록마다 `ALG` 줄, 모든 알고리즘): ctest `kcrypto_cavp_sample`.
- NIST 원문 형식 견본 `tests/cavp/HMAC_DRBG.req` → `HMAC_DRBG.rsp`(머리 줄 · CAVP 이름 · 파일 이름으로 ALG): ctest `kcrypto_cavp_HMAC_DRBG`.
- NIST 원문 형식 견본 `tests/cavp/SigVer.req` → `SigVer.rsp`([P-256,SHA-256] 다섯 벡터 + 곡선 밖 공개키 하나): ctest `kcrypto_cavp_SigVer`.
- NIST 원본 전체를 요청 파일로 바꿔(결과 줄을 지움) 돌린 응답이 원문과 같았다: `KAS_ECC_CDH_PrimitiveTest.txt` [P-256] 25 블록,
  `KDFCTR_gen.rsp` [PRF=HMAC_SHA256][CTRLOCATION=BEFORE_FIXED][RLEN=32_BITS] 40 블록, `HMAC_DRBG.rsp`(pr_false) [SHA-256] 240 블록, 186-3ecdsatestvectors `SigVer.rsp` [P-256,SHA-256] 15 블록(괄호 사유를 뺀 `Result` 비교).
  지원하지 않는 묶음(예: `[PRF=CMAC_AES128]`)은 블록마다 `ERROR = 지원하지 않는 매개변수 …` 로 표시된다.

## 맞추지 못한 부분 · 확인 필요

| 항목 | 지금 | 확인 필요 |
|---|---|---|
| NCSC 원본 형식 | NIST CAVP 문법을 따랐다 | KCMVP 요청 파일의 실제 필드 이름(예: GCM 의 `Adata` · `T` 표기, CTR 의 `CTR` 표기), 결과 줄 이름 · 대소문자, 파일 이름 규칙 |
| MCT(Monte Carlo) · MMT 구분 | MMT(여러 블록 ECB/CTR)는 일반 블록으로 처리, MCT 는 지원하지 않는다 | KCMVP 블록암호 MCT 절차(반복 횟수 · 체이닝 규칙)를 받으면 `--alg ARIA-ECB-MCT` 식으로 더한다 |
| GCM 매개변수 | IV 96비트 · 태그 128비트만(모듈이 지원하는 것만) | 다른 IV · 태그 길이 벡터가 오면 `ERROR`. 검증 신청 범위를 96/128 로 한정하면 된다 |
| GCM 복호 실패 표기 | `FAIL` 한 줄(NIST 와 같음) | KCMVP 표기 |
| HMAC_DRBG | SHA-256 · 예측 내성 없음만 | 예측 내성(`PredictionResistance = True`) · 다른 해시 요청은 `ERROR`(모듈이 지원하지 않음) |
| ECDH | 원시 연산(CDH) · `dIUT` 를 주는 요청만 | IUT 가 키를 스스로 만드는 요청(응답에 dIUT 를 써야 하는 경우) · 공개키 검증 시험(KAS ECC PKV) 형식 |
| ECDSA SigVer | P-256 · SHA-256 만, 결과 줄은 `Result = P`/`F` 만(CAVP 응답의 괄호 사유 `(3 - S changed)` 는 쓰지 않는다) | 다른 곡선 · 해시 묶음은 `ERROR`. KCMVP 전자서명 검증 벡터 형식(해시값을 주는지 메시지를 주는지) |
| KBKDF | 카운터 모드 · 카운터 32비트 · 고정 입력 앞 · HMAC-SHA256 만 | 피드백 · 이중 파이프라인 모드, 다른 카운터 위치 · 길이 요청은 `ERROR` |
| PBKDF2 | 이 도구의 이름(`PASSWORD` · `SALT` · `ITER` · `DKLEN`) — NIST CAVP 에는 PBKDF 형식이 따로 없다 | KCMVP PBKDF 벡터 형식 |
| 응답 줄바꿈 · 인코딩 | LF · UTF-8(주석에 한글이 있으면 그대로) | 제출 형식이 CRLF 를 요구하면 바꾼다 |
