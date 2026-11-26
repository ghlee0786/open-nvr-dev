# 하위 프로세스 격리(PRD R16 · R22.5) — Windows AppContainer/제한 토큰 · 쓰기 ACL(E3-2) + Job 객체 · 익명 파이프 · 최소 환경(E3-1).
# Linux 는 E3-2L.
find_package(Threads REQUIRED)

nvr_server_module(sandbox
  DEPS Threads::Threads $<$<PLATFORM_ID:Windows>:userenv>
)
