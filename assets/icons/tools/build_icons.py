#!/usr/bin/env python3
"""Open NVR 아이콘 자산을 SVG 원본에서 다시 만든다.

    python assets/icons/tools/build_icons.py [--chrome <chrome.exe 또는 msedge.exe>]

원본:
  assets/icons/server/nvr-server.svg · assets/icons/client/nvr-client.svg (256 격자)
  + 아래 SMALL 의 16 · 20 · 24 px 단순화 판(각 크기의 픽셀 격자에 맞춘 좌표)
만드는 것(각 아이콘마다):
  <dir>/<base>.ico            16 20 24 32 40 48 64 256 (256 은 PNG 압축, 나머지는 32bpp BMP)
  <dir>/<base>-256.png
  <dir>/hicolor/<n>x<n>/apps/<linux>.png   16 32 48 64 128 256 512
  <dir>/hicolor/scalable/apps/<linux>.svg  (원본 SVG 복사)
렌더링은 헤드리스 Chrome(또는 Edge)이 정확한 픽셀 크기로, 투명 바탕에서 한다. ICO 는 Pillow 없이 직접 묶고,
Pillow(있으면)로 다시 열어 크기 목록을 출력한다.
"""
import argparse
import base64
import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)  # assets/icons

ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 256]
HICOLOR_SIZES = [16, 32, 48, 64, 128, 256, 512]

_GRAD = ('<defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1">'
         '<stop offset="0" stop-color="#1B2D4A"/><stop offset="1" stop-color="#0A1220"/>'
         '</linearGradient></defs>')


def _small(n, body, r):
    """n px 단순화 판: viewBox 0 0 n n, 타일은 바깥 0.5px 안쪽 테두리 없이 꽉 채운다."""
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{n}" height="{n}" viewBox="0 0 {n} {n}">'
            f'{_GRAD}<rect x="0" y="0" width="{n}" height="{n}" rx="{r}" fill="url(#g)"/>{body}</svg>')


# 16 · 20 · 24 px 단순화 판. 좌표는 모두 그 크기의 정수 픽셀 격자 위에 있다.
SMALL = {
    # S1 렌즈 랙: 랙 칸 셋(세 번째는 짧게) + 렌즈 원.
    'server': {
        16: _small(16, '<rect x="2" y="2" width="9" height="3" fill="#4D9BFF"/>'
                       '<rect x="2" y="6" width="9" height="3" fill="#4D9BFF"/>'
                       '<rect x="2" y="10" width="5" height="3" fill="#4D9BFF"/>'
                       '<circle cx="11.5" cy="11.5" r="4" fill="#111D31"/>'
                       '<circle cx="11.5" cy="11.5" r="3" fill="#4D9BFF"/>'
                       '<rect x="10.5" y="10.5" width="2" height="2" fill="#0A1220"/>', 3),
        20: _small(20, '<rect x="2" y="3" width="12" height="4" fill="#4D9BFF"/>'
                       '<rect x="2" y="8" width="12" height="4" fill="#4D9BFF"/>'
                       '<rect x="2" y="13" width="7" height="4" fill="#4D9BFF"/>'
                       '<circle cx="14" cy="14" r="5" fill="#111D31"/>'
                       '<circle cx="14" cy="14" r="4" fill="#4D9BFF"/>'
                       '<circle cx="14" cy="14" r="1.5" fill="#0A1220"/>', 4),
        24: _small(24, '<rect x="3" y="3" width="14" height="4" rx="1" fill="#4D9BFF"/>'
                       '<rect x="3" y="9" width="14" height="4" rx="1" fill="#4D9BFF"/>'
                       '<rect x="3" y="15" width="9" height="4" rx="1" fill="#4D9BFF"/>'
                       '<rect x="5" y="4" width="5" height="2" fill="#0A1220"/>'
                       '<rect x="5" y="10" width="5" height="2" fill="#0A1220"/>'
                       '<circle cx="17" cy="17" r="6" fill="#111D31"/>'
                       '<circle cx="17" cy="17" r="5" fill="#4D9BFF"/>'
                       '<circle cx="17" cy="17" r="2" fill="#0A1220"/>', 5),
    },
    # C11 뷰파인더: 모서리 표시 넷 + 가운데 REC 점.
    'client': {
        16: _small(16, '<path d="M3 3h4v2H5v2H3zM9 3h4v4h-2V5H9zM13 9v4H9v-2h2V9zM3 9h2v2h2v2H3z" fill="#4D9BFF"/>'
                       '<rect x="6" y="6" width="4" height="4" rx="1" fill="#FF5B52"/>', 3),
        20: _small(20, '<path d="M3 3h5v2H5v3H3zM12 3h5v5h-2V5h-3zM17 12v5h-5v-2h3v-3zM3 12h2v3h3v2H3z" fill="#4D9BFF"/>'
                       '<circle cx="10" cy="10" r="2.5" fill="#FF5B52"/>', 4),
        24: _small(24, '<path d="M4 4h6v3H7v3H4zM14 4h6v6h-3V7h-3zM20 14v6h-6v-3h3v-3zM4 14h3v3h3v3H4z" fill="#4D9BFF"/>'
                       '<circle cx="12" cy="12" r="3" fill="#FF5B52"/>', 5),
    },
}

ICONS = {
    'server': {'dir': 'server', 'base': 'nvr-server', 'linux': 'open-nvr-server'},
    'client': {'dir': 'client', 'base': 'nvr-client', 'linux': 'open-nvr-client'},
}

CHROME_CANDIDATES = [
    r'C:\Program Files\Google\Chrome\Application\chrome.exe',
    r'C:\Program Files (x86)\Google\Chrome\Application\chrome.exe',
    r'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',
    r'C:\Program Files\Microsoft\Edge\Application\msedge.exe',
    'google-chrome', 'chromium', 'chromium-browser', 'microsoft-edge',
]


