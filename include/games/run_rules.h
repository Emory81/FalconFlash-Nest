#pragma once

#include <stdint.h>

// The tunnel of Falcon Run, with no drawing or hardware in it.
//
// The tunnel is square, four walls of five tiles each. Its 20 tiles across are
// numbered as one ring: 0-4 the floor (left to right), 5-9 the right wall,
// 10-14 the ceiling, 15-19 the left wall. Moving right counts up, so running
// into a wall is just crossing from one group of five into the next.
namespace run {

constexpr uint8_t WIDTH = 5;
constexpr uint8_t RING = WIDTH * 4;
constexpr uint16_t MAX_ROWS = 192;
constexpr uint8_t START_ROWS = 10;  // solid, to get going
constexpr uint8_t END_ROWS = 6;     // solid, up to the finish
constexpr uint32_t FULL_ROW = (1UL << RING) - 1;
// How far one jump carries, in rows, whatever the speed.
constexpr float JUMP_ROWS = 3.0f;

struct Level {
  uint32_t rows[MAX_ROWS];  // bit n set: ring tile n is there
  // The left tile of the pair that is always there in that row.
  uint8_t path[MAX_ROWS];
  uint16_t length;
};

inline uint8_t wrap(int tile) {
  return static_cast<uint8_t>((tile % RING + RING) % RING);
}

// Rows each frame.
inline float levelSpeed(uint16_t level) {
  const float speed = 0.17f + 0.007f * level;
  return speed < 0.25f ? speed : 0.25f;
}

// True if there is floor under `across` (0 up to RING) at `row`. Feet a little
// over an edge still count.
inline bool solidAt(const Level& level, uint16_t row, float across) {
  if (row >= level.length) return true;  // past the finish
  const int left = static_cast<int>(across - 0.22f + RING);
  const int right = static_cast<int>(across + 0.22f + RING);
  return (level.rows[row] >> wrap(left) & 1) != 0 ||
         (level.rows[row] >> wrap(right) & 1) != 0;
}

// The same level number always builds the same tunnel. A path two tiles wide
// is kept through every level, wandering around the walls; only gaps right
// across the tunnel interrupt it, and those are short enough to jump.
inline void buildLevel(Level& level, uint16_t number) {
  uint32_t state = 0x9E3779B9UL * (number + 1);
  const auto roll = [&state](uint32_t limit) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state % limit;
  };

  const uint32_t wanted = 56 + 8UL * number;
  level.length = wanted < MAX_ROWS ? wanted : MAX_ROWS;
  const uint32_t holes = number < 10 ? 12 + 6UL * number : 72;  // percent
  const uint32_t wander = number < 8 ? 2 + number : 10;         // percent

  int path = 2;  // the left tile of the safe pair
  int turn = 1;
  uint8_t calm = 0;     // rows before the path may move again
  uint8_t gapLeft = 0;  // rows left of a gap right across
  uint8_t sinceGap = 0;
  uint32_t holeBits = 0;
  for (uint16_t row = 0; row < level.length; ++row) {
    if (row < START_ROWS || row + END_ROWS >= level.length) {
      level.rows[row] = FULL_ROW;
      level.path[row] = wrap(path);
      holeBits = 0;
      gapLeft = 0;
      continue;
    }
    ++sinceGap;
    const uint32_t gapChance = number < 16 ? 4 + number : 20;  // percent
    if (gapLeft == 0 && sinceGap > 9 && roll(100) < gapChance &&
        row + END_ROWS + 4 < level.length) {
      gapLeft = number < 3 ? 1 : 1 + roll(2);
    }
    if (gapLeft > 0) {
      level.rows[row] = 0;
      level.path[row] = wrap(path);
      if (--gapLeft == 0) {
        sinceGap = 0;
        calm = 4;  // room to land
        holeBits = 0;
      }
      continue;
    }

    // Holes grow into patches: a tile is likelier gone if it was last row.
    uint32_t next = 0;
    for (uint8_t tile = 0; tile < RING; ++tile) {
      const bool was = (holeBits >> tile & 1) != 0;
      if (roll(100) < (was ? 35 + holes / 2 : holes / 3)) next |= 1UL << tile;
    }
    holeBits = next;
    uint32_t floor = FULL_ROW & ~holeBits;

    floor |= 1UL << wrap(path) | 1UL << wrap(path + 1);
    if (calm > 0) {
      --calm;
    } else if (roll(100) < wander * 3) {
      if (roll(4) == 0) turn = -turn;
      path += turn;
      calm = 3;
      // Both the old tiles and the new one, so the step can be made.
      floor |= 1UL << wrap(path) | 1UL << wrap(path + 1);
    }
    level.rows[row] = floor;
    level.path[row] = wrap(path);
  }
}

}  // namespace run
