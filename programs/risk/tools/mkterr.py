"""DOMINIUM - builds RISK.TER, the territory map, from the world map picture RISK.PNG.

Every pixel of the 720x480 map gets the number of the territory it belongs to (1-42), or 0
(sea, borders, labels). Each territory is flood-filled from a seed point and stops at the dark
border lines; pixels still unassigned inside a territory (the dark letters of its label) are
then given to the territory around them. The file is run-length coded:
    "TER1", width (u16), height (u16), then (count u8, id u8) pairs, row after row,
then "POS1" and for each territory the point for its army token (x u16, y u16): the pixel
farthest from its borders and from the dark lettering of the map.

usage: python mkterr.py RISK.PNG RISK.TER [debug.png]
"""
import sys
from collections import deque
from PIL import Image

# seed points on the 720x480 picture, in the game's territory order (see game.c)
SEEDS = [
    # North America
    (40, 92), (150, 80), (250, 60), (100, 112), (150, 140), (205, 140), (100, 160), (170, 200), (110, 240),
    # South America
    (190, 280), (165, 330), (235, 330), (175, 410),
    # Europe
    (300, 100), (280, 130), (350, 100), (345, 185), (290, 215), (370, 215), (430, 118),
    # Africa
    (310, 330), (385, 300), (430, 355), (370, 380), (380, 445), (452, 428),
    # Asia
    (490, 140), (545, 100), (578, 68), (650, 70), (590, 130), (590, 175), ((660, 190), (665, 140), (672, 160)),
    (478, 178), (575, 208), (450, 260), (520, 270), (590, 290),
    # Australia
    ((580, 370), (560, 345), (595, 345), (605, 355), (600, 380), (575, 378), (615, 368)),
    ((650, 345), (640, 325), (655, 330), (665, 345), (680, 340), (660, 338)),
    (610, 440), (670, 430),
]

BORDER_LUM = 150     # border lines are 1 pixel, antialiased: 50-130
LINE_LUM = 120       # the darkest part of a line, grown by a pixel to close diagonal gaps


def lum(p):
    return (p[0] * 299 + p[1] * 587 + p[2] * 114) // 1000


def main():
    im = Image.open(sys.argv[1]).convert('RGB')
    W, H = im.size
    px = im.load()
    L = [[lum(px[x, y]) for x in range(W)] for y in range(H)]
    dark = [[L[y][x] < BORDER_LUM for x in range(W)] for y in range(H)]
    for y in range(1, H - 1):
        for x in range(1, W - 1):
            if L[y][x] < LINE_LUM:
                dark[y][x + 1] = dark[y][x - 1] = dark[y + 1][x] = dark[y - 1][x] = True
    ids = [[0] * W for _ in range(H)]

    seeds = []
    for t, sd in enumerate(SEEDS, 1):
        for p in (sd if isinstance(sd[0], tuple) else (sd,)):
            seeds.append((t, p))
    for t, (sx, sy) in seeds:
        # the nearest light pixel to the seed
        best = None
        for r in range(0, 12):
            for dy in range(-r, r + 1):
                for dx in range(-r, r + 1):
                    x, y = sx + dx, sy + dy
                    if 0 <= x < W and 0 <= y < H and not dark[y][x] and ids[y][x] == 0:
                        best = (x, y)
                        break
                if best:
                    break
            if best:
                break
        if not best:
            print('territory', t, 'no seed near', (sx, sy))
            continue
        q = deque([best])
        ids[best[1]][best[0]] = t
        got = [best]
        while q:
            x, y = q.popleft()
            for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if 0 <= nx < W and 0 <= ny < H and ids[ny][nx] == 0 and not dark[ny][nx]:
                    ids[ny][nx] = t
                    q.append((nx, ny))
                    got.append((nx, ny))
        if len(got) > 20000:            # the seed was in the sea: undo
            print('territory', t, 'seed', (sx, sy), 'floods', len(got), 'pixels: dropped')
            for x, y in got:
                ids[y][x] = 0

    # dark pixels (letters, thin lines) enclosed by one territory: a few rounds of growth into
    # dark pixels whose neighbours belong to a single territory
    for _ in range(4):
        changes = []
        for y in range(1, H - 1):
            row = ids[y]
            for x in range(1, W - 1):
                if row[x] == 0 and dark[y][x]:
                    n = {ids[y][x + 1], ids[y][x - 1], ids[y + 1][x], ids[y - 1][x]} - {0}
                    if len(n) == 1:
                        changes.append((x, y, n.pop()))
        for x, y, t in changes:
            ids[y][x] = t

    area = [0] * (len(SEEDS) + 1)
    for y in range(H):
        for x in range(W):
            area[ids[y][x]] += 1
    for t in range(1, len(SEEDS) + 1):
        print(t, SEEDS[t - 1], area[t])

    out = bytearray(b'TER1') + W.to_bytes(2, 'little') + H.to_bytes(2, 'little')
    for y in range(H):
        x = 0
        while x < W:
            v = ids[y][x]
            n = 1
            while x + n < W and ids[y][x + n] == v and n < 255:
                n += 1
            out += bytes((n, v))
            x += n
    # token points: a distance transform from everything that is not light inside the territory
    out += b'POS1'
    for t in range(1, len(SEEDS) + 1):
        dist = {}
        q = deque()
        cx = cy = n = 0
        for y in range(H):
            for x in range(W):
                if ids[y][x] == t:
                    cx += x; cy += y; n += 1
                    if dark[y][x] or any(not (0 <= a < W and 0 <= b < H) or ids[b][a] != t
                                         for a, b in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1))):
                        dist[(x, y)] = 0
                        q.append((x, y))
        while q:
            x, y = q.popleft()
            d = dist[(x, y)]
            for a, b in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if 0 <= a < W and 0 <= b < H and ids[b][a] == t and (a, b) not in dist:
                    dist[(a, b)] = d + 1
                    q.append((a, b))
        cx /= max(n, 1); cy /= max(n, 1)
        best = max(dist.items(), key=lambda kv: (min(kv[1], 14), -((kv[0][0] - cx) ** 2 + (kv[0][1] - cy) ** 2)))
        (bx, by), bd = best
        out += bx.to_bytes(2, 'little') + by.to_bytes(2, 'little')
        print('token', t, (bx, by), 'room', bd)
    open(sys.argv[2], 'wb').write(out)
    print('written', len(out), 'bytes')

    if len(sys.argv) > 3:
        import colorsys
        dbg = im.copy()
        d = dbg.load()
        for y in range(H):
            for x in range(W):
                t = ids[y][x]
                if t:
                    r, g, b = colorsys.hsv_to_rgb((t * 0.618) % 1.0, 0.8, 0.95)
                    p = d[x, y]
                    d[x, y] = (int(p[0] * 0.3 + r * 180), int(p[1] * 0.3 + g * 180), int(p[2] * 0.3 + b * 180))
        dbg.save(sys.argv[3])


main()
