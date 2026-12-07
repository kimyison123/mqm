#!/usr/bin/env python3
"""mqm 아이콘(app/res/mqm.ico, demo/res/mqmdemo.ico)을 만든다.  python3 tools/dev/make-icon.py

그림: 둥근 사각형 바탕에, 그래프와 같은 색으로 쌓아 올린 막대 세 개(큐가 쌓여 가는 모습)와 큐 한도 점선.
크기마다 픽셀에 맞춰 따로 그리므로 16픽셀에서도 흐려지지 않는다. Pillow가 필요하다.
"""
import io
import os
import struct

from PIL import Image, ImageDraw

SIZES = [16, 20, 24, 32, 40, 48, 64, 256]
AQUA, YELLOW, MAGENTA = (0x00, 0xB8, 0x94), (0xF2, 0xA6, 0x00), (0xE8, 0x5D, 0x96)  # core/graphview.cpp와 같은 색
HEIGHTS = [0.38, 0.66, 1.0]          # 막대 높이 (왼쪽부터)
SHARES = [0.52, 0.30, 0.18]          # 한 막대 안에서 색이 차지하는 비율 (아래부터)


def draw(size, back, line):
    ss = 8  # 바탕의 둥근 모서리만 크게 그려 줄인다
    big = Image.new("RGBA", (size * ss, size * ss), (0, 0, 0, 0))
    ImageDraw.Draw(big).rounded_rectangle([0, 0, size * ss - 1, size * ss - 1], radius=round(size * ss * 0.19), fill=back + (255,))
    img = big.resize((size, size), Image.LANCZOS)
    d = ImageDraw.Draw(img)

    margin = max(2, round(size * 0.14))
    gap = max(1, round(size * 0.065))
    barw = (size - 2 * margin - 2 * gap) // 3
    left = (size - (3 * barw + 2 * gap)) // 2
    bottom = size - margin               # 막대 바닥 (이 줄은 그리지 않는다)
    top = margin + max(1, round(size * 0.06))
    full = bottom - top

    # 큐 한도 점선
    dash = max(1, round(size / 16))
    y = top - dash - max(1, round(size * 0.03))
    x = left
    while x < left + 3 * barw + 2 * gap:
        d.rectangle([x, y, min(x + 2 * dash, left + 3 * barw + 2 * gap) - 1, y + dash - 1], fill=line + (255,))
        x += 3 * dash

    for i, h in enumerate(HEIGHTS):
        x0 = left + i * (barw + gap)
        height = max(2, round(full * h))
        y1 = bottom
        used = 0
        for j, (color, share) in enumerate(zip((AQUA, YELLOW, MAGENTA), SHARES)):
            seg = height - used if j == 2 else max(1, round(height * share))
            if seg <= 0:
                break
            d.rectangle([x0, y1 - seg, x0 + barw - 1, y1 - 1], fill=color + (255,))
            y1 -= seg
            used += seg
    return img


def write_ico(path, images):
    entries = []
    for img in images:
        w, h = img.size
        if w >= 256:
            buf = io.BytesIO()
            img.save(buf, "PNG")
            data = buf.getvalue()
        else:
            # 32비트 DIB (아래에서 위로) + 1비트 AND 마스크
            px = img.tobytes("raw", "BGRA")
            rows = [px[y * w * 4:(y + 1) * w * 4] for y in range(h)]
            xor = b"".join(reversed(rows))
            stride = ((w + 31) // 32) * 4
            alpha = img.getchannel("A").load()
            mask = bytearray()
            for y in range(h - 1, -1, -1):
                row = bytearray(stride)
                for x in range(w):
                    if alpha[x, y] == 0:
                        row[x // 8] |= 0x80 >> (x % 8)
                mask += row
            data = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, len(xor) + len(mask), 0, 0, 0, 0) + xor + bytes(mask)
        entries.append((w, h, data))
    out = struct.pack("<HHH", 0, 1, len(entries))
    offset = 6 + 16 * len(entries)
    for w, h, data in entries:
        out += struct.pack("<BBBBHHII", w % 256, h % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    for _, _, data in entries:
        out += data
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(out)


if __name__ == "__main__":
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    # mqm: 짙은 남색 바탕.  데모: 구별되도록 회청색 바탕.
    write_ico(os.path.join(root, "app", "res", "mqm.ico"), [draw(s, (0x1B, 0x26, 0x38), (0xFF, 0xFF, 0xFF)) for s in SIZES])
    write_ico(os.path.join(root, "demo", "res", "mqmdemo.ico"), [draw(s, (0x5E, 0x6E, 0x8A), (0xFF, 0xFF, 0xFF)) for s in SIZES])
