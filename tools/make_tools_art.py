#!/usr/bin/env python3
"""Makes src/fonts/SkerbieTools.h: the Tools Home tiles 1 bit, 1 = ink, and
src/fonts/SkerbieRelic.h: the sleep screen, 4 grey levels.

From Skerbie Art 01 (ChatGPT, skerb-collab handoffs/2026-12-21): Connections64, Settings64, Join64, Books48.
Sleep screen, picked by George (skerb-collab handoffs/2026-12-22/Tools-Lock): Dormant-Relic.bmp, kept pixel for pixel.
Keyboard, Gamepad, Macro, SdCard and Bluetooth are stand-ins drawn here until there is Skerbie art for them.
Run from the repo root: python3 tools/make_tools_art.py
"""
from pathlib import Path

from PIL import Image, ImageDraw

ART = Path('assets/skerbie')
OUT = Path('src/fonts/SkerbieTools.h')
RELIC_OUT = Path('src/fonts/SkerbieRelic.h')


def crystal(d, cx, cy, w, h):
    """The small sigil every Skerbie icon carries."""
    a, b, t = w // 2, h // 2, w // 3
    pts = [(cx, cy - b), (cx + a, cy - b + t + 2), (cx + a, cy + b - t - 2), (cx, cy + b),
           (cx - a, cy + b - t - 2), (cx - a, cy - b + t + 2)]
    d.polygon(pts, fill=1, outline=0)
    d.line([(cx + a - 1, cy - b + t + 2), (cx - a + 1, cy)], fill=0)
    d.line([(cx - a + 1, cy), (cx, cy + 3), (cx, cy + b)], fill=0)
    d.point([(cx - 2, cy - 5), (cx + 2, cy + 2)], fill=0)


def pixel_frame(d, x0, y0, x1, y1, s=2, w=2, fill=1):
    """Outline with stepped corners, like the buttons."""
    for inset, colour in ((0, 0), (w, fill)):
        a, b, c, e = x0 + inset, y0 + inset, x1 - inset, y1 - inset
        d.rectangle((a + 2 * s, b, c - 2 * s, e), fill=colour)
        d.rectangle((a + s, b + s, c - s, e - s), fill=colour)
        d.rectangle((a, b + 2 * s, c, e - 2 * s), fill=colour)


def new(size=64):
    im = Image.new('1', (size, size), 1)
    return im, ImageDraw.Draw(im)


def keyboard():
    im, d = new()
    pixel_frame(d, 1, 14, 62, 51)
    d.rectangle((5, 52, 58, 53), fill=0)
    for row, (x, n) in enumerate(((7, 7), (10, 6))):
        for i in range(n):
            left = x + i * 7 + (0 if i < n / 2 else 1)
            d.rectangle((left, 20 + row * 8, left + 4, 24 + row * 8), fill=0)
    for x0, x1 in ((7, 13), (17, 46), (50, 56)):
        d.rectangle((x0, 38, x1, 44), fill=0)
    d.rectangle((29, 6, 34, 7), fill=0)
    d.line((31, 7, 31, 13), fill=0)
    d.line((32, 7, 32, 13), fill=0)
    return im


def gamepad():
    im, d = new()
    body = [(14, 16), (49, 16), (56, 22), (62, 44), (60, 51), (53, 53), (43, 43), (20, 43), (10, 53), (3, 51),
            (1, 44), (7, 22)]
    d.polygon(body, fill=0)
    inner = [(15, 18), (48, 18), (54, 23), (59, 44), (58, 49), (53, 50), (44, 41), (19, 41), (10, 50), (5, 49),
             (4, 44), (9, 23)]
    d.polygon(inner, fill=1)
    d.rectangle((13, 27, 23, 30), fill=0)
    d.rectangle((16, 24, 20, 33), fill=0)
    for x, y in ((46, 22), (46, 32), (41, 27), (51, 27)):
        d.rectangle((x - 1, y, x + 2, y + 3), fill=0)
    crystal(d, 32, 29, 12, 20)
    for x in (12, 45):
        d.rectangle((x, 12, x + 7, 14), fill=0)
    return im


def macro():
    im, d = new()
    pixel_frame(d, 6, 4, 57, 55)
    pixel_frame(d, 13, 8, 50, 43)
    d.rectangle((9, 57, 54, 58), fill=0)
    for a, b in (((6, 52), (13, 43)), ((57, 52), (50, 43))):
        d.line((a, b), fill=0, width=2)
    d.polygon([(34, 11), (22, 28), (30, 28), (27, 41), (42, 22), (33, 22), (38, 11)], fill=0)
    return im


