#include "games/flashy_road.h"

#include <Arduino.h>

#include <cstdio>
#include <memory>

#include "audio/audio_helper.h"
#include "game_assets.h"
#include "games/road_art.h"
#include "games/road_rules.h"
#include "input/button_input.h"
#include "leaderboard.h"

// Controls (only one button can be read at a time):
//   BTN3 hop forward, BTN2 hop back, BTN1 left, BTN4 right.
//   Hold BTN3 for 3 seconds to exit.
namespace {
constexpr uint32_t FRAME_MS = 30;
constexpr uint32_t EXIT_HOLD_MS = 3000;
constexpr uint32_t EXIT_SHOW_MS = 800;
constexpr const char* BOARD = "road";

enum class State : uint8_t { Ready, Playing, Dying, Over };

road::Move moveFor(Button button) {
  switch (button) {
    case Button::Button1:
      return road::Move::Left;
    case Button::Button2:
      return road::Move::Back;
    case Button::Button3:
      return road::Move::Forward;
    case Button::Button4:
      return road::Move::Right;
    default:
      return road::Move::None;
  }
}

const char* causeOf(road::Death death) {
  switch (death) {
    case road::Death::Car:
      return "Flattened!";
    case road::Death::Train:
      return "Hit by the express!";
    case road::Death::Water:
      return "Splash!";
    case road::Death::Swept:
      return "Swept away!";
    default:
      return "The hawk got you!";
  }
}

void label(TFT_eSPI& d, const char* s, int16_t x, int16_t y, uint16_t color,
           uint8_t size = 1, uint8_t datum = MC_DATUM) {
  d.setTextFont(1);
  d.setTextSize(size);
  d.setTextDatum(datum);
  d.setTextColor(color);
  d.drawString(s, x, y);
}

// Text with a dark copy behind it, to stand out on any ground.
void shadowed(TFT_eSPI& d, const char* s, int16_t x, int16_t y, uint16_t color,
              uint8_t size, uint8_t datum) {
  label(d, s, x + 1, y + 1, TFT_BLACK, size, datum);
  label(d, s, x, y, color, size, datum);
}

struct Screen {
  State state;
  uint32_t best;
  bool newBest;
  uint32_t heldMs;
};

void drawScene(TFT_eSPI& d, const road::Game& game, const road::Art& art,
               uint8_t since, const Screen& screen) {
  road::drawWorld(d, game, art, since);

  char line[40];
  snprintf(line, sizeof(line), "%lu",
           static_cast<unsigned long>(road::score(game)));
  shadowed(d, line, 6, 6, TFT_WHITE, 3, TL_DATUM);
  snprintf(line, sizeof(line), "Best %lu",
           static_cast<unsigned long>(screen.best));
  shadowed(d, line, 6, 34, TFT_WHITE, 1, TL_DATUM);
  snprintf(line, sizeof(line), "Eggs %u", game.eggs);
  shadowed(d, line, road::W - 6, 6, TFT_YELLOW, 2, TR_DATUM);

  if (screen.state == State::Ready) {
    d.fillRoundRect(40, 50, road::W - 80, 78, 6, TFT_BLACK);
    d.drawRoundRect(40, 50, road::W - 80, 78, 6, TFT_YELLOW);
    label(d, "FLASHY ROAD", road::W / 2, 68, TFT_YELLOW, 3);
    label(d, "3 forward   2 back", road::W / 2, 94, TFT_WHITE);
    label(d, "1 left   4 right", road::W / 2, 106, TFT_WHITE);
    label(d, "Press 3 to hop. Hold 3: exit", road::W / 2, 119, TFT_LIGHTGREY);
  } else if (screen.state == State::Over) {
    d.fillRoundRect(40, 60, road::W - 80, 70, 6, TFT_BLACK);
    d.drawRoundRect(40, 60, road::W - 80, 70, 6, TFT_YELLOW);
    label(d, causeOf(game.death), road::W / 2, 78, TFT_YELLOW, 2);
    snprintf(line, sizeof(line), "%s %lu",
             screen.newBest ? "New best!" : "Score",
             static_cast<unsigned long>(road::score(game)));
    label(d, line, road::W / 2, 100, TFT_WHITE, 2);
    label(d, "3: again", road::W / 2, 119, TFT_LIGHTGREY);
  }

  if (screen.heldMs >= EXIT_SHOW_MS) {
    d.fillRoundRect(20, 20, road::W - 40, 22, 4, TFT_BLACK);
    d.drawRoundRect(20, 20, road::W - 40, 22, 4, TFT_WHITE);
    d.fillRect(24, 34, (road::W - 48) * screen.heldMs / EXIT_HOLD_MS, 4,
               TFT_YELLOW);
    label(d, "Keep holding BTN3 to exit", road::W / 2, 27, TFT_WHITE);
  }
}
}  // namespace

