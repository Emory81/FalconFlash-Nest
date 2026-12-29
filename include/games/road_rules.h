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
constexpr uint16_t FREEZE_FRAMES = 100;  // how long the watch stops time
constexpr float FOLLOW_ROWS = 3.0f;  // rows kept below the hopper

// A train is announced, then crosses.
constexpr uint32_t WARN_FRAMES = 36;
constexpr float TRAIN_SPEED = 1.0f;
constexpr float TRAIN_LENGTH = 20.0f;
constexpr uint32_t PASS_FRAMES =
    static_cast<uint32_t>((COLS + TRAIN_LENGTH) / TRAIN_SPEED);

enum class Kind : uint8_t { Grass, Road, River, Rail };
enum class Move : uint8_t { None, Forward, Back, Left, Right };
enum class Death : uint8_t { None, Car, Train, Water, Swept, Hawk, Foe };
// The enemies of the grass. A gorilla stands guard and a red gorilla patrols,
// and both only shove; a fox pounces, a glow frog hops about and a MagiCcoon throws magic.
enum class Foe : uint8_t { None, Gorilla, RedGorilla, Fox, Frog, Mage };
constexpr int32_t FOE_ROW = 12;  // none nearer the start than this

// Things that happened in a step, as bits.
constexpr uint8_t HOPPED = 1, GOT_EGG = 2, DIED = 4, GOT_WATCH = 8, SHOVED = 16;
constexpr int SHOVE_TILES = 6;         // how far a gorilla flings the hopper
constexpr uint8_t FLING_FRAMES = 14;   // in the air
constexpr uint8_t STUN_FRAMES = 20;    // no hopping until a little after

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
  int8_t watch;      // the column of a pocket watch, or -1
  Foe foe;           // grass: the enemy in the row
  int8_t home;       // the leftmost column it goes to
  uint16_t period;   // rail: frames from one train to the next
  uint16_t phase;
};

struct Game {
  Lane lanes[LANES];
  int32_t built;  // rows made so far
  uint32_t random;
  uint32_t tick;
  uint32_t clock;   // the world's time, which the watch stops
  uint16_t freeze;  // frames it stays stopped
  Kind band;       // the kind of rows being made
  uint8_t left;    // how many more of them
  int8_t path;     // a column of the grass that is always open
  int8_t lastDir;

  float x;  // the hopper's left edge
  int32_t row;
  float fromX;  // where the hop in progress began
  int32_t fromRow;
  uint8_t hop;  // frames of it still to go
  uint8_t span;  // and how many it takes in all
  Move facing;
  Move queued;  // pressed in mid hop
  uint8_t stun;  // frames left reeling from a shove

