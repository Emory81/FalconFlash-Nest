"""Visual editor for Flashy Golf holes (golf/*.txt).

Run:   python tools/golf_editor.py              (opens golf/level1.txt)
       python tools/golf_editor.py golf/level2.txt

Needs Pillow (pip install pillow). It reads and writes the same text maps that
tools/build_golf.py builds; see golf/README.md for what each block does. It
works like tools/level_editor.py (the Flashy Birds editor).
"""

import sys
import tempfile
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, simpledialog, ttk

from PIL import Image, ImageDraw, ImageTk

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_golf as golf  # noqa: E402
import level_editor as birds  # noqa: E402  (its tiles and their joining)

TILE = 16
MIN_ROWS, MAX_ROWS = golf.MIN_ROWS, golf.MAX_ROWS
NEW_HEIGHT = 24  # taller than a screen: room to build up
ART = golf.ROOT / "include" / "art" / "super-flashy-birds"
GOLF_ART = golf.ROOT / "include" / "art" / "Flashy Golf"
ICON = Path(__file__).resolve().with_name("golf_editor.ico")  # the golf egg
ZOOMS = (0.5, 0.75, 1, 1.25, 1.5, 2, 2.5, 3, 3.5, 4, 5, 6)  # offered
ZOOM_MIN, ZOOM_MAX, ZOOM_STEP = 0.25, 8.0, 0.25  # any number typed in between
UNDO_LIMIT = 200
NEW_WIDTH = 60
SKY = (140, 200, 255, 255)
ARROW_ART = {"R": "R", "L": "L", "U": "U", "V": "D"}  # the birds art names
# The portal colors; the game uses the same ones (GOLF_PORTAL_RGB).
PORTAL_RGB = [(60, 160, 255), (255, 150, 40), (70, 210, 90), (230, 70, 200),
              (250, 230, 60), (60, 220, 220), (240, 70, 70), (150, 100, 240),
              (240, 240, 240)]

PALETTE = [
    ("Terrain", [("X", "Grass"), ("H", "Dirt (background)"), ("Y", "Sand (yellow grass)"),
                 ("D", "Dark grass (no lift)"), ("I", "Ice (very slippery)"),
                 ("=", "Wood"), ("B", "Brick (breaks)"), ("C", "Cloud"),
                 ("W", "White background"), ("~", "Water (kills)"), ("w", "Waterfall (drags down)"),
                 (".", "Eraser (air)")]),
    ("Ramps", [("/", "45 degrees, rising"), ("\\", "45 degrees, falling"),
               ("a", "Gentle rising, low half"),
               ("b", "Gentle rising, high half"),
               ("c", "Gentle falling, high half"),
               ("d", "Gentle falling, low half"),
               ("j", "Steep rising, lower"), ("k", "Steep rising, upper"),
               ("m", "Steep falling, lower"), ("n", "Steep falling, upper")]),
    ("Direction blocks", [("R", "Right (stops moving left)"),
                          ("L", "Left (stops moving right)"),
                          ("U", "Up (stand on it)"),
                          ("V", "Down (stops rising)")]),
    ("Course", [("S", "Golf egg start"), ("F", "Hole"),
                ("Q", "Secret hole (black flag)"),
                ("E", "Golden egg (collectible)")]),
    ("Portals: two of a number are linked",
     [(d, f"Portal {d}") for d in golf.PORTALS]),
    ("Enemies", [("G", "Gorilla (hops)"), ("g", "Red gorilla (patrols)"),
                 ("f", "Frog (jumps)")]),
]
NAMES = {ch: name for _, items in PALETTE for ch, name in items}
NAMES["F"] = "Hole (two tiles)"
NAMES["Q"] = "Secret hole (two tiles)"


def load(name, folder=ART):
    return Image.open(folder / name).convert("RGBA")


# --------------------------------------------------------------------- files

def read_level(text):
    """(gold, silver, secret, grid) from a map file; lenient, so a half-made
    hole opens."""
    lines = [line.rstrip() for line in text.splitlines()]
    gold, silver, secret = 8, 12, 0
    if lines and lines[0].split()[:1] == ["par"]:
        words = lines[0].split()
        try:
            gold, silver = int(words[1]), int(words[2])
            if len(words) > 4 and words[3] == "secret":
                secret = int(words[4])
        except (ValueError, IndexError):
            pass
        lines = lines[1:]
    lines = [line for line in lines if not line.startswith("#")][:MAX_ROWS]
    width = max([golf.MIN_COLUMNS] + [len(line) for line in lines])
    lines = [""] * (MIN_ROWS - len(lines)) + lines  # the last row is the bottom
    grid = [list(line.replace(" ", ".").ljust(width, ".")) for line in lines]
    return gold, silver, secret, grid


def write_level(gold, silver, secret, grid):
    head = f"par {gold} {silver}" + (f" secret {secret}" if secret else "")
    return head + "\n" + "\n".join("".join(row) for row in grid) + "\n"


def check_level(text):
    """(error or None, warnings) as the build sees the map."""
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "level.txt"
        path.write_text(text, encoding="utf-8")
        try:
            _, _, secret, _, rows = golf.read(path)
        except (OSError, ValueError) as err:
            return str(err), []
    found = golf.warnings(rows)
    if secret > len(golf.level_files()):
        found.append(f"the secret exit leads to level {secret}, which does "
                     "not exist (yet)")
    return None, found


# ------------------------------------------------------------------ drawing

