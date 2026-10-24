# 결정 기록 — c02(t-20261024-140742-60c5) S1 · S2 .nvb v2 · 검증기 · 복구 v2(앞선 구현 적용)

> 1~8 은 앞선 시도(t-20261024-072743-f0e0 · t-20261024-084850-e095, 브랜치 harness/t-20261024-084850-e095 커밋 e682937)의 결정이다. 이번 카드는 같은 코드를 그대로 적용했으므로 그대로 이어받는다. 본문의 c38 은 '옛 API 어댑터 삭제(마무리)' 카드, S5 · S7 · E4 는 Recorder · 재생 · nvr-export 이전 카드다(이번 factory 의 c03 · c04 · c12 · c13).


## 1. 옛 BlockWriter/BlockReader(AeadContext*) 어댑터가 v2 파일 키를 만드는 방법
- options: (a) 어댑터는 DEK 컨텍스트로 결정적인 KDK 를 만들어(`compatKdk`: 고정 논스 · 0 평문 32B 를 봉인한 암호문) KBKDF 에 넣고 헤더 `kdf = 0x80` 으로 표시, DEK 를 받는 새 `BlockReader::open` 도 이 표시를 보고 같은 KDK 를 만든다 / (b) `kdf = 1` 로 쓰고 새 리더가 DEK → 실패하면 compat KDK 를 차례로 시도 / (c) 어댑터는 v1 을 계속 쓴다
- chosen: (a)
- why: 카드 goal 이 "어댑터도 v2 를 쓴다" 이고, 어댑터는 원 DEK 가 없어(K2 가 `AeadContext` 의 키 사본을 없앴다) PRD 식 KBKDF(DEK) 를 못 한다. 표시 바이트가 있으면 새 리더가 시도 두 번 없이 바로 고르고, 정리 카드(c38)가 0x80 분기만 지우면 된다.
- effect: 지금 서버(recorder · playback · nvr-export · 시험 synth)는 모두 어댑터라 서로 그대로 읽는다. 어댑터가 쓴 파일은 새 `BlockReader::open`(DEK) · `verifyFile` · `recoverFile` 도 읽는다. **반대 방향은 안 된다** — `BlockWriter::create`(DEK) 로 쓴 파일은 옛 리더(DEK 컨텍스트만 받음)가 열 수 없다(헤더 태그 실패 · 레코드 AuthFailed). 그래서 소비자를 옮기는 카드(S5 Recorder · S7 재생 · E4 nvr-export)는 **리더를 쓰기보다 먼저(또는 함께)** 새 API 로 옮겨야 한다. `kdf = 0x80` 은 PRD 값이 아니다 — c38 이 어댑터와 함께 `detail::kKdfLegacyCompat` 분기를 지운다(`block_internal.h`).

## 2. recoverFile 의 from_offset 의 뜻
- options: (a) from_offset 부터만 훑는다(옛 동작) / (b) 언제나 헤더부터 끝까지 인증하며 훑고, from_offset 은 돌려줄 segments 만 고른다
- chosen: (b)
- why: R2.2 의 FILE_END `segments` 는 파일의 모든 세그먼트이고 "복구 레코드는 결정적"이어야 한다 — 시작점에 따라 덧붙이는 바이트가 달라지면 안 된다. 복구는 비정상 종료 뒤에만 돌아 읽기 비용(파일 하나 최대 수백 MB)을 감수한다.
- effect: 옛 호출부(recorder)는 같은 값(from 이후 세그먼트)을 받는다. 시작이 느리면 앞부분은 SEG_BEGIN/SEG_END 만 인증하도록 바꿀 수 있다(결정성 유지 조건: 세그먼트 표 값은 같아야 한다).

## 3. FILE_END 는 있는데 Tail 이 틀리거나 잘린 파일
- options: (a) FILE_END 를 살리고 Tail 만 다시 쓴다(판정 ok) / (b) Tail 까지 맞아야 닫힌 것으로 보고, FILE_END 도 잘라 낸 뒤 RECOVERED FILE_END 로 다시 닫는다(판정 recovered)
- chosen: (b)
- why: 닫기는 FILE_END + Tail + fdatasync 한 덩어리다. Tail 이 없으면 닫기가 끝나지 않은 것이고, 완료 기준 "무작위 절단 100회 → recovered" 가 Tail 안을 자른 경우에도 성립한다. 복구가 중간에 끊겨 Tail 이 잘려도 다시 돌면 같은 바이트가 나온다.
- effect: `recoverFile` 은 Tail 까지 정상인 파일만 `closed=true`(손대지 않음)로 둔다.

## 4. 5초 상한을 가짜 시계로 시험하는 방법
- options: (a) 시계 주입 API(setClock 등)를 더한다 / (b) PRD 의 `tick(now)` 를 시계 입력으로 쓰고 `writeFrame` 안 검사는 실제 단조 시계를 쓴다 — 시험은 실제 시계보다 한 시간 앞선 가짜 시각으로 `tick` 을 부른다
- chosen: (b)
- why: PRD R2.8 API 에 없는 표면을 늘리지 않는다. 가짜 시각이 실제보다 앞서 있으면 writeFrame 안의 실제 시계 검사는 상한에 닿지 않아 부하에 흔들리지 않는다.
- effect: 동기화 횟수는 `durableUs()` 변화로 센다. 상한 비교는 "마지막 동기화 뒤 경과 ≥ 상한"(Segment 5초 · Second 1초), 쓸 것이 없으면 동기화하지 않는다.

