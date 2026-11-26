"""헤디드 시험(실제 창) — nvr-client 를 띄워 로그인 대화 상자에서 snapshot · click · type · wait_for · screenshot · close.

  python tools/nvr-ui-mcp/tests/headed_check.py [nvr-client.exe]
  ctest -L headed (구성 때 -DNVR_HEADED_TESTS=ON — scripts/check.ps1 의 빌드에는 들어가지 않는다)

화면이 있는 대화형 세션에서만 뜻이 있다. 화면이 없으면 건너뛰지 않고 그 이유로 실패한다(종료 코드 1).
서버는 띄우지 않는다 — 닿지 않는 주소를 주어 로그인 대화 상자가 떠 있는 상태를 시험한다.
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import nvr_ui_core as core  # noqa: E402
import nvr_ui_mcp  # noqa: E402
import nvr_ui_win as win  # noqa: E402


def main() -> int:
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf-8")
    reason = win.interactive_desktop()
    if reason:
        print(f"실패: {reason}")
        return 1
    # 헤디드 E2E · 데모가 잠금을 쥐고 있으면 끝날 때까지 기다린다(ctest TIMEOUT 900 안에서)
    tools = nvr_ui_mcp.Tools(lock=core.HeadedLock(timeout_s=600))
    try:
        r = tools.launch(exe=sys.argv[1] if len(sys.argv) > 1 else None, server="http://127.0.0.1:9", timeout_s=60)
        print("launch:", r)
        snap = tools.snapshot()
        print(snap)
        for name in ("#loginUser", "#loginPassword"):
            if name not in snap:
                raise core.UiError(f"snapshot 에 {name} 가 없다")
        print("click:", tools.click("loginUser"))
        print("type:", tools.type("ui-mcp", "loginUser"))
        print("wait_for:", tools.wait_for("loginUser", text="ui-mcp", timeout_ms=5000))
        shot = tools.screenshot()
        print("screenshot:", shot)
        with open(shot["path"], "rb") as f:
            if f.read(8) != b"\x89PNG\r\n\x1a\n" or shot["width"] < 100 or shot["height"] < 50:
                raise core.UiError(f"스크린샷이 이상하다: {shot}")
        el = tools.screenshot("loginUser")
        print("screenshot(loginUser):", el)
        print("close:", tools.close())
        print("통과")
        return 0
    except core.UiError as e:
        print(f"실패: {e}")
        return 1
    finally:
        if tools.session:
            tools.close()


if __name__ == "__main__":
    sys.exit(main())
