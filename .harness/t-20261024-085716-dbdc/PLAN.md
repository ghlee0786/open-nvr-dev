# PLAN — Inno Setup 설치 관리자(서버 · 클라이언트) · 설정 창 · 업그레이드/제거 · 특징 슬라이드

## 목표
사용자 요청: 서버 · 클라이언트를 Inno Setup 설치 관리자로 설치해 쓰고, 업그레이드 때 옛 프로그램 파일은 지우되 설정은 유지,
설치 때 필수 설정을 입력하는 여러 창, 특징 스크린샷 슬라이드, Dev 판과 충돌 없음.
명세: PRD R22.8 · R22.9 · R22.12 · R22.13 · R22.14, 작업 목록 O20 · O23 · O24 · O25. 쓰기 범위 `installer/**` 만.

## 진행
- [ ] 그림: `installer/tools/make_media.py` → `installer/assets/screenshots/*`(자리 표시) · `installer/assets/wizard/*` · `installer/common/scenes.iss`
- [ ] 공용 include: `installer/common/setup.iss` · `messages.iss` · `code.iss`
- [ ] 서버 스크립트(창 12개) · 클라이언트 스크립트(창 6개)
- [ ] `installer/build.ps1` (스테이징 · 자리 표시 클라이언트 · ISCC)
- [ ] 시험: `installer/tests/` — 컴파일 경고 0 · 클라이언트 조용한 설치/업그레이드/제거 · 서버 자체 시험 빌드
- [ ] `installer/README.md`
- [ ] `scripts/check.ps1` 통과

## 새로 온 사람을 위한 맥락
(작업하며 채움)
