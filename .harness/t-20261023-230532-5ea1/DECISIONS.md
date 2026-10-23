# 분기점 기록 — c8 (LiveHub · 재생 엔진 · Media 서버 · 재생 REST)

## 1. LiveHub 의 전달 스레드 모양
- options: (a) 수집 스레드(onFrame)에서 바로 Consumer 호출 (b) 허브 전달 스레드 하나 (c) 구독자마다 전달 스레드 하나
- chosen: (c) 구독자마다 스레드 + 채널별 링 버퍼 · 구독자별 커서
- why: 느린 소비자가 수집 · 녹화 경로나 다른 구독자를 막지 않아야 한다(PRD R3.4 4, 시험 조건). (a)(b) 는 한 소비자가 멈추면 모두 멈춘다.
- effect: 시청자 수만큼 스레드가 생긴다(64채널 × 수 명이면 수백 개). 많아지면 `LiveHub::run` 을 스레드 풀 + 구독자별 strand 로 바꾸면 되고 공개 API 는 그대로다.

## 2. "1초 넘게 밀림" 을 무엇으로 재나
- options: (a) 프레임 ts 차이(최신 − 커서) (b) 허브 도착 시각부터 잰 대기 시간, 단 구독 직후 GOP 캐시는 구독 시각부터
- chosen: (b)
- why: (a) 로 재면 GOP 가 1초보다 긴 카메라에서 새 구독자의 GOP 캐시가 곧바로 "밀림" 으로 버려져 GOP 캐시의 목적(즉시 시작)이 깨진다.
- effect: `live_hub.cpp` 의 `kMaxLag` · `lag` 계산 한 곳.

## 3. 녹화 공백에서 재생 시계를 기다리게 할지
- options: (a) 실제 공백 길이만큼 기다림 (b) 모든 카메라가 공백이면 시계를 다음 녹화로 옮김(하나라도 재생 중이면 그대로)
- chosen: (b)
- why: 단일 카메라 재생에서 몇 분 공백을 화면 없이 기다리는 것은 NVR 관례에 맞지 않고, 여러 대일 때는 한 시계를 지켜야 한다(R4 동기 재생).
- effect: `PlaybackSession::run` 의 `!active` 분기. GAP 메시지는 두 경우 모두 그대로 보낸다.

## 4. GAP 으로 볼 간격
- options: 프레임 간격보다 큰 모든 틈 / spans 와 같은 2초
- chosen: 2초 이상(spans 병합 기준과 같음)
- why: 타임라인에 공백으로 보이는 곳과 GAP 이 일치해야 클라이언트 표시가 어긋나지 않는다.
- effect: `playback_session.cpp` 의 `kGapUs`.

## 5. 재생 하한(재생 시간 제한) 근처의 IDR
- options: (a) 요청 시각 앞 IDR 이 하한보다 이르면 그대로 보내고 display_from_us 로 숨김 (b) 하한보다 이른 프레임은 절대 보내지 않음(하한 뒤 첫 IDR 부터)
- chosen: (b)
- why: 재생 제한은 보안 기능이다. (a) 는 수정된 클라이언트가 최대 1 GOP 를 볼 수 있다.
- effect: 하한 바로 뒤로 seek 하면 다음 IDR 까지 화면이 늦게 뜬다. `CameraReader::reset` · fill 함수들의 `floor_` 비교.

## 6. 역재생(−1·−2·−4) GOP 를 보내는 때
- options: GOP 마지막 프레임 시각에 / 한 GOP 길이만큼 앞서
- chosen: 한 GOP 길이만큼 앞서(`due = last + (last − first)`)
- why: 클라이언트는 GOP 를 다 디코딩해야 거꾸로 보여 줄 수 있으므로, 앞 GOP 를 다 보여 주기 전에 받아야 끊기지 않는다.
- effect: `fillReverseGop` 의 `due` 한 줄.

