#include "games/arcade_games.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <memory>
#include <vector>

#include "audio/audio_helper.h"
#include "game_assets.h"
#include "games/checkers_rules.h"
#include "games/chess_rules.h"
#include "golf_ice_tile.h"
#include "golf_levels.h"
#include "input/button_input.h"
#include "super_flashy_art.h"
#include "super_flashy_birds.h"

// Controls (only one button can be read at a time):
//   Tic Tac Toe:          BTN1 left (hold: place), BTN2 up, BTN3 down,
//                         BTN4 right
//   Checkers, Chess:      as Tic Tac Toe (hold BTN1: pick up / move)
//   Rock Paper Scissors:  BTN1 rock, BTN2 paper, BTN3 scissors, BTN4 day/night
//   Brick Breaker:        BTN1 left, BTN4 right, BTN3 launch
//   Flashy Dash:          BTN3 jump, hold BTN2 to duck, BTN1/4 edge back and
//                         forth a little
//   Pong:                 BTN1 up, BTN2 down, BTN3 serve
//   Flashy Golf:          BTN1 flap left, BTN4 flap right, BTN2 restart,
//                         tap BTN3 for the level screen
// Two players:
//   Tic Tac Toe:          take turns with the one-player buttons
//   Checkers, Chess:      take turns with the one-player buttons
//   Rock Paper Scissors:  pick one after the other (the other looks away)
//   Pong:                 tap BTN1 (left) or BTN4 (right) to turn your paddle
// Holding BTN3 for 3 seconds exits all but Rock Paper Scissors (hold BTN4).
namespace {
constexpr int16_t W = 320;
constexpr int16_t H = 240;
constexpr uint32_t FRAME_MS = 30;
constexpr uint32_t EXIT_HOLD_MS = 3000;
constexpr uint32_t EXIT_SHOW_MS = 800;
constexpr uint32_t PLACE_HOLD_MS = 600;  // Tic Tac Toe: hold BTN1 to place

struct Input {
  Button pressed;  // pressed since the last frame
  Button held;
  bool tap;  // the exit button (usually BTN3) let go after a short press
};

// Frame pacing, button sampling, double buffering and hold-to-exit.
class Session {
 public:
  // bufferRows < H draws the screen in strips with showStrips(), for games
  // that need most of the memory for something else.
  explicit Session(TFT_eSPI& screen, Button exitWith = Button::Button3,
                   int16_t bufferRows = H)
      : display(screen), frame(&screen), exitButton(exitWith),
        rows(bufferRows) {
    waitForButtonRelease();
    audioBegin();
    frame.setColorDepth(8);
    frame.createSprite(W, bufferRows);
  }

  ~Session() {
    audioEnd();
    frame.deleteSprite();
    waitForButtonRelease();
  }

  // The frame buffer's pixels (RGB332), or null when there is none.
  uint8_t* buffer() {
    return frame.created() ? static_cast<uint8_t*>(frame.getPointer()) : nullptr;
  }

  void releaseBuffer() { frame.deleteSprite(); }

  // Try again after a large image has been freed.
  void reserveBuffer() {
    if (frame.created()) return;
    frame.setColorDepth(8);
    frame.createSprite(W, rows);
    if (!frame.created() && rows > 80) {
      rows = 80;
      frame.createSprite(W, rows);
    }
  }

  bool fullBuffer() { return frame.created() && rows >= H; }

  // One push when the buffer is the whole screen. Shorter buffers are pushed
  // in bands so the picture is never drawn straight onto the panel.
  template <typename Scene>
  void present(const Scene& scene) {
    if (!frame.created()) {
      scene(display);
      drawExitBar(display);
      return;
    }
    if (rows >= H) {
      scene(frame);
      drawExitBar(frame);
      frame.pushSprite(0, 0);
      return;
    }
    for (int16_t top = 0; top < H; top += rows) {
      frame.resetViewport();
      frame.fillSprite(TFT_BLACK);
      frame.setViewport(0, -top, W, H, true);
      scene(frame);
      drawExitBar(frame);
      frame.resetViewport();
      frame.pushSprite(0, top);
    }
  }

  // Where to draw this frame.
  TFT_eSPI& canvas() {
    return frame.created() ? static_cast<TFT_eSPI&>(frame) : display;
  }

  // Draws one frame a strip at a time: the background (W x H, RGB332, or a
  // plain color if null), then scene(canvas) in ordinary screen coordinates.
  template <typename Scene>
  void showStrips(const uint8_t* background, uint16_t plain,
                  const Scene& scene) {
    if (!frame.created()) {  // no memory even for a strip
      if (background != nullptr) {
        display.pushImage(0, 0, W, H, const_cast<uint8_t*>(background), true);
      } else {
        display.fillRect(0, 0, W, H, plain);
      }
      scene(display);
      drawExitBar(display);
      return;
    }
    for (int16_t top = 0; top < H; top += rows) {
      frame.resetViewport();
      if (background != nullptr) {
        memcpy(frame.getPointer(), background + top * W, W * rows);
      } else {
        frame.fillSprite(plain);
      }
      // Shift the drawing up so this strip's part lands in the buffer.
      frame.setViewport(0, -top, W, H, true);
      scene(frame);
      drawExitBar(frame);
      frame.resetViewport();
      frame.pushSprite(0, top);
    }
  }

  // Waits for the next frame. False once the player has held BTN3 to exit.
  bool next(Input& in) {
    Button pressed = Button::None;
    while (true) {
      const Button event = readButtonEvent();
      if (event != Button::None) pressed = event;
      if (millis() - lastFrame >= FRAME_MS) break;
      delay(2);
    }
    const uint32_t now = millis();
    lastFrame = now;
    in.pressed = pressed;
    in.held = readButton();
    in.tap = false;
    if (in.held == exitButton) {
      if (since == 0) since = now;
      heldMs = now - since;
      if (heldMs >= EXIT_HOLD_MS) return false;
    } else {
      // The second case is a tap shorter than a frame.
      in.tap = since != 0 ? heldMs < EXIT_SHOW_MS : pressed == exitButton;
      since = 0;
      heldMs = 0;
    }
    return true;
  }

  // How far the exit bar has got, 0 while it is not showing.
  uint32_t exitBar() const { return heldMs < EXIT_SHOW_MS ? 0 : heldMs; }

  // Shows the frame, with the exit bar on top while BTN3 is held.
  void show() {
    drawExitBar(canvas());
    if (frame.created()) frame.pushSprite(0, 0);
  }

 private:
  void drawExitBar(TFT_eSPI& d) {
    if (heldMs < EXIT_SHOW_MS) return;
    d.fillRoundRect(20, 8, W - 40, 22, 4, TFT_BLACK);
    d.drawRoundRect(20, 8, W - 40, 22, 4, TFT_WHITE);
    d.fillRect(24, 22, (W - 48) * heldMs / EXIT_HOLD_MS, 4, TFT_YELLOW);
    d.setTextFont(1);
    d.setTextSize(1);
    d.setTextDatum(TC_DATUM);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.drawString(exitButton == Button::Button4 ? "Keep holding BTN4 to exit"
                                               : "Keep holding BTN3 to exit",
                 W / 2, 12);
  }

