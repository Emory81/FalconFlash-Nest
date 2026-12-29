#include "games/game_menu.h"

#include <Arduino.h>

#include "audio/audio_helper.h"
#include "device_config.h"
#include "display/battery_icon.h"
#include "game_assets.h"
#include "games/arcade_games.h"
#include "games/flappy_bird.h"
#include "games/falcon_run.h"
#include "games/flashy_road.h"
#include "games/gallery.h"
#include "games/lantern_leap.h"
#include "games/nest_quest.h"
#include "input/button_input.h"
#include "network/device_network.h"
#include "power/battery_monitor.h"
#include "super_flashy_birds.h"

namespace {
constexpr uint16_t MENU_BG = 0x18C7;
constexpr uint16_t MENU_TILE = TFT_BLACK;
constexpr int16_t TILE_WIDTH = 96;
constexpr int16_t TILE_HEIGHT = 84;
constexpr int16_t TILE_RADIUS = 8;
constexpr int16_t TILE_GAP = 8;
constexpr int16_t TILE_LEFT = 8;
constexpr int16_t TILE_TOP = 36;

// Rows of three. The screen shows two rows and scrolls to the others.
constexpr const char* GAME_NAMES[] = {
    "Flappy Falcon", "Falcon Flash", "Flashy Golf",
    "Falcon Run",    "Nest Quest",   "Flashy Road",
    "Flashy Dash",   "Tic Tac Toe",  "Rock Paper",
    "Brick Breaker", "Pong",         "Checkers",
    "Chess",         "Gallery",      "Lantern Leap"};
constexpr uint8_t GAME_COUNT = sizeof(GAME_NAMES) / sizeof(GAME_NAMES[0]);
constexpr uint8_t VISIBLE_ROWS = 2;

// BTN2 switches modes. Two-player mode lists only the games that have it.
constexpr uint8_t TWO_PLAYER_GAMES[] = {7, 8, 10, 11, 12};
bool twoPlayer = false;

uint8_t listedCount() {
  return twoPlayer ? sizeof(TWO_PLAYER_GAMES) : GAME_COUNT;
}
// The game shown in place `slot` of the menu.
uint8_t gameAt(uint8_t slot) {
  return twoPlayer ? TWO_PLAYER_GAMES[slot] : slot;
}

uint8_t topRow = 0;  // first row on screen

// Releasing BTN3 sooner than this selects; holding it on shuts the device off.
// Likewise BTN4 moves, or held, goes back where the menu was opened from.
constexpr uint32_t SELECT_MAX_MS = 600;
constexpr uint32_t SHUTDOWN_HOLD_MS = 3000;
constexpr uint32_t BACK_HOLD_MS = 1500;
// Holding BTN4 mutes or unmutes all sound: after this long with nothing to go
// back to, and after the longer one where letting go from the shorter back-hold
// goes back instead.
constexpr uint32_t MUTE_HOLD_MS = 1200;
constexpr uint32_t MUTE_LONG_HOLD_MS = 3000;

int16_t tileX(uint8_t index) {
  return TILE_LEFT + (index % 3) * (TILE_WIDTH + TILE_GAP);
}

int16_t tileY(uint8_t index) {
  return TILE_TOP + (index / 3 - topRow) * (TILE_HEIGHT + TILE_GAP);
}

void drawBrickBreakerIcon(TFT_eSPI& display, int16_t x, int16_t y) {
  display.fillRect(x + 10, y + 7, 20, 7, TFT_RED);
  display.fillRect(x + 33, y + 7, 20, 7, TFT_YELLOW);
  display.fillRect(x + 21, y + 17, 20, 7, TFT_GREEN);
  display.fillCircle(x + 39, y + 31, 4, TFT_WHITE);
  display.fillRoundRect(x + 25, y + 38, 28, 5, 2, TFT_BLUE);
}

void drawScaledFlappySprite(TFT_eSPI& display, const FlappyAssets& assets,
                            int16_t x, int16_t y, int16_t size);

void drawGameIcon(TFT_eSPI& display, uint8_t index, const FlappyAssets& assets,
                  int16_t x, int16_t y) {
  switch (index) {
    case 1:
      drawSuperFlashyBirdsIcon(display, x + 8, y);
      break;
    case 2:
      drawFlashyGolfIcon(display, x, y);
      break;
    case 3:
      drawFalconRunIcon(display, x, y);
      // The Flappy Falcon in mid jump down the tunnel.
      // At the picture's own 48 x 48, so no rows are stretched.
      drawScaledFlappySprite(display, assets, x + 24, y + 9, 48);
      break;
    case 4:
      drawNestQuestIcon(display, x, y);
      break;
    case 5:
      drawFlashyRoadIcon(display, x, y);
      break;
    case 6:
      drawRunnerThumbnail(display, assets.birdOpen.pixels(), x + 8, y);
      break;
    case 7:
      drawTicTacToeIcon(display, x, y);
      break;
    case 8:
      drawRockPaperScissorsIcon(display, x, y);
      break;
    case 9:
      drawBrickBreakerIcon(display, x, y);
      break;
    case 10:
      drawPongIcon(display, x, y);
      break;
    case 11:
      drawCheckersIcon(display, x, y);
      break;
    case 12:
      drawChessIcon(display, x, y);
      break;
    case 13:  // its picture is 72 x 40: centered in the tile
      drawGalleryIcon(display, x + 10, y + 7);
      break;
    case 14:
      drawLanternLeapIcon(display, x, y);
      break;
    default:
      break;
  }
}

void drawScaledFlappySprite(TFT_eSPI& display, const FlappyAssets& assets,
                            int16_t x, int16_t y, int16_t size) {
  for (int16_t destY = 0; destY < size; ++destY) {
    const int16_t sourceY =
        destY * assets.birdBack.height / size;
    for (int16_t destX = 0; destX < size; ++destX) {
      const int16_t sourceX =
          destX * assets.birdBack.width / size;
      const uint16_t color =
          assets.birdBack.pixels()[sourceY * assets.birdBack.width + sourceX];
      if (color != 0xF81F) {
        display.drawPixel(x + destX, y + destY, color);
      }
    }
  }
}

// A small pipe just poking into the right edge of the Flappy Falcon picture,
// `iconW` wide: a quarter of its cap, above and below.
void drawPipePeek(TFT_eSPI& display, const FlappyAssets& assets,
                  int16_t iconW) {
  const uint16_t* const cap = assets.pipeCap.pixels();
  const uint16_t* const body = assets.pipeBody.pixels();
  if (cap == nullptr || body == nullptr) return;
  constexpr int16_t CAP_W = 32, CAP_H = 14, BODY_W = 28, BODY_H = 8;  // the art
  constexpr int16_t WIDE = 20, TALL = 9;  // the cap as drawn here
  constexpr int16_t SHOWN = WIDE / 4;
  constexpr int16_t TOP_END = 15;    // where the top pipe's cap ends
  constexpr int16_t BOTTOM_AT = 43;  // where the bottom pipe's cap starts
  const int16_t left = iconW - SHOWN;
  for (int16_t y = 0; y < 58; ++y) {
    if (y >= TOP_END && y < BOTTOM_AT) continue;  // the gap between them
    const bool top = y < TOP_END;
    // How far from the pipe's open end, where its cap is.
    const int16_t in = top ? TOP_END - 1 - y : y - BOTTOM_AT;
    for (int16_t x = 0; x < SHOWN; ++x) {
      const int16_t artX = x * CAP_W / WIDE;
      const int16_t bodyX = artX - (CAP_W - BODY_W) / 2;
      uint16_t color = 0xF81F;
      if (in < TALL) {
        color = cap[in * CAP_H / TALL * CAP_W + artX];
      } else if (bodyX >= 0) {
        color = body[(y * CAP_W / WIDE % BODY_H) * BODY_W + bodyX];
      }
      if (color != 0xF81F) display.drawPixel(left + x, y, color);
    }
  }
}

// The Flappy Falcon thumbnail: its sky picture with the bird, in the same box
// as the Falcon Flash one (80 x 58, above the name).
void drawFlappyIcon(TFT_eSPI& display, const FlappyAssets& assets, int16_t x,
                    int16_t y) {
  constexpr int16_t ICON_W = 80;
  constexpr int16_t ICON_H = 58;
  constexpr int16_t BIRD_SIZE = 46;
  TFT_eSprite picture(&display);
  picture.setColorDepth(8);
  if (!picture.createSprite(ICON_W, ICON_H)) {
    drawScaledFlappySprite(display, assets, x + (ICON_W - BIRD_SIZE) / 2,
                           y + (ICON_H - BIRD_SIZE) / 2, BIRD_SIZE);
    return;
  }

  // Zoom in on the building: this part of the 320 x 240 background.
  constexpr int16_t CROP_X = 62;
  constexpr int16_t CROP_Y = 64;
  constexpr int16_t CROP_W = 160;
  constexpr int16_t CROP_H = 116;
  uint8_t* const pixels = static_cast<uint8_t*>(picture.getPointer());
  if (assets.background.data == nullptr || assets.background.width == 0) {
    picture.fillSprite(0x5DFF);
    drawScaledFlappySprite(picture, assets, (ICON_W - BIRD_SIZE) / 2,
                           (ICON_H - BIRD_SIZE) / 2, BIRD_SIZE);
    drawPipePeek(picture, assets, ICON_W);
    picture.pushSprite(x, y);
    picture.deleteSprite();
    return;
  }
  for (int16_t destY = 0; destY < ICON_H; ++destY) {
    const int16_t sourceY = CROP_Y + destY * CROP_H / ICON_H;
    for (int16_t destX = 0; destX < ICON_W; ++destX) {
      const int16_t sourceX = CROP_X + destX * CROP_W / ICON_W;
      pixels[destY * ICON_W + destX] =
          assets.background.data[sourceY * assets.background.width + sourceX];
    }
  }
  drawScaledFlappySprite(picture, assets, (ICON_W - BIRD_SIZE) / 2,
                         (ICON_H - BIRD_SIZE) / 2, BIRD_SIZE);
  drawPipePeek(picture, assets, ICON_W);
  picture.pushSprite(x, y);
  picture.deleteSprite();
}

void drawTile(TFT_eSPI& display, uint8_t slot, bool selected,
              const FlappyAssets& assets) {
  const uint8_t index = gameAt(slot);
  const int16_t x = tileX(slot);
  const int16_t y = tileY(slot);
  display.fillRoundRect(x, y, TILE_WIDTH, TILE_HEIGHT, TILE_RADIUS, MENU_TILE);
  display.drawRoundRect(x, y, TILE_WIDTH, TILE_HEIGHT, TILE_RADIUS,
                        selected ? TFT_YELLOW : TFT_WHITE);
  if (selected) {
    display.drawRoundRect(x + 2, y + 2, TILE_WIDTH - 4, TILE_HEIGHT - 4,
                          TILE_RADIUS - 2, TFT_YELLOW);
  }
  if (index == 0) {
    drawFlappyIcon(display, assets, x + 8, y + 8);
  } else {
    drawGameIcon(display, index, assets, x, y + 8);
  }

  display.setTextFont(1);
  display.setTextSize(1);
  display.setTextColor(TFT_WHITE, MENU_TILE);
  display.setTextDatum(BC_DATUM);
  if (index == 8) {  // too long for one line
    display.drawString(GAME_NAMES[index], x + TILE_WIDTH / 2,
                       y + TILE_HEIGHT - 15);
    display.drawString("Scissors", x + TILE_WIDTH / 2, y + TILE_HEIGHT - 5);
  } else {
    display.drawString(GAME_NAMES[index], x + TILE_WIDTH / 2,
                       y + TILE_HEIGHT - 7);
  }
}

void drawFooter(TFT_eSPI& display, bool canGoBack) {
  display.setTextFont(1);
  display.setTextSize(1);
  display.setTextColor(TFT_WHITE, MENU_BG);
  display.setTextDatum(BC_DATUM);
  display.drawString(canGoBack ? "1/4 Move 2 Mode 3 OK  Hold 3 Off 4 Back"
                               : "1/4 Move  2 Players  3 Select  Hold 3 Off",
                     display.width() / 2, display.height() - 4);
}

// Scroll so the selection is on screen; true if that moved the rows.
bool scrollTo(uint8_t selectedIndex) {
  const uint8_t before = topRow;
  const uint8_t row = selectedIndex / 3;
  if (row < topRow) topRow = row;
  if (row >= topRow + VISIBLE_ROWS) topRow = row - VISIBLE_ROWS + 1;
  return topRow != before;
}

void drawMenu(TFT_eSPI& display, uint8_t selectedIndex,
              const FlappyAssets& assets, bool canGoBack) {
  scrollTo(selectedIndex);
  display.fillScreen(MENU_BG);
  display.setTextFont(1);
  display.setTextSize(2);
  display.setTextColor(TFT_WHITE, MENU_BG);
  display.setTextDatum(TC_DATUM);
  display.drawString(twoPlayer ? "2 Players" : "1 Player", display.width() / 2,
                     6);

  // Small arrows beside the title when there are more rows that way.
  const int16_t mid = display.width() / 2;
  if (topRow > 0) {
    display.fillTriangle(mid - 62, 18, mid - 50, 18, mid - 56, 8, TFT_YELLOW);
  }
  if (topRow + VISIBLE_ROWS < (listedCount() + 2) / 3) {
    display.fillTriangle(mid + 50, 8, mid + 62, 8, mid + 56, 18, TFT_YELLOW);
  }

  for (uint8_t slot = topRow * 3;
       slot < listedCount() && slot < (topRow + VISIBLE_ROWS) * 3; ++slot) {
    drawTile(display, slot, slot == selectedIndex, assets);
  }
  drawBatteryIndicator(display, batteryPercent(), MENU_BG);
  drawFooter(display, canGoBack);
}

// Get the Flappy pictures back after a game has used the memory.
void loadMenuAssets(TFT_eSPI& display, FlappyAssets& assets) {
  while (!loadFlappyAssets(assets)) {
    assets.release();
    // The sky picture is optional for the menu. Missing files are the only
    // reason to run the downloader again; a failed allocation is not.
    if (loadFlappyAssets(assets, false, false)) return;
    assets.release();
    ensureGameAssets(display);
  }
}

// The progress bar shown while a button is held.
void drawHoldBar(TFT_eSPI& display, bool& showing, uint32_t held,
                 uint32_t needed) {
  const int16_t top = display.height() - 18;
  if (!showing) {
    display.fillRect(0, top, display.width(), 18, MENU_BG);
    display.drawRect(40, top + 4, display.width() - 80, 10, TFT_WHITE);
    showing = true;
  }
  display.fillRect(42, top + 6,
                   (display.width() - 84) * min(held, needed) / needed, 6,
                   TFT_YELLOW);
}

// Flip the sound on or off and say so for a moment.
void toggleMute(TFT_eSPI& display) {
  const bool muted = !deviceConfig().audioMuted;
  setAudioMuted(muted);
  const int16_t top = display.height() - 24;
  display.fillRect(0, top, display.width(), 24, MENU_BG);
  display.setTextSize(2);
  display.setTextColor(muted ? TFT_ORANGE : TFT_GREEN, MENU_BG);
  display.setTextDatum(MC_DATUM);
  display.drawString(muted ? "Sound off" : "Sound on", display.width() / 2,
                     top + 12);
  if (!muted) {  // a short chirp to show it is back
    audioBegin();
    audioPlayTone(880, 60);
    audioEnd();
  }
  delay(700);
}

void launchSelectedGame(TFT_eSPI& display, uint8_t selectedIndex) {
  switch (selectedIndex) {
    case 0:
      runFlappyBird(display);
      break;
    case 1:
      runSuperFlashyBirds(display);
      break;
    case 2:
      runFlashyGolf(display);
      break;
    case 3:
      runFalconRun(display);
      break;
    case 4:
      runNestQuest(display);
      break;
    case 5:
      runFlashyRoad(display);
      break;
    case 6:
      runRunner(display);
      break;
    case 7:
      runTicTacToe(display, twoPlayer);
      break;
    case 8:
      runRockPaperScissors(display, twoPlayer);
      break;
    case 9:
      runBrickBreaker(display);
      break;
    case 10:
      runPong(display, twoPlayer);
      break;
    case 11:
      runCheckers(display, twoPlayer);
      break;
    case 12:
      runChess(display, twoPlayer);
      break;
    case 13:
      runGallery(display);
      break;
    case 14:
      runLanternLeap(display);
      break;
  }
}
}  // namespace

