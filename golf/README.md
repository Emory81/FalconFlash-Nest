# Flashy Golf maps

`level1.txt`, `level2.txt`, ... are the holes, played in that order (add one by
saving the next number). Every build turns them into `include/golf_levels.h`;
to check them without building, run `python tools/build_golf.py`.

The first line is `par GOLD SILVER`: finishing in `GOLD` flaps or fewer earns
the gold star, `SILVER` or fewer the silver one. It can end with `secret LEVEL`
(see *Secret exit* below). Then come 15 to 40 rows of equal
length, one character per 16 px tile (the screen is 20 tiles wide, and a hole
can be up to 400 tiles long, and no more than 12000 tiles in all). The last
row is the bottom. A hole taller than the 15-row screen scrolls up and down to
follow the egg, and the editor's *Resize* adds rows at the top for more room to
build up; new holes start 24 rows tall.

| Symbol | Meaning |
|---|---|
| `.` | sky |
| `X` | grass |
| `H` | dirt: background, the egg passes through it |
| `Y` | sand (yellow grass): flaps off it go up half as high |
| `D` | dark green grass: flaps off it go only sideways, with no lift |
| `=` | wood |
| `B` | brick |
| `C` | cloud |
| `h` | the same as `H` (kept so older levels still load) |
| `W` | white background (decoration the egg passes through) |
| `/` `\` | 45 degree ramp, rising or falling to the right |
| `a` `b` | gentle ramp rising to the right: `a` then `b` side by side (the same row) rise one tile |
| `c` `d` | gentle ramp falling to the right: `c` then `d` side by side |
| `j` `k` | steep ramp rising to the right: `j` with `k` right above it, two tiles for a width of one |
| `m` `n` | steep ramp falling to the right: `m` with `n` above it |
| `R` `L` `U` `V` | direction blocks (right, left, up, down), as in Flashy Birds |
| `~` | water: the egg is lost if its middle gets into it, and the hole starts over |
| `S` | where the golf egg starts (one) |
| `FF` | the hole, two tiles wide, set into the ground (one) |
| `QQ` | the secret hole: the same, with a black flag (at most one) |
| `1`-`9` | portals: two of the same digit are linked |
| `G` | gorilla: stays in place and hops now and then |
| `g` | red gorilla: walks back and forth (up to 6 tiles each way from where you draw it) and hops too |
| `f` | frog: jumps straight up and down |
| `E` | golden egg: touch it to collect it (any number; kept once the hole is finished with it) |

All of `X`, `D`, `H`, `B`, `C`, `Y` and `=` are solid, and so are the ramps. The egg bounces off the sides of the
map and its top; falling off the bottom starts the hole over, with the flap
count back at zero (and the bricks back).

- **Sand:** soft and slow. The egg does not bounce on it and slides to a stop
  quickly, and a flap off the top of sand goes up only half as fast (the sideways
  push is the same), so it takes a few flaps to climb out.
- **Dark grass:** grass in a darker green that is soft like sand (no bounce),
  but a flap off it has no lift at all and only pushes sideways.
- **Bricks:** the egg breaks one by running into it (a gentle touch just rests
  against it), and each brick it breaks slows it down.
- **Tiles join up** as in Flashy Birds: grass, sand and cloud join to their
  own kind and get a black outline where they meet nothing, dirt is shaded under
  grass and along the sky, wood runs along its longer line and thickens into a
  beam, and the white background is shaded along the sky. A hole that touches
  sand or dark grass (beside it or under it) is drawn in that instead of grass
  (dark grass wins if it touches both).
- **Ramps:** grass-textured slopes the egg slides down (it never comes to rest
  on one). Steepness comes from how the pieces are laid: 45 degree ones are a
  tile each; for a gentle slope put `a` `b` (or `c` `d`) side by side and start
  the next pair one row up, to keep going; for a steep one stack `j` over `k`
  (or `m` over `n`), and to keep going start the next stack one column along and
  two rows up.
  Where a ramp's fill reaches the whole side that touches a grass block (the
  high end, and the bottom), the two join up: no black line between them, and
  the grass texture runs on.
  A waterfall on top of a ramp (or of a stack of them) carries on behind it,
  and drags the egg there too.
  Gorillas and frogs do not stand on them.
- **Direction blocks:** one-way blocks that stop the egg on one face only: `R`
  on its right side (so the egg cannot go left through it), `L` on its left, `U`
  on top (the egg can land on it but rise through it) and `V` underneath. Every
  other way the egg passes through. One that touches grass, or another grassy
  block, is drawn grassy. Gorillas and frogs walk through them sideways, but stand and
  walk on top of all four rather than falling through.
- **Gorilla stacks:** gorillas drawn one right above another (`G` over `G`, or
  over `g`) stand on each other's heads: the bottom one hops or walks and the
  rest ride it.
- **Portals:** the egg goes into a portal and comes out of the other with the
  same digit, at the same speed but leaving the way that portal faces (its
  direction is kept if the exit is boxed in), and cannot go back in until it has left that
  one. The egg goes in as soon as it touches any part of a portal's tile. Each
  digit must be used for two portals (up to nine pairs); tiles of one digit that
  touch make one bigger portal, drawn as one large oval, so `1` over `1` is a
  tall portal and the egg comes out of the middle of the other one. A group
  counts as the whole box around its tiles: if the ends are filled in, the gap
  between them (say an `L` shape's corner) is part of the portal too.
  A portal is drawn in front of the blocks around it (the start `S`, gorillas,
  frogs and ramps do the same, but only with dirt or white background): whichever of grass, dirt,
  white background, wood or cloud more of its four neighbours are than open air
  (or that is on two opposite sides) shows behind it, and it stays passable. On
  open ground it has no backing.
  A portal is an oval ring that faces the open air: upright with its dark opening
  shifted toward the air beside it, lying down when the air is above or below,
  and plain upright when it is boxed in.
- **Secret exit:** going into the `QQ` hole finishes the hole as normal, but
  "next level" then goes to the level on the header line (`par 9 14 secret 6`)
  or, with none given, skips the next level.
- **Gorillas and frogs:** they start on the ground below where you draw them
  (the editor's *Check* and `build_golf.py` warn if there is none), and fall if what they stand on
  breaks. A red gorilla turns round at a wall or a drop. Running into any of
  them bounces the egg away, hard. At most 24 in a hole.

## Visual editor

```bash
python tools/golf_editor.py              # opens golf/level1.txt
python tools/golf_editor.py golf/level2.txt
```

It works like the Flashy Birds editor (`levels/README.md`) and needs Pillow
(`pip install pillow`). Left-click or drag to place, `E` for the eraser,
Shift+drag to fill, middle-click to pick up a block, right-drag to select blocks
and left-drag to move them (Delete removes them). The wheel scrolls up and down
(Shift for sideways), Ctrl+wheel zooms. Keys pick blocks: `1` grass
(again for sand), `2` dirt, `3` wood, `4` brick, `5` cloud, `6` white
background, `7` water, `R` 45 degree ramp (again for the other way), `D` dark grass, `S` start, `H` hole (again for the secret one), `G` gorilla (again
for red), `F` frog, `O` golden egg. Set the par numbers and the secret exit at the top, and
*Resize* changes the width. *New* starts the next free level number, and *Check*
runs the same test as the build.

The ball is `include/art/Flashy Golf/GolfEggUp.png`, switching to
`GolfEggDown.png` for a moment on each flap. Both are 20 x 16 with the egg in the middle 14 pixels (only the egg
hits things, not the wings); after changing
one, run `python tools/generate_game_assets.py`.