def find_chrome(explicit):
    for c in ([explicit] if explicit else CHROME_CANDIDATES):
        p = c if os.path.isfile(c) else shutil.which(c)
        if p:
            return p
    sys.exit('Chrome/Edge 를 찾지 못했다 — --chrome <경로> 로 준다.')


def render(chrome, jobs, tmp):
    """jobs: [(svg_text, size)] → {(index): RGBA PNG bytes}. 한 페이지에 정수 좌표로 늘어놓고 한 번 찍어 자른다."""
    from_png = _png_reader()
    gap, x, imgs, boxes = 4, 0, [], []
    for i, (svg, n) in enumerate(jobs):
        uri = 'data:image/svg+xml;base64,' + base64.b64encode(svg.encode('utf-8')).decode('ascii')
        imgs.append(f'<img src="{uri}" style="left:{x}px;top:0;width:{n}px;height:{n}px">')
        boxes.append((x, n))
        x += n + gap
    width, height = x, max(n for _, n in jobs)
    html = ('<!doctype html><html><head><meta charset="utf-8"><style>'
            'html,body{margin:0;padding:0;background:transparent;overflow:hidden}'
            'img{position:absolute;display:block}</style></head><body>' + ''.join(imgs) + '</body></html>')
    page = os.path.join(tmp, 'page.html')
    shot = os.path.join(tmp, 'shot.png')
    with open(page, 'w', encoding='utf-8') as f:
        f.write(html)
    if os.path.exists(shot):
        os.remove(shot)
    subprocess.run([chrome, '--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run',
                    f'--user-data-dir={os.path.join(tmp, "profile")}',
                    '--force-device-scale-factor=1', '--default-background-color=00000000',
                    f'--window-size={width},{height}', f'--screenshot={shot}',
                    'file:///' + page.replace('\\', '/')],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    sheet = from_png(shot)
    if sheet.size != (width, height):
        sys.exit(f'스크린숏 크기가 다르다: {sheet.size} != {(width, height)}')
    out = []
    for bx, n in boxes:
        buf = io.BytesIO()
        sheet.crop((bx, 0, bx + n, n)).save(buf, 'PNG', optimize=True)
        out.append(buf.getvalue())
    return out


def _png_reader():
    from PIL import Image

    def read(path):
        with Image.open(path) as im:
            return im.convert('RGBA')
    return read


def _bmp_entry(png_bytes):
    """32bpp BGRA DIB(비곱셈 알파) + 1bpp AND 마스크 — 아이콘 디렉터리 항목용."""
    from PIL import Image
    im = Image.open(io.BytesIO(png_bytes)).convert('RGBA')
    w, h = im.size
    px = im.load()
    xor = bytearray()
    mask_stride = ((w + 31) // 32) * 4
    andm = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(mask_stride)
        for x in range(w):
            r, g, b, a = px[x, y]
            xor += bytes((b, g, r, a))
            if a == 0:
                row[x // 8] |= 0x80 >> (x % 8)
        andm += row
    header = struct.pack('<IiiHHIIiiII', 40, w, h * 2, 1, 32, 0, len(xor) + len(andm), 0, 0, 0, 0)
    return header + bytes(xor) + bytes(andm)


def write_ico(path, pngs):
    """pngs: {size: png bytes}. 256 은 PNG 그대로, 나머지는 BMP 로 넣는다(Windows XP 이후 탐색기 · rc.exe 호환)."""
    sizes = sorted(pngs)
    datas = [pngs[s] if s >= 256 else _bmp_entry(pngs[s]) for s in sizes]
    out = bytearray(struct.pack('<HHH', 0, 1, len(sizes)))
    offset = 6 + 16 * len(sizes)
    for s, d in zip(sizes, datas):
        out += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(d), offset)
        offset += len(d)
    for d in datas:
        out += d
    with open(path, 'wb') as f:
        f.write(out)


def build(chrome):
    with tempfile.TemporaryDirectory(prefix='nvr-icons-') as tmp:
        for key, meta in ICONS.items():
            d = os.path.join(ROOT, meta['dir'])
            src_path = os.path.join(d, meta['base'] + '.svg')
            with open(src_path, encoding='utf-8') as f:
                full = f.read()
            sizes = sorted(set(ICO_SIZES) | set(HICOLOR_SIZES))
            jobs = [(SMALL[key].get(n, full), n) for n in sizes]
            pngs = dict(zip(sizes, render(chrome, jobs, tmp)))

            write_ico(os.path.join(d, meta['base'] + '.ico'), {n: pngs[n] for n in ICO_SIZES})
            with open(os.path.join(d, meta['base'] + '-256.png'), 'wb') as f:
                f.write(pngs[256])
            for n in HICOLOR_SIZES:
                p = os.path.join(d, 'hicolor', f'{n}x{n}', 'apps', meta['linux'] + '.png')
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, 'wb') as f:
                    f.write(pngs[n])
            sp = os.path.join(d, 'hicolor', 'scalable', 'apps', meta['linux'] + '.svg')
            os.makedirs(os.path.dirname(sp), exist_ok=True)
            shutil.copyfile(src_path, sp)
            report(os.path.join(d, meta['base'] + '.ico'))


def report(ico_path):
    from PIL import Image
    with Image.open(ico_path) as im:
        print(os.path.relpath(ico_path, ROOT), sorted(im.info['sizes']))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--chrome', help='chrome.exe / msedge.exe 경로(없으면 흔한 위치에서 찾는다)')
    a = ap.parse_args()
    build(find_chrome(a.chrome))


if __name__ == '__main__':
    main()
