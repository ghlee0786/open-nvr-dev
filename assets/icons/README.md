# Open NVR 아이콘

## 출처

- 클라이언트: **뷰파인더** — 화면 모서리 표시(뷰파인더) 안의 REC 점.
- 서버: **렌즈 랙** — 랙 유닛 세 칸과 렌즈 배지.

원본은 256 × 256 격자의 SVG(`server/nvr-server.svg` · `client/nvr-client.svg`)다. 16 · 20 · 24 px 는 원본을 줄이면 흐려지므로 각 크기의 정수 픽셀 격자에 맞춘 단순화 판을 쓴다(`tools/build_icons.py` 의 `SMALL`). 서버 단순화 판은 세 번째 칸을 짧게 하고 상태 LED 를 뺐고, 클라이언트는 모서리 표시를 직각으로, REC 점을 키웠다.

## 파일과 쓰임

| 쓰는 곳 | 파일 |
|---|---|
| `nvr-server.exe` 리소스 아이콘(탐색기 · 작업 관리자 · 서비스 실행 파일) | `server/nvr-server.ico` |
| 설치 관리자 화면 · Windows 프로그램 목록(`ARPPRODUCTICON`) | 같은 `.ico` |
| 시작 메뉴 "Open NVR Server 진단" 바로 가기 | 같은 `.ico` |
| 문서(운용설명서 · README · 릴리스 노트) | `server/nvr-server.svg`(원본) · `server/nvr-server-256.png` |
| Linux 데스크톱 · 패키지(hicolor 테마) | `server/hicolor/<n>x<n>/apps/open-nvr-server.png`(16 32 48 64 128 256 512) · `server/hicolor/scalable/apps/open-nvr-server.svg` |

클라이언트는 `client/` 에 같은 구성이다 — `nvr-client.svg` · `nvr-client.ico` · `nvr-client-256.png` · hicolor 이름 `open-nvr-client`. 아이콘은 실행 파일 리소스에 들어가므로 제품 무결성 매니페스트 대상이다.

`.ico` 한 파일에 든 크기: 16 · 20 · 24 · 32 · 40 · 48 · 64 · 256 px(20 · 40 은 Windows 125 % · 250 % 배율의 작은 아이콘). 16 · 20 · 24 는 단순화 판, 나머지는 원본이다. 256 은 PNG 압축, 나머지는 32bpp BMP(비곱셈 알파 + AND 마스크)로 넣어 탐색기 · `rc.exe` 와 호환된다. 모든 PNG 는 투명 바탕이다.

## 다시 만드는 법

저장소 루트에서:

```
python assets/icons/tools/build_icons.py
```

- 필요한 것: Python 3 · Pillow · Chrome 또는 Edge(흔한 설치 위치에서 찾는다 — 다른 곳이면 `--chrome <chrome.exe 또는 msedge.exe 경로>`).
- 헤드리스 Chrome 이 SVG 를 각 크기의 정확한 픽셀로, 투명 바탕에서 렌더링하고, 스크립트가 PNG 를 나눠 쓰고 ICO 를 묶는다. 끝에 각 `.ico` 를 Pillow 로 다시 열어 든 크기 목록을 출력한다.
- 그림을 바꿀 때는 `server/nvr-server.svg` · `client/nvr-client.svg` 와(작은 크기도 바뀌면) 스크립트의 `SMALL` 을 고친 뒤 다시 돌린다. hicolor `scalable` SVG 는 원본의 복사본이다.

## 색 값

| 쓰임 | 값 |
|---|---|
| 타일 그라데이션(위 → 아래) | `#1B2D4A` → `#0A1220` |
| 타일 안쪽 테두리 | `#FFFFFF` 불투명도 0.10 |
| 주색(랙 칸 · 렌즈 · 뷰파인더 모서리) | `#4D9BFF` |
| 어두운 홈(랙 슬롯 · 렌즈 동공) | `#0A1220` |
| 렌즈 둘레 | `#111D31` |
| 상태 LED(서버) | `#36D399` |
| 렌즈 반사(서버) | `#EAF2FF` |
| REC 점(클라이언트) | `#FF5B52` |
