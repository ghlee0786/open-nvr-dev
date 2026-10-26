# 실 카메라 현장 시험 결과 — 2026-10-26

`scripts/real-camera-smoke.ps1 -Client` 이 같은 LAN 의 실제 ONVIF 카메라 3대로 Dev 판 nvr-server(포트 슬롯 14)를 돌려 확인한 결과다.
시작 2026-10-26 08:39 · 걸린 시간 15분 · 녹화 대기 90 초 · 세그먼트 10 초 · 실패 0 건. 실 카메라가 있어야 하므로 ctest 에는 넣지 않는 수동 · 현장 시험이다.
카메라 계정은 저장소 밖 `cameras.local.json` 에서만 읽고 이 문서 · 로그에 쓰지 않는다.

## 요약

| 카메라 | 모델 | WS-Discovery · ONVIF 조사 | REST 등록 | 라이브(Media) | 녹화(세그먼트 · REC) | 재생(1x · seek) | 이벤트 구독(PullPoint) | PTZ 이동 · 원위치 |
|---|---|---|---|---|---|---|---|---|
| real-66 (192.168.202.66) | TX-P5236N20R | 통과 | 통과 | 통과 | 통과 | 통과 | 통과 | 통과 |
| real-108 (192.168.202.108) | Dahua IPC-HFW1230S | 통과 | 통과 | 통과 | 통과 | 통과 | 통과 | 해당 없음 |
| real-109 (192.168.202.109) | Dahua IPC-HFW1230S | 통과 | 통과 | 통과 | 통과 | 통과 | 통과 | 해당 없음 |

## real-66 — TX-P5236N20R (192.168.202.66)

| 항목 | 결과 | 측정값 | 실패 이유 · 비고 |
|---|---|---|---|
| (a) WS-Discovery · ONVIF 조사 | 통과 | TRUEN Co., Ltd. TX-P5236N20R · 펌웨어 V13.312B15_T100 · 프로파일 8개(스트림 URI 8) · 녹화 h264 1920×1080 · 라이브 h264 720×480 · PTZ 있음 · PullPoint 있음 · 시각 오차 65013 ms · WS-Discovery 응답 · 조사 643 ms(ok) |  |
| (b) REST 등록 | 통과 | id d16e2800-2b9b-4c19-ba69-0c7191fcd0ef · 연속 녹화 · 세그먼트 10 초 |  |
| (c) 라이브(Media) | 통과 | 첫 프레임 47 ms · h264 1920×1080 · 30.0 fps · 서버 내부 지연 p50 0.1 ms(최대 46.8) · 프레임 시각 대비 -8 ms · 프레임 242(키 4) |  |
| (d) 녹화(세그먼트 · REC) | 통과 | 녹화 구간 1개 · 90 초(기대 약 90 초) · recording_state recording(gap 0 회) · 수집 채널 streaming |  |
| (e) 재생(1x · seek) | 통과 | 첫 프레임 16 ms(시작 오차 0 ms) · 1x 진행 비율 0.99 · 프레임 181 · seek 첫 프레임 15 ms(오차 0 ms) |  |
| (f) 이벤트 구독(PullPoint) | 통과 | 알림 18건 · 토픽 AudioAnalytics/Audio/DetectedSound, Device/Trigger/DigitalInput, Device/Trigger/Relay, RecordingConfig/JobState · 구독 있음 |  |
| (g) PTZ 이동 · 원위치 | 통과 | 전 pan 0.0 → 이동 pan 0.103888892 → 원위치 pan 0.0(AbsoluteMove) |  · 서버 PTZ REST 없음 — 카메라에 ONVIF 로 직접 |

## real-108 — Dahua IPC-HFW1230S (192.168.202.108)

| 항목 | 결과 | 측정값 | 실패 이유 · 비고 |
|---|---|---|---|
| (a) WS-Discovery · ONVIF 조사 | 통과 | Dahua IPC-HFW1230S · 펌웨어 2.680.11LC000.0.R, Build Date 2019-05-24 · 프로파일 4개(스트림 URI 4) · 녹화 h264 1920×1080 · 라이브 h264 704×480 · PTZ 없음 · PullPoint 있음 · 시각 오차 -12029 ms · WS-Discovery 응답 · 조사 2660 ms(ok) |  |
| (b) REST 등록 | 통과 | id 23965e7d-42f9-4122-8d75-a8560b9334d2 · 연속 녹화 · 세그먼트 10 초 |  |
| (c) 라이브(Media) | 통과 | 첫 프레임 31 ms · h264 1920×1080 · 25.0 fps · 서버 내부 지연 p50 0.7 ms(최대 32.1) · 프레임 시각 대비 -70 ms · 프레임 201(키 8) |  |
| (d) 녹화(세그먼트 · REC) | 통과 | 녹화 구간 1개 · 90 초(기대 약 90 초) · recording_state recording(gap 0 회) · 수집 채널 streaming |  |
| (e) 재생(1x · seek) | 통과 | 첫 프레임 47 ms(시작 오차 0 ms) · 1x 진행 비율 1.0 · 프레임 150 · seek 첫 프레임 0 ms(오차 0 ms) |  |
| (f) 이벤트 구독(PullPoint) | 통과 | 알림 40건 · 토픽 Monitoring/OperatingTime/LastClockSynchronization, Monitoring/OperatingTime/LastReboot, Monitoring/OperatingTime/LastReset, Monitoring/ProcessorUsage · 구독 있음 |  |
| (g) PTZ 이동 · 원위치 | 해당 없음 |  | 카메라에 PTZ 노드가 없다 |

