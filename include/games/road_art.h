#pragma once

#include <math.h>
#include <stdint.h>

#include "games/road_rules.h"

// Flashy Road's pictures: a 3D world of boxes seen from above and behind. The
// display is a template parameter so the same drawing works on the screen, in
// a sprite, or on a computer for a preview.
//
// In the world, x is tiles across, y is tiles up and z is rows away from the
// row at the bottom of the screen. The camera looks level with its horizon far
// above the screen, so a box's near face is a plain rectangle and only its top
// and one side need slanted edges.
namespace road {

constexpr int W = 320;
constexpr int H = 240;
constexpr float FOCAL = 495.0f;
constexpr float CAMERA_BACK = 16.5f;  // rows behind the bottom one
constexpr float CAMERA_UP = 16.0f;
constexpr float HORIZON = -248.0f;  // screen y
constexpr uint16_t CLEAR_PIXEL = 0xF81F;
constexpr uint8_t DEATH_FRAMES = 30;

struct Art {
  const uint16_t* egg;  // may be null
  int eggWide, eggHigh;
  const uint16_t* watch;  // may be null
  int watchWide, watchHigh;
};

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// The colors of a box's faces: lit from above.
struct Tone {
  uint16_t top, front, side;
};

struct View {
  float cx;      // the x in the middle of the screen
  float camera;  // the row at z = 0
};

inline float scaleAt(float z) { return FOCAL / (z + CAMERA_BACK); }
inline int screenX(const View& v, float x, float z) {
  return static_cast<int>(floorf(W / 2 + (x - v.cx) * scaleAt(z) + 0.5f));
}
inline int screenY(float y, float z) {
  return static_cast<int>(
      floorf(HORIZON + (CAMERA_UP - y) * scaleAt(z) + 0.5f));
}

// A level four-sided patch at height y.
template <typename D>
void flat(D& d, const View& v, float x0, float x1, float z0, float z1, float y,
          uint16_t color) {
  const int top = screenY(y, z1), bottom = screenY(y, z0);
  const int farLeft = screenX(v, x0, z1), farRight = screenX(v, x1, z1);
  const int left = screenX(v, x0, z0), right = screenX(v, x1, z0);
  const int rows = bottom - top;
  for (int i = 0; i < rows; ++i) {
    const int line = top + i;
    if (line < 0 || line >= H) continue;
    const int from = farLeft + (left - farLeft) * i / rows;
    const int to = farRight + (right - farRight) * i / rows;
    if (to > from) d.drawFastHLine(from, line, to - from, color);
  }
}

// An upright patch facing the camera.
template <typename D>
void facing(D& d, const View& v, float x0, float x1, float y0, float y1,
            float z, uint16_t color) {
  const int left = screenX(v, x0, z), right = screenX(v, x1, z);
  const int top = screenY(y1, z), bottom = screenY(y0, z);
  if (right <= 0 || left >= W || bottom <= 0 || top >= H) return;
  d.fillRect(left, top, right - left, bottom - top, color);
}

template <typename D>
void box(D& d, const View& v, float x0, float x1, float y0, float y1, float z0,
         float z1, const Tone& tone) {
  if (screenX(v, x1, z0) < 0 && screenX(v, x1, z1) < 0) return;
  if (screenX(v, x0, z0) >= W && screenX(v, x0, z1) >= W) return;
  // Only the side turned toward the middle of the screen shows.
  if (x1 < v.cx || x0 > v.cx) {
    const float x = x1 < v.cx ? x1 : x0;
    const int nx = screenX(v, x, z0), fx = screenX(v, x, z1);
    const int nb = screenY(y0, z0), nt = screenY(y1, z0);
    const int fb = screenY(y0, z1), ft = screenY(y1, z1);
    d.fillTriangle(nx, nb, nx, nt, fx, ft, tone.side);
    d.fillTriangle(nx, nb, fx, ft, fx, fb, tone.side);
  }
  facing(d, v, x0, x1, y0, y1, z0, tone.front);
  flat(d, v, x0, x1, z0, z1, y1, tone.top);
}

inline uint32_t scatter(int32_t row, int i) {
  return static_cast<uint32_t>(row * 31 + i + 101) * 2654435761UL;
}

template <typename D>
void drawGround(D& d, const View& v, const Game& g, int32_t row) {
  const Lane& lane = laneAt(g, row);
  const float z = row - v.camera;
  const int top = screenY(0, z + 1), bottom = screenY(0, z);
  if (bottom <= 0 || top >= H) return;
  // The playing field, and the darker land or water beyond its edges.
  uint16_t inside, outside;
  if (lane.kind == Kind::Grass) {
    inside = row & 1 ? rgb(109, 182, 0) : rgb(146, 219, 0);
    outside = row & 1 ? rgb(73, 109, 0) : rgb(73, 146, 0);
  } else if (lane.kind == Kind::Road) {
    inside = rgb(73, 73, 85);
    outside = rgb(36, 36, 85);
  } else if (lane.kind == Kind::River) {
    inside = rgb(36, 146, 255);
    outside = rgb(36, 109, 170);
  } else {
    inside = rgb(146, 109, 85);
    outside = rgb(109, 73, 85);
  }
  d.fillRect(0, top, W, bottom - top, inside);
  if (screenX(v, 0, z) > 0) flat(d, v, -12, 0, z, z + 1, 0, outside);
  if (screenX(v, COLS, z) < W) {
    flat(d, v, COLS, COLS + 12, z, z + 1, 0, outside);
  }

  const bool roadBelow = row > 0 && laneAt(g, row - 1).kind == Kind::Road;
  const bool waterBelow = row > 0 && laneAt(g, row - 1).kind == Kind::River;
  if (lane.kind == Kind::Grass) {
    for (int i = 0; i < 5; ++i) {  // tufts, in fixed places
      const uint32_t seed = scatter(row, i);
      const float x = (seed >> 8) % 1600 / 100.0f;
      const float at = z + 0.15f + (seed >> 20) % 60 / 100.0f;
      flat(d, v, x, x + 0.18f, at, at + 0.12f, 0,
           row & 1 ? rgb(146, 219, 0) : rgb(182, 255, 85));
    }
    // The bank drops to the road or water in front of it.
    if (roadBelow || waterBelow) {
      d.fillRect(0, screenY(0, z), W, screenY(-0.18f, z) - screenY(0, z),
                 rgb(109, 73, 0));
    }
  } else if (lane.kind == Kind::Road) {
    if (roadBelow) {
      for (int i = -2; i < 10; ++i) {
        flat(d, v, i * 2.0f, i * 2.0f + 0.9f, z - 0.04f, z + 0.06f, 0,
             rgb(219, 219, 170));
      }
    } else {
      flat(d, v, -12, COLS + 12, z, z + 0.1f, 0, rgb(182, 182, 170));
    }
  } else if (lane.kind == Kind::River) {
    // Ripples that move with the current.
    const float drift = g.clock * lane.speed * 0.5f * lane.dir;
    for (int i = 0; i < 5; ++i) {
      float x = fmodf(i * 4.3f + row * 1.9f + drift, 22.0f);
      if (x < 0) x += 22.0f;
      const float at = z + 0.15f + (i * 3 % 7) * 0.1f;
      flat(d, v, x - 3, x - 2.3f, at, at + 0.08f, 0, rgb(146, 219, 255));
    }
  } else {
    for (int i = -3; i < 24; ++i) {
      flat(d, v, i * 0.8f, i * 0.8f + 0.35f, z + 0.1f, z + 0.9f, 0,
           rgb(73, 36, 0));
    }
    flat(d, v, -12, COLS + 12, z + 0.25f, z + 0.34f, 0.05f,
         rgb(219, 219, 255));
    flat(d, v, -12, COLS + 12, z + 0.66f, z + 0.75f, 0.05f,
         rgb(219, 219, 255));
  }
}

template <typename D>
void drawTree(D& d, const View& v, float x, float z, bool tall) {
  flat(d, v, x + 0.2f, x + 1.0f, z + 0.05f, z + 0.6f, 0, rgb(73, 109, 0));
  box(d, v, x + 0.36f, x + 0.64f, 0, 0.3f, z + 0.36f, z + 0.64f,
      {rgb(146, 73, 0), rgb(109, 36, 0), rgb(73, 36, 0)});
  const Tone leaves = {rgb(73, 182, 0), rgb(36, 146, 0), rgb(0, 109, 0)};
  box(d, v, x + 0.12f, x + 0.88f, 0.3f, 0.8f, z + 0.15f, z + 0.85f, leaves);
  if (tall) {
    box(d, v, x + 0.24f, x + 0.76f, 0.8f, 1.2f, z + 0.28f, z + 0.72f, leaves);
  }
}

template <typename D>
void drawRock(D& d, const View& v, float x, float z) {
  flat(d, v, x + 0.25f, x + 0.98f, z + 0.1f, z + 0.6f, 0, rgb(73, 109, 0));
  box(d, v, x + 0.15f, x + 0.85f, 0, 0.4f, z + 0.2f, z + 0.8f,
      {rgb(219, 219, 255), rgb(146, 146, 170), rgb(109, 109, 85)});
}

template <typename D>
void drawCar(D& d, const View& v, const Lane& lane, int32_t row, uint8_t i,
             float x, float z) {
  static const Tone PAINT[] = {
      {rgb(255, 73, 85), rgb(219, 36, 0), rgb(146, 0, 0)},
      {rgb(255, 255, 85), rgb(255, 182, 0), rgb(182, 109, 0)},
      {rgb(219, 146, 255), rgb(146, 73, 255), rgb(109, 36, 170)},
      {rgb(255, 182, 85), rgb(255, 109, 0), rgb(182, 73, 0)},
      {rgb(146, 255, 255), rgb(0, 182, 255), rgb(0, 109, 170)},
      {rgb(255, 182, 170), rgb(255, 73, 170), rgb(182, 36, 85)},
  };
  const Tone& paint = PAINT[(row * 3 + i) % 6];
  const Tone glass = {paint.top, rgb(182, 255, 255), rgb(73, 109, 170)};
  const Tone black = {rgb(36, 36, 85), rgb(0, 0, 0), rgb(0, 0, 0)};
  const float end = x + lane.length;
  const bool right = lane.dir > 0;
  flat(d, v, x + 0.15f, end + 0.15f, z + 0.05f, z + 0.6f, 0, rgb(36, 36, 0));
  // Wheels, the pair nearer the edge first.
  const float wheels[2] = {x + 0.15f, end - 0.45f};
  const int far = x + lane.length / 2 < v.cx ? 0 : 1;
  for (int k = 0; k < 2; ++k) {
    const float at = wheels[k == 0 ? far : 1 - far];
    box(d, v, at, at + 0.3f, 0, 0.22f, z + 0.16f, z + 0.84f, black);
  }
  if (lane.length > 2) {  // a truck: a white load and a painted cab
    const float cab = right ? end - 0.8f : x;
    const float load = right ? x : x + 0.9f;
    const Tone white = {rgb(255, 255, 255), rgb(219, 219, 255),
                        rgb(146, 146, 170)};
    const auto drawLoad = [&]() {
      box(d, v, load, load + lane.length - 0.9f, 0.2f, 1.0f, z + 0.15f,
          z + 0.85f, white);
    };
    const auto drawCab = [&]() {
      box(d, v, cab, cab + 0.8f, 0.14f, 0.55f, z + 0.18f, z + 0.82f, paint);
      box(d, v, cab + 0.1f, cab + 0.7f, 0.55f, 0.82f, z + 0.2f, z + 0.8f,
          glass);
    };
    // Whichever is further from the middle goes first.
    if (fabsf(cab + 0.4f - v.cx) >
        fabsf(load + (lane.length - 0.9f) / 2 - v.cx)) {
      drawCab();
      drawLoad();
    } else {
      drawLoad();
      drawCab();
    }
  } else {
    box(d, v, x, end, 0.14f, 0.44f, z + 0.18f, z + 0.82f, paint);
    const float back = right ? 0.25f : 0.45f;
    box(d, v, x + back, x + back + 0.9f, 0.44f, 0.74f, z + 0.24f, z + 0.76f,
        glass);
    box(d, v, x + back - 0.02f, x + back + 0.92f, 0.74f, 0.82f, z + 0.22f,
        z + 0.78f, paint);
  }
  // Headlight at the front, tail light behind.
  const float head = right ? end - 0.14f : x;
  const float tail = right ? x : end - 0.14f;
  facing(d, v, head, head + 0.14f, 0.24f, 0.36f, z + 0.18f,
         rgb(255, 255, 170));
  facing(d, v, tail, tail + 0.14f, 0.24f, 0.36f, z + 0.18f, rgb(255, 0, 0));
}

template <typename D>
void drawLog(D& d, const View& v, float x, float length, float z) {
  box(d, v, x, x + length, 0, 0.22f, z + 0.14f, z + 0.86f,
      {rgb(182, 109, 0), rgb(146, 73, 0), rgb(219, 182, 85)});
  flat(d, v, x + 0.25f, x + length - 0.35f, z + 0.35f, z + 0.43f, 0.22f,
       rgb(109, 36, 0));
  flat(d, v, x + 0.5f, x + length - 0.2f, z + 0.62f, z + 0.7f, 0.22f,
       rgb(219, 146, 85));
}

template <typename D>
void drawSignal(D& d, const View& v, const Lane& lane, uint32_t tick, float z) {
  const bool coming = trainComing(lane, tick);
  const bool lit = coming && (tick / 5 & 1) == 0;
  const Tone post = {rgb(73, 73, 85), rgb(36, 36, 0), rgb(0, 0, 0)};
  // Two, so that one is on the screen wherever the view is.
  for (const float x : {4.4f, 11.4f}) {
    box(d, v, x, x + 0.14f, 0, 0.8f, z + 0.88f, z + 0.98f, post);
    box(d, v, x - 0.25f, x + 0.4f, 0.8f, 1.2f, z + 0.88f, z + 0.98f, post);
    facing(d, v, x - 0.18f, x + 0.04f, 0.9f, 1.12f, z + 0.88f,
           lit ? rgb(255, 0, 0) : rgb(109, 0, 0));
    facing(d, v, x + 0.12f, x + 0.34f, 0.9f, 1.12f, z + 0.88f,
           coming && !lit ? rgb(255, 0, 0) : rgb(109, 0, 0));
  }
}

template <typename D>
void drawTrain(D& d, const View& v, const Lane& lane, uint32_t tick, float z) {
  const float left = trainLeft(lane, tick);
  const float car = TRAIN_LENGTH / 5;
  for (int k = 0; k < 5; ++k) {
    // Left of the middle from the left, then the rest from the right.
    const int split = static_cast<int>((v.cx - left) / car);
    const int before = split < 0 ? 0 : split > 5 ? 5 : split;
    const int i = k < before ? k : 4 - (k - before);
    const float x = left + i * car + 0.05f, end = x + car - 0.1f;
    const Tone black = {rgb(36, 36, 85), rgb(0, 0, 0), rgb(0, 0, 0)};
    box(d, v, x + 0.3f, x + 1.1f, 0, 0.18f, z + 0.2f, z + 0.8f, black);
    box(d, v, end - 1.1f, end - 0.3f, 0, 0.18f, z + 0.2f, z + 0.8f, black);
    box(d, v, x, end, 0.18f, 1.05f, z + 0.12f, z + 0.88f,
        {rgb(255, 255, 255), rgb(219, 219, 255), rgb(146, 146, 170)});
    facing(d, v, x, end, 0.32f, 0.5f, z + 0.12f, rgb(255, 36, 0));
    for (float at = x + 0.3f; at + 0.5f < end; at += 0.9f) {
      facing(d, v, at, at + 0.5f, 0.6f, 0.9f, z + 0.12f, rgb(36, 73, 170));
    }
  }
}

// An egg or a watch standing on the spot, turned to the camera. A plain
// shape of the `plain` color stands in for a missing picture.
template <typename D>
void drawPickup(D& d, const View& v, const uint16_t* art, int artWide,
                int artHigh, uint16_t plain, float x, float z, uint32_t tick) {
  flat(d, v, x + 0.25f, x + 0.75f, z + 0.3f, z + 0.65f, 0, rgb(73, 73, 0));
  const float bob = (tick / 8 & 1) ? 0.1f : 0.16f;
  const int bottom = screenY(bob, z + 0.5f);
  const int high = static_cast<int>(0.62f * scaleAt(z + 0.5f));
  const int middle = screenX(v, x + 0.5f, z + 0.5f);
  if (high < 2) return;
  if (art == nullptr || artHigh <= 0) {
    d.fillRoundRect(middle - high / 3, bottom - high, high * 2 / 3, high,
                    high / 3, plain);
    return;
  }
  const int wide = high * artWide / artHigh;
  for (int dy = 0; dy < high; ++dy) {
    for (int dx = 0; dx < wide; ++dx) {
      const uint16_t color =
          art[dy * artHigh / high * artWide + dx * artWide / wide];
      if (color != CLEAR_PIXEL) {
        d.drawPixel(middle - wide / 2 + dx, bottom - high + dy, color);
      }
    }
  }
}

// A creature built of boxes. u is to its right and f is ahead of it, and
// lower layers are drawn first.
struct Part {
  float u0, u1, f0, f1, y0, y1;
  uint8_t layer;
  const Tone* tone;
};

// Draw a creature around (x, z), `up` off the ground, looking `way`.
template <typename D, int PARTS>
void drawModel(D& d, const View& v, const Part (&parts)[PARTS], float x,
               float up, float z, Move way, float size, bool mirror = false) {
  const float fx = way == Move::Left ? -1 : way == Move::Right ? 1 : 0;
  const float fz = way == Move::Forward || way == Move::None ? 1
                   : way == Move::Back                       ? -1
                                                             : 0;
  struct Placed {
    float x0, x1, z0, z1;
    uint8_t part;
  } placed[PARTS];
  for (int i = 0; i < PARTS; ++i) {
    const Part& p = parts[i];
    const float u0 = mirror ? -p.u1 : p.u0, u1 = mirror ? -p.u0 : p.u1;
    // The creature's right is (fz, -fx).
    const float ax = size * (u0 * fz + p.f0 * fx);
    const float bx = size * (u1 * fz + p.f1 * fx);
    const float az = size * (p.f0 * fz - u0 * fx);
    const float bz = size * (p.f1 * fz - u1 * fx);
    placed[i] = {x + fminf(ax, bx), x + fmaxf(ax, bx), z + fminf(az, bz),
                 z + fmaxf(az, bz), static_cast<uint8_t>(i)};
  }
  // Low layers first, and in each the far parts before the near ones.
  const auto before = [&](const Placed& a, const Placed& b) {
    if (parts[a.part].layer != parts[b.part].layer) {
      return parts[a.part].layer < parts[b.part].layer;
    }
    return a.z0 > b.z0 + 0.001f;
  };
  for (int i = 1; i < PARTS; ++i) {
    const Placed next = placed[i];
    int at = i;
    for (; at > 0 && before(next, placed[at - 1]); --at) {
      placed[at] = placed[at - 1];
    }
    placed[at] = next;
  }
  for (const Placed& p : placed) {
    const Part& part = parts[p.part];
    box(d, v, p.x0, p.x1, up + size * part.y0, up + size * part.y1, p.z0, p.z1,
        *part.tone);
  }
}

// The falcon, built of boxes around (x, z), `up` off the ground, looking the
// way it last tried to hop.
template <typename D>
void drawBird(D& d, const View& v, float x, float up, float z, Move way) {
  const Tone brown = {rgb(182, 109, 85), rgb(146, 73, 0), rgb(109, 36, 0)};
  const Tone dark = {rgb(109, 73, 0), rgb(73, 36, 0), rgb(36, 36, 0)};
  const Tone cream = {rgb(255, 255, 170), rgb(255, 219, 170),
                      rgb(219, 182, 85)};
  const Tone gold = {rgb(255, 255, 0), rgb(255, 182, 0), rgb(219, 109, 0)};
  const Tone blue = {rgb(73, 182, 255), rgb(36, 109, 255), rgb(0, 73, 170)};
  const Tone navy = {rgb(36, 73, 170), rgb(0, 36, 85), rgb(0, 0, 85)};
  const Tone shades = {rgb(36, 36, 85), rgb(0, 0, 0), rgb(0, 0, 0)};
  const Part parts[] = {
      {-0.18f, -0.06f, -0.04f, 0.16f, 0.0f, 0.14f, 0, &gold},    // feet
      {0.06f, 0.18f, -0.04f, 0.16f, 0.0f, 0.14f, 0, &gold},
      {-0.25f, 0.25f, -0.26f, 0.24f, 0.12f, 0.56f, 1, &brown},   // body
      {-0.19f, 0.19f, 0.24f, 0.29f, 0.14f, 0.5f, 1, &cream},     // chest
      {-0.15f, 0.15f, -0.4f, -0.26f, 0.28f, 0.46f, 1, &dark},    // tail
      {-0.17f, 0.17f, -0.48f, -0.4f, 0.28f, 0.46f, 1, &cream},
      {-0.42f, -0.25f, -0.2f, 0.14f, 0.22f, 0.48f, 1, &dark},     // wings
      {0.25f, 0.42f, -0.2f, 0.14f, 0.22f, 0.48f, 1, &dark},
      {-0.21f, 0.21f, -0.1f, 0.3f, 0.56f, 0.94f, 2, &blue},      // head
      {-0.12f, 0.12f, -0.06f, 0.22f, 0.94f, 1.02f, 2, &navy},    // cap
      {-0.22f, 0.22f, 0.2f, 0.32f, 0.72f, 0.86f, 2, &shades},
      {-0.08f, 0.08f, 0.3f, 0.48f, 0.6f, 0.72f, 2, &gold},       // beak
  };
  drawModel(d, v, parts, x, up, z, way, 1.25f);  // big enough to pick out
}

// Both gorillas: only the eyes differ.
template <typename D>
void drawGorilla(D& d, const View& v, float x, float up, float z, bool red) {
  static const Tone fur = {rgb(73, 73, 85), rgb(36, 36, 85), rgb(0, 0, 0)};
  static const Tone grey = {rgb(182, 182, 170), rgb(109, 109, 85),
                            rgb(73, 73, 85)};
  static const Tone pale = {rgb(219, 219, 255), rgb(182, 182, 170),
                            rgb(109, 109, 85)};
  static const Tone white = {rgb(255, 255, 255), rgb(255, 255, 255),
                             rgb(182, 182, 170)};
  static const Tone glare = {rgb(255, 73, 0), rgb(255, 0, 0), rgb(146, 0, 0)};
  static const Tone black = {rgb(0, 0, 0), rgb(0, 0, 0), rgb(0, 0, 0)};
  const Tone* const eye = red ? &glare : &white;
  const Part parts[] = {
      {-0.3f, -0.08f, -0.1f, 0.22f, 0.0f, 0.1f, 0, &fur},    // feet
      {0.08f, 0.3f, -0.1f, 0.22f, 0.0f, 0.1f, 0, &fur},
      {-0.3f, 0.3f, -0.2f, 0.18f, 0.1f, 0.52f, 1, &fur},     // body
      {-0.2f, 0.2f, 0.18f, 0.22f, 0.18f, 0.44f, 2, &grey},   // chest
      {-0.46f, -0.3f, -0.1f, 0.22f, 0.02f, 0.46f, 2, &fur},  // arms
      {0.3f, 0.46f, -0.1f, 0.22f, 0.02f, 0.46f, 2, &fur},
      {-0.3f, 0.3f, -0.16f, 0.2f, 0.52f, 1.0f, 3, &fur},     // head
      {-0.42f, -0.3f, -0.04f, 0.1f, 0.72f, 0.98f, 3, &pale},  // ears
      {0.3f, 0.42f, -0.04f, 0.1f, 0.72f, 0.98f, 3, &pale},
      {-0.22f, 0.22f, 0.2f, 0.28f, 0.56f, 0.72f, 4, &pale},  // muzzle
      {-0.2f, -0.03f, 0.2f, 0.23f, 0.76f, 0.92f, 4, eye},
      {0.03f, 0.2f, 0.2f, 0.23f, 0.76f, 0.92f, 4, eye},
      {-0.14f, -0.07f, 0.23f, 0.25f, 0.8f, 0.87f, 5, &black},
      {0.07f, 0.14f, 0.23f, 0.25f, 0.8f, 0.87f, 5, &black},
  };
  drawModel(d, v, parts, x, up, z, Move::Back, 1.0f);
}

// Its big tail trails behind it.
template <typename D>
void drawFox(D& d, const View& v, float x, float up, float z, int8_t dir) {
  static const Tone orange = {rgb(255, 109, 0), rgb(255, 73, 0),
                              rgb(182, 36, 0)};
  static const Tone cream = {rgb(255, 255, 255), rgb(255, 219, 170),
                             rgb(219, 182, 170)};
  static const Tone black = {rgb(36, 36, 0), rgb(0, 0, 0), rgb(0, 0, 0)};
  static const Tone white = {rgb(255, 255, 255), rgb(255, 255, 255),
                             rgb(219, 219, 255)};
  // Facing the camera, its right (u above 0) is on the screen's left.
  const Part parts[] = {
      {-0.14f, -0.04f, 0.0f, 0.12f, 0.0f, 0.22f, 0, &black},  // legs
      {0.14f, 0.24f, 0.0f, 0.12f, 0.0f, 0.22f, 0, &black},
      {-0.2f, 0.26f, -0.16f, 0.12f, 0.2f, 0.48f, 1, &orange},  // body
      {-0.5f, -0.2f, -0.2f, 0.06f, 0.14f, 0.44f, 2, &cream},   // tail
      {-0.48f, -0.18f, -0.2f, 0.06f, 0.44f, 0.66f, 2, &orange},
      {-0.04f, 0.4f, 0.06f, 0.32f, 0.38f, 0.74f, 3, &orange},  // head
      {-0.01f, 0.1f, 0.14f, 0.22f, 0.74f, 0.96f, 3, &orange},  // ears
      {0.26f, 0.37f, 0.14f, 0.22f, 0.74f, 0.96f, 3, &orange},
      {0.02f, 0.34f, 0.32f, 0.36f, 0.4f, 0.54f, 4, &cream},  // cheeks
      {0.03f, 0.13f, 0.32f, 0.35f, 0.57f, 0.68f, 4, &white},
      {0.23f, 0.33f, 0.32f, 0.35f, 0.57f, 0.68f, 4, &white},
      {0.04f, 0.09f, 0.35f, 0.37f, 0.57f, 0.65f, 5, &black},
      {0.27f, 0.32f, 0.35f, 0.37f, 0.57f, 0.65f, 5, &black},
      {0.13f, 0.23f, 0.36f, 0.42f, 0.45f, 0.53f, 5, &black},  // nose
  };
  drawModel(d, v, parts, x, up, z, Move::Back, 1.05f, dir < 0);
}

template <typename D>
void drawFrog(D& d, const View& v, float x, float up, float z) {
  static const Tone olive = {rgb(182, 146, 0), rgb(109, 109, 0),
                             rgb(73, 73, 0)};
  static const Tone belly = {rgb(255, 219, 0), rgb(219, 182, 0),
                             rgb(182, 146, 0)};
  static const Tone glow = {rgb(255, 255, 85), rgb(255, 219, 85),
                            rgb(219, 182, 0)};
  static const Tone white = {rgb(255, 255, 255), rgb(255, 255, 255),
                             rgb(182, 182, 170)};
  static const Tone black = {rgb(36, 36, 0), rgb(0, 0, 0), rgb(0, 0, 0)};
  // The light it gives off, on the ground.
  flat(d, v, x - 0.55f, x + 0.55f, z - 0.4f, z + 0.35f, 0, rgb(255, 255, 85));
  const Part parts[] = {
      {-0.48f, -0.28f, -0.16f, 0.24f, 0.0f, 0.2f, 0, &glow},  // feet
      {0.28f, 0.48f, -0.16f, 0.24f, 0.0f, 0.2f, 0, &glow},
      {-0.34f, 0.34f, -0.24f, 0.2f, 0.06f, 0.56f, 1, &olive},  // body
      {-0.25f, 0.25f, 0.2f, 0.26f, 0.1f, 0.42f, 2, &belly},
      {-0.27f, -0.05f, -0.02f, 0.2f, 0.56f, 0.82f, 3, &olive},  // eyes
      {0.05f, 0.27f, -0.02f, 0.2f, 0.56f, 0.82f, 3, &olive},
      {-0.24f, -0.08f, 0.2f, 0.23f, 0.6f, 0.77f, 4, &white},
      {0.08f, 0.24f, 0.2f, 0.23f, 0.6f, 0.77f, 4, &white},
      {-0.19f, -0.12f, 0.23f, 0.25f, 0.63f, 0.72f, 5, &black},
      {0.12f, 0.19f, 0.23f, 0.25f, 0.63f, 0.72f, 5, &black},
  };
  drawModel(d, v, parts, x, up, z, Move::Back, 1.0f);
}

// `side` is where it holds its staff out to; the tip flashes before a spell.
template <typename D>
void drawMage(D& d, const View& v, float x, float z, int8_t side, bool flash) {
  static const Tone robe = {rgb(73, 36, 255), rgb(36, 0, 170),
                            rgb(36, 0, 85)};
  static const Tone hat = {rgb(146, 109, 255), rgb(73, 36, 255),
                           rgb(36, 0, 170)};
  static const Tone grey = {rgb(219, 219, 255), rgb(146, 146, 170),
                            rgb(73, 73, 85)};
  static const Tone black = {rgb(36, 36, 0), rgb(0, 0, 0), rgb(0, 0, 0)};
  static const Tone cyan = {rgb(0, 255, 170), rgb(0, 255, 170),
                            rgb(0, 182, 170)};
  static const Tone pink = {rgb(255, 109, 170), rgb(255, 73, 170),
                            rgb(182, 36, 85)};
  static const Tone gold = {rgb(255, 219, 0), rgb(182, 182, 0),
                            rgb(109, 109, 0)};
  static const Tone red = {rgb(255, 73, 0), rgb(255, 0, 0), rgb(146, 0, 0)};
  static const Tone white = {rgb(255, 255, 255), rgb(255, 255, 170),
                             rgb(255, 219, 0)};
  const Part parts[] = {
      {-0.32f, 0.32f, -0.2f, 0.2f, 0.0f, 0.22f, 0, &robe},
      {-0.25f, 0.25f, -0.16f, 0.16f, 0.22f, 0.46f, 1, &robe},
      {-0.04f, 0.04f, 0.16f, 0.2f, 0.2f, 0.42f, 2, &gold},      // clasp
      {-0.27f, 0.27f, -0.14f, 0.18f, 0.46f, 0.84f, 2, &grey},   // head
      {-0.24f, 0.24f, 0.18f, 0.21f, 0.62f, 0.76f, 3, &black},   // mask
      {-0.18f, -0.07f, 0.21f, 0.23f, 0.65f, 0.74f, 4, &cyan},
      {0.07f, 0.18f, 0.21f, 0.23f, 0.65f, 0.74f, 4, &cyan},
      {-0.06f, 0.06f, 0.18f, 0.26f, 0.52f, 0.6f, 4, &pink},     // nose
      {-0.34f, 0.34f, -0.18f, 0.2f, 0.84f, 0.9f, 5, &hat},      // brim
      {-0.2f, 0.2f, -0.12f, 0.14f, 0.9f, 1.12f, 6, &hat},
      {-0.11f, 0.11f, -0.08f, 0.08f, 1.12f, 1.32f, 7, &robe},
  };
  drawModel(d, v, parts, x, 0, z, Move::Back, 1.0f);
  const float at = x + side * 0.46f;
  box(d, v, at - 0.04f, at + 0.04f, 0.1f, 0.9f, z - 0.2f, z - 0.12f, gold);
  box(d, v, at - 0.1f, at + 0.1f, 0.9f, 1.1f, z - 0.24f, z - 0.08f,
      flash ? white : red);
}

// The enemy of a grass row, at depth z.
template <typename D>
void drawFoe(D& d, const View& v, const Lane& lane, uint32_t clock, float z) {
  const FoePose pose = foePose(lane, clock);
  const float x = pose.x + 0.5f, at = z + 0.5f;
  flat(d, v, x - 0.3f, x + 0.45f, at - 0.3f, at + 0.2f, 0, rgb(73, 109, 0));
  switch (lane.foe) {
    case Foe::Gorilla:
    case Foe::RedGorilla: {
      const bool red = lane.foe == Foe::RedGorilla;
      const float bob = red && (clock / 6 & 1) ? 0.06f : 0.0f;
      drawGorilla(d, v, x, bob, at, red);
      break;
    }
    case Foe::Fox:
      drawFox(d, v, x, pose.lift, at, pose.dir);
      break;
    case Foe::Frog:
      drawFrog(d, v, x, pose.lift, at);
      break;
    case Foe::Mage:
      drawMage(d, v, x, at, pose.dir,
               charging(lane, clock) && (clock / 3 & 1));
      break;
    default:
      break;
  }
}

// How high the ground, or the log, is in a row.
inline float floorOf(const Game& g, int32_t row) {
  return laneAt(g, row).kind == Kind::River ? 0.22f : 0.0f;
}

// `since` counts the frames since the hopper died.
template <typename D>
void drawHopper(D& d, const View& v, const Game& g, uint8_t since) {
  const float part = static_cast<float>(g.hop) / HOP_FRAMES;  // still to go
  const float x = g.x + (g.fromX - g.x) * part + 0.5f;
  const float z = g.row + (g.fromRow - g.row) * part - v.camera + 0.5f;
  if (g.death == Death::Water) {  // rings spreading where it went in
    for (int i = 0; i < 8; ++i) {
      const float angle = i * 0.7854f;
      const float reach = 0.2f + since * 0.02f;
      const float px = x + cosf(angle) * reach;
      const float pz = z + sinf(angle) * reach * 0.7f;
      const float high = since < 12 ? (12 - since) * 0.04f : 0.04f;
      box(d, v, px - 0.07f, px + 0.07f, 0, high, pz - 0.07f, pz + 0.07f,
          {rgb(255, 255, 255), rgb(182, 255, 255), rgb(146, 219, 255)});
    }
    return;
  }
  if (g.death == Death::Car || g.death == Death::Train ||
      g.death == Death::Foe) {  // flat, and feathers
    box(d, v, x - 0.45f, x + 0.45f, 0, 0.08f, z - 0.3f, z + 0.3f,
        {rgb(182, 109, 85), rgb(146, 73, 0), rgb(109, 36, 0)});
    for (int i = 0; i < 7; ++i) {
      const float angle = i * 0.9f;
      const float reach = 0.3f + since * 0.025f;
      const float px = x + cosf(angle) * reach;
      const float pz = z + sinf(angle) * reach * 0.6f;
      const float high = fmaxf(0.02f, since * (30 - since) * 0.004f);
      flat(d, v, px - 0.08f, px + 0.08f, pz - 0.08f, pz + 0.08f, high,
           i & 1 ? rgb(255, 219, 170) : rgb(182, 73, 0));
    }
    return;
  }
  if (g.death == Death::Hawk) {  // carried off by a hawk
    const float rise = since * 0.3f;
    drawBird(d, v, x, rise, z, g.facing);
    const int hx = screenX(v, x, z);
    const int hy = screenY(rise + 1.3f, z);
    const int flap = since / 3 & 1 ? 8 : -8;
    d.fillTriangle(hx - 40, hy - flap, hx, hy - 4, hx, hy + 8, rgb(73, 36, 0));
    d.fillTriangle(hx + 40, hy - flap, hx, hy - 4, hx, hy + 8, rgb(73, 36, 0));
    d.fillCircle(hx, hy, 9, rgb(109, 36, 0));
    return;
  }
  const float ground =
      floorOf(g, g.row) + (floorOf(g, g.fromRow) - floorOf(g, g.row)) * part;
  flat(d, v, x - 0.25f, x + 0.4f, z - 0.3f, z + 0.2f, ground,
       rgb(36, 36, 0));
  drawBird(d, v, x, ground + sinf(part * 3.14159f) * 0.45f, z, g.facing);
}

// Where the view is: it follows the hopper across, but not right to the edges.
inline View viewOf(const Game& g) {
  const float x =
      g.x + (g.fromX - g.x) * (static_cast<float>(g.hop) / HOP_FRAMES) + 0.5f;
  return {x < 5.5f ? 5.5f : x > COLS - 5.5f ? COLS - 5.5f : x, g.camera};
}

// The cars or logs of a row, those furthest from the middle first.
template <typename Draw>
void eachItem(const View& v, const Lane& lane, const Draw& draw) {
  uint8_t order[16];
  float away[16];
  uint8_t shown = 0;
  for (uint8_t i = 0; i < lane.count && shown < 16; ++i) {
    const float d = fabsf(itemLeft(lane, i) + lane.length / 2 - v.cx);
    int at = shown++;
    for (; at > 0 && away[at - 1] < d; --at) {
      away[at] = away[at - 1];
      order[at] = order[at - 1];
    }
    away[at] = d;
    order[at] = i;
  }
  for (uint8_t k = 0; k < shown; ++k) draw(order[k]);
}

// Everything but the words.
template <typename D>
void drawWorld(D& d, const Game& g, const Art& art, uint8_t since) {
  const View v = viewOf(g);
  const int32_t bottom = static_cast<int32_t>(g.camera);
  const int32_t first = bottom > 0 ? bottom - 1 : 0;
  int32_t last = bottom + ROWS_SEEN - 1;
  if (last >= g.built) last = g.built - 1;
  d.fillRect(0, 0, W, H, rgb(0, 109, 0));
  for (int32_t row = first; row <= last; ++row) drawGround(d, v, g, row);

  // Things standing up are drawn far to near, so nearer ones overlap.
  const float shown = g.row + (g.fromRow - g.row) *
                                  (static_cast<float>(g.hop) / HOP_FRAMES);
  const int32_t hopperRow = static_cast<int32_t>(floorf(shown));
  for (int32_t row = last; row >= first; --row) {
    const Lane& lane = laneAt(g, row);
    const float z = row - g.camera;
    if (lane.kind == Kind::Grass) {
      const auto standing = [&](int col) {
        const bool beyond = col < 0 || col >= COLS;
        // In its turn among the trees, so that they overlap properly.
        if (lane.foe != Foe::None &&
            col == static_cast<int>(floorf(foePose(lane, g.clock).x + 0.5f))) {
          drawFoe(d, v, lane, g.clock, z);
        }
        const uint32_t seed = scatter(row, col + 40);
        if (beyond) {  // woods past the edges
          if ((seed >> 9) % 100 < 45) drawTree(d, v, col, z, seed >> 17 & 1);
        } else if (lane.blocked >> col & 1) {
          if (lane.rocks >> col & 1) {
            drawRock(d, v, col, z);
          } else {
            drawTree(d, v, col, z, seed >> 17 & 1);
          }
        }
      };
      // From both edges in toward the middle.
      const int middle = static_cast<int>(v.cx);
      for (int col = -3; col < middle; ++col) standing(col);
      for (int col = COLS + 2; col >= middle; --col) standing(col);
      float spell;
      if (spellAt(lane, g.clock, spell)) {
        box(d, v, spell + 0.3f, spell + 0.7f, 0.3f, 0.65f, z + 0.35f, z + 0.65f,
            {rgb(255, 219, 0), rgb(255, 0, 0), rgb(182, 0, 85)});
      }
    } else if (lane.kind == Kind::River) {
      eachItem(v, lane, [&](uint8_t i) {
        drawLog(d, v, itemLeft(lane, i), lane.length, z);
      });
    }
    if (lane.egg >= 0) {
      drawPickup(d, v, art.egg, art.eggWide, art.eggHigh, rgb(255, 219, 0),
                 lane.egg, z, g.tick);
    }
    if (lane.watch >= 0) {
      drawPickup(d, v, art.watch, art.watchWide, art.watchHigh,
                 rgb(255, 255, 255), lane.watch, z, g.tick);
    }
    if (row == hopperRow) drawHopper(d, v, g, since);
    // Traffic is drawn after the hopper: it goes over whoever it hits.
    if (lane.kind == Kind::Road) {
      eachItem(v, lane, [&](uint8_t i) {
        drawCar(d, v, lane, row, i, itemLeft(lane, i), z);
      });
    } else if (lane.kind == Kind::Rail) {
      drawSignal(d, v, lane, g.clock, z);
      if (trainThere(lane, g.clock)) drawTrain(d, v, lane, g.clock, z);
    }
  }
}

}  // namespace road
