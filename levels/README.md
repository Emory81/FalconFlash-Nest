# Super Flashy Birds levels

Each level is a plain text file in this folder: `level1.txt`, `level2.txt`, ...
The game plays them in order (natural order, so `level10.txt` comes after
`level9.txt`) and loops back to level 1 after the last one. A level select
screen comes first (buttons 1 and 4 move, 3 plays, 2 leaves, holding 2 shows
how to play), with each level's golden eggs and best time under it, and the
total of the best times of levels 1-5 above, and how many
infinity eggs have been found (saved when a level is finished). In a level, holding 3 quits to
this screen and holding 2 pauses and shows how to play. Collected golden,
infinity and green eggs stay gone when an area is loaded again, until the bird
dies. Each level opens once the
one before it has been beaten. Level 6, shown as a star, also needs every
golden egg in levels 1-5 (they
are saved when a level is finished). The best time is for levels 1-5, and a
run started past level 1 does not count for it. A run has 5 lives.

Reaching a nest shows the level's results. Button 1 redoes the level (hearts,
lives and coins go back to how it began, and the total time runs on), 2
restarts the game, 3 goes back to level select and 4 goes on. The best time is the fastest
total through every level, saved on the device.

**To add a level:** copy an existing file, edit it, save it as the next number,
and build/upload as usual. PlatformIO converts the text files automatically
before every build. To check a map without flashing, run:

```bash
python tools/build_levels.py
```

It prints a summary, plus an error (build stops) or a warning (build continues)
if something looks wrong.

## Visual editor

To build levels with the mouse instead of typing symbols:

```bash
python tools/level_editor.py
```

It opens `level1.txt` (or pass another file) and needs Pillow
(`pip install pillow`). Left-click or drag to place. To erase, use the eraser (`E`).
Right-click or right-drag to select blocks (hold Ctrl to select more), then
left-drag one of them to move them all; Delete removes them, and a left-click
anywhere else deselects.
Shift+drag to fill an area, middle-click to pick up the block under the mouse.
The arrow keys pick the direction block pointing that way.
Scroll with the mouse wheel (Shift for sideways); the view can go past the
edges of the map. Ctrl+wheel zooms in steps of 0.25, or type any zoom from 0.25
to 8 in the Zoom box and press Enter.
To fill a mystery box, place a coin, egg, cardboard box or tennis ball on top
of it; only that comes out in the game. Placing a mystery box again empties it.
Keys: `E` switches the eraser on and off, `1` grass (press again for yellow
grass), `2` dirt, `3` box, `4` mystery box, `5` coin.
Enemies, the start, the nest, cardboard boxes and tennis balls are shown where
you place them; in the game they drop to the ground below. It saves the same text files described here.

## The map

One character is one tile (16 px, the same size as a box). The top line is the highest row and the
bottom line is the ground row. Lines starting with `#` are comments. Short lines
are padded with air, so you don't need trailing dots.

