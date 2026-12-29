#!/usr/bin/env python3
"""Builds Nest Quest's world into include/games/nest_data.h.

The overworld is a grid of 16 x 11 tile screens and each of the nine roosts
(dungeons) is its own small grid of rooms. The layouts are written out here;
obstacles are scattered from a fixed seed, always leaving the doorways and the
lanes between them clear. Before writing, the whole quest is walked through to
check that it can be finished.

Run after changing anything here:  python tools/build_nest.py
"""

import os
import random
import sys

W, H = 16, 11
OUT = os.path.join(os.path.dirname(__file__), "..", "include", "games",
                   "nest_data.h")

N, E, S, WEST = 0, 1, 2, 3
STEP = {N: (0, -1), E: (1, 0), S: (0, 1), WEST: (-1, 0)}
# The two tiles of each side's doorway.
DOOR = {
    N: [(7, 0), (8, 0)],
    E: [(15, 4), (15, 5)],
    S: [(7, 10), (8, 10)],
    WEST: [(0, 4), (0, 5)],
}

# Foes and pickups, in the order of the enums in nest_quest.cpp.
RAT, FROG, FOX, GORILLA, THROWER, RACCOON = range(1, 7)
BOSS = 10  # BOSS + roost number (1..9)
NOTHING, KEY, FEATHER, COINS, TOOL, EGG, SHOP_FEATHER, SHOP_WORMS = range(8)

SIGNS = [
    "",
    "Elder: The Cosmic Owl took the\neight golden eggs. Start in the\n"
    "Hollow Log, to the southwest.",
    "Sign: Double-tap a direction\nto use the tool you carry.",
    "Frog trader: Fine goods for\ncoins. Walk into one to buy.",
    "Sign: A thrown ball can flip a\nfar switch.",
    "Sign: A magic bean grows a\nbridge over shallow water.",
    "Sign: Cracked stone gives way\nto a diving beak.",
    "Sign: Only a lantern can\nburn back the shadow vines.",
    "Sign: Thorns! Only thick down\ncould get through these.",
    "The sky seal opens for eight\ngolden eggs.",
    "Sign: Ball again while one is\nflying: the watch stops time.",
]

# ---- The overworld ----------------------------------------------------------
OW, OH = 6, 5
START = (2, 2)
# Open ways between neighboring screens: (from, to, gate). The gate stands on
# the first screen's side. None: open. w water, c cracked stone, g switch bars,
# v shadow vines, h thorns, O the eight-egg seal.
WAYS = [
    ((2, 2), (1, 2), None), ((2, 2), (3, 2), None), ((2, 2), (2, 3), None),
    ((1, 2), (1, 3), None), ((2, 3), (1, 3), None), ((2, 3), (3, 3), None),
    ((3, 2), (3, 3), None),
    # Tennis ball: the eastern woods and the Frog Marsh.
    ((3, 2), (4, 2), "g"), ((4, 2), (5, 2), None), ((4, 2), (4, 3), None),
    ((4, 3), (5, 3), None), ((5, 2), (5, 3), None),
    # Magic bean: the southern shore.
    ((2, 3), (2, 4), "w"), ((2, 4), (1, 4), None), ((1, 4), (0, 4), None),
    ((2, 4), (3, 4), None),
    # Dive: the western crags.
    ((1, 2), (0, 2), "c"), ((0, 2), (0, 3), None), ((0, 2), (0, 1), None),
    # Bean again, past the crags: the old orchard.
    ((0, 1), (1, 1), "w"), ((1, 1), (2, 1), None), ((1, 1), (1, 0), None),
    # A switch gate to the lantern woods.
    ((2, 1), (3, 1), "g"), ((3, 1), (4, 1), None), ((4, 1), (5, 1), None),
    # Lantern: the shadow hollow.
    ((3, 4), (4, 4), "v"), ((4, 4), (5, 4), None),
    # Down cloak: the thorn heights.
    ((3, 1), (3, 0), "h"), ((3, 0), (4, 0), None), ((4, 0), (5, 0), None),
    # The eight eggs: the sky road to the Owl's Spire.
    ((3, 0), (2, 0), "O"), ((2, 0), (1, 0), None), ((1, 0), (0, 0), None),
]
ENTRANCES = {(1, 3): 1, (5, 3): 2, (0, 4): 3, (0, 1): 4, (2, 1): 5,
             (5, 1): 6, (5, 4): 7, (5, 0): 8, (0, 0): 9}