  TFT_eSPI& display;
  TFT_eSprite frame;
  Button exitButton;
  int16_t rows;  // height of the frame buffer
  uint32_t lastFrame = 0;
  uint32_t since = 0;
  uint32_t heldMs = 0;
};

void text(TFT_eSPI& d, const char* s, int16_t x, int16_t y, uint16_t color,
          uint8_t size = 1, uint8_t datum = MC_DATUM) {
  d.setTextFont(1);
  d.setTextSize(size);
  d.setTextDatum(datum);
  d.setTextColor(color);
  d.drawString(s, x, y);
}

void banner(TFT_eSPI& d, const char* title, const char* hint) {
  d.fillRoundRect(40, 90, W - 80, 56, 6, TFT_BLACK);
  d.drawRoundRect(40, 90, W - 80, 56, 6, TFT_YELLOW);
  text(d, title, W / 2, 108, TFT_YELLOW, 2);
  text(d, hint, W / 2, 132, TFT_WHITE);
}

// ---- Tic Tac Toe ------------------------------------------------------------
constexpr int8_t LINES[8][3] = {{0, 1, 2}, {3, 4, 5}, {6, 7, 8}, {0, 3, 6},
                                {1, 4, 7}, {2, 5, 8}, {0, 4, 8}, {2, 4, 6}};

// 1 = player (X) has a line, 2 = the computer (O), 3 = full board, 0 = neither.
uint8_t boardResult(const uint8_t* cells) {
  for (const auto& l : LINES) {
    if (cells[l[0]] != 0 && cells[l[0]] == cells[l[1]] &&
        cells[l[1]] == cells[l[2]]) {
      return cells[l[0]];
    }
  }
  for (uint8_t i = 0; i < 9; ++i) {
    if (cells[i] == 0) return 0;
  }
  return 3;
}

// The empty cell that completes a line for `who`, or -1.
int8_t finishingCell(const uint8_t* cells, uint8_t who) {
  for (const auto& l : LINES) {
    uint8_t mine = 0;
    int8_t gap = -1;
    for (const int8_t i : l) {
      if (cells[i] == who) ++mine;
      if (cells[i] == 0) gap = i;
    }
    if (mine == 2 && gap >= 0) return gap;
  }
  return -1;
}

int8_t computerMove(const uint8_t* cells) {
  // Now and then it plays carelessly, so it can be beaten.
  if (random(4) != 0) {
    int8_t i = finishingCell(cells, 2);
    if (i >= 0) return i;
    i = finishingCell(cells, 1);
    if (i >= 0) return i;
    if (cells[4] == 0) return 4;
  }
  int8_t open[9];
  uint8_t count = 0;
  for (int8_t i = 0; i < 9; ++i) {
    if (cells[i] == 0) open[count++] = i;
  }
  return count == 0 ? -1 : open[random(count)];
}

// ---- Checkers ---------------------------------------------------------------
// Checkers and chess draw in strips this tall: a whole-screen buffer does not
// always fit, and drawing straight to the screen flashes.
constexpr int16_t BOARD_ROWS = 40;

// Add bytes to a running hash (FNV-1a).
uint32_t mix(uint32_t hash, const void* data, size_t size) {
  const uint8_t* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash;
}

constexpr int16_t SQUARE = 28;
constexpr int16_t BOARD_LEFT = (W - SQUARE * 8) / 2;
constexpr int16_t BOARD_TOP = (H - SQUARE * 8) / 2;
constexpr uint8_t CHECKERS_DEPTH = 4;  // turns the computer looks ahead
constexpr uint16_t LIGHT_SQUARE = 0xEF18;
constexpr uint16_t DARK_SQUARE = 0x7A87;

void drawPiece(TFT_eSPI& d, uint8_t piece, int16_t x, int16_t y, int16_t r) {
  const bool first = checkers::sideOf(piece) == checkers::FIRST;
  d.fillCircle(x, y, r, first ? TFT_RED : TFT_BLACK);
  d.drawCircle(x, y, r, first ? 0xFD14 : TFT_LIGHTGREY);
  d.drawCircle(x, y, r - 3, first ? 0xA000 : TFT_DARKGREY);
  if (piece & checkers::KING) {  // a small crown
    d.fillRect(x - 5, y, 11, 4, TFT_YELLOW);
    d.fillTriangle(x - 5, y, x - 5, y - 5, x - 1, y, TFT_YELLOW);
    d.fillTriangle(x - 3, y, x, y - 6, x + 3, y, TFT_YELLOW);
    d.fillTriangle(x + 1, y, x + 5, y - 5, x + 5, y, TFT_YELLOW);
  }
}

// ---- Chess ------------------------------------------------------------------
constexpr uint8_t CHESS_DEPTH = 3;  // half-moves the computer looks ahead

// Pawn, knight, bishop, rook, queen, king: 12 x 12, drawn double size.
const char* const CHESS_ART[6][12] = {
    {"............", "............", ".....##.....", "....####....",
     "....####....", ".....##.....", "....####....", ".....##.....",
     "....####....", "...######...", "..########..", "............"},
    {"............", ".....#.#....", "....#####...", "...##.####..",
     "..########..", "..###.####..", "......####..", ".....####...",
     "....#####...", "...######...", "..########..", "............"},
    {"............", ".....##.....", "....##.#....", "...##.###...",
     "...#.####...", "...######...", "....####....", ".....##.....",
     "....####....", "...######...", "..########..", "............"},
    {"............", "..##.##.##..", "..##.##.##..", "..########..",
     "...######...", "....####....", "....####....", "....####....",
     "...######...", "..########..", "..########..", "............"},
    {".....##.....", ".#...##...#.", ".#..####..#.", ".##.####.##.",
     ".##########.", "..########..", "..########..", "...######...",
     "...######...", "..########..", "..########..", "............"},
    {".....##.....", "...######...", ".....##.....", "..##.##.##..",
     ".##########.", ".##########.", "..########..", "...######...",
     "...######...", "..########..", "..########..", "............"},
};

// A piece with its top-left at (x, y), 24 x 24, outlined in the other color.
void drawChessPiece(TFT_eSPI& d, uint8_t piece, int16_t x, int16_t y) {
  const bool white = chess::sideOf(piece) == chess::WHITE;
  const char* const* art = CHESS_ART[chess::typeOf(piece) - 1];
  const auto filled = [&](int8_t r, int8_t c) {
    return r >= 0 && r < 12 && c >= 0 && c < 12 && art[r][c] == '#';
  };
  const uint16_t body = white ? TFT_WHITE : TFT_BLACK;
  const uint16_t edge = white ? TFT_BLACK : TFT_LIGHTGREY;
  // The outline first, one pixel around every part of the shape.
  for (int8_t r = 0; r < 12; ++r) {
    for (int8_t c = 0; c < 12; ++c) {
      if (filled(r, c)) d.fillRect(x + c * 2 - 1, y + r * 2 - 1, 4, 4, edge);
    }
  }
  for (int8_t r = 0; r < 12; ++r) {
    for (int8_t c = 0; c < 12; ++c) {
      if (filled(r, c)) d.fillRect(x + c * 2, y + r * 2, 2, 2, body);
    }
  }
}

// ---- Rock Paper Scissors ----------------------------------------------------
const char* const HAND_NAMES[] = {"Rock", "Paper", "Scissors"};

// A hand sign centered on (x, y), about 40 px across.
void drawHand(TFT_eSPI& d, uint8_t hand, int16_t x, int16_t y) {
  if (hand == 0) {
    d.fillCircle(x, y + 2, 17, TFT_DARKGREY);
    d.fillCircle(x - 7, y - 6, 10, TFT_LIGHTGREY);
    d.drawCircle(x, y + 2, 17, TFT_WHITE);
  } else if (hand == 1) {
    d.fillRect(x - 15, y - 19, 30, 38, TFT_WHITE);
    for (int16_t line = -11; line <= 11; line += 7) {
      d.drawFastHLine(x - 10, y + line, 20, TFT_BLUE);
    }
  } else {
    for (int8_t o = -1; o <= 1; ++o) {
      d.drawLine(x - 12 + o, y - 19, x + 8 + o, y + 9, TFT_LIGHTGREY);
      d.drawLine(x + 12 + o, y - 19, x - 8 + o, y + 9, TFT_LIGHTGREY);
    }
    d.drawCircle(x - 10, y + 14, 6, TFT_RED);
    d.drawCircle(x - 10, y + 14, 5, TFT_RED);
    d.drawCircle(x + 10, y + 14, 6, TFT_RED);
    d.drawCircle(x + 10, y + 14, 5, TFT_RED);
  }
}

// ---- Brick Breaker ----------------------------------------------------------
constexpr uint8_t BRICK_COLS = 10;
constexpr uint8_t BRICK_ROWS = 5;
constexpr int16_t BRICK_W = 30;
constexpr int16_t BRICK_H = 10;
constexpr int16_t BRICK_GAP = 2;
constexpr int16_t BRICK_LEFT = 1;
constexpr int16_t BRICK_TOP = 28;
constexpr int16_t PADDLE_W = 48;
constexpr int16_t PADDLE_Y = 224;
constexpr float PADDLE_SPEED = 10.0f;

// ---- Flashy Dash ------------------------------------------------------------
constexpr int16_t GROUND_Y = 200;
constexpr int16_t RUNNER_X = 36;        // where the bird starts
constexpr float RUNNER_REACH = 18.0f;   // how far it can edge from there
constexpr float RUNNER_STEP = 1.5f;
constexpr float RUNNER_JUMP = -9.5f;
constexpr float RUNNER_GRAVITY = 0.7f;
constexpr float RUNNER_START_SPEED = 4.0f;  // px per frame
constexpr float RUNNER_TOP_SPEED = 11.0f;
constexpr float RUNNER_SPEED_UP = 0.006f;   // added every frame
// Glow frogs hop all the time: jump them while low, or duck under them while
// high.
constexpr int16_t DASH_FROG_W = 22;
constexpr int16_t DASH_FROG_H = 20;
constexpr float DASH_FROG_LIFT = 30.0f;  // top of the hop
constexpr uint8_t DASH_FROG_TICKS = 32;  // one hop
// The cosmic owl swoops too low to jump comfortably: duck under it.
constexpr int16_t DASH_OWL_W = 53;  // super/cosmic_owl_*.rgb565
constexpr int16_t DASH_OWL_H = 39;
// The MagiCcoon comes along the ground and, once, fires three rings low and
// level at the bird: jump them. The raccoon itself vanishes before it gets
// there and never hurts.
constexpr int16_t DASH_MAGE_W = 20;  // body; the art overhangs it
constexpr int16_t DASH_MAGE_H = 23;
constexpr float DASH_MAGE_FIRE_X = 280.0f;  // starts its burst here
constexpr float DASH_RING_SPEED = 5.25f;    // on top of the ground's own
constexpr int16_t DASH_RING_Y = GROUND_Y - 8;  // its middle
constexpr uint8_t DASH_CHARGE_TICKS = 5;  // the glow loads in
constexpr uint8_t DASH_RINGS = 3;
constexpr uint8_t DASH_RING_GAP = 2;
constexpr uint8_t DASH_BURST_TICKS =  // the firing pose is held
    DASH_CHARGE_TICKS + (DASH_RINGS - 1) * DASH_RING_GAP + 3;
constexpr uint8_t DASH_MAX_RINGS = 9;
constexpr float DASH_MAGE_VANISH_X = 90.0f;  // ahead of the bird
// Powerups: coins add to the score, a blue egg raises the jump for a while and
// the watch stops the enemies moving (the ground still carries them along) and
// keeps the bird from being hurt.
constexpr uint32_t DASH_COIN_SCORE = 100;
constexpr float DASH_HIGH_JUMP = -12.0f;
constexpr uint16_t DASH_HIGH_JUMP_TICKS = 8000 / 30;
constexpr uint16_t DASH_FREEZE_TICKS = 5000 / 30;
constexpr uint8_t DASH_MAX_PICKUPS = 4;
// The bird stays safe this much longer, to get clear of a stopped enemy.
constexpr uint16_t DASH_SHIELD_AFTER_TICKS = 20;
constexpr uint8_t DASH_FADE_TICKS = 225 / 30;  // the raccoon dissolving

enum class PickupKind : uint8_t { Coin, BlueEgg, Watch };

struct Pickup {
  bool active;
  PickupKind kind;
  float x;         // left
  int16_t bottom;  // on the ground, or up where it takes a jump
};

struct Ring {
  bool active;
  float x;  // middle
};

struct Obstacle {
  bool active;
  bool flying;  // duck under (or jump over) it
  float x;
  int16_t w;
  int16_t h;
  bool red;  // red gorillas, for variety
  bool frog;
  uint8_t age;  // frames into the frog's hop, or into the raccoon's burst
  bool owl;     // a flying one that is the cosmic owl
  bool mage;
  float phase;   // how far along a red gorilla's sway is
  uint8_t fade;  // frames left of the raccoon dissolving, 0 while it is whole
};

// A sprite as drawArt, with only `shown` sixteenths of its pixels, spread
// evenly: a dissolve.
void drawFading(TFT_eSPI& d, int16_t x, int16_t y, int16_t w, int16_t h,
                const uint16_t* pixels, int shown) {
  constexpr uint8_t ORDER[4][4] = {
      {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  if (pixels == nullptr) return;
  for (int16_t dy = 0; dy < h; ++dy) {
    for (int16_t dx = 0; dx < w; ++dx) {
      const uint16_t c = pixels[dy * w + dx];
      if (c != SFB_TRANSPARENT && ORDER[dy % 4][dx % 4] < shown) {
        d.drawPixel(x + dx, y + dy, c);
      }
    }
  }
}

// The glow in front of the raccoon's staff, loading in from the staff outward.
void drawStaffGlow(TFT_eSPI& d, int16_t x, int16_t y, uint8_t age) {
  if (sfbMageBlast == nullptr) return;
  const int16_t w = sfbMageBlastWidth;
  const int16_t shown = min<int>(w, (age + 1) * w / DASH_CHARGE_TICKS);
  for (int16_t row = 0; row < sfbMageBlastHeight; ++row) {
    for (int16_t col = w - shown; col < w; ++col) {
      const uint16_t c = sfbMageBlast[row * w + col];
      if (c != SFB_TRANSPARENT) d.drawPixel(x + col, y + row, c);
    }
  }
}

// A w x h sprite with its top-left at (x, y), stretched to destW x destH.
void drawArt(TFT_eSPI& d, int16_t x, int16_t y, int16_t w, int16_t h,
             const uint16_t* pixels, bool flip = false, int16_t destW = 0,
             int16_t destH = 0) {
  if (destW == 0) destW = w;
  if (destH == 0) destH = h;
  for (int16_t dy = 0; dy < destH; ++dy) {
    for (int16_t dx = 0; dx < destW; ++dx) {
      const int16_t sx = dx * w / destW;
      if (pixels == nullptr) return;
      const uint16_t c = pixels[(dy * h / destH) * w + (flip ? w - 1 - sx : sx)];
      if (c != SFB_TRANSPARENT) d.drawPixel(x + dx, y + dy, c);
    }
  }
}

// ---- The egg ball -----------------------------------------------------------
// The golden egg is an oval: half as wide as EGG_A * 2, tall as EGG_B * 2.
constexpr float EGG_A = 6.0f;
constexpr float EGG_B = 8.0f;

// How far a tilted egg reaches sideways and up or down from its middle.
float eggReachX(float angle) {
  return hypotf(EGG_A * cosf(angle), EGG_B * sinf(angle));
}
float eggReachY(float angle) {
  return hypotf(EGG_A * sinf(angle), EGG_B * cosf(angle));
}

// The velocity has just been mirrored off a surface; being oval and spinning,
// the egg then kicks off at an odd angle. `side` tells which way the surface
// faced; `amount` scales the oddness.
void eggKick(float& vx, float& vy, float& spin, float angle, float speed,
             bool side, float amount) {
  const float awayX = vx < 0 ? -1.0f : 1.0f;
  const float awayY = vy < 0 ? -1.0f : 1.0f;
  const float turn =
      amount * constrain(0.35f * sinf(2 * angle) + 0.8f * spin, -0.5f, 0.5f);
  const float nx = vx * cosf(turn) - vy * sinf(turn);
  const float ny = vx * sinf(turn) + vy * cosf(turn);
  vx = nx;
  vy = ny;
  // Still head away from what was hit, and never skim almost level.
  if (side) {
    vx = awayX * fabsf(vx);
  } else {
    vy = awayY * fabsf(vy);
  }
  const float scale = speed / max(0.1f, hypotf(vx, vy));
  vx *= scale;
  vy *= scale;
  if (fabsf(vy) < speed * 0.4f) {
    vy = (vy < 0 ? -1.0f : 1.0f) * speed * 0.4f;
    vx = (vx < 0 ? -1.0f : 1.0f) * sqrtf(speed * speed - vy * vy);
  }
  // Glancing hits set it tumbling.
  spin = constrain((side ? vy : vx) * 0.05f + random(-10, 11) / 100.0f, -0.35f,
                   0.35f);
}

// The golden egg turned by `angle`, centered on (cx, cy).
void drawSpunEgg(TFT_eSPI& d, float cx, float cy, float angle) {
  if (sfbGoldEgg == nullptr || sfbGoldEggWidth == 0 || sfbGoldEggHeight == 0) {
    d.fillEllipse(lroundf(cx), lroundf(cy), lroundf(EGG_A), lroundf(EGG_B),
                  TFT_YELLOW);
    return;
  }
  const float c = cosf(angle);
  const float s = sinf(angle);
  constexpr int16_t R = 10;
  for (int16_t dy = -R; dy <= R; ++dy) {
    for (int16_t dx = -R; dx <= R; ++dx) {
      const int16_t sx = static_cast<int16_t>(floorf(c * dx + s * dy + 8.0f));
      const int16_t sy = static_cast<int16_t>(floorf(-s * dx + c * dy + 8.0f));
      if (sx < 0 || sx >= sfbGoldEggWidth || sy < 0 || sy >= sfbGoldEggHeight) {
        continue;
      }
      const uint16_t color =
          pgm_read_word(&sfbGoldEgg[sy * sfbGoldEggWidth + sx]);
      if (color != SFB_TRANSPARENT) {
        d.drawPixel(lroundf(cx) + dx, lroundf(cy) + dy, color);
      }
    }
  }
}

// Red gorillas shuffle from side to side as they come: how far from o.x one is
// right now. The others stay put.
float frogLift(const Obstacle& o) {
  if (!o.frog) return 0.0f;
  const float u = o.age / static_cast<float>(DASH_FROG_TICKS);
  return 4.0f * DASH_FROG_LIFT * u * (1.0f - u);
}

float sway(const Obstacle& o) {
  return o.red && !o.flying ? 14.0f * sinf(o.phase / 24.0f) : 0.0f;
}

// The best Runner score is kept in flash, so it survives powering off.
uint32_t loadRunnerBest() {
  Preferences preferences;
  preferences.begin("runner", true);
  const uint32_t best = preferences.getUInt("best", 0);
  preferences.end();
  return best;
}

void saveRunnerBest(uint32_t best) {
  Preferences preferences;
  preferences.begin("runner", false);
  preferences.putUInt("best", best);
  preferences.end();
}

// ---- Flashy Golf ------------------------------------------------------------
// Side-on golf: the golf egg has wings, and each press flaps it up and to one
// side. Fewest flaps into the hole wins. Maps are in golf/.
// The egg's solid radius: the egg in its picture is 14 px wide, and the wings
// either side of it hit nothing.
constexpr float GOLF_R = 7.0f;
constexpr int16_t GOLF_ART_W = 20;
constexpr float GOLF_GRAVITY = 0.26f;
constexpr float GOLF_MAX_FALL = 7.0f;
constexpr float GOLF_WATERFALL_PULL = 1.1f;  // extra downward acceleration a frame in a waterfall
constexpr float GOLF_MAX_RISE = 4.8f;
constexpr float GOLF_MAX_SPEED = 6.0f;
constexpr float GOLF_DRAG = 0.995f;      // sideways, each frame in the air
constexpr float GOLF_ROLL_DRAG = 0.985f;  // and on the ground: it slides far
// A flap is a kick followed by a few frames of push while the wings are down.
// Flaps add up: more of them go faster and higher.
constexpr float GOLF_FLAP_UP = 3.7f;
constexpr float GOLF_KEEP_RISE = 0.25f;  // of the climb it already had
constexpr float GOLF_FLAP_PUSH = 0.9f;  // from standing
// Added for each unit of speed it already has that way, so it builds up.
constexpr float GOLF_BUILD = 0.3f;
constexpr float GOLF_TURN_KEEP = 0.35f;  // of the speed the other way
constexpr uint8_t GOLF_THRUST_FRAMES = 6;
// Holding 1 or 4 down flaps again this often.
constexpr uint8_t GOLF_REPEAT_FRAMES = 8;
constexpr float GOLF_THRUST_UP = 0.08f;
constexpr float GOLF_THRUST_ACROSS = 0.04f;
constexpr uint8_t GOLF_STEPS = 3;  // collision checks per frame
constexpr int16_t GOLF_TILE = 16;
constexpr uint16_t GOLF_GOLD = 0xFEA0;
constexpr uint16_t GOLF_SILVER = 0xC618;

// Sand is yellow grass: solid, but soft, and a flap off it goes up only half
// as fast. Dark green grass is soft too, and a flap off it only goes sideways.
constexpr float GOLF_SAND_DRAG = 0.94f;
constexpr float GOLF_ICE_DRAG = 0.9995f;  // ice: it hardly slows at all
// A brick breaks when the egg runs into it faster than this, and what is left
// of its speed after each one.
constexpr float GOLF_BRICK_SPEED = 0.7f;
constexpr float GOLF_BRICK_SLOW = 0.55f;
// Gorillas and frogs knock the egg away at least this fast.
constexpr float GOLF_FOE_BOUNCE = 4.2f;
constexpr uint16_t GOLF_MAX_CELLS = 12000;  // columns x rows (build_golf.py)
constexpr uint8_t GOLF_MAX_FOES = 24;
// As in Flashy Birds: the same gravity, hops and patrol.
constexpr float GOLF_FOE_GRAVITY = 0.7f;
constexpr float GOLF_GORILLA_HOP = -4.2f;
constexpr int GOLF_GORILLA_HOP_ONE_IN = 60;  // per frame
constexpr float GOLF_FROG_HOP = -8.2f;
constexpr float GOLF_PATROL_RANGE = 6 * 16.0f;  // each way from where it starts
constexpr float GOLF_PATROL_SPEED = 1.1f;
constexpr float GOLF_NO_FLOOR = 1e9f;

struct GolfBall {
  float x, y, vx, vy;
  uint8_t thrust;  // frames of push left from the last flap
  int8_t side;     // -1 or 1, the way that flap went
  bool sand;       // it was held up by sand last frame
  bool dark;       // it was held up by dark grass last frame
  bool ice;        // it was held up by ice last frame
  bool flat;       // the last flap was off dark grass: no lift
  bool weak;       // the last flap was off sand: half the lift
  bool drowned;    // its middle is in water
  bool falling;    // it touches a waterfall
  bool ramp;       // it was held up by a ramp last frame
  uint8_t broke;   // bricks broken this frame
  bool bounced;    // knocked by a gorilla or frog this frame
  uint8_t portal;  // 1 + the portal it came out of, until it leaves it
  bool warped;     // went through a portal this frame
};

void golfFlap(GolfBall& b, int8_t side) {
  b.flat = b.dark;
  b.weak = b.sand && !b.dark;
  if (!b.flat) {
    b.vy = max(min(b.vy, 0.0f) * GOLF_KEEP_RISE - GOLF_FLAP_UP, -GOLF_MAX_RISE);
    if (b.weak) b.vy *= 0.5f;
  }
  if (b.vx * side < 0) b.vx *= GOLF_TURN_KEEP;
  const float push = GOLF_FLAP_PUSH + GOLF_BUILD * max(b.vx * side, 0.0f);
  b.vx = constrain(b.vx + side * push, -GOLF_MAX_SPEED, GOLF_MAX_SPEED);
  b.thrust = GOLF_THRUST_FRAMES;
  b.side = side;
}

struct GolfHole {
  int16_t x, y;  // top-left of the two tiles the cup is set into
  bool active;
  bool secret;   // the black-flag hole: a secret exit
};

// One tile of a portal; x and y are its middle. Tiles of the same digit that
// touch make one bigger portal (a group) with a bounding box and a middle.
struct GolfPortal {
  int16_t x, y;
  uint8_t id;  // 1 to 9: the two portals with the same number are linked
  int8_t ax, ay;  // which way the open air is: -1, 0 or 1 across and down
  uint8_t group;  // the touching tiles of one digit all share one
  int16_t cx, cy;  // the middle of its group
  int16_t w, h;    // and its size in pixels
};
constexpr uint8_t GOLF_MAX_PORTALS = 36;
constexpr float GOLF_PORTAL_TOUCH = 3.0f;  // how far past a tile counts as leaving

// Whether the egg overlaps this portal, even just a corner of it. A portal is
// the whole box around its tiles, so a gap between filled ends is part of it.
bool golfTouchesPortal(const GolfBall& b, const GolfPortal& p, float reach) {
  const float halfW = p.w / 2.0f, halfH = p.h / 2.0f;
  const float dx = b.x - constrain(b.x, p.cx - halfW, p.cx + halfW);
  const float dy = b.y - constrain(b.y, p.cy - halfH, p.cy + halfH);
  return dx * dx + dy * dy < reach * reach;
}

// Tiles of one digit that touch are one portal: join them into groups, and give
// each its middle and size, and the way the air is from all of it together.
void golfGroupPortals(GolfPortal* portals, uint8_t count) {
  for (uint8_t i = 0; i < count; ++i) portals[i].group = i;
  for (bool changed = true; changed;) {
    changed = false;
    for (uint8_t i = 0; i < count; ++i) {
      for (uint8_t j = 0; j < count; ++j) {
        const int dx = abs(portals[i].x - portals[j].x);
        const int dy = abs(portals[i].y - portals[j].y);
        if (portals[i].id == portals[j].id && dx + dy == 16 &&
            portals[j].group < portals[i].group) {
          portals[i].group = portals[j].group;
          changed = true;
        }
      }
    }
  }
  for (uint8_t i = 0; i < count; ++i) {
    int16_t left = portals[i].x, right = left, top = portals[i].y, bottom = top;
    int sumX = 0, sumY = 0;
    for (uint8_t j = 0; j < count; ++j) {
      if (portals[j].group != portals[i].group) continue;
      left = min(left, portals[j].x);
      right = max(right, portals[j].x);
      top = min(top, portals[j].y);
      bottom = max(bottom, portals[j].y);
      sumX += portals[j].ax;
      sumY += portals[j].ay;
    }
    portals[i].cx = (left + right) / 2;
    portals[i].cy = (top + bottom) / 2;
    portals[i].w = right - left + 16;
    portals[i].h = bottom - top + 16;
    portals[i].ax = (sumX > 0) - (sumX < 0);
    portals[i].ay = (sumY > 0) - (sumY < 0);
  }
}

// The egg goes in a portal the moment it touches any part of one of its tiles,
// and comes out of the one linked to it, keeping its speed, but leaving the
// way that portal faces. It cannot go back in until it has left the one it came
// out of.
void golfPortals(GolfBall& b, const GolfPortal* portals, uint8_t count) {
  int8_t inside = -1;
  bool near = false;
  for (uint8_t i = 0; i < count; ++i) {
    if (golfTouchesPortal(b, portals[i], GOLF_R) && inside < 0) inside = i;
    if (b.portal != 0 && portals[i].group + 1 == b.portal &&
        golfTouchesPortal(b, portals[i], GOLF_R + GOLF_PORTAL_TOUCH)) {
      near = true;
    }
  }
  if (!near) b.portal = 0;
  if (inside < 0 || b.portal != 0) return;
  for (uint8_t j = 0; j < count; ++j) {
    if (portals[j].group != portals[inside].group &&
        portals[j].id == portals[inside].id) {
      b.x = portals[j].cx;
      b.y = portals[j].cy;
      // The speed stays the same; it leaves the way the exit portal faces.
      const float fx = portals[j].ax, fy = portals[j].ay;
      if (fx != 0 || fy != 0) {
        const float speed = sqrtf(b.vx * b.vx + b.vy * b.vy);
        const float len = sqrtf(fx * fx + fy * fy);
        b.vx = speed * fx / len;
        b.vy = speed * fy / len;
      }
      b.portal = portals[j].group + 1;
      b.warped = true;
      return;
    }
  }
}

// The map as it is now: a copy of the level, as bricks break.
struct GolfGrid {
  char* cells;
  uint16_t columns;
  uint8_t rows;  // from the top; the last is the bottom of the map
  char* back;    // the block behind a ramp, or 0 (a cell for each of cells)
  char backing(int16_t col, int16_t row) const {
    if (col < 0 || col >= columns || row < 0 || row >= rows) return 0;
    return back[row * columns + col];
  }
  char at(int16_t col, int16_t row) const {
    if (col < 0 || col >= columns || row < 0 || row >= rows) return '.';
    return cells[row * columns + col];
  }
  // A portal's cell holds the block behind it with the top bit set: drawn, but
  // not solid (nothing compares equal to it). base() takes the bit off.
  char base(int16_t col, int16_t row) const { return at(col, row) & 0x7F; }
  void clear(int16_t col, int16_t row) { cells[row * columns + col] = '.'; }
};

// Grass (dark too), bricks, clouds, sand and wood hold things up.
bool golfSolid(char tile) {
  // Dirt (H) is background: the egg passes through it.
  return tile == 'X' || tile == 'B' || tile == 'C' || tile == 'Y' ||
         tile == '=' || tile == 'D' || tile == 'I';
}

enum : uint8_t { GOLF_GORILLA, GOLF_RED_GORILLA, GOLF_FROG };

// A gorilla or frog. x is its middle and y its feet.
struct GolfFoe {
  bool active;
  bool air;
  uint8_t kind;
  uint8_t wait;  // frog: frames until the next hop
  int8_t dir;    // red gorilla: the way it walks
  float x, y, vy;
  float homeX;
  uint8_t carrier;  // 1 + the gorilla it stands on, 0 for none
};

float golfFoeHalfWidth(uint8_t kind) { return kind == GOLF_FROG ? 10.0f : 8.0f; }
float golfFoeHeight(uint8_t kind) { return kind == GOLF_FROG ? 18.0f : 20.0f; }

bool golfArrowFace(char t, float& fx, float& fy);

// The top of the first tile at or below y that holds up a gorilla or frog,
// under the span left..right: a solid one, or a direction block of any kind.
float golfFloorBelow(const GolfGrid& grid, float left, float right, float y) {
  const int16_t first = static_cast<int16_t>(floorf(left / GOLF_TILE));
  const int16_t last = static_cast<int16_t>(floorf(right / GOLF_TILE));
  for (int16_t r = max<int16_t>(0, static_cast<int16_t>(ceilf(y / GOLF_TILE - 0.001f)));
       r < grid.rows; ++r) {
    for (int16_t c = first; c <= last; ++c) {
      const char tile = grid.at(c, r);
      float fx, fy;
      if (golfSolid(tile) || golfArrowFace(tile, fx, fy)) {
        return r * static_cast<float>(GOLF_TILE);
      }
    }
  }
  return GOLF_NO_FLOOR;
}

// One frame for a gorilla or frog. Normal gorillas stay put and hop now and
// then, red ones also walk back and forth, and frogs jump straight up and down.
void golfFoeStep(GolfFoe& e, const GolfGrid& grid) {
  if (!e.active || e.carrier != 0) return;  // one on a head rides it
  // Against the map they are one tile wide, so a frog in a one-tile shaft is
  // not caught on the blocks either side of it.
  const float half = 8.0f;
  const float height = golfFoeHeight(e.kind);
  const float below =
      golfFloorBelow(grid, e.x - half, e.x + half - 0.01f, e.y);
  const bool standing = e.vy >= 0 && below - e.y < 0.5f;
  if (standing) {
    e.y = below;
    e.vy = 0;
    if (e.kind == GOLF_FROG) {
      if (e.wait > 0) {
        --e.wait;
      } else {
        e.vy = GOLF_FROG_HOP;
        e.wait = 35 + static_cast<uint8_t>(random(40));
      }
    } else if (random(GOLF_GORILLA_HOP_ONE_IN) == 0) {
      e.vy = GOLF_GORILLA_HOP;
    }
  }
  if (e.kind == GOLF_RED_GORILLA) {
    const float next = e.x + e.dir * GOLF_PATROL_SPEED;
    const float lead = next + e.dir * half;
    bool blocked = fabsf(next - e.homeX) > GOLF_PATROL_RANGE || lead < 0 ||
                   lead > grid.columns * static_cast<float>(GOLF_TILE);
    // From the very soles of its feet, so it cannot drift into a ledge.
    for (const float up : {0.01f, height / 2.0f, height - 2.0f}) {
      if (golfSolid(grid.at(static_cast<int16_t>(floorf(lead / GOLF_TILE)),
                            static_cast<int16_t>(floorf((e.y - up) / GOLF_TILE))))) {
        blocked = true;
      }
    }
    // It turns round at a drop rather than walking off, mid-hop too.
    if (golfFloorBelow(grid, next - half, next + half - 0.01f, e.y) -
            golfFloorBelow(grid, e.x - half, e.x + half - 0.01f, e.y) >
        2) {
      blocked = true;
    }
    if (blocked) {
      e.dir = -e.dir;
    } else {
      e.x = next;
    }
  }
  const float was = e.y;
  e.vy += GOLF_FOE_GRAVITY;
  e.y += e.vy;
  if (e.vy < 0) {  // a block over its head stops the rise
    const int16_t row = static_cast<int16_t>(floorf((e.y - height) / GOLF_TILE));
    if (golfSolid(grid.at(static_cast<int16_t>(floorf((e.x - half) / GOLF_TILE)), row)) ||
        golfSolid(grid.at(static_cast<int16_t>(floorf((e.x + half - 0.01f) / GOLF_TILE)), row))) {
      // Never below where it was: a gap lower than it is tall would otherwise
      // push its feet into the floor, and it would fall through.
      e.y = min((row + 1) * static_cast<float>(GOLF_TILE) + height, was);
      e.vy = 0;
    }
  } else {
    const float ground =
        golfFloorBelow(grid, e.x - half, e.x + half - 0.01f, was);
    if (e.y >= ground) {
      e.y = ground;
      e.vy = 0;
    }
  }
  e.air = e.vy != 0;
  if (e.y > grid.rows * GOLF_TILE + 80) e.active = false;
}

// A gorilla or frog knocks the egg away from it, hard. True if it did.
// Gorillas drawn on top of each other in the map stand in a stack: the bottom
// one walks and hops, and the ones above ride on its head.
void golfFoeRide(GolfFoe* foes, uint8_t count) {
  for (uint8_t pass = 0; pass < count; ++pass) {  // a stack is a few high
    bool moved = false;
    for (uint8_t i = 0; i < count; ++i) {
      GolfFoe& e = foes[i];
      if (e.carrier == 0) continue;
      const GolfFoe& under = foes[e.carrier - 1];
      const float y = under.y - golfFoeHeight(under.kind);
      moved |= e.x != under.x || e.y != y;
      e.x = under.x;
      e.y = y;
      e.vy = under.vy;
      e.air = under.air;
      e.active = under.active;
      if (e.kind == GOLF_RED_GORILLA) e.dir = under.dir;
    }
    if (!moved) break;
  }
}

bool golfFoeBounce(GolfBall& b, const GolfFoe& e) {
  const float half = golfFoeHalfWidth(e.kind);
  const float rx = e.x - half, ry = e.y - golfFoeHeight(e.kind);
  const float dx = b.x - constrain(b.x, rx, rx + 2 * half);
  const float dy = b.y - constrain(b.y, ry, e.y);
  const float d2 = dx * dx + dy * dy;
  if (d2 >= GOLF_R * GOLF_R) return false;
  const float d = sqrtf(d2);
  const float nx = d > 0.001f ? dx / d : (b.x >= e.x ? 1.0f : -1.0f);
  const float ny = d > 0.001f ? dy / d : 0.0f;
  b.x += nx * (GOLF_R - d);
  b.y += ny * (GOLF_R - d);
  float speed = sqrtf(b.vx * b.vx + b.vy * b.vy) * 0.9f;
  speed = min(max(speed, GOLF_FOE_BOUNCE), GOLF_MAX_SPEED);
  b.vx = nx * speed;
  b.vy = ny * speed;
  if (e.kind == GOLF_RED_GORILLA) b.vx += e.dir * GOLF_PATROL_SPEED;
  b.thrust = 0;
  b.bounced = true;
  return true;
}

// True if the egg is running into this brick fast enough to break it.
bool golfRams(const GolfBall& b, float rx, float ry, float rw, float rh) {
  const float dx = b.x - constrain(b.x, rx, rx + rw);
  const float dy = b.y - constrain(b.y, ry, ry + rh);
  const float d2 = dx * dx + dy * dy;
  if (d2 >= GOLF_R * GOLF_R) return false;
  const float d = sqrtf(d2);
  const float nx = d > 0.001f ? dx / d : 0.0f;
  const float ny = d > 0.001f ? dy / d : -1.0f;
  return -(b.vx * nx + b.vy * ny) > GOLF_BRICK_SPEED;
}

// Push the egg out of one solid rectangle, bouncing it. True if it is now
// being held up by it. Soft ones (sand) take the bounce out of a fall.
// On a ramp it rolls instead: a bigger knock is still a roll, and the egg keeps
// its speed along the slope.
bool golfBounceOff(GolfBall& b, float nx, float ny, float push, bool soft,
                   bool ramp = false) {
  b.x += nx * push;
  b.y += ny * push;
  if (ny < -0.7f && b.vy >= 0) b.thrust = 0;
  const float vn = b.vx * nx + b.vy * ny;
  if (vn >= 0) return ny < -0.7f;
  const float tx = b.vx - vn * nx, ty = b.vy - vn * ny;
  if (-vn > (ramp ? 3.0f : 1.2f)) {  // a bounce
    // The ground deadens a fall much more than a wall turns the egg back.
    const float spring = ny < -0.7f ? (soft ? 0.0f : 0.28f) : 0.45f;
    const float keep = ramp ? 0.99f : 0.92f;
    b.vx = tx * keep - spring * vn * nx;
    b.vy = ty * keep - spring * vn * ny;
  } else {  // rolling: golfFrame slows it, once a frame
    b.vx = tx;
    b.vy = ty;
  }
  return ny < -0.7f;
}

bool golfHit(GolfBall& b, float rx, float ry, float rw, float rh,
             bool soft = false) {
  const float dx = b.x - constrain(b.x, rx, rx + rw);
  const float dy = b.y - constrain(b.y, ry, ry + rh);
  const float d2 = dx * dx + dy * dy;
  if (d2 >= GOLF_R * GOLF_R) return false;
  const float d = sqrtf(d2);
  const float nx = d > 0.001f ? dx / d : 0.0f;
  const float ny = d > 0.001f ? dy / d : -1.0f;
  return golfBounceOff(b, nx, ny, GOLF_R - d, soft);
}

// Ramps are the part of a tile below a sloping line. Written for a slope that
// rises to the right, the surface of tile-space is y = y0 - m * x (y down);
// the mirror ones fall to the right. '/' and '\\' are 45 degrees, a, b, c and d
// are gentle (two tiles side by side make a rise of one) and j, k, m and n are
// steep (two tiles stacked make a rise of two).
struct GolfSlope {
  float y0, m;
  bool mirror;
};

bool golfSlope(char t, GolfSlope& s) {
  switch (t) {
    case '/': s = {16, 1, false}; return true;
    case '\\': s = {16, 1, true}; return true;
    case 'a': s = {16, 0.5f, false}; return true;
    case 'b': s = {8, 0.5f, false}; return true;
    case 'c': s = {8, 0.5f, true}; return true;
    case 'd': s = {16, 0.5f, true}; return true;
    case 'j': s = {16, 2, false}; return true;
    case 'k': s = {32, 2, false}; return true;
    case 'm': s = {16, 2, true}; return true;
    case 'n': s = {32, 2, true}; return true;
    default: return false;
  }
}

// Push the egg out of a ramp tile whose top left is (tx, ty), and let it slide
// down. True if the ramp is holding it up (even a steep one does, if it can).
// closed: bits 1 left, 2 right and 4 below are set where the next tile is solid
// or another ramp, so the egg does not catch on the seam between them.
bool golfHitRamp(GolfBall& b, float tx, float ty, const GolfSlope& s,
                 uint8_t closed) {
  const float len = sqrtf(1 + s.m * s.m);
  const float faceX = (s.mirror ? s.m : -s.m) / len, faceY = -1 / len;
  const auto side = [&](float x, float y) {  // 0 or more: under the surface
    return y - (s.y0 - s.m * (s.mirror ? 16 - x : x));
  };
  // The tile's square cut by the slope: up to five corners.
  float vx[8], vy[8];
  uint8_t n = 0;
  const float cx[4] = {0, 16, 16, 0}, cy[4] = {0, 0, 16, 16};
  for (uint8_t i = 0; i < 4; ++i) {
    const uint8_t j = (i + 1) % 4;
    const float fi = side(cx[i], cy[i]), fj = side(cx[j], cy[j]);
    if (fi >= 0) {
      vx[n] = tx + cx[i];
      vy[n++] = ty + cy[i];
    }
    if ((fi >= 0) != (fj >= 0)) {
      const float at = fi / (fi - fj);
      vx[n] = tx + cx[i] + at * (cx[j] - cx[i]);
      vy[n++] = ty + cy[i] + at * (cy[j] - cy[i]);
    }
  }
  if (n < 3) return false;
  float area = 0;
  for (uint8_t i = 0; i < n; ++i) {
    const uint8_t j = (i + 1) % n;
    area += vx[i] * vy[j] - vx[j] * vy[i];
  }
  if (fabsf(area) < 0.01f) return false;
  bool inside = true;
  float nearest2 = 1e9f, nearX = 0, nearY = 0;
  for (uint8_t i = 0; i < n; ++i) {
    const uint8_t j = (i + 1) % n;
    const float ex = vx[j] - vx[i], ey = vy[j] - vy[i];
    const float px = b.x - vx[i], py = b.y - vy[i];
    if ((ex * py - ey * px) * area < 0) inside = false;
    const float edge2 = ex * ex + ey * ey;
    if (edge2 < 0.0001f) continue;
    // Only the slope itself, and the sides that face open air, push the egg.
    if (fabsf(ex) < 0.001f) {
      if ((vx[i] < tx + 8 ? closed & 1 : closed & 2) != 0) continue;
    } else if (fabsf(ey) < 0.001f) {
      if (vy[i] < ty + 8 || (closed & 4) != 0) continue;
    }
    const float along = constrain((px * ex + py * ey) / edge2, 0.0f, 1.0f);
    const float dx = px - along * ex, dy = py - along * ey;
    if (dx * dx + dy * dy < nearest2) {
      nearest2 = dx * dx + dy * dy;
      nearX = dx;
      nearY = dy;
    }
  }
  float nx = faceX, ny = faceY, push;
  if (inside) {  // its middle is under the surface: out along the face
    const float depth = (b.x - (tx + (s.mirror ? 16 : 0))) * faceX +
                        (b.y - (ty + s.y0)) * faceY;
    push = GOLF_R - depth;
  } else {
    if (nearest2 >= GOLF_R * GOLF_R) return false;
    const float d = sqrtf(nearest2);
    if (d > 0.001f) {
      nx = nearX / d;
      ny = nearY / d;
    }
    push = GOLF_R - d;
  }
  golfBounceOff(b, nx, ny, push, false, true);
  return ny < -0.4f;
}

// Direction blocks (R L U V, and the same in lower case where they are grassy)
// stop the egg on one face only, the one the arrow points away from: R on its
// right (so the egg cannot go left through it), L on its left, U on top (stand
// on it) and V underneath. Every other way the egg passes through.
bool golfArrowFace(char t, float& fx, float& fy) {
  switch (t) {
    case 'R': case 'r': fx = 1; fy = 0; return true;
    case 'L': case 'l': fx = -1; fy = 0; return true;
    case 'U': case 'u': fx = 0; fy = -1; return true;
    case 'V': case 'v': fx = 0; fy = 1; return true;
    default: return false;
  }
}

bool golfHitOneWay(GolfBall& b, float rx, float ry, float fx, float fy) {
  const float dx = b.x - constrain(b.x, rx, rx + GOLF_TILE);
  const float dy = b.y - constrain(b.y, ry, ry + GOLF_TILE);
  const float d2 = dx * dx + dy * dy;
  if (d2 >= GOLF_R * GOLF_R) return false;
  const float d = sqrtf(d2);
  const float nx = d > 0.001f ? dx / d : fx;
  const float ny = d > 0.001f ? dy / d : fy;
  if (nx * fx + ny * fy < 0.7f) return false;     // not against that face
  if (b.vx * fx + b.vy * fy > 0.5f) return false;  // going the free way
  return golfBounceOff(b, nx, ny, GOLF_R - d, false);
}

// One frame of flight; true if something is under the egg.
bool golfFrame(GolfBall& b, GolfGrid& grid, const GolfHole* holes,
               const GolfFoe* foes) {
  const float width = grid.columns * GOLF_TILE;
  bool grounded = false;
  bool sandy = false;
  bool ramped = false;
  bool darky = false;
  bool icy = false;
  GolfSlope slope;
  float faceX = 0, faceY = 0;
  b.broke = 0;
  b.bounced = false;
  b.drowned = false;
  b.falling = false;
  if (b.thrust > 0) {
    --b.thrust;
    if (!b.flat) b.vy -= GOLF_THRUST_UP * (b.weak ? 0.5f : 1.0f);
    b.vx += b.side * GOLF_THRUST_ACROSS;
  }
  b.vx = constrain(b.vx * (b.ice ? GOLF_ICE_DRAG : GOLF_DRAG), -GOLF_MAX_SPEED, GOLF_MAX_SPEED);
  b.vy = constrain(b.vy + GOLF_GRAVITY, -GOLF_MAX_RISE, GOLF_MAX_FALL);
  for (uint8_t step = 0; step < GOLF_STEPS; ++step) {
    b.x += b.vx / GOLF_STEPS;
    b.y += b.vy / GOLF_STEPS;
    if (b.x < GOLF_R) {
      b.x = GOLF_R;
      b.vx = fabsf(b.vx) * 0.5f;
    }
    if (b.x > width - GOLF_R) {
      b.x = width - GOLF_R;
      b.vx = -fabsf(b.vx) * 0.5f;
    }
    const int16_t col = static_cast<int16_t>(b.x) / GOLF_TILE;
    const int16_t row = static_cast<int16_t>(floorf(b.y / GOLF_TILE));
    if (grid.at(col, row) == '~') b.drowned = true;  // water, not solid
    // A waterfall drags down any egg that touches it (not solid either), even
    // one behind a ramp.
    const auto fall = [&grid](int16_t c, int16_t r) {
      return grid.at(c, r) == 'w' || grid.backing(c, r) == 'w';
    };
    if (fall(static_cast<int16_t>(b.x - GOLF_R) / GOLF_TILE, row) ||
        fall(static_cast<int16_t>(b.x + GOLF_R) / GOLF_TILE, row) ||
        fall(col, static_cast<int16_t>(floorf((b.y - GOLF_R) / GOLF_TILE))) ||
        fall(col, static_cast<int16_t>(floorf((b.y + GOLF_R) / GOLF_TILE))) ||
        fall(col, row)) {
      b.falling = true;
      // Only the fall changes: a steady extra pull down, sideways is left alone.
      b.vy = min(b.vy + GOLF_WATERFALL_PULL / GOLF_STEPS, GOLF_MAX_FALL);
    }
    for (int16_t r = row - 1; r <= row + 1; ++r) {
      for (int16_t c = col - 1; c <= col + 1; ++c) {
        const char tile = grid.at(c, r);
        const float tx = c * GOLF_TILE, ty = r * GOLF_TILE;
        if (tile == 'B' && golfRams(b, tx, ty, GOLF_TILE, GOLF_TILE)) {
          // Run into hard enough, a brick breaks and slows the egg.
          grid.clear(c, r);
          b.vx *= GOLF_BRICK_SLOW;
          b.vy *= GOLF_BRICK_SLOW;
          ++b.broke;
        } else if (golfArrowFace(tile, faceX, faceY)) {
          grounded |= golfHitOneWay(b, tx, ty, faceX, faceY);
        } else if (golfSlope(tile, slope)) {
          const auto shut = [&grid](int16_t cc, int16_t rr) {
            GolfSlope other;
            const char t = grid.at(cc, rr);
            return golfSolid(t) || golfSlope(t, other);
          };
          const uint8_t closed = (shut(c - 1, r) ? 1 : 0) |
                                 (shut(c + 1, r) ? 2 : 0) |
                                 (shut(c, r + 1) ? 4 : 0);
          const bool held = golfHitRamp(b, tx, ty, slope, closed);
          grounded |= held;
          ramped |= held;
        } else if (golfSolid(tile)) {
          const bool soft = tile == 'Y' || tile == 'D';
          const bool held = golfHit(b, tx, ty, GOLF_TILE, GOLF_TILE, soft);
          grounded |= held;
          if (tile == 'Y' && held) sandy = true;
          if (tile == 'D' && held) darky = true;
          if (tile == 'I' && held) icy = true;
        }
      }
    }
    // The cup: a lip each side and a floor.
    for (uint8_t i = 0; i < 2; ++i) {
      if (!holes[i].active) continue;
      const GolfHole& hole = holes[i];
      grounded |= golfHit(b, hole.x, hole.y, 4, 16);
      grounded |= golfHit(b, hole.x + 28, hole.y, 4, 16);
      grounded |= golfHit(b, hole.x, hole.y + 14, 32, 2);
    }
    for (uint8_t i = 0; i < GOLF_MAX_FOES; ++i) {
      if (foes[i].active) golfFoeBounce(b, foes[i]);
    }
  }
  b.sand = sandy;
  b.dark = darky;
  b.ice = icy;
  b.ramp = ramped;
  if (grounded) {
    b.vx *= sandy ? GOLF_SAND_DRAG : icy ? GOLF_ICE_DRAG : GOLF_ROLL_DRAG;
  }
  return grounded;
}

// ---- Flashy Golf terrain ---------------------------------------------------
// Grass, sand, cloud, dirt and wood join up and shade as in Flashy Birds (see
// drawGround() in super_flashy_birds.cpp); tools/golf_editor.py draws the same.
constexpr uint8_t GOLF_JOIN_UP = 1;
constexpr uint8_t GOLF_JOIN_DOWN = 2;
constexpr uint8_t GOLF_JOIN_LEFT = 4;
constexpr uint8_t GOLF_JOIN_RIGHT = 8;
constexpr uint8_t GOLF_PORTAL_RGB[9][3] = {
    {60, 160, 255}, {255, 150, 40}, {70, 210, 90},  {230, 70, 200}, {250, 230, 60},
    {60, 220, 220}, {240, 70, 70},  {150, 100, 240}, {240, 240, 240}};

// What a cell is to the tiles around it: X grass, Y sand, C cloud, H dirt,
// W white background, B brick, = wood, ~ water, a ramp's own letter, or 0 for
// open sky. D is dark green grass. Direction blocks are R L U V,
// or r l u v where they are grassy. A hole looks like
// dark grass or sand if it touches some (beside it or under it), and like
// grass if not.
char golfLook(const GolfGrid& g, int16_t col, int16_t row) {
  const char t = g.base(col, row);
  if (t == 'F' || t == 'Q') {
    const int16_t left = g.at(col - 1, row) == t ? col - 1 : col;
    const char around[4] = {g.at(left - 1, row), g.at(left + 2, row),
                            g.at(left, row + 1), g.at(left + 1, row + 1)};
    for (const char c : around) {
      if (c == 'D') return 'D';  // dark grass wins over sand
    }
    for (const char c : around) {
      if (c == 'Y') return 'Y';
    }
    return 'X';
  }
  GolfSlope slope;
  float fx, fy;
  if (t == 'h') return 'H';  // dirt background: looks like dirt, not solid
  return t == 'X' || t == 'Y' || t == 'D' || t == 'I' || t == 'C' || t == 'H' ||
                 t == 'W' || t == 'B' || t == '=' || t == '~' || t == 'w' ||
                 golfSlope(t, slope) || golfArrowFace(t, fx, fy)
             ? t
             : 0;
}

bool golfGrassy(char look) {
  return look == 'X' || look == 'Y' || look == 'D' || look == 'I';
}

bool golfSky(const GolfGrid& g, int16_t col, int16_t row) {
  if (col < 0 || col >= g.columns || row < 0 || row >= g.rows) return false;
  return golfLook(g, col, row) == 0;
}

// The sides of a ramp tile that its fill reaches along their whole length
// (GOLF_JOIN_LEFT, RIGHT and DOWN; its top never is): grass beside it there
// joins up with it.
uint8_t golfRampEdges(char t) {
  GolfSlope s;
  if (!golfSlope(t, s)) return 0;
  const float atLeft = s.mirror ? s.y0 - 16 * s.m : s.y0;
  const float atRight = s.mirror ? s.y0 : s.y0 - 16 * s.m;
  uint8_t edges = 0;
  if (atLeft <= 0) edges |= GOLF_JOIN_LEFT;
  if (atRight <= 0) edges |= GOLF_JOIN_RIGHT;
  if (max(atLeft, atRight) <= 16) edges |= GOLF_JOIN_DOWN;
  return edges;
}

// Whether the pixel (px, py) of a ramp tile is filled, not sky above its slope.
bool golfRampFilled(char t, int16_t px, int16_t py) {
  GolfSlope s;
  if (!golfSlope(t, s)) return false;
  const float across = (s.mirror ? 15 - px : px) + 0.5f;
  return py + 0.5f - (s.y0 - s.m * across) >= 0;
}

// A grass or cloud tile redrawn where it meets another of its kind.
void golfJoin(const uint16_t* art, uint8_t joins, uint16_t* out) {
  const uint16_t base = pgm_read_word(&art[7 * 16 + 2]);
  const uint16_t stripe = pgm_read_word(&art[7 * 16 + 8]);
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      uint16_t color = pgm_read_word(&art[y * 16 + x]);
      if (((joins & GOLF_JOIN_UP) && y <= 4) ||
          ((joins & GOLF_JOIN_DOWN) && y >= 11)) {
        color = (x + y + 3) % 16 < 5 ? stripe : base;
      } else if (y >= 11 && y <= 14 &&
                 (((joins & GOLF_JOIN_LEFT) && x < 2) ||
                  ((joins & GOLF_JOIN_RIGHT) && x >= 14))) {
        color = pgm_read_word(&art[y * 16 + (x + 8) % 16]);
      }
      out[y * 16 + x] = color;
    }
  }
}

// Darken a background tile along the edges and corners that meet the sky. If
// grass shades it from above, only what is darker still is drawn.
void golfSkyShade(TFT_eSPI& d, const GolfGrid& g, int16_t col, int16_t row,
                  int16_t x, int16_t y, const uint16_t* art, bool underGrass) {
  int8_t sideC[8], sideR[8];
  uint8_t count = 0;
  for (int8_t dr = -1; dr <= 1; ++dr) {
    for (int8_t dc = -1; dc <= 1; ++dc) {
      if ((dc != 0 || dr != 0) && golfSky(g, col + dc, row + dr)) {
        sideC[count] = dc;
        sideR[count] = dr;
        ++count;
      }
    }
  }
  if (count == 0 || art == nullptr) return;
  for (int16_t py = 0; py < 16; ++py) {
    const uint8_t already = underGrass && py < 9 ? (py < 5 ? 2 : 1) : 0;
    for (int16_t px = 0; px < 16; ++px) {
      int16_t nearest = 16;
      for (uint8_t i = 0; i < count; ++i) {
        const int16_t dx = sideC[i] < 0 ? px : sideC[i] > 0 ? 15 - px : 0;
        const int16_t dy = sideR[i] < 0 ? py : sideR[i] > 0 ? 15 - py : 0;
        nearest = min<int16_t>(nearest, max(dx, dy));
      }
      const uint8_t depth = nearest < 3 ? 2 : nearest < 6 ? 1 : 0;
      if (depth <= already) continue;
      const uint16_t color = pgm_read_word(&art[py * 16 + px]);
      if (color == SFB_TRANSPARENT) continue;
      const uint16_t keep = depth == 2 ? 9 : 12;  // sixteenths of the light
      const uint16_t r = ((color >> 11) * keep) >> 4;
      const uint16_t gr = (((color >> 5) & 0x3F) * keep) >> 4;
      const uint16_t b = ((color & 0x1F) * keep) >> 4;
      d.drawPixel(x + px, y + py, (r << 11) | (gr << 5) | b);
    }
  }
}

// A pixel inside a wood beam: the middle color, with now and then a lighter or
// darker one that stays put (it depends only on where it is in the map).
uint16_t golfWoodInside(uint16_t middle, uint32_t x, uint32_t y) {
  uint32_t h = x * 374761393u + y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  const uint32_t roll = (h ^ (h >> 16)) % 14;
  if (roll > 1) return middle;
  const int sixteenths = roll == 0 ? 21 : 11;  // lighter, darker
  const int r = min(31, (middle >> 11) * sixteenths / 16);
  const int gr = min(63, ((middle >> 5) & 0x3F) * sixteenths / 16);
  const int b = min(31, (middle & 0x1F) * sixteenths / 16);
  return (r << 11) | (gr << 5) | b;
}

// Wood runs along the longer line of wood through it.
bool golfWoodVertical(const GolfGrid& g, int16_t col, int16_t row) {
  int across = 0, upright = 0;
  for (int16_t c = col - 1; g.base(c, row) == '='; --c) ++across;
  for (int16_t c = col + 1; g.base(c, row) == '='; ++c) ++across;
  for (int16_t r = row - 1; g.base(col, r) == '='; --r) ++upright;
  for (int16_t r = row + 1; g.base(col, r) == '='; ++r) ++upright;
  return upright > across;
}

// Wood next to wood running the same way reads as one thick beam: the light
// edge stays on the top (or left) of the whole, the dark one on the bottom (or
// right), and what is between is speckled.
void golfWoodArt(const GolfGrid& g, int16_t col, int16_t row, uint16_t* out) {
  const bool vertical = golfWoodVertical(g, col, row);
  const auto joins = [&](int16_t c, int16_t r) {
    return g.base(c, r) == '=' && golfWoodVertical(g, c, r) == vertical;
  };
  const bool light = vertical ? joins(col - 1, row) : joins(col, row - 1);
  const bool dark = vertical ? joins(col + 1, row) : joins(col, row + 1);
  const uint16_t middle = pgm_read_word(&sfbWood[3 * 16]);  // a plain row
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      const int along = vertical ? y : x;
      const int across = vertical ? x : y;
      out[y * 16 + x] = (light && across < 8) || (dark && across >= 8)
                            ? golfWoodInside(middle, col * 16 + x, row * 16 + y)
                            : pgm_read_word(&sfbWood[across * 16 + along]);
    }
  }
}