  float camera;  // the row at the bottom of the screen
  int32_t furthest;
  uint16_t eggs;
  bool started;  // the screen creeps once the first hop is made
  Death death;
  Foe killer;  // which enemy, when death is Foe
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

// How much of the hop or fling in progress is still to come, 1 down to 0.
inline float toGo(const Game& g) {
  return g.hop > 0 ? static_cast<float>(g.hop) / g.span : 0.0f;
}
inline bool flying(const Game& g) { return g.hop > 0 && g.span > HOP_FRAMES; }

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

// Where a row's enemy is at a moment.
struct FoePose {
  float x;     // its left edge
  float lift;  // off the ground, mid leap
  int8_t dir;  // the way it is heading
};

inline FoePose foePose(const Lane& lane, uint32_t clock) {
  const uint32_t t = clock + lane.phase;
  FoePose pose = {static_cast<float>(lane.home), 0, 1};
  if (lane.foe == Foe::RedGorilla) {  // three tiles along and back
    const float gone = fmodf(t * 0.025f, 6.0f);
    pose.x += gone < 3 ? gone : 6 - gone;
    pose.dir = gone < 3 ? 1 : -1;
  } else if (lane.foe == Foe::Fox) {  // waits, then leaps two tiles
    const uint32_t k = t % 100;
    float along = k < 50 ? 0.0f : 1.0f;
    if ((k >= 38 && k < 50) || k >= 88) {
      const float part = (k % 50 - 38) / 12.0f;
      along = k < 50 ? part : 1 - part;
      pose.lift = sinf(part * 3.14159f) * 0.5f;
    }
    pose.x += 2 * along;
    pose.dir = k >= 38 && k < 88 ? 1 : -1;
  } else if (lane.foe == Foe::Frog) {  // a tile at a time, and back
    static const int8_t SPOTS[] = {0, 1, 2, 1};
    const uint32_t n = t / 40 % 4, k = t % 40;
    pose.x += SPOTS[n];
    if (k >= 30) {
      const float part = (k - 30) / 10.0f;
      pose.x += (SPOTS[(n + 1) % 4] - SPOTS[n]) * part;
      pose.lift = sinf(part * 3.14159f) * 0.5f;
    }
  } else if (lane.foe == Foe::Mage) {  // faces the longer side of the row
    pose.dir = lane.home < COLS / 2 ? 1 : -1;
  }
  return pose;
}

// A MagiCcoon gathers its magic, then throws it along the row.
constexpr uint32_t CAST_FRAMES = 110, CHARGE_FRAMES = 30;
constexpr float SPELL_SPEED = 0.16f;

inline bool charging(const Lane& lane, uint32_t clock) {
  return (clock + lane.phase) % CAST_FRAMES < CHARGE_FRAMES;
}

// True, with its left edge in `x`, while a spell is in flight.
inline bool spellAt(const Lane& lane, uint32_t clock, float& x) {
  if (lane.foe != Foe::Mage || charging(lane, clock)) return false;
  const uint32_t flown = (clock + lane.phase) % CAST_FRAMES - CHARGE_FRAMES;
  x = lane.home + foePose(lane, clock).dir * (0.6f + flown * SPELL_SPEED);
  return x > -1 && x < COLS;
}

// Put an enemy in some grass rows. `low` to `high` is the way through, which
// an enemy that never moves must leave open.
inline void placeFoe(Game& g, Lane& lane, int low, int high) {
  if (roll(g, 100) >= 45) return;
  const uint32_t pick = roll(g, 100);
  const Foe foe = pick < 28   ? Foe::Gorilla
                  : pick < 48 ? Foe::RedGorilla
                  : pick < 68 ? Foe::Fox
                  : pick < 86 ? Foe::Frog
                              : Foe::Mage;
  const int reach = foe == Foe::RedGorilla                  ? 3
                    : foe == Foe::Fox || foe == Foe::Frog ? 2
                                                            : 0;
  const int home = 1 + roll(g, COLS - 2 - reach);
  if (reach == 0 && home >= low && home <= high) return;
  lane.foe = foe;
  lane.home = home;
  lane.phase = roll(g, 1000);
  for (int col = home; col <= home + reach; ++col) {
    lane.blocked &= ~(1u << col);
  }
}

inline void buildRow(Game& g) {
  const int32_t row = g.built++;
  Lane& lane = laneAt(g, row);
  lane = {};
  lane.egg = -1;
  lane.watch = -1;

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
    if (row >= FOE_ROW) placeFoe(g, lane, low, high);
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
    const bool taken = lane.foe != Foe::None && col == lane.home;
    if ((lane.blocked >> col & 1) == 0 && !taken) lane.egg = col;
  }

