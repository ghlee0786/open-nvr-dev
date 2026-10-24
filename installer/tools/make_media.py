#!/usr/bin/env python3
"""설치 관리자 그림을 만든다 — 특징 슬라이드 자리 표시 · 마법사 그림 · 슬라이드 목록 include.

    python installer/tools/make_media.py [--force-placeholders]

입력:
  installer/assets/screenshots/scenes.json   장면 id · 쓰는 설치 관리자 · 순서 · 한 줄 설명(한국어 · 영어)
  installer/assets/screenshots/<id>.png      실제 화면(1440×900). 없으면 자리 표시를 그린다
  assets/icons/{server,client}/*-256.png     제품 아이콘
만드는 것:
  installer/assets/screenshots/<id>.png      없는 장면만 "화면 준비 중" 자리 표시로(--force-placeholders 면 모두 다시)
  installer/assets/wizard/<서버|클라이언트>-{large,small}-<배율>.png
                                            마법사 그림 — 아이콘 + 대표 장면 합성(배율 100 · 125 · 150 · 200 %)
  installer/common/scenes.iss                설치 관리자마다 쓰는 장면 목록 · 한 줄 설명 · [Files] 줄

실제 화면으로 바꿀 때: 같은 이름의 PNG 를 screenshots/ 에 넣고 이 스크립트를 다시 돌린다(마법사 그림이 새 화면으로 다시 합성된다).
색은 제품 디자인 토큰(다크)을 쓴다. 같은 입력이면 같은 그림이 나오도록 시각 · 난수를 쓰지 않는다.
"""
import argparse
import json
import os
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
INSTALLER = os.path.dirname(HERE)
ROOT = os.path.dirname(INSTALLER)
SHOTS = os.path.join(INSTALLER, "assets", "screenshots")
WIZARD = os.path.join(INSTALLER, "assets", "wizard")
ICONS = os.path.join(ROOT, "assets", "icons")

# 디자인 토큰(다크) — docs 의 디자인 시스템 표와 같은 값
BG, CH, PN, TB, LN, LN2 = "#0B0E12", "#080A0D", "#12161C", "#161B22", "#232A34", "#2C3440"
TX, TX3, TX4, AC, REC, VBG = "#E7EBF0", "#A3ADBA", "#87919F", "#4D9BFF", "#FF5B52", "#0E1218"

# 마법사 그림 기준 크기(100 %) — Inno Setup 이 화면 배율에 가장 가까운 것을 고른다
LARGE = (164, 314)
SMALL = (55, 55)
SCALES = [100, 125, 150, 200]

PRODUCT = {"server": "Open NVR Server", "client": "Open NVR Client"}


def font(size, bold=False):
    windir = os.environ.get("WINDIR", r"C:\Windows")
    name = "malgunbd.ttf" if bold else "malgun.ttf"
    path = os.path.join(windir, "Fonts", name)
    if not os.path.exists(path):
        sys.exit(f"글꼴이 없다: {path} (한국어 글자를 그리려면 맑은 고딕이 필요하다)")
    return ImageFont.truetype(path, size)


def icon(kind, size):
    im = Image.open(os.path.join(ICONS, kind, f"nvr-{kind}-256.png")).convert("RGBA")
    return im.resize((size, size), Image.LANCZOS)


def centered(draw, y, text, f, fill, width):
    w = draw.textlength(text, font=f)
    draw.text(((width - w) / 2, y), text, font=f, fill=fill)


