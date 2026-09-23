"""Generates assets/sprites/hero.png: a 32x32 pixel-art character sprite sheet.

Rows: idle(4), walk(8), run(8), jump(4), attack(4). Character faces right.
Pure Python, no dependencies. Run: python scripts/gen_hero_sprite.py
"""
import json
import math
import os
import struct
import zlib

FW, FH = 32, 32
GROUND_Y = 29  # y of the lowest boot row minus one (boots are 2px tall)

PAL = {
    "o":   (34, 22, 38, 255),     # outline
    "sk":  (246, 196, 150, 255),  # skin
    "skd": (206, 142, 104, 255),
    "blu": (236, 132, 132, 255),  # blush
    "hr":  (104, 58, 40, 255),    # hair
    "hrd": (70, 38, 30, 255),
    "hrl": (150, 90, 56, 255),
    "sh":  (60, 116, 196, 255),   # shirt
    "shd": (40, 76, 142, 255),
    "shl": (100, 158, 228, 255),
    "pn":  (74, 66, 98, 255),     # pants
    "pnd": (50, 44, 70, 255),
    "bt":  (122, 74, 44, 255),    # boots
    "btd": (82, 48, 30, 255),
    "blt": (232, 188, 80, 255),   # belt buckle
    "sc":  (226, 64, 64, 255),    # scarf
    "scd": (158, 36, 50, 255),
    "ey":  (34, 22, 38, 255),
}


class Frame:
    def __init__(self):
        self.px = [[None] * FW for _ in range(FH)]

    def set(self, x, y, c):
        x, y = int(x), int(y)
        if 0 <= x < FW and 0 <= y < FH:
            self.px[y][x] = c

    def get(self, x, y):
        if 0 <= x < FW and 0 <= y < FH:
            return self.px[y][x]
        return None

    def stamp(self, x, y, w, c):
        x0 = int(math.floor(x - w / 2 + 0.5))
        y0 = int(math.floor(y - w / 2 + 0.5))
        for iy in range(w):
            for ix in range(w):
                self.set(x0 + ix, y0 + iy, c)

    def line(self, p0, p1, w, c):
        dx, dy = p1[0] - p0[0], p1[1] - p0[1]
        n = int(max(abs(dx), abs(dy)) * 2) + 1
        for i in range(n + 1):
            t = i / n
            self.stamp(p0[0] + dx * t, p0[1] + dy * t, w, c)

    def outline(self):
        add = []
        for y in range(FH):
            for x in range(FW):
                if self.px[y][x] is not None:
                    continue
                for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                    n = self.get(nx, ny)
                    if n is not None and n != "o":
                        add.append((x, y))
                        break
        for x, y in add:
            self.px[y][x] = "o"


def limb(origin, a, bend, l0, l1, knee_back):
    """Two-segment limb. Angles from straight down; positive swings toward +x (forward)."""
    ox, oy = origin
    j = (ox + l0 * math.sin(a), oy + l0 * math.cos(a))
    a2 = a - bend if knee_back else a + bend
    e = (j[0] + l1 * math.sin(a2), j[1] + l1 * math.cos(a2))
    return j, e


def draw_leg(f, hip, a, b, back):
    pc, bc = ("pnd", "btd") if back else ("pn", "bt")
    knee, foot = limb(hip, a, b, 5, 5, knee_back=True)
    f.line(hip, knee, 3, pc)
    mid = (knee[0] + (foot[0] - knee[0]) * 0.45, knee[1] + (foot[1] - knee[1]) * 0.45)
    f.line(knee, mid, 3, pc)
    f.line(mid, foot, 3, bc)
    fx, fy = int(round(foot[0])), int(round(foot[1]))
    for dx in range(-1, 3):
        f.set(fx + dx, fy, bc)
        f.set(fx + dx, fy + 1, "btd")


def draw_arm(f, shoulder, a, c, back):
    sleeve, skin = ("shd", "skd") if back else ("sh", "sk")
    elbow, hand = limb(shoulder, a, c, 4, 4, knee_back=False)
    if not back:
        f.line(shoulder, elbow, 5, "o")
        f.line(elbow, hand, 4, "o")
    f.line(shoulder, elbow, 3, sleeve)
    f.line(elbow, hand, 2, skin)
    f.stamp(hand[0], hand[1], 2, skin)


def foot_drop(hip, a, b):
    return limb(hip, a, b, 5, 5, knee_back=True)[1][1] - hip[1]