// One map cell with its top left at (x, y) on the screen.
void drawGolfTile(TFT_eSPI& d, const GolfGrid& g, int16_t col, int16_t row,
                  int16_t x, int16_t y, char as = 0) {
  const char look = as != 0 ? as : golfLook(g, col, row);
  if (look == 0) return;
  GolfSlope slope;
  float arrowX, arrowY;
  uint16_t buffer[16 * 16];
  uint16_t dark[16 * 16];
  if (look == 'X' || look == 'Y' || look == 'D' || look == 'I' || look == 'C') {
    const uint16_t* art = look == 'X' || look == 'D' || look == 'I' ? sfbGrass
                          : look == 'Y'              ? sfbYellowGrass
                                                     : sfbCloud;
    if (art == nullptr) return;
    if (look == 'D') {  // the same grass, darker
      for (int i = 0; i < 16 * 16; ++i) {
        const uint16_t c = pgm_read_word(&art[i]);
        dark[i] = c == SFB_TRANSPARENT
                      ? c
                      : ((((c >> 11) * 7) >> 4) << 11) |
                            (((((c >> 5) & 0x3F) * 7) >> 4) << 5) |
                            (((c & 0x1F) * 7) >> 4);
      }
      art = dark;
    }
    if (look == 'I') art = GOLF_ICE_TILE;  // its own picture
    const uint8_t joins =
        (golfLook(g, col, row - 1) == look ? GOLF_JOIN_UP : 0) |
        (golfLook(g, col, row + 1) == look ? GOLF_JOIN_DOWN : 0) |
        (golfLook(g, col - 1, row) == look ? GOLF_JOIN_LEFT : 0) |
        (golfLook(g, col + 1, row) == look ? GOLF_JOIN_RIGHT : 0);
    // Grass also joins a ramp that fills the side it touches.
    uint8_t viaRamp = 0;
    if (look == 'X') {
      if (golfRampEdges(g.at(col - 1, row)) & GOLF_JOIN_RIGHT) {
        viaRamp |= GOLF_JOIN_LEFT;
      }
      if (golfRampEdges(g.at(col + 1, row)) & GOLF_JOIN_LEFT) {
        viaRamp |= GOLF_JOIN_RIGHT;
      }
      if (golfRampEdges(g.at(col, row - 1)) & GOLF_JOIN_DOWN) {
        viaRamp |= GOLF_JOIN_UP;
      }
    }
    const uint8_t joined = joins | viaRamp;
    if (joined != 0) golfJoin(art, joined, buffer);
    drawArt(d, x, y, 16, 16, joined != 0 ? buffer : art);
    if (look == 'C') return;  // the cloud picture has its own edges
    // A black outline on the sides and bottom that touch no other grass, and
    // on the top where something covers it.
    const char above = golfLook(g, col, row - 1);
    float fx, fy;
    if (above == 'H' || above == '=' || above == 'B' ||
        golfArrowFace(above, fx, fy)) {
      d.drawFastHLine(x, y, 16, TFT_BLACK);
    }
    if (!golfGrassy(golfLook(g, col, row + 1))) {
      d.drawFastHLine(x, y + 15, 16, TFT_BLACK);
    }
    if (!golfGrassy(golfLook(g, col - 1, row)) && !(viaRamp & GOLF_JOIN_LEFT)) {
      d.drawFastVLine(x, y, 16, TFT_BLACK);
    }
    if (!golfGrassy(golfLook(g, col + 1, row)) &&
        !(viaRamp & GOLF_JOIN_RIGHT)) {
      d.drawFastVLine(x + 15, y, 16, TFT_BLACK);
    }
  } else if (look == 'H' || look == 'W') {
    const uint16_t* art = look == 'H' ? sfbDirt : sfbCloudBackground;
    drawArt(d, x, y, 16, 16, art);
    // Grass shades the dirt right under it.
    const bool under = look == 'H' && golfGrassy(golfLook(g, col, row - 1));
    if (under) drawArt(d, x, y, 16, 16, sfbDirtShadow);
    golfSkyShade(d, g, col, row, x, y, art, under);
  } else if (look == 'B') {
    drawArt(d, x, y, 16, 16, sfbBox);
  } else if (golfArrowFace(look, arrowX, arrowY)) {
    // Grassy ones (lower case) touch grass, or another grassy one.
    const bool grassy = look >= 'a';
    const uint16_t* const plain[] = {sfbArrowRight, sfbArrowLeft, sfbArrowUp,
                                     sfbArrowDown};
    const uint16_t* const green[] = {sfbGrassyArrowRight, sfbGrassyArrowLeft,
                                     sfbGrassyArrowUp, sfbGrassyArrowDown};
    const uint8_t way = arrowX > 0 ? 0 : arrowX < 0 ? 1 : arrowY < 0 ? 2 : 3;
    drawArt(d, x, y, 16, 16, (grassy ? green : plain)[way]);
  } else if (golfSlope(look, slope)) {
    // A ramp is grass below its slope, with a black edge along it.
    if (sfbGrass == nullptr) return;
    // The block behind it, where the ramp leaves the tile open.
    if (g.backing(col, row) != 0) {
      drawGolfTile(d, g, col, row, x, y, g.backing(col, row));
    }
    // Where its fill reaches the whole side that touches a grass block, the
    // two join up.
    const uint8_t full = golfRampEdges(look);
    uint8_t rampJoins = 0;
    if ((full & GOLF_JOIN_LEFT) && golfLook(g, col - 1, row) == 'X') {
      rampJoins |= GOLF_JOIN_LEFT;
    }
    if ((full & GOLF_JOIN_RIGHT) && golfLook(g, col + 1, row) == 'X') {
      rampJoins |= GOLF_JOIN_RIGHT;
    }
    if ((full & GOLF_JOIN_DOWN) && golfLook(g, col, row + 1) == 'X') {
      rampJoins |= GOLF_JOIN_DOWN;
    }
    const uint16_t* grass = sfbGrass;
    if (rampJoins != 0) {
      golfJoin(sfbGrass, rampJoins, buffer);
      grass = buffer;
    }
    // Stacked pieces carry on into each other: the grass's lip and bottom edge
    // are left out where the fill goes on above or below, as with a join.
    const char over = golfLook(g, col, row - 1), under = golfLook(g, col, row + 1);
    const uint16_t bodyBase = pgm_read_word(&sfbGrass[7 * 16 + 2]);
    const uint16_t bodyStripe = pgm_read_word(&sfbGrass[7 * 16 + 8]);
    for (int16_t py = 0; py < 16; ++py) {
      for (int16_t px = 0; px < 16; ++px) {
        const float across = (slope.mirror ? 15 - px : px) + 0.5f;
        const float depth = py + 0.5f - (slope.y0 - slope.m * across);
        if (depth < 0) continue;
        const bool above = py > 0 ? golfRampFilled(look, px, py - 1)
                                  : golfRampFilled(over, px, 15);
        const bool below = py < 15 ? golfRampFilled(look, px, py + 1)
                           : under == 'X' || golfRampFilled(under, px, 0);
        uint16_t color;
        if (depth < max(1.0f, slope.m)) {
          color = TFT_BLACK;
        } else if ((above && py <= 4) || (below && py >= 11)) {
          color = (px + py + 3) % 16 < 5 ? bodyStripe : bodyBase;
        } else {
          color = pgm_read_word(&grass[py * 16 + px]);
        }
        if (color != SFB_TRANSPARENT) d.drawPixel(x + px, y + py, color);
      }
    }
  } else if (look == 'w') {
    // Waterfall: pale streaks running down, foam where it starts.
    d.fillRect(x, y, 16, 16, d.color565(70, 150, 235));
    const uint16_t streak = d.color565(190, 230, 255);
    const uint32_t phase = millis() / 40;
    for (int16_t px = 1; px < 16; px += 4) {
      const int16_t shift = static_cast<int16_t>((phase * (1 + (px >> 2)) + px * 5) % 16);
      d.fillRect(x + px, y + shift, 1, 6, streak);
      if (shift > 10) d.fillRect(x + px, y, 1, shift - 10, streak);
    }
    if (golfLook(g, col, row - 1) != 'w' && g.backing(col, row - 1) != 'w') d.fillRect(x, y, 16, 2, d.color565(235, 245, 255));
  } else if (look == '~') {
    // Water: its top tile has a rippling light edge.
    d.fillRect(x, y, 16, 16, d.color565(40, 110, 220));
    if (golfLook(g, col, row - 1) != '~') {
      const uint16_t light = d.color565(150, 210, 255);
      d.fillRect(x, y, 16, 2, light);
      const uint32_t phase = millis() / 180;
      for (int16_t px = 0; px < 16; ++px) {
        if (((px / 2 + phase) & 3) == 0) d.drawPixel(x + px, y + 2, light);
      }
    }
  } else if (sfbWood != nullptr) {
    golfWoodArt(g, col, row, buffer);
    drawArt(d, x, y, 16, 16, buffer);
  }
}

