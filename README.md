<div align="center">

<img src="assets/icons/client/nvr-client.svg" width="96" alt="Open NVR 아이콘">

# Open NVR

**녹화가 1순위인 NVR/VMS — KCMVP 대응 암호 · 이중화 · 수천 채널까지 확장하는 구조**

[![License: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Qt 6.8 LTS](https://img.shields.io/badge/Qt-6.8%20LTS-41CD52?logo=qt&logoColor=white)
![플랫폼: Windows, Linux 계획](https://img.shields.io/badge/%ED%94%8C%EB%9E%AB%ED%8F%BC-Windows%20%C2%B7%20Linux%20%EA%B3%84%ED%9A%8D-555)
![상태: 개발 중](https://img.shields.io/badge/%EC%83%81%ED%83%9C-%EA%B0%9C%EB%B0%9C%20%EC%A4%91-orange)

<img src="docs/readme/hero.svg" width="880" alt="IP 카메라의 메인 스트림은 녹화 노드에서 암호화되어 저장되고, 서브 스트림은 LiveHub 를 거쳐 클라이언트 그리드로 간다">

<em>카메라 → 녹화 노드(암호화 저장) → 클라이언트 그리드: 메인 스트림은 녹화로, 서브 스트림은 라이브로 갈라진다.</em>

</div>

---

## Open NVR 은

IP 카메라 영상을 녹화 · 관제하는 서버와 클라이언트다. 공공기관 납품을 염두에 두고 국가 보안기능 시험에 대비해 설계했다.

- **녹화가 먼저다.** 카메라 연결이 흔들려도 녹화 공백을 최소로, 전원이 나가도 인덱스가 깨지지 않게, 디스크가 차도 서비스가 멈추지 않게 만든다.
- **서버는 영상을 디코딩하지 않는다.** 받은 NAL 을 그대로 암호화 · 저장 · 중계하므로 채널당 CPU 가 적고 화질 손실이 없다.
- **한 실행 파일, 여러 역할.** `nvr-server` 하나가 설정에 따라 관리 · 녹화 · 미디어 · 증인 · 중계 · 보관 역할을 켠다. 작은 현장은 한 대, 큰 현장은 역할별로 나눈다.
- **서버는 헤드리스다.** Windows 서비스 / systemd 로 돌고 화면이 없다. 관리는 클라이언트와 REST API 로 한다.
- **클라이언트는 Qt 6.8 Widgets** 로 만든 관제 프로그램이다. 새 버전을 확인해 알리는 기능(PRD R22.8)은 설계까지이고 아직 들어가지 않았다.

전체가 **C++20**(서버 · 공용 라이브러리 · 클라이언트)이고, 시험용 더미 카메라만 Python 이다.

## 화면

<p align="center"><img src="docs/media/nvr-demo-preview.gif" width="880" alt="시연 미리보기 — 실 카메라 3대 라이브 · 확대 · 재생 · 이벤트"></p>

**[▶ 시연 영상(5분 13초, 실 카메라 3대) — docs/media/nvr-demo.mp4](docs/media/nvr-demo.mp4)**

<p align="center"><a href="docs/media/nvr-demo.mp4"><img src="docs/media/nvr-demo-poster.png" width="880" alt="시연 영상 포스터 — 라이브 2×2 와 실시간 이벤트"></a></p>

장면: 라이브 · 확대 · 재생 · 타임라인 · 배속 · 이벤트 · 설정 · PTZ · 시스템 상태. 같은 LAN 의 실제 ONVIF 카메라 3대로 찍었고 계정 · IP · MAC 은 가렸다.

### 기능 둘러보기

더미 카메라 데모(루프백) 또는 같은 LAN 의 실제 카메라 3대(02~07 — 화면에는 「정문 PTZ · 주차장 · 로비」 같은 중립 이름)로 e2e 시나리오를 돌리며 클라이언트 창만 찍은 GIF 다. 계정 이름 · PC 이름 · LAN 대역 · 볼륨 경로 같은 곳은 찍을 때 칠했다. 두 번째 모니터가 있어야 하는 멀티 모니터 등 나머지 파트는 찍는 대로 더한다.

#### 로그인 · 카메라 첫 등록

서버가 찾은 ONVIF 카메라를 고르거나 IP 를 직접 넣고, 공통 계정으로 기능 조사를 한 번에 할 수 있습니다. 계정이 틀린 카메라는 멈춰 기다리고, 계정을 다시 넣으면 다시 조사합니다.

<p align="center"><img src="docs/media/features/01-first-install.gif" width="880" alt="로그인 · 카메라 첫 등록"></p>

#### 라이브 그리드 · 칸 병합

4 · 9 · 16 분할을 한 번에 바꾸고, 편집 화면에서 칸을 끌어 합치거나 되돌릴 수 있습니다.

<p align="center"><img src="docs/media/features/02-grid.gif" width="880" alt="라이브 그리드 · 칸 병합"></p>

#### 타일 확대

칸을 최대화하면 칸 크기에 맞는 더 높은 해상도 스트림으로, 복원하면 다시 작은 스트림으로 돌아갑니다.

<p align="center"><img src="docs/media/features/03-tile-state.gif" width="880" alt="타일 확대"></p>

#### PTZ

라이브에서 PTZ 카메라를 고르면 방향 · 줌을 조작하고 카메라에 저장된 프리셋으로 이동할 수 있습니다.

<p align="center"><img src="docs/media/features/04-ptz.gif" width="880" alt="PTZ"></p>

#### 실시간 이벤트

카메라 이벤트가 오른쪽 패널에 새것부터 쌓입니다.

<p align="center"><img src="docs/media/features/05-live-events.gif" width="880" alt="실시간 이벤트"></p>

#### 녹화 재생

녹화된 영상을 타임라인에서 골라 재생하고 배속을 바꿀 수 있습니다.

<p align="center"><img src="docs/media/features/06-playback.gif" width="880" alt="녹화 재생"></p>

#### 동기 재생

여러 카메라를 같은 시각에 맞춰 함께 재생할 수 있습니다.

<p align="center"><img src="docs/media/features/07-sync-playback.gif" width="880" alt="동기 재생"></p>

#### 이벤트 검색

기간 · 요일 · 매일 시각대 · 이벤트 유형으로 조건을 정해 검색하고, 결과를 카드나 목록으로 바꿔 볼 수 있습니다.

<p align="center"><img src="docs/media/features/08-event-search.gif" width="880" alt="이벤트 검색"></p>

#### 이벤트 규칙

카메라 연결 같은 트리거와 감사 경보 · 웹훅 동작으로 규칙을 만들 수 있습니다. 저장 전에 최근 실제 이벤트로 시험 실행해 조건이 맞는지 확인할 수 있고, 이때 동작은 실제로 나가지 않습니다.

<p align="center"><img src="docs/media/features/09-event-rules.gif" width="880" alt="이벤트 규칙"></p>

#### 지도(E-map)

지역 지도에 카메라를 끌어다 놓고 방향과 시야각을 정해 저장할 수 있습니다. 지도에서 카메라를 누르면 미리보기가 열립니다.

<p align="center"><img src="docs/media/features/10-emap.gif" width="880" alt="지도(E-map)"></p>

#### 사용자 · 권한

계정을 추가하고, 비밀번호를 초기화하고(본인 확인 · 사유), 계정을 비활성으로 바꿀 수 있습니다. 프로파일별로 카메라 · 지역 · 그룹 권한을 표로 보고, 감사자 프로파일은 다른 프로파일과 함께 줄 수 없습니다.

<p align="center"><img src="docs/media/features/11-users-roles.gif" width="880" alt="사용자 · 권한"></p>

#### 직무 분리 감사

감사 기록은 감사자만 볼 수 있고 시스템관리자도 열 수 없습니다.

<p align="center"><img src="docs/media/features/12-audit.gif" width="880" alt="직무 분리 감사"></p>

#### 저장소

저장소 화면에서 카메라별 보존 예측 · 볼륨 · 키를 확인할 수 있습니다.

<p align="center"><img src="docs/media/features/13-storage.gif" width="880" alt="저장소"></p>

#### 탭 순환

탭을 정해진 시간마다 자동으로 돌리고, 화면에 있는 카메라에 이벤트가 오면 순환이 잠시 멈춥니다.

<p align="center"><img src="docs/media/features/14-tab-rotation.gif" width="880" alt="탭 순환"></p>

#### 화면 잠금

Ctrl+Alt+L 로 화면을 잠그고, 서버가 비밀번호를 확인해야 풀립니다.

<p align="center"><img src="docs/media/features/15-shortcuts-lock.gif" width="880" alt="화면 잠금"></p>

## 지금 되는 것 — 1차 운영본 (2026-11-29, main)

<p align="center"><img src="docs/images/client-live-2x2.png" width="880" alt="클라이언트 라이브 작업 공간 — 실제 카메라 3대를 2×2 그리드에 띄우고 오른쪽에 실시간 이벤트 목록"></p>

<em>같은 LAN 의 실제 ONVIF 카메라 3대를 등록해 라이브 2×2 로 띄운 클라이언트(2026-11-26, 계정 이름은 가림). 오른쪽은 실시간 이벤트, 아래는 노드 · 연결 · 녹화 · 디코더 · 암호 모듈 상태.</em>

아래는 main 의 코드와 시험으로 확인되는 것만 적었다. 근거 칸의 경로가 그 기능의 코드 · 시험이다.

| 기능 | 되는 것 | 근거(main) |
|---|---|---|
| 실 카메라 | WS-Discovery · ONVIF 조사 · REST 등록 · 라이브 · 녹화 · 재생(1x · seek) · 이벤트 구독(PullPoint) · PTZ 이동과 원위치 — 실제 카메라 3대(TRUEN · Dahua) 실패 0 · 카메라 추가 마법사의 조사는 동기 조사(`POST /discovery/probe`)로 경과 시간 · 취소 · 시간 초과를 보임 · 카메라 비밀번호가 틀리면 조사 · GOP 적용은 첫 인증 실패에서 멈추고, 이벤트 구독(PullPoint)은 RTSP 재연결처럼 간격을 두고 다시 시도하며, RTSP 수집 · PullPoint · GOP 적용이 카메라마다 인증 시도 한도 하나를 함께 씀(한도가 차면 GOP 적용은 「인증 실패」 가 아니라 `auth_locked` 로 알림 — 카메라 계정 잠금 방지) · 카메라 목록에 카메라가 알린 ONVIF Scopes 위치로 제안 지역(`suggested_region_id`)을 담아 지역 배치 화면이 씀 · 카메라 추가 마법사는 서버의 `auth_failed` 로 「인증 실패」 를 보이고 다시 조사하지 않으며, GOP 적용이 카메라 인증 한도에 걸리면(`auth_locked`) 잠김을 따로 보임 | [`docs/cert/real-camera-smoke-2026-11-26.md`](docs/cert/real-camera-smoke-2026-11-26.md) · [`scripts/real-camera-smoke.ps1`](scripts/real-camera-smoke.ps1) · `apps/nvr-client/tests/screens_discovery/discovery_wizard_test.cpp`(`DiscoveryWizardTest.SyncProbeShowsElapsedThenResult` · `SyncProbeCancelAndTimeout`) · `apps/nvr-server/tests`(`OnvifProbeTest.WrongPasswordStopsAfterFirstAuthFailure` · `OnvifProbeTest.EncoderGovStopsAfterFirstAuthFailure` · `OnvifPullPoint.AuthFailuresWaitLikeRtspReconnect` · `Ingest.AuthRejectionsAcrossRtspAndPullPointShareOneLimit` · `OnvifProbeTest.EncoderRouteReportsCameraAuthLockSeparately` · `OnvifPullPoint.BusyAuthBudgetIsNotReportedAsAuthFailure`) · `ApiTest.CameraCarriesSuggestedRegionFromScopesLocation` · `apps/nvr-client/tests/screens_discovery`(`DiscoveryWizardTest.ServerAuthFailedShowsAuthFailureWithoutAutoReprobe` · `DiscoveryWizardTest.GopApplyAuthLockedShowsCameraLocked`) |
| 라이브 · 녹화 · 재생 | 그리드 라이브(하드웨어 디코딩) · 암호화 녹화 · 타임라인 재생 · 타임라인 응답에 카메라별 녹화 시작 시각(`recording_since_us`, 서버) · 두 노드에서 녹화 위치 표(어느 노드가 언제 녹화했나)를 Active 가 모아 타임라인이 다른 노드 구간을 합치고, 재생 endpoint 를 구간마다 그 노드로 나눔(서버) · 재생 차선에서 녹화 시작 전은 장애 공백이 아니라 「없음」, 녹화 막대 최소 폭 3px · 분할을 줄이면 넘친 카메라를 숨겨 두고 늘리면 빈 칸에 되돌림 · 녹화기: IDR 없이 320 MiB 를 넘으면 파일을 닫고 다음 IDR 부터 · 볼륨 쓰기 오류면 그 볼륨을 빼고 카메라를 예비 볼륨으로(그 볼륨을 다시 받아들이면 쓰다 버린 파일을 복구) · 볼륨 drain/undrain(`AdminRoutes`) · 파일을 닫을 때마다 감사 체인에 `rec.file_close` · 라이브 타일 더블클릭으로 최대화 · 복귀, 휠로 디지털 줌(고해상도 휠도 한 칸씩 모아 계산), 단축키 I(30초 전부터 재생, 재생 권한이 없으면 비활성 · 「재생 권한 필요」) · Z(줌 1 → 2 → 4× 순환) · S(스냅숏 — 서버 `POST /snapshots/save` 가 아직 없어 「서버 준비 중」 안내가 뜬다) · A(오디오는 이 판에서 지원하지 않는다는 안내) · 클라이언트 재생이 노드를 넘는 구간을 이어 붙임(경계 5초 전 다음 노드에 미리 연결, 미리 연결이 없으면 경계에서 계획을 다시 받음) · 저장소 화면이 서버 볼륨 · 이벤트 대상 목록을 그대로 보임 · 라이브 스트림 사다리 한도를 카메라 세션 예산(관리자 값 → 실측 한도 순)으로 정하고 다른 노드가 쓰는 세션은 빼서 셈 · 보존: 기간이 지난 날짜 키는 오프라인 볼륨에 파일이 남아도 파기(그날 잠긴 파일이 하나라도 있으면 파기하지 않음) · 시계를 믿을 수 없으면(시각이 크게 뛴 뒤 하루) 기간 만료 삭제와 키 파기를 미룸 · 격리된 노드는 용량 보호만 하고 만료 삭제 · 파기는 하지 않음 · 라이브 상태 표시줄의 저장 경고는 서버 health 의 볼륨 전체 · 여유 용량으로 사용률을 계산(못 읽은 볼륨은 건너뜀) | `apps/nvr-server/src/{live,record,playback}` · `apps/nvr-server/tests/playback/routes_test.cpp`(`TimelineCarriesRecordingSince`) · `apps/nvr-client/tests/{screens_live,screens_playback,timeline}` · `apps/nvr-server/tests/locations/locations_test.cpp`(`LocationsTest.ReporterWritesOpenThenClosedSpanOnActive`) · `apps/nvr-server/tests/playback/routes_test.cpp`(`PlaybackRoutesTest.TimelineMergesPeerSpansFromLocationTable`) · `apps/nvr-server/tests/media/media_endpoint_split_test.cpp`(`MediaEndpointSplitTest.PlaybackEndpointsSplitByLocation`) · `apps/nvr-client/tests/screens_playback/playback_timeline_test.cpp`(`PlaybackLanes.BeforeRecordingSinceIsNotAFailure`) · `apps/nvr-client/tests/layout/layout_model_test.cpp`(`LayoutModel.ShrinkKeepsOverflowHiddenAndGrowRefills`) · `apps/nvr-server/tests/record`(`Recorder.HardSizeWithoutIdrClosesFileAndWaitsForNextIdr` · `Recorder.WriteErrorFailsTheVolumeAndMovesItsCamerasToTheSpareAtNextIdr` · `Recorder.AcceptingAFailedVolumeRecoversFilesAbandonedOnIt` · `Recorder.DrainMovesCamerasAtTheNextSegmentAndEndsDrained` · `Recorder.ClosingAFileLeavesTheFileCloseAnchorInTheAuditChain`) · `apps/nvr-client/tests`(`GridViewTest.DoubleClickMaximizesTogglesAndWheelZoomsTile` · `LiveHandlers.LiveKeysReplaySnapshotAudioZoom`) · `apps/nvr-client/tests/playback`(`PlaybackEngineTest.StitchesAcrossNodesPreconnectingFiveSecondsBefore` · `PlaybackEngineTest.RefetchesPlanAtEdgeWhenSegmentEndsBeforePreconnect`) · `LiveHandlers.LiveSnapshotWithoutServerSaysServerPending` · `StoragePageTest.ReadsServerItemsShape` · `apps/nvr-server/tests`(`StreamLadder.SessionLimitFollowsBudgetOrder` · `MediaServerTest.LadderCountsSessionsOtherNodesHoldOnCamera`) · `apps/nvr-server/tests/record`(`StorageManager.ExpiredDayKeyIsShreddedEvenWithFilesLeftOnAnOfflineVolumeButNotWhenLocked` · `StorageManager.UntrustedClockDefersExpiryAndShred` · `StorageManager.FencedNodeOnlyProtectsCapacityAndDefersExpiryAndShred`) · `ClockStepTest.ExpiryIsNotTrustedForADayAfterAJump` · `LiveHandlers.StatusBarStorageWarningFromServerHealthShape` |
| 실시간 이벤트 · 알람 콘솔 | SSE 실시간 이벤트 · 알람 대기열 · 담당 · 처리(메모 필수) · 오늘 처리 수 · 이중화 전환 뒤 다시 확인 안내 · 설정 표가 바뀌면 SSE `config_changed`(권한 범위 안에서만), 저장소 상태 · 역할 · 여유 공간이 바뀌면 `storage` · 라이브 타일의 이벤트 표시는 그 카메라의 미확인 이벤트를 모두 확인했을 때 꺼짐(정보 이벤트는 확인, 알람 연결 이벤트는 조치 메모를 기록한 뒤) — 다른 운영자가 확인해도 SSE `event_acked` 로 같이 꺼짐 | `apps/nvr-server/src/api/{sse.cpp,routes_alarms.cpp}` · `apps/nvr-client/tests/screens_alarm` · `apps/nvr-server/tests/api`(`SseEvents.ConfigChangedForConfigTablesWithScope` · `SseEvents.StorageNotifierReportsStateRoleAndFreeSpaceChanges` · `SseTest.ConfigChangedGroupMembersAndLayoutsAreScoped`) · `apps/nvr-client/tests/screens_live`(`LiveScreenTest.EventAckedSseFromOtherOperatorClearsTileEventMark` · `LiveTest.CameraEventsAckedOnlyWhenAllOfThatCameraAreAcked` · `LiveScreenTest.AckClearsTileEventMark`) |
| 이벤트 검색 · 북마크 | 기간 · 카메라 · 유형 필터 검색, 북마크 · 증거 보존 메모 · 처음 조건은 매일 시각대 꺼짐(22~06시는 미리 채워 두기만) · CSV 내보내기는 = + - @ 로 시작하는 칸을 수식으로 읽히지 않게 막음 | `apps/nvr-server/src/api/routes_bookmarks.cpp` · `apps/nvr-client/tests/screens_event_search` · `apps/nvr-client/tests/screens_event_search/event_search_page_test.cpp`(`EventSearchPageTest.EmptyResetFilterSearchesAgain` · `EventSearchPageTest.CsvExportNeutralizesFormulaCells`) |
| 사용자 · 권한 프로파일 | 사용자 · 프로파일 · 전역 권한 · 카메라 권한 맵 · 실효 권한 · 권한을 줄이면 저장 전에 끊길 수 있는 영상 세션을 사용자마다 보여 줌(받지 못하면 숨기지 않고 경고) · 관리자가 비밀번호를 초기화하면 임시 비밀번호를 한 번만 보이고, [복사]는 Windows 클립보드 기록 · 클라우드 동기화에 남지 않게 함 | `apps/nvr-server/src/api/{routes_users.cpp,routes_effective.cpp}` · `apps/nvr-client/tests/screens_roles` · `apps/nvr-client/tests/screens_roles/roles_canvas_test.cpp`(`RolesCanvasTest.SessionListFailureIsShownNotHidden`) · `apps/nvr-client/tests/screens_roles/roles_canvas_test.cpp`(`RolesCanvasTest.ResetShowsTemporaryPasswordOnce`) |
| 잠금 화면 · 로그인 | 세션 잠금 · 다른 계정으로 로그인 · 로그아웃 뒤 다시 로그인 · 비밀번호 변경 · 잠금 해제 재로그인도 http 노드를 건너뛰어 비밀번호를 평문으로 보내지 않음 | `apps/nvr-server/src/api/routes_auth.cpp` · `apps/nvr-client/tests/{screens_login,app}` · `apps/nvr-client/tests/net/tls_test.cpp`(`TlsTest.UnlockLoginNeverSendsPasswordInPlain`) |
| 감사 | 위변조 방지 체인 감사 기록 · 검색 화면 · 재생을 열면 카메라마다 열람 기록(`playback.view`) · 보존 기간 삭제 기록에 지운 파일 수와 잠금으로 건너뛴 수 | `apps/nvr-server/src/api/routes_audit.cpp` · `apps/nvr-client/tests/screens_audit` · `apps/nvr-server/tests`(`MediaAuditTest.OpenPlaybackWritesPlaybackViewPerCamera` · `StorageManager.RetentionDeleteRowsCountFilesAndLockedSkips`) |
| 설정 · 시스템 상태 | 설정 목록은 마우스 · 키보드뿐 아니라 접근성(UIA) 선택으로 골라도 그 페이지가 열림 · 서버 자체시험 화면은 열 때 지난 결과(`GET /system/selftest`)를 보임 · `GET /system/health` 가 볼륨별 역할 · 상태 · 전체 · 여유 용량 · 마지막으로 잰 시각(`measured_us`) · CPU · 메모리 사용률 · 카메라 상태별 수(`camera_states`)를 줌(경로는 주지 않음 · 용량은 볼륨마다 따로 재 둔 값을 기다리지 않고 읽어 끊긴 네트워크 볼륨 하나가 다른 볼륨 · 응답을 막지 않음 — 저장 정리 · 감시는 오래된 값을 「모름」 으로 보고 상태를 바꾸지 않음) | `apps/nvr-client/tests/screens_host/screens_host_test.cpp`(`SelectingSettingsItemWithoutCurrentChangeOpensPage`) · `apps/nvr-client/tests/screens_health/health_page_test.cpp`(`HealthServerSelftestShowsLastResult`) · `apps/nvr-server/tests`(`TestMode.HealthReportsVolumesWithoutPaths`) · `apps/nvr-server/tests`(`SystemRoutesTest.HealthVolumesReadSpaceCacheWithoutWaiting` · `VolumeSpace.FreshTreatsOldMeasureAsUnknown` · `VolumeSpace.BlockedVolumeDoesNotStallOthers` · `VolumeWatch.UnknownSpaceKeepsStateWithoutAudit` · `SystemRoutesTest.HealthCarriesCpuAndMemory` · `SystemRoutesTest.HealthCountsCamerasByState`) |
| 설정 백업 · 복원 | 설정 백업 파일 만들기 · 복원 | `apps/nvr-server/src/api/routes_config_backup.cpp` · `apps/nvr-server/tests/config_backup` |
| 내보내기 | `nvr-export` 명령줄 도구 — 구간 파일(`.nvb`) 검증 · 복호화 → MP4(재인코딩 없음) · 무결성 보고 | [`apps/nvr-export`](apps/nvr-export) · [`libs/nvrexport`](libs/nvrexport) |
| 지도(E-map) | 지역 지도에 카메라 위치 · 방향 놓기 · 저장 | `apps/nvr-client/tests/screens_emap` |
| 이벤트 규칙 · webhook | 규칙(트리거 → 동작) · 감사 · webhook 동작, 서버가 아직 실행하지 않는 트리거 · 동작은 화면에서 흐리게 | `apps/nvr-server/src/api/{routes_event_rules.cpp,rule_engine.cpp,webhook.cpp}` · `apps/nvr-client/tests/screens_rules` |
| PTZ | 서버 PTZ REST(`GET/POST /api/v1/cameras/:id/ptz` — 이동) · 카메라별 범위 · 프리셋 · 홈 복귀(`ptz_limits`) · 실 카메라 PTZ 이동과 원위치 · 클라이언트 PTZ 패널이 서버 PTZ REST 를 씀 — 누르고 있는 동안 이동 · 놓으면 멈춤 · 범위 · 프리셋 · 홈 제한 표시 · 충돌(409)이면 잠김 · 서버 전환 중에는 PTZ 조작을 멈추고 「전환 중 · 조작 보류」, 전환이 끝나면 새 노드에서 제어권 · 제한을 다시 받음 · 설정 PTZ · 마스킹 화면의 카메라 고르기 칸이 이름을 자르지 않음 · PTZ 가 없는 카메라는 트리 표시와 라이브 PTZ 패널 조작을 서버의 `supported` 값으로 감춤 · 카메라에 홈 위치가 없으면 서버가 `no_home_position` 으로 알리고 클라이언트가 그 뜻을 보여 줌 | `apps/nvr-server/src/onvif/ptz.cpp` · `apps/nvr-server/src/api/routes_cameras.cpp` · 위 실 카메라 결과 · `apps/nvr-server/tests/onvif/ptz_test.cpp`(`PtzTest.NoHomePositionFaultIsTold`) · `apps/nvr-client/tests/screens_live/live_test.cpp`(`LiveTest.PtzHomeWithoutHomePositionExplains` · `LiveTest.PtzHoldMovesUntilReleaseAndShowsLimitReason` · `LiveTest.PtzShowsLimitsAndLocksOnConflict`) · `LiveTest.PtzHoldsDuringFailoverAndReprobesAfter` · `apps/nvr-client/tests/screens_camera_settings/camera_settings_handlers_test.cpp`(`Handlers.PathCameraComboShowsWholeName`) · `apps/nvr-client/tests`(`CameraTreeModel.PtzFollowsServerSupported` · `LiveTest.PtzPanelHidesControlsWhenCameraHasNoPtz`) |
| 서버 이중화 | Active/Standby 임대 · 설정 복제(oplog · 반동기) · 장애 조치 · 충돌 대장 · 세션 재개(`/auth/resume`) — 두 노드 시험: A 장애 → B 에서 재개, 되돌린 뒤 A 에서도 재개 · 클라이언트는 장애 조치 때 비밀번호를 다시 보내지 않고 세션을 재개하고, 거절되면 재인증 덮개를 띄움 · 이중화 화면 「이 PC 연결」 의 재개 자격(「✓ 유효」 · 「↻ 다시 잇는 중」 · 「✕ 재인증 필요」 · 「✕ 없음 · 전환 때 재인증」) · 격리(fenced)된 노드는 새 Media 스트림을 거절하고 열린 연결은 유예 뒤 닫음 · `auto_failback`(기본 꺼짐 — 켜면 따라잡은 priority 높은 노드로 되돌림) · 로그인 · 재개 응답에 세션 절대 만료(`session.absolute_until_us`) — 클라이언트 「이 PC 연결」 이 재개 자격의 남은 시간을 보임 · 클라이언트는 장애 조치 때 whois 로 가장 큰 epoch 의 Active 를 찾고 수동 전환 · 격리도 따라감 · 화면이 잠긴 동안에도 지금 노드가 내려가면 새 Active 를 찾아 붙음 · 새 노드는 첫 노드가 낸 일회용 조인 토큰(`nvr-server cluster join-token`)으로 7444 `POST /api/v1/cluster/join` 에서 노드 인증서를 받아 합류(거절은 사유와 함께 감사) · 장애 조치 · 전환 때 녹화 넘겨주기(새 Active 가 녹화를 확인할 때까지 옛 노드가 겹쳐 녹화) · 전환 공백 실측(감사 · SSE `max_gap_ms`) · 녹화가 세션 한도에 걸리면 라이브 단계를 양보하고 매초 재시도 · 상태 화면의 Standby 복제 지연 · 단일 노드는 「이중화 꺼짐」 · 새 Active 가 세션 한도로 녹화 채널을 못 열면 하트비트로 알리고, 두 바퀴 연속이면 옛 노드가 녹화를 양보 · 임대 갱신 요청을 받고 내려가는 노드도 failover 이벤트에 새 Active 를 바로 담음 | `apps/nvr-server/src/cluster` · `apps/nvr-server/tests/cluster/cluster_test.cpp`(`ResumeSurvivesFailoverAndFailback` · `ResumeBeforeSessionReplicatedIsUnknown`) · `apps/nvr-client/tests/net/net_test.cpp`(`Session.FailoverResumeRejectedEndsSessionWithoutPasswordLogin`) · `apps/nvr-client/tests/screens_login/login_test.cpp`(`LockTest.ResumeRejectedWhileUnlockedShowsReauthCover`) · `apps/nvr-client/tests/screens_storage_cluster/cluster_page_test.cpp`(`ClusterPageTest.ResumeStateShowsReauthNeeded`) · `apps/nvr-server/tests`(`MediaTlsTest.FencedNodeRejectsNewStreamsAndClosesOpenAfterGrace` · `ClusterTest.AutoFailbackReturnsToHigherPriorityNode` · `ClusterTest.AutoFailbackWaitsUntilStandbyCaughtUp` · `ApiTest.LoginAndResumeCarrySessionAbsoluteUntil`) · `apps/nvr-client/tests/net/net_test.cpp`(`Session.WhoisPicksHighestEpochActiveNotIsolatedOldActive` · `Session.SwitchoverStepDownMovesToNewActive`) · `net_test.cpp`(`Session.LockedStepDownProbesNewActiveNotOldNode`) · `apps/nvr-server/tests`(`JoinToken.StoreIsOneShotExpiresAndKeepsOnlyHashes` · `JoinRouteTest.OneShotTokenIssuesANodeCertificateAndAllowsThePeer` · `JoinRouteTest.RefusedJoinsAreAuditedWithTheReason`) · `apps/nvr-server/tests`(`RecordingHandover.KeepsUntilActiveConfirmsThenStopsAfterOverlap` · `RecordingGapMeter.FailoverGapIsFirstOwnRecordingMinusOldLastSeen` · `SessionLimitRecord.RecordRetriesEverySecondThenAlarmsOnce` · `ClusterTest.TransitionEventsCarryMaxGapMsNullUntilMeasured`) · `apps/nvr-client/tests`(`HealthLogic.ClusterBriefReadsServerReplicationFields` · `ClusterPageTest.NotFoundStatusIsSingleNode` · `ClusterPageTest.ResumeShowsRemainingUntilAbsoluteExpiry`) · `RecordingHandover.YieldsOnlyAfterTwoConsecutiveBlockedHeartbeats` · `ClusterTest.HeartbeatCarriesRecordBlockedAndPeersSeeActiveOne` · `ClusterTest.SteppingDownOnLeaseRequestNamesNewActive` |
| 보안 | 암호 모듈 `kcrypto`(C API 하나) · REST https 7443 · Media TLS 7081 · 노드 간 mTLS 7444 · 제품 무결성 매니페스트 서명 검증 · 저장소에 비밀 없음(카메라 계정은 저장소 밖 `cameras.local.json`) | [`libs/kcrypto`](libs/kcrypto) · [`libs/nvrtls`](libs/nvrtls) · [`libs/nvrintegrity`](libs/nvrintegrity) |
| 설치 관리자 | Windows Inno Setup 설치 관리자(서버 · 클라이언트, 설정 입력 창 · 업그레이드 때 설정 · 데이터 유지) · 서버 설치 명령: `--setup --answers <값>`(설치판 값 → `nvr-server.json` · 첫 관리자 비밀번호는 파일로 넘기고 첫 시작 뒤 지움 · 하나라도 틀리면 아무것도 바꾸지 않음) · `--verify-install`(설치 파일 변조 검사) · `--migrate` · `--upgrade-precheck`(새 판으로 올려도 되는지) · `--restore-upgrade <백업>`(Windows 설치판 업그레이드 되돌림 — Linux 설치판에서는 아직 거절 — 백업한 옛 판 실행 파일 · 설정 · DB · 키를 되돌리고, 백업이 모자라면 아무것도 바꾸지 않으며 설치 폴더가 아니면 지우지 않음) · `--setup` 의 보존 일수는 새 카메라 기본값으로, GB 할당 · 자체 서명이 아닌 TLS 값은 적용하지 않고 알림 · 합류할 노드는 설치 중 토큰 지문으로 첫 노드를 고정 확인(지문이 다르면 아무것도 보내지 않음) | [`installer`](installer) · `apps/nvr-server/tests`(`Setup.WritesConfigKeysAndHandsThePasswordOverByFile` · `Setup.AnyErrorChangesNothing` · `VerifyInstall.TamperedFilesFailByProfile` · `UpgradeCommands.MigrateReportsFromToAndRefusesNewerSchemaOrMissingDb` · `UpgradeCommands.PrecheckDecision`) · `apps/nvr-server/tests`(`RestoreUpgrade.PutsTheOldProgramConfigDatabasesAndKeysBack` · `RestoreUpgrade.IncompleteBackupChangesNothing` · `RestoreUpgrade.RefusesToWipeAProgramDirThatIsNotTheInstall` · `Setup.GbAllocationAndNonSelfTlsAreReportedNotApplied` · `Setup.RetentionDaysBecomesTheNewCameraDefault` · `JoinClientTest.WrongNodeFingerprintSendsNothingToTheImpostor`) |

<p align="center"><img src="docs/images/client-login.png" width="640" alt="클라이언트 로그인 창 — 서버 주소 · 사용자 ID · 비밀번호"></p>

<em>클라이언트 로그인 창. 서버 주소는 https 만 받는다.</em>

### 진척

작업맵 기준(2026-11-29, **항목 수 기준이며 제품 완성률이 아니다**): 서버 완료 **75 / 119**, 클라이언트 완료 **14 / 55**(알려진 실패 묶음 KF 는 분모에서 뺀다 — 서버 작업맵에는 KF 가 없다). 최근 전체 검사(`scripts/check.ps1`, U-046 ㊶ 묶음 · main f746cd66)는 시험 2,691개 통과 · 실패 0.

## 주요 기능

설계 기준의 기능 목록이다. 지금 되는 것은 위 「지금 되는 것」 표를 본다.

| 기능 | 내용 |
|---|---|
| 녹화 | 연속 · 스케줄 · 이벤트 녹화. 메인 스트림 = 녹화, 서브 스트림 = 라이브로 채널을 나눈다. I-frame 정렬 세그먼트(길이는 클라이언트에서 설정), 전원 차단 뒤 복구 스캔 |
| 암호화 저장 | 프레임 레코드마다 ARIA-256-GCM(KCMVP 검증대상 알고리즘). 변조 1바이트도 그 레코드에서 걸린다. 키는 카메라 × 날짜 단위 |
| 재생 | 배속 0.1 · 0.5 · 1 · 2 · 4 · 6 · 8 · 16 · 32, 역재생 1 · 4 · 8. 6배속 이상은 I-frame 전용. 타임라인 축척 24h · 12h · 6h · 4h · 1h · 30m · 10m · 5m · 1m, 달력 · seek |
| 이벤트 | ONVIF PullPoint 로 카메라 이벤트(모션 · 탬퍼 · 입력 등) 수신, 이벤트 전후 클립(암호화) 저장, 이벤트 검색 · 그 시점 재생 |
| ONVIF 자동 등록 | WS-Discovery 로 찾고, 등록할 때 기능 전체를 한 번 조사해 DB 에 저장 — 재시작 때 카메라에 다시 묻지 않는다. 조사 결과는 단계마다 걸린 시간 · 전체 시간과, 계정을 보내지 않고 알아낸 RTSP 인증 방식(Basic · Digest 밖이면 `other`)과, 인증이 잠긴 카메라는 풀리는 시각을 함께 준다(`OnvifProbeTest.ProbeStepsCarryMsAndElapsed` · `OnvifProbeTest.ProbeReadsRtspAuthWithoutSendingCredentials` · `OnvifProbeTest.ProbeCarriesLockedUntilWhileCameraAuthIsLocked`) |
| 권한 프로파일 | 전역 권한 + 카메라 · 지역 · 그룹 단위 권한 맵. 지역 하위 상속 · deny 우선 · 재생 시간 제한. REST 와 Media 양쪽에서 판정, 모든 조작 감사 기록 |
| 이중화 | Active/Standby + 증인 임대 + 이중 녹화. 장애 시 녹화 공백 약 8~10초, 이중 녹화 카메라는 0초. 클라이언트는 세션을 그대로 이어 받는다 |
| 스트림 사다리 | 타일의 실제 픽셀 높이에 맞는 카메라 프로파일만 받는다. 카메라 동시 세션 한도 안에서 단계를 연다 |
| 저지연 라이브 | GOP 캐시로 즉시 시작, 시스템이 더하는 지연 목표 p50 40ms 미만 |
| 내보내기 | 날짜 · 시각을 지정해 다운로드. `.nvb` 검증 · 복호화 → MP4 리먹스(재인코딩 없음) · 무결성 보고 |
| 관제 화면 | 지역/그룹 카메라 트리 · 드래그 앤 드롭 · 셀 병합 그리드 · 탭 순환 · 멀티 모니터 분리 창 · 단축키 · 화면 구성을 서버에 저장해 다른 PC 에서 복원 |
| 인증 대비 | KCMVP 검증 기준에 맞춘 암호 모듈 구조(암호 연산을 공유 라이브러리 하나로 분리), 국가 보안기능 시험 대비 설계(형상 관리 · SBOM · 무결성 매니페스트) |

## 아키텍처

아래 그림은 설계 기준이며, 확장형 · 노드를 넘는 녹화처럼 아직 들어가지 않은 부분이 포함되어 있다.

### 같은 코드 · 다른 배치

<p align="center"><img src="docs/readme/deploy.svg" width="880" alt="단일 · 이중화 · 확장형 배치 비교"></p>

<em>단일 · 이중화 · 확장형은 모두 같은 nvr-server 실행 파일이고, 설정으로 켠 역할 칸만 다르다.</em>

확장형의 녹화 노드는 단일 노드에서 관리 칸만 끈 것이다. 수집 · 녹화 · 암호화 저장 · Media 코드는 그대로이고, 관리 계층의 저장소 구현(SQLite → PostgreSQL)과 노드 간 프로토콜이 더해진다. 기준 노드는 128채널(운영 상한 80% = 102채널) · 1 GbE · 192 TB 다.

### 장애 조치 타임라인

<p align="center"><img src="docs/readme/failover.svg" width="880" alt="장애 조치 녹화 공백 타임라인"></p>

<em>Active 장애부터 Standby 의 첫 IDR 까지 — 계산 5.5~10.5초, 보통 약 8초, 표기 "약 8~10초".</em>

### 키 계층

<p align="center"><img src="docs/readme/keys.svg" width="880" alt="KWK, KEK, DEK, 파일 키 계층과 서버 경계"></p>

<em>KWK → KEK → DEK → 파일 키. 재생 영상은 서버 안에서 복호화해 TLS 로 보내고, DEK 는 서버 밖으로 나가지 않는다.</em>

### 저지연 라이브 경로

<p align="center"><img src="docs/readme/latency.svg" width="880" alt="라이브 프레임 지연 예산"></p>

<em>수신 → GOP 캐시 → TLS → 디코딩 → 표시. 서버 내부 3.6ms, 시스템이 더하는 지연 약 37ms(예시 값).</em>

### 스트림 사다리

<p align="center"><img src="docs/readme/ladder.svg" width="880" alt="그리드 크기별 스트림 사다리"></p>

<em>그리드가 촘촘해질수록 낮은 단계를 받는다 — 8×8 은 서브 스트림의 I-frame 만.</em>

### 포트

| 포트 | 용도 | 보호 |
|---|---|---|
| 7443/tcp | REST API(JSON) · SSE | TLS 1.2 이상(ARIA-GCM 우선) |
| 7081/tcp | Media 프로토콜(라이브 · 재생 프레임) | TLS 1.2 이상 |
| 7444/tcp | 노드 간(하트비트 · 임대 · oplog) — 이중화 구성에서만 | 상호 TLS(mTLS) |
| 3702/udp | WS-Discovery(카메라 검색) | 카메라 전용망 가정 |

main 의 서버는 REST 를 https, Media 를 TLS 로 연다(Dev 판은 처음 실행 때 자체 서명 인증서를 만들고, 클라이언트는 그 지문을 고정해 믿는다).

## 기술 스택

| 영역 | 사용 |
|---|---|
| 언어 · 빌드 | C++20 · CMake 3.25 이상 · vcpkg(매니페스트) · MSVC(Visual Studio 2022 또는 2026) |
| 서버 · 공용 | asio(RTSP · Media) · cpp-httplib(REST · ONVIF SOAP) · SQLite(WAL) · pugixml · spdlog · nlohmann-json |
| 암호 | `libs/kcrypto` — ARIA · LEA · GCM · SHA-2 · HMAC · HMAC_DRBG · PBKDF2 · KBKDF 를 직접 구현, C API(`kcrypto.h`) 하나로만 노출 |
| 전송 보호 | OpenSSL 3.5 LTS(`libs/nvrtls` 의 `TlsProvider` 경계 뒤) |
| 클라이언트 | Qt 6.8 LTS Widgets · FFmpeg 8.1 LGPL 공유 빌드(하드웨어 디코딩) |
| 시험 | GoogleTest · ctest · mediamtx + ffmpeg 시험 카메라 · Python 3.12 더미 카메라 |
| 검사 · 배포 | 이 PC 의 `scripts/check.ps1`(CI 서비스는 쓰지 않는다) · Inno Setup 설치 관리자 · .deb/.rpm (예정) |

## 저장소 구조

| 경로 | 내용 |
|---|---|
| [`libs/kcrypto`](libs/kcrypto) | 암호 모듈(공유 라이브러리 = 모듈 경계) · 자가시험 · 벤치 · 시험 벡터 도구 |
| [`libs/nvrcore`](libs/nvrcore) | 공용 모델(JSON) · 시간 · 로깅 · H.264/H.265 NAL 도구 · Media 프로토콜 프레이밍 |
| [`libs/nvrstore`](libs/nvrstore) | `.nvb` 블록 파일 쓰기 · 읽기 · 검증 · 복구 · 녹화 인덱스 · 키 계층 |
| [`libs/nvrexport`](libs/nvrexport) | 내보내기 공용 — `.nvb` 검증 · 복호화 · MP4 리먹스 |
| [`libs/nvrintegrity`](libs/nvrintegrity) | 제품 무결성 매니페스트 검증(kcrypto 로만 서명 확인) |
| [`apps/nvr-server`](apps/nvr-server) | 서버 — `src/` 아래 rtsp · ingest · record · live · playback · media · onvif · db · auth · api · cluster · app |
| [`libs/nvrtls`](libs/nvrtls) | TLS 경계(`TlsProvider` · 인증서 저장소) — OpenSSL 3 |
| [`apps/nvr-client`](apps/nvr-client) | 클라이언트(Qt 6 Widgets) — 셸 · 서버 연결 · 영상 디코딩 · 그리드 · 화면 · 헤디드 E2E 시험 드라이버 |
| [`apps/nvr-export`](apps/nvr-export) | `.nvb` → 복호화 → MP4 리먹스 · 무결성 보고 CLI |
| [`apps/nvr-sign`](apps/nvr-sign) | 무결성 매니페스트 서명 도구(출시 빌드 머신 전용, 제품에 넣지 않는다) |
| [`installer`](installer) | Windows Inno Setup 설치 관리자(서버 · 클라이언트) |
| [`tools/onvif-sim`](tools/onvif-sim) | ONVIF 더미 카메라 시뮬레이터(개발 · 시험 도구, 제품에 들어가지 않는다) |
| [`tests`](tests) | 루트 스모크 시험 (모듈 시험은 각 모듈의 `tests/`) |
| [`assets/icons`](assets/icons) | 서버 · 클라이언트 아이콘 원본(SVG)과 .ico · PNG |
| [`cmake/NvrDeps.cmake`](cmake/NvrDeps.cmake) | 저장소 밖 의존 폴더 `nvr-deps` 찾기 · FFmpeg 가져오기 |
| [`scripts/check.ps1`](scripts/check.ps1) | 구성 → Release 빌드 → ctest 전체 |
| [`docs/readme`](docs/readme) · [`docs/images`](docs/images) | 이 README 의 그림(구조도 · 실제 화면) |
| [`docs/prds`](docs/prds) · [`docs/designs`](docs/designs) | 요구사항 · 아키텍처(PRD) · 클라이언트 와이어프레임 |
| [`docs/cert`](docs/cert) | 형상 관리 · 보안기능 경로 · 실 카메라 현장 시험 결과 |

새 모듈은 `libs/<이름>/` 이나 `apps/<이름>/` 에 자기 `CMakeLists.txt` 만 두면 루트가 자동으로 포함한다.
## 빌드

### 1. 의존 폴더 `nvr-deps` 준비

외부 의존은 저장소 밖, 저장소와 나란한(또는 더 위의) `nvr-deps` 폴더에 둔다. `cmake/NvrDeps.cmake` 와 `scripts/check.ps1` 이 저장소에서 위로 올라가며 찾고, 다른 곳에 두었다면 환경 변수 `NVR_DEPS` 로 알려 준다.

```text
<작업 폴더>/
├── nvr/                          이 저장소
└── nvr-deps/
    ├── vcpkg/                    vcpkg 클론 + bootstrap (패키지는 vcpkg.json 대로 자동 설치)
    ├── Qt/6.8.x/msvc2022_64/     Qt 6.8 LTS (클라이언트용)
    ├── ffmpeg/                   FFmpeg LGPL 공유 빌드 (include · lib · bin)
    └── mediamtx/                 시험용 RTSP 서버 (통합 시험에 필요)
```

```powershell
git clone https://github.com/microsoft/vcpkg ..\nvr-deps\vcpkg
..\nvr-deps\vcpkg\bootstrap-vcpkg.bat
```

필요한 도구: Windows 10/11 x64, Visual Studio 2022 또는 2026(C++ 데스크톱 워크로드 · CMake 포함), PowerShell.

### 2. 구성 · 빌드 · 시험

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1
```

구성(x64 — 생성기는 환경 변수 `NVR_CMAKE_GENERATOR`, 없으면 설치된 Visual Studio 판: 2022 가 있으면 `Visual Studio 17 2022`, 2026 만 있으면 `Visual Studio 18 2026`) → Release 빌드 → `ctest` 전체를 차례로 돌린다. 종료 코드 0 이 통과다. 결과물은 `build/check/bin/Release/` 에 생긴다(`-BuildDir` · `-Config` 로 바꿀 수 있다). 통합 시험은 mediamtx 가 없으면 건너뛰지 않고 실패로 알린다.

### 3. 개발(Dev) 판 실행

```powershell
build\check\bin\Release\nvr-server.exe --config nvr-server.json
```

개발 판은 설치하지 않고 빌드 폴더에서 바로 실행한다. 설치판과 다른 데이터 폴더 · 포트 대역(17000~17999)을 써서 한 PC 에서 함께 돌려도 서로 건드리지 않는다.

### 4. 실 카메라 · 데모

```powershell
# 같은 LAN 의 실제 ONVIF 카메라로 조사 · 등록 · 라이브 · 녹화 · 재생 · 이벤트 · PTZ 를 확인하고 결과 표를 docs/cert 에 쓴다
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/real-camera-smoke.ps1
# 확인이 끝나도 서버를 끄지 않고 클라이언트를 라이브 2×2 로 띄워 둔다(한 줄로 서버 + 클라이언트)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/real-camera-smoke.ps1 -Keep
# 개발용(저장소 .dev/): 더미 카메라 10대 + 서버 + 클라이언트 데모(정리는 -Stop)
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1
# 두 노드(A · B) + 증인(같은 nvr-server 의 witness 역할)으로 띄운다 — TLS 판 nvr-server 와 python cryptography(시험 PKI)가 있어야 한다
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -Cluster
```

카메라 계정은 저장소 밖 `nvr-deps/cameras.local.json` 에서만 읽고 화면 · 로그 · 결과 표에 쓰지 않는다. 실 카메라 시험은 실제 장비가 있어야 하므로 `check.ps1` 에는 넣지 않는다. 데모(한 노드 · `-Cluster` 모두)는 개발 설정 `onvif.discovery.allow_loopback` 으로 루프백(`127.0.0.1`) 더미 카메라를 받는다(설치판은 늘 거부).

## 설치

| 플랫폼 | 형태 |
|---|---|
| Windows | Inno Setup 설치 관리자([`installer`](installer)) — 서버는 Windows 서비스로 등록. 설치 마법사 화면의 실제 확인은 남았다 |
| Linux | .deb · .rpm 패키지 — 서버는 systemd 서비스(예정) |

업그레이드할 때 설정과 녹화 데이터는 그대로 유지된다. 클라이언트 업데이트 확인 · 알림은 아직 없다(아래 남은 것).

## 더미 카메라로 시험하기

실제 카메라 없이 Discovery · 기능 조사 · RTSP 수집 · 녹화 · 이벤트 · PTZ · 장애 대응 · 스트림 사다리를 시험하는 ONVIF 카메라 시뮬레이터 [`tools/onvif-sim`](tools/onvif-sim) 이 있다. Python 3.12 표준 라이브러리만 쓰고, 영상은 `nvr-deps` 의 mediamtx · ffmpeg 로 내보낸다. 자세한 내용은 [시뮬레이터 설명](tools/onvif-sim/README.md)에 있다.

```powershell
python tools/onvif-sim/onvif_sim.py setup     # 카메라마다 다른 반복 영상 · 스냅샷을 한 번 인코딩
python tools/onvif-sim/onvif_sim.py up        # 10대 띄우기 (Ctrl+C 로 모두 정리)
python tools/onvif-sim/onvif_sim.py status    # 다른 창에서 상태 보기
python tools/onvif-sim/onvif_sim.py down      # 다른 창에서 내리기
```

| 항목 | 기본 구성 |
|---|---|
| 카메라 | 10대 — H.264 6대 · H.265 4대, 3번째 스트림 3대, GOP 1 · 2 · 3초 |
| 특성 | PTZ 2대 · Profile G(녹화 검색 · 재생) 3대 · IO 2대 · 시계 +7분 1대 · 기본 비밀번호 1대 · Profile S 만 1대 · 90초마다 8초 끊기는 불안정 카메라 1대 |
| ONVIF | SOAP 1.2 — Device · Media · Media2 · PTZ · Imaging · Events(PullPoint) · DeviceIO · Recording/Search/Replay, WS-Discovery |
| 인증 | WS-Security UsernameToken · HTTP Digest, 5회 연속 실패 시 잠금 |
| 포트 | ONVIF HTTP 18081~18090 · RTSP 18554 · 제어 API 127.0.0.1:18000 · WS-Discovery 3702/udp |
| 고장 주입 | 제어 API 로 스트림 멈춤 · RTP 끊기 · 재부팅 · 시계 오차 · 인증 실패 · 이벤트 발생 · 인코더 변경 |

## 알려진 한계 · 남은 것

- **다른 PC 에서 IP 로 접속**하는 것은 실제로 확인하기 전이다(지금 확인은 같은 PC · 같은 LAN 카메라).
- **설치판 화면**(설치 마법사 · 설치한 클라이언트)은 실제로 띄워 확인하기 전이다.
- 지도 평면도 올리기는 서버 경로가 없어 클라이언트가 「서버 준비 중」으로 둔다.
- 잠금 · 북마크 · 다운로드를 노드를 넘겨 다루는 것은 이번 범위 밖이다. 열린 알람 · 담당 · 메모는 이중화 전환을 넘지 않는다(PRD R7.7).
- 클라이언트 업데이트(확인 · 알림 · 검증 · 설치 도우미), 출시 자동화, 168시간 연속 안정성 시험, Linux 패키지는 남았다.
- **클라이언트의 구간 내보내기(다운로드) 요청**은 서버 `/exports` 가 아직 없어 남았다 — 지금 내보내기는 `nvr-export` 명령줄 도구다.
- **마스크 적용 2단계**(UNMASK 권한 없는 원본 반출 403 · 가림 내보내기)가 남았다.
- 서버의 **교대 인계**(`/handovers`) · **열람 요구**(`/subject-requests`) · **로컬 스냅샷 저장 감사**(`/snapshots/save`)가 남았다.
- CI 서비스는 쓰지 않는다 — 검사는 이 PC 의 `scripts/check.ps1` 이 묶음마다 전체로 돈다.

## 문서

| 문서 | 내용 |
|---|---|
| [빌드](#빌드) | 의존 폴더 준비 · 구성 · 빌드 · 시험 |
| [PRD](docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md) | 요구사항 · 아키텍처 · 모듈 사이 계약 |
| [디자인 문서](docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md) | 클라이언트 와이어프레임 · 스토리보드 |
| [설치 관리자](installer/README.md) | 설치 마법사 · 조용한 설치 · 업그레이드 규칙 |
| [실 카메라 현장 시험](docs/cert/real-camera-smoke-2026-11-26.md) | 실제 카메라 3대 결과 표 |
| [더미 카메라](tools/onvif-sim/README.md) | 시뮬레이터 구성 · 명령 · 카메라 10대 · 제어 API · 알려진 한계 |
| [아이콘](assets/icons/README.md) | 아이콘 파일 · 쓰임 · 다시 만드는 법 |
| [라이선스](LICENSE) · [NOTICE](NOTICE) | Apache-2.0 · 제3자 구성요소 |

## 라이선스

[Apache License 2.0](LICENSE). 제3자 구성요소와 그 라이선스는 [NOTICE](NOTICE) 에 있다 — Qt 6.8(LGPL-3.0) 과 FFmpeg 8.1(LGPL) 은 동적 링크로만 쓰며 사용자가 교체할 수 있다. `kcrypto` 는 KCMVP 검증 기준에 맞춘 구조이며, 아직 검증을 받은 모듈은 아니다.
