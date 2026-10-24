# 결정 기록 — c10 입력 상한 · 퍼징(O16)

## 1. SOAP 응답 상한(1 MiB · 깊이 64 · 요소 100,000)을 어디서 거는가
- options: ① `SoapClient::call`(soap.cpp) — httplib 클라이언트 `set_payload_max_length` 로 받는 중에 끊고, 받은 본문은 `withinXmlLimits` 로 깊이 · 개수 검사 ② `onvif/xml.h` 의 `xml::load` 안(모든 파서가 지나감) ③ 파서마다
- chosen: ① — 쓰기 소유가 soap.* 이고(xml.h · parsers.cpp 는 소유 밖), 운영의 모든 SOAP 응답이 `call()` 을 지난다. 상한을 넘으면 `ok=false` 이고 본문을 넘기지 않으므로 probe 는 그 단계를 실패(partial)로 처리한다.
- why: 1 MiB 는 다 받은 뒤가 아니라 받는 중에 끊어야 메모리 상한이 된다(httplib 0.63 의 클라이언트 payload 상한이 Content-Length 선검사 · chunked 누적 검사를 해 준다). 깊이 · 개수는 pugixml 의 반복형 traverse 로 세어 재귀 파서(`xml::findAll`)에 들어가기 전에 막는다.
- effect: 다른 경로(시험 · 도구)에서 파서를 직접 부르면 상한이 없다. 모든 경로에 걸려면 `xml::load` 에 `withinXmlLimits` 를 넣으면 된다(onvif 영역 소유 카드).

## 2. WS-Discovery 메시지에도 XML 깊이 · 요소 상한을 거는가
- options: ① 건다(SOAP 와 같은 64 · 100,000) ② R23 표대로 장치 · XAddrs · Scopes 만
- chosen: ① — 메시지 통째로 버린다.
- why: ProbeMatch 는 같은 망의 아무 장치나 보낼 수 있고 `parseProbeMatches` 는 재귀 `findAll` 을 쓴다. 64 KiB 데이터그램이면 깊이 2만 단계를 만들 수 있다(퍼징이 바로 찾을 스택 넘침). WS-Discovery 도 SOAP 봉투다.
- effect: 정상 ProbeMatch 의 깊이는 6~8 단계라 영향이 없다. 빼려면 discovery.cpp 의 `withinXmlLimits` 한 줄을 지운다.

## 3. "Scopes 4 KiB" 를 무엇으로 재는가
- options: ① 공백을 다듬은 Scopes 본문 바이트 — 넘으면 상한 안에서 끝나는 Scope 까지만 남김 ② Scope 개별 길이 합 ③ 넘으면 Scopes 전체를 버림
- chosen: ① — R23 "나머지 버림" 을 문자 그대로(앞에서부터 상한까지).
- effect: 4,096 바이트에 딱 끝나는 Scope 는 남고, 상한을 걸쳐 끝나는 Scope 와 그 뒤는 버린다. `kMaxDiscoveryScopesBytes` 와 parseProbeMatches 의 자르기 몇 줄만 바꾸면 된다.

## 4. SDP `sprop-*` 상한(하나 1 KiB · 합 4 KiB)의 범위
- options: ① `sprop-parameter-sets` · `sprop-vps` · `sprop-sps` · `sprop-pps` 의 쉼표 목록 전부를 디코딩해 트랙(m=) 단위로 합산 ② `sprop-` 로 시작하는 모든 키 ③ paramSets() 가 실제로 쓰는 것만
- chosen: ① — `sprop-max-don-diff` · `sprop-depack-buf-nalus` 같은 정수 키는 파라미터셋이 아니라 디코딩하면 안 된다. 쓰지 않는 목록 항목도 입력이므로 센다. base64 로 디코딩되지 않는 조각은 paramSets() 도 버리므로 세지 않는다.
- effect: 상한을 넘으면 `parseSdp` 가 nullopt → rtsp_client 가 기존대로 `unsupported`. 합 4 KiB 는 줄 4 KiB 상한 때문에 한 fmtp 줄로는 닿을 수 없고 fmtp 를 여러 줄로 보낼 때만 걸린다(시험이 그 경우를 쓴다).

