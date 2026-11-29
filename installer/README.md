# Open NVR 설치 관리자(Windows)

Open NVR Server 와 Open NVR Client 는 각자의 설치 파일로 설치해 쓴다. 두 설치 파일은 [Inno Setup](https://jrsoftware.org/isinfo.php) 6.7 로 만든다.

| 설치 파일 | 설치 폴더(기본) | 설정 · 데이터 |
|---|---|---|
| `OpenNVR-Server-<판>-x64-setup.exe` | `C:\Program Files\OpenNVR\Server` | `%ProgramData%\OpenNVR\Server`(설정 · DB · 키 · 로그) · 녹화 볼륨 |
| `OpenNVR-Client-<판>-x64-setup.exe` | `C:\Program Files\OpenNVR\Client` | 이 PC 의 기본값 `%ProgramData%\OpenNVR\Client\client-machine.json` · 사용자별 `%APPDATA%\OpenNVR` · `%LOCALAPPDATA%\OpenNVR` |

- 지원 OS: 서버는 Windows Server 2022 이상, 클라이언트는 Windows 10 22H2 · Windows 11(64비트). 관리자 권한으로 설치한다.
- 개발용 빌드(빌드 폴더에서 바로 돌리는 판)는 설치하지 않는다. 개발용 빌드는 다른 데이터 폴더 · 포트 대역(17000~17999)을 쓰므로 설치판과 한 PC 에서 함께 돌려도 서로 건드리지 않는다. 설치 마법사도 개발용 포트 대역을 고르면 경고하고, `OpenNVR-Dev` 데이터 폴더는 받지 않는다.

## 설치 마법사

라이선스(Apache-2.0)와 제3자 고지를 보인 뒤, 필수 설정을 창마다 입력받는다. 각 창은 **다음** 을 누를 때 값을 바로 검사하고, 고칠 항목과 사유를 보인다.

서버(설치 유형에 따라 일부 창은 건너뛴다):

| 창 | 입력 | 검사 |
|---|---|---|
| 설치 유형 | 단일 · 이중화 첫 노드 · 이중화 합류 노드 · 증인, 인증 평가 구성 여부 | — |
| 폴더 · 녹화 볼륨 | 데이터 폴더, 녹화 볼륨(`경로;할당` — GB 또는 %), 보존 일수 | 쓰기 가능 · NTFS · 여유 공간 · 서로 · 프로그램 폴더와 겹침 · 시스템 드라이브 경고 |
| 네트워크 · 포트 | REST 7443 · Media 7081 · 노드 간 7444, 방화벽 규칙, 허용 대역 · 카메라 대역 | 범위 · 서로 다름 · 사용 중 · 대역 형식 · `/0` 거부 |
| TLS 인증서 | 자체 서명 · PFX · PEM · CSR, 인증서 주소 | 파일 · 비밀번호 · 체인과 키 쌍 · 유효기간(30일 넘게 남음) · 서명 · 키 강도 · 주소(SAN) |
| 첫 관리자 | ID · 비밀번호 · 첫 로그인 때 변경 | 비밀번호 규칙을 입력하는 대로 표시 · 두 칸 일치 |
| 키 보호 | 보호 방법, 키 백업(에스크로) 위치 | 쓰기 가능 · 데이터와 같은 드라이브 경고. 복구 패스프레이즈는 설치 끝에 열리는 콘솔에서만 받는다 |
| 이중화 | 노드 이름 · 우선순위 · 상대 노드 · 증인 · 조인 토큰, **[시험]** | 주소 형식 · 도달 |
| 시간 | NTP 서버, **[시험]** | 도달 · 1초 넘는 시각 차이 경고 |
| 관리 단말 IP | 관리 작업을 허용할 PC 의 IP(이 PC 의 IP 를 제안) | 단일 호스트 IP 만 |
| 서비스 · 로그 | 서비스 계정 `NT SERVICE\nvr-server`(고정), 로그 수준 | — |
| 요약 | 모든 값 · **[고치기]** | 모든 창 다시 |
| 자가 진단 | 설치 뒤 확인 결과 · 이중화 조인 토큰 | — |

클라이언트: 서버 주소(**[연결 시험]** · 신뢰 방법 — 지문 고정 · Windows 신뢰 저장소 · CA 파일) · 업데이트 원본(GitHub · 접속한 서버 · 오프라인 · 끔, 확인 주기) · 표시(언어 · 테마) · 영상 · 모니터 · 바로 가기 · 인증 평가 구성 · 요약.

검사는 새 판 실행 파일의 `--validate-setup` 이 맡는다(설치 관리자가 임시 폴더에 풀어 부른다). 그 명령을 모르는 판이면 설치 관리자의 기본 검사로 대신하고 설치 로그에 `validate engine=builtin` 으로 남긴다.

```
nvr-server --validate-setup <값 JSON> --out <결과 JSON>
```

- 값 JSON 은 설정 창 키(`InstallType` · `DataDir` · `Volume<n>` · `ApiPort` … · `InstallDir` · `Upgrade`)와 `Scope`(검사할 키를 쉼표로, 또는 `*`)를 문자열로 담는다. 비밀번호는 `AdminPasswordFile` · `PfxPasswordFile` 처럼 파일 경로로만 넘기고, 결과 · 출력에는 그 내용이 나오지 않는다.
- 결과는 UTF-8 JSON `{"items":[{"key":"…","result":"ok|warn|error","reason":"…"}]}` — `Scope` 에 든 키만 검사한다. 종료 코드 0 통과(경고만 있어도) · 1 `error` 항목 있음 · 2 인자 · 입력 오류(결과 파일을 만들지 않음).
- 설정 파일 · 키 저장소 없이 돈다. 포트 사용 중은 실제로 bind 해 보고(업그레이드 때는 자기 서비스가 쓰고 있으므로 보지 않는다), 비밀번호 규칙은 서버의 규칙 코드를 그대로 쓴다. 비밀번호 확인 칸 일치와 마법사에서 비운 비밀번호 칸은 화면에만 있는 값이라 설치 관리자가 본다.

설치하는 동안에는 제품 특징 슬라이드(화면 그림 + 한 줄 설명)가 몇 초마다 넘어간다.

## 이중화 · 증인 설치

이중화는 서버 두 대(첫 노드 · 합류 노드)와 증인 한 대다. 증인은 임대 투표 · 보안 변경 보관함만 맡는 작은 역할이라 클라이언트 PC 나
늘 켜 두는 PC 에 같은 서버 설치판으로 깐다(카메라 · 녹화 · 사용자 데이터 없음, 메모리 · 디스크를 거의 쓰지 않는다).

1. **첫 노드**: 설치 유형 「이중화 첫 노드」. 설치 끝에 **조인 토큰**(한 줄, 1시간 · 한 번만)이 나온다. 합류 노드 · 증인마다 하나씩
   필요하므로, 두 번째부터는 첫 노드 관리자 콘솔에서 `nvr-server cluster join-token` 으로 새로 만든다.
2. **합류 노드**: 설치 유형 「이중화 합류 노드」, 첫 노드 주소와 조인 토큰을 넣고 **[시험]**(`nvr-server --probe-peer` — 첫 노드
   인증서를 토큰 안 지문으로 확인만 하고 토큰은 쓰지 않는다) → 설치. 설치가 첫 노드에 등록해 노드 인증서를 받는다.
3. **증인**: 클라이언트 PC · 상시 PC 에서 설치 유형 「증인」. 녹화 볼륨 · 첫 관리자 · 인증서 창은 없다. 첫 노드 주소 · 조인 토큰 ·
   **[시험]** → 설치. 조용한 설치는 `answers/witness-example.inf` 에 `/JoinTokenFile=<파일>` 을 더한다.
4. **첫 노드를 한 번 다시 시작**: 합류 노드 · 증인 등록이 모두 끝나면 첫 노드 서비스를 한 번 다시 시작한다(서비스 관리자 또는
   `sc stop nvr-server` → `sc start nvr-server`). 첫 노드는 등록을 바로 받지만, 상대 노드로 하트비트 · 임대를 보내는 목록은 시작할
   때 읽는다. **다시 시작하는 몇 초 동안 첫 노드의 녹화가 끊긴다** — 아직 이중화 전이라 이 순간만 있다. `--setup` 결과 ·
   설치 끝 화면에도 같은 안내가 나온다.

증인 PC 고르기: 두 노드와 다른 장비, 가능하면 다른 전원 · 다른 스위치(한쪽이 꺼져도 증인이 남게). 늘 켜 두고(절전 · 업데이트
재시작 시간을 두 노드와 겹치지 않게), 두 노드에서 7444 로 닿아야 한다. 방화벽은 설치판이 노드 간 포트(7444) 규칙만 만든다.
증인은 노드 간 mTLS 와 조인 토큰 등록 말고는 받지 않는다(REST · Media 없음).

## 업그레이드

같은 설치 파일의 새 판을 실행하면 업그레이드다.

1. 설치된 판보다 높은 판만 받는다(같거나 낮은 판은 `/ALLOWDOWNGRADE=1` 일 때만).
2. 서버: 사전 확인(`nvr-server --upgrade-precheck`) → 서비스 정지 → `%ProgramData%\OpenNVR\Server\upgrade\<옛 판>-<UTC 시각>\` 에 옛 프로그램 · 설정 · DB · 키 백업(최근 2벌만 남김).
3. 프로그램 폴더를 **비우고** 새 파일을 깐다 — 옛 판에만 있던 파일이 남지 않는다. 설정 · 데이터 폴더는 건드리지 않는다.
4. 설정 창은 지금 값으로 채워지고, 첫 창에서 **기존 설정 유지** 를 고르면 건너뛴다. 설치 유형 · 데이터 폴더 · 키 보호처럼 업그레이드에서 바꿀 수 없는 항목은 읽기 전용이다.
5. 서버: `--verify-install` → (설정을 바꿨으면 `--setup`) → `--migrate` → `--install-service` → 서비스 시작 → 60초 안에 상태 확인 → `--doctor`. 하나라도 실패하면 백업해 둔 **옛 판** 의 `--restore-upgrade` 로 되돌린다.

클라이언트는 실행 중인 클라이언트를 닫게 한 뒤 같은 순서로 프로그램 폴더만 바꾼다. 클라이언트의 업데이트 기능도 이 설치 파일을 조용히 실행한다.

## 제거

- 기본은 **데이터 유지**: 프로그램 폴더 · 서비스 · 시작 메뉴만 지운다. 다시 설치하면 남은 설정을 그대로 쓴다.
- **데이터까지 삭제** 는 제거 때 별도로 묻고 한 번 더 확인한다. 서버는 노드 이름을 그대로 입력해야 하고, 녹화 · 설정과 **암호 키를 파기** 한다(`nvr-server --purge-data`) — 노드 밖에 둔 키 백업이 없으면 녹화를 다시 복호화할 수 없다. 클라이언트는 그 사용자의 설정 · 캐시만 지운다.
- **감사 기록은 지우지 않는다**: 서버 제거는 서비스 해제 뒤 · 데이터 삭제 전에 감사 `system.uninstall`(`nvr-server --audit-event system.uninstall --reason keep-data|purge-data`)을 남긴다. 데이터까지 삭제할 때는 먼저 `audit.db`(· `-wal` · `-shm`)를 `%ProgramData%\OpenNVR\Server-audit\<UTC 시각>\` 으로 복사해 두고, 복사하지 못하면 데이터를 지우지 않는다.
- 제거 뒤 남은 설정 위에 다시 설치하거나 같은 판을 다시 설치하면(재설치) 서비스 등록 뒤 감사 `system.reinstall` 을 남긴다. 감사를 남기지 못해도 제거 · 설치는 계속하고 설치 로그에 남긴다.
- 조용한 제거: `unins000.exe /VERYSILENT` (데이터 유지). 서버 데이터까지 지우려면 `/PURGEDATA=1 /CONFIRMNODE=<노드 이름>` 을 함께 준다 — 둘이 맞지 않으면 제거하지 않는다.

서비스 등록 · 서비스 계정 · 폴더 권한 · 방화벽 규칙은 설치 관리자가 직접 만들지 않고 `nvr-server --install-service` / `--uninstall-service` 가 한다. 그 명령이 실패하거나 실행 파일이 지원하지 않으면 마지막 창에 "설치됨 — 운영 불가" 와 실패 항목을 보이고, 설치 파일은 종료 코드 20 으로 끝난다.

## 조용한 설치 · 응답 파일

```
OpenNVR-Server-1.2.3-x64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /LOADINF=server.inf /AdminPasswordFile=C:\secure\pw.txt /LOG=C:\logs\setup.log
OpenNVR-Client-1.2.3-x64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /LOADINF=client.inf /LOG=C:\logs\setup.log
```

- 응답 파일은 Inno Setup `/SAVEINF` 형식의 `[Setup]` 절에 설정 키를 더한 것이다. 키와 값은 [`answers/server-example.inf`](answers/server-example.inf) · [`answers/client-example.inf`](answers/client-example.inf) 를 보라. 마법사로 설치하면서 `/SAVEINF=<파일>` 을 주면 입력한 값이 같은 형식으로 저장된다.
- 명령줄 `/<키>=<값>` 이 응답 파일보다 이긴다.
- **비밀번호는 응답 파일 · 명령줄에 넣지 않는다.** `AdminPasswordFile=` · `PfxPasswordFile=` · `JoinTokenFile=` 로 파일 경로만 주면 설치 관리자가 읽은 뒤 지운다. `/AdminPassword=` 같은 값 인자는 무시하고 로그에 경고한다.
- 검사가 하나라도 실패하면 아무것도 바꾸지 않고 0 이 아닌 종료 코드로 끝나며, 항목과 사유는 설치 로그(`[open-nvr] check error <키>: <사유>`)에 남는다.
- 업그레이드 · 재설치에서는 기존 설정을 그대로 둔다. 바꾸려면 `/KeepSettings=0` 과 바꿀 키를 준다.

| 종료 코드 | 뜻 |
|---|---|
| 0 | 설치 · 확인 모두 성공 |
| 1 | 시작 전에 멈춤(지원하지 않는 OS · 낮은 판 등) |
| 7 | 설정 검사 실패 또는 업그레이드 사전 확인 · 정지 · 백업 실패 — 아무것도 바꾸지 않음 |
| 20 | 파일은 설치했지만 설치 뒤 확인(무결성 · 서비스 등록 · 상태 · 자가 진단)이 실패 — 로그 참고 |

## 만들기

Release 빌드(`scripts/check.ps1`) 뒤 저장소 루트에서:

```
powershell -NoProfile -ExecutionPolicy Bypass -File installer/build.ps1 [-BuildDir build/check] [-Version 1.2.3] [-OutDir dist]
```

- Inno Setup 위치는 환경 변수 `INNO_SETUP_DIR`(ISCC.exe 가 있는 폴더), 없으면 `F:\DevTools\InnoSetup6` → `%LOCALAPPDATA%\Programs\Inno Setup 6`(사용자 단위) → `%ProgramFiles(x86)%\Inno Setup 6` → `%ProgramFiles%\Inno Setup 6` 에서 ISCC.exe 가 있는 첫 폴더(`installer/tests/run-tests.ps1` 도 같다).
- 판을 주지 않으면 `CMakeLists.txt` 의 `project(... VERSION ...)` 을 쓴다.
- 실행 파일의 의존 DLL 만 골라 담고(빌드 폴더의 다른 DLL 은 넣지 않는다), Visual C++ 런타임은 앱 폴더에 함께 넣는다.
- 클라이언트 실행 파일이 아직 빌드되지 않았으면 자리 표시 실행 파일로 클라이언트 설치 스크립트가 컴파일되는지만 검사하고 설치 파일은 만들지 않는다.
- 컴파일러 경고도 실패로 본다. `-SignTool "<이름>=<서명 명령>"` 을 주면 설치 파일과 제거 프로그램에 서명한다.

시험(관리자 권한 필요 없음 — 모든 파일은 `%TEMP%` 아래):

```
powershell -NoProfile -ExecutionPolicy Bypass -File installer/tests/run-tests.ps1
```

서버 설치 로직은 `/DSelfTest` 로 만든 자체 시험 설치 파일이 설치 없이 확인하고, 클라이언트는 자리 표시 실행 파일로 현재 사용자 설치(`/CURRENTUSER`) · 업그레이드 · 판 낮추기 거부 · 응답 파일 · 제거를 실제로 해 본다. `/MACHINEDIR=<폴더>` 는 이 시험이 실제 `%ProgramData%` 를 건드리지 않게 하려는 옵션이다.

## 화면 그림

- `assets/screenshots/scenes.json` — 장면 id · 쓰는 설치 관리자 · 순서 · 한 줄 설명(한국어 · 영어).
- `assets/screenshots/<장면 id>.png` — 1440×900 화면 그림. 지금은 "화면 준비 중" 자리 표시다. 실제 화면을 **같은 이름** 으로 넣으면 슬라이드가 그 그림으로 바뀐다.
- `assets/wizard/` — 마법사 왼쪽 · 오른쪽 위 그림(제품 아이콘 + 대표 장면, 배율 100 · 125 · 150 · 200 %).

그림을 바꾼 뒤에는 다시 만든다(Python 3 · Pillow · 맑은 고딕 글꼴):

```
python installer/tools/make_media.py              # 없는 장면만 자리 표시를 그리고 마법사 그림 · 슬라이드 목록을 다시 만든다
python installer/tools/make_media.py --force-placeholders
```

`common/scenes.iss` 는 이 스크립트가 만드는 파일이다 — 손으로 고치지 않는다.

## 파일

| 경로 | 내용 |
|---|---|
| `server/open-nvr-server.iss` · `client/open-nvr-client.iss` | 설치 스크립트(설정 창 · 업그레이드 · 제거) |
| `common/setup.iss` · `common/code.iss` · `common/messages.iss` | 함께 쓰는 설정 · 코드 · 화면 문구(한국어 · 영어) |
| `answers/` | 조용한 설치 응답 파일 예 |
| `build.ps1` · `tests/` · `tools/` | 만들기 · 시험 · 그림 생성 |
