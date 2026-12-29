#pragma once

#include <math.h>
#include <stdint.h>

// The world of Flashy Road, with no drawing or hardware in it.
//
// The world is rows ("lanes") of COLS tiles that go on for ever: grass with
// trees and rocks, roads, rivers to cross on logs, and railway lines. Row
// numbers only grow. Positions across are in tiles, times are in frames.
namespace road {

constexpr int COLS = 16;
constexpr int ROWS_SEEN = 17;  // rows that can be seen ahead
constexpr int LANES = 32;      // rows kept, more than can be seen at once
constexpr int START_ROW = 2;
constexpr int START_COL = 7;
constexpr int SAFE_ROWS = 5;  // plain grass at the start
constexpr uint8_t HOP_FRAMES = 4;
constexpr float FOLLOW_ROWS = 3.0f;  // rows kept below the hopper

// A train is announced, then crosses.
constexpr uint32_t WARN_FRAMES = 36;
constexpr float TRAIN_SPEED = 1.0f;
constexpr float TRAIN_LENGTH = 20.0f;
constexpr uint32_t PASS_FRAMES =
    static_cast<uint32_t>((COLS + TRAIN_LENGTH) / TRAIN_SPEED);

enum class Kind : uint8_t { Grass, Road, River, Rail };
enum class Move : uint8_t { None, Forward, Back, Left, Right };
enum class Death : uint8_t { None, Car, Train, Water, Swept, Hawk };

// Things that happened in a step, as bits.
constexpr uint8_t HOPPED = 1, GOT_EGG = 2, DIED = 4;

struct Lane {
  Kind kind;
  int8_t dir;  // +1 to the right, -1 to the left
  uint8_t count;    // cars or logs going round
  float length;     // of each, in tiles
  float spacing;    // from one to the next
  float speed;      // tiles a frame
  float offset;     // how far round they have gone
  uint16_t blocked;  // grass: a bit for each tree or rock
  uint16_t rocks;    // which of those are rocks
  int8_t egg;        // the column of a golden egg, or -1
  uint16_t period;   // rail: frames from one train to the next
  uint16_t phase;
};

struct Game {
  Lane lanes[LANES];
  int32_t built;  // rows made so far
  uint32_t random;
  uint32_t tick;
  Kind band;       // the kind of rows being made
  uint8_t left;    // how many more of them
  int8_t path;     // a column of the grass that is always open
  int8_t lastDir;

  float x;  // the hopper's left edge
  int32_t row;
  float fromX;  // where the hop in progress began
  int32_t fromRow;
  uint8_t hop;  // frames of it still to go
  Move facing;
  Move queued;  // pressed in mid hop