// A portal: an oval ring in its own color with a speck circling the opening,
// as big as the group of tiles it is made of.
void drawGolfPortal(TFT_eSPI& d, int16_t cx, int16_t cy, const GolfPortal& p) {
  const uint8_t* rgb = GOLF_PORTAL_RGB[(p.id + 8) % 9];
  const uint16_t color = d.color565(rgb[0], rgb[1], rgb[2]);
  // Upright when it is taller than wide or the open air is beside it; lying
  // down when wider, or when the air is above or below. The dark opening is
  // shifted toward the air.
  const bool lying = p.w != p.h ? p.w > p.h : abs(p.ay) > abs(p.ax);
  const int16_t rx = lying ? p.w / 2 : p.w / 2 - 2;
  const int16_t ry = lying ? p.h / 2 - 2 : p.h / 2;
  d.fillEllipse(cx, cy, rx, ry, color);
  const int16_t ox = p.ax * 2, oy = p.ay * 2;
  d.fillEllipse(cx + ox, cy + oy, rx - 3, ry - 3, TFT_BLACK);
  const float angle = millis() / 160.0f + p.id;
  const float sx = (rx - 3) * 0.6f, sy = (ry - 3) * 0.6f;
  d.fillRect(cx + ox + lroundf(cosf(angle) * sx) - 1,
             cy + oy + lroundf(sinf(angle) * sy) - 1, 2, 2, TFT_WHITE);
}

// The golf egg turned by `angle` about its middle, at (cx, cy).
void drawGolfEgg(TFT_eSPI& d, int16_t cx, int16_t cy, float angle,
                 const uint16_t* art) {
  const float c = cosf(angle), s = sinf(angle);
  constexpr int16_t R = 13;  // reaches the corners of the 20 x 16 picture
  for (int16_t dy = -R; dy <= R; ++dy) {
    for (int16_t dx = -R; dx <= R; ++dx) {
      const int16_t sx = static_cast<int16_t>(floorf(c * dx + s * dy + GOLF_ART_W / 2.0f));
      const int16_t sy = static_cast<int16_t>(floorf(-s * dx + c * dy + 8.0f));
      if (sx < 0 || sx >= GOLF_ART_W || sy < 0 || sy >= 16) continue;
      const uint16_t color = pgm_read_word(&art[sy * GOLF_ART_W + sx]);
      if (color != SFB_TRANSPARENT) d.drawPixel(cx + dx, cy + dy, color);
    }
  }
}

void golfStar(TFT_eSPI& d, int16_t x, int16_t y, int16_t r, uint16_t color,
              bool filled) {
  int16_t px[10], py[10];
  for (uint8_t i = 0; i < 10; ++i) {
    const float angle = i * 3.14159f / 5 - 3.14159f / 2;
    const float reach = i % 2 == 0 ? r : r * 0.45f;
    px[i] = x + lroundf(cosf(angle) * reach);
    py[i] = y + lroundf(sinf(angle) * reach);
  }
  for (uint8_t i = 0; i < 10; ++i) {
    const uint8_t j = (i + 1) % 10;
    if (filled) d.fillTriangle(x, y, px[i], py[i], px[j], py[j], color);
    d.drawLine(px[i], py[i], px[j], py[j], filled ? TFT_BLACK : color);
  }
}

// The fewest flaps each hole has been finished in, 0 if never; kept in flash.
uint16_t loadGolfBest(uint8_t level) {
  char key[8];
  snprintf(key, sizeof(key), "best%u", level);
  Preferences preferences;
  preferences.begin("golf", true);
  const uint16_t best = preferences.getUShort(key, 0);
  preferences.end();
  return best;
}

void saveGolfBest(uint8_t level, uint16_t best) {
  char key[8];
  snprintf(key, sizeof(key), "best%u", level);
  Preferences preferences;
  preferences.begin("golf", false);
  preferences.putUShort(key, best);
  preferences.end();
}

// A golden egg in a hole. Its key is its place in the map, so the record of the
// ones won stays right when a map is added to.
struct GolfEgg {
  uint16_t key;  // row * 512 + column
  bool got;      // touched this time
  bool saved;    // won before: drawn silver
};

// The keys of the eggs won in a hole.
std::vector<uint16_t> loadGolfEggs(uint8_t level) {
  char key[8];
  snprintf(key, sizeof(key), "egg%u", level);
  Preferences preferences;
  preferences.begin("golf", true);
  std::vector<uint16_t> won(preferences.getBytesLength(key) / sizeof(uint16_t));
  if (!won.empty()) {
    preferences.getBytes(key, won.data(), won.size() * sizeof(uint16_t));
  }
  preferences.end();
  return won;
}

void saveGolfEggs(uint8_t level, const std::vector<GolfEgg>& eggs) {
  std::vector<uint16_t> won;
  bool more = false;
  for (const GolfEgg& egg : eggs) {
    if (egg.got || egg.saved) won.push_back(egg.key);
    more |= egg.got && !egg.saved;
  }
  if (!more) return;
  char key[8];
  snprintf(key, sizeof(key), "egg%u", level);
  Preferences preferences;
  preferences.begin("golf", false);
  preferences.putBytes(key, won.data(), won.size() * sizeof(uint16_t));
  preferences.end();
}

bool golfEggWon(const std::vector<uint16_t>& won, uint16_t key) {
  for (const uint16_t one : won) {
    if (one == key) return true;
  }
  return false;
}

// A collectible egg `size` square with its top left at (x, y): gold, silver
// once already won, or dark for one still missing.
enum class EggShade : uint8_t { Gold, Silver, Dark };

void drawGolfPrize(TFT_eSPI& d, int16_t x, int16_t y, EggShade shade,
                   int16_t size = 16) {
  if (sfbGoldEgg == nullptr) return;
  for (int16_t dy = 0; dy < size; ++dy) {
    for (int16_t dx = 0; dx < size; ++dx) {
      uint16_t color = sfbGoldEgg[dy * 16 / size * 16 + dx * 16 / size];
      if (color == SFB_TRANSPARENT) continue;
      if (shade == EggShade::Silver) {
        const uint16_t light = (((color >> 11) * 2) * 3 +
                                ((color >> 5) & 0x3F) * 6 +
                                (color & 0x1F) * 2) /
                               11;
        color = ((light >> 1) << 11) | (light << 5) | (light >> 1);
      } else if (shade == EggShade::Dark) {
        color = (((color >> 11) * 2 / 5) << 11) |
                ((((color >> 5) & 0x3F) * 2 / 5) << 5) | ((color & 0x1F) * 2 / 5);
      }
      d.drawPixel(x + dx, y + dy, color);
    }
  }
}

// Whether a hole's secret exit has been gone into.
bool loadGolfSecret(uint8_t level) {
  char key[8];
  snprintf(key, sizeof(key), "sec%u", level);
  Preferences preferences;
  preferences.begin("golf", true);
  const bool found = preferences.getBool(key, false);
  preferences.end();
  return found;
}

void saveGolfSecret(uint8_t level) {
  char key[8];
  snprintf(key, sizeof(key), "sec%u", level);
  Preferences preferences;
  preferences.begin("golf", false);
  preferences.putBool(key, true);
  preferences.end();
}

