"""run_portslot_test.ps1 이 부르는 파이썬 쪽 확인(tools/onvif-sim/portslot.py).

  portslot_probe.py <sim 폴더> offsets          → OFFSETS 를 JSON 으로
  portslot_probe.py <sim 폴더> trylock <경로>    → 'busy' 또는 'free'
  portslot_probe.py <sim 폴더> hold <결과 파일>  → 슬롯을 잡아 번호를 쓰고 죽을 때까지 쥔다
"""
import json
import os
import sys
import time

sys.path.insert(0, sys.argv[1])
import portslot  # noqa: E402

mode = sys.argv[2]
if mode == "offsets":
    print(json.dumps(portslot.OFFSETS))
elif mode == "trylock":
    h = portslot.try_lock(sys.argv[3])
    print("busy" if h is None else "free")
    if h:
        h.close()
elif mode == "hold":
    slot, h = portslot.acquire_slot()
    out = sys.argv[3]
    with open(out + ".tmp", "w") as f:
        f.write(str(slot))
    os.replace(out + ".tmp", out)
    time.sleep(120)