def sd_card(size=64):
    im, d = new(size)
    k = size / 64
    p = lambda *v: tuple(round(i * k) for i in v)
    d.polygon(p(12, 3, 42, 3, 53, 14, 53, 60, 12, 60), fill=0)
    d.polygon([(x, y) for x, y in zip(*[iter((round(12 * k) + 2, round(3 * k) + 2, round(42 * k) - 1, round(3 * k) + 2,
                                              round(53 * k) - 2, round(14 * k) + 1, round(53 * k) - 2,
                                              round(60 * k) - 2, round(12 * k) + 2, round(60 * k) - 2))] * 2)], fill=1)
    for i in range(4):
        d.rectangle(p(18 + i * 7, 8, 21 + i * 7, 17), fill=0)
    crystal(d, round(32 * k), round(39 * k), round(18 * k), round(34 * k))
    return im


def bluetooth():
    im, d = new()
    for off in (0, 1, 2):
        d.line([(20 + off, 20), (43 + off, 43), (31 + off, 55), (31 + off, 8), (43 + off, 20), (20 + off, 43)], fill=0)
    for r, x in ((4, 52), (9, 57)):
        d.line([(x, 32 - r), (x + 2, 32 - r + 3), (x + 2, 32 + r - 3), (x, 32 + r)], fill=0, width=2)
        d.line([(63 - x, 32 - r), (61 - x, 32 - r + 3), (61 - x, 32 + r - 3), (63 - x, 32 + r)], fill=0, width=2)
    return im


def load(name):
    return Image.open(ART / name).convert('L').point(lambda v: 255 if v > 127 else 0).convert('1')


def emit(name, im, note=''):
    w, h = im.size
    px = im.load()
    data = bytearray()
    for y in range(h):
        row = bytearray((w + 7) // 8)
        for x in range(w):
            if not px[x, y]:
                row[x // 8] |= 0x80 >> (x % 8)
        data += row
    lines = [f'// {note}'] if note else []
    lines.append(f'const uint8_t k{name}Bits[] = {{')
    lines += ['  ' + ', '.join(f'0x{b:02X}' for b in data[i:i + 20]) + ',' for i in range(0, len(data), 20)]
    lines += ['};', f'constexpr Art {name} = {{k{name}Bits, {w}, {h}}};']
    return '\n'.join(lines)


def relic():
    """The 480 x 800 sleep picture as two 1-bit planes: grey level = 2 * high + low, 0 black .. 3 white."""
    im = Image.open(ART / 'Dormant-Relic.bmp').convert('L')
    assert im.size == (480, 800) and {v for _, v in im.getcolors()} <= {0, 85, 170, 255}
    lines = ['#pragma once', '// Generated by tools/make_tools_art.py. Do not edit by hand.', '#include <cstdint>', 'namespace skerbie {',
             '// 480 x 800, 1 bit a pixel, high bit first. Grey level = 2 * high + low: 0 black, 3 white.',
             f'constexpr int kRelicW = {im.width}, kRelicH = {im.height};']
    for name, bit in (('High', 2), ('Low', 1)):
        plane = im.point(lambda v, b=bit: 255 if (v // 85) & b else 0).convert('1', dither=Image.Dither.NONE).tobytes()
        lines.append(f'const uint8_t kRelic{name}[] = {{')
        lines += ['  ' + ', '.join(f'0x{b:02X}' for b in plane[i:i + 20]) + ',' for i in range(0, len(plane), 20)]
        lines.append('};')
    return '\n'.join(lines + ['}  // namespace skerbie']) + '\n'


def main():
    parts = ['#pragma once', '// Generated by tools/make_tools_art.py. 1 = ink. Do not edit by hand.', '#include <cstdint>',
             'namespace skerbie {', 'struct Art {', '  const uint8_t* bits;', '  int16_t w, h;', '};']
    parts += [emit('Keyboard', keyboard()), emit('Gamepad', gamepad()), emit('Macro', macro()),
              emit('SdCard', sd_card()), emit('SdCard48', sd_card(48)), emit('Bluetooth', bluetooth()),
              emit('Wireless', load('Connections64.png')), emit('Settings', load('Settings64.png')),
              emit('Wifi', load('Join64.png')), emit('Books48', load('Books48.png')),
              '}  // namespace skerbie']
    OUT.write_text('\n'.join(parts) + '\n')
    RELIC_OUT.write_text(relic())


if __name__ == '__main__':
    main()
