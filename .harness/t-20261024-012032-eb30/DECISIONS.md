# DECISIONS — c3 리소스 측정(이 PC: PDH · DXGI / 서버: health)

## 1. 서버 health 응답에 CPU · 메모리 · 볼륨 키가 아직 없다 — fromHealthJson 이 읽을 키 모양
- options: (a) 현재 응답(kcrypto_state · cameras · recording · role · epoch)만 읽고 모두 -1 · (b) PRD 표("CPU · 메모리 · 볼륨")에 맞춰 키 모양을 정해 읽고, 없으면 -1 · (c) BLOCKED
- chosen: (b) — `cpu`(숫자 또는 {percent}) · `memory`/`ram`({percent, used_bytes, total_bytes, free_bytes|available_bytes}) · `volumes`([{path|id, percent|used_pct, total_bytes, used_bytes|free_bytes|available_bytes}]) · `net`/`network`(숫자 또는 {percent, rx_bps, tx_bps, bandwidth_bps}, 비트/초) · `gpu`(숫자 또는 {percent}). 숫자가 아닌 값은 없는 것으로 본다.
- why: 서버 코드(apps/nvr-server/**)는 이 카드가 고칠 수 없고, 카드 목표는 "모르는 키 · 빠진 키에 견딘다". 지금 서버 응답은 시험 `FromHealthJson.CurrentServerShape` 대로 다섯 항목 모두 -1('측정 불가')이 된다.
- effect: 서버가 health 에 리소스를 넣을 때 위 키 이름을 쓰면 바로 배지에 나온다. 다른 이름을 쓰면 `apps/nvr-client/src/sysmon/server_health.cpp` 의 `member(...)` 키만 바꾸면 된다. 서버 쪽 필요 변경: `apps/nvr-server/src/app/server.cpp` 의 `GET /api/v1/system/health` 에 위 키를 더한다(이 카드 범위 밖).

## 2. GPU 메모리 표시 — DXGI QueryVideoMemoryInfo 의 CurrentUsage 는 이 프로세스의 사용량
- options: (a) 카드 문구대로 DXGI 만 쓰고 "이 앱 메모리 / 예산" 으로 정직하게 표기 · (b) PDH `\GPU Adapter Memory(*)\Dedicated Usage` 를 더해 시스템 전체 사용량 표시
- chosen: (a)
- why: 카드가 DXGI(QueryVideoMemoryInfo)를 지정했고, 클라이언트 자신의 디코딩 표면 사용량 대비 예산은 그 자체로 의미가 있다. 실제 측정에서 시스템 전체가 아님을 확인했다("이 앱 메모리 0.0 GB / 예산 3.3 GB").
- effect: 시스템 전체 GPU 메모리가 필요하면 `local_resource_sampler.cpp` Probe 에 GPU Adapter Memory 카운터를 더하고 LUID 로 어댑터에 붙이면 된다.

## 3. 계약 밖으로 더한 공개 함수
- options: (a) 계약(start · stop · snapshot · updated, fromHealthJson)만 · (b) `isRunning()` 과 `sysmon/resource_format.h`(clampPercent · formatBytes · formatRate · formatMbps · formatPercent)를 더함
- chosen: (b)
- why: 카드 시험 목록에 "정규화(>100, <0) 함수" 가 있어 clampPercent 는 공개여야 하고, 단위 표기는 이 PC/서버 두 경로가 같이 쓴다. isRunning 은 start/stop 반복 시험과 AppBar 가 상태를 볼 때 쓴다.
- effect: 기존 계약은 그대로라 다른 카드에 영향 없음.
