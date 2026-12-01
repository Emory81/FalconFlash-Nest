#include "games/flashy_run.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cmath>
#include <cstdio>
#include <memory>

#include "audio/audio_helper.h"
#include "game_assets.h"
#include "games/run_rules.h"
#include "input/button_input.h"

// Controls (only one button can be read at a time):
//   BTN1 left, BTN4 right, BTN2 or BTN3 jump.
//   Hold BTN3 for 3 seconds to exit.
// A jump keeps the sideways movement it started with, since a direction cannot
// be held while jump is pressed.
namespace {
constexpr int16_t W = 320;
constexpr int16_t H = 240;
constexpr uint32_t FRAME_MS = 30;
constexpr uint32_t EXIT_HOLD_MS = 3000;
constexpr uint32_t EXIT_SHOW_MS = 800;

// The view down the tunnel. One unit is the width of a tile.
constexpr int16_t CENTER_X = W / 2;
constexpr int16_t CENTER_Y = 112;
constexpr float FOCAL = 114.0f;
constexpr float NEAR_Z = 1.2f;
constexpr float PLAYER_Z = 3.0f;
constexpr float HALF = run::WIDTH / 2.0f;
constexpr uint8_t FAR_ROWS = 16;  // drawn ahead of the runner

constexpr float STEP = 0.22f;          // tiles sideways each frame
constexpr float JUMP_HEIGHT = 1.25f;   // tiles
constexpr uint8_t COYOTE_FRAMES = 3;   // jump just after an edge still counts
constexpr uint8_t BUFFER_FRAMES = 5;   // and so does one just before landing
constexpr uint8_t CARRY_FRAMES = 6;    // from letting go of 1/4 to pressing jump
constexpr uint8_t FALL_FRAMES = 28;
constexpr float TURN_EASE = 0.3f;
constexpr float QUARTER = 1.5707963f;

constexpr uint16_t TRANSPARENT_PIXEL = 0xF81F;
constexpr int16_t FALCON_ART = 48;
constexpr int16_t FALCON = 40;  // drawn size

// Tile colors, one set for each level in turn, dark to bright. They are
// written as the frame buffer's own 8-bit colors: shading a color by
// arithmetic would drift in hue when cut down to 8 bits.
constexpr uint8_t SHADES = 5;
constexpr uint8_t THEMES[][SHADES] = {
    {0x49, 0x6D, 0x92, 0xB6, 0xDB},  // grey
    {0x05, 0x0A, 0x2E, 0x53, 0x77},  // blue
    {0x44, 0x64, 0x88, 0xCC, 0xF5},  // orange
    {0x08, 0x0C, 0x31, 0x55, 0x7E},  // green
    {0x41, 0x61, 0x86, 0xAB, 0xEF},  // purple
    {0x48, 0x6C, 0x90, 0xD4, 0xFD},  // yellow
};
constexpr uint8_t THEME_COUNT = sizeof(THEMES) / sizeof(THEMES[0]);

enum class State : uint8_t { Choosing, Running, Falling, Lost, Cleared };

struct Runner {
  float row;     // how far down the tunnel
  float across;  // ring tile, 0 up to run::RING
  float vx;
  float jump;  // rows into the jump, or negative when on the ground
  float fall;  // tiles below the floor
  uint8_t coyote;
  uint8_t buffered;  // frames a jump press is still wanted
  uint8_t carry;     // frames the last direction can still start a jump with
  float lastStep;
};

struct Point {
  float x, y;
};

// The best level reached is kept in flash, so it survives powering off.
uint16_t loadUnlocked() {
  Preferences preferences;
  preferences.begin("flashyrun", true);
  const uint16_t level = preferences.getUShort("level", 1);
  preferences.end();
  return level < 1 ? 1 : level;
}

void saveUnlocked(uint16_t level) {
  Preferences preferences;
  preferences.begin("flashyrun", false);
  preferences.putUShort("level", level);
  preferences.end();
}

// A point `up` tiles above ring position `across`, in the tunnel's cross
// section as seen with the view turned by `view` radians.
Point crossPoint(float across, float up, float view) {
  int face = static_cast<int>(across / run::WIDTH);
  if (face > 3) face = 3;
  if (face < 0) face = 0;
  const float x = across - face * run::WIDTH - HALF;
  const float y = HALF - up;
  const float angle = view - face * QUARTER;
  const float c = cosf(angle), s = sinf(angle);
  return {x * c - y * s, x * s + y * c};
}

int16_t screenX(float x, float z) {
  return static_cast<int16_t>(lroundf(CENTER_X + x * FOCAL / z));
}

int16_t screenY(float y, float z) {
  return static_cast<int16_t>(lroundf(CENTER_Y + y * FOCAL / z));
}

void drawStars(TFT_eSPI& d, float row) {
  for (uint16_t i = 0; i < 60; ++i) {
    // Fixed places that drift outwards as the runner goes.
    const uint32_t seed = (i + 1) * 2654435761UL;
    const float angle = (seed % 628) / 100.0f;
    const float reach = fmodf((seed >> 10) % 200 + row * 3.0f, 200.0f);
    d.drawPixel(CENTER_X + static_cast<int16_t>(cosf(angle) * reach),
                CENTER_Y + static_cast<int16_t>(sinf(angle) * reach),
                reach > 90 ? TFT_WHITE : TFT_DARKGREY);
  }
}

void drawTunnel(TFT_eSPI& d, const run::Level& level, float row, float view,
                uint16_t number) {
  // The 20 corners of the cross section, turned once for the whole frame.
  Point near[run::RING], far[run::RING];
  for (uint8_t tile = 0; tile < run::RING; ++tile) {
    // Both ends of each tile on its own face, so the corners stay square.
    const uint8_t face = tile / run::WIDTH;
    const float left = tile % run::WIDTH - HALF;
    const float angle = view - face * QUARTER;
    const float c = cosf(angle), s = sinf(angle);
    near[tile] = {left * c - HALF * s, left * s + HALF * c};
    far[tile] = {(left + 1) * c - HALF * s, (left + 1) * s + HALF * c};
  }

  const uint8_t* const theme = THEMES[number % THEME_COUNT];
  const int first = static_cast<int>(floorf(row - (PLAYER_Z - NEAR_Z)));
  const int last = static_cast<int>(row) + FAR_ROWS;
  for (int r = last; r >= first; --r) {
    if (r >= level.length) continue;
    const float z0 = fmaxf(NEAR_Z, PLAYER_Z + (r - row));
    const float z1 = PLAYER_Z + (r + 1 - row);
    if (z1 <= z0) continue;
    const uint32_t tiles = r < 0 ? run::FULL_ROW : level.rows[r];
    // Darker with distance.
    const int light =
        SHADES - 1 - max(0, static_cast<int>(z0 - PLAYER_Z)) / 5;
    for (uint8_t tile = 0; tile < run::RING; ++tile) {
      if ((tiles >> tile & 1) == 0) continue;
      const uint8_t face = tile / run::WIDTH;
      int shade = light;
      if ((tile + r) & 1) --shade;
      if (face & 1) --shade;  // the sides, so the corners show
      const uint16_t color = d.color8to16(theme[max(0, shade)]);
      const int16_t ax = screenX(near[tile].x, z0);
      const int16_t ay = screenY(near[tile].y, z0);
      const int16_t bx = screenX(far[tile].x, z0);
      const int16_t by = screenY(far[tile].y, z0);
      const int16_t cx = screenX(far[tile].x, z1);
      const int16_t cy = screenY(far[tile].y, z1);
      const int16_t ex = screenX(near[tile].x, z1);
      const int16_t ey = screenY(near[tile].y, z1);
      d.fillTriangle(ax, ay, bx, by, cx, cy, color);
      d.fillTriangle(ax, ay, cx, cy, ex, ey, color);
    }
  }

  // The way out, once it is close enough to see.
  if (level.length <= last) {
    const float z = fmaxf(NEAR_Z, PLAYER_Z + (level.length - row));
    const int16_t half = static_cast<int16_t>(HALF * 0.7f * FOCAL / z);
    d.fillRect(CENTER_X - half, CENTER_Y - half, half * 2, half * 2,
               TFT_WHITE);
  }
}

// The falcon from behind, with its feet at (x, y).
void drawFalcon(TFT_eSPI& d, const uint16_t* art, int16_t x, int16_t y,
                int16_t size) {
  if (size < 2) return;
  if (art == nullptr) {  // no picture: a plain bird
    d.fillCircle(x, y - size / 2, size / 3, TFT_ORANGE);
    d.fillCircle(x, y - size * 3 / 4, size / 5, TFT_YELLOW);
    return;
  }
  const int16_t left = x - size / 2, top = y - size;
  for (int16_t dy = 0; dy < size; ++dy) {
    const int16_t sy = dy * FALCON_ART / size;
    for (int16_t dx = 0; dx < size; ++dx) {
      const uint16_t color = art[sy * FALCON_ART + dx * FALCON_ART / size];
      if (color != TRANSPARENT_PIXEL) d.drawPixel(left + dx, top + dy, color);
    }
  }
}

void drawRunner(TFT_eSPI& d, const Runner& me, float view,
                const uint16_t* art) {
  float up = 0;
  if (me.jump >= 0) {
    const float u = me.jump / run::JUMP_ROWS;
    up = 4.0f * JUMP_HEIGHT * u * (1.0f - u);
  }
  up -= me.fall;
  const Point feet = crossPoint(me.across, up, view);
  const bool grounded = me.jump < 0 && me.fall == 0;
  if (grounded) {
    const int16_t bob = static_cast<int>(me.row * 2) & 1 ? 2 : 0;
    d.fillEllipse(screenX(feet.x, PLAYER_Z), screenY(feet.y, PLAYER_Z) - 1, 11,
                  3, TFT_BLACK);
    drawFalcon(d, art, screenX(feet.x, PLAYER_Z),
               screenY(feet.y, PLAYER_Z) + 2 - bob, FALCON);
    return;
  }
  // Falling away into space: smaller as it goes.
  const int16_t size = FALCON - static_cast<int16_t>(me.fall * 6);
  drawFalcon(d, art, screenX(feet.x, PLAYER_Z), screenY(feet.y, PLAYER_Z),
             size);
}

void label(TFT_eSPI& d, const char* s, int16_t x, int16_t y, uint16_t color,
           uint8_t size = 1, uint8_t datum = MC_DATUM) {
  d.setTextFont(1);
  d.setTextSize(size);
  d.setTextDatum(datum);
  d.setTextColor(color);
  d.drawString(s, x, y);
}

void panel(TFT_eSPI& d, const char* title, const char* hint) {
  d.fillRoundRect(40, 60, W - 80, 56, 6, TFT_BLACK);
  d.drawRoundRect(40, 60, W - 80, 56, 6, TFT_YELLOW);
  label(d, title, W / 2, 78, TFT_YELLOW, 2);
  label(d, hint, W / 2, 102, TFT_WHITE);
}

void drawScene(TFT_eSPI& d, const run::Level& level, const Runner& me,
               float view, const uint16_t* art, State state, uint16_t number,
               uint16_t unlocked, uint32_t heldMs) {
  d.fillRect(0, 0, W, H, TFT_BLACK);
  drawStars(d, me.row);
  drawTunnel(d, level, me.row, view, number - 1);
  drawRunner(d, me, view, art);

  char line[40];
  snprintf(line, sizeof(line), "Level %u", number);
  d.fillRect(4, 4, 66, 12, TFT_BLACK);
  label(d, line, 6, 10, TFT_WHITE, 1, ML_DATUM);
  const float done = fminf(1.0f, me.row / level.length);
  d.drawRect(W - 86, 6, 80, 7, TFT_WHITE);
  d.fillRect(W - 84, 8, static_cast<int16_t>(76 * done), 3, TFT_YELLOW);

  if (state == State::Choosing) {
    snprintf(line, sizeof(line), "%s Level %u %s", number > 1 ? "<" : " ",
             number, number < unlocked ? ">" : " ");
    panel(d, line, "1/4 pick   3 start");
    d.fillRect(0, H - 28, W, 28, TFT_BLACK);
    label(d, "1 left   4 right   2 or 3 jump", W / 2, H - 20, TFT_WHITE);
    label(d, "Run into a wall to stand on it. Hold 3: exit", W / 2, H - 8,
          TFT_LIGHTGREY);
  } else if (state == State::Lost) {
    panel(d, "Lost in space", "3: try again");
  } else if (state == State::Cleared) {
    panel(d, "Level clear!", "3: next level");
  }

  if (heldMs >= EXIT_SHOW_MS) {
    d.fillRoundRect(20, 20, W - 40, 22, 4, TFT_BLACK);
    d.drawRoundRect(20, 20, W - 40, 22, 4, TFT_WHITE);
    d.fillRect(24, 34, (W - 48) * heldMs / EXIT_HOLD_MS, 4, TFT_YELLOW);
    label(d, "Keep holding BTN3 to exit", W / 2, 27, TFT_WHITE);
  }
}

void resetRunner(Runner& me) {
  me = {};
  me.across = HALF;  // the middle of the floor
  me.jump = -1;
}

// One frame of running. True if the runner jumped.
bool stepRunner(Runner& me, const run::Level& level, float speed,
                Button pressed, Button held) {
  const float step = held == Button::Button1   ? -STEP
                     : held == Button::Button4 ? STEP
                                               : 0.0f;
  if (step != 0) {
    me.lastStep = step;
    me.carry = CARRY_FRAMES;
  } else if (me.carry > 0) {
    --me.carry;
  }

  if (pressed == Button::Button2 || pressed == Button::Button3) {
    me.buffered = BUFFER_FRAMES;
  } else if (me.buffered > 0) {
    --me.buffered;
  }

  bool jumped = false;
  if (me.buffered > 0 && me.jump < 0) {
    me.jump = 0;
    me.buffered = 0;
    me.coyote = 0;
    me.vx = me.carry > 0 ? me.lastStep : 0.0f;
    jumped = true;
  }

  // In the air, letting go keeps going the same way.
  if (step != 0 || me.jump < 0) me.vx = step;
  me.across = fmodf(me.across + me.vx + run::RING, run::RING);
  me.row += speed;

  if (me.jump >= 0) {
    me.jump += speed;
    if (me.jump >= run::JUMP_ROWS) me.jump = -1;
  }
  return jumped;
}
}  // namespace