void drawGolfSelect(TFT_eSPI& d, uint8_t chosen, const uint16_t* best) {
  drawSuperFlashySky(d, 0, W, H);
  for (int16_t x = 0; x < W; x += 16) {
    drawArt(d, x, H - 32, 16, 16, sfbGrass);
    drawArt(d, x, H - 16, 16, 16, sfbDirt);
  }
  text(d, "FLASHY GOLF", W / 2, 22, TFT_BLACK, 3);
  const uint8_t first = chosen / 3 * 3;  // three levels to a page
  for (uint8_t i = first; i < GOLF_COUNT && i < first + 3; ++i) {
    const GolfLevel& level = GOLF_LEVELS[i];
    const int16_t x = 10 + (i - first) * 104, y = 48, mid = x + 46;
    d.fillRoundRect(x, y, 92, 132, 8, TFT_BLACK);
    d.drawRoundRect(x, y, 92, 132, 8, i == chosen ? TFT_YELLOW : TFT_WHITE);
    if (i == chosen) d.drawRoundRect(x + 2, y + 2, 88, 128, 6, TFT_YELLOW);
    char line[24];
    snprintf(line, sizeof(line), "Level %u", i + 1);
    text(d, line, mid, y + 16, TFT_WHITE, 1);
    // The black flag, once the secret exit has been found: on a patch of sky,
    // as the card is black.
    if (loadGolfSecret(i)) {
      d.fillRect(x + 72, y + 6, 15, 20, 0x5DFF);
      d.fillRect(x + 75, y + 8, 2, 16, TFT_WHITE);
      d.fillTriangle(x + 77, y + 8, x + 77, y + 18, x + 85, y + 13, TFT_BLACK);
    }
    const bool gold = best[i] != 0 && best[i] <= level.gold;
    const bool silver = best[i] != 0 && best[i] <= level.silver;
    golfStar(d, mid - 22, y + 46, 17, GOLF_GOLD, gold);
    golfStar(d, mid + 22, y + 46, 17, GOLF_SILVER, silver);
    snprintf(line, sizeof(line), "%u", level.gold);
    text(d, line, mid - 22, y + 68, GOLF_GOLD);
    snprintf(line, sizeof(line), "%u", level.silver);
    text(d, line, mid + 22, y + 68, GOLF_SILVER);
    text(d, "flaps for par", mid, y + 82, TFT_LIGHTGREY);
    if (best[i] == 0) {
      snprintf(line, sizeof(line), "Best --");
    } else {
      snprintf(line, sizeof(line), "Best %u", best[i]);
    }
    text(d, line, mid, y + 100, TFT_WHITE);
    // Its golden eggs: bright if won, dark if not.
    const std::vector<uint16_t> won = loadGolfEggs(i);
    std::vector<bool> have;
    for (int16_t row = 0; row < level.height; ++row) {
      for (int16_t col = 0; col < level.columns; ++col) {
        if (level.rows[row][col] != 'E') continue;
        have.push_back(golfEggWon(won, row * 512 + col));
      }
    }
    if (!have.empty()) {
      const int16_t count = have.size();
      const int16_t step = min<int16_t>(18, 84 / count);
      const int16_t size = min<int16_t>(16, step);
      for (int16_t egg = 0; egg < count; ++egg) {
        drawGolfPrize(d, mid - step * count / 2 + step * egg, y + 114,
                      have[egg] ? EggShade::Gold : EggShade::Dark, size);
      }
    }
  }
  text(d, "1/4 choose   3 play   hold 3 exit", W / 2, 194, TFT_BLACK);
  if (GOLF_COUNT > 3) {
    char page[24];
    snprintf(page, sizeof(page), "Page %u of %u", first / 3 + 1,
             (GOLF_COUNT + 2) / 3);
    text(d, page, W / 2, 184, TFT_BLACK);
  }
}

// ---- Pong -------------------------------------------------------------------
constexpr int16_t PONG_PADDLE_H = 40;
constexpr int16_t PONG_PADDLE_W = 6;
constexpr int16_t PONG_LEFT = 8;
constexpr int16_t PONG_RIGHT = W - 8 - PONG_PADDLE_W;
constexpr int16_t PONG_TOP = 20;
constexpr float PONG_PLAYER_SPEED = 5.0f;
constexpr float PONG_CPU_SPEED = 2.9f;
constexpr float PONG_TAP_SPEED = 3.5f;  // two-player paddles
constexpr uint8_t PONG_WIN = 7;
}  // namespace

void runTicTacToe(TFT_eSPI& display, bool twoPlayer) {
  Session session(display);
  uint8_t cells[9] = {0};
  uint8_t cursor = 4;
  uint8_t result = 0;
  uint16_t wins = 0, losses = 0, draws = 0;
  bool playerStarts = true;
  bool playerTurn = true;
  uint32_t computerAt = 0;
  uint32_t since1 = 0;  // BTN1 went down: a tap moves, a hold places
  Input in;

  const auto finishTurn = [&]() {
    result = boardResult(cells);
    if (result == 1) ++wins;
    if (result == 2) ++losses;
    if (result == 3) ++draws;
    if (result != 0) {
      const bool cheer = result == 1 || (twoPlayer && result == 2);
      audioPlayTone(cheer ? 1320 : 220, 200);
    }
  };

  while (session.next(in)) {
    if (result != 0) {
      since1 = 0;
      // Any button starts the next round; the other side begins.
      if (in.pressed != Button::None) {
        for (auto& c : cells) c = 0;
        result = 0;
        playerStarts = !playerStarts;
        playerTurn = playerStarts;
        computerAt = millis() + 500;
      }
    } else {
      const uint8_t row = cursor / 3;
      const uint8_t col = cursor % 3;
      if (in.pressed == Button::Button1) since1 = millis();
      if (in.pressed == Button::Button4) cursor = row * 3 + (col + 1) % 3;
      if (in.pressed == Button::Button2) cursor = (cursor + 6) % 9;
      if (in.pressed == Button::Button3) cursor = (cursor + 3) % 9;

      bool place = false;
      if (since1 != 0) {
        if (in.held != Button::Button1) {  // a tap
          cursor = row * 3 + (col + 2) % 3;
          since1 = 0;
        } else if (millis() - since1 >= PLACE_HOLD_MS) {
          place = true;
          since1 = 0;
        }
      }
      if (place && (playerTurn || twoPlayer) && cells[cursor] == 0) {
        cells[cursor] = playerTurn ? 1 : 2;
        audioPlayTone(playerTurn ? 880 : 440, 30);
        playerTurn = !playerTurn;
        computerAt = millis() + 450;
        finishTurn();
      } else if (!twoPlayer && !playerTurn && millis() >= computerAt) {
        const int8_t move = computerMove(cells);
        if (move >= 0) cells[move] = 2;
        audioPlayTone(440, 30);
        playerTurn = true;
        finishTurn();
      }
    }

    TFT_eSPI& d = session.canvas();
    d.fillRect(0, 0, W, H, TFT_BLACK);
    char score[40];
    snprintf(score, sizeof(score),
             twoPlayer ? "X %u   O %u   Draw %u" : "You %u   CPU %u   Draw %u",
             wins, losses, draws);
    text(d, score, W / 2, 10, TFT_WHITE);
    if (twoPlayer && result == 0) {
      text(d, playerTurn ? "X's" : "O's", 35, 110,
           playerTurn ? TFT_CYAN : TFT_ORANGE, 2);
      text(d, "turn", 35, 132, TFT_WHITE, 2);
    }
    constexpr int16_t LEFT = 70, TOP = 30, CELL = 60;
    for (int8_t i = 1; i < 3; ++i) {
      d.fillRect(LEFT + i * CELL - 1, TOP, 3, CELL * 3, TFT_DARKGREY);
      d.fillRect(LEFT, TOP + i * CELL - 1, CELL * 3, 3, TFT_DARKGREY);
    }
    for (uint8_t i = 0; i < 9; ++i) {
      const int16_t cx = LEFT + (i % 3) * CELL + CELL / 2;
      const int16_t cy = TOP + (i / 3) * CELL + CELL / 2;
      if (cells[i] == 1) {
        for (int8_t o = -2; o <= 2; ++o) {
          d.drawLine(cx - 18 + o, cy - 18, cx + 18 + o, cy + 18, TFT_CYAN);
          d.drawLine(cx + 18 + o, cy - 18, cx - 18 + o, cy + 18, TFT_CYAN);
        }
      } else if (cells[i] == 2) {
        for (int8_t r = 17; r <= 20; ++r) d.drawCircle(cx, cy, r, TFT_ORANGE);
      }
      if (i == cursor && result == 0) {
        d.drawRect(cx - 26, cy - 26, 52, 52, TFT_YELLOW);
        d.drawRect(cx - 25, cy - 25, 50, 50, TFT_YELLOW);
      }
    }
    text(d, "1 left 2 up 3 down 4 right  hold 1: place", W / 2, H - 10, TFT_LIGHTGREY);
    if (result != 0) {
      const char* title = "Draw";
      if (result == 1) title = twoPlayer ? "X wins!" : "You win!";
      if (result == 2) title = twoPlayer ? "O wins!" : "CPU wins";
      banner(d, title, "Any button: play again");
    }
    session.show();
  }
}

void runCheckers(TFT_eSPI& display, bool twoPlayer) {
  Session session(display, Button::Button3, BOARD_ROWS);
  uint32_t shown = 0;  // what is on the screen now
  checkers::State state;
  checkers::reset(state);
  uint8_t cursor = 5 * 8;  // a piece of the player who starts
  int8_t selected = -1;    // the piece picked up
  int8_t movedTo = -1;     // where the last step ended
  uint8_t result = 0;
  uint16_t wins = 0, losses = 0;
  uint32_t computerAt = 0;
  uint32_t since1 = 0;  // BTN1 went down: a tap moves, a hold picks or places
  Input in;
  checkers::Move moves[checkers::MAX_MOVES];

  const auto step = [&](const checkers::Move& move) {
    checkers::apply(state, move);
    movedTo = move.to;
    audioPlayTone(move.taken >= 0 ? 1046 : 660, 30);
    selected = state.jumper;  // a jump that goes on keeps its piece
    result = checkers::result(state);
    if (result == checkers::FIRST) ++wins;
    if (result == checkers::SECOND) ++losses;
    if (result != 0) {
      const bool cheer = result == checkers::FIRST || (twoPlayer && result != 3);
      audioPlayTone(cheer ? 1320 : 220, 200);
    }
    computerAt = millis() + 500;
  };

  while (session.next(in)) {
    const bool computer = !twoPlayer && state.turn == checkers::SECOND;
    if (result != 0) {
      since1 = 0;
      if (in.pressed != Button::None) {  // any button starts a new game
        checkers::reset(state);
        result = 0;
        selected = -1;
        movedTo = -1;
        cursor = 5 * 8;
      }
    } else {
      const uint8_t row = cursor / 8;
      const uint8_t col = cursor % 8;
      if (in.pressed == Button::Button1) since1 = millis();
      if (in.pressed == Button::Button4) cursor = row * 8 + (col + 1) % 8;
      if (in.pressed == Button::Button2) cursor = (cursor + 56) % 64;
      if (in.pressed == Button::Button3) cursor = (cursor + 8) % 64;

      bool choose = false;
      if (since1 != 0) {
        if (in.held != Button::Button1) {  // a tap
          cursor = row * 8 + (col + 7) % 8;
          since1 = 0;
        } else if (millis() - since1 >= PLACE_HOLD_MS) {
          choose = true;
          since1 = 0;
        }
      }

      if (choose && !computer) {
        const uint8_t count = checkers::legalMoves(state, moves);
        bool done = false;
        for (uint8_t i = 0; i < count && !done; ++i) {
          if (moves[i].from == selected && moves[i].to == cursor) {
            step(moves[i]);
            done = true;
          }
        }
        if (!done && state.jumper < 0) {
          // Pick up a piece that can move; picking it again puts it down.
          bool movable = false;
          for (uint8_t i = 0; i < count; ++i) {
            if (moves[i].from == cursor) movable = true;
          }
          selected = movable && selected != cursor ? cursor : -1;
          audioPlayTone(movable ? 880 : 200, 30);
        }
      } else if (computer && millis() >= computerAt) {
        step(checkers::computerMove(
            state, CHECKERS_DEPTH,
            [](uint8_t n) { return static_cast<uint8_t>(random(n)); }));
      }
    }

    const uint8_t count = result == 0 ? checkers::legalMoves(state, moves) : 0;
    const bool mustJump = count > 0 && moves[0].taken >= 0;
    // Only draw when something has changed, so the screen holds still.
    uint32_t now = mix(2166136261u, &state, sizeof(state));
    const int32_t view[] = {cursor, selected, movedTo, result, wins, losses,
                            static_cast<int32_t>(session.exitBar())};
    now = mix(now, view, sizeof(view));
    if (now == shown) continue;
    shown = now;
    session.present([&](TFT_eSPI& d) {
      d.fillRect(0, 0, W, H, TFT_BLACK);
      uint8_t pieces[3] = {0, 0, 0};
      for (uint8_t i = 0; i < 64; ++i) {
        const int16_t x = BOARD_LEFT + (i % 8) * SQUARE;
        const int16_t y = BOARD_TOP + (i / 8) * SQUARE;
        d.fillRect(x, y, SQUARE, SQUARE,
                   (i / 8 + i % 8) % 2 == 0 ? LIGHT_SQUARE : DARK_SQUARE);
        if (i == movedTo) d.drawRect(x, y, SQUARE, SQUARE, TFT_CYAN);
        if (state.cells[i] != checkers::EMPTY) {
          ++pieces[checkers::sideOf(state.cells[i])];
          drawPiece(d, state.cells[i], x + SQUARE / 2, y + SQUARE / 2, 11);
        }
        if (i == selected) {
          d.drawRect(x + 1, y + 1, SQUARE - 2, SQUARE - 2, TFT_GREEN);
          d.drawRect(x + 2, y + 2, SQUARE - 4, SQUARE - 4, TFT_GREEN);
        }
      }
      // Where the picked-up piece may go.
      for (uint8_t i = 0; i < count; ++i) {
        if (moves[i].from != selected) continue;
        d.fillCircle(BOARD_LEFT + (moves[i].to % 8) * SQUARE + SQUARE / 2,
                     BOARD_TOP + (moves[i].to / 8) * SQUARE + SQUARE / 2, 4,
                     TFT_GREEN);
      }
      if (result == 0) {
        const int16_t x = BOARD_LEFT + (cursor % 8) * SQUARE;
        const int16_t y = BOARD_TOP + (cursor / 8) * SQUARE;
        d.drawRect(x, y, SQUARE, SQUARE, TFT_YELLOW);
        d.drawRect(x + 1, y + 1, SQUARE - 2, SQUARE - 2, TFT_YELLOW);
      }

      // Left of the board: whose turn and the controls. Right: pieces left.
      const bool firstTurn = state.turn == checkers::FIRST;
      text(d,
           twoPlayer ? (firstTurn ? "RED" : "BLK") : (firstTurn ? "YOUR" : "CPU"),
           BOARD_LEFT / 2, 20, firstTurn ? TFT_RED : TFT_WHITE);
      text(d, "turn", BOARD_LEFT / 2, 32, TFT_WHITE);
      if (mustJump) {
        text(d, "must", BOARD_LEFT / 2, 56, TFT_YELLOW);
        text(d, "jump", BOARD_LEFT / 2, 68, TFT_YELLOW);
      }
      const char* const help[] = {"1 left", "4 right", "2 up",
                                  "3 down", "hold 1",  "select"};
      for (uint8_t i = 0; i < 6; ++i) {
        text(d, help[i], BOARD_LEFT / 2, 140 + i * 13, TFT_LIGHTGREY);
      }
      const int16_t side = W - BOARD_LEFT / 2;
      char number[16];
      drawPiece(d, checkers::SECOND, side, 24, 9);
      snprintf(number, sizeof(number), "%u", pieces[checkers::SECOND]);
      text(d, number, side, 42, TFT_WHITE, 2);
      drawPiece(d, checkers::FIRST, side, H - 40, 9);
      snprintf(number, sizeof(number), "%u", pieces[checkers::FIRST]);
      text(d, number, side, H - 18, TFT_WHITE, 2);
      text(d, "wins", side, 96, TFT_LIGHTGREY);
      snprintf(number, sizeof(number), "%u-%u", wins, losses);
      text(d, number, side, 110, TFT_WHITE);

      if (result != 0) {
        const char* title = "Draw";
        if (result == checkers::FIRST) title = twoPlayer ? "Red wins!" : "You win!";
        if (result == checkers::SECOND) {
          title = twoPlayer ? "Black wins!" : "CPU wins";
        }
        banner(d, title, "Any button: play again");
      }
    });
  }
}

void runChess(TFT_eSPI& display, bool twoPlayer) {
  Session session(display, Button::Button3, BOARD_ROWS);
  uint32_t shown = 0;  // what is on the screen now
  // Only the computer needs the search's room, and it is too big for the stack.
  // Plain malloc: it just returns null if there is no room.
  std::unique_ptr<chess::Workspace, decltype(&free)> work(
      twoPlayer ? nullptr
                : static_cast<chess::Workspace*>(
                      malloc(sizeof(chess::Workspace))),
      &free);

  chess::State state;
  uint32_t seen[101];  // positions since the last capture or pawn move
  uint8_t seenCount = 0;
  uint8_t cursor = 0;
  int8_t selected = -1;
  int8_t movedFrom = -1, movedTo = -1;
  uint8_t result = chess::PLAYING;
  bool check = false;
  uint16_t wins = 0, losses = 0;
  uint32_t computerAt = 0;
  uint32_t since1 = 0;  // BTN1 went down: a tap moves, a hold picks or places
  Input in;
  chess::Move moves[chess::MAX_MOVES];
  uint16_t count = 0;

  const auto start = [&]() {
    chess::reset(state);
    seen[0] = chess::fingerprint(state);
    seenCount = 1;
    cursor = 6 * 8 + 4;  // the white king's pawn
    selected = movedFrom = movedTo = -1;
    result = chess::PLAYING;
    check = false;
    count = chess::legalMoves(state, moves);
  };

  const auto step = [&](const chess::Move move) {
    const bool taken = state.cells[move.to] != chess::EMPTY;
    chess::apply(state, move);
    movedFrom = move.from;
    movedTo = move.to;
    selected = -1;
    result = chess::result(state);
    check = chess::inCheck(state);
    count = chess::legalMoves(state, moves);
    if (state.quiet == 0) seenCount = 0;
    const uint32_t mark = chess::fingerprint(state);
    uint8_t before = 0;
    for (uint8_t i = 0; i < seenCount; ++i) {
      if (seen[i] == mark) ++before;
    }
    if (seenCount < 101) seen[seenCount++] = mark;
    if (result == chess::PLAYING && before >= 2) result = chess::DRAW;
    audioPlayTone(check ? 1568 : taken ? 1046 : 660, check ? 90 : 30);
    if (result == chess::WHITE_WINS) ++wins;
    if (result == chess::BLACK_WINS) ++losses;
    if (result != chess::PLAYING) {
      const bool cheer = result == chess::WHITE_WINS ||
                         (twoPlayer && result == chess::BLACK_WINS);
      audioPlayTone(cheer ? 1320 : 220, 200);
    }
    computerAt = millis() + 300;
  };

  start();
  while (session.next(in)) {
    const bool computer = !twoPlayer && state.turn == chess::BLACK;
    if (result != chess::PLAYING) {
      since1 = 0;
      if (in.pressed != Button::None) start();  // any button
    } else {
      const uint8_t row = cursor / 8;
      const uint8_t col = cursor % 8;
      if (in.pressed == Button::Button1) since1 = millis();
      if (in.pressed == Button::Button4) cursor = row * 8 + (col + 1) % 8;
      if (in.pressed == Button::Button2) cursor = (cursor + 56) % 64;
      if (in.pressed == Button::Button3) cursor = (cursor + 8) % 64;

      bool choose = false;
      if (since1 != 0) {
        if (in.held != Button::Button1) {  // a tap
          cursor = row * 8 + (col + 7) % 8;
          since1 = 0;
        } else if (millis() - since1 >= PLACE_HOLD_MS) {
          choose = true;
          since1 = 0;
        }
      }

      if (choose && !computer) {
        bool done = false;
        for (uint16_t i = 0; i < count && !done; ++i) {
          if (moves[i].from == selected && moves[i].to == cursor) {
            step(moves[i]);
            done = true;
          }
        }
        if (!done) {
          // Pick up a piece that can move; picking it again puts it down.
          bool movable = false;
          for (uint16_t i = 0; i < count; ++i) {
            if (moves[i].from == cursor) movable = true;
          }
          selected = movable && selected != cursor ? cursor : -1;
          audioPlayTone(movable ? 880 : 200, 30);
        }
      } else if (computer && millis() >= computerAt) {
        const auto pick = [](uint16_t n) {
          return static_cast<uint16_t>(random(n));
        };
        // Without room to think it can only pick any legal move.
        step(work ? chess::computerMove(state, CHESS_DEPTH, *work, seen,
                                        seenCount - 1, pick)
                  : moves[random(count)]);
      }
    }

    // Only draw when something has changed, so the screen holds still.
    const int32_t view[] = {cursor, selected, movedFrom, movedTo, result,
                            check, wins, losses,
                            static_cast<int32_t>(session.exitBar())};
    const uint32_t now =
        mix(chess::fingerprint(state), view, sizeof(view));
    if (now == shown) continue;
    shown = now;
    session.present([&](TFT_eSPI& d) {
      d.fillRect(0, 0, W, H, TFT_BLACK);
      for (uint8_t i = 0; i < 64; ++i) {
        const int16_t x = BOARD_LEFT + (i % 8) * SQUARE;
        const int16_t y = BOARD_TOP + (i / 8) * SQUARE;
        d.fillRect(x, y, SQUARE, SQUARE,
                   (i / 8 + i % 8) % 2 == 0 ? LIGHT_SQUARE : DARK_SQUARE);
        if (check && i == state.king[state.turn >> 3]) {
          d.fillRect(x, y, SQUARE, SQUARE, TFT_RED);
        }
        if (i == movedFrom || i == movedTo) {
          d.drawRect(x, y, SQUARE, SQUARE, TFT_CYAN);
        }
        if (i == selected) {
          d.drawRect(x, y, SQUARE, SQUARE, TFT_GREEN);
          d.drawRect(x + 1, y + 1, SQUARE - 2, SQUARE - 2, TFT_GREEN);
        }
        if (state.cells[i] != chess::EMPTY) {
          drawChessPiece(d, state.cells[i], x + 2, y + 2);
        }
      }
      // Where the picked-up piece may go.
      for (uint16_t i = 0; i < count; ++i) {
        if (moves[i].from != selected) continue;
        d.fillCircle(BOARD_LEFT + (moves[i].to % 8) * SQUARE + SQUARE / 2,
                     BOARD_TOP + (moves[i].to / 8) * SQUARE + SQUARE / 2, 4,
                     TFT_GREEN);
      }
      if (result == chess::PLAYING) {
        const int16_t x = BOARD_LEFT + (cursor % 8) * SQUARE;
        const int16_t y = BOARD_TOP + (cursor / 8) * SQUARE;
        d.drawRect(x, y, SQUARE, SQUARE, TFT_YELLOW);
        d.drawRect(x + 1, y + 1, SQUARE - 2, SQUARE - 2, TFT_YELLOW);
      }

      // Left of the board: whose turn and the controls. Right: the score.
      const bool whiteTurn = state.turn == chess::WHITE;
      text(d,
           twoPlayer ? (whiteTurn ? "WHT" : "BLK") : (whiteTurn ? "YOUR" : "CPU"),
           BOARD_LEFT / 2, 20, TFT_WHITE);
      text(d, "turn", BOARD_LEFT / 2, 32, TFT_WHITE);
      if (check) text(d, "CHECK", BOARD_LEFT / 2, 56, TFT_RED);
      const char* const help[] = {"1 left", "4 right", "2 up",
                                  "3 down", "hold 1",  "select"};
      for (uint8_t i = 0; i < 6; ++i) {
        text(d, help[i], BOARD_LEFT / 2, 140 + i * 13, TFT_LIGHTGREY);
      }
      const int16_t side = W - BOARD_LEFT / 2;
      char number[16];
      text(d, "wins", side, 96, TFT_LIGHTGREY);
      snprintf(number, sizeof(number), "%u-%u", wins, losses);
      text(d, number, side, 110, TFT_WHITE);

      if (result != chess::PLAYING) {
        const char* title = result == chess::STALEMATE ? "Stalemate" : "Draw";
        if (result == chess::WHITE_WINS) {
          title = twoPlayer ? "White wins!" : "You win!";
        }
        if (result == chess::BLACK_WINS) {
          title = twoPlayer ? "Black wins!" : "CPU wins";
        }
        banner(d, title, "Any button: play again");
      }
    });
  }
}