## 5. RTSP 머리 · AU 상한의 측정 기준
- options(RTSP): 시작 줄 + 헤더 + 끝 빈 줄 포함 / 빈 줄 제외. options(AU): 내보내는 Annex-B 바이트(끼워 넣는 파라미터셋 · 시작 코드 포함) / 받은 페이로드 바이트
- chosen: RTSP 는 빈 줄 포함(파서가 실제로 버퍼에 쥐는 양), 헤더 개수는 이어지는 줄을 앞 헤더에 붙인 뒤의 개수. AU 는 내보내는 바이트 — FRAME payload 16 MiB 에 메타 32 B 가 함께 실리는 R13.4 계약에 맞춘 값이다. NAL 개수는 받은 NAL 만 센다(끼워 넣는 파라미터셋 제외).
- effect: 상수는 각 헤더(`kMaxRtspHead` · `kMaxRtspHeaders` · `kMaxRtspBody` · `kMaxAuBytes` · `kMaxAuNals`)에 있다.

## 6. 퍼징 실행 파일의 계측 범위
- options: ① 퍼징 실행 파일 안에서 파서 소스만 다시 컴파일해 계측(라이브러리 대상은 그대로 링크) ② `nvrsrv_rtsp` 등 라이브러리 대상에 `/fsanitize=fuzzer,address` ③ fuzz 프리셋에서 전역 플래그
- chosen: ① (`nvr_fuzz_target(... INSTRUMENT <소스>)`)
- why: ② · ③ 은 같은 라이브러리를 쓰는 nvr-server · 시험 실행 파일까지 ASan · sancov 런타임을 요구하고 libFuzzer main 과 부딪힌다(앞 작업 t-20261024-042619 의 결정 6 "대상별로 붙인다" 와 같은 방향). 같은 심볼을 정의한 라이브러리 오브젝트는 링커가 끌어오지 않으므로 겹침도 없다(이 PC 의 MSVC 14.42 로 확인).
- effect: 계측하지 않은 의존 코드(nvrcore 인코딩 · pugixml 등)는 커버리지 안내를 받지 않는다. 더 넓히려면 `INSTRUMENT` 에 소스를 더한다.

## 7. 씨앗 코퍼스 위치
- options: ① `apps/nvr-server/tests/fuzz/<대상>/corpus/` + 기존 시험 자료 폴더(`tests/onvif/data/*`)를 그대로 씨앗으로 ② R23 문구의 `tests/fuzz/corpus/` 한 곳에 대상별 하위 폴더 ③ 기존 샘플을 복사
- chosen: ① — 카드 goal 이 `apps/nvr-server/tests/fuzz/<대상>/` 를 지정했고, 제조사 SOAP 샘플을 복사하면 두 벌이 갈라진다.
- effect: 찾은 충돌 입력도 `<대상>/corpus/` 에 넣는다(README). 재생 ctest 는 폴더를 재귀로 읽고, 파일이 0개면 실패한다.

## 8. `scripts/check.ps1` 의 "대상마다 60초" 실행
- options: ① 기본 check 는 코퍼스 재생만, 60초 실행은 fuzz 프리셋 ctest(`-L "^fuzz$"`, `fuzz.<대상>.run60`)로 ② check.ps1 이 fuzz 프리셋을 따로 구성 · 빌드해 60초씩 돌림
- chosen: ① — check.ps1 은 이 작업의 쓰기 소유가 아니고, 기본 빌드에는 libFuzzer 가 없다. ②는 check 마다 전체 재구성 + 8분(8대상 × 60초)이 더 든다.
- effect: check.ps1 에 넣으려면 소유 카드가 `cmake --preset fuzz` · `cmake --build build/fuzz --target fuzz_<대상>…` · `ctest --test-dir build/fuzz -L fuzz` `ctest --test-dir build/fuzz -C RelWithDebInfo -L "^fuzz$"` 세 줄을 더하면 된다.

## 10. MSVC ASan 의 STL 컨테이너 주석
- options: ① 퍼징 실행 파일에 `_DISABLE_STRING_ANNOTATION` · `_DISABLE_VECTOR_ANNOTATION` ② 의존 라이브러리 전부를 ASan 으로 다시 컴파일
- chosen: ① — 계측하지 않은 nvrcore 등과 링크하면 LNK2038(annotate_string · annotate_vector 불일치)로 멈춘다(fuzz 프리셋 빌드에서 확인).
- effect: 힙 경계 넘침 · 해제 후 사용은 그대로 잡고, vector · string 의 남는 용량 안쪽 접근만 못 잡는다. ②로 가려면 결정 6 의 INSTRUMENT 를 의존 라이브러리 전체로 넓히고 이 정의를 지운다.

