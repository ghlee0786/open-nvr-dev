# 결정 기록 — factory f-20261025-175153-48a6 c1: M3(GOP 캐시 상한 · CATCH_UP · 라이브 prefetch/CONTROL)

출발점은 태그 `harness/cancelled/t-20261025-123418-6d11` 의 코드다(`git diff main...<태그> -- apps libs` 를 그대로 적용 — 그 뒤 main 에서 이 경로들이 바뀌지 않아 충돌 없이 얹혔다). 그 태그의 결정 1~5(생성자 기본 인자 · 100 ms 는 표본 여럿 가운데 가장 빠른 값 · 누수는 순서로 판정 · 조인 버스트를 작게 · 소유 밖 시험은 손대지 않음)는 그대로 잇는다(pattern: reuse). 아래는 이번에 새로 갈린 곳이다.

## 0. 이전 PC 의 커밋 208a256 · 17afec9 와의 관계(작업 중 더해진 지시)
- options: ① 17afec9 를 다시 옮겨 씀 ② 이미 얹은 태그 코드를 유지
- chosen: ② — 확인해 보니 같은 것이다. `git diff 17afec9^ 17afec9` 와 지금 작업 트리의 `git diff main` 을 소스 경로(src/live · media_server.cpp/.h · nal.cpp/.h · tests/live)에서 +/- 줄 단위로 비교하면 똑같다(`SAME`). 다른 것은 시험뿐이다: 17afec9 는 소유 밖 `media_tls_test.cpp` · `media_perf_test.cpp` · `nal_test.cpp` 를 고쳤고, 여기서는 그 대신 `media_live_control_test.cpp`(조건 대기 · 순서 판정 · 가장 빠른 표본) · `nal_reorder_test.cpp` 에 두었다. main 의 TLS · 판 분리 · 새 화면 틀과는 이 경로에서 겹치는 곳이 없어 새로 쓴 소스는 없다. (pattern: reuse)
- effect: 되돌림 원인이던 시험만 바뀌었다. 빈 포트는 `MediaServerTest` 픽스처(`media_env.h`)가 이미 포트 0 으로 열고 `server_->port()` 를 쓰므로 고정 포트가 없다.

## 1. `spsMaxReorder()` 가 재정렬 수를 모를 때 0 을 내나, '없음'을 내나
- options: ① 목표 문구대로 int 를 돌려주고 모르면 0, STREAM_INFO 에 늘 `reorder` ② `std::optional<int>` 로 모르면 nullopt, STREAM_INFO 에서 `reorder` 를 뺀다(앞 시도와 같음)
- chosen: ② — H.265 는 SPS 본문에 늘 있으므로 값이 나오고, H.264 에서 VUI bitstream_restriction 이 없을 때만 빠진다.
- why: PRD R13.5 표 20번이 `"reorder"?` 를 "모르면 없음" 으로 정했고, 클라이언트 쪽 R18.2 는 "reorder 가 0 이 아니면 그 값만큼 허용(가정하지 않는다)" 이다. 모를 때 0 을 보내면 B-프레임 카메라(H.264 규격상 빠지면 추정값은 0 이 아니라 MaxDpbFrames)를 '재정렬 없음' 으로 속이게 된다. 계약(PRD)은 c3 만 고칠 수 있고 c1 은 계약을 바꾸지 않는 것이 원칙이다. (pattern: follow-recommended)
- effect: 클라이언트는 `reorder` 가 없으면 '모름' 으로 다룬다. 목표 문구처럼 늘 0 을 싣게 바꾸려면 `media_server.cpp` 의 `liveInfo` 에서 `j["reorder"] = r.value_or(0)` 로 한 줄만 바꾸면 된다(PRD 표도 같이 고쳐야 한다).

## 2. 조인 버스트 시험의 CATCH_UP 크기
- options: ① 앞 시도의 29 × 24 KiB(≈700 KiB) ② 29 × 8 KiB(≈230 KiB)
- chosen: ② — 목표가 "조인 버스트 크기는 2 MiB 보다 넉넉히 작게" 를 요구했다.
- why: 새 코드에서도 실시간 프레임은 CATCH_UP 뒤에 줄 서므로, 루프백 쓰기가 부하로 300 ms 넘게 밀리면 정당하게 버려진다. 버스트가 작을수록 그 위험이 준다. 230 KiB 는 루프백 소켓 버퍼(64 KiB 안팎)보다 커서 송신 큐에 실제로 쌓이는 상황은 그대로 만든다. (pattern: speed · verify)
- effect: 크기는 `media_live_control_test.cpp` 의 `8 * 1024` 하나로 바꾼다.

## 3. app/server.cpp 의 설정 배선
- options: ① 이 카드에서 고침 ② c3 에 맡김
- chosen: ② — 목표가 "app/server.cpp 는 고치지 않는다(c3 가 cfg.live.gop_cache_max_ms 를 넘긴다)" 로 정했다.
- effect: **소유 밖에서 고칠 것(c3)**: `apps/nvr-server/src/app/server.cpp` 의 `live::LiveHub hub(sessions);` → `live::LiveHub hub(sessions, cfg.live.gop_cache_max_ms);`. 그 전에는 기본값 2000 ms(PRD 기본값)로 돈다.