OW_SIGNS = {(2, 2): 1, (1, 2): 2, (3, 2): 4, (2, 3): 5, (4, 3): 10,
            (0, 3): 6, (3, 4): 7, (3, 1): 8, (3, 0): 9}
OW_PICKUPS = {(3, 3): SHOP_WORMS, (1, 0): SHOP_FEATHER, (5, 2): FEATHER,
              (0, 3): FEATHER, (1, 4): COINS, (4, 1): FEATHER, (4, 0): COINS,
              (0, 2): COINS, (3, 4): COINS}
SHOP_SIGN = [(3, 3), (1, 0)]

# Biome per screen row: 0 meadow, 1 woods, 2 marsh, 3 crags, 4 sky.
BIOME = [
    [4, 4, 4, 3, 3, 3],
    [3, 0, 0, 1, 1, 1],
    [3, 0, 0, 0, 1, 1],
    [3, 0, 0, 0, 2, 2],
    [2, 2, 2, 2, 1, 1],
]
FOES_BY_DEPTH = [[RAT], [RAT, FROG], [RAT, FROG, FOX], [FROG, FOX, GORILLA],
                 [FOX, GORILLA, THROWER], [GORILLA, THROWER, RACCOON]]

# ---- The roosts -------------------------------------------------------------
# Each: rooms by grid place, and the ways between them (gate on the first
# room's side; L locked door, D shutter held while foes live).
# S entrance, f fight, k key, t tool, c coins, h feather, B boss, . empty
ROOSTS = [
    ("Hollow Log", 5,
     {(1, 3): "S", (1, 2): "f", (0, 2): "k", (2, 2): "f", (2, 1): "t",
      (1, 1): "f", (1, 0): "B", (0, 1): "c"},
     [((1, 3), (1, 2), None), ((1, 2), (0, 2), None), ((1, 2), (2, 2), "L"),
      ((2, 2), (2, 1), "D"), ((2, 1), (1, 1), "g"), ((0, 2), (0, 1), None),
      ((1, 1), (1, 0), "D")]),
    ("Frog Marsh", 10,
     {(2, 3): "S", (1, 3): "f", (1, 2): "k", (3, 3): "f", (3, 2): "f",
      (2, 2): "t", (2, 1): "f", (3, 1): "k", (2, 0): "B", (0, 2): "h"},
     [((2, 3), (1, 3), None), ((1, 3), (1, 2), "D"), ((2, 3), (3, 3), "g"),
      ((3, 3), (3, 2), "L"), ((3, 2), (2, 2), None), ((2, 2), (2, 1), "w"),
      ((1, 2), (0, 2), "g"), ((2, 1), (3, 1), None), ((2, 1), (2, 0), "L")]),
    ("Fox Den", 6,
     {(0, 3): "S", (1, 3): "f", (2, 3): "k", (1, 2): "f", (0, 2): "k",
      (0, 1): "t", (1, 1): "f", (2, 1): "f", (2, 0): "B", (3, 3): "h",
      (2, 2): "c"},
     [((0, 3), (1, 3), None), ((1, 3), (2, 3), "D"), ((1, 3), (1, 2), "L"),
      ((1, 2), (0, 2), "w"), ((0, 2), (0, 1), "L"), ((0, 1), (1, 1), "c"),
      ((1, 1), (2, 1), "D"), ((2, 1), (2, 0), "g"), ((2, 3), (3, 3), "g"),
      ((2, 1), (2, 2), "w")]),
    ("Gorilla Keep", 0,
     {(2, 4): "S", (2, 3): "f", (1, 3): "k", (3, 3): "f", (3, 2): "t",
      (2, 2): "f", (1, 2): "k", (2, 1): "f", (2, 0): "B", (4, 3): "h",
      (1, 1): "c"},
     [((2, 4), (2, 3), None), ((2, 3), (1, 3), "c"), ((2, 3), (3, 3), "L"),
      ((3, 3), (3, 2), "D"), ((3, 2), (2, 2), "c"), ((2, 2), (1, 2), "w"),
      ((2, 2), (2, 1), "L"), ((2, 1), (2, 0), "D"), ((3, 3), (4, 3), "c"),
      ((1, 2), (1, 1), "g")]),
    ("Orchard Roost", 3,
     {(2, 3): "S", (1, 3): "k", (3, 3): "f", (2, 2): "f", (1, 2): "f",
      (3, 2): "k", (1, 1): "t", (2, 1): "f", (3, 1): "f", (3, 0): "B",
      (0, 2): "h", (4, 2): "c"},
     [((2, 3), (1, 3), "g"), ((2, 3), (3, 3), None), ((2, 3), (2, 2), "L"),
      ((2, 2), (1, 2), "D"), ((2, 2), (3, 2), "w"), ((1, 2), (1, 1), "c"),
      ((1, 1), (2, 1), "D"), ((2, 1), (3, 1), "L"), ((3, 1), (3, 0), "D"),
      ((1, 2), (0, 2), "w"), ((3, 2), (4, 2), "c")]),
    ("Lantern Grove", 1,
     {(1, 4): "S", (1, 3): "f", (0, 3): "k", (2, 3): "f", (2, 2): "t",
      (1, 2): "f", (1, 1): "f", (0, 1): "k", (2, 1): "f", (2, 0): "B",
      (3, 2): "h", (0, 2): "c"},
     [((1, 4), (1, 3), None), ((1, 3), (0, 3), "w"), ((1, 3), (2, 3), "L"),
      ((2, 3), (2, 2), "D"), ((2, 2), (1, 2), "v"), ((1, 2), (1, 1), "D"),
      ((1, 1), (0, 1), "c"), ((1, 1), (2, 1), "L"), ((2, 1), (2, 0), "v"),
      ((2, 2), (3, 2), "v"), ((1, 2), (0, 2), "g")]),
    ("Shadow Burrow", 9,
     {(0, 2): "S", (1, 2): "f", (2, 2): "k", (1, 1): "f", (0, 1): "f",
      (0, 0): "t", (1, 0): "f", (2, 0): "k", (2, 1): "f", (3, 1): "B",
      (3, 2): "h", (3, 0): "c"},
     [((0, 2), (1, 2), None), ((1, 2), (2, 2), "v"), ((1, 2), (1, 1), "L"),
      ((1, 1), (0, 1), "D"), ((0, 1), (0, 0), "w"), ((0, 0), (1, 0), "h"),
      ((1, 0), (2, 0), "D"), ((1, 1), (2, 1), None), ((2, 1), (3, 1), "L"),
      ((2, 2), (3, 2), "c"), ((2, 0), (3, 0), "g")]),
    ("Thorn Crown", 8,
     {(2, 4): "S", (2, 3): "f", (1, 3): "f", (1, 2): "k", (3, 3): "f",
      (3, 2): "t", (2, 2): "f", (2, 1): "f", (1, 1): "k", (3, 1): "f",
      (3, 0): "B", (0, 2): "h", (4, 2): "c"},
     [((2, 4), (2, 3), None), ((2, 3), (1, 3), "h"), ((1, 3), (1, 2), "D"),
      ((2, 3), (3, 3), "L"), ((3, 3), (3, 2), "v"), ((3, 2), (2, 2), "h"),
      ((2, 2), (2, 1), "D"), ((2, 1), (1, 1), "w"), ((2, 1), (3, 1), "L"),
      ((3, 1), (3, 0), "h"), ((1, 2), (0, 2), "c"), ((3, 2), (4, 2), "g")]),
    ("Owl's Spire", 7,
     {(2, 5): "S", (2, 4): "f", (1, 4): "k", (3, 4): "h", (2, 3): "f",
      (1, 3): "f", (1, 2): "k", (2, 2): "f", (3, 2): "f", (3, 1): "k",
      (2, 1): "f", (2, 0): "B"},
     [((2, 5), (2, 4), None), ((2, 4), (1, 4), "c"), ((2, 4), (3, 4), "v"),
      ((2, 4), (2, 3), "L"), ((2, 3), (1, 3), "w"), ((1, 3), (1, 2), "D"),
      ((2, 3), (2, 2), "h"), ((2, 2), (3, 2), "L"), ((3, 2), (3, 1), "g"),
      ((2, 2), (2, 1), "L"), ((2, 1), (2, 0), "D")]),
]
BOSS_NAMES = ["Rat King", "Frog Queen", "Duke Fox", "Silverback",
              "Red Baron", "MagiCcoon", "Gloom Frog", "Thorn Twins",
              "Cosmic Owl"]