| Symbol | Meaning |
| --- | --- |
| `.` or space | air |
| `X` | grass ground (solid) |
| `H` | dirt / background (decoration, not solid) |
| `Y` | yellow grass (stand on it; pass through from below and the sides; crouch to drop) |
| `=` | wood (solid like grass; faces along its longer line) |
| `x` | chain on wood |
| `l` | lock (a solid block beside chained wood) |
| `S` | player start (exactly one) |
| `N` | a nest, the goal (at least one, except with `Q`; reaching any of them finishes the level) |
| `G` | gorilla (patrols back and forth; both gorillas push cardboard boxes, keys and rats along, and rats cannot walk past them) |
| `g` | red gorilla (chases you) |
| `O` | golden egg (collectible; hangs exactly where you draw it) |
| `I` | infinity egg (like a golden egg, but the total is never shown) |
| `R` | right direction block (only stops you moving left) |
| `L` | left direction block (only stops you moving right) |
| `U` | up direction block (only stops you falling; stand on it) |
| `D` | down direction block (only stops you rising) |
| `C` | coin (collectible; hangs where you draw it) |
| `c` | green egg (extra life; hangs where you draw it) |
| `F` | fox |
| `f` | glow frog (hops faster the nearer you get, sometimes sideways; stomp it) |
| `w` | MagiCcoon (stands and fires bursts of three red rings; teleports every 2.5 s; stomp it) |
| `K` | MagiCcoon holding a key |
| `Q` | cosmic owl, the final boss (at most one, main map only; stays where drawn; the egg it drops finishes the level, so it needs no nest) |
| `y` | key (drops to the ground; touch to take it) |
| `j` | magic bean (falls like one out of an `m` box) |
| `A` | rat (waits until you come near, then chases you; hops up onto or drops down one block, including a cardboard box, but stops at higher drops and one-block gaps; it crosses a smaller gap; one drawn with nothing below it floats there until it wakes, then falls) |
| `h` | red egg (refills hearts; hangs where you draw it) |
| `z` | blue egg (speed boost; hangs where you draw it) |
| `k` | rotten egg (looks like a red egg; a rat hatches when you come near) |
| `V` | pocket watch (stops enemies and the timers; hangs where you draw it) |
| `B` | box (breaks when bumped from below) |
| `M` | mystery box (hatches an egg: red refills hearts, blue is speed, green is an extra life, or sometimes a rat) |
| `m` | magic bean box (pushes out a bean) |
| `b` | coin brick (looks like a box; gives one coin, then darkens and stays) |
| `?` | hidden coin brick (unseen and passable until hit from below; then gives a coin and stays) |
| `q` `o` `i` | mystery box holding a coin, golden egg or infinity egg |
| `e` `r` `u` `n` | mystery box holding a green, red, blue or rotten egg |
| `p` `t` | mystery box holding a cardboard box or tennis ball |
| `W` | mystery box holding a pocket watch (stops enemies and the timers as long as a blue egg lasts) |
| `P` | cardboard box (push, carry and throw; stuns enemies) |
| `T` | tennis ball (like the cardboard box, but kills enemies other than gorillas) |
| `0`-`9` | bean spot: a vine from here leads to that sublevel |

Symbols are case-sensitive: `G` and `g` are different gorillas. Anything not in
the table stops the build with an error.

```
...BMB..........
..S...XXX.g...GN
XXXXXXXXXXXX..XX
```

## How the symbols are read