## 7. 타임라인의 events 표시 · 이벤트 검색과 재생 제한
- options: 타임라인 events 에 EVENT 권한도 요구 / PLAYBACK 만으로 표시. 이벤트 검색도 재생 제한으로 자름 / 자르지 않음
- chosen: 타임라인 events 는 PLAYBACK 카메라에 대해 (재생 제한으로 자른 구간 안에서) 보여 준다. 이벤트 검색(/events)은 EVENT 권한으로만 거르고 재생 제한으로 자르지 않는다.
- why: 계약은 타임라인을 PLAYBACK, 이벤트 검색을 EVENT 로 정했고, "재생 제한 이전 구간은 잘라 낸다" 는 녹화(타임라인 · 달력)에 대한 것이다.
- effect: `routes.cpp` 의 `timeline` · `events`. 바꾸려면 카메라 권한 비트 검사 한 줄씩.

## 8. /events 에서 cameras 를 주지 않았을 때의 카메라 목록
- options: (a) nvr.db cameras 를 읽음(계약 시그니처에 Database 가 없음) (b) recindex events 의 DISTINCT camera_id 를 권한으로 거름
- chosen: (b). cameras 를 명시했는데 모두 권한 밖이면 403, 명시하지 않았고 권한 있는 카메라가 없으면 빈 목록 200.
- why: `registerRoutes(ApiServer&, RecIndex&, PermissionEvaluator&)` 시그니처(계약 8)를 지키면서 커서 · limit 의미를 그대로 쓰려면 질의 전에 카메라 목록을 넣어야 한다.
- effect: `routes.cpp` 의 `column()` 이 R2.3 스키마(계약)에 직접 읽기 질의를 한다(이벤트 id → camera_id 도). RecIndex 가 FULLMUTEX 로 열려 있어 같은 연결을 써도 안전하다. **바꿀 곳(다른 카드 소유)**: `libs/nvrstore` 의 RecIndex 에 `eventById` · `eventCameras` 를 더하면 이 직접 질의를 지울 수 있다.

## 9. 확인(ack)의 acked_by
- options: user_id / username
- chosen: username
- why: 이벤트 목록에서 사람이 읽는 값이고, 감사 로그에는 둘 다 남는다.
- effect: `routes.cpp` 의 `ack` 한 줄.

## 10. Media 에서 없는 카메라
- options: not_found / forbidden
- chosen: forbidden
- why: MediaDeps 에 Database 가 없어 없는 카메라와 권한 없는 카메라를 가를 수 없고(cameraPerms 가 둘 다 0), 존재 여부를 흘리지 않는 쪽이 안전하다.
- effect: `media_server.cpp` 의 `openLive` · `openPlayback`.

## 11. 재생으로 보내는 트랙
- options: 모든 FRAME 레코드 / 비디오 트랙만
- chosen: 비디오 트랙만
- why: R13 FRAME 에 트랙 구분이 없어 한 stream_id 에 오디오를 섞으면 클라이언트 디코더가 혼동한다. 1단계 녹화는 record_audio=false 가 기본이다.
- effect: `CameraReader` 의 `r.track == nvr::Track::Video` 검사.

## 12. 재생 감사 로그
- options: Media 서버에서 재생 시작을 감사 로그에 남김 / 남기지 않음
- chosen: 남기지 않음
- why: 계약 8 의 MediaDeps 에 AuditLog 가 없다(계약 시그니처를 바꿀 수 없다).
- effect: R8.5 "재생" 감사가 필요하면 MediaDeps 에 `auth::AuditLog*` 를 더하는 계약 변경이 필요하다(c10 · 계약 소유자).

## 13. 합성 녹화의 rec_files.path
- options: file_id 를 미리 짐작 / 행을 만든 뒤 path 를 직접 UPDATE
- chosen: 행을 만든 뒤 시험 코드에서 UPDATE
- why: `RecIndex::createFile` 이 path 를 받아야 id 를 주는데 경로는 id 로 정해진다(recFilePath). RecIndex 에 path 를 고치는 메서드가 없다.
- effect: 시험(`tests/playback/synth.cpp`)만의 일이다. Recorder(c7)도 같은 문제를 만나므로 nvrstore 에 `updateFilePath` 를 더하는 것을 권한다(다른 카드 소유).