TOOL_NAMES = ["Tennis Ball", "Magic Bean", "Dive", "Pocket Watch",
              "Golden Beak", "Lantern", "Down Cloak", "Storm Feather"]


def side_of(a, b):
    d = (b[0] - a[0], b[1] - a[1])
    for side, step in STEP.items():
        if step == d:
            return side
    raise ValueError("not neighbors: %s %s" % (a, b))


class Room:
    def __init__(self, area, place):
        self.area = area
        self.place = place
        self.sides = {}  # side -> gate or None
        self.open = set()
        self.foes = []  # (kind, x, y)
        self.pickup = NOTHING
        self.spot = (7, 4)
        self.sign = 0
        self.entrance = 0
        self.dark = False
        self.biome = 0
        self.tiles = None


def lanes(room):
    """Tiles that must stay clear: from every doorway to the middle."""
    keep = set()
    for y in range(3, 8):
        for x in range(6, 10):
            keep.add((x, y))
    for side in room.open:
        for (x, y) in DOOR[side]:
            dx, dy = STEP[side]
            while 0 <= x < W and 0 <= y < H:
                keep.add((x, y))
                if (6 <= x <= 9) and (3 <= y <= 7):
                    break
                x, y = x - dx, y - dy
    return keep


def build_tiles(room, rng):
    g = [["." for _ in range(W)] for _ in range(H)]
    for x in range(W):
        g[0][x] = g[H - 1][x] = "#"
    for y in range(H):
        g[y][0] = g[y][W - 1] = "#"
    for side in room.open:
        for (x, y) in DOOR[side]:
            g[y][x] = "."
    keep = lanes(room)

    def put(x, y, c):
        if 1 <= x < W - 1 and 1 <= y < H - 1 and (x, y) not in keep:
            g[y][x] = c

    if room.area == 0:
        # Ragged edges, clumps of trees or rocks, ponds and flowers.
        for x in range(1, W - 1):
            for y in (1, H - 2):
                if rng.random() < 0.35:
                    put(x, y, "#")
        for y in range(1, H - 1):
            for x in (1, W - 2):
                if rng.random() < 0.35:
                    put(x, y, "#")
        for _ in range(rng.randint(3, 6)):
            cx, cy = rng.randint(2, 12), rng.randint(2, 7)
            what = "~" if (room.biome == 2 and rng.random() < 0.6) else "#"
            for y in range(cy, cy + rng.randint(1, 2)):
                for x in range(cx, cx + rng.randint(1, 3)):
                    put(x, y, what)
        for y in range(1, H - 1):
            for x in range(1, W - 1):
                if g[y][x] == "." and rng.random() < 0.09:
                    g[y][x] = ","
        for (x, y) in keep:
            if g[y][x] == "." and room.biome < 3 and (x in (7, 8) or y in (4, 5)):
                g[y][x] = ":"
    else:
        # Mirrored blocks, so roost rooms look built rather than grown.
        shape = rng.randrange(6)
        cells = {
            0: [(3, 2), (4, 2), (3, 3)],
            1: [(2, 2), (4, 2), (2, 7), (4, 7)],
            2: [(4, 2), (4, 3), (4, 6), (4, 7)],
            3: [(2, 2), (3, 2), (4, 2), (5, 2)],
            4: [(3, 3), (5, 2), (2, 6)],
            5: [],
        }[shape]
        fill = "~" if rng.random() < 0.25 else "#"
        for (x, y) in cells:
            for (mx, my) in ((x, y), (15 - x, y), (x, 10 - y), (15 - x, 10 - y)):
                put(mx, my, fill)

    # Gates fill their doorway; switch bars get a switch beside the lane.
    for side, gate in room.sides.items():
        if gate is None:
            continue
        for (x, y) in DOOR[side]:
            g[y][x] = gate
        if gate == "g":
            sx, sy = {N: (10, 2), E: (13, 2), S: (10, 8), WEST: (2, 2)}[side]
            g[sy][sx] = "x"
            # A clear line to the switch from the middle of the room.
            for x in range(min(sx, 8), max(sx, 8)):
                if g[sy][x] in "#~":
                    g[sy][x] = "."
            for y in range(min(sy, 4), max(sy, 4) + 1):
                if g[y][8] in "#~":
                    g[y][8] = "."
            for y in range(min(sy, 4), max(sy, 4) + 1):
                if y != sy and g[y][sx] in "#~":
                    g[y][sx] = "."
    return g