## real-109 — Dahua IPC-HFW1230S (192.168.202.109)

| 항목 | 결과 | 측정값 | 실패 이유 · 비고 |
|---|---|---|---|
| (a) WS-Discovery · ONVIF 조사 | 통과 | Dahua IPC-HFW1230S · 펌웨어 2.680.11LC000.0.R, Build Date 2019-05-24 · 프로파일 2개(스트림 URI 2) · 녹화 h264 1920×1080 · 라이브 h264 704×480 · PTZ 없음 · PullPoint 있음 · 시각 오차 -30765 ms · WS-Discovery 응답 · 조사 2591 ms(ok) |  |
| (b) REST 등록 | 통과 | id 7713a650-03ba-4ba1-824d-89cc5cfaa9a2 · 연속 녹화 · 세그먼트 10 초 |  |
| (c) 라이브(Media) | 통과 | 첫 프레임 15 ms · h264 1920×1080 · 30.0 fps · 서버 내부 지연 p50 0.1 ms(최대 67.9) · 프레임 시각 대비 -48 ms · 프레임 242(키 8) |  |
| (d) 녹화(세그먼트 · REC) | 통과 | 녹화 구간 1개 · 90 초(기대 약 90 초) · recording_state recording(gap 0 회) · 수집 채널 streaming |  |
| (e) 재생(1x · seek) | 통과 | 첫 프레임 78 ms(시작 오차 10 ms) · 1x 진행 비율 0.99 · 프레임 180 · seek 첫 프레임 0 ms(오차 0 ms) |  |
| (f) 이벤트 구독(PullPoint) | 통과 | 알림 32건 · 토픽 Monitoring/OperatingTime/LastClockSynchronization, Monitoring/OperatingTime/LastReboot, Monitoring/OperatingTime/LastReset, Monitoring/ProcessorUsage · 구독 있음 |  |
| (g) PTZ 이동 · 원위치 | 해당 없음 |  | 카메라에 PTZ 노드가 없다 |

## 클라이언트(헤디드) — 라이브 2×2

| 카메라 | 타일 |
|---|---|
| real-66 | T1 까지 806 ms |
| real-108 | T1 까지 0 ms |
| real-109 | T1 까지 0 ms |

![라이브 2×2](real-camera-smoke-2026-10-26-client.png)

## 측정 방법

- (a) 서버 `POST /api/v1/discovery/scan`(멀티캐스트 + 카메라마다 유니캐스트 3702) 응답에 카메라 IP 가 있는지, `POST /api/v1/discovery/probe` 10단계(시각 · 장치 · 서비스 · 미디어 · 인코더 · PTZ · 영상 · 이벤트 · IO · 녹화)의 결과. 시각 오차는 카메라 시계 − 서버 시계.
- (b) 조사 결과 + 계정으로 `POST /api/v1/cameras` → `PUT …/recording`(연속).
- (c) `media-endpoint?mode=live` 티켓으로 Media 에 붙어 `OPEN_LIVE`(main) 부터 첫 FRAME(`CATCH_UP` 제외)까지 시간, 8초 동안의 프레임 시각으로 fps, FRAME 시각 확장의 `tx_us − rx_us`(서버 내부 지연), 이 PC 시계 − 프레임 시각(같은 PC 라 수집 → 송신 경로 지연의 근삿값).
- (d) 녹화 대기 뒤 `/api/v1/recordings/timeline` 구간(색인에 오른 = 닫힌 세그먼트) 합이 세그먼트 둘 이상인지, SSE `recording_state` 마지막 값이 `recording` 인지, `/cameras/{id}/diagnostics` 녹화 채널이 `streaming` 인지.
- (e) `media-endpoint?mode=playback` 로 첫 구간 + 2초에서 `OPEN_PLAYBACK`(1x) — 첫 프레임 시간, 벽시계 대비 프레임 시각 진행 비율(0.8~1.25), 구간 가운데로 `CONTROL seek` 뒤 첫 프레임 시간 · 목표 시각 오차(3초 이내).
- (f) 서버의 PullPoint 구독기가 받은 알림(서버 로그 `onvif.notification`)이 있는지. 받은 알림은 아직 이벤트 저장소에 잇지 않아 로그로 본다.
- (g) 서버에 PTZ REST 가 아직 없어(클라이언트 PTZ 패널은 '서버 준비 중') 카메라에 ONVIF `ContinuousMove`(pan 0.3, 0.6초) → `Stop` → `AbsoluteMove`(원래 위치)를 직접 보내고 `GetStatus` 로 위치를 비교한다.