def draw_hero(pose):
    f = Frame()
    hx = pose.get("hx", 15)
    legs = pose["legs"]   # [(a, b) back, (a, b) front]
    arms = pose["arms"]   # [(a, c) back, (a, c) front]
    if "hy" in pose:
        hy = pose["hy"]
    else:
        hy = GROUND_Y - max(foot_drop((0, 0), a, b) for a, b in legs)
    hy = round(hy)
    lean = pose.get("lean", 0)
    sx, sy = hx + lean, hy - 8           # shoulder line centre / torso top
    cx, ty = sx + 1, sy - 9 + pose.get("head_dy", 0)

    # scarf tail (behind everything)
    ph, droop, amp = pose.get("scarf", (0.0, 0.8, 0.5))
    pts = []
    for i in range(7):
        pts.append((sx - 4 - i * (1.0 - abs(droop) * 0.5),
                    sy + 1 + i * droop + math.sin(ph + i * 0.9) * amp * (i / 6)))
    for i in range(len(pts) - 1):
        f.line(pts[i], pts[i + 1], 2, "scd" if i % 3 == 2 else "sc")

    draw_arm(f, (sx - 1, sy + 2), *arms[0], back=True)
    draw_leg(f, (hx - 1, hy), *legs[0], back=True)

    # torso
    for y in range(sy, hy + 1):
        t = (y - sy) / max(1, hy - sy)
        mx = round(sx + (hx - sx) * t)
        for x in range(mx - 3, mx + 4):
            c = "sh"
            if x == mx - 3:
                c = "shd"
            elif x == mx + 2 and y < hy - 2:
                c = "shl"
            if y == hy - 1:
                c = "blt" if x == mx + 1 else "btd"
            f.set(x, y, c)

    draw_leg(f, (hx + 1, hy), *legs[1], back=False)

    # head
    for y in range(ty, ty + 9):
        for x in range(cx - 4, cx + 4):
            corner = (y in (ty, ty + 8)) and x in (cx - 4, cx + 3)
            if not corner:
                f.set(x, y, "skd" if y == ty + 8 else "sk")
    f.set(cx - 1, ty + 4, "skd")  # ear
    f.set(cx - 1, ty + 5, "skd")
    # hair
    for x in range(cx - 4, cx + 4):
        f.set(x, ty - 1, "hr" if x in (cx - 4, cx + 3) else "hrl")
        f.set(x, ty, "hr")
        f.set(x, ty + 1, "hr")
    f.set(cx - 5, ty + 1, "hrd")
    for y in range(ty + 2, ty + 7):
        for x in range(cx - 5, cx - 1):
            if not (y == ty + 6 and x == cx - 2):
                f.set(x, y, "hrd" if x == cx - 5 else "hr")
    f.set(cx + 1, ty + 2, "hr")   # fringe
    f.set(cx + 3, ty + 2, "hr")
    f.set(cx - 1, ty - 2, "hr")   # cowlick
    f.set(cx, ty - 2, "hr")
    f.set(cx + 1, ty - 3, "hr")
    # face
    if pose.get("blink"):
        f.set(cx + 1, ty + 5, "ey")
        f.set(cx + 2, ty + 5, "ey")
    else:
        f.set(cx + 2, ty + 4, "ey")
        f.set(cx + 2, ty + 5, "ey")
    f.set(cx + 3, ty + 6, "blu")
    if pose.get("shout"):
        f.set(cx + 2, ty + 7, "o")

    # scarf wrap at neck
    for x in range(sx - 3, sx + 4):
        f.set(x, sy, "sc")
        f.set(x, sy + 1, "scd" if x == sx - 3 else "sc")

    draw_arm(f, (sx, sy + 2), *arms[1], back=False)

    f.outline()
    return f


# ---------------------------------------------------------------- animations
def idle():
    frames = []
    for i in range(4):
        k = [0.0, 0.18, 0.32, 0.18][i]
        frames.append(dict(
            legs=[(-0.08 + k / 2, k), (0.1 + k / 2, k)],
            arms=[(-0.05 - k * 0.2, 0.25 + k * 0.4), (0.1 - k * 0.2, 0.3 + k * 0.4)],
            scarf=(i * math.pi / 2, 0.85, 0.4),
        ))
    return frames


