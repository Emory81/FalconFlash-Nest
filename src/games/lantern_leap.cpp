#include "games/lantern_leap.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cstdio>

#include "audio/audio_helper.h"
#include "device_config.h"
#include "games/lantern_rules.h"
#include "input/button_input.h"

// Controls (only one button can be read at a time):
//   Level screen: BTN1 / BTN4 choose, BTN2 practice on or off, BTN3 play,
//                 hold BTN3 for 3 seconds to exit.
//   Playing:      BTN3 jump (hold to keep jumping, or to rise on the breeze),
//                 BTN1 back to the level screen.
// Practice mode goes back to the last checkpoint instead of the start.
namespace {
constexpr int16_t W = 320, H = 240;
constexpr int16_t TOP = 120;      // where the level's top row is on screen
constexpr int16_t GROUND = TOP + (lantern::ROWS - 1) * lantern::TILE;
constexpr int16_t LANTERN_X = 70;
constexpr uint32_t EXIT_HOLD_MS = 3000;
constexpr uint32_t EXIT_SHOW_MS = 800;
constexpr uint32_t DEATH_MS = 700;
constexpr uint8_t SPEAKER_PIN = 26;
constexpr uint8_t SOUND_CHANNEL = 4;
constexpr uint32_t NOTE_MS = 140;
constexpr const char* STORE = "lantern";

// ---- The tunes: a note an eighth, 0 is a rest ----------------------------

constexpr uint16_t TUNE_1[] = {
    294, 0,   440, 392, 440, 0,   587, 0,   523, 440, 392, 0,   349, 392, 440, 0,
    294, 0,   440, 392, 440, 0,   659, 0,   587, 523, 440, 392, 440, 0,   294, 0};
constexpr uint16_t TUNE_2[] = {
    330, 494, 0,   330, 587, 494, 0,   440, 392, 0,   494, 392, 370, 0,   247, 0,
    330, 494, 0,   330, 659, 587, 0,   494, 523, 494, 440, 392, 370, 440, 330, 0};
constexpr uint16_t TUNE_3[] = {
    220, 330, 440, 0,   523, 440, 330, 0,   247, 370, 494, 0,   587, 494, 370, 0,
    262, 392, 523, 659, 587, 523, 494, 0,   440, 415, 440, 494, 523, 0,   440, 0};
struct Tune {
  const uint16_t* notes;
  uint8_t count;
};
constexpr Tune TUNES[lantern::LEVELS] = {{TUNE_1, 32}, {TUNE_2, 32},
                                         {TUNE_3, 32}};

// ---- Buttons and sound, on the other core --------------------------------

// Drawing a frame takes long enough to miss a quick tap, so a task reads the
// button and keeps the music in time while the screen is busy.
struct Io {
  volatile Button button = Button::None;
  volatile uint32_t presses = 0;  // times BTN3 has gone down
  volatile int8_t song = -1;      // the level's tune playing, or -1
  volatile uint32_t songStart = 0;
  volatile uint16_t effect = 0;   // a sound over the tune
  volatile uint32_t effectEnd = 0;
  volatile bool quit = false;
  volatile bool done = false;
};
Io io;

void effect(uint16_t frequency, uint16_t ms) {
  io.effect = frequency;
  io.effectEnd = millis() + ms;
}

void ioTask(void*) {
  uint16_t sounding = 0;
  Button before = Button::None;
  while (!io.quit) {
    const Button now = readButton();
    if (now == Button::Button3 && before != now) io.presses = io.presses + 1;
    before = now;
    io.button = now;

    uint16_t note = 0;
    const uint32_t ms = millis();
    const int8_t song = io.song;
    if (static_cast<int32_t>(io.effectEnd - ms) > 0) {
      note = io.effect;
    } else if (song >= 0) {
      const uint32_t at = ms - io.songStart;
      // A short gap at the end of each note keeps repeats apart.
      if (at % NOTE_MS < NOTE_MS - 25) {
        note = TUNES[song].notes[at / NOTE_MS % TUNES[song].count];
      }
    }
    if (deviceConfig().audioMuted) note = 0;
    if (note != sounding) {
      sounding = note;
      ledcWriteTone(SOUND_CHANNEL, note);
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  ledcWriteTone(SOUND_CHANNEL, 0);
  io.done = true;
  vTaskDelete(nullptr);
}

// ---- Saved progress ------------------------------------------------------

struct Record {
  uint8_t best;       // percent, without practice
  uint8_t practice;   // percent, with
  uint8_t sparks;     // bits, from any run without practice
};

Record loadRecord(uint8_t level) {
  Preferences preferences;
  preferences.begin(STORE, true);
  char key[4];
  Record record;
  snprintf(key, sizeof(key), "b%u", level);
  record.best = preferences.getUChar(key, 0);
  snprintf(key, sizeof(key), "p%u", level);
  record.practice = preferences.getUChar(key, 0);
  snprintf(key, sizeof(key), "s%u", level);
  record.sparks = preferences.getUChar(key, 0);
  preferences.end();
  return record;
}

void saveRecord(uint8_t level, const Record& record) {
  Preferences preferences;
  preferences.begin(STORE, false);
  char key[4];
  snprintf(key, sizeof(key), "b%u", level);
  preferences.putUChar(key, record.best);
  snprintf(key, sizeof(key), "p%u", level);
  preferences.putUChar(key, record.practice);
  snprintf(key, sizeof(key), "s%u", level);
  preferences.putUChar(key, record.sparks);
  preferences.end();
}

// ---- Drawing -------------------------------------------------------------

void label(TFT_eSPI& d, const char* s, int16_t x, int16_t y, uint16_t color,
           uint8_t size = 1, uint8_t datum = MC_DATUM) {
  d.setTextFont(1);
  d.setTextSize(size);
  d.setTextDatum(datum);
  d.setTextColor(color);
  d.drawString(s, x, y);
}

void drawSky(TFT_eSPI& d, uint8_t level, int32_t scroll) {
  static const uint16_t SKY[lantern::LEVELS][4] = {
      {0x0847, 0x1089, 0x18CB, 0x292D},   // deep blue
      {0x0104, 0x0187, 0x020A, 0x02AC},   // teal
      {0x1806, 0x3008, 0x48A9, 0x694A}};  // plum
  for (int16_t band = 0; band < 4; ++band) {
    d.fillRect(0, band * 50, W, 50, SKY[level][band]);
  }
  d.fillRect(0, 200, W, H - 200, SKY[level][3]);
  for (int i = 0; i < 26; ++i) {  // stars
    const int16_t x = (i * 137 + W - scroll / 16 % W) % W;
    d.drawPixel(x, 4 + i * 53 % 110, i % 3 ? TFT_LIGHTGREY : TFT_WHITE);
  }
  d.fillCircle(264, 52, 17, 0xFFDA);  // the moon
  d.fillCircle(272, 46, 14, SKY[level][1]);
  // Far hills, then nearer pines, each sliding at its own pace.
  for (int i = 0; i < 5; ++i) {
    const int16_t x = i * 100 - scroll / 8 % 100;
    d.fillCircle(x, 232, 58 + (i & 1) * 8, 0x10C6);
  }
  for (int i = 0; i < 10; ++i) {
    const int16_t x = i * 44 - scroll / 3 % 88;
    const int16_t tall = i % 2 ? 58 : 40;
    d.fillTriangle(x - 17, GROUND, x, GROUND - tall, x + 17, GROUND, 0x0903);
  }
}

void drawFirefly(TFT_eSPI& d, int16_t x, int16_t y, uint32_t ms) {
  const int16_t glow = 9 + static_cast<int16_t>(ms / 130 % 3);
  d.drawCircle(x, y, glow, 0x8C40);
  d.fillCircle(x, y, 5, 0xFFE0);
  d.fillCircle(x, y, 2, TFT_WHITE);
  d.drawLine(x - 2, y - 4, x - 6, y - 8, TFT_LIGHTGREY);
  d.drawLine(x + 2, y - 4, x + 6, y - 8, TFT_LIGHTGREY);
}

void drawSpark(TFT_eSPI& d, int16_t x, int16_t y) {
  d.fillTriangle(x, y - 7, x - 3, y, x + 3, y, 0x7FFF);
  d.fillTriangle(x, y + 7, x - 3, y, x + 3, y, 0x7FFF);
  d.fillTriangle(x - 7, y, x, y - 3, x, y + 3, 0x7FFF);
  d.fillTriangle(x + 7, y, x, y - 3, x, y + 3, 0x7FFF);
  d.fillCircle(x, y, 2, TFT_WHITE);
}

void drawTiles(TFT_eSPI& d, const lantern::Game& game, uint32_t ms) {
  using lantern::TILE;
  const int32_t camera = game.x / lantern::SUB - LANTERN_X;
  const int first = camera / TILE - 1;
  int sparksBefore = -1;
  for (int col = first; col <= first + W / TILE + 2; ++col) {
    const int16_t x = col * TILE - camera;
    for (int row = 0; row < lantern::ROWS; ++row) {
      const char tile = lantern::tileAt(game.level, col, row);
      const int16_t y = TOP + row * TILE;
      switch (tile) {
        case '=':
          d.fillRect(x, y, TILE, H - y, 0x3960);
          d.fillRect(x, y, TILE, 4, 0x3D8A);  // moss
          d.fillRect(x + (col * 5 & 7), y + 4, 3, 3, 0x3D8A);
          d.fillRect(x + (col * 11 & 11), y + 16 + (col & 3) * 4, 4, 3, 0x6269);
          break;
        case '#':
          d.fillRect(x, y, TILE, TILE, 0x7A23);
          d.drawRect(x, y, TILE, TILE, 0xC448);
          d.drawCircle(x + 8, y + 8, 5, 0xC448);
          d.drawCircle(x + 8, y + 8, 2, 0xC448);
          break;
        case '^':
          d.fillTriangle(x + 1, y + 15, x + 5, y + 5, x + 9, y + 15, 0x9A6D);
          d.fillTriangle(x + 7, y + 15, x + 11, y + 4, x + 15, y + 15, 0x9A6D);
          d.fillRect(x + 4, y + 5, 2, 3, 0xF98A);
          d.fillRect(x + 10, y + 4, 2, 3, 0xF98A);
          break;
        case 'v':
          d.drawFastVLine(x + 8, 0, y, 0x3206);  // the vine it hangs from
          d.fillTriangle(x + 1, y, x + 5, y + 11, x + 9, y, 0x9A6D);
          d.fillTriangle(x + 7, y, x + 11, y + 12, x + 15, y, 0x9A6D);
          d.fillRect(x + 4, y + 8, 2, 3, 0xF98A);
          d.fillRect(x + 10, y + 9, 2, 3, 0xF98A);
          break;
        case 'm':
          d.fillRect(x + 5, y + 11, 6, 5, 0xEF5B);
          d.fillRoundRect(x, y + 6, TILE, 7, 3, 0xD1A6);
          d.fillRect(x + 3, y + 8, 2, 2, TFT_WHITE);
          d.fillRect(x + 10, y + 7, 3, 2, TFT_WHITE);
          break;
        case 'o':
          drawFirefly(d, x + 8, y + 8, ms);
          break;
        case '*': {
          if (sparksBefore < 0) {
            sparksBefore = lantern::countBefore(game.level, col, '*');
          }
          if (!(game.sparks & (1u << sparksBefore))) {
            drawSpark(d, x + 8, y + 8);
          }
          ++sparksBefore;
          break;
        }
        case 'G':
        case 'W':  // streaks of wind where the breeze starts and ends
          d.drawFastHLine(x + (ms / 40 + row * 5) % 8, y + 4 + row % 3 * 3, 10,
                          tile == 'G' ? 0x7FFF : 0xFD20);
          break;
        default:
          break;
      }
    }
    if (lantern::tileAt(game.level, col, lantern::ROWS - 1) == '.') {
      d.fillRect(x, GROUND + 6, TILE, H - GROUND - 6, 0x1A8F);  // pond
      d.drawFastHLine(x + (ms / 90 + col * 7) % 9, GROUND + 10, 7, 0x5D9B);
    }
  }
}

// The lantern, with its 12 x 12 hit box at (x, y).
void drawLantern(TFT_eSPI& d, int16_t x, int16_t y, int16_t rising,
                 bool gliding, uint32_t ms) {
  if (gliding) {  // held up by a big leaf
    d.fillTriangle(x - 8, y - 9, x + 6, y - 17, x + 20, y - 9, 0x5D47);
    d.drawLine(x - 8, y - 9, x + 5, y - 2, TFT_LIGHTGREY);
    d.drawLine(x + 20, y - 9, x + 7, y - 2, TFT_LIGHTGREY);
  }
  // It stretches a little going up or down.
  const int16_t stretch = abs(rising) > 3 ? 1 : 0;
  d.drawCircle(x + 6, y + 6, 11, 0x9B20);  // glow
  d.fillRoundRect(x - 1 + stretch, y - 1 - stretch, 14 - 2 * stretch,
                  14 + 2 * stretch, 5, 0xFB20);
  d.drawFastVLine(x + 3, y, 12, 0xFE60);
  d.drawFastVLine(x + 8, y, 12, 0xFE60);
  d.fillRect(x + 2, y - 3 - stretch, 8, 2, 0xC4A0);  // caps
  d.fillRect(x + 2, y + 13 + stretch, 8, 2, 0xC4A0);
  d.fillRect(x + 6, y + 4, 2, 3, TFT_BLACK);  // eyes, looking ahead
  d.fillRect(x + 10, y + 4, 2, 3, TFT_BLACK);
  const int16_t sway = static_cast<int16_t>(ms / 90 % 4) - 2;
  d.drawLine(x + 5, y + 15, x + 1 + sway, y + 20, 0xF800);  // tassel
}

struct Run {
  lantern::Game game;
  bool practice;
  uint32_t attempt;
  uint32_t diedAt;  // 0 while going
  Record record;
};

void drawPlay(TFT_eSPI& d, const Run& run, uint32_t ms) {
  const lantern::Game& game = run.game;
  drawSky(d, game.level, game.x / lantern::SUB);
  drawTiles(d, game, ms);
  const int16_t y = TOP + game.y / lantern::SUB;
  if (run.diedAt == 0) {
    drawLantern(d, LANTERN_X, y, game.vy / lantern::SUB, game.gliding, ms);
  } else {  // scraps of paper flying apart
    const int16_t t = (ms - run.diedAt) / 16;
    for (int i = 0; i < 8; ++i) {
      static const int8_t DX[8] = {2, 1, 0, -1, -2, -1, 0, 1};
      static const int8_t DY[8] = {0, 1, 2, 1, 0, -1, -2, -1};
      d.fillRect(LANTERN_X + 6 + DX[i] * t, y + 6 + DY[i] * t, 4, 4,
                 i & 1 ? 0xFB20 : 0xFE60);
    }
  }

  const uint8_t percent = lantern::progress(game);
  d.drawRoundRect(70, 8, 180, 9, 4, TFT_WHITE);
  d.fillRect(72, 10, 176 * percent / 100, 5, 0xFE60);
  char line[32];
  snprintf(line, sizeof(line), "%u%%", percent);
  label(d, line, 256, 13, TFT_WHITE, 1, ML_DATUM);
  snprintf(line, sizeof(line), "Try %lu",
           static_cast<unsigned long>(run.attempt));
  label(d, line, 6, 13, TFT_WHITE, 1, ML_DATUM);
  if (run.practice) label(d, "PRACTICE", W / 2, 27, 0x7FFF);

  if (game.won) {
    d.fillRoundRect(50, 56, W - 100, 62, 6, TFT_BLACK);
    d.drawRoundRect(50, 56, W - 100, 62, 6, TFT_YELLOW);
    label(d, run.practice ? "Practised!" : "Level lit!", W / 2, 76, TFT_YELLOW,
          3);
    label(d, "3: levels", W / 2, 103, TFT_LIGHTGREY);
  }
}

void drawLevels(TFT_eSPI& d, uint8_t level, bool practice,
                const Record& record, uint32_t heldMs, uint32_t ms) {
  drawSky(d, level, ms / 25);
  d.fillRect(0, GROUND, W, H - GROUND, 0x3960);
  d.fillRect(0, GROUND, W, 4, 0x3D8A);
  drawLantern(d, W / 2 - 6, GROUND - 16 - abs(static_cast<int>(ms / 30 % 40) - 20),
              0, false, ms);

  label(d, "LANTERN LEAP", W / 2, 20, 0xFE60, 3);
  d.fillRoundRect(46, 40, W - 92, 76, 8, TFT_BLACK);
  d.drawRoundRect(46, 40, W - 92, 76, 8, TFT_WHITE);
  d.fillTriangle(30, 78, 40, 70, 40, 86, TFT_YELLOW);
  d.fillTriangle(W - 30, 78, W - 40, 70, W - 40, 86, TFT_YELLOW);
  char line[40];
  label(d, lantern::LEVEL[level].name, W / 2, 55, TFT_WHITE, 2);
  snprintf(line, sizeof(line), "Best %u%%   Practice %u%%", record.best,
           record.practice);
  label(d, line, W / 2, 76, TFT_LIGHTGREY);
  const int sparks = lantern::countBefore(level, lantern::length(level), '*');
  for (int i = 0; i < sparks; ++i) {
    const int16_t x = W / 2 - (sparks - 1) * 9 + i * 18;
    if (record.sparks & (1u << i)) {
      drawSpark(d, x, 96);
    } else {
      d.drawCircle(x, 96, 4, TFT_DARKGREY);
    }
  }
  label(d, practice ? "Practice: ON" : "Practice: off", W / 2, 130,
        practice ? 0x7FFF : TFT_LIGHTGREY);
  label(d, "1/4 level   2 practice   3 play", W / 2, 216, TFT_WHITE);
  label(d, "In play: 3 jump, 1 back.  Hold 3 here: exit", W / 2, 228,
        TFT_LIGHTGREY);

  if (heldMs >= EXIT_SHOW_MS) {
    d.fillRoundRect(20, 20, W - 40, 22, 4, TFT_BLACK);
    d.drawRoundRect(20, 20, W - 40, 22, 4, TFT_WHITE);
    d.fillRect(24, 34, (W - 48) * min(heldMs, EXIT_HOLD_MS) / EXIT_HOLD_MS, 4,
               TFT_YELLOW);
    label(d, "Keep holding BTN3 to exit", W / 2, 27, TFT_WHITE);
  }
}
}  // namespace

void runLanternLeap(TFT_eSPI& display) {
  waitForButtonRelease();
  audioBegin();
  ledcSetup(SOUND_CHANNEL, 1000, 8);
  ledcAttachPin(SPEAKER_PIN, SOUND_CHANNEL);
  ledcWriteTone(SOUND_CHANNEL, 0);

  // The whole screen if it fits, else drawn in bands.
  TFT_eSprite frame(&display);
  frame.setColorDepth(8);
  int16_t bandRows = H;
  if (frame.createSprite(W, bandRows) == nullptr) {
    bandRows = 80;
    frame.createSprite(W, bandRows);
  }

  io = Io{};
  const bool tasked =
      xTaskCreatePinnedToCore(ioTask, "lantern", 4096, nullptr, 2, nullptr,
                              0) == pdPASS;

  bool choosing = true;
  uint8_t level = 0;
  bool practice = false;
  Run run = {};
  run.record = loadRecord(level);
  lantern::Game checkpoint = {};
  int checkpointPiece = 0;
  uint32_t seenPresses = 0;
  Button down = Button::None;
  uint32_t downSince = 0;
  uint32_t clock = 0;  // the time the game has been stepped up to
  bool armedExit = false;  // BTN3 went down on the level screen
  uint32_t exitHeld = 0;   // and has been down this long

  // Keep what this run reached.
  const auto bank = [&]() {
    const uint8_t percent = lantern::progress(run.game);
    bool changed = false;
    uint8_t& best = run.practice ? run.record.practice : run.record.best;
    if (percent > best) {
      best = percent;
      changed = true;
    }
    if (!run.practice && (run.game.sparks & ~run.record.sparks)) {
      run.record.sparks |= run.game.sparks;
      changed = true;
    }
    if (changed) saveRecord(run.game.level, run.record);
  };

  const auto restart = [&](bool fromCheckpoint) {
    if (fromCheckpoint) {
      run.game = checkpoint;
    } else {
      lantern::reset(run.game, level);
      checkpoint = run.game;
      checkpointPiece = 0;
    }
    run.diedAt = 0;
    ++run.attempt;
    seenPresses = io.presses;
    clock = millis();
    io.songStart = clock;
    io.song = level;
  };

  while (tasked) {
    const uint32_t ms = millis();
    const Button held = io.button;
    Button pressed = Button::None;
    if (held != down) {
      down = held;
      downSince = ms;
      pressed = held;
    }

    if (choosing) {
      if (pressed == Button::Button1 || pressed == Button::Button4) {
        const int step = pressed == Button::Button1 ? lantern::LEVELS - 1 : 1;
        level = (level + step) % lantern::LEVELS;
        run.record = loadRecord(level);
      } else if (pressed == Button::Button2) {
        practice = !practice;
      } else if (pressed == Button::Button3) {
        armedExit = true;
        exitHeld = 0;
      }
      if (held == Button::Button3 && armedExit) {
        exitHeld = ms - downSince;
        if (exitHeld >= EXIT_HOLD_MS) break;
      } else if (armedExit) {  // let go: play, unless it was a long hold
        armedExit = false;
        if (held == Button::None && exitHeld < EXIT_SHOW_MS) {
          choosing = false;
          run.practice = practice;
          run.attempt = 0;
          restart(false);
          continue;
        }
      }
    } else if (pressed == Button::Button1) {
      bank();
      choosing = true;
      io.song = -1;
    } else if (run.game.won) {
      if (pressed == Button::Button3) {
        choosing = true;
      }
    } else if (run.diedAt != 0) {
      if (ms - run.diedAt >= DEATH_MS) restart(run.practice);
    } else {
      // Catch the game up with the clock, but never by a jump the player
      // could not see.
      if (ms - clock > 6 * lantern::STEP_MS) {
        clock = ms - 6 * lantern::STEP_MS;
      }
      while (ms - clock >= lantern::STEP_MS && !run.game.dead &&
             !run.game.won) {
        clock += lantern::STEP_MS;
        const uint32_t presses = io.presses;
        const uint16_t events =
            lantern::step(run.game, io.button == Button::Button3,
                          presses != seenPresses);
        seenPresses = presses;
        if (events & lantern::GOT_SPARK) effect(1568, 90);
        if (events & lantern::DIED) {
          bank();
          run.diedAt = millis();
          io.song = -1;
          effect(131, 220);
        } else if (events & lantern::WON) {
          bank();
          io.song = -1;
          effect(1047, 500);
        } else if (run.practice && (run.game.grounded || run.game.gliding)) {
          // Each piece starts on clear ground: a safe place to come back to.
          int local = 0;
          const int piece = lantern::pieceAt(
              run.game.level,
              run.game.x / lantern::SUB / lantern::TILE, local);
          if (piece > checkpointPiece && local < 3) {
            checkpointPiece = piece;
            checkpoint = run.game;
            checkpoint.vy = 0;
            checkpoint.armed = false;
          }
        }
      }
    }

    const auto scene = [&](TFT_eSPI& d) {
      if (choosing) {
        const uint32_t heldMs =
            armedExit && held == Button::Button3 ? ms - downSince : 0;
        drawLevels(d, level, practice, run.record, heldMs, ms);
      } else {
        drawPlay(d, run, ms);
      }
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
    delay(2);
  }

  if (tasked) {
    io.quit = true;
    while (!io.done) delay(5);
  }
  ledcDetachPin(SPEAKER_PIN);
  audioEnd();
  frame.deleteSprite();
  waitForButtonRelease();
}

void drawLanternLeapIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  const int16_t left = x + 8;
  d.fillRect(left, y, 80, 58, 0x1089);                // night
  d.fillCircle(left + 66, y + 12, 7, 0xFFDA);         // moon
  d.fillCircle(left + 69, y + 9, 6, 0x1089);
  d.fillRect(left, y + 46, 80, 12, 0x3960);           // ground
  d.fillRect(left, y + 46, 80, 3, 0x3D8A);
  d.fillTriangle(left + 48, y + 45, left + 53, y + 34, left + 58, y + 45,
                 0x9A6D);                             // thorns
  d.fillTriangle(left + 56, y + 45, left + 62, y + 32, left + 68, y + 45,
                 0x9A6D);
  drawLantern(d, left + 24, y + 16, 0, false, 0);
  for (int i = 0; i < 4; ++i) {                       // its leaping path
    d.fillRect(left + 4 + i * 5, y + 42 - i * 5, 2, 2, TFT_LIGHTGREY);
  }
}