void runFlashyRoad(TFT_eSPI& display) {
  waitForButtonRelease();
  audioBegin();

  // The frame buffer first, while the memory is still in one piece. If the
  // whole screen does not fit, draw it in bands.
  TFT_eSprite frame(&display);
  frame.setColorDepth(8);
  int16_t bandRows = road::H;
  if (frame.createSprite(road::W, bandRows) == nullptr) {
    bandRows = 80;
    frame.createSprite(road::W, bandRows);
  }

  // A missing picture is replaced by a plain shape.
  GameAssetImage egg;
  loadGameAssetImage("super/gold_egg.rgb565", "rgb565", egg);
  const road::Art art = {egg.pixels(), egg.width, egg.height};

  const std::unique_ptr<road::Game> game(new road::Game);
  road::reset(*game, esp_random());
  Screen screen = {State::Ready, leaderboardBest(BOARD), false, 0};
  uint8_t since = 0;  // frames since the hopper died
  uint32_t lastFrame = 0;
  uint32_t heldSince = 0;

  while (true) {
    Button pressed = Button::None;
    while (true) {
      const Button event = readButtonEvent();
      if (event != Button::None) pressed = event;
      if (millis() - lastFrame >= FRAME_MS) break;
      delay(2);
    }
    lastFrame = millis();
    if (readButton() == Button::Button3) {
      if (heldSince == 0) heldSince = lastFrame;
      screen.heldMs = lastFrame - heldSince;
      if (screen.heldMs >= EXIT_HOLD_MS) break;
    } else {
      heldSince = 0;
      screen.heldMs = 0;
    }

    if (screen.state == State::Over) {
      road::step(*game, road::Move::None);  // the traffic carries on
      if (pressed == Button::Button3) {
        road::reset(*game, esp_random());
        screen.state = State::Ready;
        screen.newBest = false;
        since = 0;
      }
    } else {
      const road::Move move = moveFor(pressed);
      if (screen.state == State::Ready && move != road::Move::None) {
        screen.state = State::Playing;
      }
      const uint8_t events = road::step(*game, move);
      if (events & road::DIED) {
        screen.state = State::Dying;
        if (leaderboardRecordScore(BOARD, road::score(*game))) {
          screen.best = road::score(*game);
          screen.newBest = true;
        }
        audioPlayTone(220, 90);
        audioPlayTone(150, 140);
      } else if (events & road::GOT_EGG) {
        audioPlayTone(1568, 50);
      } else if (events & road::HOPPED) {
        audioPlayTone(660, 12);
      }
      if (screen.state == State::Dying && ++since >= road::DEATH_FRAMES) {
        screen.state = State::Over;
      }
    }

    const auto scene = [&](TFT_eSPI& d) {
      drawScene(d, *game, art, since, screen);
    };
    if (!frame.created()) {
      scene(display);
    } else if (bandRows >= road::H) {
      scene(frame);
      frame.pushSprite(0, 0);
    } else {
      for (int16_t top = 0; top < road::H; top += bandRows) {
        frame.resetViewport();
        frame.setViewport(0, -top, road::W, road::H, true);
        scene(frame);
        frame.resetViewport();
        frame.pushSprite(0, top);
      }
    }
  }

  audioEnd();
  frame.deleteSprite();
  egg.release();
  waitForButtonRelease();
}

void drawFlashyRoadIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  const int16_t left = x + 8;
  d.fillRect(left, y, 80, 58, 0x95A0);       // grass
  d.fillRect(left, y + 8, 80, 16, 0x2B1F);   // river
  d.fillRect(left, y + 28, 80, 18, 0x4A4A);  // road
  d.fillRect(left, y + 46, 80, 3, 0x6A40);   // the near bank's edge
  for (int16_t i = 6; i < 80; i += 24) {
    d.fillRect(left + i, y + 36, 10, 2, 0xD6D5);
  }
  // A box: its front, with the top slanting back above it.
  const auto block = [&](int16_t bx, int16_t by, int16_t w, int16_t h,
                         uint16_t top, uint16_t front) {
    d.fillRect(bx, by, w, h, front);
    for (int16_t i = 1; i <= 5; ++i) {
      d.drawFastHLine(bx + i / 2, by - i, w, top);
    }
  };
  block(left + 40, y + 16, 32, 5, 0xB360, 0x9240);  // log
  block(left + 4, y + 35, 30, 7, 0xFA4A, 0xD900);   // car
  block(left + 11, y + 28, 14, 4, 0xFA4A, 0xB7FF);
  d.fillRect(left + 7, y + 41, 6, 3, TFT_BLACK);
  d.fillRect(left + 25, y + 41, 6, 3, TFT_BLACK);
  // The falcon on the near bank.
  block(left + 48, y + 45, 14, 10, 0xB36A, 0x9240);
  block(left + 49, y + 39, 12, 7, 0x4DBF, 0x237F);
  d.fillRect(left + 49, y + 40, 12, 3, TFT_BLACK);  // shades
  d.fillRect(left + 53, y + 43, 4, 3, TFT_ORANGE);  // beak
}