void runFlashyRun(TFT_eSPI& display) {
  waitForButtonRelease();
  audioBegin();

  // The frame buffer first, while the memory is still in one piece. If the
  // whole screen does not fit, draw it in bands.
  TFT_eSprite frame(&display);
  frame.setColorDepth(8);
  int16_t bandRows = H;
  if (frame.createSprite(W, bandRows) == nullptr) {
    bandRows = 80;
    frame.createSprite(W, bandRows);
  }
  GameAssetImage falcon;
  if (!loadGameAssetImage("flappy/bird_back.rgb565", "rgb565", falcon) ||
      falcon.width != FALCON_ART || falcon.height != FALCON_ART) {
    falcon.release();
  }

  const std::unique_ptr<run::Level> level(new run::Level);
  uint16_t unlocked = loadUnlocked();
  uint16_t number = unlocked;  // 1 is the first level
  run::buildLevel(*level, number - 1);
  Runner me;
  resetRunner(me);
  State state = State::Choosing;
  float view = 0;  // how far the tunnel is turned
  uint8_t face = 0;
  uint8_t wait = 0;  // frames before a result screen takes a press
  uint32_t lastFrame = 0;
  uint32_t heldSince = 0;
  uint32_t heldMs = 0;

  const auto restart = [&]() {
    resetRunner(me);
    view = 0;
    face = 0;
  };

  while (true) {
    Button pressed = Button::None;
    while (true) {
      const Button event = readButtonEvent();
      if (event != Button::None) pressed = event;
      if (millis() - lastFrame >= FRAME_MS) break;
      delay(2);
    }
    lastFrame = millis();
    const Button held = readButton();
    if (held == Button::Button3) {
      if (heldSince == 0) heldSince = lastFrame;
      heldMs = lastFrame - heldSince;
      if (heldMs >= EXIT_HOLD_MS) break;
    } else {
      heldSince = 0;
      heldMs = 0;
    }
    if (wait > 0) --wait;

    if (state == State::Choosing) {
      const uint16_t before = number;
      if (pressed == Button::Button1 && number > 1) --number;
      if (pressed == Button::Button4 && number < unlocked) ++number;
      if (number != before) run::buildLevel(*level, number - 1);
      if (pressed == Button::Button3) state = State::Running;
    } else if (state == State::Running) {
      if (stepRunner(me, *level, run::levelSpeed(number - 1), pressed, held)) {
        audioPlayTone(660, 15);
      }
      // Turn once the runner is properly past a corner, not on the line.
      const float past = fmodf(
          me.across - face * run::WIDTH + run::RING, run::RING);
      if (past > run::WIDTH + 0.15f && past < run::RING - 0.15f) {
        face = static_cast<uint8_t>(me.across / run::WIDTH) % 4;
      }

      if (me.row >= level->length) {
        state = State::Cleared;
        wait = 10;
        if (number == unlocked && unlocked < UINT16_MAX) {
          saveUnlocked(++unlocked);
        }
        audioPlayTone(880, 80);
        audioPlayTone(1320, 120);
      } else if (me.jump < 0) {
        if (run::solidAt(*level, static_cast<uint16_t>(me.row), me.across)) {
          me.coyote = COYOTE_FRAMES;
        } else if (me.coyote > 0) {
          --me.coyote;
        } else {
          state = State::Falling;
          wait = FALL_FRAMES;
          audioPlayTone(220, 90);
          audioPlayTone(150, 140);
        }
      }
    } else if (state == State::Falling) {
      me.fall += 0.15f;
      me.row += run::levelSpeed(number - 1) * 0.4f;
      if (wait == 0) {
        state = State::Lost;
        wait = 5;
      }
    } else if (wait == 0 && (pressed == Button::Button3 ||
                             pressed == Button::Button2)) {
      if (state == State::Cleared && number < unlocked) {
        run::buildLevel(*level, ++number - 1);
      }
      restart();
      state = State::Running;
    }

    // Ease round to the face the runner is on, the short way.
    float turn = remainderf(face * QUARTER - view, 4 * QUARTER);
    view = fabsf(turn) < 0.02f ? face * QUARTER : view + turn * TURN_EASE;

    const auto scene = [&](TFT_eSPI& d) {
      drawScene(d, *level, me, view, falcon.pixels(), state, number, unlocked,
                heldMs);
    };
    if (!frame.created()) {
      scene(display);
    } else if (bandRows >= H) {
      scene(frame);
      frame.pushSprite(0, 0);
    } else {
      for (int16_t top = 0; top < H; top += bandRows) {
        frame.resetViewport();
        frame.setViewport(0, -top, W, H, true);
        scene(frame);
        frame.resetViewport();
        frame.pushSprite(0, top);
      }
    }
  }

  audioEnd();
  frame.deleteSprite();
  falcon.release();
  waitForButtonRelease();
}

void drawFlashyRunIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  const int16_t left = x + 8;
  d.fillRect(left, y, 80, 58, TFT_BLACK);
  // The four walls of the tunnel, running to a square far off.
  const int16_t r = left + 79, b = y + 57;
  const int16_t il = left + 30, it = y + 19, ir = left + 49, ib = y + 38;
  const auto wall = [&](int16_t ax, int16_t ay, int16_t bx, int16_t by,
                        int16_t cx, int16_t cy, int16_t ex, int16_t ey,
                        uint16_t color) {
    d.fillTriangle(ax, ay, bx, by, cx, cy, color);
    d.fillTriangle(ax, ay, cx, cy, ex, ey, color);
  };
  wall(left, b, r, b, ir, ib, il, ib, 0xAD55);   // floor
  wall(left, y, left, b, il, ib, il, it, 0x630C);  // left
  wall(r, y, r, b, ir, ib, ir, it, 0x630C);      // right
  wall(left, y, r, y, ir, it, il, it, 0x8410);   // ceiling
  for (int16_t i = 1; i < 4; ++i) {
    d.drawLine(left + i * 20, b, il + i * 5, ib, TFT_BLACK);
    d.drawLine(left + i * 20, y, il + i * 5, it, TFT_BLACK);
  }
  // Holes into space.
  wall(left + 24, y + 52, left + 40, y + 52, left + 40, y + 45, left + 29,
       y + 45, TFT_BLACK);
  wall(left + 8, y + 14, left + 18, y + 20, left + 18, y + 32, left + 8,
       y + 34, TFT_BLACK);
  // A small runner in mid jump.
  d.fillCircle(left + 52, y + 36, 6, TFT_ORANGE);
  d.fillCircle(left + 52, y + 28, 4, TFT_YELLOW);
  d.drawLine(left + 49, y + 41, left + 47, y + 45, TFT_YELLOW);
  d.drawLine(left + 55, y + 41, left + 57, y + 45, TFT_YELLOW);
}