## 11. PRD 변경 필요(보고): R22.7 "누수 0"
- 절: R22.7 · R23 퍼징 완료 기준. 이유: 평가 운영 환경인 Windows 의 MSVC ASan 에는 LeakSanitizer 가 없어 "ASan 켠 채 누수 0" 을 Windows 기록만으로 판정할 수 없다.
- 제안: "누수 0 은 Linux clang(LSan) 실행 또는 Windows 에서 `-rss_limit_mb` 초과 0 · rss 증가 없음으로 판정" 으로 문구를 고친다. 지금은 docs/cert/fuzz/README.md 에 이 판정법을 적어 두었다.

## 9. R23 "손실 통계에 셈"(AU 상한 초과)
- options: ① depacketizer 는 `markBroken`(AU 버림 · 다음 키프레임까지 대기)만 ② 버린 AU 수 카운터를 더해 rtsp_client 통계에 반영
- chosen: ① — 카드 할 일이 "AU 16 MiB − 32 · NAL 1,024 → markBroken" 이고, 통계 반영은 rtsp_client.cpp(소유 밖)를 고쳐야 한다.
- effect: 손실 통계(`stats.lost`)는 지금처럼 RTP 시퀀스 손실만 센다. 필요하면 rtsp 클라이언트 소유 카드가 Depacketizer 에 버린 AU 카운터를 더해 쓴다.

## 12. 되돌려진 이전 시도(8b23f09)를 어떻게 다시 쓰나
- options: ① 8b23f09 의 소유 경로 파일을 그대로 되살리고 병합 후 실패 원인만 고친다 ② 처음부터 다시 구현
- chosen: ① — 결정 1~11 도 그대로 이어받는다(이 파일 위쪽은 이전 작업 t-20261024-083610-dd39 의 기록을 옮긴 것).
- why: 이전 시도는 자기 작업 트리에서 check.ps1 종료 0 이었고, 하네스가 준 병합 후 출력은 vcpkg 단계에서 잘려 실패 시험 이름이 없다. 다시 짤 이유가 없다.
- effect: 실패 원인은 이번 전체 검사로 찾는다(PLAN "검증").

## 13. 씨앗 코퍼스의 줄바꿈 보존
- options: ① `apps/nvr-server/tests/fuzz/.gitattributes` 에 `*/corpus/** -text` ② 그대로(core.autocrlf 에 맡김)
- chosen: ① — 이전 커밋의 RTSP · SDP 씨앗(.txt · .sdp)은 autocrlf 로 LF 로 바뀌어 저장돼 있었다. RTSP · SDP 는 CRLF 가 기본 형식이고, NUL 이 없는 .bin 씨앗은 0D 0A 가 바뀔 수 있다. `gen_corpus.py` 로 다시 만들었다(.bin · seed.nvb 는 이전 것과 바이트까지 같음, cmp 로 확인).
- effect: 코퍼스 파일은 체크아웃 설정과 상관없이 같은 바이트다. 되돌리려면 .gitattributes 를 지운다.

## 14. 병합 후 실패의 원인과 nvb_reader 대상의 API
- 발견: 이전 시도는 c06(.nvb v2, `DataKey` · `KeyResolver` · `BlockReader::open` · `readFileEnd`)이 들어간 상태에서 만들어졌는데, c06 이 되돌려진(638fd53) 통합 브랜치에서는 `nvb_reader/fuzz_key.h` 가 컴파일되지 않는다(C2039 'DataKey': 'nvr::store' 의 멤버가 아님 — 이번 첫 검사에서 재현).
- options: ① 지금 기준 공개 API(`BlockReader(path, AeadContext*)` · `nextRecord` · `readRecordAt` · `peekHeader`)로 다시 쓰고 씨앗도 다시 만든다 ② c06 을 기다린다
- chosen: ① — 카드는 지금 기준 위에서 통과해야 한다.
- effect: c06 이 다시 들어오며 BlockReader API 를 바꾸면 공통 규칙대로 옛 API 를 [[deprecated]] 어댑터로 남겨야 이 대상이 컴파일된다. 새 형식에서는 `fuzz_nvb_make_seed` 로 seed.nvb 를 다시 만들고 fuzz.cpp 를 새 API(FILE_END · Tail 읽기 포함)로 넓히면 된다 — 씨앗이 옛 형식이어도 재생 시험은 실패하지 않는다(거절 경로만 탄다).