class Art(birds.Art):
    """The Flashy Birds art and tile shading, plus what golf has."""

    FLAG = 44  # the flag pole stands this far above the cup

    def __init__(self):
        super().__init__()
        self.box = load("Box.png")
        # dark green grass: the grass, darker (the game scales it by 7/16)
        self.tiles["dark"] = birds.shaded(self.tiles["grass"],
                                          lambda x, y: 7 / 16)
        self.tiles["ice"] = load("IceTile.png")
        self.golf_sprites = {
            "S": load("GolfEggUp.png", GOLF_ART), "G": load("Gorilla.png"),
            "g": load("RedGorilla.png"), "f": load("GlowFrog.png"),
            "E": load("GoldenEgg.png")}
        self._joined = {}

    def joined(self, key, joins):
        if (key, joins) not in self._joined:
            self._joined[key, joins] = birds.joined(self.tiles[key], joins)
        return self._joined[key, joins]


    def water(self, surface):
        """Water; the top tile of a pool has a light edge, as in the game."""
        image = Image.new("RGBA", (TILE, TILE), (40, 110, 220, 255))
        if surface:
            draw = ImageDraw.Draw(image)
            draw.rectangle((0, 0, TILE - 1, 1), fill=(150, 210, 255, 255))
            for px in range(0, TILE, 8):
                draw.rectangle((px, 2, px + 1, 2), fill=(150, 210, 255, 255))
        return image

    def waterfall(self, top):
        """A waterfall: pale streaks falling, foam on its top tile."""
        image = Image.new("RGBA", (TILE, TILE), (70, 150, 235, 255))
        draw = ImageDraw.Draw(image)
        for px, off in ((1, 2), (5, 9), (9, 5), (13, 12)):
            draw.rectangle((px, off, px, min(off + 5, TILE - 1)), fill=(190, 230, 255, 255))
        if top:
            draw.rectangle((0, 0, TILE - 1, 1), fill=(235, 245, 255, 255))
        return image

    def hole(self, secret):
        """The cup and its flag over two tiles, as the game draws it. The
        cup's top is FLAG pixels down the picture."""
        image = Image.new("RGBA", (36, self.FLAG + TILE), (0, 0, 0, 0))
        draw = ImageDraw.Draw(image)
        draw.rectangle((4, self.FLAG, 27, self.FLAG + 13), fill=(0, 0, 0, 255))
        draw.rectangle((15, 0, 16, self.FLAG + 13), fill=(255, 255, 255, 255))
        draw.polygon([(17, 0), (17, 16), (35, 8)],
                     fill=(0, 0, 0, 255) if secret else (230, 30, 30, 255))
        return image

    def portal(self, digit, ax=0, ay=0, w=TILE, h=TILE):
        """An oval ring in its own color as big as its w x h pixels (a group
        of touching tiles), upright when taller than wide or when the open air
        is beside it and lying down when wider or when the air is above or
        below, its dark opening shifted toward the air, and a speck in it.
        Follows drawGolfPortal()."""
        image = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        draw = ImageDraw.Draw(image)
        color = PORTAL_RGB[int(digit) - 1] + (255,)
        lying = w > h if w != h else abs(ay) > abs(ax)
        rx = w // 2 if lying else w // 2 - 2
        ry = h // 2 - 2 if lying else h // 2
        cx, cy = w // 2, h // 2
        draw.ellipse((cx - rx, cy - ry, cx + rx - 1, cy + ry - 1), fill=color)
        ox, oy = ax * 2, ay * 2
        draw.ellipse((cx + ox - rx + 3, cy + oy - ry + 3,
                      cx + ox + rx - 4, cy + oy + ry - 4),
                     fill=(0, 0, 0, 255))
        sx = cx + ox + int((rx - 3) * 0.6)
        sy = cy + oy - int((ry - 3) * 0.3)
        draw.rectangle((sx - 1, sy - 1, sx, sy), fill=(255, 255, 255, 255))
        return image

    def ramp(self, ch, joins="", over="", under=""):
        """A ramp tile: grass below its slope, with a black edge along it, as
        drawGolfTile() paints it. joins are the sides joined to grass blocks;
        over and under are the tiles above and below, so that stacked pieces
        carry on into each other without a lip or bottom edge between them."""
        y0, m, mirror = golf.RAMPS[ch]

        def filled(t, px, py):
            if t not in golf.RAMPS:
                return False
            y, k, flip = golf.RAMPS[t]
            return py + 0.5 - (y - k * ((TILE - 1 - px if flip else px)
                                        + 0.5)) >= 0

        grass = (birds.joined(self.tiles["grass"], joins) if joins
                 else self.tiles["grass"]).load()
        image = Image.new("RGBA", (TILE, TILE), (0, 0, 0, 0))
        out = image.load()
        base, stripe = grass[2, 7], grass[8, 7]
        for py in range(TILE):
            for px in range(TILE):
                across = (TILE - 1 - px if mirror else px) + 0.5
                depth = py + 0.5 - (y0 - m * across)
                if depth < 0:
                    continue
                above = filled(ch, px, py - 1) if py else filled(over, px, 15)
                below = (filled(ch, px, py + 1) if py < TILE - 1
                         else under == "X" or filled(under, px, 0))
                if depth < max(1, m):
                    out[px, py] = (0, 0, 0, 255)
                elif (above and py <= 4) or (below and py >= 11):
                    out[px, py] = stripe if (px + py + 3) % 16 < 5 else base
                else:
                    out[px, py] = grass[px, py]
        return image


def paste_clipped(image, sprite, x, y):
    """Paste a sprite whose top left is at (x, y), keeping what is in view."""
    left, top = max(0, -x), max(0, -y)
    right = min(sprite.width, image.width - x)
    bottom = min(sprite.height, image.height - y)
    if right > left and bottom > top:
        image.alpha_composite(sprite.crop((left, top, right, bottom)),
                              (x + left, y + top))


def ramp_edges(ch):
    """The sides of a ramp tile that its fill reaches along their whole length,
    from "l", "r" and "d" (its top never is): grass beside it there joins up
    with it. Follows golfRampEdges() in the game."""
    y0, m, mirror = golf.RAMPS.get(ch, (None, 0, False))
    if y0 is None:
        return ""
    at_left = y0 - 16 * m if mirror else y0
    at_right = y0 if mirror else y0 - 16 * m
    return (("l" if at_left <= 0 else "") + ("r" if at_right <= 0 else "")
            + ("d" if max(at_left, at_right) <= 16 else ""))


def portal_groups(grid, at):
    """[(digit, {(x, y), ...})]: touching tiles of one digit are one portal."""
    found = []
    left = {(x, y) for y, row in enumerate(grid)
            for x, ch in enumerate(row) if ch in golf.PORTALS}
    while left:
        start = left.pop()
        digit = at(*start)
        stack, group = [start], set()
        while stack:
            x, y = stack.pop()
            group.add((x, y))
            for cell in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                if cell in left and at(*cell) == digit:
                    left.discard(cell)
                    stack.append(cell)
        found.append((digit, group))
    return found


