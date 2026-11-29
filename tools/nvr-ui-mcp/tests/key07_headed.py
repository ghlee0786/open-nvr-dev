"""헤디드 시험 E2E-KEY-07(PRD R24.9 · SB7) — 분리 창 포커스에서 그리드 키는 그 창에만, 주 창 포커스에서 같은 키는 주 창에만 작용한다.

  python tools/nvr-ui-mcp/tests/key07_headed.py --server <REST 주소> [--fingerprint <SHA-256>] [--user <ID>] [exe]
  비밀번호는 환경 변수 NVR_PASSWORD. 서버 · 카메라는 scripts/e2e.ps1 -Keep 이 띄운 것을 쓴다(그 슬롯의 run.json).

시험 드라이버를 끄고(e2e_port=0) 실제 키보드로 보낸다 — 드라이버 key 는 위젯에 직접 보내 활성 창을 거치지 않으므로
이 행(어느 창이 포커스인가)을 잴 수 없다. 키를 보내기 전에 도구가 대상 요소의 최상위 창을 앞으로 가져온다.
그리드 키는 타일 최대화(Return · tile.maximize, Scope::Grid)를 쓴다: 그 창의 타일 S1-10-0-0 이 커지고 다른 창의 타일은 그대로여야 한다.
화면이 있는 대화형 세션에서만 뜻이 있다(없으면 실패). 도는 동안 마우스 · 키보드를 건드리지 않는다.
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import nvr_ui_core as core  # noqa: E402
import nvr_ui_mcp  # noqa: E402
import nvr_ui_win as win  # noqa: E402

TILE = "S1-10-0-0"


def tiles(tools):
    """최상위 창마다 {창 이름: (타일 node, 타일 rect)} — 분리 창과 주 창의 타일은 objectName 이 같아 창으로 가른다."""
    tools.snapshot()
    out = {}
    for n in tools.session.nodes:
        if n.window is not None and tools.session._objname(n) == TILE:
            out[n.window.info.name] = (n, tuple(n.info.rect))
    return out


def wait_windows(tools, count, timeout_s=15):
    end = time.time() + timeout_s
    while time.time() < end:
        t = tiles(tools)
        if len(t) >= count:
            return t
        time.sleep(0.5)
    raise core.UiError(f"타일 {TILE} 가 있는 창이 {count}개가 되지 않았다: {list(tiles(tools))}")


def area(rect):
    return rect[2] * rect[3]


def press_in(tools, title, t):
    """그 창의 타일을 실제 마우스로 골라 그 창을 활성으로 만들고 Return 을 실제 키보드로 보낸다."""
    node, _ = t[title]
    tools.click(node.ref)
    tools.key("Return", node.ref)
    time.sleep(1.5)


def check(before, after, acted):
    for title, (_, rect) in before.items():
        grew = area(after[title][1]) > area(rect) * 1.5
        if title == acted and not grew:
            raise core.UiError(f"포커스 창 '{title}' 의 타일이 커지지 않았다: {rect} → {after[title][1]}")
        if title != acted and after[title][1] != rect:
            raise core.UiError(f"포커스가 아닌 창 '{title}' 의 타일이 바뀌었다: {rect} → {after[title][1]}")


def main() -> int:
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser()
    ap.add_argument("exe", nargs="?")
    ap.add_argument("--server", required=True)
    ap.add_argument("--fingerprint")
    ap.add_argument("--user", default="ops.admin")
    a = ap.parse_args()
    reason = win.interactive_desktop()
    if reason:
        print(f"실패: {reason}")
        return 1
    tools = nvr_ui_mcp.Tools(lock=core.HeadedLock(timeout_s=600))
    try:
        print("launch:", tools.launch(exe=a.exe, server=a.server, fingerprint=a.fingerprint, user=a.user,
                                      password=os.environ.get("NVR_PASSWORD"), e2e_port=0, timeout_s=90))
        print("wait 라이브:", tools.wait_for("S1-06", timeout_ms=60000))
        main_title = list(wait_windows(tools, 1))[0]
        print("분리:", tools.click("S1-06"))
        # 분리하면 활성 탭(2×2)이 분리 창으로 옮겨 주 창에는 그 타일이 없다(19:49 탐침) — 주 창에서 다른 탭(4×4)을 연다
        tools.snapshot()
        other = next((n for n in tools.session.nodes if n.info.role == "tab" and n.info.name == "4×4"
                      and n.window is not None and n.window.info.name == main_title), None)
        if other is None:
            raise core.UiError(f"주 창 '{main_title}' 에 다른 탭(4×4)이 없다")
        print("주 창 4×4:", tools.click(other.ref))
        t0 = wait_windows(tools, 2)
        detached = next(x for x in t0 if x != main_title)
        print(f"창: 주 '{main_title}' · 분리 '{detached}'")

        press_in(tools, detached, t0)                       # 분리 창 포커스에서 그리드 키
        t1 = tiles(tools)
        check(t0, t1, detached)
        print("분리 창 Return: 분리 창만 최대화 — 통과")
        press_in(tools, detached, t1)                       # 되돌림(Return 은 최대화 토글)
        t2 = tiles(tools)

        press_in(tools, main_title, t2)                     # 주 창 포커스에서 같은 키
        t3 = tiles(tools)
        check(t2, t3, main_title)
        print("주 창 Return: 주 창만 최대화 — 통과")
        press_in(tools, main_title, t3)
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
