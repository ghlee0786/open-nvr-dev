# 내보내기 작업(exports — PRD R16 · R8.9): 요청 검사 · 계획 · 상태 기계. 실행(격리 하위 프로세스)은 E3-6.
# nvrexport(FFmpeg 없음)만 링크한다 — FFmpeg 는 nvr-export 쪽이다.
nvr_server_module(export
  DEPS nvrsrv_db nvrsrv_auth nvrexport nvrstore nvrcore)