def portal_facing(at, x, y):
    """Which way a portal's open air is, as (across, down), each -1, 0 or 1."""
    mine = at(x, y)

    def air(c, r):  # touching tiles of its own digit are part of it
        ch = at(c, r)
        return ch == "." or ch in "SGgfE" or (ch in golf.PORTALS and ch != mine)
    if not any(air(x + dx, y + dy) for dx, dy in
               ((-1, 0), (1, 0), (0, -1), (0, 1))):
        def air(c, r):  # boxed in: it points at a background tile instead
            return at(c, r) == "W"
    return (air(x + 1, y) - air(x - 1, y), air(x, y + 1) - air(x, y - 1))


def portal_backing(at, x, y, kinds="WHX=YDCI"):
    """The block a portal sits in front of, or None: the kind (grass, dirt,
    white background, wood or cloud) that more of its four neighbours are than
    open air, or that is on two opposite sides. The first of equals in
    "WHX=YDC" wins. Follows the start of a hole in the game."""
    around = [at(x - 1, y), at(x + 1, y), at(x, y - 1), at(x, y + 1)]
    around = ["H" if c == "h" else c for c in around]  # dirt background too
    mine = at(x, y)
    air = sum(c == "." or c in "SGgfE" or (c in golf.PORTALS and c != mine)
              for c in around)
    best, most = None, 0
    for want in kinds:
        count = around.count(want)
        opposite = ((around[0] == want and around[1] == want)
                    or (around[2] == want and around[3] == want))
        if count > most and (count > air or opposite):
            best, most = want, count
    return best


def ramp_backing(at, x, y):
    """The block behind a ramp, or None: a waterfall on top of it (or of a stack
    of ramps) runs on behind it, else as for the start or a gorilla."""
    up = y - 1
    while at(x, up) in golf.RAMPS:
        up -= 1
    return "w" if at(x, up) == "w" else portal_backing(at, x, y, "WHw")


def make_look(grid):
    """look(x, y): what a cell is to the tiles around it. X grass, Y sand,
    C cloud, H dirt, W white background, B brick, = wood, None for open sky.
    A hole looks like dark grass or sand if it touches some (beside it
    or under it; dark wins), and like grass if not. A portal looks like the block behind it, if it has one; the start, a
    gorilla or a frog only like dirt or white background. Follows golfLook() in the game."""
    width, rows = len(grid[0]), len(grid)

    def at(x, y):
        return grid[y][x] if 0 <= x < width and 0 <= y < rows else "."

    def look(x, y):
        ch = at(x, y)
        if ch in golf.PORTALS:
            return portal_backing(at, x, y)
        if ch in "SGgfE":  # these only sit in front of dirt or white
            return portal_backing(at, x, y, "WHw")
        if ch in "FQ":
            left = x - 1 if at(x - 1, y) == ch else x
            around = (at(left - 1, y), at(left + 2, y), at(left, y + 1),
                      at(left + 1, y + 1))
            return "D" if "D" in around else "Y" if "Y" in around else "X"
        if ch == "h":  # dirt background looks like dirt
            return "H"
        return ch if (ch in "XYDICHWB=~w" or ch in golf.RAMPS
                      or ch in golf.ARROWS) else None

    return at, look


def tile_keys(grid):
    """What the terrain shows in each cell, as {(x, y): key}. Follows
    drawGolfTile() in the game."""
    width, rows = len(grid[0]), len(grid)
    at, look = make_look(grid)

    def sky(x, y):
        return 0 <= x < width and 0 <= y < rows and look(x, y) is None

    def grassy(x, y):
        return look(x, y) in ("X", "Y", "D", "I")

    def runs_vertical(x, y):
        def run(dx, dy):
            n = 0
            while look(x + (n + 1) * dx, y + (n + 1) * dy) == "=":
                n += 1
            return n
        return run(0, 1) + run(0, -1) > run(1, 0) + run(-1, 0)

    keys = {}
    # direction blocks touching grass, or another grassy one, are grassy
    grassy_arrows = set()
    changed = True
    while changed:
        changed = False
        for y in range(rows):
            for x in range(width):
                if (x, y) in grassy_arrows or at(x, y) not in golf.ARROWS:
                    continue
                if any(look(c, r) in ("X", "Y", "D", "I") or (c, r) in grassy_arrows
                       for c, r in ((x - 1, y), (x + 1, y), (x, y - 1),
                                    (x, y + 1))):
                    grassy_arrows.add((x, y))
                    changed = True

    def key_of(kind, x, y):
        if kind in ("X", "Y", "D", "I", "C"):
            edges = ""
            if kind != "C":
                if look(x, y - 1) in ("H", "=", "B") + tuple(golf.ARROWS):
                    edges += "t"
                if not grassy(x, y + 1):
                    edges += "b"
                if not grassy(x - 1, y):
                    edges += "l"
                if not grassy(x + 1, y):
                    edges += "r"
            joins = "".join(side for side, c, r in (
                ("u", x, y - 1), ("d", x, y + 1), ("l", x - 1, y),
                ("r", x + 1, y)) if look(c, r) == kind)
            # grass also joins a ramp that fills the side it touches
            via_ramp = ""
            if kind == "X":
                for side, c, r, face in (("l", x - 1, y, "r"),
                                         ("r", x + 1, y, "l"),
                                         ("u", x, y - 1, "d")):
                    if face in ramp_edges(at(c, r)):
                        via_ramp += side
                edges = "".join(e for e in edges if e not in via_ramp)
            joins += "".join(j for j in via_ramp if j not in joins)
            base = {"X": "grass", "Y": "yellow", "D": "dark",
                    "I": "ice", "C": "cloud"}[kind]
            return ("grass", base, edges, joins)
        elif kind in ("H", "W"):
            # the art counts rows upward, so up is +1
            sides = tuple((dx, -dy) for dy in (-1, 0, 1)
                          for dx in (-1, 0, 1)
                          if (dx or dy) and sky(x + dx, y + dy))
            return ("dirt", "dirt" if kind == "H" else "cloudbg",
                          kind == "H" and grassy(x, y - 1), sides)
        elif kind == "B":
            return ("box",)
        elif kind in golf.RAMPS:
            # where its fill reaches a whole side touching grass, they join
            full = ramp_edges(kind)
            joins = "".join(j for j, c, r in (("l", x - 1, y),
                                              ("r", x + 1, y),
                                              ("d", x, y + 1))
                            if j in full and look(c, r) == "X")
            up, down = at(x, y - 1), look(x, y + 1)
            return ("ramp", kind, joins,
                          up if up in golf.RAMPS else "",
                          down if down == "X" or down in golf.RAMPS else "")
        elif kind in golf.ARROWS:
            return ("tile", ("grassy" if (x, y) in grassy_arrows
                                   else "arrow") + ARROW_ART[kind])
        elif kind == "~":
            return ("water", look(x, y - 1) != "~")
        elif kind == "w":
            above = look(x, y - 1)
            behind = above in golf.RAMPS and ramp_backing(at, x, y - 1) == "w"
            return ("waterfall", above != "w" and not behind)
        else:
            vertical = runs_vertical(x, y)

            def joins(c, r):
                return look(c, r) == "=" and runs_vertical(c, r) == vertical
            light = joins(x - 1, y) if vertical else joins(x, y - 1)
            dark = joins(x + 1, y) if vertical else joins(x, y + 1)
            return ("wood", vertical, light, dark, None, x, y)

    for y in range(rows):
        for x in range(width):
            kind = look(x, y)
            if kind is None:
                continue
            key = key_of(kind, x, y)
            if kind in golf.RAMPS:  # the block behind it, if surrounded by one
                back = ramp_backing(at, x, y)
                key += (key_of(back, x, y) if back else None,)
            keys[x, y] = key
    return keys