def placeholder(scene, w, h):
    """제품 창 뼈대(제목 표시줄 · 패널 · 3×3 영상 칸) 위에 장면 설명 카드를 얹는다."""
    im = Image.new("RGB", (w, h), BG)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, w, 44], fill=CH)
    im.paste(icon("client", 28), (14, 8), icon("client", 28))
    d.text((52, 9), "Open NVR", font=font(20, True), fill=TX)
    d.rectangle([0, 45, 260, h], fill=PN)
    d.line([260, 45, 260, h], fill=LN, width=1)
    for i in range(9):
        d.rounded_rectangle([20, 70 + i * 44, 240, 100 + i * 44], radius=4, fill=TB)
    gx, gy, gw, gh, gap = 280, 64, w - 300, h - 84, 8
    cw, chh = (gw - 2 * gap) / 3, (gh - 2 * gap) / 3
    for r in range(3):
        for c in range(3):
            x0, y0 = gx + c * (cw + gap), gy + r * (chh + gap)
            d.rectangle([x0, y0, x0 + cw, y0 + chh], fill=VBG, outline=LN)
            d.ellipse([x0 + 12, y0 + 12, x0 + 22, y0 + 22], fill=REC)
    # 설명 카드
    cw2, ch2 = 900, 420
    x0, y0 = (w - cw2) // 2, (h - ch2) // 2
    d.rounded_rectangle([x0, y0, x0 + cw2, y0 + ch2], radius=16, fill=PN, outline=LN2, width=2)
    ic = icon("client", 120)
    im.paste(ic, ((w - 120) // 2, y0 + 36), ic)
    centered(d, y0 + 176, scene["ko"], font(40, True), TX, w)
    centered(d, y0 + 234, scene["en"], font(24), TX3, w)
    centered(d, y0 + 292, "화면 준비 중 · Screenshot coming soon", font(28, True), AC, w)
    centered(d, y0 + 342, scene["id"], font(20), TX4, w)
    return im


def cover(im, w, h):
    """비율을 지키며 w×h 를 꽉 채우도록 자른다(가운데 기준)."""
    sw, sh = im.size
    s = max(w / sw, h / sh)
    r = im.resize((max(w, round(sw * s)), max(h, round(sh * s))), Image.LANCZOS)
    x, y = (r.width - w) // 2, (r.height - h) // 2
    return r.crop((x, y, x + w, y + h))


def wizard_large(kind, shot, scale):
    w, h = round(LARGE[0] * scale / 100), round(LARGE[1] * scale / 100)
    im = Image.new("RGB", (w, h), BG)
    # 아래 절반: 대표 장면, 위로 갈수록 바탕색으로 흐려진다
    sh = h // 2
    part = cover(shot.convert("RGB"), w, sh)
    fade = Image.new("L", (w, sh))
    fd = ImageDraw.Draw(fade)
    for y in range(sh):
        fd.line([0, y, w, y], fill=min(255, round(255 * y / (sh * 0.45))))
    im.paste(part, (0, h - sh), fade)
    n = round(w * 0.56)
    ic = icon(kind, n)
    im.paste(ic, ((w - n) // 2, round(h * 0.09)), ic)
    d = ImageDraw.Draw(im)
    f = font(max(10, round(13 * scale / 100)), True)
    for i, line in enumerate(PRODUCT[kind].rsplit(" ", 1)):
        centered(d, round(h * 0.09) + n + round(8 * scale / 100) + i * round(17 * scale / 100), line, f, TX, w)
    return im


def wizard_small(kind, scale):
    n = round(SMALL[0] * scale / 100)
    return icon(kind, n)


def write_iss(data):
    out = [
        "; 생성 파일 — installer/tools/make_media.py 가 installer/assets/screenshots/scenes.json 에서 만든다.",
        "; 손으로 고치지 말고 scenes.json 을 고친 뒤 스크립트를 다시 돌린다.",
        "",
    ]
    for kind in ("server", "client"):
        scenes = sorted((s for s in data["scenes"] if kind in s["installers"]), key=lambda s: s["order"][kind])
        out.append(f'#if Component == "{kind}"')
        out.append(f'  #define Slides "{",".join(s["id"] for s in scenes)}"')
        out.append("[Files]")
        for s in scenes:
            out.append(f'Source: "{{#MediaDir}}\\screenshots\\{s["id"]}.png"; Flags: dontcopy')
        out.append("#endif")
        out.append("")
    out.append("[CustomMessages]")
    for s in data["scenes"]:
        key = "Scene_" + s["id"].replace("-", "_")
        out.append(f"korean.{key}={s['ko']}")
        out.append(f"english.{key}={s['en']}")
    path = os.path.join(INSTALLER, "common", "scenes.iss")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\r\n") as fp:
        fp.write("\n".join(out) + "\n")
    return path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--force-placeholders", action="store_true", help="실제 화면이 있어도 모두 자리 표시로 다시 그린다")
    args = ap.parse_args()
    with open(os.path.join(SHOTS, "scenes.json"), encoding="utf-8") as fp:
        data = json.load(fp)
    w, h = data["size"]
    for s in data["scenes"]:
        path = os.path.join(SHOTS, s["id"] + ".png")
        if args.force_placeholders or not os.path.exists(path):
            placeholder(s, w, h).save(path, optimize=True)
            print("자리 표시", os.path.relpath(path, ROOT))
    os.makedirs(WIZARD, exist_ok=True)
    for kind, sid in data["wizard_scene"].items():
        shot = Image.open(os.path.join(SHOTS, sid + ".png"))
        for sc in SCALES:
            wizard_large(kind, shot, sc).save(os.path.join(WIZARD, f"{kind}-large-{sc}.png"), optimize=True)
            wizard_small(kind, sc).save(os.path.join(WIZARD, f"{kind}-small-{sc}.png"), optimize=True)
        print("마법사 그림", kind, "←", sid)
    print("목록", os.path.relpath(write_iss(data), ROOT))


if __name__ == "__main__":
    main()
