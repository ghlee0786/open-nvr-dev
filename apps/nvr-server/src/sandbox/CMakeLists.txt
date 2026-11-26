# 하위 프로세스 격리(PRD R16 · R22.5) — Windows Job 객체 · 익명 파이프 · 최소 환경(E3-1). 권한 낮추기는 E3-2, Linux 는 E3-2L.
find_package(Threads REQUIRED)

nvr_server_module(sandbox
  DEPS Threads::Threads
)