void runRockPaperScissors(TFT_eSPI& display, bool twoPlayer) {
  // Loaded first: the picture needs a large block of memory.
  bool night = true;
  FlappyAssets assets;
  if (!loadFlappyBackdrop(assets, night)) {
    display.fillScreen(TFT_BLACK);
    display.setTextDatum(MC_DATUM);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString("Game art unavailable", display.width() / 2,
                       display.height() / 2);
    delay(1200);
    return;
  }
  // BTN3 is a sign here. A whole-screen buffer does not fit beside the
  // picture, so it is drawn in strips of 48 rows.
  Session session(display, Button::Button4, 48);
  bool skipTap = false;  // this BTN4 press only closed the result
  // Second: two players, waiting for player 2's pick.
  enum class Phase : uint8_t { Choose, Second, Count, Reveal };
  Phase phase = Phase::Choose;
  uint8_t mine = 0, theirs = 0;
  uint16_t wins = 0, losses = 0, draws = 0;
  uint32_t countStart = 0;
  uint8_t lastStep = 0xFF;
  Input in;
  constexpr uint32_t STEP_MS = 350;

  while (session.next(in)) {
    int8_t choice = -1;
    if (phase == Phase::Reveal) {
      // The result stays up until a button closes it; that press picks nothing.
      if (in.pressed != Button::None) {
        phase = Phase::Choose;
        skipTap = in.pressed == Button::Button4;
      }
    } else if (phase != Phase::Count) {
      choice = in.pressed == Button::Button1   ? 0
               : in.pressed == Button::Button2 ? 1
               : in.pressed == Button::Button3 ? 2
                                               : -1;
    }
    // A tap of BTN4 switches between day and night.
    if (in.tap) {
      if (!skipTap) {
        night = !night;
        switchFlappyBackground(assets, night);
      }
      skipTap = false;
    }
    if (choice >= 0) {
      if (twoPlayer && phase != Phase::Second) {
        mine = choice;  // kept hidden until both have picked
        phase = Phase::Second;
        audioPlayTone(600, 40);
      } else {
        if (twoPlayer) {
          theirs = choice;
        } else {
          mine = choice;
          theirs = random(3);
        }
        phase = Phase::Count;
        countStart = millis();
        lastStep = 0xFF;
      }
    }
    uint8_t step = 0;
    if (phase == Phase::Count) {
      step = (millis() - countStart) / STEP_MS;
      if (step >= 3) {
        phase = Phase::Reveal;
        // Each sign beats the one before it: paper > rock, and so on.
        if (mine == theirs) {
          ++draws;
          audioPlayTone(500, 100);
        } else if (mine == (theirs + 1) % 3) {
          ++wins;
          audioPlayTone(1320, 150);
        } else {
          ++losses;
          audioPlayTone(220, 200);
        }
      } else if (step != lastStep) {
        lastStep = step;
        audioPlayTone(700, 40);
      }
    }

    const auto scene = [&](TFT_eSPI& d) {
      // Dark panels keep the words readable over the picture.
      d.fillRoundRect(70, 1, 160, 18, 4, TFT_BLACK);
      d.drawRoundRect(70, 1, 160, 18, 4, TFT_WHITE);
      if (phase != Phase::Reveal) {
        d.fillRoundRect(50, 44, 220, 60, 6, TFT_BLACK);
        d.drawRoundRect(50, 44, 220, 60, 6, TFT_WHITE);
      } else {
        d.fillRoundRect(30, 28, 260, 132, 6, TFT_BLACK);
        d.drawRoundRect(30, 28, 260, 132, 6, TFT_WHITE);
      }
      char score[40];
      snprintf(score, sizeof(score),
               twoPlayer ? "P1 %u   P2 %u   Draw %u"
                         : "You %u   CPU %u   Draw %u",
               wins, losses, draws);
      text(d, score, 150, 10, TFT_WHITE);
      if (phase == Phase::Choose) {
        text(d, twoPlayer ? "Player 1: pick" : "Pick your sign", W / 2, 60,
             TFT_YELLOW, 2);
        if (twoPlayer) text(d, "(player 2, look away)", W / 2, 90, TFT_WHITE);
      } else if (phase == Phase::Second) {
        text(d, "Player 2: pick", W / 2, 60, TFT_ORANGE, 2);
        text(d, "(player 1, look away)", W / 2, 90, TFT_WHITE);
      } else if (phase == Phase::Count) {
        text(d, HAND_NAMES[min<uint8_t>(step, 2)], W / 2, 90, TFT_YELLOW, 3);
      } else {
        text(d, twoPlayer ? "P1" : "You", 80, 40, TFT_WHITE, 2);
        text(d, twoPlayer ? "P2" : "CPU", 240, 40, TFT_WHITE, 2);
        drawHand(d, mine, 80, 90);
        drawHand(d, theirs, 240, 90);
        text(d, HAND_NAMES[mine], 80, 125, TFT_WHITE);
        text(d, HAND_NAMES[theirs], 240, 125, TFT_WHITE);
        const bool first = mine == (theirs + 1) % 3;
        text(d,
             mine == theirs ? "Draw"
             : twoPlayer    ? (first ? "P1 wins!" : "P2 wins!")
                            : (first ? "You win!" : "You lose"),
             W / 2, 148, TFT_YELLOW, 2);
      }
      for (uint8_t i = 0; i < 3; ++i) {
        const int16_t x = 56 + i * 104;
        d.fillRoundRect(x - 44, 164, 88, 70, 6, TFT_BLACK);
        d.drawRoundRect(x - 44, 164, 88, 70, 6,
                        (phase == Phase::Reveal ||
                         (!twoPlayer && phase == Phase::Count)) &&
                                mine == i
                            ? TFT_YELLOW
                            : TFT_WHITE);
        drawHand(d, i, x, 190);
        char label[20];
        snprintf(label, sizeof(label), "BTN%u %s", i + 1, HAND_NAMES[i]);
        text(d, label, x, 224, TFT_WHITE);
      }
      d.fillRoundRect(236, 1, 82, 18, 4, TFT_BLACK);
      d.drawRoundRect(236, 1, 82, 18, 4, TFT_WHITE);
      text(d, phase == Phase::Reveal ? "any: OK" : "4: day/night", 277, 10,
           TFT_LIGHTGREY);
    };
    session.showStrips(assets.background.data, 0x0010, scene);
  }
  assets.release();
}

void runBrickBreaker(TFT_eSPI& display) {
  Session session(display);
  SuperFlashyAssets eggArt;
  if (loadGameAssetImage("super/gold_egg.rgb565", "rgb565", eggArt.goldEgg)) {
    bindSuperFlashyArt(eggArt);
  }
  bool bricks[BRICK_ROWS][BRICK_COLS];
  uint16_t left = 0;
  uint8_t level = 1, lives = 3;
  uint32_t score = 0;
  float paddle = (W - PADDLE_W) / 2.0f;
  float x = 0, y = 0, vx = 0, vy = 0;
  float angle = 0, spin = 0;  // the egg tumbles
  bool launched = false;
  bool over = false;
  Input in;
  const uint16_t rowColors[BRICK_ROWS] = {TFT_RED, TFT_ORANGE, TFT_YELLOW,
                                          TFT_GREEN, TFT_CYAN};
  const auto fillBricks = [&]() {
    for (auto& row : bricks) {
      for (auto& b : row) b = true;
    }
    left = BRICK_ROWS * BRICK_COLS;
  };
  fillBricks();

  while (session.next(in)) {
    if (over) {
      if (in.tap) {
        over = false;
        level = 1;
        lives = 3;
        score = 0;
        launched = false;
        fillBricks();
      }
    } else {
      if (in.held == Button::Button1) paddle -= PADDLE_SPEED;
      if (in.held == Button::Button4) paddle += PADDLE_SPEED;
      paddle = constrain(paddle, 0.0f, static_cast<float>(W - PADDLE_W));
      const float speed = min(9.0f, 6.0f + 0.5f * (level - 1));

      if (!launched) {
        angle = 0;
        spin = 0;
        x = paddle + PADDLE_W / 2.0f;
        y = PADDLE_Y - EGG_B - 1;
        if (in.pressed == Button::Button3) {
          launched = true;
          vx = (random(2) == 0 ? -1 : 1) * speed * 0.5f;
          vy = -sqrtf(speed * speed - vx * vx);
        }
      } else {
        const float prevX = x, prevY = y;
        const float prevReach = eggReachY(angle);
        x += vx;
        y += vy;
        angle += spin;
        const float rx = eggReachX(angle);
        const float ry = eggReachY(angle);
        if (x < rx || x > W - rx) {
          vx = x < rx ? fabsf(vx) : -fabsf(vx);
          x = constrain(x, rx, W - rx);
          eggKick(vx, vy, spin, angle, speed, true, 1.0f);
        }
        if (y < 16 + ry) {
          vy = fabsf(vy);
          y = 16 + ry;
          eggKick(vx, vy, spin, angle, speed, false, 1.0f);
        }
        // Paddle: where it hits decides the angle.
        if (vy > 0 && prevY + prevReach <= PADDLE_Y + 1 && y + ry >= PADDLE_Y &&
            x >= paddle - rx && x <= paddle + PADDLE_W + rx) {
          const float offset = constrain(
              (x - paddle - PADDLE_W / 2.0f) / (PADDLE_W / 2.0f), -1.0f, 1.0f);
          vx = speed * offset * 0.85f;
          vy = -sqrtf(speed * speed - vx * vx);
          y = PADDLE_Y - ry;
          // Gentler off the paddle, so aiming still works.
          eggKick(vx, vy, spin, angle, speed, false, 0.6f);
          audioPlayTone(520, 20);
        }
        bool hit = false;
        for (uint8_t r = 0; r < BRICK_ROWS && !hit; ++r) {
          for (uint8_t c = 0; c < BRICK_COLS && !hit; ++c) {
            if (!bricks[r][c]) continue;
            const float bx = BRICK_LEFT + c * (BRICK_W + BRICK_GAP);
            const float by = BRICK_TOP + r * (BRICK_H + BRICK_GAP);
            if (x + rx < bx || x - rx > bx + BRICK_W || y + ry < by ||
                y - ry > by + BRICK_H) {
              continue;
            }
            hit = true;
            bricks[r][c] = false;
            --left;
            score += 10 * (BRICK_ROWS - r);
            // Came from the side if it was beside the brick a moment ago.
            const bool side =
                prevX + rx < bx || prevX - rx > bx + BRICK_W;
            if (side) {
              vx = -vx;
            } else {
              vy = -vy;
            }
            eggKick(vx, vy, spin, angle, speed, side, 1.0f);
            audioPlayTone(880, 20);
          }
        }
        if (left == 0) {
          ++level;
          launched = false;
          fillBricks();
          audioPlayTone(1320, 200);
        } else if (y > H + EGG_B) {
          launched = false;
          audioPlayTone(180, 200);
          if (--lives == 0) over = true;
        }
      }
    }

    TFT_eSPI& d = session.canvas();
    d.fillRect(0, 0, W, H, TFT_BLACK);
    char hud[48];
    snprintf(hud, sizeof(hud), "Score %lu    Level %u    Lives %u",
             static_cast<unsigned long>(score), level, lives);
    text(d, hud, W / 2, 8, TFT_WHITE);
    for (uint8_t r = 0; r < BRICK_ROWS; ++r) {
      for (uint8_t c = 0; c < BRICK_COLS; ++c) {
        if (!bricks[r][c]) continue;
        d.fillRect(BRICK_LEFT + c * (BRICK_W + BRICK_GAP),
                   BRICK_TOP + r * (BRICK_H + BRICK_GAP), BRICK_W, BRICK_H,
                   rowColors[r]);
      }
    }
    d.fillRoundRect(static_cast<int16_t>(paddle), PADDLE_Y, PADDLE_W, 6, 3,
                    TFT_WHITE);
    drawSpunEgg(d, x, y, angle);
    if (over) {
      banner(d, "Game over", "BTN3: play again");
    } else if (!launched) {
      text(d, "BTN3: launch    BTN1/4: move", W / 2, 160, TFT_LIGHTGREY);
    }
    session.show();
  }
  eggArt.release();
}

