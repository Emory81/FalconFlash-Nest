#pragma once

#include <stdint.h>
#include <string.h>

// The world of Lantern Leap, with no drawing or hardware in it.
//
// A level is a row of pieces. A piece is six rows of tiles, top row first,
// with the ground at the bottom:
//   .  air              =  ground           (a gap in the ground is water)
//   #  log crate        ^  bramble thorns   v  thorns hanging down
//   m  mushroom (bounces) o  firefly (press again in the air to leap off it)
//   *  spark to collect G  catch the breeze (hold to rise)  W  land again
// Positions are in 1/256ths of a pixel and time is in steps, so a run of the
// same presses always plays out the same way.
namespace lantern {

constexpr int32_t SUB = 256;
constexpr int TILE = 16;
constexpr int ROWS = 6;
constexpr int SIZE = 12;  // the lantern's hit box, square
constexpr uint32_t STEP_MS = 20;

constexpr int32_t SPEED = 640;       // across, a step
constexpr int32_t GRAVITY = 150;
constexpr int32_t JUMP = 1650;
constexpr int32_t FIREFLY = 1600;
constexpr int32_t BOUNCE = 2150;     // off a mushroom
constexpr int32_t FALL_MAX = 2000;
constexpr int32_t LIFT = 55;         // on the breeze
constexpr int32_t DRIFT_MAX = 600;
constexpr int LAND_SLACK = 5;        // pixels a corner may be caught by

// Things that happened in a step, as bits.
constexpr uint16_t JUMPED = 1, BOUNCED = 2, GOT_SPARK = 4, DIED = 8, WON = 16;

struct Piece {
  const char* rows[ROWS];
};

constexpr int LEVELS = 3;
constexpr int MAX_SPARKS = 8;  // in a level: a bit each

// ---- The pieces ----------------------------------------------------------

constexpr Piece START = {{"............",
                          "............",
                          "............",
                          "............",
                          "............",
                          "============"}};
constexpr Piece FLAT = {{"........",
                         "........",
                         "........",
                         "........",
                         "........",
                         "========"}};
constexpr Piece THORN = {{"..........",
                          "..........",
                          "..........",
                          "..........",
                          "......^...",
                          "=========="}};
constexpr Piece TWO_THORNS = {{"............",
                               "............",
                               "............",
                               "............",
                               "......^^....",
                               "============"}};
constexpr Piece CRATE = {{"............",
                          "............",
                          "............",
                          "............",
                          "......#.....",
                          "============"}};
constexpr Piece STAIRS = {{"....................",
                           "....................",
                           "....................",
                           "...........###......",
                           "......###..###......",
                           "===================="}};
constexpr Piece POND = {{"............",
                         "............",
                         "............",
                         "............",
                         "............",
                         "=====..====="}};
constexpr Piece SHELF = {{"......................",
                          "......................",
                          "..............*.......",
                          "......................",
                          "......########........",
                          "======================"}};
constexpr Piece STONES = {{"......................",
                           "......................",
                           "......................",
                           "......................",
                           "......##...##...##....",
                           "=====..............==="}};
constexpr Piece MUSHROOM = {{"..................",
                             "..........*.......",
                             "..................",
                             "...........####...",
                             "......m....####...",
                             "=================="}};
constexpr Piece SPRING_PIT = {{"................",
                               "................",
                               "........*.......",
                               "................",
                               ".....m..........",
                               "======....======"}};
constexpr Piece FIREFLY_POND = {{"................",
                                 "................",
                                 "................",
                                 "........o.......",
                                 "................",
                                 "=====......====="}};
constexpr Piece TWO_FIREFLIES = {{"......................",
                                  "......................",
                                  "...........*..........",
                                  ".......o...o..........",
                                  "......................",
                                  "=====.........========"}};
constexpr Piece THORN_ROOF = {{"....................",
                               "....................",
                               "......vvvvvvvv......",
                               "....................",
                               "....................",
                               "===================="}};
constexpr Piece THORN_CRATES = {{"..........................",
                                 "..........................",
                                 "..........................",
                                 "..........................",
                                 "......#^^...#^^...#.......",
                                 "=========================="}};
constexpr Piece TAKE_OFF = {{"..........",
                             "......G...",
                             "......G...",
                             "......G...",
                             "......G...",
                             "=========="}};
constexpr Piece BREEZE_GATES = {{"........###.............###.......",
                                 "........###.........*...###.......",
                                 "........###.......................",
                                 "..................###.............",
                                 "..................###.......###...",
                                 "==========..................======"}};
constexpr Piece BREEZE_THORNS = {{"......vvvv..............vvvv......",
                                  "..................................",
                                  "..................................",
                                  "..................................",
                                  "..............^^^^..........^^....",
                                  "=================================="}};
constexpr Piece LAND = {{"......W.........",
                         "......W.........",
                         "......W.........",
                         "......W.........",
                         "......W.........",
                         "================"}};
constexpr Piece FINISH = {{"................",
                           "................",
                           "................",
                           "................",
                           "................",
                           "================"}};

// ---- The levels ----------------------------------------------------------

constexpr const Piece* LEVEL_1[] = {
    &START,  &THORN,      &THORN,  &CRATE,    &FLAT,         &POND,
    &THORN,  &SHELF,      &THORN,  &TWO_THORNS, &STAIRS,     &FLAT,
    &MUSHROOM, &THORN,    &POND,   &CRATE,    &SPRING_PIT,   &TWO_THORNS,
    &THORN,  &FINISH};
constexpr const Piece* LEVEL_2[] = {
    &START,      &TWO_THORNS,   &STAIRS,     &FIREFLY_POND, &THORN_ROOF,
    &STONES,     &MUSHROOM,     &THORN,      &TAKE_OFF,     &BREEZE_GATES,
    &LAND,       &THORN_CRATES, &SPRING_PIT, &TWO_FIREFLIES, &TWO_THORNS,
    &SHELF,      &FINISH};
constexpr const Piece* LEVEL_3[] = {
    &START,         &THORN_CRATES, &TWO_FIREFLIES, &STONES,
    &TAKE_OFF,      &BREEZE_THORNS, &BREEZE_GATES, &LAND,
    &THORN_ROOF,    &FIREFLY_POND, &SHELF,         &THORN_CRATES,
    &MUSHROOM,      &TAKE_OFF,     &BREEZE_GATES,  &BREEZE_THORNS,
    &LAND,          &TWO_FIREFLIES, &STAIRS,       &TWO_THORNS,
    &FINISH};

struct Level {
  const char* name;
  const Piece* const* pieces;
  int count;
};

#define LANTERN_LEVEL(name, list) \
  { name, list, static_cast<int>(sizeof(list) / sizeof(list[0])) }
constexpr Level LEVEL[LEVELS] = {LANTERN_LEVEL("Mossy Path", LEVEL_1),
                                 LANTERN_LEVEL("Firefly Fen", LEVEL_2),
                                 LANTERN_LEVEL("Windy Hollow", LEVEL_3)};
#undef LANTERN_LEVEL

inline int width(const Piece& piece) {
  return static_cast<int>(strlen(piece.rows[0]));
}

inline int length(int level) {
  int total = 0;
  for (int i = 0; i < LEVEL[level].count; ++i) {
    total += width(*LEVEL[level].pieces[i]);
  }
  return total;
}

// The piece holding column `col` (-1 past either end); `local` is the column
// within it.
inline int pieceAt(int level, int col, int& local) {
  if (col < 0) return -1;
  for (int i = 0; i < LEVEL[level].count; ++i) {
    const int w = width(*LEVEL[level].pieces[i]);
    if (col < w) {
      local = col;
      return i;
    }
    col -= w;
  }
  return -1;
}

inline char tileAt(int level, int col, int row) {
  if (row < 0 || row >= ROWS) return '.';
  int local = 0;
  const int piece = pieceAt(level, col, local);
  if (piece < 0) return row == ROWS - 1 ? '=' : '.';
  return LEVEL[level].pieces[piece]->rows[row][local];
}

// Which of the level's sparks, or fireflies, is at this column: they are
// numbered left to right.
inline int countBefore(int level, int col, char what) {
  int n = 0;
  for (int c = 0; c < col; ++c) {
    for (int r = 0; r < ROWS; ++r) {
      if (tileAt(level, c, r) == what) ++n;
    }
  }
  return n;
}

struct Game {
  uint8_t level;
  int32_t x, y, vy;  // of the box's top left corner
  bool grounded;
  bool gliding;
  bool armed;     // a press not yet used
  bool dead, won;
  uint8_t sparks;    // a bit for each one collected
  int16_t lastFirefly;  // the column of the last one leapt off
};

inline void reset(Game& g, uint8_t level) {
  g = Game{};
  g.level = level;
  g.x = 2 * TILE * SUB;
  g.y = ((ROWS - 1) * TILE - SIZE) * SUB;
  g.grounded = true;
  g.lastFirefly = -1;
}

inline bool overlaps(int left, int top, int l, int t, int r, int b) {
  return left < r && left + SIZE > l && top < b && top + SIZE > t;
}

// One step. `held` is whether the button is down; `pressed` whether it has
// gone down since the last step.
inline uint16_t step(Game& g, bool held, bool pressed) {
  if (g.dead || g.won) return 0;
  uint16_t events = 0;
  if (pressed) g.armed = true;
  if (!held && !pressed) g.armed = false;

  if (g.gliding) {
    g.vy += held ? -LIFT : LIFT;
    if (g.vy > DRIFT_MAX) g.vy = DRIFT_MAX;
    if (g.vy < -DRIFT_MAX) g.vy = -DRIFT_MAX;
  } else {
    if ((held || pressed) && g.grounded) {
      g.vy = -JUMP;
      g.armed = false;
      events |= JUMPED;
    }
    g.vy += GRAVITY;
    if (g.vy > FALL_MAX) g.vy = FALL_MAX;
  }

  const int oldTop = g.y / SUB;
  g.x += SPEED;
  g.y += g.vy;
  if (g.gliding && g.y < 0) {  // the top of the breeze
    g.y = 0;
    g.vy = 0;
  }
  g.grounded = false;

  const int left = g.x / SUB;
  int top = g.y >= 0 ? g.y / SUB : -((-g.y) / SUB);
  const int first = left / TILE;
  const int last = (left + SIZE - 1) / TILE;

  // Solid tiles: land on them, or bump them from below on the breeze; any
  // other touch is a crash.
  for (int col = first; col <= last; ++col) {
    for (int row = 0; row < ROWS; ++row) {
      const char tile = tileAt(g.level, col, row);
      if (tile != '#' && tile != '=') continue;
      const int tx = col * TILE, ty = row * TILE;
      if (!overlaps(left, top, tx, ty, tx + TILE, ty + TILE)) continue;
      if (g.vy >= 0 && oldTop + SIZE <= ty + LAND_SLACK) {
        top = ty - SIZE;
        g.y = top * SUB;
        g.vy = 0;
        g.grounded = true;
      } else if (g.gliding && g.vy < 0 && oldTop >= ty + TILE - LAND_SLACK) {
        top = ty + TILE;
        g.y = top * SUB;
        g.vy = 0;
      } else {
        g.dead = true;
        return events | DIED;
      }
    }
  }

  for (int col = first - 1; col <= last + 1; ++col) {
    for (int row = 0; row < ROWS; ++row) {
      const char tile = tileAt(g.level, col, row);
      const int tx = col * TILE, ty = row * TILE;
      switch (tile) {
        case '^':
          if (overlaps(left, top, tx + 4, ty + 7, tx + 12, ty + TILE)) {
            g.dead = true;
          }
          break;
        case 'v':
          if (overlaps(left, top, tx + 4, ty, tx + 12, ty + 9)) g.dead = true;
          break;
        case 'm':
          if (!g.gliding && g.vy >= 0 &&
              overlaps(left, top, tx, ty + 9, tx + TILE, ty + TILE)) {
            g.vy = -BOUNCE;
            g.grounded = false;
            g.armed = false;
            events |= BOUNCED;
          }
          break;
        case 'o':  // a generous reach
          if (!g.gliding && g.armed && !g.grounded && g.lastFirefly != col &&
              overlaps(left, top, tx - 5, ty - 5, tx + TILE + 5,
                       ty + TILE + 5)) {
            g.vy = -FIREFLY;
            g.armed = false;
            g.lastFirefly = static_cast<int16_t>(col);
            events |= BOUNCED;
          }
          break;
        case '*':
          if (overlaps(left, top, tx, ty, tx + TILE, ty + TILE)) {
            const uint8_t bit =
                static_cast<uint8_t>(1u << countBefore(g.level, col, '*'));
            if ((g.sparks & bit) == 0) {
              g.sparks |= bit;
              events |= GOT_SPARK;
            }
          }
          break;
        default:
          break;
      }
    }
  }

  // The breeze starts and ends at a whole column, whatever the height.
  const int middle = (left + SIZE / 2) / TILE;
  for (int row = 0; row < ROWS; ++row) {
    const char tile = tileAt(g.level, middle, row);
    if (tile == 'G' && !g.gliding) {
      g.gliding = true;
      if (g.vy < -DRIFT_MAX) g.vy = -DRIFT_MAX;
    } else if (tile == 'W') {
      g.gliding = false;
    }
  }

  if (g.dead || top > ROWS * TILE + 24) {
    g.dead = true;
    return events | DIED;
  }
  if (left / TILE >= length(g.level) - 6) {
    g.won = true;
    events |= WON;
  }
  return events;
}

// How far through the level, 0 to 100.
inline uint8_t progress(const Game& g) {
  if (g.won) return 100;
  const int32_t end = (length(g.level) - 6) * TILE;
  const int32_t percent = g.x / SUB * 100 / end;
  return static_cast<uint8_t>(percent > 99 ? 99 : percent);
}

}  // namespace lantern