def place_foes(room, rng, kinds, count):
    # Only where they can be walked to, so a held door can always be cleared.
    open_to = set()
    stack = [(7, 5)]
    while stack:
        x, y = stack.pop()
        if (x, y) in open_to or not (0 < x < W - 1 and 0 < y < H - 1) \
                or room.tiles[y][x] not in ".,:":
            continue
        open_to.add((x, y))
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    free = [(x, y) for y in range(2, H - 2) for x in range(2, W - 2)
            if (x, y) in open_to
            and not (5 <= x <= 10 and 2 <= y <= 7)]
    rng.shuffle(free)
    for (x, y) in free[:count]:
        room.foes.append((rng.choice(kinds), x, y))


def overworld(rng):
    rooms = {}
    for y in range(OH):
        for x in range(OW):
            r = Room(0, (x, y))
            r.biome = BIOME[y][x]
            rooms[(x, y)] = r
    for a, b, gate in WAYS:
        side = side_of(a, b)
        rooms[a].open.add(side)
        rooms[b].open.add((side + 2) % 4)
        if gate:
            rooms[a].sides[side] = gate
    # How far each screen is from home sets what lives there.
    depth = {START: 0}
    queue = [START]
    while queue:
        a = queue.pop(0)
        for side in rooms[a].open:
            b = (a[0] + STEP[side][0], a[1] + STEP[side][1])
            if b not in depth:
                depth[b] = depth[a] + 1
                queue.append(b)
    for place, r in rooms.items():
        r.entrance = ENTRANCES.get(place, 0)
        r.sign = 3 if place in SHOP_SIGN else OW_SIGNS.get(place, 0)
        r.pickup = OW_PICKUPS.get(place, NOTHING)
        r.tiles = build_tiles(r, rng)
        if r.entrance:
            # Off to the left, clear of the doorways.
            for x in range(2, 6):
                for y in range(1, 3):
                    r.tiles[y][x] = "#"
            r.tiles[2][3] = r.tiles[2][4] = "E"
            for x in (3, 4):
                r.tiles[3][x] = r.tiles[4][x] = ":"
        if r.sign:
            r.tiles[3][5] = "+"
        if r.pickup:
            r.spot = (10, 7)
            r.tiles[7][10] = "."
        safe = place == START or r.pickup in (SHOP_FEATHER, SHOP_WORMS)
        if not safe:
            tier = min(depth[place] // 2, len(FOES_BY_DEPTH) - 1)
            place_foes(r, rng, FOES_BY_DEPTH[tier], 2 + min(depth[place] // 3, 2))
    return [rooms[(x, y)] for y in range(OH) for x in range(OW)]


def roost(number, spec, rng):
    name, biome, layout, ways = spec
    start = next(p for p, kind in layout.items() if kind == "S")
    assert (start[0], start[1] + 1) not in layout, name + ": no way out"
    locks = sum(gate == "L" for _, _, gate in ways)
    assert list(layout.values()).count("k") >= locks, name + ": too few keys"
    rooms = {}
    for place, kind in layout.items():
        r = Room(number, place)
        r.biome = biome
        r.kind = kind
        rooms[place] = r
    for a, b, gate in ways:
        side = side_of(a, b)
        rooms[a].open.add(side)
        rooms[b].open.add((side + 2) % 4)
        if gate:
            rooms[a].sides[side] = gate
    kinds = FOES_BY_DEPTH[min(number - 1, len(FOES_BY_DEPTH) - 1)]
    for place, r in rooms.items():
        if r.kind == "S":
            r.open.add(S)  # the way back outside
        r.tiles = build_tiles(r, rng)
        r.spot = (7, 4)
        r.pickup = {"k": KEY, "t": TOOL, "c": COINS, "h": FEATHER,
                    "B": EGG}.get(r.kind, NOTHING)
        # The ninth roost has no tool or egg of its own.
        if number == 9 and r.kind == "B":
            r.pickup = EGG
        r.dark = number == 7 and r.kind in "fk"
        if r.kind == "B":
            r.foes = [(BOSS + number, 7, 3)]
        elif r.kind in "fkc":
            count = 2 + (number > 2) + (number > 5) if r.kind == "f" else 2
            place_foes(r, rng, kinds, count)
        # A shutter needs something to beat.
        if "D" in r.sides.values() and not r.foes:
            place_foes(r, rng, kinds, 2)
    return [rooms[p] for p in sorted(rooms, key=lambda p: (p[1], p[0]))]


def check(rooms):
    """Play the quest through by flood fill, gathering tools and keys."""
    # Whoever walks in must not land in something solid.
    for r in rooms:
        for side in r.open:
            dx, dy = STEP[side]
            for (x, y) in DOOR[side]:
                t = r.tiles[y - dy][x - dx]
                assert t not in "#~+x", (r.area, r.place, side, t)
    index = {(r.area, r.place): i for i, r in enumerate(rooms)}
    home = index[(0, START)]
    tools = set()  # tool numbers
    eggs = 0
    taken = set()
    opened = set()  # (room, side)
    keys = {}
    need = {"g": 1, "w": 2, "c": 3, "v": 6, "h": 7}
    while True:
        changed = False
        seen = set()
        stack = [(home, 7, 6)]
        while stack:
            i, x, y = stack.pop()
            if (i, x, y) in seen:
                continue
            seen.add((i, x, y))
            r = rooms[i]
            if r.pickup and r.spot == (x, y) and i not in taken \
                    and r.pickup not in (SHOP_FEATHER, SHOP_WORMS):
                taken.add(i)
                changed = True
                if r.pickup == KEY:
                    keys[r.area] = keys.get(r.area, 0) + 1
                elif r.pickup == TOOL:
                    tools.add(r.area)
                elif r.pickup == EGG:
                    eggs += 1
            for side, (dx, dy) in STEP.items():
                nx, ny = x + dx, y + dy
                if 0 <= nx < W and 0 <= ny < H:
                    t = r.tiles[ny][nx]
                    if t in "#~+x":
                        continue
                    if t in "wcgvhLDO" and (i, side_at(nx, ny)) not in opened:
                        s = side_at(nx, ny)
                        ok = False
                        if t in need:
                            ok = need[t] in tools
                        elif t == "D":
                            ok = True
                        elif t == "O":
                            ok = eggs >= 8
                        elif t == "L" and keys.get(r.area, 0) > 0:
                            keys[r.area] -= 1
                            ok = True
                        if not ok:
                            continue
                        opened.add((i, s))
                        changed = True
                    stack.append((i, nx, ny))
                    if t == "E" and r.area == 0:
                        for j, o in enumerate(rooms):
                            if o.area == r.entrance and o.kind == "S":
                                stack.append((j, 7, 8))
                else:
                    place = (r.place[0] + dx, r.place[1] + dy)
                    j = index.get((r.area, place))
                    if j is None:
                        continue  # outside
                    ax = 1 if side == E else 14 if side == WEST else nx
                    ay = 1 if side == S else 9 if side == N else ny
                    stack.append((j, ax, ay))
        if not changed:
            break
    missing = [(r.area, r.place) for i, r in enumerate(rooms)
               if not any(s[0] == i for s in seen)]
    lost = [(r.area, r.place, r.pickup) for i, r in enumerate(rooms)
            if r.pickup not in (NOTHING, SHOP_FEATHER, SHOP_WORMS)
            and i not in taken]
    if missing or lost or eggs != 9:
        sys.exit("unfinishable: eggs %d\nunreached %s\nlost %s"
                 % (eggs, missing, lost))


def side_at(x, y):
    return N if y == 0 else S if y == H - 1 else WEST if x == 0 else E


def emit(rooms):
    out = ["// Made by tools/build_nest.py. Do not edit by hand.", "#pragma once",
           "", "#include <stdint.h>", "", "namespace nest {", "",
           "struct FoeSpawn {", "  uint8_t kind, x, y;", "};", "",
           "struct RoomData {", "  const char* tiles;  // 16 x 11",
           "  uint8_t area, gx, gy, biome, dark, entrance, sign;",
           "  uint8_t pickup, spotX, spotY, foeCount;", "  FoeSpawn foes[5];",
           "};", "", "constexpr RoomData ROOMS[] = {"]
    for r in rooms:
        tiles = "".join("".join(row) for row in r.tiles)
        assert len(tiles) == W * H and len(r.foes) <= 5
        foes = ", ".join("{%d, %d, %d}" % f for f in r.foes)
        out.append('    {"%s",' % tiles)
        out.append("     %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, {%s}},"
                   % (r.area, r.place[0], r.place[1], r.biome, r.dark,
                      r.entrance, r.sign, r.pickup, r.spot[0], r.spot[1],
                      len(r.foes), foes))
    out += ["};", "constexpr uint16_t ROOM_COUNT = sizeof(ROOMS) / sizeof(ROOMS[0]);",
            "constexpr uint16_t HOME_ROOM = %d;" % (START[1] * OW + START[0]), ""]

    def strings(name, values):
        out.append("constexpr const char* %s[] = {" % name)
        for v in values:
            out.append('    "%s",' % v.replace("\n", "\\n"))
        out.append("};")

    strings("SIGNS", SIGNS)
    strings("ROOST_NAMES", [s[0] for s in ROOSTS])
    strings("BOSS_NAMES", BOSS_NAMES)
    strings("TOOL_NAMES", TOOL_NAMES)
    out += ["", "}  // namespace nest", ""]
    with open(OUT, "w", newline="\n") as f:
        f.write("\n".join(out))


def main():
    rng = random.Random(1229)
    rooms = overworld(rng)
    for r in rooms:
        r.kind = ""
    for n, spec in enumerate(ROOSTS, 1):
        rooms += roost(n, spec, rng)
    check(rooms)
    emit(rooms)
    print("%d rooms, quest can be finished" % len(rooms))


if __name__ == "__main__":
    main()