bool showGameMenu(TFT_eSPI& display, bool canGoBack, bool gamesOnly) {
  uint8_t selectedIndex = 0;
  topRow = 0;
  waitForButtonRelease();
  ensureGameAssets(display);
  if (gamesOnly) releaseDeviceConfigForGames();
  // Files are on flash now. The radio is the largest thing still sitting
  // beside the menu and the games.
  suspendDeviceWiFi();
  releaseGameHeapForPlay();

  FlappyAssets assets;
  SuperFlashyAssets menuArt;
  if (!takePreloadedGameAssets(assets, menuArt)) {
    loadMenuAssets(display, assets);
  }
  menuArt.release();
  loadSuperFlashyMenuArt(menuArt);
  bindSuperFlashyArt(menuArt);
  drawMenu(display, selectedIndex, assets, canGoBack);

  Button holding = Button::None;  // BTN3, or BTN4 when it can go back
  uint32_t pressedAt = 0;
  bool showingBar = false;
  int8_t shownBattery = batteryPercent();
  uint16_t shownMilliVolts = batteryMilliVolts();

  // Move the highlight, redrawing everything only when the rows scroll.
  const auto moveTo = [&](uint8_t next) {
    const uint8_t previous = selectedIndex;
    selectedIndex = next;
    if (scrollTo(selectedIndex)) {
      drawMenu(display, selectedIndex, assets, canGoBack);
    } else if (previous != selectedIndex) {
      drawTile(display, previous, false, assets);
      drawTile(display, selectedIndex, true, assets);
    }
  };

  while (true) {
    const Button button = readButtonEvent();
    if (button == Button::Button1) {
      moveTo(selectedIndex == 0 ? listedCount() - 1 : selectedIndex - 1);
    } else if (button == Button::Button2) {
      twoPlayer = !twoPlayer;
      selectedIndex = 0;
      topRow = 0;
      drawMenu(display, selectedIndex, assets, canGoBack);
    } else if (button == Button::Button3 || button == Button::Button4) {
      holding = button;
      pressedAt = millis();
    }

    if (holding != Button::None) {
      const uint32_t held = millis() - pressedAt;
      const uint32_t needed = holding == Button::Button3 ? SHUTDOWN_HOLD_MS
                              : canGoBack                ? MUTE_LONG_HOLD_MS
                                                         : MUTE_HOLD_MS;
      if (readButton() != holding) {  // let go
        const bool tap = held < SELECT_MAX_MS;
        if (showingBar) drawMenu(display, selectedIndex, assets, canGoBack);
        showingBar = false;
        if (tap && holding == Button::Button4) {
          moveTo((selectedIndex + 1) % listedCount());
        } else if (tap) {
          waitForButtonRelease();
          assets.release();
          menuArt.release();
          releaseGameHeapForPlay();
          launchSelectedGame(display, gameAt(selectedIndex));
          audioEnd();
          releaseGameHeapForPlay();
          loadMenuAssets(display, assets);
          loadSuperFlashyMenuArt(menuArt);
          bindSuperFlashyArt(menuArt);
          drawMenu(display, selectedIndex, assets, canGoBack);
        } else if (canGoBack && holding == Button::Button4 &&
                   held >= BACK_HOLD_MS) {
          waitForButtonRelease();  // let go after the back-hold: go back
          assets.release();
          menuArt.release();
          releaseGameHeapForPlay();
          return false;
        }
        holding = Button::None;
      } else if (held >= needed && holding == Button::Button4) {
        toggleMute(display);  // held BTN4 the whole way
        waitForButtonRelease();
        showingBar = false;
        drawMenu(display, selectedIndex, assets, canGoBack);
        holding = Button::None;
      } else if (held >= needed) {
        const bool off = holding == Button::Button3;
        if (off) {
          display.fillScreen(TFT_BLACK);
          display.setTextSize(2);
          display.setTextColor(TFT_WHITE, TFT_BLACK);
          display.setTextDatum(MC_DATUM);
          display.drawString("Release to turn off", display.width() / 2,
                             display.height() / 2);
        }
        // A button still held would wake the device straight back up.
        waitForButtonRelease();
        assets.release();
        menuArt.release();
        releaseGameHeapForPlay();
        return off;
      } else if (held >= SELECT_MAX_MS) {
        drawHoldBar(display, showingBar, held, needed);
      }
    }
    const int8_t percent = batteryPercent();
    const uint16_t millivolts = batteryMilliVolts();
    if ((percent != shownBattery || millivolts != shownMilliVolts) &&
        !showingBar) {
      shownBattery = percent;
      shownMilliVolts = millivolts;
      drawBatteryIndicator(display, percent, MENU_BG);
    }
    delay(10);
  }
}