  // Much rarer than eggs.
  if ((lane.kind == Kind::Grass || lane.kind == Kind::Road) &&
      roll(g, 100) < 4) {
    const int col = 1 + roll(g, COLS - 2);
    const bool taken = lane.foe != Foe::None && col == lane.home;
    if ((lane.blocked >> col & 1) == 0 && col != lane.egg && !taken) {
      lane.watch = col;
    }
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
  g.hop = g.span = HOP_FRAMES;
  g.started = true;
  return true;
}

inline bool isGorilla(Foe foe) {
  return foe == Foe::Gorilla || foe == Foe::RedGorilla;
}

// Fling the hopper through the air, `first` way if it can land there, or else
// back or to a side, as far as SHOVE_TILES. Traffic and water where it comes
// down are as dangerous as ever.
inline void shove(Game& g, Move first) {
  const Move ways[] = {first, Move::Back, Move::Left, Move::Right};
  g.queued = Move::None;
  g.stun = STUN_FRAMES;
  g.hop = 0;
  for (const Move way : ways) {
    for (int far = SHOVE_TILES; far > 0; --far) {
      int32_t row = g.row;
      float x = g.x;
      if (way == Move::Forward) row += far;
      if (way == Move::Back) row -= far;
      if (way == Move::Left) x -= far;
      if (way == Move::Right) x += far;
      // Rows ahead of those made, and ones long gone, cannot be landed on.
      if (row < 0 || row >= g.built || row < g.built - LANES) continue;
      if (laneAt(g, row).kind != Kind::River) x = floorf(x + 0.5f);
      if (x < 0 || x > COLS - 1) continue;
      if (blockedAt(g, row, static_cast<int>(x + 0.5f))) continue;
      g.fromRow = g.row;
      g.fromX = g.x;
      g.row = row;
      g.x = x;
      g.hop = g.span = FLING_FRAMES;
      return;
    }
  }
}

inline Move opposite(Move move) {
  return move == Move::Forward ? Move::Back
         : move == Move::Back  ? Move::Forward
         : move == Move::Left  ? Move::Right
                               : Move::Left;
}

// One frame. `move` is a button pressed since the last one.
inline uint8_t step(Game& g, Move move) {
  ++g.tick;
  // While time is stopped nothing moves but the hopper.
  const bool frozen = g.freeze > 0;
  if (frozen) {
    --g.freeze;
  } else {
    ++g.clock;
  }
  for (int32_t row = g.built - LANES; !frozen && row < g.built; ++row) {
    if (row < 0) continue;
    Lane& lane = laneAt(g, row);
    if (lane.count == 0) continue;
    const float span = lane.count * lane.spacing;
    lane.offset = fmodf(lane.offset + lane.dir * lane.speed + span, span);
  }
  if (g.death != Death::None) return 0;

  uint8_t events = 0;
  // The water carries whoever has landed on it.
  if (!frozen && g.hop == 0 && laneAt(g, g.row).kind == Kind::River) {
    const Lane& lane = laneAt(g, g.row);
    g.x += lane.dir * lane.speed;
  }
  if (g.hop > 0) --g.hop;

  if (g.stun > 0) {
    --g.stun;
  } else if (move != Move::None) {
    g.queued = move;
  }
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
  if (flying(g)) {
    // Nothing is reached or picked up in mid air.
  } else if (arrived && g.row > g.furthest) g.furthest = g.row;
  if (arrived && !flying(g) && lane.egg >= 0 && static_cast<int>(floorf(x + 0.5f)) == lane.egg) {
    lane.egg = -1;
    ++g.eggs;
    events |= GOT_EGG;
  }
  if (arrived && !flying(g) && lane.watch >= 0 &&
      static_cast<int>(floorf(x + 0.5f)) == lane.watch) {
    lane.watch = -1;
    g.freeze = FREEZE_FRAMES;
    events |= GOT_WATCH;
  }

  if (flying(g)) {
    // Over everything until it lands.
  } else if (lane.kind == Kind::Road) {
    for (uint8_t i = 0; i < lane.count; ++i) {
      const float left = itemLeft(lane, i);
      if (x + 0.8f > left && x + 0.2f < left + lane.length) {
        g.death = Death::Car;
      }
    }
  } else if (lane.kind == Kind::Grass && isGorilla(lane.foe)) {
    const FoePose pose = foePose(lane, g.clock);
    // Not again while still flying from the last one.
    if (g.stun == 0 && fabsf(x - pose.x) < 0.65f) {
      // Bounced back off its own hop, or else swept along by the gorilla.
      const bool hopped = g.hop > 0;
      // From the tile it has reached, not the one it left.
      shove(g, hopped ? opposite(g.facing)
                      : pose.dir > 0 ? Move::Right : Move::Left);
      events |= SHOVED;
    }
  } else if (lane.kind == Kind::Grass && lane.foe != Foe::None) {
    float spell;
    if (fabsf(x - foePose(lane, g.clock).x) < 0.65f ||
        (spellAt(lane, g.clock, spell) && fabsf(x - spell) < 0.55f)) {
      g.death = Death::Foe;
      g.killer = lane.foe;
    }
  } else if (lane.kind == Kind::Rail && trainThere(lane, g.clock)) {
    const float left = trainLeft(lane, g.clock);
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
  if (g.started && !frozen) {
    const uint32_t far = score(g) < 150 ? score(g) : 150;
    g.camera += 0.007f + far * 0.00006f;
  }
  const float wanted = g.row - FOLLOW_ROWS;
  // It also goes back after a hopper flung behind it.
  if (wanted > g.camera || (g.stun > 0 && wanted >= 0)) {
    g.camera += (wanted - g.camera) * 0.15f;
  }
  if (g.death == Death::None && g.stun == 0 && g.row + 0.5f < g.camera) {
    g.death = Death::Hawk;
  }
  extend(g);

  if (g.death != Death::None) events |= DIED;
  return events;
}

}  // namespace road