## 5. 헤더 검사 순서(어떤 변조가 BadHeader 이고 어떤 것이 HeaderAuthFailed 인가)
- options: (a) 모든 형식 검사를 태그 앞에 / (b) 키 유도에 필요한 형식(magic · version · header_size · suite · kdf)과 태그 밖의 끝 16B 만 태그 앞에서 보고, kind · reserved · 0 채움은 태그가 맞은 뒤에 본다
- chosen: (b)
- why: 완료 기준 "헤더 각 필드 1바이트 변조 → HeaderAuthFailed" 에 가장 가깝다. 태그가 덮는 필드는 변조되면 태그 실패로 드러난다. 형식 필드는 키를 고를 수조차 없어 BadHeader(version 은 BadVersion — BadHeader 의 하위 형식)로 거절한다.
- effect: `key_id` 변조는 보통 다른 DEK 를 찾아 `KeyMissing`(검증기 판정 key_missing)이 된다 — 같은 DEK 를 주는 resolver 면 HeaderAuthFailed.

## 6. 검증기의 열린 파일 앵커 판정
- options: 표의 "incomplete … 앵커에 못 미침" 과 "tampered … last_seq 가 작음" 이 열린 파일에서 겹친다
- chosen: 인증된 마지막 seq 가 앵커 last_seq 보다 작으면 tampered(완료 기준 "앵커 last_seq 보다 짧음 → tampered"), seq 는 닿았지만 정상 끝이 앵커의 durable 오프셋에 못 미치면 incomplete, 둘 다 닿으면 ok_open
- why: 완료 기준 문장을 그대로 따르고, 표의 두 줄을 서로 다른 조건(seq · 오프셋)에 나눠 맞췄다.
- effect: `FileAnchor{open, last_seq, file_end_tag, durable_offset}` — 닫힌 파일은 `open=false` + rec.file_close 값.

## 7. 시험 도구를 세 시험 파일이 나눠 쓰는 방법
- options: (a) `tests/test_util.h` 에 넣는다 / (b) block_test.cpp 에 정의하고 다른 두 파일은 선언만 둔다 / (c) 파일마다 복사
- chosen: (b)
- why: `test_util.h` 는 이 카드의 쓰기 소유 밖이다. 주고받는 형식은 라이브러리 형식(DataKey · FileSummary · Record …)뿐이라 ODR 문제가 없다.
- effect: c38 이 어댑터를 지울 때 `test_util.h` 의 `writeTestFile`(옛 어댑터 사용)과 함께 이 도구를 `test_util.h` 로 옮기면 된다.

## 8. 이 카드 밖에서 바뀌어야 할 것(기록만)
- `FsyncPolicy::None` 은 R2.3 에서 "NVR_INSECURE_DEV 시험 모드만" 이지만 막지 않았다 — 설정에서 정책을 고르는 곳(Recorder, 카드 S5)이 운영 빌드에서 `none` 을 거절하는 편이 맞다. 시험은 이 값을 쓴다.
- 소비자 이전 순서(결정 1): S5 · S7 · E4 는 리더를 먼저(또는 쓰기와 함께) `BlockReader::open(path, KeyResolver)` 로 옮긴다. `KeyRing::DataKey`(keys.h) 를 `nvr::store::DataKey`(block.h) 로 바꾸는 작은 변환이 필요하다(`key_id` · `suite` · `day` 정수 · `dek`).
- PRD 변경 필요: R2.7 · R2.8 — R2.7 표는 "헤더 필드가 keys.db 의 dek 행(camera · day · suite)과 다름 → tampered" 인데 R2.8 의 `DataKey{key_id, suite, day, dek}` 에 camera 가 없어 검증기가 camera 를 대조할 수 없다. 제안: `DataKey` 에 `nvr::Uuid camera`(clip · rec 의 dek.camera_id)를 더하거나, R2.7 에서 camera 대조를 "호출자가 peekHeader 로 한다" 로 옮긴다. 지금 구현은 suite · day 만 대조한다(day 가 0 이면 대조하지 않는다).
- 이 카드와 관계없는 흔들리는 시험(고치지 않음, 소유 밖): `MediaTicket.IssueVerifyRoundTripAndErrors`(apps/nvr-server/tests/media) — `tamperLastChar` 가 서명 base64url 43번째 글자를 'A'↔'B' 로 바꾸는데 두 값은 패딩 비트(아래 2비트)만 달라, 패딩 비트를 검사하지 않는 디코더가 같은 서명으로 푼다. 서명이 무작위라 약 1/16 확률로 실패한다(이 세션 4번 중 2번). 고칠 곳: base64url 디코더가 0 이 아닌 패딩 비트를 거절하거나(nvrcore encoding / media ticket), 시험이 가운데 글자를 바꾼다. `MediaServerTest.LiveLatencyP99IsRecorded` 도 빌드 부하 중 한 번 p99 108.9 ms(기준 100 ms)로 실패했고 단독 재실행 3번은 통과했다.
- 2차 시도에서 본 다른 흔들림(모두 소유 밖, 기록만): 통합 병합 검사를 깨뜨린 `MediaServerTest.LiveLatencyP99IsRecorded`(p99 182 ms, 라이브 경로) ·
  `LiveHub.SlowConsumerSkipsToNextIdrWithoutAffectingOthers`(부하 시간 초과) · `Recorder.StartRecoversTruncatedOpenFile`(UTC 00:00~00:05 에 돌면
  `t0 = now − 300초` 부터 넣은 11초가 자정을 넘어 파일이 3개가 된다 — 고칠 곳: 시험이 t0 를 자정에서 떨어진 시각으로 잡는다,
  `apps/nvr-server/tests/record/recorder_test.cpp:147`). 셋 다 nvrstore v2 코드와 무관하고 따로 돌리면 통과한다.
- (이전 시도의 찌꺼기 `libs/nvrstore/tests/build/` 는 되돌림 커밋 638fd53 으로 이미 사라졌고, 이번 시도는 만들지 않았다.)