- **Ground:** every `X` is a solid grass tile, wherever it is on the map; the
  game draws exactly what you draw. A column with no `X` is a gap you fall
  through. Use `H` under the grass to draw dirt (it is only decoration, so
  you can't stand on it; the grass row is the floor).
- **Yellow grass:** `Y` works like grass for enemies and things that fall on
  it. You only stand on it from above, as on a `U` block, and crouching drops
  you through it. It stays yellow in sublevels.
- **Enemies (`f` too), start, nest, `k`, `P` and `T`:** these drop from where you draw them onto the first
  solid tile or box below, so draw them on or above their floor. They need ground under
  them (not a pit).
- **Boxes:** a box is a full block: you and enemies can stand and walk on it,
  and the start, nests and enemies can be placed on top. Bumping it from below
  knocks off any enemy on it.
- **Breaking bricks:** a plain brick also breaks when you crawl into its side
  while on the ground. Walking or running into it does not, and mystery and bean
  boxes never break this way.
- **Coin bricks:** bump a `b` from below, or crawl into its side, and a coin
  pops out of the top for you to touch. The brick turns dark and never breaks.
- **Box height:** a box fills exactly one cell. The bird is 2 tiles tall, so a box in
  the row 3 above the ground (two empty rows under it) can be walked under and
  bumped by jumping. Directly above the ground it is a crate you walk into.
- **Direction blocks:** one-way blocks. They stop you only when you move against
  the arrow, and you pass through the other three ways. Rats run through them
  sideways whichever way they point; other enemies cannot pass
  them. One that touches an `X` (beside, above or below), or touches another
  grassy direction block, is drawn grassy.
- **Dirt:** only the cells you mark with `H` are drawn, so fill in every cell
  you want. Coins, eggs, enemies, the start and nest, cardboard boxes and tennis
  balls keep the background behind them by group: all the ones touching each
  other are judged together, and get it if more of the cells around the outside
  of the group are `H` than open air (solid blocks count neither way). One with
  `H` on two opposite sides always keeps it. An `H` directly under an `X` is drawn shaded, and so are the edges
  and corners of an `H` that border open sky.
- **Golden eggs in the nest:** each golden egg you have collected on the
  level shows up sitting in the goal nest. Infinity eggs don't. One saved from an earlier finish
  is silver in the level and already shows as collected at the top.
- **Coins and green eggs:** touch one to take it. Coins are counted on screen
  with no total. A green egg gives an extra life. Coins come back when the area
  is loaded again; golden, infinity and green eggs already collected do not.
- **Height:** up to 32 rows. The screen shows 15 rows, so taller maps scroll up
  and down to follow the bird; shorter ones sit at the bottom.

## Wood, chains, locks and keys

- **Wood** is solid ground. Each piece faces along whichever line of wood
  through it is longer (flat when they are equal), and pieces facing the same
  way side by side are drawn as one thick beam with a lightly speckled middle.
- **Chains** lie on wood.
- A **lock** is a solid block of its own beside chained wood. Its shackle turns
  to reach onto that wood (above first, then below, left, right), and the
  chains run through it.
- **Keys** can be placed with `y`, or held by a MagiCcoon placed with `K`: its
  key drops once it is dead and no other MagiCcoon is left on screen.
- Touch a key to take it; it rides on your back. Then touch a lock block: the
  lock, the chains joined to it and the wood under those chains disappear. Bare
  wood stays. One key opens one lock.
- A thrown or sliding cardboard box or tennis ball that hits a key sends it
  sliding.
- An awake rat that sees a loose key (nearby, level with it or one block up or down,
  with nothing two blocks high between) runs to it and carries it off instead of chasing
  you. With the key it chases you again; kill it to get the key back.
- Keys go with you into sublevels, and are lost when you die. Locks and
  MagiCcoons come back when the level restarts.

## The cosmic owl

The owl flies figure eights, swoops low across the arena (duck under it or jump
it), shakes and then dives at you, and teleports in above you. Often it drops a
shower: two or three red gorillas, rats, glow frogs, foxes and MagiCcoons
(at most seven around at once), two pickups (coins, red, blue or green eggs, pocket watches) and a
tennis ball or cardboard box.

- **Five hits kill it**, each a stomp or a thrown cardboard box or tennis ball.
  After a hit it flickers for 5 seconds, when it cannot be hurt and cannot
  hurt you, and it speeds up.
- A pocket watch stops time for only 5 seconds here, and hitting the owl starts
  it again.
- After a dive it sits dazed for a moment: it cannot hurt you then.
- When it dies it drops an egg. Taking it finishes the level, so a level with
  the owl needs no nest (one that can be reached would skip the fight).

It flies through blocks, so give it open air: its arena reaches to the first
solid tiles left and right of the `Q`. `level5.txt` is its arena: keep it
last, and number new levels before it.

## MagiCcoon blasts and bricks

The rings fly through everything, but now and then one passing through a plain
brick (`B`) turns it into a coin, a green, red or blue egg, a pocket watch, a
gorilla or red gorilla, a fox, a cardboard box or a tennis ball. At most six
extra of each sort (eggs and coins counted together) can be around at once.

## Magic beans, vines and sublevels

- Bump an `m` box and a bean pops out. It falls if nothing is under it, and
  falls through direction blocks as the bird would: only `U` holds it up.
- Walk into the bean and a vine grows up to the top of the level, through any
  blocks. Next to it, press jump to grab on, hold jump to climb, press crouch to
  climb down, and press left or right to step off.
- Touch the bean while crouched to carry it on your back. You move as normal
  while carrying it, can climb vines with it, and take it with you into other
  areas. Hold crouch for a second to set it down one block ahead.
- A bean that falls down a pit drops out of the sky again in the same column.
- Climbing off the top of the screen takes you to a sublevel.

**Safe pits:** a number on the **lowest row** of a map is a safe pit, with no
ground under it. A bird that drops through it off the screen goes to that
sublevel instead of dying (to sublevel `0` if there is no such one). Put
several side by side for a wider pit. Falling out of that sublevel drops you
back into the main level beside the pit, on the side you came from.

The screen breaks up into blocks and back again whenever you go between the main
level and a sublevel.

**Sublevels** go in the same file, under the main map. A line holding only one
digit starts that sublevel:

```
(the main map)
0
(sublevel 0)
1
(sublevel 1)
```

**Which sublevel a vine leads to** (the same rules in the main map and in
sublevels):

- A number on the **top line** of a map: any bean in that column.
- A number **anywhere else**: only a bean sitting in that exact cell (the empty
  cell just above the floor). It wins over a top-line number.
- Otherwise, sublevel `0`. A number with no sublevel of its own also goes to
  `0`, and with no sublevel `0` the vine leads nowhere.

In a sublevel, `X` is drawn as cloud instead of grass and `H` as cloud
background instead of dirt, and every direction block is the white one. They
all behave the same.

**Inside a sublevel:** `S` is where you arrive (without one you drop in from the
sky). A nest is optional and completes the main level. Falling off the bottom is
safe and drops you back into the main level from the sky above the vine you left
it by, even if you went on through more sublevels. Losing
all hearts costs a life and restarts the main level. The level needs at least one
nest in its main map or a sublevel.

## Cardboard boxes and tennis balls

- Walk or run into one and it slides away.
- Both fall when nothing is under them. You can stand on a cardboard box that is
  sitting still, and boxes (or a ball) can rest on top of it. Draw `P`s above
  each other for a ready-made stack, or set one down against another to put it
  on top (up to three high).
- Touch it while crouched to pick it up. You carry one thing at a time (a box,
  a ball or a bean), and it goes with you into other areas.
- To use it, hold crouch and let go: after a short hold (0.3 s) it is thrown the
  way you face; after a long one (1.5 s, you hear a beep) it is set down one
  block ahead. A quick press still just crouches or stands.
- When the hold is long enough to set it down, the bird moves it from its back
  to its front.
- A tennis ball flies faster than a cardboard box.
- A thrown cardboard box knocks an enemy back and stuns it for about 2 seconds.
  A stunned enemy can't hurt you. A thrown tennis ball kills it, except a
  gorilla or red gorilla: it blocks the ball, which bounces off.
- A thrown tennis ball flies through any direction block, sideways or upward,
  whichever way it points; one still holds it up if it comes down on it.
- Standing right against a direction block, you throw through it, whichever way
  it points, as long as there is room on the other side.
- A thrown box or ball collects the eggs and coins it touches for you. A rotten
  egg it hits cracks open instead.
- A tennis ball that hits a cardboard box in a stack knocks that box out of it,
  the way the ball was going. The knocked box slides through direction blocks.
- A tennis ball also pushes along a single cardboard box that is sitting still.
- Gorillas stack too: draw them above each other. The bottom one walks and
  carries the rest.
- A thrown cardboard box knocks a gorilla off whatever it is standing on,
  stunned, the way the box was going; any gorillas on it drop. With a block
  right above its head, it is shoved one block along instead.
- Cardboard boxes, keys and gorillas fit in a space one block wide or high. One
  with its middle over a one-block hole drops in (a gorilla only if the hole has
  a floor).
- Every direction block holds them up, whichever way its arrow points.
- One that falls down a pit is gone until the level restarts.

## What the player can do

- Jump about 5 tiles high; a 5-tile step is tight. Use ledges for anything
  taller.
- Clear a pit of about 4 tiles with a normal jump, and up to about 7 tiles with
  a running jump (double-tap left or right and keep holding, or hold it for a
  second). The checker warns
  about pits wider than 7.
- Stand on a nest to finish the level.

## Limits

Everything is set by your maps; there are no fixed counts for gorillas, boxes,
foxes, nests or golden eggs. More enemies on one level cost a little speed, so keep it reasonable.