void runRunner(TFT_eSPI& display) {
  // The frame buffer has to come first. Loading the pictures first breaks the
  // heap into pieces, the full screen no longer fits, and the run is then
  // painted straight to the panel.
  Session session(display);
  FlappyAssets assets;
  SuperFlashyAssets sprites;
  const auto loadArt = [&]() {
    return loadFlappyRunnerBirdSprites(assets) &&
           loadSuperFlashyRunnerAssets(sprites);
  };
  if (!loadArt()) {
    session.releaseBuffer();
    assets.release();
    sprites.release();
    if (!loadArt()) {
      display.fillScreen(TFT_BLACK);
      display.setTextDatum(MC_DATUM);
      display.setTextColor(TFT_WHITE, TFT_BLACK);
      display.drawString("Game art unavailable", display.width() / 2,
                         display.height() / 2);
      delay(1200);
      return;
    }
    session.reserveBuffer();
  }
  if (!session.fullBuffer()) {
    sprites.sky.release();
    session.reserveBuffer();
  }
  GameAssetImage owlUp;
  GameAssetImage owlDown;
  if (!loadGameAssetImage("super/cosmic_owl_up.rgb565", "rgb565", owlUp) ||
      !loadGameAssetImage("super/cosmic_owl_down.rgb565", "rgb565", owlDown)) {
    owlUp.release();  // the run still works, with falcons for owls
    owlDown.release();
  }
  const bool haveOwl = owlUp.data != nullptr && owlDown.data != nullptr;
  bindSuperFlashyArt(sprites);
  uint32_t best = loadRunnerBest();
  Ring rings[DASH_MAX_RINGS] = {};
  float x = RUNNER_X;
  Obstacle obstacles[4] = {};
  Pickup pickups[DASH_MAX_PICKUPS] = {};
  uint32_t coinScore = 0;
  uint16_t freezeLeft = 0;  // frames the watch still holds the enemies
  uint16_t shieldLeft = 0;  // and frames the bird cannot be hurt
  uint16_t jumpLeft = 0;    // and frames the blue egg's jump lasts
  uint32_t animation = 0;   // the distance, but it stops with the watch
  float y = GROUND_Y, vy = 0;
  float speed = RUNNER_START_SPEED;
  float distance = 0;
  float nextGap = 0;
  float stride = 0;
  bool over = false;
  Input in;
  const uint16_t* const walk[] = {sfbWalk1, sfbWalk0, sfbWalk4, sfbWalk5,
                                  sfbWalk3, sfbWalk2, sfbWalk6, sfbWalk7};
  // The swooping Flappy Falcon: wing frames in order.
  const uint8_t flap[] = {0, 1, 2, 1};
  constexpr int16_t FALCON_ART = 48;
  constexpr int16_t FALCON = 30;  // drawn size
  constexpr int16_t FLY_HEIGHT = 22;  // above the ground: duck under it
  while (session.next(in)) {
    const bool ducking = in.held == Button::Button2 && y >= GROUND_Y;
    if (over) {
      if (in.pressed == Button::Button3) {
        for (auto& o : obstacles) o.active = false;
        for (auto& r : rings) r.active = false;
        for (auto& item : pickups) item.active = false;
        coinScore = 0;
        freezeLeft = 0;
        shieldLeft = 0;
        jumpLeft = 0;
        y = GROUND_Y;
        vy = 0;
        speed = RUNNER_START_SPEED;
        distance = 0;
        nextGap = 0;
        x = RUNNER_X;
        over = false;
      }
    } else {
      if (in.pressed == Button::Button3 && y >= GROUND_Y) {
        vy = jumpLeft > 0 ? DASH_HIGH_JUMP : RUNNER_JUMP;
        audioPlayTone(660, 20);
      }
      if (in.held == Button::Button1) x -= RUNNER_STEP;
      if (in.held == Button::Button4) x += RUNNER_STEP;
      x = constrain(x, RUNNER_X - RUNNER_REACH, RUNNER_X + RUNNER_REACH);
      // Holding duck in the air drops faster.
      vy += in.held == Button::Button2 ? RUNNER_GRAVITY * 2.5f : RUNNER_GRAVITY;
      y += vy;
      if (y >= GROUND_Y) {
        y = GROUND_Y;
        vy = 0;
      }
      speed = min(RUNNER_TOP_SPEED, speed + RUNNER_SPEED_UP);
      distance += speed;
      stride += speed / 12.0f;
      const bool frozen = freezeLeft > 0;
      if (frozen) --freezeLeft;
      if (shieldLeft > 0) --shieldLeft;
      if (jumpLeft > 0) --jumpLeft;
      if (!frozen) animation += static_cast<uint32_t>(speed);

      nextGap -= speed;
      if (nextGap <= 0) {
        for (auto& o : obstacles) {
          if (o.active) continue;
          const bool flying = distance > 1500 && random(4) == 0;
          // A swooping falcon, or one or two gorillas (sometimes red ones).
          const bool frog = !flying && distance > 300 && random(4) == 0;
          const bool pair =
              !flying && !frog && distance > 800 && random(3) == 0;
          const bool owl =
              haveOwl && !frog && distance > 600 && random(6) == 0;
          const bool mage =
              !owl && !flying && !frog && distance > 1000 && random(5) == 0;
          // The raccoon starts farther back, so that whatever is ahead of it
          // is past the bird before its rings arrive.
          const float lead = mage ? speed * 20 : 0.0f;
          o = {true, flying || owl, static_cast<float>(W) + lead,
               static_cast<int16_t>(
                   owl      ? DASH_OWL_W
                   : mage   ? DASH_MAGE_W
                   : frog   ? DASH_FROG_W
                   : flying ? 28
                            : sfbGorillaWidth * (pair ? 2 : 1)),
               static_cast<int16_t>(owl      ? DASH_OWL_H
                                    : mage   ? DASH_MAGE_H
                                    : frog   ? DASH_FROG_H
                                    : flying ? 20
                                             : sfbGorillaHeight),
               !frog && !owl && !mage && random(3) == 0, frog,
               static_cast<uint8_t>(frog ? random(DASH_FROG_TICKS) : 0), owl,
               mage, static_cast<float>(W) + lead, 0};
          nextGap = speed * 30 + 60 + random(100) + lead;
          // Sometimes a powerup, in the clear stretch after this enemy.
          if (random(100) < 45) {
            for (auto& item : pickups) {
              if (item.active) continue;
              const long roll = random(100);
              item.active = true;
              item.kind = roll < 70   ? PickupKind::Coin
                          : roll < 85 ? PickupKind::BlueEgg
                                      : PickupKind::Watch;
              item.x = o.x + o.w + (nextGap - lead) / 2;
              item.bottom = item.kind == PickupKind::Coin && random(2) == 0
                                ? GROUND_Y
                                : GROUND_Y - 34;
              break;
            }
          }
          break;
        }
      }
      // The bird's solid part is narrower than its 32 px picture.
      const float top = y - (ducking ? 14 : 26);
      for (auto& o : obstacles) {
        if (!o.active) continue;
        o.x -= speed;
        if (o.x + o.w < 0) o.active = false;
        if (!frozen) o.phase -= speed;
        // The raccoon dissolves before it reaches the bird, unless the watch
        // has stopped it.
        if (o.mage && !frozen) {
          if (o.fade > 0) {
            if (--o.fade == 0) {
              o.active = false;
              continue;
            }
          } else if (o.x <= x + DASH_MAGE_VANISH_X) {
            o.fade = DASH_FADE_TICKS;
          }
        }
        if (o.frog && !frozen) o.age = (o.age + 1) % DASH_FROG_TICKS;
        // age counts 1.. through the one burst, and stops past its end.
        if (o.mage && !frozen && o.x <= DASH_MAGE_FIRE_X &&
            o.age <= DASH_BURST_TICKS) {
          const int since = o.age - DASH_CHARGE_TICKS;
          if (since >= 0 && since % DASH_RING_GAP == 0 &&
              since / DASH_RING_GAP < DASH_RINGS) {
            for (auto& r : rings) {
              if (r.active) continue;
              r = {true, o.x - 12};
              audioPlayTone(1244, 30);
              break;
            }
          }
          ++o.age;
        }
        const float bottom =
            o.flying ? GROUND_Y - FLY_HEIGHT : GROUND_Y - frogLift(o);
        // A few pixels of grace around the enemies' pictures.
        const float at = o.x + sway(o);
        if (shieldLeft == 0 && !o.mage && at + 3 < x + 24 && at + o.w - 3 > x + 8 &&
            top < bottom - 1 && y > bottom - o.h + 3) {
          over = true;
        }
      }
      for (auto& r : rings) {
        if (!r.active) continue;
        const float before = r.x;
        r.x -= speed + (frozen ? 0.0f : DASH_RING_SPEED);
        if (r.x < -8) r.active = false;
        // Everywhere it passed this frame, so a fast one cannot skip the bird.
        if (shieldLeft == 0 && r.x - 3 < x + 24 && before + 3 > x + 8 && top < DASH_RING_Y + 5 &&
            y > DASH_RING_Y - 5) {
          over = true;
        }
      }
      for (auto& item : pickups) {
        if (!item.active) continue;
        const float before = item.x;
        item.x -= speed;
        if (item.x + 16 < 0) item.active = false;
        // Everywhere it passed this frame.
        if (item.x < x + 24 && before + 16 > x + 8 && top < item.bottom &&
            y > item.bottom - 16) {
          item.active = false;
          if (item.kind == PickupKind::Coin) {
            coinScore += DASH_COIN_SCORE;
            audioPlayTone(1568, 40);
          } else if (item.kind == PickupKind::BlueEgg) {
            jumpLeft = DASH_HIGH_JUMP_TICKS;
            audioPlayTone(988, 80);
          } else {
            freezeLeft = DASH_FREEZE_TICKS;
            shieldLeft = DASH_FREEZE_TICKS + DASH_SHIELD_AFTER_TICKS;
            audioPlayTone(523, 120);
          }
        }
      }
      if (over) {
        if (distance / 10 + coinScore > best) {  // only write when it is beaten
          best = distance / 10 + coinScore;
          saveRunnerBest(best);
        }
        audioPlayTone(160, 300);
      }
    }

    session.present([&](TFT_eSPI& d) {
      if (session.fullBuffer() && sfbSkyRuns != nullptr) {
        copySuperFlashySky(session.buffer(),
                           static_cast<int32_t>(distance / 4) % W);
      } else {
        d.fillRect(0, 0, W, H, 0x5DFF);
      }
      const int16_t scroll = static_cast<int32_t>(distance) % 16;
      for (int16_t gx = -scroll; gx < W; gx += 16) {
        drawArt(d, gx, GROUND_Y, 16, 16, sfbGrass);
        for (int16_t gy = GROUND_Y + 16; gy < H; gy += 16) {
          drawArt(d, gx, gy, 16, 16, sfbDirt);
        }
      }
      for (const auto& o : obstacles) {
        if (!o.active) continue;
        const int16_t ox = static_cast<int16_t>(o.x + sway(o));
        if (o.owl) {
          const GameAssetImage& wings =
              (animation / 48) % 2 ? owlDown : owlUp;
          drawArt(d, ox, GROUND_Y - FLY_HEIGHT - DASH_OWL_H, DASH_OWL_W,
                  DASH_OWL_H, wings.pixels());
        } else if (o.mage) {  // the art faces left, the staff arm out in front
          const bool firing = o.age > 0 && o.age <= DASH_BURST_TICKS;
          const int16_t w = firing ? sfbMageFireWidth : sfbMageWidth;
          const int16_t left = ox - 2 - (w - sfbMageWidth);
          if (o.fade > 0) {
            drawFading(d, left, GROUND_Y - sfbMageHeight, w, sfbMageHeight,
                       firing ? sfbMageFire : sfbMage,
                       o.fade * 16 / DASH_FADE_TICKS);
          } else {
            drawArt(d, left, GROUND_Y - sfbMageHeight, w, sfbMageHeight,
                    firing ? sfbMageFire : sfbMage);
          }
          if (firing && o.fade == 0) {
            drawStaffGlow(d, left - sfbMageBlastWidth + 2, GROUND_Y - 21,
                          o.age - 1);
          }
        } else if (o.frog) {  // the art faces left, at the bird
          const int16_t feet = GROUND_Y - static_cast<int16_t>(frogLift(o));
          if (feet < GROUND_Y - 4) {
            drawArt(d, ox - 1, feet - 25, 24, 25, sfbFrogLeaping);
          } else {
            drawArt(d, ox, feet - DASH_FROG_H, DASH_FROG_W, DASH_FROG_H,
                    sfbFrog);
          }
        } else if (o.flying) {  // facing the bird it is flying at
          const uint16_t* const frames[] = {assets.birdOpen.pixels(),
                                            assets.birdTransition.pixels(),
                                            assets.birdClosed.pixels()};
          const uint16_t* wing =
              frames[flap[(animation / 24) % 4]];
          if (wing != nullptr) {
            drawArt(d, ox - 1, GROUND_Y - FLY_HEIGHT - FALCON + 5, FALCON_ART,
                    FALCON_ART, wing, true, FALCON, FALCON);
          }
        } else {
          for (int16_t gx = 0; gx < o.w; gx += sfbGorillaWidth) {
            drawArt(d, ox + gx, GROUND_Y - o.h, sfbGorillaWidth,
                    sfbGorillaHeight, o.red ? sfbRedGorilla : sfbGorilla);
          }
        }
      }
      for (const auto& r : rings) {
        if (!r.active) continue;
        drawArt(d, static_cast<int16_t>(r.x) - sfbMageRingWidth / 2,
                DASH_RING_Y - sfbMageRingHeight / 2, sfbMageRingWidth,
                sfbMageRingHeight, sfbMageRing);
      }
      for (const auto& item : pickups) {
        if (!item.active) continue;
        const int16_t px = static_cast<int16_t>(item.x);
        if (item.kind == PickupKind::Watch) {
          drawArt(d, px, item.bottom - sfbPocketWatchHeight,
                  sfbPocketWatchWidth, sfbPocketWatchHeight, sfbPocketWatch);
        } else {
          drawArt(d, px, item.bottom - 16, 16, 16,
                  item.kind == PickupKind::Coin ? sfbCoin : sfbBlueEgg);
        }
      }
      if (ducking) {
        drawArt(d, static_cast<int16_t>(x) + 16 - sfbDuckWidth / 2,
                static_cast<int16_t>(y) - sfbDuckHeight, sfbDuckWidth,
                sfbDuckHeight, sfbDuck);
      } else {
        const uint16_t* art =
            y < GROUND_Y ? sfbWalk1 : walk[static_cast<int>(stride) % 8];
        drawArt(d, static_cast<int16_t>(x), static_cast<int16_t>(y) - 32, 32,
                32, art);
      }
      char hud[32];
      snprintf(hud, sizeof(hud), "Score %lu   Best %lu",
               static_cast<unsigned long>(distance / 10 + coinScore),
               static_cast<unsigned long>(best));
      text(d, hud, W - 6, 10, TFT_BLACK, 1, MR_DATUM);
      // How long each powerup has left.
      if (freezeLeft > 0) {
        snprintf(hud, sizeof(hud), "Time stop %u",
                 freezeLeft * 30 / 1000 + 1);
        text(d, hud, W - 6, 22, TFT_BLACK, 1, MR_DATUM);
      }
      if (jumpLeft > 0) {
        snprintf(hud, sizeof(hud), "High jump %u", jumpLeft * 30 / 1000 + 1);
        text(d, hud, W - 6, 34, TFT_BLUE, 1, MR_DATUM);
      }
      text(d, "3 jump   hold 2 duck   1/4 nudge", W / 2, H - 10, TFT_WHITE);
      if (over) banner(d, "Game over", "BTN3: run again");
    });
  }
  // Quitting in the middle of a run still counts it.
  if (distance / 10 + coinScore > best) {
    saveRunnerBest(distance / 10 + coinScore);
  }
  assets.release();
  sprites.release();
  owlUp.release();
  owlDown.release();
}

void runFlashyGolf(TFT_eSPI& display) {
  // The frame buffer comes before the pictures, as in Runner.
  Session session(display);
  SuperFlashyAssets sprites;
  const auto loadArt = [&]() { return loadSuperFlashyGolfAssets(sprites); };
  if (!loadArt()) {
    session.releaseBuffer();
    sprites.release();
    if (!loadArt()) {
      display.fillScreen(TFT_BLACK);
      display.setTextDatum(MC_DATUM);
      display.setTextColor(TFT_WHITE, TFT_BLACK);
      display.drawString("Game art unavailable", display.width() / 2,
                         display.height() / 2);
      delay(1200);
      return;
    }
    session.reserveBuffer();
  }
  // Keep the cloudy sky when there is room; otherwise drawSuperFlashySky
  // falls back to a flat fill while strips still run.
  if (!session.fullBuffer()) {
    sprites.sky.release();
    session.reserveBuffer();
  }
  bindSuperFlashyArt(sprites);

  uint16_t best[GOLF_COUNT];
  for (uint8_t i = 0; i < GOLF_COUNT; ++i) best[i] = loadGolfBest(i);
  bool selecting = true;
  uint8_t chosen = 0;
  uint32_t shown = 0;  // what the level screen last showed

  GolfBall ball = {};
  GolfHole holes[2] = {};  // the hole, and the secret one with the black flag
  GolfPortal portals[GOLF_MAX_PORTALS] = {};
  uint8_t portalCount = 0;
  bool secretExit = false;  // it went into the secret hole
  std::vector<GolfEgg> eggs;  // the collectibles of the hole being played
  uint8_t heldFlap = 0;       // frames since the held button last flapped
  // The map is copied, as bricks break; the gorillas and frogs are lifted out.
  // Room for the biggest map, and for what is behind each ramp in it.
  size_t mostCells = 0;
  for (uint8_t i = 0; i < GOLF_COUNT; ++i) {
    mostCells = max<size_t>(mostCells, GOLF_LEVELS[i].columns *
                                           static_cast<size_t>(GOLF_LEVELS[i].height));
  }
  std::unique_ptr<char[]> cells(new (std::nothrow) char[mostCells * 2]);
  if (!cells) {
    display.fillScreen(TFT_BLACK);
    display.setTextDatum(MC_DATUM);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString("Not enough memory", display.width() / 2,
                       display.height() / 2);
    delay(1500);
    return;
  }
  GolfGrid grid = {cells.get(), 0, 0, cells.get() + mostCells};
  GolfFoe foes[GOLF_MAX_FOES] = {};
  float camera = 0;
  float lift = 0;  // the world y at the top of the screen: below 0 above the map
  float tilt = 0;  // radians, clockwise
  uint16_t flaps = 0;
  uint8_t wing = 0;  // frames left of the wing's downstroke
  bool sunk = false, newBest = false;
  uint32_t sunkAt = 0;
  Input in;

  const auto start = [&]() {
    const GolfLevel& level = GOLF_LEVELS[chosen];
    grid.columns = level.columns;
    grid.rows = level.height;
    memset(grid.back, 0, grid.columns * grid.rows);
    holes[0].active = holes[1].active = false;
    portalCount = 0;
    secretExit = false;
    eggs.clear();
    const std::vector<uint16_t> won = loadGolfEggs(chosen);
    for (GolfFoe& foe : foes) foe.active = false, foe.carrier = 0;
    uint8_t foeCount = 0;
    for (int16_t row = 0; row < level.height; ++row) {
      for (int16_t col = 0; col < level.columns; ++col) {
        const char tile = level.rows[row][col];
        const bool foe = tile == 'G' || tile == 'g' || tile == 'f';
        const bool portal = tile >= '1' && tile <= '9';
        grid.cells[row * level.columns + col] =
            tile == 'S' || tile == 'E' || foe || portal ? '.' : tile;
        if (tile == 'E') {
          const uint16_t key = row * 512 + col;
          eggs.push_back({key, false, golfEggWon(won, key)});
        }
        if (tile == 'S') {
          ball = {col * 16 + 8.0f, (row + 1) * 16 - GOLF_R, 0, 0, 0, 1};
        } else if ((tile == 'F' || tile == 'Q') &&
                   (col == 0 || level.rows[row][col - 1] != tile)) {
          // the left tile of the pair
          holes[tile == 'Q'] = {static_cast<int16_t>(col * 16),
                                static_cast<int16_t>(row * 16), true,
                                tile == 'Q'};
        } else if (portal && portalCount < GOLF_MAX_PORTALS) {
          portals[portalCount++] = {static_cast<int16_t>(col * 16 + 8),
                                    static_cast<int16_t>(row * 16 + 8),
                                    static_cast<uint8_t>(tile - '0'), 0, 0};
        } else if (foe && foeCount < GOLF_MAX_FOES) {
          GolfFoe& e = foes[foeCount++];
          e = {};
          e.active = true;
          e.kind = tile == 'G' ? GOLF_GORILLA
                   : tile == 'g' ? GOLF_RED_GORILLA
                                 : GOLF_FROG;
          e.x = e.homeX = col * 16 + 8.0f;
          e.y = (row + 1) * 16.0f;
          e.dir = random(2) == 0 ? -1 : 1;
          e.wait = static_cast<uint8_t>(random(40));
        }
      }
    }
    // A gorilla drawn right above another stands on its head.
    for (uint8_t i = 0; i < foeCount; ++i) {
      if (foes[i].kind == GOLF_FROG) continue;
      for (uint8_t j = 0; j < foeCount; ++j) {
        if (j != i && foes[j].kind != GOLF_FROG && foes[j].x == foes[i].x &&
            foes[j].y == foes[i].y + 16.0f) {
          foes[i].carrier = j + 1;
        }
      }
    }
    // A portal sits in front of the blocks around it: the kind (grass, dirt,
    // white background, wood or cloud) that more of its four neighbours are than
    // open air, or that is on two opposite sides. The start, a gorilla, a frog
    // or a ramp does the same with dirt or white background only. It is drawn, not solid.
    for (int16_t row = 0; row < level.height; ++row) {
      for (int16_t col = 0; col < level.columns; ++col) {
        const char tile = level.rows[row][col];
        GolfSlope ramp;
        const bool isRamp = golfSlope(tile, ramp);
        if (!(tile >= '1' && tile <= '9') && tile != 'S' && tile != 'G' &&
            tile != 'g' && tile != 'f' && tile != 'E' && !isRamp) {
          continue;
        }
        const int nearC[4] = {col - 1, col + 1, col, col};
        const int nearR[4] = {row, row, row - 1, row + 1};
        char kind[4];
        for (uint8_t i = 0; i < 4; ++i) {
          const bool in = nearC[i] >= 0 && nearC[i] < level.columns &&
                          nearR[i] >= 0 && nearR[i] < level.height;
          char c = in ? level.rows[nearR[i]][nearC[i]] : 'B';
          if (c == 'h') c = 'H';  // dirt background counts as dirt
          // 0 is open air; anything else that is not a backing is neutral
          kind[i] = strchr("XYDIHWw=C", c) != nullptr ? c
                    : (c == '.' || c == 'S' || c == 'G' || c == 'g' ||
                       c == 'f' || c == 'E' || (c >= '1' && c <= '9' && c != tile))
                        ? 0
                        : 1;
        }
        const int air = (kind[0] == 0) + (kind[1] == 0) + (kind[2] == 0) +
                        (kind[3] == 0);
        for (uint8_t i = 0; i < portalCount; ++i) {  // it faces the open air
          if (portals[i].x != col * 16 + 8 || portals[i].y != row * 16 + 8) {
            continue;
          }
          // With no open air it points at the background tile instead.
          const char face = air > 0 ? 0 : 'W';
          portals[i].ax = (kind[1] == face) - (kind[0] == face);
          portals[i].ay = (kind[3] == face) - (kind[2] == face);
        }
        char best = 0;
        int most = 0;
        // A portal takes any block; the rest only dirt or white background.
        const bool portal = tile >= '1' && tile <= '9';
        const char* wanted = portal ? "WHX=YDCI" : "WHw";
        for (const char* w = wanted; *w != 0; ++w) {  // first of equals
          const char want = *w;
          if (want == 0) continue;
          int count = 0;
          for (uint8_t i = 0; i < 4; ++i) count += kind[i] == want;
          const bool opposite = (kind[0] == want && kind[1] == want) ||
                                (kind[2] == want && kind[3] == want);
          if (count > most && (count > air || opposite)) {
            best = want;
            most = count;
          }
        }
        // A waterfall on top of a ramp (or of a stack of them) runs on behind it.
        if (isRamp) {
          int up = row - 1;
          while (up >= 0 && golfSlope(level.rows[up][col], ramp)) --up;
          if (up >= 0 && level.rows[up][col] == 'w') best = 'w';
        }
        if (best != 0 && isRamp) {
          grid.back[row * level.columns + col] = best;
        } else if (best != 0) {
          grid.cells[row * level.columns + col] =
              static_cast<char>(best | 0x80);
        }
      }
    }
    golfGroupPortals(portals, portalCount);  // touching tiles make one portal
    // A direction block touching grass, or another grassy one, is drawn grassy:
    // lower case in the copy.
    for (bool changed = true; changed;) {
      changed = false;
      for (int16_t row = 0; row < level.height; ++row) {
        for (int16_t col = 0; col < level.columns; ++col) {
          const char tile = grid.at(col, row);
          if (tile != 'R' && tile != 'L' && tile != 'U' && tile != 'V') {
            continue;
          }
          const int nearC[4] = {col - 1, col + 1, col, col};
          const int nearR[4] = {row, row, row - 1, row + 1};
          for (uint8_t i = 0; i < 4; ++i) {
            const char other = grid.at(nearC[i], nearR[i]);
            if (golfGrassy(golfLook(grid, nearC[i], nearR[i])) ||
                other == 'r' || other == 'l' || other == 'u' || other == 'v') {
              grid.cells[row * level.columns + col] = tile + ('a' - 'A');
              changed = true;
              break;
            }
          }
        }
      }
    }
    // They start on the ground below where they were drawn.
    for (GolfFoe& e : foes) {
      if (!e.active || e.carrier != 0) continue;
      const float half = golfFoeHalfWidth(e.kind);
      const float ground =
          golfFloorBelow(grid, e.x - half, e.x + half - 0.01f, e.y);
      if (ground < GOLF_NO_FLOOR) e.y = ground;
    }
    golfFoeRide(foes, GOLF_MAX_FOES);  // the stacked ones onto their carriers
    camera = constrain(ball.x - W / 2, 0.0f, level.columns * 16.0f - W);
    // The view follows the egg up and down; a hole of a screenful sits still.
    lift = min(level.height * 16.0f - H, ball.y - 80);
    flaps = 0;
    wing = 0;
    tilt = 0;
    sunk = false;
    selecting = false;
  };

  while (session.next(in)) {
    if (selecting) {
      if (in.pressed == Button::Button1) {
        chosen = (chosen + GOLF_COUNT - 1) % GOLF_COUNT;
      }
      if (in.pressed == Button::Button4) chosen = (chosen + 1) % GOLF_COUNT;
      if (in.tap) {
        start();
        continue;
      }
      const uint32_t now = 1 + chosen + (session.exitBar() << 8);
      if (now == shown) continue;
      shown = now;
      session.present(
          [&](TFT_eSPI& d) { drawGolfSelect(d, chosen, best); });
      continue;
    }

    const GolfLevel& level = GOLF_LEVELS[chosen];
    if (in.tap) {  // back to the levels
      selecting = true;
      shown = 0;
      continue;
    }
    if (sunk) {
      // A moment first, so a late flap does not skip the result.
      if (millis() - sunkAt > 700) {
        if (in.pressed == Button::Button1 || in.pressed == Button::Button2) {
          start();
        } else if (in.pressed == Button::Button4) {
          // The secret hole leads to a level of its own, if it has one.
          const uint8_t after = secretExit && level.secret >= 1
                                    ? level.secret - 1
                                    : chosen + 1;
          if (after < GOLF_COUNT) {
            chosen = after;
            start();
          } else {
            selecting = true;
            shown = 0;
          }
          continue;
        }
      }
    } else if (in.pressed == Button::Button2) {
      start();
    } else if (in.pressed == Button::Button1 ||
               in.pressed == Button::Button4 ||
               ((in.held == Button::Button1 || in.held == Button::Button4) &&
                ++heldFlap >= GOLF_REPEAT_FRAMES)) {
      const Button flapping =
          in.pressed != Button::None ? in.pressed : in.held;
      const int8_t side = flapping == Button::Button4 ? 1 : -1;
      heldFlap = 0;
      golfFlap(ball, side);
      tilt += side * 0.35f;  // the flap throws it over that way
      if (flaps < 999) ++flaps;
      wing = GOLF_THRUST_FRAMES;
      audioPlayTone(740, 20);
    }

    for (GolfFoe& e : foes) golfFoeStep(e, grid);
    golfFoeRide(foes, GOLF_MAX_FOES);
    const bool grounded = golfFrame(ball, grid, holes, foes);
    ball.warped = false;
    golfPortals(ball, portals, portalCount);
    if (ball.warped) {
      audioPlayTone(980, 40);
    } else if (ball.broke > 0) {
      audioPlayTone(520, 25);
    } else if (ball.bounced) {
      audioPlayTone(330, 30);
    }
    if (wing > 0) --wing;
    // On a ramp it is never at rest: it slides.
    const bool resting =
        grounded && !ball.ramp && fabsf(ball.vx) < 0.15f && fabsf(ball.vy) < 0.3f;
    if (resting) ball.vx = 0;
    // It leans the way it flies, rolls along the ground and settles upright.
    if (tilt > PI) tilt -= 2 * PI;
    if (tilt < -PI) tilt += 2 * PI;
    if (!grounded) {
      tilt += (constrain(ball.vx * 0.16f, -0.7f, 0.7f) - tilt) * 0.15f;
    } else if (fabsf(ball.vx) > 0.6f) {
      tilt += ball.vx * 0.12f;
    } else {
      tilt *= 0.75f;
    }
    if (!sunk) {
      for (GolfEgg& egg : eggs) {
        if (!egg.got &&
            fabsf(ball.x - ((egg.key % 512) * 16 + 8)) < 12.0f &&
            fabsf(ball.y - ((egg.key / 512) * 16 + 8)) < 13.0f) {
          egg.got = true;
          audioPlayTone(1568, 60);
        }
      }
      int8_t into = -1;
      for (uint8_t i = 0; i < 2; ++i) {
        if (holes[i].active && ball.x > holes[i].x + 4 &&
            ball.x < holes[i].x + 28 && ball.y > holes[i].y + 5 &&
            ball.y < holes[i].y + 16) {  // in the cup, not under it
          into = i;
        }
      }
      if (into >= 0) {
        secretExit = holes[into].secret;
        sunk = true;
        sunkAt = millis();
        newBest = best[chosen] == 0 || flaps < best[chosen];
        if (newBest) {
          best[chosen] = flaps;
          saveGolfBest(chosen, flaps);
        }
        saveGolfEggs(chosen, eggs);
        if (secretExit) saveGolfSecret(chosen);
        audioPlayTone(flaps <= level.silver ? 1320 : 880, 200);
      } else if (ball.drowned || ball.y > level.height * 16 + 20) {
        // in water or down a pit: the hole starts over
        start();
        audioPlayTone(200, 200);
      }
    }
    const float target =
        constrain(ball.x - W / 2, 0.0f, level.columns * 16.0f - W);
    camera += (target - camera) * 0.2f;
    lift += (min(level.height * 16.0f - H, ball.y - 80) - lift) * 0.3f;

    session.present([&](TFT_eSPI& d) {
      const int16_t left = lroundf(camera);
      const int16_t up = lroundf(lift);
      if (session.fullBuffer() && sfbSkyRuns != nullptr) {
        copySuperFlashySky(session.buffer(), (left / 4) % W);
      } else {
        drawSuperFlashySky(d, (left / 4) % W, d.width(), d.height());
      }
      for (int16_t col = left / 16;
           col < level.columns && col * 16 < left + W; ++col) {
        for (int16_t row = max(0, up / 16);
             row < level.height && row * 16 < up + H; ++row) {
          drawGolfTile(d, grid, col, row, col * 16 - left, row * 16 - up);
        }
      }
      for (uint8_t i = 0; i < portalCount; ++i) {
        bool first = true;  // a group is drawn once, from its first tile
        for (uint8_t j = 0; j < i; ++j) {
          first &= portals[j].group != portals[i].group;
        }
        if (first) {
          drawGolfPortal(d, portals[i].cx - left, portals[i].cy - up, portals[i]);
        }
      }
      // The cups, then their flag posts standing in them: red for the hole,
      // black for the secret exit.
      for (const GolfHole& hole : holes) {
        if (!hole.active) continue;
        const int16_t cup = hole.x - left;
        const int16_t top = hole.y - up;
        d.fillRect(cup + 4, top, 24, 14, TFT_BLACK);
        d.fillRect(cup + 15, top - 44, 2, 58, TFT_WHITE);
        d.fillTriangle(cup + 17, top - 44, cup + 17, top - 28, cup + 35,
                       top - 36, hole.secret ? TFT_BLACK : TFT_RED);
      }

      // Gorillas and frogs, standing on their feet. Frogs puff out of step.
      for (uint8_t i = 0; i < GOLF_MAX_FOES; ++i) {
        const GolfFoe& e = foes[i];
        if (!e.active) continue;
        const int16_t mid = lroundf(e.x) - left;
        const int16_t feet = lroundf(e.y) - up;
        if (mid < -20 || mid > W + 20) continue;
        if (e.kind != GOLF_FROG) {
          drawArt(d, mid - 11, feet - 20, 23, 20,
                  e.kind == GOLF_RED_GORILLA ? sfbRedGorilla : sfbGorilla);
        } else if (e.air) {
          drawArt(d, mid - 12, feet - 25, 24, 25, sfbFrogLeaping);
        } else if ((millis() / 1200 + i) % 2 != 0) {
          drawArt(d, mid - 12, feet - 20, 25, 20, sfbFrogPuffed);
        } else {
          drawArt(d, mid - 11, feet - 20, 22, 20, sfbFrog);
        }
      }

      for (const GolfEgg& egg : eggs) {
        if (egg.got) continue;
        drawGolfPrize(d, (egg.key % 512) * 16 - left, (egg.key / 512) * 16 - up,
                      egg.saved ? EggShade::Silver : EggShade::Gold);
      }

      // The golf egg, its wings down for a moment after each flap. The middle
      // of its picture sits a pixel high so the egg rests on the ground.
      drawGolfEgg(d, lroundf(ball.x) - left, lroundf(ball.y) - 1 - up, tilt,
                  wing > 0 ? golfEggDown : golfEggUp);

      char line[48];
      char record[8] = "--";
      if (best[chosen] != 0) {
        snprintf(record, sizeof(record), "%u", best[chosen]);
      }
      snprintf(line, sizeof(line), "Level %u  Flaps %u  Best %s", chosen + 1,
               flaps, record);
      text(d, line, 6, 8, TFT_BLACK, 1, ML_DATUM);
      golfStar(d, W - 76, 9, 7, GOLF_GOLD, flaps <= level.gold);
      snprintf(line, sizeof(line), "%u", level.gold);
      text(d, line, W - 64, 9, TFT_BLACK, 1, ML_DATUM);
      golfStar(d, W - 34, 9, 7, GOLF_SILVER, flaps <= level.silver);
      snprintf(line, sizeof(line), "%u", level.silver);
      text(d, line, W - 22, 9, TFT_BLACK, 1, ML_DATUM);
      text(d, "1/4 flap  2 restart  3 levels", W / 2, 22, TFT_BLACK);
      if (!eggs.empty()) {
        unsigned have = 0;
        for (const GolfEgg& egg : eggs) have += egg.got || egg.saved;
        drawGolfPrize(d, 4, 28, EggShade::Gold);
        snprintf(line, sizeof(line), "%u/%u", have,
                 static_cast<unsigned>(eggs.size()));
        text(d, line, 22, 36, TFT_BLACK, 1, ML_DATUM);
      }

      if (sunk) {
        d.fillRoundRect(40, 60, W - 80, 110, 8, TFT_BLACK);
        d.drawRoundRect(40, 60, W - 80, 110, 8, TFT_YELLOW);
        snprintf(line, sizeof(line), secretExit ? "Secret exit: %u" : "In the hole: %u",
                 flaps);
        text(d, line, W / 2, 76, TFT_YELLOW, 2);
        golfStar(d, W / 2 - 28, 112, 20, GOLF_GOLD, flaps <= level.gold);
        golfStar(d, W / 2 + 28, 112, 20, GOLF_SILVER, flaps <= level.silver);
        text(d, newBest ? "New best!" : "", W / 2, 140, TFT_WHITE);
        const uint8_t after = secretExit && level.secret >= 1
                                  ? level.secret - 1
                                  : chosen + 1;
        text(d,
             after < GOLF_COUNT
                 ? (secretExit ? "1 again  4 secret level  3 levels"
                               : "1 again  4 next level  3 levels")
                 : "1 again  4 or 3: levels",
             W / 2, 156, TFT_WHITE);
      }
    });
  }
  sprites.release();
}

