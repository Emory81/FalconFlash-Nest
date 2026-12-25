"""Write include/golf_levels.h from golf/level*.txt (see golf/README.md)."""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAPS = ROOT / "golf"
OUT = ROOT / "include" / "golf_levels.h"
MIN_ROWS = 15  # a screenful; taller holes scroll up and down
MAX_ROWS = 40
MAX_CELLS = 12000  # columns * rows, kept in memory while playing
MIN_COLUMNS = 20  # one screen
MAX_COLUMNS = 400
PORTALS = "123456789"  # two of the same digit are linked
# Ramps: the part of a tile under a line, y = y0 - m * x (y down, in pixels of
# the tile), mirrored for the ones that fall to the right: (y0, m, mirrored).
# 45 degrees is / and \\, gentle ones are a b (rising) and c d (falling), two
# tiles side by side per tile of rise, and steep ones are j k (rising) and m n
# (falling), two tiles stacked per tile of width.
RAMPS = {"/": (16, 1, False), "\\": (16, 1, True),
         "a": (16, 0.5, False), "b": (8, 0.5, False),
         "c": (8, 0.5, True), "d": (16, 0.5, True),
         "j": (16, 2, False), "k": (32, 2, False),
         "m": (16, 2, True), "n": (32, 2, True)}
ARROWS = "RLUV"  # right, left, up, down: stop the egg on one face only
SYMBOLS = ".XHhBCYDISFQGgfE=W~w" + ARROWS + "".join(RAMPS) + PORTALS
SOLID = "XBCYDI="  # what things stand on (dirt, H, is background)
ENEMIES = "Ggf"
MAX_ENEMIES = 24


def portal_groups(rows, digit):
    """The portals of one digit as sets of (x, y): touching tiles are one."""
    left = {(x, y) for y, row in enumerate(rows)
            for x, ch in enumerate(row) if ch == digit}
    groups = []
    while left:
        stack, group = [left.pop()], set()
        while stack:
            x, y = stack.pop()
            group.add((x, y))
            for cell in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                if cell in left:
                    left.discard(cell)
                    stack.append(cell)
        groups.append(group)
    return groups


def read(path: Path):
    lines = [line.rstrip() for line in path.read_text("utf-8").splitlines()]
    while lines and not lines[-1]:
        lines.pop()
    head = lines[0].split() if lines else []
    if len(head) not in (3, 5) or head[0] != "par" or (
            len(head) == 5 and head[3] != "secret"):
        raise ValueError(
            "the first line must be: par GOLD SILVER [secret LEVEL]")
    gold, silver = int(head[1]), int(head[2])
    secret = int(head[4]) if len(head) == 5 else 0  # 0: skip the next level
    if not 0 <= secret < 100:
        raise ValueError("the secret level must be a level number")
    if not 0 < gold <= silver < 1000:
        raise ValueError("gold par must be above 0 and no more than silver")
    rows = lines[1:]
    if not MIN_ROWS <= len(rows) <= MAX_ROWS:
        raise ValueError(f"needs {MIN_ROWS} to {MAX_ROWS} rows, has {len(rows)}")
    width = max(len(row) for row in rows)
    if not MIN_COLUMNS <= width <= MAX_COLUMNS:
        raise ValueError(f"must be {MIN_COLUMNS} to {MAX_COLUMNS} tiles wide")
    if width * len(rows) > MAX_CELLS:
        raise ValueError(f"{width} x {len(rows)} is too big: at most "
                         f"{MAX_CELLS} tiles in all")
    rows = [row.replace(" ", ".").ljust(width, ".") for row in rows]
    for number, row in enumerate(rows, 2):
        for column, symbol in enumerate(row, 1):
            if symbol not in SYMBOLS:
                raise ValueError(f"unknown symbol '{symbol}' at line "
                                 f"{number}, column {column}")
    if sum(row.count("S") for row in rows) != 1:
        raise ValueError("needs exactly one S")
    if sum(row.count("F") for row in rows) != 2 or not any(
            "FF" in row for row in rows):
        raise ValueError("needs exactly one hole, written FF")
    queens = sum(row.count("Q") for row in rows)
    if queens not in (0, 2) or (queens and not any("QQ" in r for r in rows)):
        raise ValueError("a secret hole is written QQ, and there is at most one")
    for digit in PORTALS:
        count = len(portal_groups(rows, digit))
        if count not in (0, 2):
            raise ValueError(f"portal {digit} needs exactly two ends "
                             f"(tiles that touch are one), it has {count}")
    if sum(row.count(ch) for row in rows for ch in ENEMIES) > MAX_ENEMIES:
        raise ValueError(f"at most {MAX_ENEMIES} gorillas and frogs")
    return gold, silver, secret, width, rows