def cycle(n, A, B, arm_a, arm_c, lean, scarf, lift=0.0):
    frames = []
    for i in range(n):
        p = 2 * math.pi * i / n
        def leg(q):
            return (A * math.sin(q), B * max(0.0, math.cos(q)) + 0.15)
        pose = dict(
            legs=[leg(p + math.pi), leg(p)],
            arms=[(arm_a * math.sin(p), arm_c), (-arm_a * math.sin(p), arm_c)],
            lean=lean,
            scarf=(p * 2, *scarf),
        )
        if lift:
            ground = GROUND_Y - max(foot_drop((0, 0), a, b) for a, b in pose["legs"])
            pose["hy"] = ground - lift * abs(math.cos(p))
        frames.append(pose)
    return frames


def jump():
    base = GROUND_Y - 10
    return [
        dict(legs=[(0.45, 1.1), (0.6, 1.2)], arms=[(-0.7, 0.3), (-0.5, 0.4)],
             lean=1, scarf=(0, 0.6, 0.3)),
        dict(hy=base, legs=[(-0.35, 0.3), (0.15, 0.6)], arms=[(2.7, 0.2), (1.9, 0.4)],
             scarf=(1, 0.9, 0.6), head_dy=0),
        dict(hy=base, legs=[(0.4, 1.5), (0.9, 1.8)], arms=[(1.2, 1.0), (1.6, 0.9)],
             scarf=(2, 0.2, 1.0)),
        dict(hy=base, legs=[(-0.25, 0.25), (0.3, 0.35)], arms=[(2.5, -0.3), (2.0, 0.2)],
             scarf=(3, -0.6, 0.6)),
    ]


def attack():
    stance = [(-0.4, 0.2), (0.4, 0.35)]
    return [
        dict(legs=stance, arms=[(0.6, 0.8), (-0.9, 2.0)], lean=-1, scarf=(0, 0.7, 0.4)),
        dict(legs=stance, arms=[(-0.5, 1.3), (1.57, 0.0)], lean=2, scarf=(1, 0.2, 0.8),
             shout=True),
        dict(legs=stance, arms=[(-0.5, 1.3), (1.5, 0.25)], lean=2, scarf=(2, 0.3, 0.8),
             shout=True),
        dict(legs=stance, arms=[(-0.2, 0.9), (0.4, 1.5)], lean=1, scarf=(3, 0.6, 0.5)),
    ]


ANIMS = [
    ("idle", idle(), 6),
    ("walk", cycle(8, 0.55, 0.9, 0.5, 0.35, 0, (0.5, 0.5)), 10),
    ("run", cycle(8, 0.95, 1.7, 0.9, 1.5, 2, (0.15, 0.9), lift=1.0), 14),
    ("jump", jump(), 8),
    ("attack", attack(), 12),
]


# ---------------------------------------------------------------- png output
def write_png(path, w, h, rgba_rows):
    raw = b"".join(b"\x00" + bytes(v for p in row for v in p) for row in rgba_rows)

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    with open(path, "wb") as fp:
        fp.write(b"\x89PNG\r\n\x1a\n")
        fp.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)))
        fp.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        fp.write(chunk(b"IEND", b""))


def main():
    root = os.path.join(os.path.dirname(__file__), "..", "assets", "sprites")
    os.makedirs(root, exist_ok=True)
    cols = max(len(fr) for _, fr, _ in ANIMS)
    W, H = cols * FW, len(ANIMS) * FH
    sheet = [[(0, 0, 0, 0)] * W for _ in range(H)]
    meta = {"frame_w": FW, "frame_h": FH, "animations": {}}
    for row, (name, poses, fps) in enumerate(ANIMS):
        meta["animations"][name] = {"row": row, "frames": len(poses), "fps": fps}
        for col, pose in enumerate(poses):
            f = draw_hero(pose)
            for y in range(FH):
                for x in range(FW):
                    c = f.px[y][x]
                    if c is not None:
                        sheet[row * FH + y][col * FW + x] = PAL[c]
    write_png(os.path.join(root, "hero.png"), W, H, sheet)
    with open(os.path.join(root, "hero.json"), "w") as fp:
        json.dump(meta, fp, indent=2)

    # 4x preview on a checker background (for eyeballing, not for the game)
    S = 4
    prev = []
    for y in range(H * S):
        row = []
        for x in range(W * S):
            p = sheet[y // S][x // S]
            if p[3] == 0:
                p = (70, 78, 92, 255) if ((x // 16 + y // 16) % 2) else (84, 92, 108, 255)
            row.append(p)
        prev.append(row)
    write_png(os.path.join(root, "hero_preview.png"), W * S, H * S, prev)
    print(f"wrote {W}x{H} sheet to {os.path.abspath(root)}")


if __name__ == "__main__":
    main()