  float camera;  // the row at the bottom of the screen
  int32_t furthest;
  uint16_t eggs;
  bool started;  // the screen creeps once the first hop is made
  Death death;
};

inline uint32_t roll(Game& g, uint32_t limit) {
  g.random ^= g.random << 13;
  g.random ^= g.random >> 17;
  g.random ^= g.random << 5;
  return g.random % limit;
}

inline Lane& laneAt(Game& g, int32_t row) { return g.lanes[row % LANES]; }
inline const Lane& laneAt(const Game& g, int32_t row) {
  return g.lanes[row % LANES];
}

inline uint32_t score(const Game& g) { return g.furthest - START_ROW; }

// The left edge of car or log `i`; it may be off either side of the screen.
inline float itemLeft(const Lane& lane, uint8_t i) {
  const float span = lane.count * lane.spacing;
  return fmodf(lane.offset + i * lane.spacing, span) - lane.length;
}

// Frames into the rail's cycle: the train is crossing below PASS_FRAMES.
inline uint32_t railTime(const Lane& lane, uint32_t tick) {
  return (tick + lane.phase) % lane.period;
}
inline bool trainThere(const Lane& lane, uint32_t tick) {
  return railTime(lane, tick) < PASS_FRAMES;
}
inline bool trainComing(const Lane& lane, uint32_t tick) {
  return trainThere(lane, tick) ||
         railTime(lane, tick) >= lane.period - WARN_FRAMES;
}
inline float trainLeft(const Lane& lane, uint32_t tick) {
  const float gone = railTime(lane, tick) * TRAIN_SPEED;
  return lane.dir > 0 ? gone - TRAIN_LENGTH : COLS - gone;
}

inline void buildRow(Game& g) {
  const int32_t row = g.built++;
  Lane& lane = laneAt(g, row);
  lane = {};
  lane.egg = -1;

  if (row < SAFE_ROWS) {
    lane.kind = Kind::Grass;
    // A hedge behind the start, so the first hops have a shape to them.
    if (row == 0) lane.blocked = 0xFFFF & ~(1u << START_COL);
    return;
  }

  if (g.left == 0) {
    Kind next;
    do {
      const uint32_t pick = roll(g, 100);
      next = pick < 28   ? Kind::Grass
             : pick < 63 ? Kind::Road
             : pick < 87 ? Kind::River
                         : Kind::Rail;
    } while (next == g.band);
    g.band = next;
    const uint32_t harder = row / 40 < 2 ? row / 40 : 2;
    g.left = next == Kind::Grass  ? 1 + roll(g, 2)
             : next == Kind::Road ? 1 + roll(g, 2 + harder)
             : next == Kind::River ? 1 + roll(g, 2 + harder / 2)
                                   : 1;
  }
  --g.left;
  lane.kind = g.band;

  // 0 at the start, up to 1 by row 200.
  const float hard = row < 200 ? row / 200.0f : 1.0f;
  if (lane.kind == Kind::Grass) {
    for (int col = 0; col < COLS; ++col) {
      if (roll(g, 100) < 22) lane.blocked |= 1u << col;
      if (roll(g, 100) < 30) lane.rocks |= 1u << col;
    }
    // Keep a way through: open from the path's last column to its new one.
    int next = g.path + static_cast<int>(roll(g, 5)) - 2;
    next = next < 1 ? 1 : next > COLS - 2 ? COLS - 2 : next;
    const int low = next < g.path ? next : g.path;
    const int high = next < g.path ? g.path : next;
    for (int col = low; col <= high; ++col) lane.blocked &= ~(1u << col);
    g.path = next;
  } else if (lane.kind == Kind::Road) {
    lane.dir = roll(g, 2) ? 1 : -1;
    const bool truck = roll(g, 100) < 25;
    lane.length = truck ? 3.0f : 1.6f;
    lane.spacing = lane.length + 4.0f - 1.5f * hard + roll(g, 40) / 10.0f;
    lane.speed = 0.035f + roll(g, 30) / 1000.0f + 0.03f * hard;
    if (truck) lane.speed *= 0.8f;
  } else if (lane.kind == Kind::River) {
    // Rivers side by side run opposite ways, so their logs always meet.
    const bool afterRiver = laneAt(g, row - 1).kind == Kind::River;
    lane.dir = afterRiver ? -g.lastDir : (roll(g, 2) ? 1 : -1);
    lane.length = 2.0f + roll(g, hard < 0.5f ? 3 : 2);
    lane.spacing = lane.length + 1.8f + roll(g, 20) / 10.0f;
    lane.speed = 0.022f + roll(g, 18) / 1000.0f + 0.015f * hard;
  } else {
    lane.dir = roll(g, 2) ? 1 : -1;
    lane.period = 170 + roll(g, 150);
    lane.phase = roll(g, lane.period);
  }

  if (lane.kind == Kind::Road || lane.kind == Kind::River) {
    g.lastDir = lane.dir;
    lane.count = static_cast<uint8_t>(
                     ceilf((COLS + lane.length) / lane.spacing)) +
                 1;
    lane.offset = roll(g, 1000) / 1000.0f * lane.count * lane.spacing;
  }

  if ((lane.kind == Kind::Grass || lane.kind == Kind::Road) &&
      roll(g, 100) < 14) {
    const int col = 1 + roll(g, COLS - 2);
    if ((lane.blocked >> col & 1) == 0) lane.egg = col;
  }
}

// Make rows until everything on the screen, and a little more, exists.
inline void extend(Game& g) {
  while (g.built < static_cast<int32_t>(g.camera) + ROWS_SEEN + 2) buildRow(g);
}

inline void reset(Game& g, uint32_t seed) {
  g = {};
  g.random = seed != 0 ? seed : 1;
  g.band = Kind::Grass;
  g.path = START_COL;
  g.x = g.fromX = START_COL;
  g.row = g.fromRow = g.furthest = START_ROW;
  g.facing = Move::Forward;
  extend(g);
}

inline bool blockedAt(const Game& g, int32_t row, int col) {
  const Lane& lane = laneAt(g, row);
  return lane.kind == Kind::Grass && (lane.blocked >> col & 1) != 0;
}

// True if a log is under a hopper standing with its left edge at x.
inline bool onLog(const Lane& lane, float x) {
  const float middle = x + 0.5f;
  for (uint8_t i = 0; i < lane.count; ++i) {
    const float left = itemLeft(lane, i);
    if (middle >= left - 0.15f && middle <= left + lane.length + 0.15f) {
      return true;
    }
  }
  return false;
}

// Start a hop, unless a tree, a rock or the edge is in the way.
inline bool tryHop(Game& g, Move move) {
  g.facing = move;
  int32_t row = g.row;
  float x = g.x;
  if (move == Move::Forward) ++row;
  if (move == Move::Back) --row;
  if (move == Move::Left) x -= 1;
  if (move == Move::Right) x += 1;
  if (row < 0 || row + 0.5f < g.camera) return false;
  // Only on the water can the hopper stand between columns.
  if (laneAt(g, row).kind != Kind::River) {
    x = floorf(x + 0.5f);
    if (x < 0 || x > COLS - 1 || blockedAt(g, row, static_cast<int>(x))) {
      return false;
    }
  }
  g.fromRow = g.row;
  g.fromX = g.x;
  g.row = row;
  g.x = x;
  g.hop = HOP_FRAMES;
  g.started = true;
  return true;
}

// One frame. `move` is a button pressed since the last one.
inline uint8_t step(Game& g, Move move) {
  ++g.tick;
  for (int32_t row = g.built - LANES; row < g.built; ++row) {
    if (row < 0) continue;
    Lane& lane = laneAt(g, row);
    if (lane.count == 0) continue;
    const float span = lane.count * lane.spacing;
    lane.offset = fmodf(lane.offset + lane.dir * lane.speed + span, span);
  }
  if (g.death != Death::None) return 0;

  uint8_t events = 0;
  // The water carries whoever has landed on it.
  if (g.hop == 0 && laneAt(g, g.row).kind == Kind::River) {
    const Lane& lane = laneAt(g, g.row);
    g.x += lane.dir * lane.speed;
  }
  if (g.hop > 0) --g.hop;

  if (move != Move::None) g.queued = move;
  if (g.hop == 0 && g.queued != Move::None) {
    // Landing comes first: a hop may not skip over the water.
    const Lane& here = laneAt(g, g.row);
    if (here.kind != Kind::River || onLog(here, g.x)) {
      if (tryHop(g, g.queued)) events |= HOPPED;
      g.queued = Move::None;
    }
  }

  // Halfway through a hop the hopper has arrived.
  const bool arrived = g.hop <= HOP_FRAMES / 2;
  const int32_t row = arrived ? g.row : g.fromRow;
  const float x = arrived ? g.x : g.fromX;
  Lane& lane = laneAt(g, row);
  if (arrived && g.row > g.furthest) g.furthest = g.row;
  if (arrived && lane.egg >= 0 && static_cast<int>(floorf(x + 0.5f)) == lane.egg) {
    lane.egg = -1;
    ++g.eggs;
    events |= GOT_EGG;
  }

  if (lane.kind == Kind::Road) {
    for (uint8_t i = 0; i < lane.count; ++i) {
      const float left = itemLeft(lane, i);
      if (x + 0.8f > left && x + 0.2f < left + lane.length) {
        g.death = Death::Car;
      }
    }
  } else if (lane.kind == Kind::Rail && trainThere(lane, g.tick)) {
    const float left = trainLeft(lane, g.tick);
    if (x + 0.8f > left && x + 0.2f < left + TRAIN_LENGTH) {
      g.death = Death::Train;
    }
  } else if (lane.kind == Kind::River && g.hop == 0) {
    if (!onLog(lane, g.x)) {
      g.death = Death::Water;
    } else if (g.x < -0.5f || g.x > COLS - 0.5f) {
      g.death = Death::Swept;
    }
  }

  // The screen follows the hopper up, and creeps on if it waits.
  if (g.started) {
    const uint32_t far = score(g) < 150 ? score(g) : 150;
    g.camera += 0.007f + far * 0.00006f;
  }
  const float wanted = g.row - FOLLOW_ROWS;
  if (wanted > g.camera) g.camera += (wanted - g.camera) * 0.15f;
  if (g.death == Death::None && g.row + 0.5f < g.camera) g.death = Death::Hawk;
  extend(g);

  if (g.death != Death::None) events |= DIED;
  return events;
}

}  // namespace road