def warnings(rows):
    """Things that build but probably are not what was meant."""
    found = []
    for y, row in enumerate(rows):
        for x, symbol in enumerate(row):
            if symbol in "FQ" and not any(
                    r[x] in SOLID + "H" for r in rows[y + 1:]):
                found.append(f"the hole at column {x + 1}, row {y + 1} has "
                             "nothing under it")
            if symbol not in ENEMIES:
                continue
            below = [r[x] for r in rows[y:]]
            if not any(ch in SOLID + ARROWS for ch in below):
                name = {"G": "gorilla", "g": "red gorilla", "f": "frog"}[symbol]
                found.append(f"the {name} at column {x + 1}, row {y + 1} has "
                             "no ground below it and will fall out of the map")
    return found


def level_files():
    """golf/level1.txt, level2.txt, ... in number order."""
    def number(path):
        return int(re.search(r"\d+", path.stem).group())
    return sorted(MAPS.glob("level[0-9]*.txt"), key=number)


def main(argv=None) -> int:
    quiet = "--quiet" in (sys.argv[1:] if argv is None else argv)
    paths = level_files()
    if not paths:
        print("golf/ has no level1.txt, level2.txt, ...", file=sys.stderr)
        return 1
    lines = ["#pragma once", "", "#include <stdint.h>", "",
             "// Generated by tools/build_golf.py from golf/ - do not edit.",
             f"constexpr uint8_t GOLF_MIN_ROWS = {MIN_ROWS};",
             f"constexpr uint8_t GOLF_COUNT = {len(paths)};", ""]
    levels = []
    for number, path in enumerate(paths, 1):
        try:
            gold, silver, secret, width, rows = read(path)
        except (OSError, ValueError) as error:
            print(f"golf/{path.name}: {error}", file=sys.stderr)
            return 1
        if secret > len(paths):
            print(f"golf/{path.name}: the secret level {secret} does not "
                  f"exist", file=sys.stderr)
            return 1
        if not any("QQ" in row for row in rows):
            secret = 0
        elif secret == 0:  # a secret hole skips the next level if it can
            secret = next((n for n in (number + 2, number + 1)
                           if n <= len(paths)), 0)
        if not quiet:
            for note in warnings(rows):
                print(f"golf/{path.name}: warning: {note}")
        lines.append(f"constexpr const char* GOLF_MAP{number}[{len(rows)}] = {{")
        lines += [f'    "{row.replace(chr(92), chr(92) * 2)}",' for row in rows]
        lines += ["};", ""]
        levels.append(
            f"    {{GOLF_MAP{number}, {width}, {gold}, {silver}, {secret}, "
            f"{len(rows)}}},")
    lines += ["struct GolfLevel {", "  const char* const* rows;",
              "  uint16_t columns;", "  uint16_t gold;", "  uint16_t silver;",
              "  uint8_t secret;  // level number the secret hole leads to, or 0",
              "  uint8_t height;  // rows in the map (the last is the bottom)",
              "};", "",
              "constexpr GolfLevel GOLF_LEVELS[GOLF_COUNT] = {"]
    lines += levels + ["};", ""]
    text = "\n".join(lines)
    if not OUT.exists() or OUT.read_text("utf-8") != text:
        OUT.write_text(text, encoding="utf-8")
        if not quiet:
            print(f"wrote {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