class Renderer:
    """Keeps a 1x picture of the terrain, repainting only cells that changed."""

    def __init__(self, art):
        self.art = art
        self.size = None
        self.keys = {}

    def update(self, grid):
        size = (len(grid[0]) * TILE, len(grid) * TILE)
        if size != self.size:
            self.size, self.keys = size, {}
            self.sky = Image.new("RGBA", size, SKY)
            sky = self.art.sky
            for x in range(0, size[0], sky.width):
                self.sky.paste(sky, (x, 0))
            self.base = self.sky.copy()
        keys = tile_keys(grid)
        for pos in set(keys) | set(self.keys):
            if keys.get(pos) != self.keys.get(pos):
                self._paint(pos, keys.get(pos))
        self.keys = keys

    def _paint(self, pos, key):
        x, y = pos[0] * TILE, pos[1] * TILE
        self.base.paste(self.sky.crop((x, y, x + TILE, y + TILE)), (x, y))
        if key is None:
            return
        self._draw(x, y, key)

    def _draw(self, x, y, key):
        art = self.art
        if key[0] == "dirt":
            self.base.alpha_composite(art.dirt(*key[1:]), (x, y))
        elif key[0] == "wood":
            self.base.alpha_composite(art.wood_tile(*key[1:]), (x, y))
        elif key[0] == "box":
            self.base.alpha_composite(art.box, (x, y))
        elif key[0] == "tile":
            self.base.alpha_composite(art.tiles[key[1]], (x, y))
        elif key[0] == "ramp":
            if key[-1] is not None:
                self._draw(x, y, key[-1])
            self.base.alpha_composite(art.ramp(*key[1:-1]), (x, y))
        elif key[0] == "water":
            self.base.alpha_composite(art.water(key[1]), (x, y))
        elif key[0] == "waterfall":
            self.base.alpha_composite(art.waterfall(key[1]), (x, y))
        else:
            tile = art.joined(key[1], key[3]) if key[3] else art.tiles[key[1]]
            self.base.alpha_composite(tile, (x, y))
            draw = ImageDraw.Draw(self.base)
            end = TILE - 1
            lines = {"t": (x, y, x + end, y),
                     "b": (x, y + end, x + end, y + end),
                     "l": (x, y, x, y + end),
                     "r": (x + end, y, x + end, y + end)}
            for edge in key[2]:
                draw.line(lines[edge], fill=(0, 0, 0, 255))

    def view(self, grid, left, top, right, bottom):
        """The map between these 1x pixel coordinates, with everything on it."""
        self.update(grid)
        image = self.base.crop((left, top, right, bottom))
        art = self.art
        at = make_look(grid)[0]
        first = max(0, left // TILE - 3)
        last = min(len(grid[0]), right // TILE + 3)
        for y, row in enumerate(grid):
            for x in range(first, last):
                ch = row[x]
                px, floor = x * TILE - left, (y + 1) * TILE - top
                if ch in art.golf_sprites:  # stands on the bottom of its cell
                    sprite = art.golf_sprites[ch]
                    paste_clipped(image, sprite,
                                  px + (TILE - sprite.width) // 2,
                                  floor - sprite.height)
                elif ch in "FQ" and (x == 0 or row[x - 1] != ch):
                    paste_clipped(image, art.hole(ch == "Q"), px,
                                  floor - TILE - art.FLAG)
        for digit, cells in portal_groups(grid, at):  # touching tiles: one
            xs = [c for c, _ in cells]
            ys = [r for _, r in cells]
            sums = [portal_facing(at, c, r) for c, r in cells]
            ax = sum(s[0] for s in sums)
            ay = sum(s[1] for s in sums)
            w = (max(xs) - min(xs) + 1) * TILE
            h = (max(ys) - min(ys) + 1) * TILE
            paste_clipped(image, art.portal(
                digit, (ax > 0) - (ax < 0), (ay > 0) - (ay < 0), w, h),
                min(xs) * TILE - left, min(ys) * TILE - top)
        return image


# ------------------------------------------------------------------- editor

class Editor:
    def __init__(self, root, path=None):
        self.root = root
        self.art = Art()
        self.renderer = Renderer(self.art)
        self.brush = tk.StringVar(value="X")
        self.before_eraser = "X"
        self.brush.trace_add("write", self.brush_changed)
        self.zoom_text = tk.StringVar(value="2")
        self.zoom = 2.0          # screen pixels per art pixel
        self.show_grid = tk.BooleanVar(value=True)
        self.gold = tk.StringVar(value="8")
        self.silver = tk.StringVar(value="12")
        self.secret = tk.StringVar(value="0")
        self.status = tk.StringVar()
        self.icons = {}
        self.stroke = None       # (what, start cell, last cell, rect)
        self.selection = set()   # cells picked with the right button
        self.pending = False
        self.photo = None
        self._build_ui()
        self._bind_keys()
        self.describe(None)
        if path and Path(path).exists():
            self.open_file(Path(path))
        else:
            self.new_level(Path(path) if path else None)

    # ---- layout

    def _build_ui(self):
        root = self.root
        root.geometry("1180x700")
        root.minsize(900, 560)
        top = ttk.Frame(root, padding=4)
        top.pack(side="top", fill="x")
        for text, command in (("New", self.new_level), ("Open", self.ask_open),
                              ("Save", self.save), ("Save as", self.save_as),
                              ("Undo", self.undo), ("Redo", self.redo),
                              ("Check", self.check)):
            ttk.Button(top, text=text, command=command, width=8).pack(side="left")
        ttk.Label(top, text="  Par: gold").pack(side="left")
        for variable in (self.gold, self.silver):
            box = ttk.Spinbox(top, from_=1, to=999, width=4,
                              textvariable=variable, command=self.refresh)
            box.pack(side="left")
            box.bind("<KeyRelease>", lambda e: self.refresh())
            if variable is self.gold:
                ttk.Label(top, text="silver").pack(side="left", padx=(4, 0))
        ttk.Label(top, text="  Secret exit to level").pack(side="left")
        box = ttk.Spinbox(top, from_=0, to=99, width=3, textvariable=self.secret,
                          command=self.refresh)
        box.pack(side="left")
        box.bind("<KeyRelease>", lambda e: self.refresh())
        ttk.Label(top, text="(0: skip one)").pack(side="left", padx=(2, 0))
        ttk.Button(top, text="Resize", command=self.ask_resize).pack(
            side="left", padx=(8, 0))
        ttk.Label(top, text="  Zoom:").pack(side="left")
        zoom = ttk.Combobox(top, width=5, values=ZOOMS,
                            textvariable=self.zoom_text)
        zoom.pack(side="left")
        self.zoom_box = zoom
        zoom.bind("<<ComboboxSelected>>", lambda ev: self.typed_zoom())
        zoom.bind("<Return>", lambda ev: self.typed_zoom())
        zoom.bind("<FocusOut>", lambda ev: self.typed_zoom(focus=False))
        ttk.Checkbutton(top, text="Grid", variable=self.show_grid,
                        command=self.refresh).pack(side="left", padx=8)

        ttk.Label(self.root, textvariable=self.status, padding=4,
                  relief="sunken").pack(side="bottom", fill="x")

        side = ttk.Frame(root, padding=4)
        side.pack(side="left", fill="y")
        for title, items in PALETTE:
            ttk.Label(side, text=title).pack(anchor="w", pady=(6, 0))
            group = ttk.Frame(side)
            group.pack(fill="x")
            for i, (ch, name) in enumerate(items):
                tk.Radiobutton(
                    group, text=name.replace(" (", "\n("), image=self.icon(ch),
                    compound="top", variable=self.brush, value=ch,
                    indicatoron=False, width=84, height=58, wraplength=82,
                    selectcolor="#9ecbff").grid(row=i // 4, column=i % 4,
                                                sticky="nsew")

        middle = ttk.Frame(root)
        middle.pack(side="left", fill="both", expand=True)
        middle.rowconfigure(0, weight=1)
        middle.columnconfigure(0, weight=1)
        self.canvas = tk.Canvas(middle, bg="#333333", highlightthickness=0,
                                xscrollincrement=1, yscrollincrement=1,
                                cursor="crosshair")
        self.canvas.grid(row=0, column=0, sticky="nsew")
        xbar = ttk.Scrollbar(middle, orient="horizontal", command=self.scroll_x)
        ybar = ttk.Scrollbar(middle, orient="vertical", command=self.scroll_y)
        xbar.grid(row=1, column=0, sticky="ew")
        ybar.grid(row=0, column=1, sticky="ns")
        self.canvas.configure(xscrollcommand=xbar.set, yscrollcommand=ybar.set)

    def icon(self, ch):
        image = Image.new("RGBA", (TILE, TILE), (0, 0, 0, 0))
        art = self.art
        keys = {"X": "grass", "H": "dirt", "h": "dirt", "Y": "yellow", "D": "dark", "I": "ice", "C": "cloud",
                "W": "cloudbg"}
        if ch in keys:
            image = art.tiles[keys[ch]]
        elif ch == "B":
            image = art.box
        elif ch == "=":
            image = art.wood_tile(False, False, False, None)
        elif ch == "~":
            image = art.water(True)
        elif ch == "w":
            image = art.waterfall(True)
        elif ch in golf.RAMPS:
            image = art.ramp(ch)
        elif ch in golf.ARROWS:
            image = art.tiles["arrow" + ARROW_ART[ch]]
        elif ch in "FQ":
            cell = art.tiles["grass"].copy()
            ImageDraw.Draw(cell).rectangle((4, 0, 15, 8), fill=(0, 0, 0, 255))
            flag = (0, 0, 0, 255) if ch == "Q" else (230, 30, 30, 255)
            ImageDraw.Draw(cell).rectangle((10, 0, 14, 3), fill=flag)
            image = cell
        elif ch in golf.PORTALS:
            image = art.portal(ch)
        elif ch in art.golf_sprites:
            sprite = art.golf_sprites[ch]
            side = max(TILE, sprite.width, sprite.height)
            image = Image.new("RGBA", (side, side), (0, 0, 0, 0))
            image.alpha_composite(sprite, ((side - sprite.width) // 2,
                                           (side - sprite.height) // 2))
        self.icons[ch] = ImageTk.PhotoImage(image.resize((28, 28), Image.NEAREST))
        return self.icons[ch]

    def _bind_keys(self):
        c = self.canvas
        for button in (1, 3):
            c.bind(f"<ButtonPress-{button}>", lambda e, b=button: self.press(e, b))
            c.bind(f"<B{button}-Motion>", self.drag)
            c.bind(f"<ButtonRelease-{button}>", self.release)
        c.bind("<ButtonPress-2>", self.pick)
        c.bind("<Motion>", self.hover)
        c.bind("<Configure>", lambda e: self.refresh())
        c.bind("<MouseWheel>", lambda e: self.scroll_y("scroll", -e.delta // 2, "units"))
        c.bind("<Shift-MouseWheel>", lambda e: self.scroll_x("scroll", -e.delta // 2, "units"))
        c.bind("<Control-MouseWheel>", self.wheel_zoom)
        for key, command in (("n", self.new_level), ("o", self.ask_open),
                             ("s", self.save), ("z", self.undo), ("y", self.redo)):
            self.root.bind(f"<Control-{key}>", lambda e, f=command: f())

        def shortcut(key, action):
            self.root.bind(f"<KeyPress-{key}>",
                           lambda ev: None if isinstance(
                               ev.widget, (ttk.Entry, ttk.Spinbox,
                                           ttk.Combobox)) else action())

        # keys pick a block; pressing again swaps between two, as 1 does for
        # grass and sand
        for key, choices in (("1", ("X", "Y")), ("2", ("H",)), ("3", ("=",)),
                             ("4", ("B",)), ("5", ("C",)), ("6", ("W",)),
                             ("7", ("~", "w")), ("r", ("/", "\\")), ("d", ("D",)), ("i", ("I",)),
                             ("s", ("S",)), ("h", ("F", "Q")),
                             ("g", ("G", "g")), ("f", ("f",)), ("o", ("E",))):
            shortcut(key, lambda c=choices: self.choose(*c))
        # arrow keys pick the direction block pointing that way
        for key, ch in (("Right", "R"), ("Left", "L"), ("Up", "U"),
                        ("Down", "V")):
            shortcut(key, lambda c=ch: self.choose(c))
        for key in ("Delete", "BackSpace"):
            shortcut(key, self.delete_selection)
        shortcut("Escape", self.deselect)
        for key in ("e", "E"):
            shortcut(key, self.toggle_eraser)
        self.root.protocol("WM_DELETE_WINDOW", self.quit)

    # ---- brush

    def choose(self, first, second=None):
        again = second and self.brush.get() == first
        self.brush.set(second if again else first)

    def toggle_eraser(self):
        if self.brush.get() == ".":
            self.brush.set(self.before_eraser)
        else:
            self.brush.set(".")

    def brush_changed(self, *_):
        """Remember what to go back to, however the brush was picked."""
        if self.brush.get() != ".":
            self.before_eraser = self.brush.get()

    # ---- document

    def header(self):
        """(gold, silver, secret) as the boxes at the top say."""
        def number(variable, default, most):
            try:
                return max(0, min(most, int(variable.get())))
            except ValueError:
                return default
        gold = max(1, number(self.gold, 8, 999))
        return (gold, max(gold, number(self.silver, 12, 999)),
                number(self.secret, 0, 99))

    def snapshot(self):
        return (self.header(), tuple("".join(r) for r in self.grid))

    def restore(self, state):
        (gold, silver, secret), rows = state
        self.gold.set(str(gold))
        self.silver.set(str(silver))
        self.secret.set(str(secret))
        self.grid = [list(r) for r in rows]
        self.selection = set()
        self.refresh()

    def remember(self):
        """Call before changing anything."""
        self.undo_stack.append(self.snapshot())
        del self.undo_stack[:-UNDO_LIMIT]
        self.redo_stack.clear()

    def undo(self):
        if self.undo_stack and not self.stroke:
            self.redo_stack.append(self.snapshot())
            self.restore(self.undo_stack.pop())

    def redo(self):
        if self.redo_stack and not self.stroke:
            self.undo_stack.append(self.snapshot())
            self.restore(self.redo_stack.pop())

    @property
    def width(self):
        return len(self.grid[0])

    @property
    def rows(self):
        return len(self.grid)

    @property
    def dirty(self):
        return self.snapshot() != self.saved

    def set_document(self, gold, silver, secret, grid, path, saved):
        self.grid, self.path = grid, path
        self.gold.set(str(gold))
        self.silver.set(str(silver))
        self.secret.set(str(secret))
        self.undo_stack, self.redo_stack = [], []
        self.stroke = None
        self.selection = set()
        self.saved = self.snapshot() if saved else None
        self.refresh()
        self.root.update_idletasks()
        self.look_at(0, max(0, self.rows * TILE * self.zoom
                            - self.canvas.winfo_height()))
        self.refresh()

    def may_discard(self):
        if not hasattr(self, "grid") or not self.dirty:
            return True
        answer = messagebox.askyesnocancel(
            "Unsaved changes", f"Save changes to {self.path.name} first?")
        if answer is None:
            return False
        return self.save() if answer else True

    def new_level(self, path=None):
        if not self.may_discard():
            return
        if path is None:
            number = 1
            while (golf.MAPS / f"level{number}.txt").exists():
                number += 1
            path = golf.MAPS / f"level{number}.txt"
        rows = NEW_HEIGHT
        grid = [["."] * NEW_WIDTH for _ in range(rows)]
        for x in range(NEW_WIDTH):  # flat grass to start from
            grid[rows - 3][x] = "X"
            grid[rows - 2][x] = grid[rows - 1][x] = "H"
        grid[rows - 4][2] = "S"
        grid[rows - 3][NEW_WIDTH - 6] = grid[rows - 3][NEW_WIDTH - 5] = "F"
        self.set_document(8, 12, 0, grid, path, saved=False)

    def ask_open(self):
        if not self.may_discard():
            return
        name = filedialog.askopenfilename(
            initialdir=golf.MAPS, filetypes=[("Hole files", "*.txt")])
        if name:
            self.open_file(Path(name))

    def open_file(self, path):
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError) as err:
            messagebox.showerror("Could not open", str(err))
            if not hasattr(self, "grid"):
                self.new_level()
            return
        gold, silver, secret, grid = read_level(text)
        self.set_document(gold, silver, secret, grid, path.resolve(),
                          saved=True)

    def save(self):
        try:
            text = write_level(*self.header(), self.grid)
            self.path.parent.mkdir(parents=True, exist_ok=True)
            self.path.write_text(text, encoding="utf-8")
        except OSError as err:
            messagebox.showerror("Could not save", str(err))
            return False
        self.saved = self.snapshot()
        self.update_title()
        error, warnings = check_level(text)
        if error:
            messagebox.showwarning(
                "Saved, but the game will not build",
                f"{self.path.name} was saved, but it has a problem:\n\n{error}")
        note = f", {len(warnings)} warning(s): press Check" if warnings else ""
        self.status.set(f"Saved {self.path}{note}")
        return True

    def save_as(self):
        name = filedialog.asksaveasfilename(
            initialdir=self.path.parent, initialfile=self.path.name,
            defaultextension=".txt", filetypes=[("Hole files", "*.txt")])
        if name:
            self.path = Path(name)
            self.save()

    def check(self):
        error, warnings = check_level(write_level(*self.header(), self.grid))
        if error:
            messagebox.showerror("Hole problem", error)
        elif warnings:
            messagebox.showwarning("Hole warnings", "\n\n".join(warnings))
        else:
            messagebox.showinfo("Hole check", "No problems found.")

    def quit(self):
        if self.may_discard():
            self.root.destroy()

    def ask_resize(self):
        width = simpledialog.askinteger(
            "Resize", f"Width in tiles, {golf.MIN_COLUMNS} to "
                      f"{golf.MAX_COLUMNS} (added or removed on the right):",
            initialvalue=self.width, minvalue=golf.MIN_COLUMNS,
            maxvalue=golf.MAX_COLUMNS, parent=self.root)
        if width is None:
            return
        height = simpledialog.askinteger(
            "Resize", f"Height in rows, {MIN_ROWS} to {MAX_ROWS} (added or "
                      f"removed at the top, so the ground stays put):",
            initialvalue=self.rows, minvalue=MIN_ROWS, maxvalue=MAX_ROWS,
            parent=self.root)
        if height is None or (width, height) == (self.width, self.rows):
            return
        if width * height > golf.MAX_CELLS:
            messagebox.showinfo(
                "Resize", f"{width} x {height} is too big for the game: at "
                          f"most {golf.MAX_CELLS} tiles in all.")
            return
        cut = self.grid[:max(0, self.rows - height)]
        kept = self.grid[max(0, self.rows - height):]
        if (any(ch != "." for row in cut for ch in row)
                or any(ch != "." for row in kept for ch in row[width:])) and (
                not messagebox.askyesno(
                    "Resize", "This removes blocks that are outside the new "
                              "size. Continue?")):
            return
        self.remember()
        grid = [(row + ["."] * width)[:width] for row in kept]
        self.grid = [["."] * width for _ in range(height - len(grid))] + grid
        self.selection = set()
        self.refresh()

    # ---- view

    def update_title(self):
        star = "*" if self.dirty else ""
        self.root.title(f"{star}{self.path.name} - Flashy Golf hole editor")

    def refresh(self):
        if not self.pending and hasattr(self, "grid"):
            self.pending = True
            self.root.after_idle(self.refresh_now)

    def current_grid(self):
        """The grid, with a selection being dragged shown where it will land."""
        if self.stroke and self.stroke[0] == "move":
            dx, dy = self.move_offset()
            if dx or dy:
                return self.moved_grid(dx, dy), {(x + dx, y + dy)
                                                 for x, y in self.selection}
        return self.grid, self.selection

    def refresh_now(self):
        self.pending = False
        zoom, canvas = self.zoom, self.canvas
        size = TILE * zoom
        grid, chosen = self.current_grid()
        self.set_region()
        left, top = canvas.canvasx(0), canvas.canvasy(0)
        # the part of the map in sight, in art pixels
        x0, y0 = max(0, int(left // zoom)), max(0, int(top // zoom))
        x1 = min(self.width * TILE, int((left + canvas.winfo_width()) // zoom) + 1)
        y1 = min(self.rows * TILE, int((top + canvas.winfo_height()) // zoom) + 1)
        canvas.delete("all")
        if x1 > x0 and y1 > y0:
            view = self.renderer.view(grid, x0, y0, x1, y1)
            view = view.resize((max(1, round(x1 * zoom) - round(x0 * zoom)),
                                max(1, round(y1 * zoom) - round(y0 * zoom))),
                               Image.NEAREST)
            self.photo = ImageTk.PhotoImage(view)
            canvas.create_image(round(x0 * zoom), round(y0 * zoom),
                                image=self.photo, anchor="nw")
            if self.show_grid.get():
                for col in range(x0 // TILE, x1 // TILE + 1):
                    canvas.create_line(col * size, y0 * zoom, col * size,
                                       y1 * zoom, fill="#4a6a80",
                                       stipple="gray50")
                for row in range(y0 // TILE, y1 // TILE + 1):
                    canvas.create_line(x0 * zoom, row * size, x1 * zoom,
                                       row * size, fill="#4a6a80",
                                       stipple="gray50")
        # the map's edge, as the view can go past it
        canvas.create_rectangle(0, 0, self.width * size, self.rows * size,
                                outline="#888888")
        for x, y in chosen:
            canvas.create_rectangle(x * size, y * size, (x + 1) * size - 1,
                                    (y + 1) * size - 1, outline="#ffe000",
                                    width=2)
        if self.stroke and (self.stroke[0] == "select" or self.stroke[3]):
            (ax, ay), (bx, by) = self.stroke[1], self.stroke[2]
            canvas.create_rectangle(
                min(ax, bx) * size, min(ay, by) * size,
                (max(ax, bx) + 1) * size, (max(ay, by) + 1) * size,
                outline="white", width=2)
        self.update_title()

    def scroll_x(self, *args):
        self.canvas.xview(*args)
        self.refresh()

    def scroll_y(self, *args):
        self.canvas.yview(*args)
        self.refresh()

    def margins(self):
        """How far the view may go past each side of the map: until only a
        strip of it is left in sight."""
        return (max(0, self.canvas.winfo_width() - 64),
                max(0, self.canvas.winfo_height() - 64))

    def set_region(self):
        w = self.width * TILE * self.zoom
        h = self.rows * TILE * self.zoom
        mx, my = self.margins()
        self.canvas.configure(scrollregion=(-mx, -my, w + mx, h + my))

    def look_at(self, left, top):
        """Scroll so that this canvas point is at the top left of the view."""
        self.set_region()
        x0, y0, x1, y1 = (float(v) for v in
                          str(self.canvas.cget("scrollregion")).split())
        self.canvas.xview_moveto((left - x0) / (x1 - x0))
        self.canvas.yview_moveto((top - y0) / (y1 - y0))

    def set_zoom(self, zoom, at=None):
        """Change the zoom, keeping the map point at view position `at` (the
        middle if not given) where it is."""
        zoom = round(min(ZOOM_MAX, max(ZOOM_MIN, zoom)), 2)
        self.zoom_text.set(f"{zoom:g}")
        if zoom == self.zoom:
            return
        ax, ay = at or (self.canvas.winfo_width() / 2,
                        self.canvas.winfo_height() / 2)
        x = self.canvas.canvasx(ax) / self.zoom
        y = self.canvas.canvasy(ay) / self.zoom
        self.zoom = zoom
        self.look_at(x * zoom - ax, y * zoom - ay)
        self.refresh()

    def typed_zoom(self, focus=True):
        try:
            zoom = float(self.zoom_text.get().strip().rstrip("xX"))
        except ValueError:
            zoom = self.zoom
        self.set_zoom(zoom if zoom == zoom else self.zoom)  # not NaN
        if focus:  # so the block keys work again
            self.canvas.focus_set()

    def wheel_zoom(self, event):
        step = ZOOM_STEP if event.delta > 0 else -ZOOM_STEP
        self.set_zoom(self.zoom + step, (event.x, event.y))

    # ---- painting

    def cell_at(self, event, clamp=False):
        size = TILE * self.zoom
        x = int(self.canvas.canvasx(event.x) // size)
        y = int(self.canvas.canvasy(event.y) // size)
        if clamp:
            return min(max(x, 0), self.width - 1), min(max(y, 0), self.rows - 1)
        return (x, y) if 0 <= x < self.width and 0 <= y < self.rows else None

    def clear_hole_at(self, x, y):
        """Take away a hole's other half along with the half being changed."""
        row = self.grid[y]
        ch = row[x]
        if ch not in "FQ":
            return
        row[x] = "."
        for other in (x - 1, x + 1):
            if 0 <= other < self.width and row[other] == ch:
                row[other] = "."
                return

    def put(self, cell, ch):
        x, y = cell
        grid = self.grid
        self.clear_hole_at(x, y)
        if ch == "S":  # there is only one start
            for row in grid:
                row[:] = ["." if c == "S" else c for c in row]
        elif ch in "FQ":  # one hole and one secret hole, each two tiles wide
            for row in grid:  # the old one closes up with grass
                row[:] = ["X" if c == ch else c for c in row]
            x = min(x, self.width - 2)
            self.clear_hole_at(x + 1, y)
            grid[y][x + 1] = ch
        grid[y][x] = ch

    # The left button paints, or drags the selection; the right one selects.

    def press(self, event, button):
        self.canvas.focus_set()
        cell = self.cell_at(event)
        if cell is None or self.stroke:
            return
        if button == 3:
            if not event.state & 0x0004:  # without Ctrl: start over
                self.selection = set()
            self.stroke = ("select", cell, cell, False)
        elif cell in self.selection:
            self.stroke = ("move", cell, cell, False)
        elif self.selection:  # a click elsewhere only deselects
            self.selection = set()
        else:
            self.remember()
            rect = bool(event.state & 0x0001)  # Shift held: fill a rectangle
            self.stroke = ("paint", cell, cell, rect)
            if not rect:
                self.put(cell, self.brush.get())
        self.refresh()

    def drag(self, event):
        if not self.stroke:
            return
        what, start, last, rect = self.stroke
        cell = self.cell_at(event, clamp=True)
        self.describe(cell)
        if cell == last:
            return
        self.stroke = (what, start, cell, rect)
        if what == "paint" and not rect:
            steps = max(abs(cell[0] - last[0]), abs(cell[1] - last[1]))
            for i in range(1, steps + 1):  # no gaps when the mouse moves fast
                self.put((round(last[0] + (cell[0] - last[0]) * i / steps),
                          round(last[1] + (cell[1] - last[1]) * i / steps)),
                         self.brush.get())
        self.refresh()

    def release(self, event):
        if not self.stroke:
            return
        what, start, last, rect = self.stroke
        area = [(x, y)
                for y in range(min(start[1], last[1]), max(start[1], last[1]) + 1)
                for x in range(min(start[0], last[0]), max(start[0], last[0]) + 1)]
        if what == "select":
            self.selection |= {(x, y) for x, y in area
                               if self.grid[y][x] != "."}
        elif what == "move":
            dx, dy = self.move_offset()
            if dx or dy:
                self.remember()
                self.grid = self.moved_grid(dx, dy)
                self.selection = {(x + dx, y + dy) for x, y in self.selection}
        else:
            if rect:
                ch = self.brush.get()
                for cell in area:
                    self.put(cell, ch)
            if self.undo_stack and self.undo_stack[-1] == self.snapshot():
                self.undo_stack.pop()  # nothing changed
        self.stroke = None
        self.refresh()

    # ---- selection

    def move_offset(self):
        """How far the selection has been dragged, kept inside the map."""
        _, start, last, _ = self.stroke
        xs = [x for x, _ in self.selection]
        ys = [y for _, y in self.selection]
        dx = min(max(last[0] - start[0], -min(xs)), self.width - 1 - max(xs))
        dy = min(max(last[1] - start[1], -min(ys)), self.rows - 1 - max(ys))
        return dx, dy

    def moved_grid(self, dx, dy):
        old = self.grid
        grid = [row[:] for row in old]
        for x, y in self.selection:
            grid[y][x] = "."
        for x, y in self.selection:
            grid[y + dy][x + dx] = old[y][x]
        return grid

    def delete_selection(self):
        if not self.selection or self.stroke:
            return
        self.remember()
        for x, y in self.selection:
            self.clear_hole_at(x, y)
            self.grid[y][x] = "."
        self.selection = set()
        self.refresh()

    def deselect(self):
        if not self.stroke:
            self.selection = set()
            self.refresh()

    def pick(self, event):
        cell = self.cell_at(event)
        if cell is not None:
            ch = self.grid[cell[1]][cell[0]]
            if ch in NAMES:
                self.brush.set(ch)

    def hover(self, event):
        self.describe(self.cell_at(event))

    def describe(self, cell):
        help_text = ("Left: place   Right-drag: select (Ctrl adds), then drag "
                     "to move, Del removes   Shift+drag: fill   Middle: pick   "
                     "E: eraser   Wheel: scroll (Shift: sideways, Ctrl: zoom)")
        if cell is None:
            self.status.set(help_text)
            return
        ch = self.grid[cell[1]][cell[0]]
        name = "air" if ch == "." else NAMES.get(ch, f"unknown {ch!r}")
        self.status.set(f"Column {cell[0] + 1}, row {self.rows - cell[1]} "
                        f"from the bottom: {name}      |      {help_text}")


def main():
    root = tk.Tk()
    if ICON.exists():
        root.iconbitmap(default=str(ICON))
    path = sys.argv[1] if len(sys.argv) > 1 else None
    if path is None and (golf.MAPS / "level1.txt").exists():
        path = golf.MAPS / "level1.txt"
    try:
        Editor(root, Path(path).resolve() if path else None)
    except Exception as err:  # a desktop shortcut has no console to show it
        messagebox.showerror("Golf editor could not start", str(err))
        raise
    root.mainloop()


if __name__ == "__main__":
    main()