void runPong(TFT_eSPI& display, bool twoPlayer) {
  Session session(display);
  float player = (H - PONG_PADDLE_H) / 2.0f;
  float cpu = player;
  float x = W / 2.0f, y = H / 2.0f, vx = 0, vy = 0;
  float speed = 4.0f;
  float aim = 0;  // how far off center the computer tries to hit
  uint8_t mine = 0, theirs = 0;
  bool serving = true;
  int8_t serveTo = 1;
  // Two players: each paddle keeps moving; a tap turns it around. (Holding
  // buttons would not work, as only one can be read at a time.)
  int8_t playerDir = 0, cpuDir = 0;
  Input in;

  while (session.next(in)) {
    const bool over = mine >= PONG_WIN || theirs >= PONG_WIN;
    if (over) {
      if (in.tap) {
        mine = theirs = 0;
        serving = true;
      }
    } else {
      if (twoPlayer) {
        if (in.pressed == Button::Button1) playerDir = playerDir < 0 ? 1 : -1;
        if (in.pressed == Button::Button4) cpuDir = cpuDir < 0 ? 1 : -1;
        player += playerDir * PONG_TAP_SPEED;
        cpu = constrain(cpu + cpuDir * PONG_TAP_SPEED,
                        static_cast<float>(PONG_TOP),
                        static_cast<float>(H - PONG_PADDLE_H));
      } else {
        if (in.held == Button::Button1) player -= PONG_PLAYER_SPEED;
        if (in.held == Button::Button2) player += PONG_PLAYER_SPEED;
      }
      player = constrain(player, static_cast<float>(PONG_TOP),
                         static_cast<float>(H - PONG_PADDLE_H));
      if (serving) {
        x = W / 2.0f;
        y = (H + PONG_TOP) / 2.0f;
        if (in.pressed == Button::Button3) {
          serving = false;
          speed = 4.0f;
          vx = serveTo * speed * 0.9f;
          vy = random(-20, 21) / 10.0f;
          aim = random(-18, 19);
        }
      } else {
        // The computer chases the ball while it is coming, and is not perfect.
        if (!twoPlayer) {
          const float target =
              (vx > 0 ? y + aim : (H + PONG_TOP) / 2.0f) - PONG_PADDLE_H / 2.0f;
          cpu += constrain(target - cpu, -PONG_CPU_SPEED, PONG_CPU_SPEED);
          cpu = constrain(cpu, static_cast<float>(PONG_TOP),
                          static_cast<float>(H - PONG_PADDLE_H));
        }

        const float prevX = x;
        x += vx;
        y += vy;
        if (y < PONG_TOP + 3 || y > H - 3) {
          vy = -vy;
          y = constrain(y, PONG_TOP + 3.0f, H - 3.0f);
          audioPlayTone(330, 15);
        }
        // Bounce when the ball crosses a paddle's face during this tick.
        const auto bounce = [&](float paddleY, float dir) {
          speed = min(8.0f, speed + 0.25f);
          const float offset = constrain(
              (y - paddleY - PONG_PADDLE_H / 2.0f) / (PONG_PADDLE_H / 2.0f),
              -1.0f, 1.0f);
          vy = speed * offset * 0.75f;
          vx = dir * sqrtf(speed * speed - vy * vy);
          aim = random(-24, 25);
          audioPlayTone(660, 20);
        };
        const float leftFace = PONG_LEFT + PONG_PADDLE_W + 3;
        const float rightFace = PONG_RIGHT - 3;
        if (vx < 0 && prevX >= leftFace && x < leftFace && y >= player - 3 &&
            y <= player + PONG_PADDLE_H + 3) {
          x = leftFace;
          bounce(player, 1);
        } else if (vx > 0 && prevX <= rightFace && x > rightFace &&
                   y >= cpu - 3 && y <= cpu + PONG_PADDLE_H + 3) {
          x = rightFace;
          bounce(cpu, -1);
        }
        if (x < -6 || x > W + 6) {
          if (x < 0) {
            ++theirs;
            serveTo = -1;
          } else {
            ++mine;
            serveTo = 1;
          }
          serving = true;
          playerDir = cpuDir = 0;
          audioPlayTone(x < 0 ? 200 : 1046, 150);
        }
      }
    }

    TFT_eSPI& d = session.canvas();
    d.fillRect(0, 0, W, H, TFT_BLACK);
    for (int16_t ly = PONG_TOP; ly < H; ly += 14) {
      d.fillRect(W / 2 - 1, ly, 2, 8, TFT_DARKGREY);
    }
    char score[8];
    snprintf(score, sizeof(score), "%u", mine);
    text(d, score, W / 2 - 30, 12, TFT_WHITE, 2);
    snprintf(score, sizeof(score), "%u", theirs);
    text(d, score, W / 2 + 30, 12, TFT_WHITE, 2);
    d.fillRect(PONG_LEFT, static_cast<int16_t>(player), PONG_PADDLE_W,
               PONG_PADDLE_H, TFT_CYAN);
    d.fillRect(PONG_RIGHT, static_cast<int16_t>(cpu), PONG_PADDLE_W,
               PONG_PADDLE_H, TFT_ORANGE);
    d.fillRect(static_cast<int16_t>(x) - 3, static_cast<int16_t>(y) - 3, 6, 6,
               TFT_WHITE);
    if (mine >= PONG_WIN || theirs >= PONG_WIN) {
      const char* title = mine > theirs
                              ? (twoPlayer ? "Left wins!" : "You win!")
                              : (twoPlayer ? "Right wins!" : "CPU wins");
      banner(d, title, "BTN3: play again");
    } else if (serving) {
      text(d,
           twoPlayer ? "3 serve   tap 1: left   tap 4: right"
                     : "BTN3: serve    1 up  2 down",
           W / 2, H - 12, TFT_LIGHTGREY);
    }
    session.show();
  }
}

void drawTicTacToeIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  const int16_t left = x + 27, top = y + 3;
  for (int8_t i = 1; i < 3; ++i) {
    d.fillRect(left + i * 14 - 1, top, 2, 42, TFT_DARKGREY);
    d.fillRect(left, top + i * 14 - 1, 42, 2, TFT_DARKGREY);
  }
  const auto cross = [&](int16_t cx, int16_t cy) {
    d.drawLine(cx - 4, cy - 4, cx + 4, cy + 4, TFT_CYAN);
    d.drawLine(cx + 4, cy - 4, cx - 4, cy + 4, TFT_CYAN);
  };
  cross(left + 7, top + 7);
  cross(left + 21, top + 21);
  cross(left + 35, top + 35);
  d.drawCircle(left + 35, top + 7, 5, TFT_ORANGE);
  d.drawCircle(left + 7, top + 35, 5, TFT_ORANGE);
}

void drawCheckersIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  const int16_t left = x + 24, top = y + 1;
  for (uint8_t i = 0; i < 36; ++i) {
    const uint8_t row = i / 6, col = i % 6;
    const int16_t sx = left + col * 8, sy = top + row * 8;
    const bool dark = (row + col) % 2 != 0;
    d.fillRect(sx, sy, 8, 8, dark ? DARK_SQUARE : LIGHT_SQUARE);
    if (!dark || row == 2 || row == 3) continue;
    d.fillCircle(sx + 4, sy + 4, 3, row < 2 ? TFT_BLACK : TFT_RED);
  }
}

void drawChessIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  const int16_t left = x + 20, top = y + 6;
  for (uint8_t i = 0; i < 2; ++i) {
    d.fillRect(left + i * 28, top, 28, 36, i == 0 ? DARK_SQUARE : LIGHT_SQUARE);
  }
  drawChessPiece(d, chess::KING, left + 2, top + 6);
  drawChessPiece(d, chess::KNIGHT | chess::BLACK, left + 30, top + 6);
}

void drawFlashyGolfIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  // Same sky box as the Flashy Birds and Runner tiles. The tile itself is
  // black, so without this the golf picture has no background.
  const int16_t left = x + 8;
  drawSuperFlashySkyThumbnail(d, left, y, 80, 58);
  // Far off: the top of a hill, and the flag on it.
  for (int16_t row = 46; row < 58; ++row) {
    const float rise = (59 - row) / 13.0f;
    const int16_t half = lroundf(27.0f * sqrtf(max(0.0f, 1.0f - rise * rise)));
    const int16_t from = 77 - half;
    d.drawFastHLine(left + from, y + row, min<int16_t>(80, 77 + half) - from,
                    0x4D2A);
  }
  d.drawFastVLine(left + 66, y + 26, 22, TFT_WHITE);
  d.fillTriangle(left + 67, y + 26, left + 67, y + 33, left + 76, y + 29,
                 TFT_RED);
  // Close up: the golf egg, three times its size.
  drawArt(d, left + 1, y + 7, 20, 16, golfEggUp, false, 60, 48);
  // Just the top of the grass along the bottom.
  for (int16_t i = 0; i < 5; ++i) {
    drawArt(d, left + i * 16, y + 52, 16, 6, sfbGrass);
  }
}

void drawRockPaperScissorsIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  d.fillCircle(x + 20, y + 24, 12, TFT_DARKGREY);
  d.drawCircle(x + 20, y + 24, 12, TFT_WHITE);
  d.fillRect(x + 38, y + 10, 20, 28, TFT_WHITE);
  for (int16_t line = 16; line <= 32; line += 6) {
    d.drawFastHLine(x + 41, y + line, 14, TFT_BLUE);
  }
  d.drawLine(x + 66, y + 10, x + 80, y + 30, TFT_LIGHTGREY);
  d.drawLine(x + 80, y + 10, x + 66, y + 30, TFT_LIGHTGREY);
  d.drawCircle(x + 66, y + 35, 4, TFT_RED);
  d.drawCircle(x + 80, y + 35, 4, TFT_RED);
}

void drawPongIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  d.fillRect(x + 18, y + 8, 5, 22, TFT_CYAN);
  d.fillRect(x + 73, y + 18, 5, 22, TFT_ORANGE);
  for (int16_t ly = 4; ly < 44; ly += 9) {
    d.fillRect(x + 47, y + ly, 2, 5, TFT_DARKGREY);
  }
  d.fillRect(x + 56, y + 17, 6, 6, TFT_WHITE);
}

void drawRunnerThumbnail(TFT_eSPI& d, const uint16_t* falcon, int16_t x,
                         int16_t y) {
  drawSuperFlashySkyThumbnail(d, x, y, 80, 58);
  for (int16_t i = 0; i < 5; ++i) {
    drawArt(d, x + i * 16, y + 42, 16, 16, sfbGrass);
  }
  if (falcon != nullptr) {
    drawArt(d, x + 42, y + 3, 48, 48, falcon, true, 24, 24);
  }
  drawArt(d, x + 57, y + 22, sfbGorillaWidth, sfbGorillaHeight, sfbGorilla);
  drawArt(d, x + 34, y + 22, sfbFrogWidth, sfbFrogHeight, sfbFrog);
  drawArt(d, x + 3, y + 11, 32, 32, sfbWalk0);
}
