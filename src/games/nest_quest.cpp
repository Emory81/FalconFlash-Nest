#include "games/nest_quest.h"

#include <Arduino.h>
#include <Preferences.h>
#include <driver/dac.h>
#include <driver/rtc_io.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>

#include "audio/audio_helper.h"
#include "device_config.h"
#include "game_assets.h"
#include "games/nest_data.h"
#include "input/button_input.h"

// Controls (only one button can be read at a time):
//   BTN1 left, BTN2 down, BTN3 up, BTN4 right.
//   The falcon pecks by itself at any foe right in front of it.
//   Double-tap a direction to use whichever tool suits what is ahead: facing
//   a wall sets a bomb beside it, facing a bush waves the wand.
//   With the box, walk into pond water to cross one tile of it.
//   Walk into a frog trader to shop: 3 up, 2 down, 4 buy, 1 leave.
//   Walk into the elder for the world compass.
//   On the title, 2 changes between the two save files.
//   Hold a button for 3 seconds without moving to exit.
// The world is built by tools/build_nest.py.
namespace {
using nest::ROOM_COUNT;
using nest::ROOMS;
using nest::RoomData;

constexpr int16_t W = 320;
constexpr int16_t H = 240;
constexpr int16_t TILE = 20;
constexpr int16_t COLS = 16;
constexpr int16_t ROWS = 11;
constexpr int16_t ROOM_H = ROWS * TILE;
constexpr int16_t HUD = H - ROOM_H;
constexpr uint32_t FRAME_MS = 33;
constexpr uint32_t EXIT_HOLD_MS = 3000;
constexpr uint32_t EXIT_SHOW_MS = 1000;
constexpr uint32_t DOUBLE_TAP_MS = 300;
constexpr float HALF = 6.0f;  // the falcon's body, half across
constexpr float SPEED = 3.0f;
constexpr float FOE_PACE = 1.25f;  // what the foes' speeds are scaled by
constexpr uint8_t MAX_FOES = 10;
constexpr uint8_t MAX_SHOTS = 20;
constexpr uint8_t MAX_DROPS = 5;
constexpr uint16_t CLEAR = 0xF81F;

enum Dir : uint8_t { UP, RIGHT, DOWN, LEFT };
constexpr int8_t DX[4] = {0, 1, 0, -1};
constexpr int8_t DY[4] = {-1, 0, 1, 0};

// These match the numbers in tools/build_nest.py.
enum Kind : uint8_t {
  RAT = 1, FROG, FOX, GORILLA, THROWER, RACCOON,
  BOSS = 10,
  RAT_KING, FROG_QUEEN, DUKE_FOX, SILVERBACK, RED_BARON, MAGICCOON,
  GLOOM_FROG, THORN_TWIN, COSMIC_OWL,
};
enum Pickup : uint8_t {
  NOTHING, KEY, FEATHER, COINS, TOOL, EGG, POUCH, HOARD, COMPASS, TROVE,
  SATCHEL, BOTTLE
};
// Tool n comes from roost n.
enum Tool : uint8_t {
  BALL = 1, BEAN, DIVE, WATCH, BEAK, LANTERN, CLOAK, STORM
};
enum ShotType : uint8_t { ROCK, BLAST, BALL_SHOT, GUST, SPELL };
enum class Mode : uint8_t { Title, Play, Slide, Fallen, Won, Shop, Chart };

// Things owned that are not roost tools.
constexpr uint8_t GEAR_BOX = 1, GEAR_MAP = 2, GEAR_FEATHER = 4;
constexpr uint8_t GEAR_WAND = 8, GEAR_CHART = 16;  // chart: the world compass
constexpr uint8_t GEAR_BOTTLE = 32, GEAR_EGG_MAP = 64;  // found; read out
constexpr uint8_t STUCK_FRAMES = 40;  // how long a raccoon's spell holds
constexpr uint8_t PRIZE_FRAMES = 40;  // an Infinity egg floating up
constexpr uint8_t ROOSTS = 9;
constexpr uint8_t WAND_ROOST = 6;  // MagiCcoon's: its egg brings the wand
constexpr uint8_t MAX_BOMBS = 20;
constexpr uint8_t FUSE = 30;       // frames from setting a bomb to the bang
constexpr float BLAST_REACH = 34;  // how far a bomb breaks walls and hits foes

// ---- The frog trader's wares ------------------------------------------------
enum Ware : uint8_t {
  W_WORMS, W_JAR, W_BOMBS, W_BOX, W_MAP, W_FEATHER, WARES
};
struct WareInfo {
  const char* name;
  const char* about;
  uint8_t price;
};
constexpr WareInfo WARE_INFO[WARES] = {
    {"Fresh worms", "Restores all your life.", 10},
    {"Worm jar", "Revives you once when you fall.", 30},
    {"5 bombs", "Double-tap facing a wall to set one.", 20},
    {"Box", "Walk into water to cross one tile.", 40},
    {"Owl map", "Shows which walls hide secrets.", 50},
    {"Feather", "One more feather of life.", 60}};

// ---- Pictures ---------------------------------------------------------------
enum Picture : uint8_t {
  P_WALK0, P_WALK2, P_WALK4, P_WALK6, P_RAT, P_FROG, P_FROG_PUFFED,
  P_FROG_LEAP, P_FOX, P_FOX_POUNCE, P_GORILLA, P_RED_GORILLA, P_MAGE,
  P_OWL_UP, P_OWL_DOWN, P_BALL, P_BEAN, P_EGG, P_WATCH, P_KEY, P_LOCK,
  P_COIN, P_INFINITY, PICTURES
};
constexpr const char* PICTURE_FILES[PICTURES] = {
    "walk0", "walk2", "walk4", "walk6", "rat", "frog", "frog_puffed",
    "frog_leaping", "fox", "fox_pounce", "gorilla", "red_gorilla", "mage",
    "cosmic_owl_up", "cosmic_owl_down", "tennis_ball", "bean", "gold_egg",
    "pocket_watch", "key", "lock", "coin", "infinity_egg"};

// ---- Music ------------------------------------------------------------------
// Original tunes, stepped once a frame so the game never stops to play them.
struct Note {
  uint16_t hz;
  uint8_t frames;
};
constexpr Note TITLE_TUNE[] = {
    {392, 6}, {523, 6}, {659, 6}, {784, 12}, {0, 3}, {698, 6}, {659, 6},
    {587, 12}, {440, 6}, {587, 6}, {698, 6}, {880, 12}, {0, 3}, {784, 6},
    {659, 6}, {523, 18}, {0, 12}};
constexpr Note FIELD_TUNE[] = {
    {330, 5}, {0, 2}, {392, 5}, {440, 9}, {392, 5}, {330, 5}, {294, 9},
    {0, 5},   {330, 5}, {440, 5}, {494, 9}, {587, 9}, {494, 5}, {440, 14},
    {0, 7},   {523, 5}, {494, 5}, {440, 9}, {330, 5}, {392, 14}, {294, 5},
    {330, 18}, {0, 14}};
constexpr Note ROOST_TUNE[] = {
    {165, 9}, {0, 4}, {196, 9}, {0, 4}, {175, 9}, {0, 4}, {247, 14}, {0, 9},
    {165, 9}, {0, 4}, {220, 9}, {0, 4}, {208, 18}, {0, 18}};
constexpr Note BOSS_TUNE[] = {
    {220, 3}, {0, 1}, {220, 3}, {262, 4}, {220, 3}, {0, 1}, {311, 4},
    {294, 4}, {220, 3}, {0, 1}, {220, 3}, {349, 4}, {330, 4}, {262, 4},
    {233, 6}, {0, 3}};
constexpr Note ITEM_JINGLE[] = {{523, 3}, {659, 3}, {784, 3}, {1047, 10}};
constexpr Note EGG_JINGLE[] = {{784, 4}, {784, 4}, {988, 4}, {1175, 8},
                               {988, 4}, {1568, 14}};
constexpr Note FALL_JINGLE[] = {{392, 6}, {311, 6}, {262, 6}, {196, 16}};

class Music {
 public:
  void begin() {
    on = !deviceConfig().audioMuted;
    if (!on) return;
    audioBegin();
    // The speaker pin is normally the DAC; hand it to the tone generator.
    dac_output_disable(DAC_CHANNEL_2);
    rtc_gpio_deinit(GPIO_NUM_26);
    ledcSetup(CHANNEL, 2000, 8);
    ledcAttachPin(PIN, CHANNEL);
  }
  void end() {
    if (!on) return;
    ledcWriteTone(CHANNEL, 0);
    ledcDetachPin(PIN);
    audioEnd();
    on = false;
  }
  // The looping tune. Asking for the one already playing leaves it be.
  template <size_t N>
  void loop(const Note (&notes)[N]) {
    if (tune == notes) return;
    tune = notes;
    length = N;
    at = left = 0;
  }
  // A jingle or a blip, over the top of the tune.
  template <size_t N>
  void play(const Note (&notes)[N]) {
    over = notes;
    overLength = N;
    overAt = overLeft = 0;
  }
  void blip(uint16_t hz, uint8_t frames = 2) {
    if (over != nullptr) return;
    single = {hz, frames};
    over = &single;
    overLength = 1;
    overAt = overLeft = 0;
  }
  void step() {
    if (!on) return;
    uint16_t hz = sounding;
    if (tune != nullptr) {
      if (left == 0) {
        at %= length;
        current = tune[at++];
        left = current.frames;
      }
      --left;
      hz = current.hz;
    }
    if (over != nullptr) {
      if (overLeft == 0 && overAt >= overLength) {
        over = nullptr;
      } else {
        if (overLeft == 0) {
          overNote = over[overAt++];
          overLeft = overNote.frames;
        }
        --overLeft;
        hz = overNote.hz;
      }
    }
    if (hz != sounding) {
      sounding = hz;
      ledcWriteTone(CHANNEL, hz);
    }
  }

 private:
  static constexpr uint8_t CHANNEL = 6;
  static constexpr uint8_t PIN = 26;
  bool on = false;
  const Note* tune = nullptr;
  const Note* over = nullptr;
  Note single = {0, 0};
  Note current = {0, 0};
  Note overNote = {0, 0};
  uint8_t length = 0, at = 0, left = 0;
  uint8_t overLength = 0, overAt = 0, overLeft = 0;
  uint16_t sounding = 0;
};

// ---- State ------------------------------------------------------------------
constexpr uint32_t SAVE_MAGIC = 0x4E455354;  // "NEST"
constexpr uint8_t SAVE_VERSION = 4;
constexpr uint16_t FLAG_ROOMS = 144;  // room for more than there are
static_assert(ROOM_COUNT <= FLAG_ROOMS, "grow FLAG_ROOMS");

struct Save {
  uint32_t magic;
  uint8_t version;
  uint8_t room;  // where to carry on from
  uint8_t maxHp;  // in halves of a feather
  uint8_t hasJar;
  uint16_t tools;
  uint16_t coins;
  uint8_t keys[10];
  uint8_t taken[FLAG_ROOMS / 8];       // the room's pickup is gone
  uint8_t opened[FLAG_ROOMS / 2];      // a bit for each side's gate
  uint8_t visited[FLAG_ROOMS / 8];
  // Added in version 2. New fields go after these, so old saves still load.
  uint8_t bombs;
  uint8_t gear;
  uint8_t blasted[FLAG_ROOMS / 8];  // the room's inner wall is blown open
  // Added in version 3, in what was padding at the end of version 2.
  uint8_t tunnels;  // a bit for each tunnel the wand has opened
  // Added in version 4.
  uint16_t eggsFound;  // a bit for each Infinity egg
};
// A version 1 save ends after `visited`, padded to four bytes.
constexpr size_t SAVE_V1_SIZE = (offsetof(Save, bombs) + 3) / 4 * 4;
// Versions 2 and 3 end before `eggsFound`.
constexpr size_t SAVE_V3_SIZE = offsetof(Save, eggsFound);
static_assert(SAVE_V3_SIZE == 152, "old saves would no longer load");
constexpr uint8_t FILES = 2;
constexpr const char* FILE_KEYS[FILES] = {"save", "save2"};

bool getBit(const uint8_t* bits, uint16_t i) { return bits[i / 8] >> (i % 8) & 1; }
void setBit(uint8_t* bits, uint16_t i) { bits[i / 8] |= 1 << (i % 8); }

struct Foe {
  uint8_t kind;  // 0: none
  int16_t hp;
  float x, y, vx, vy;
  uint16_t timer;
  uint8_t state, flash, stun;
  bool left;
};
struct Shot {
  bool live;
  uint8_t type;
  float x, y, vx, vy;
  uint8_t age;
};
struct Drop {
  uint8_t kind;  // 0 none, 1 worm, 2 coin, 3 bomb
  float x, y;
  uint16_t life;
};

struct Game {
  Save save;
  Mode mode = Mode::Title;
  uint8_t room = 0;
  float x = 0, y = 0;
  uint8_t dir = DOWN;
  bool faceLeft = false;
  bool moving = false;
  int16_t hp = 6;
  uint8_t hurt = 0;    // frames it cannot be hurt again
  uint8_t peck = 0;    // frames until the next peck
  uint8_t swing = 0;   // frames the peck still shows
  uint16_t freeze = 0;
  uint16_t watchRest = 0;
  uint16_t frame = 0;
  uint8_t calm = 0;    // foes hold still just after coming in
  uint16_t titleTime = 0;
  Foe foes[MAX_FOES] = {};
  Shot shots[MAX_SHOTS] = {};
  Drop drops[MAX_DROPS] = {};
  const char* message = nullptr;
  uint16_t messageTime = 0;
  char messageText[48] = "";
  // Sliding from one room to the next.
  uint8_t slideFrom = 0;
  uint8_t slideDir = 0;
  uint8_t slide = 0;
  bool hasSave = false;
  int16_t boxAt = -1;  // the tile the box floats on in this room
  uint8_t fuse = 0;    // frames until the bomb goes off; 0: none set
  float bombX = 0, bombY = 0;
  uint8_t flashBang = 0;
  uint8_t pick = 0;          // the ware chosen in the shop
  bool waitRelease = false;  // out of the shop: ignore the button still held
  uint8_t slot = 0;          // which save file
  uint8_t stuck = 0;         // frames a spell still holds the falcon
  uint8_t prize = 0;         // frames an Infinity egg is still shown
  float prizeX = 0, prizeY = 0;
};

const RoomData& roomOf(const Game& g) { return ROOMS[g.room]; }
bool has(const Game& g, uint8_t tool) { return g.save.tools >> tool & 1; }

void say(Game& g, const char* text, uint16_t frames = 75) {
  snprintf(g.messageText, sizeof(g.messageText), "%s", text);
  g.message = g.messageText;
  g.messageTime = frames;
}

int16_t roomAt(uint8_t area, int gx, int gy) {
  for (uint16_t i = 0; i < ROOM_COUNT; ++i) {
    if (ROOMS[i].area == area && ROOMS[i].gx == gx && ROOMS[i].gy == gy) {
      return i;
    }
  }
  return -1;
}

// The roost's first room: the one with a way out to the south.
uint8_t startOfRoost(uint8_t area) {
  for (uint16_t i = 0; i < ROOM_COUNT; ++i) {
    const RoomData& r = ROOMS[i];
    if (r.area == area && r.tiles[(ROWS - 1) * COLS + 7] == '.' &&
        roomAt(area, r.gx, r.gy + 1) < 0) {
      return i;
    }
  }
  return nest::HOME_ROOM;
}

uint8_t eggCount(const Game& g) {
  uint8_t n = 0;
  for (uint16_t i = 0; i < ROOM_COUNT; ++i) {
    if (ROOMS[i].pickup == EGG && getBit(g.save.taken, i)) ++n;
  }
  return n;
}

// Whether this roost's pickup of the given kind has been taken.
bool takenIn(const Game& g, uint8_t area, uint8_t pickup) {
  for (uint16_t i = 0; i < ROOM_COUNT; ++i) {
    if (ROOMS[i].area == area && ROOMS[i].pickup == pickup) {
      return getBit(g.save.taken, i);
    }
  }
  return false;
}

bool isRoost(uint8_t area) { return area >= 1 && area <= ROOSTS; }
uint8_t keysIn(const Game& g, uint8_t area) {
  return isRoost(area) ? g.save.keys[area] : 0;
}

uint8_t infinityCount(const Game& g) {
  uint8_t n = 0;
  for (size_t i = 0; i < sizeof(nest::HIDDEN) / sizeof(nest::HIDDEN[0]); ++i) {
    n += g.save.eggsFound >> i & 1;
  }
  return n;
}

// What an Infinity egg hides in (Hidden::kind in nest_data.h).
constexpr uint8_t IN_WALL = 0, IN_BUSH = 1;

// The unfound Infinity egg the wand can draw out of this tile, or -1.
int wandEggAt(const Game& g, uint8_t room, int tx, int ty) {
  for (size_t i = 0; i < sizeof(nest::HIDDEN) / sizeof(nest::HIDDEN[0]); ++i) {
    const nest::Hidden& h = nest::HIDDEN[i];
    if (h.room == room && h.x == tx && h.y == ty && h.kind != IN_WALL &&
        !(g.save.eggsFound >> i & 1)) {
      return i;
    }
  }
  return -1;
}

// ---- Saving -----------------------------------------------------------------
void writeSave(Game& g) {
  Preferences preferences;
  preferences.begin("nestquest", false);
  preferences.putBytes(FILE_KEYS[g.slot], &g.save, sizeof(g.save));
  preferences.end();
  g.hasSave = true;
}

void newSave(Save& s) {
  memset(&s, 0, sizeof(s));
  s.magic = SAVE_MAGIC;
  s.version = SAVE_VERSION;
  s.room = nest::HOME_ROOM;
  s.maxHp = 6;
}

void readSave(Game& g) {
  Preferences preferences;
  preferences.begin("nestquest", true);
  memset(&g.save, 0, sizeof(g.save));
  const size_t got =
      preferences.getBytes(FILE_KEYS[g.slot], &g.save, sizeof(g.save));
  preferences.end();
  const uint8_t version = g.save.version;
  const bool old = got == SAVE_V1_SIZE && version == 1;
  const bool middle =
      got == SAVE_V3_SIZE && (version == 2 || version == 3);
  g.hasSave = (old || middle ||
               (got == sizeof(g.save) && version == SAVE_VERSION)) &&
              g.save.magic == SAVE_MAGIC && g.save.room < ROOM_COUNT;
  if (!g.hasSave) {
    newSave(g.save);
    return;
  }
  if (g.save.version < 3) g.save.tunnels = 0;
  if (g.save.version < 4) g.save.eggsFound = 0;
  if (old) {
    g.save.bombs = 0;
    g.save.gear = 0;
    memset(g.save.blasted, 0, sizeof(g.save.blasted));
    // Room 1's feather was the only thing sold that could be bought once.
    if (getBit(g.save.taken, 1)) g.save.gear |= GEAR_FEATHER;
  }
  // Whoever had already beaten MagiCcoon gets the wand.
  if (takenIn(g, WAND_ROOST, EGG)) g.save.gear |= GEAR_WAND;
  g.save.version = SAVE_VERSION;
}

// ---- Tiles ------------------------------------------------------------------
const nest::Tunnel* tunnelAt(uint8_t room, int tx, int ty) {
  for (const nest::Tunnel& t : nest::TUNNELS) {
    if (t.room == room && t.x == tx && t.y == ty) return &t;
  }
  return nullptr;
}

uint8_t sideOfTile(int tx, int ty) {
  if (ty == 0) return UP;
  if (ty == ROWS - 1) return DOWN;
  return tx == 0 ? LEFT : RIGHT;
}

bool foesAlive(const Game& g) {
  for (const Foe& f : g.foes) {
    if (f.kind != 0) return true;
  }
  return false;
}

bool onEdge(int tx, int ty) {
  return tx == 0 || ty == 0 || tx == COLS - 1 || ty == ROWS - 1;
}

// The tile as it now is: opened gates turn into floor (water into a bridge),
// and a bush with its tunnel open is 'U'.
char tileAt(const Game& g, uint8_t room, int tx, int ty) {
  const char t = ROOMS[room].tiles[ty * COLS + tx];
  // A wall, tree or rock that gave up its Infinity egg is gone.
  for (size_t i = 0; i < sizeof(nest::HIDDEN) / sizeof(nest::HIDDEN[0]); ++i) {
    const nest::Hidden& h = nest::HIDDEN[i];
    if (h.kind != IN_BUSH && h.room == room && h.x == tx && h.y == ty &&
        (g.save.eggsFound >> i & 1)) {
      return '.';
    }
  }
  if (t == 'X') return getBit(g.save.blasted, room) ? 'n' : 'X';
  if (t == 'u') {
    const nest::Tunnel* way = tunnelAt(room, tx, ty);
    return way != nullptr && (g.save.tunnels >> way->bit & 1) ? 'U' : 'u';
  }
  if (t == 'b' || t == 's') {  // a wall a bomb can open
    const bool gone = onEdge(tx, ty)
                          ? getBit(g.save.opened, room * 4 + sideOfTile(tx, ty))
                          : getBit(g.save.blasted, room);
    return gone ? '.' : t;
  }
  if (strchr("wcgvLDO", t) == nullptr) return t;
  if (t == 'D') return 'D';
  if (getBit(g.save.opened, room * 4 + sideOfTile(tx, ty))) {
    return t == 'w' ? '=' : '.';
  }
  return t;
}

bool blocksFalcon(const Game& g, char t) {
  if (t == 'h') return !has(g, CLOAK);
  if (t == 'D') return foesAlive(g);
  return strchr("#+xwcgvLObsump", t) != nullptr;
}

bool blocksFoe(char t) { return strchr(".,:=", t) == nullptr; }

int clampTile(int v, int top) { return v < 0 ? 0 : v > top ? top : v; }

char tileUnder(const Game& g, float x, float y) {
  return tileAt(g, g.room, clampTile(static_cast<int>(floorf(x / TILE)), COLS - 1),
                clampTile(static_cast<int>(floorf(y / TILE)), ROWS - 1));
}

// The pond tile the falcon would be over: -1 for none, -2 for two at once.
int16_t waterUnder(const Game& g, float x, float y) {
  int16_t water = -1;
  for (int cx = -1; cx <= 1; cx += 2) {
    for (int cy = -1; cy <= 1; cy += 2) {
      const int tx = clampTile(static_cast<int>(floorf((x + cx * HALF) / TILE)),
                               COLS - 1);
      const int ty = clampTile(static_cast<int>(floorf((y + cy * HALF) / TILE)),
                               ROWS - 1);
      if (tileAt(g, g.room, tx, ty) != '~') continue;
      const int16_t here = ty * COLS + tx;
      if (water >= 0 && water != here) return -2;
      water = here;
    }
  }
  return water;
}

bool falconFits(const Game& g, float x, float y) {
  // The box holds up one tile of water at a time, and is only picked up again
  // from dry land, so there is no stepping from water to water.
  const int16_t water = waterUnder(g, x, y);
  if (water != -1 && (water == -2 || !(g.save.gear & GEAR_BOX) ||
                      (g.boxAt >= 0 && water != g.boxAt))) {
    return false;
  }
  for (int cx = -1; cx <= 1; cx += 2) {
    for (int cy = -1; cy <= 1; cy += 2) {
      if (blocksFalcon(g, tileUnder(g, x + cx * HALF, y + cy * HALF))) {
        return false;
      }
    }
  }
  return true;
}

// Foes stay off the outer ring, so none leaves or stands in a doorway.
bool foeFits(const Game& g, float x, float y, float r) {
  if (x - r < TILE || x + r > W - TILE || y - r < TILE ||
      y + r > ROOM_H - TILE) {
    return false;
  }
  for (int cx = -1; cx <= 1; cx += 2) {
    for (int cy = -1; cy <= 1; cy += 2) {
      if (blocksFoe(tileUnder(g, x + cx * r, y + cy * r))) return false;
    }
  }
  return true;
}

// ---- Foes -------------------------------------------------------------------
bool isBoss(uint8_t kind) { return kind > BOSS; }

float radiusOf(uint8_t kind) { return isBoss(kind) ? 15.0f : 8.0f; }

int16_t hpOf(uint8_t kind) {
  constexpr int16_t SMALL[] = {0, 2, 2, 3, 5, 4, 4};
  constexpr int16_t BIG[] = {0, 12, 16, 20, 26, 28, 30, 34, 20, 60};
  return isBoss(kind) ? BIG[kind - BOSS] : SMALL[kind];
}

Foe* addFoe(Game& g, uint8_t kind, float x, float y) {
  for (Foe& f : g.foes) {
    if (f.kind != 0) continue;
    f = Foe{};
    f.kind = kind;
    f.hp = hpOf(kind);
    f.x = x;
    f.y = y;
    f.timer = 20 + esp_random() % 40;
    return &f;
  }
  return nullptr;
}

void addShot(Game& g, uint8_t type, float x, float y, float vx, float vy) {
  for (Shot& s : g.shots) {
    if (s.live) continue;
    s = {true, type, x, y, vx, vy, 0};
    return;
  }
}

// A boss's helper, no more than three of them at once.
void summon(Game& g, const Foe& boss) {
  uint8_t rats = 0;
  for (const Foe& f : g.foes) rats += f.kind == RAT;
  if (rats < 3) addFoe(g, RAT, boss.x, boss.y);
}

// `count` shots fanned about the way to the falcon; a full ring if spread is 0.
void volley(Game& g, const Foe& f, uint8_t type, uint8_t count, float spread,
            float speed) {
  const float aim = atan2f(g.y - f.y, g.x - f.x);
  for (uint8_t i = 0; i < count; ++i) {
    const float a = spread == 0 ? aim + i * 6.2832f / count
                                : aim + (i - (count - 1) / 2.0f) * spread;
    addShot(g, type, f.x, f.y, cosf(a) * speed, sinf(a) * speed);
  }
}

void towards(const Game& g, Foe& f, float speed) {
  const float dx = g.x - f.x, dy = g.y - f.y;
  const float d = sqrtf(dx * dx + dy * dy) + 0.01f;
  f.vx = dx / d * speed;
  f.vy = dy / d * speed;
}

void wander(Foe& f, float speed) {
  const uint8_t d = esp_random() % 4;
  f.vx = DX[d] * speed;
  f.vy = DY[d] * speed;
}

// Charge along a row or column once the falcon is in line.
void charger(const Game& g, Foe& f, float walk, float dash) {
  if (f.state == 1) return;  // already charging
  const bool row = fabsf(g.y - f.y) < 10, column = fabsf(g.x - f.x) < 10;
  if ((row || column) && f.timer < 30) {
    f.state = 1;
    f.timer = 40;
    f.vx = row ? (g.x > f.x ? dash : -dash) : 0;
    f.vy = row ? 0 : (g.y > f.y ? dash : -dash);
  } else if (f.timer % 30 == 0) {
    wander(f, walk);
  }
}

void teleport(Game& g, Foe& f) {
  for (uint8_t i = 0; i < 20; ++i) {
    const float x = TILE * 2 + esp_random() % (W - TILE * 4);
    const float y = TILE * 2 + esp_random() % (ROOM_H - TILE * 4);
    if (foeFits(g, x, y, radiusOf(f.kind)) &&
        fabsf(x - g.x) + fabsf(y - g.y) > 90) {
      f.x = x;
      f.y = y;
      return;
    }
  }
}

void think(Game& g, Foe& f) {
  if (f.timer > 0) --f.timer;
  const bool due = f.timer == 0;
  switch (f.kind) {
    case RAT:
      if (due) {
        wander(f, 1.3f);
        f.timer = 20 + esp_random() % 25;
      }
      break;
    case FROG:
    case FROG_QUEEN:
    case GLOOM_FROG:
      // Sit, then hop at the falcon; the big ones throw on landing.
      if (due && f.state == 0) {
        f.state = 1;
        f.timer = 16;
        towards(g, f, isBoss(f.kind) ? 3.0f : 2.4f);
      } else if (due) {
        f.state = 0;
        f.timer = isBoss(f.kind) ? 30 : 30 + esp_random() % 25;
        f.vx = f.vy = 0;
        if (f.kind == FROG_QUEEN) volley(g, f, BLAST, 4, 0, 2.4f);
        if (f.kind == GLOOM_FROG) volley(g, f, BLAST, 8, 0, 2.4f);
      }
      break;
    case FOX:
    case DUKE_FOX:
      if (due && f.state == 1) {
        f.state = 0;
        f.timer = 25;
        f.vx = f.vy = 0;
      } else if (due) {
        towards(g, f, 1.0f);
        f.timer = 30;
      }
      charger(g, f, f.kind == FOX ? 0.9f : 1.4f, f.kind == FOX ? 3.2f : 4.2f);
      break;
    case GORILLA:
      if (due) {
        towards(g, f, 0.8f);
        f.timer = 12;
      }
      break;
    case THROWER:
      if (due) {
        wander(f, 0.7f);
        volley(g, f, ROCK, 1, 1, 2.6f);
        f.timer = 55 + esp_random() % 20;
      }
      break;
    case RACCOON:
      if (due && f.state == 0) {
        f.state = 1;
        f.timer = 30;
        teleport(g, f);
      } else if (due) {
        f.state = 0;
        f.timer = 45;
        volley(g, f, SPELL, 1, 1, 3.0f);
      }
      break;
    case RAT_KING:
      if (due) {
        towards(g, f, 1.5f);
        f.timer = 25;
        if (++f.state % 4 == 0) summon(g, f);
      }
      break;
    case SILVERBACK:
    case THORN_TWIN:
      if (due && f.state == 1) {
        f.state = 0;
        f.timer = 45;
        towards(g, f, 1.0f);
        if (f.kind == THORN_TWIN) volley(g, f, ROCK, 1, 1, 2.8f);
      } else if (due) {
        f.state = 1;
        f.timer = 24;
        towards(g, f, 3.8f);
      }
      break;
    case RED_BARON:
      if (due) {
        wander(f, 1.6f);
        volley(g, f, ROCK, 3 + (f.hp < 14) * 2, 0.35f, 3.0f);
        f.timer = 35;
      }
      break;
    case MAGICCOON:
      if (due && f.state == 0) {
        f.state = 1;
        f.timer = 25;
        teleport(g, f);
      } else if (due) {
        f.state = 0;
        f.timer = 50;
        volley(g, f, SPELL, 3 + (f.hp < 15) * 2, 0.4f, 2.8f);
      }
      break;
    case COSMIC_OWL:
      if (due) {
        f.state = (f.state + 1) % 4;
        f.timer = 45;
        if (f.state == 0) {
          volley(g, f, BLAST, f.hp < 30 ? 12 : 8, 0, 2.2f);
          towards(g, f, 0.6f);
        } else if (f.state == 1) {
          towards(g, f, 3.4f);  // the swoop
          f.timer = 28;
        } else if (f.state == 2) {
          wander(f, 1.8f);
          volley(g, f, BLAST, 5, 0.3f, 3.2f);
        } else {
          towards(g, f, 1.0f);
          if (f.hp < 40) summon(g, f);
        }
      }
      break;
    default:
      break;
  }
}

void moveFoe(const Game& g, Foe& f) {
  const float r = isBoss(f.kind) ? 12.0f : 7.0f;
  if (f.kind == COSMIC_OWL) {  // flies over everything
    f.x = constrain(f.x + f.vx, 30.0f, W - 30.0f);
    f.y = constrain(f.y + f.vy, 30.0f, ROOM_H - 30.0f);
    return;
  }
  if (foeFits(g, f.x + f.vx * FOE_PACE, f.y, r)) {
    f.x += f.vx * FOE_PACE;
  } else {
    f.vx = -f.vx;
    if (f.state == 1 && (f.kind == FOX || f.kind == DUKE_FOX)) f.timer = 1;
  }
  if (foeFits(g, f.x, f.y + f.vy * FOE_PACE, r)) {
    f.y += f.vy * FOE_PACE;
  } else {
    f.vy = -f.vy;
    if (f.state == 1 && (f.kind == FOX || f.kind == DUKE_FOX)) f.timer = 1;
  }
}

// ---- Coming and going -------------------------------------------------------
void enterRoom(Game& g, uint8_t room, float x, float y, Music& music) {
  const uint8_t before = roomOf(g).area;
  g.room = room;
  g.x = x;
  g.y = y;
  g.calm = 24;
  g.freeze = 0;
  g.boxAt = -1;
  g.stuck = 0;
  g.prize = 0;
  g.fuse = 0;
  g.flashBang = 0;
  memset(g.foes, 0, sizeof(g.foes));
  memset(g.shots, 0, sizeof(g.shots));
  memset(g.drops, 0, sizeof(g.drops));
  const RoomData& r = roomOf(g);
  const bool beaten = r.pickup == EGG && getBit(g.save.taken, room);
  bool boss = false;
  for (uint8_t i = 0; i < r.foeCount; ++i) {
    const uint8_t kind = r.foes[i].kind;
    if (isBoss(kind)) {
      if (beaten) continue;
      boss = true;
    }
    const float fx = r.foes[i].x * TILE + (isBoss(kind) ? TILE : TILE / 2);
    const float fy = r.foes[i].y * TILE + TILE / 2;
    if (kind == THORN_TWIN) {  // side by side
      addFoe(g, kind, fx - 30, fy);
      addFoe(g, kind, fx + 30, fy);
    } else {
      addFoe(g, kind, fx, fy);
    }
  }
  setBit(g.save.visited, room);

  if (boss) {
    music.loop(BOSS_TUNE);
    say(g, nest::BOSS_NAMES[r.area - 1], 70);
  } else if (r.area != 0) {
    music.loop(ROOST_TUNE);  // roosts and caves
  } else {
    music.loop(FIELD_TUNE);
  }
  if (r.area != before) {
    if (isRoost(r.area)) say(g, nest::ROOST_NAMES[r.area - 1]);
    if (r.area == nest::CAVE_AREA) say(g, "A hidden cave!");
    // Carry on from the mouth of the roost, or from home ground; from a cave,
    // the screen its tunnel is on.
    if (r.area != nest::CAVE_AREA) {
      g.save.room = r.area == 0 ? room : startOfRoost(r.area);
    }
    writeSave(g);
  } else if (r.area == 0) {
    g.save.room = room;
  }
}

void startPlaying(Game& g, Music& music) {
  g.mode = Mode::Play;
  g.hp = g.save.maxHp;
  g.hurt = 0;
  g.dir = DOWN;
  enterRoom(g, g.save.room, 7 * TILE + 10, 6 * TILE + 10, music);
}

void walkThroughEdge(Game& g, Music& music) {
  uint8_t dir;
  if (g.x < 0) {
    dir = LEFT;
  } else if (g.x >= W) {
    dir = RIGHT;
  } else if (g.y < 0) {
    dir = UP;
  } else if (g.y >= ROOM_H) {
    dir = DOWN;
  } else {
    return;
  }
  const RoomData& r = roomOf(g);
  int16_t next = roomAt(r.area, r.gx + DX[dir], r.gy + DY[dir]);
  if (next < 0) {
    if (r.area == 0) {  // nowhere to go
      g.x = constrain(g.x, HALF, W - HALF);
      g.y = constrain(g.y, HALF, ROOM_H - HALF);
      return;
    }
    if (r.area == nest::CAVE_AREA) {  // back up the tunnel
      for (const nest::Tunnel& t : nest::TUNNELS) {
        if (t.to != g.room) continue;
        enterRoom(g, t.room, (t.x + 1) * TILE + 10, t.y * TILE + 10, music);
        g.dir = DOWN;
        g.waitRelease = true;
        return;
      }
    }
    // Out of a roost, to just below its door.
    for (uint16_t i = 0; i < ROOM_COUNT; ++i) {
      if (ROOMS[i].area == 0 && ROOMS[i].entrance == r.area) {
        enterRoom(g, i, 4 * TILE, 3 * TILE + 12, music);
        g.dir = DOWN;
        return;
      }
    }
    return;
  }
  g.slideFrom = g.room;
  g.slideDir = dir;
  g.slide = 0;
  g.mode = Mode::Slide;
  // One tile in, clear of the doorway.
  const float x = dir == LEFT ? W - 30 : dir == RIGHT ? 30 : g.x;
  const float y = dir == UP ? ROOM_H - 30 : dir == DOWN ? 30 : g.y;
  enterRoom(g, next, x, y, music);
}

// ---- Harm and reward --------------------------------------------------------
void hurtFalcon(Game& g, Music& music, uint8_t halves) {
  if (g.hurt > 0 || g.mode != Mode::Play) return;
  if (has(g, CLOAK)) halves = (halves + 1) / 2;
  g.hp -= halves;
  g.hurt = 45;
  music.blip(140, 6);
  if (g.hp > 0) return;
  if (g.save.hasJar) {
    g.save.hasJar = 0;
    g.hp = g.save.maxHp;
    say(g, "The worm jar revives you!");
    music.play(ITEM_JINGLE);
    writeSave(g);
    return;
  }
  g.hp = 0;
  g.mode = Mode::Fallen;
  music.play(FALL_JINGLE);
  g.save.coins /= 2;
  writeSave(g);
}

void addDrop(Game& g, float x, float y) {
  const uint8_t roll = esp_random() % 10;
  if (roll > 6) return;
  for (Drop& d : g.drops) {
    if (d.kind != 0) continue;
    const uint8_t kind = roll < 2 ? 1 : roll < 6 ? 2 : 3;
    d = {kind, x, y, 240};
    return;
  }
}

void damageFoe(Game& g, Foe& f, uint8_t damage, Music& music) {
  if (f.flash > 0) return;
  f.hp -= damage;
  f.flash = 8;
  music.blip(isBoss(f.kind) ? 330 : 520);
  if (f.hp > 0) return;
  const bool boss = isBoss(f.kind);
  addDrop(g, f.x, f.y);
  f.kind = 0;
  if (!boss) return;
  for (const Foe& other : g.foes) {
    if (isBoss(other.kind)) return;  // the other twin
  }
  // The boss's company scatters with it, and its egg is left.
  memset(g.foes, 0, sizeof(g.foes));
  memset(g.shots, 0, sizeof(g.shots));
  music.loop(ROOST_TUNE);
  say(g, "The egg is yours to take!");
}

// What lies on the room's spot, or nothing while it cannot be taken.
uint8_t pickupHere(const Game& g) {
  const RoomData& r = roomOf(g);
  if (r.pickup == NOTHING) return NOTHING;
  if (getBit(g.save.taken, g.room)) return NOTHING;
  // The bottle is buried until the X is bombed.
  if (r.pickup == BOTTLE && !getBit(g.save.blasted, g.room)) return NOTHING;
  if (r.pickup == EGG && foesAlive(g)) return NOTHING;
  return r.pickup;
}

void collect(Game& g, Music& music) {
  const RoomData& r = roomOf(g);
  const uint8_t what = pickupHere(g);
  if (what == NOTHING) return;
  const float px = r.spotX * TILE + 10, py = r.spotY * TILE + 10;
  if (fabsf(g.x - px) > 13 || fabsf(g.y - py) > 13) return;
  char line[48];
  switch (what) {
    case KEY:
      if (isRoost(r.area)) ++g.save.keys[r.area];
      say(g, "A small key!");
      music.play(ITEM_JINGLE);
      break;
    case FEATHER:
      g.save.maxHp += 2;
      g.hp = g.save.maxHp;
      say(g, "A new feather! More life.");
      music.play(ITEM_JINGLE);
      break;
    case COINS:
      g.save.coins += 25;
      say(g, "25 coins!");
      music.play(ITEM_JINGLE);
      break;
    case TOOL:
      g.save.tools |= 1 << r.area;
      snprintf(line, sizeof(line), "You got the %s!",
               nest::TOOL_NAMES[r.area - 1]);
      say(g, line, 100);
      music.play(ITEM_JINGLE);
      break;
    case EGG:
      g.save.maxHp += 2;
      g.hp = g.save.maxHp;
      music.play(EGG_JINGLE);
      if (r.area == 9) {
        g.mode = Mode::Won;
        g.titleTime = 0;
      } else if (r.area == WAND_ROOST) {
        g.save.gear |= GEAR_WAND;
        say(g, "An egg, and MagiCcoon's wand!", 110);
      } else {
        say(g, "A golden egg! Back to the sky.", 100);
      }
      break;
    case BOTTLE:
      g.save.gear |= GEAR_BOTTLE;
      say(g, "A map in a bottle! Show the elder.", 100);
      music.play(ITEM_JINGLE);
      break;
    case COMPASS:
      say(g, "A compass! It marks the boss.", 90);
      music.play(ITEM_JINGLE);
      break;
    case TROVE:
      g.save.coins = min<int>(g.save.coins + 150, 999);
      say(g, "A treasure trove: 150 coins!", 90);
      music.play(ITEM_JINGLE);
      break;
    case SATCHEL:
      g.save.bombs = MAX_BOMBS;
      g.save.hasJar = 1;
      say(g, "Full bombs and a worm jar!", 90);
      music.play(ITEM_JINGLE);
      break;
    case POUCH:
      g.save.bombs = min<int>(g.save.bombs + 5, MAX_BOMBS);
      say(g, "A pouch of bombs!");
      music.play(ITEM_JINGLE);
      break;
    case HOARD:
      g.save.coins = min<int>(g.save.coins + 75, 999);
      say(g, "A secret hoard: 75 coins!");
      music.play(ITEM_JINGLE);
      break;
    default:
      return;
  }
  setBit(g.save.taken, g.room);
  writeSave(g);
}

// Open every gate of one letter beside (tx, ty), or in the whole room.
void openGate(Game& g, uint8_t side, Music& music) {
  setBit(g.save.opened, g.room * 4 + side);
  music.blip(880, 5);
  writeSave(g);
}

void flipSwitch(Game& g, Music& music) {
  for (uint8_t side = 0; side < 4; ++side) {
    const int tx = side == LEFT ? 0 : side == RIGHT ? COLS - 1 : 7;
    const int ty = side == UP ? 0 : side == DOWN ? ROWS - 1 : 4;
    if (tileAt(g, g.room, tx, ty) == 'g') openGate(g, side, music);
  }
}

// Locks, vines and the sky seal give way to a touch with the right thing.
void touchGates(Game& g, Music& music) {
  // Ahead of the middle, then of either shoulder: a door caught with only
  // part of the body still counts.
  int tx = -1, ty = -1;
  char t = '.';
  for (const int shoulder : {0, -1, 1}) {
    const float ax = g.x + DX[g.dir] * (HALF + 4) - DY[g.dir] * shoulder * HALF;
    const float ay = g.y + DY[g.dir] * (HALF + 4) + DX[g.dir] * shoulder * HALF;
    const int px = static_cast<int>(floorf(ax / TILE));
    const int py = static_cast<int>(floorf(ay / TILE));
    if (px < 0 || px >= COLS || py < 0 || py >= ROWS) continue;
    const char found = tileAt(g, g.room, px, py);
    if (strchr("LvOwcghDbu", found) == nullptr) continue;
    tx = px;
    ty = py;
    t = found;
    break;
  }
  if (tx < 0) return;
  const uint8_t area = roomOf(g).area;
  if (t == 'L' && keysIn(g, area) > 0) {
    --g.save.keys[area];
    openGate(g, sideOfTile(tx, ty), music);
  } else if (t == 'v' && has(g, LANTERN)) {
    openGate(g, sideOfTile(tx, ty), music);
  } else if (t == 'O' && eggCount(g) >= 8) {
    openGate(g, sideOfTile(tx, ty), music);
  } else if (g.messageTime == 0) {
    char line[48];
    if (t == 'L') say(g, "Locked. A key is needed.", 40);
    if (t == 'g') say(g, "Barred. Find its switch.", 40);
    if (t == 'D' && foesAlive(g)) say(g, "Held shut. Beat every foe.", 40);
    if (t == 'w') say(g, "Shallow water...", 30);
    if (t == 'c') say(g, "The stone is cracked.", 30);
    if (t == 'b') say(g, "A cracked wall. A bomb, maybe?", 40);
    if (t == 'u') say(g, "A bush. It rustles...", 30);
    if (t == 'v') say(g, "Shadow vines bar the way.", 40);
    if (t == 'h' && !has(g, CLOAK)) say(g, "Too thorny to pass.", 40);
    if (t == 'O') {
      snprintf(line, sizeof(line), "Sealed: %u of 8 eggs.", eggCount(g));
      say(g, line, 40);
    }
  }
}

// ---- The shop ---------------------------------------------------------------
// Why a ware cannot be bought just now, or nothing if it can.
const char* soldOut(const Game& g, uint8_t ware) {
  switch (ware) {
    case W_WORMS: return g.hp >= g.save.maxHp ? "full" : nullptr;
    case W_JAR: return g.save.hasJar ? "owned" : nullptr;
    case W_BOMBS: return g.save.bombs >= MAX_BOMBS ? "full" : nullptr;
    case W_BOX: return g.save.gear & GEAR_BOX ? "owned" : nullptr;
    case W_MAP: return g.save.gear & GEAR_MAP ? "owned" : nullptr;
    default: return g.save.gear & GEAR_FEATHER ? "sold out" : nullptr;
  }
}

void buy(Game& g, Music& music) {
  const uint8_t ware = g.pick;
  if (soldOut(g, ware) != nullptr) {
    music.blip(160, 4);
    return;
  }
  if (g.save.coins < WARE_INFO[ware].price) {
    say(g, "Not enough coins.", 40);
    music.blip(160, 4);
    return;
  }
  g.save.coins -= WARE_INFO[ware].price;
  switch (ware) {
    case W_WORMS: g.hp = g.save.maxHp; break;
    case W_JAR: g.save.hasJar = 1; break;
    case W_BOMBS:
      g.save.bombs = min<int>(g.save.bombs + 5, MAX_BOMBS);
      break;
    case W_BOX: g.save.gear |= GEAR_BOX; break;
    case W_MAP: g.save.gear |= GEAR_MAP; break;
    default:
      g.save.gear |= GEAR_FEATHER;
      g.save.maxHp += 2;
      g.hp = g.save.maxHp;
      break;
  }
  say(g, "Ribbit! Thank you.", 40);
  music.play(ITEM_JINGLE);
  writeSave(g);
}

void stepShop(Game& g, Button pressed, Music& music) {
  if (pressed == Button::Button1) {
    g.mode = Mode::Play;
    g.waitRelease = true;
    g.messageTime = 0;
  } else if (pressed == Button::Button2) {
    g.pick = (g.pick + 1) % WARES;
    music.blip(600);
  } else if (pressed == Button::Button3) {
    g.pick = (g.pick + WARES - 1) % WARES;
    music.blip(600);
  } else if (pressed == Button::Button4 && g.titleTime > 15) {
    // (Not at once: a last tap while walking up must not buy anything.)
    buy(g, music);
  }
}

// Whether walking on would bump into the frog trader or the elder.
bool bumpsNeighbor(const Game& g, uint8_t dir) {
  if ((roomOf(g).sign != 3 && roomOf(g).sign != 1) ||
      falconFits(g, g.x + DX[dir] * SPEED, g.y + DY[dir] * SPEED)) {
    return false;
  }
  for (const int shoulder : {0, -1, 1}) {
    const float ax = g.x + DX[dir] * (HALF + 4) - DY[dir] * shoulder * HALF;
    const float ay = g.y + DY[dir] * (HALF + 4) + DX[dir] * shoulder * HALF;
    if (tileUnder(g, ax, ay) == '+') return true;
  }
  return false;
}

// ---- Tools ------------------------------------------------------------------
void findEgg(Game& g, int which, Music& music) {
  g.save.eggsFound |= 1 << which;
  const nest::Hidden& h = nest::HIDDEN[which];
  g.prize = PRIZE_FRAMES;
  g.prizeX = h.x * TILE + 10;
  g.prizeY = h.y * TILE + 10;
  char line[48];
  snprintf(line, sizeof(line), "An Infinity egg! %u found.", infinityCount(g));
  say(g, line, 90);
  music.play(EGG_JINGLE);
  writeSave(g);
}

// Wave the wand at a bush right in front; one of a few hides a tunnel.
bool waveWand(Game& g, Music& music) {
  if (!(g.save.gear & GEAR_WAND)) return false;
  for (const int shoulder : {0, -1, 1}) {
    const float ax = g.x + DX[g.dir] * (HALF + 4) - DY[g.dir] * shoulder * HALF;
    const float ay = g.y + DY[g.dir] * (HALF + 4) + DX[g.dir] * shoulder * HALF;
    const int tx = static_cast<int>(floorf(ax / TILE));
    const int ty = static_cast<int>(floorf(ay / TILE));
    if (tx < 0 || tx >= COLS || ty < 0 || ty >= ROWS) continue;
    const int egg = wandEggAt(g, g.room, tx, ty);
    if (egg >= 0) {
      findEgg(g, egg, music);
      return true;
    }
    if (tileAt(g, g.room, tx, ty) != 'u') continue;
    const nest::Tunnel* way = tunnelAt(g.room, tx, ty);
    if (way == nullptr) {
      say(g, "Just a bush.", 30);
      music.blip(200, 4);
      return true;
    }
    g.save.tunnels |= 1 << way->bit;
    say(g, "A secret tunnel opens!", 60);
    music.play(ITEM_JINGLE);
    writeSave(g);
    return true;
  }
  return false;
}

// Down an open tunnel, to another screen or to a cave.
void takeTunnel(Game& g, Music& music) {
  const int tx = static_cast<int>(floorf(g.x / TILE));
  const int ty = static_cast<int>(floorf(g.y / TILE));
  const nest::Tunnel* way = tunnelAt(g.room, tx, ty);
  if (way == nullptr) return;
  g.waitRelease = true;
  if (ROOMS[way->to].area == nest::CAVE_AREA && way->toX != 0) {  // the island
    enterRoom(g, way->to, way->toX * TILE + 10, way->toY * TILE + 10, music);
    g.dir = RIGHT;
  } else if (ROOMS[way->to].area == nest::CAVE_AREA) {
    enterRoom(g, way->to, 8 * TILE, 8 * TILE + 8, music);
    g.dir = UP;
  } else {  // out beside the bush at the far end
    enterRoom(g, way->to, way->toX * TILE + 10, way->toY * TILE + 10,
              music);
    g.dir = DOWN;
    say(g, "Whoosh! Somewhere else.", 45);
  }
  music.blip(1400, 8);
}

// Set a bomb if there is a wall of any kind right in front.
bool setBomb(Game& g, Music& music) {
  if (g.save.bombs == 0 || g.fuse > 0) return false;
  // Standing on the X, or facing it, digs there.
  if (tileUnder(g, g.x, g.y) == 'X' ||
      tileUnder(g, g.x + DX[g.dir] * (HALF + 4),
                g.y + DY[g.dir] * (HALF + 4)) == 'X') {
    --g.save.bombs;
    g.fuse = FUSE;
    g.bombX = g.x;
    g.bombY = g.y;
    music.blip(990, 3);
    return true;
  }
  for (const int shoulder : {0, -1, 1}) {
    const float ax = g.x + DX[g.dir] * (HALF + 4) - DY[g.dir] * shoulder * HALF;
    const float ay = g.y + DY[g.dir] * (HALF + 4) + DX[g.dir] * shoulder * HALF;
    const int tx = static_cast<int>(floorf(ax / TILE));
    const int ty = static_cast<int>(floorf(ay / TILE));
    if (tx < 0 || tx >= COLS || ty < 0 || ty >= ROWS) continue;
    const char t = tileAt(g, g.room, tx, ty);
    if (t != '#' && t != 'b' && t != 's') continue;
    --g.save.bombs;
    g.fuse = FUSE;
    g.bombX = g.x;
    g.bombY = g.y;
    music.blip(990, 3);
    return true;
  }
  return false;
}

void explode(Game& g, Music& music) {
  g.flashBang = 7;
  music.blip(90, 9);
  bool opened = false;
  for (int ty = 0; ty < ROWS; ++ty) {
    for (int tx = 0; tx < COLS; ++tx) {
      const char t = tileAt(g, g.room, tx, ty);
      if ((t != 'b' && t != 's' && t != 'X') ||
          fabsf(tx * TILE + 10 - g.bombX) > BLAST_REACH ||
          fabsf(ty * TILE + 10 - g.bombY) > BLAST_REACH) {
        continue;
      }
      opened = true;
      if (!onEdge(tx, ty)) {
        setBit(g.save.blasted, g.room);
        continue;
      }
      setBit(g.save.opened, g.room * 4 + sideOfTile(tx, ty));
    }
  }
  int egg = -1;
  for (size_t i = 0; i < sizeof(nest::HIDDEN) / sizeof(nest::HIDDEN[0]); ++i) {
    const nest::Hidden& h = nest::HIDDEN[i];
    if (h.kind != IN_BUSH && h.room == g.room &&
        !(g.save.eggsFound >> i & 1) &&
        fabsf(h.x * TILE + 10 - g.bombX) <= BLAST_REACH &&
        fabsf(h.y * TILE + 10 - g.bombY) <= BLAST_REACH) {
      egg = i;
    }
  }
  for (Foe& f : g.foes) {
    const float r = radiusOf(f.kind);
    if (f.kind != 0 && fabsf(f.x - g.bombX) < BLAST_REACH + r &&
        fabsf(f.y - g.bombY) < BLAST_REACH + r) {
      f.flash = 0;
      damageFoe(g, f, 4, music);
    }
  }
  if (fabsf(g.x - g.bombX) < 24 && fabsf(g.y - g.bombY) < 24) {
    hurtFalcon(g, music, 2);
  }
  if (opened) {
    say(g, "A way opens!", 45);
    music.play(ITEM_JINGLE);
  }
  if (egg >= 0) findEgg(g, egg, music);
  writeSave(g);
}

void useTool(Game& g, Music& music) {
  // Water to bridge or stone to break, within two tiles ahead of the middle
  // or of either shoulder.
  for (uint8_t reach = 10; reach <= 34; reach += 12) {
    for (const int shoulder : {0, -1, 1}) {
      const float ax = g.x + DX[g.dir] * reach - DY[g.dir] * shoulder * HALF;
      const float ay = g.y + DY[g.dir] * reach + DX[g.dir] * shoulder * HALF;
      const int tx = static_cast<int>(floorf(ax / TILE));
      const int ty = static_cast<int>(floorf(ay / TILE));
      if (tx < 0 || tx >= COLS || ty < 0 || ty >= ROWS) continue;
      const char t = tileAt(g, g.room, tx, ty);
      if (t == 'w' && has(g, BEAN)) {
        openGate(g, sideOfTile(tx, ty), music);
        say(g, "The bean grows a bridge!", 45);
        return;
      }
      // Only a gate's cracked stone: it is always in a doorway.
      if (t == 'c' && has(g, DIVE)) {
        openGate(g, sideOfTile(tx, ty), music);
        g.swing = 8;
        say(g, "Smash!", 30);
        return;
      }
    }
  }
  for (const Shot& s : g.shots) {
    if (s.live && (s.type == BALL_SHOT || s.type == GUST)) {
      if (has(g, WATCH) && g.watchRest == 0) {
        g.freeze = 90;
        g.watchRest = 360;
        say(g, "Time stops!", 40);
        music.blip(1200, 6);
      }
      return;
    }
  }
  if (waveWand(g, music) || setBomb(g, music) || !has(g, BALL)) return;
  const bool gust = has(g, STORM);
  const float speed = gust ? 7.0f : 6.0f;
  addShot(g, gust ? GUST : BALL_SHOT, g.x, g.y, DX[g.dir] * speed,
          DY[g.dir] * speed);
  music.blip(700);
}

// ---- One frame of play ------------------------------------------------------
void moveFalcon(Game& g, uint8_t dir) {
  g.dir = dir;
  if (dir == LEFT) g.faceLeft = true;
  if (dir == RIGHT) g.faceLeft = false;
  const float nx = g.x + DX[dir] * SPEED, ny = g.y + DY[dir] * SPEED;
  if (falconFits(g, nx, ny)) {
    g.x = nx;
    g.y = ny;
    g.moving = true;
    return;
  }
  // Caught on a corner: slide sideways to the nearest way through, if there
  // is one close by. This is what lines the falcon up with a doorway.
  for (int off = 1; off <= 10; ++off) {
    for (const int side : {-1, 1}) {
      const float ox = DX[dir] != 0 ? 0 : side, oy = DX[dir] != 0 ? side : 0;
      if (!falconFits(g, nx + ox * off, ny + oy * off)) continue;
      const float slide = min(off, 2);
      if (!falconFits(g, g.x + ox * slide, g.y + oy * slide)) continue;
      g.x += ox * slide;
      g.y += oy * slide;
      g.moving = true;
      return;
    }
  }
}

void stepShots(Game& g, Music& music) {
  for (Shot& s : g.shots) {
    if (!s.live) continue;
    const bool mine = s.type == BALL_SHOT || s.type == GUST;
    if (!mine && g.freeze > 0) continue;
    ++s.age;
    if (s.type == BALL_SHOT && s.age > 18) {  // on its way back
      const float dx = g.x - s.x, dy = g.y - s.y;
      const float d = sqrtf(dx * dx + dy * dy);
      if (d < 10 || s.age > 90) {
        s.live = false;
        continue;
      }
      s.vx = dx / d * 6;
      s.vy = dy / d * 6;
    }
    s.x += s.vx;
    s.y += s.vy;
    if (s.x < 0 || s.x >= W || s.y < 0 || s.y >= ROOM_H) {
      s.live = false;
      continue;
    }
    const char t = tileUnder(g, s.x, s.y);
    if (mine) {
      if (t == 'x') flipSwitch(g, music);
      for (Foe& f : g.foes) {
        if (f.kind == 0 || fabsf(f.x - s.x) > radiusOf(f.kind) + 5 ||
            fabsf(f.y - s.y) > radiusOf(f.kind) + 5) {
          continue;
        }
        if (!isBoss(f.kind)) f.stun = 45;
        damageFoe(g, f, s.type == GUST ? 2 : 1, music);
        if (s.type == BALL_SHOT) s.age = max<uint8_t>(s.age, 18);
      }
      for (Drop& d : g.drops) {  // fetch what it passes
        if (d.kind != 0 && fabsf(d.x - s.x) < 10 && fabsf(d.y - s.y) < 10) {
          d.x = g.x;
          d.y = g.y;
        }
      }
      if (strchr("#+xbsu", t) != nullptr) {
        if (s.type == GUST) {
          s.live = false;
        } else {
          s.age = max<uint8_t>(s.age, 18);
        }
      }
      continue;
    }
    if (t == '#' || t == 'b' || t == 's') {
      s.live = false;
    } else if (fabsf(s.x - g.x) < 8 && fabsf(s.y - g.y) < 8) {
      s.live = false;
      const bool open = g.hurt == 0;
      hurtFalcon(g, music,
                 s.type == ROCK || roomOf(g).area >= 7 ? 2 : 1);
      // A magic raccoon's spell may also hold the falcon fast.
      if (s.type == SPELL && open && g.mode == Mode::Play &&
          esp_random() % 3 == 0) {
        g.stuck = STUCK_FRAMES;
        say(g, "Frozen!", STUCK_FRAMES);
        music.blip(1800, 8);
      }
    }
  }
}

void stepFoes(Game& g, Music& music) {
  // The peck: at whatever is right in front.
  const float bx = g.x + DX[g.dir] * 12, by = g.y + DY[g.dir] * 12;
  for (Foe& f : g.foes) {
    if (f.kind == 0) continue;
    if (f.flash > 0) --f.flash;
    const float r = radiusOf(f.kind);
    if (g.peck == 0 && fabsf(f.x - bx) < r + 7 && fabsf(f.y - by) < r + 7) {
      g.peck = 9;
      g.swing = 5;
      damageFoe(g, f, has(g, BEAK) ? 2 : 1, music);
      if (f.kind == 0) continue;
      if (!isBoss(f.kind)) {
        f.stun = 10;
        if (foeFits(g, f.x + DX[g.dir] * 9, f.y + DY[g.dir] * 9, 7)) {
          f.x += DX[g.dir] * 9;
          f.y += DY[g.dir] * 9;
        }
      }
    }
    if (g.freeze > 0 || g.calm > 0) continue;
    if (f.stun > 0) {
      --f.stun;
      continue;
    }
    think(g, f);
    moveFoe(g, f);
    if (fabsf(f.x - g.x) < r + HALF - 2 && fabsf(f.y - g.y) < r + HALF - 2) {
      uint8_t harm = isBoss(f.kind) || roomOf(g).area >= 5 ? 2 : 1;
      // Gorillas and pouncing foxes hit hardest.
      if (f.kind == GORILLA || (f.kind == FOX && f.state == 1)) harm = 3;
      hurtFalcon(g, music, harm);
    }
  }
}

void stepPlay(Game& g, Button held, bool tool, Music& music) {
  if (g.hurt > 0) --g.hurt;
  if (g.peck > 0) --g.peck;
  if (g.swing > 0) --g.swing;
  if (g.calm > 0) --g.calm;
  if (g.freeze > 0) --g.freeze;
  if (g.watchRest > 0) --g.watchRest;

  g.moving = false;
  if (g.flashBang > 0) --g.flashBang;
  if (held == Button::None) g.waitRelease = false;
  if (g.prize > 0) --g.prize;
  if (g.stuck > 0) {
    --g.stuck;
    tool = false;
  }
  if (held != Button::None && !g.waitRelease && g.stuck == 0) {
    const uint8_t dir = held == Button::Button1   ? LEFT
                        : held == Button::Button2 ? DOWN
                        : held == Button::Button3 ? UP
                                                  : RIGHT;
    if (bumpsNeighbor(g, dir)) {
      g.dir = dir;
      g.mode = roomOf(g).sign == 3 ? Mode::Shop : Mode::Chart;
      g.pick = 0;
      g.messageTime = 0;
      g.titleTime = 0;
      if (g.mode == Mode::Chart) {
        uint8_t gear = g.save.gear | GEAR_CHART;
        if (gear & GEAR_BOTTLE) gear |= GEAR_EGG_MAP;
        if (gear != g.save.gear) {
          g.save.gear = gear;
          music.play(ITEM_JINGLE);
          writeSave(g);
        }
      }
      return;
    }
    moveFalcon(g, dir);
    // On the box while over water; it is picked up again once ashore.
    g.boxAt = waterUnder(g, g.x, g.y);
    if (!g.moving) touchGates(g, music);
  }
  if (tool) useTool(g, music);
  if (g.fuse > 0 && --g.fuse == 0) explode(g, music);
  if (g.mode != Mode::Play) return;

  // The mouth of a roost.
  if (roomOf(g).area == 0 && tileUnder(g, g.x, g.y - HALF) == 'E') {
    enterRoom(g, startOfRoost(roomOf(g).entrance), 8 * TILE, 8 * TILE + 8,
              music);
    g.dir = UP;
    return;
  }
  if (tileUnder(g, g.x, g.y) == 'U') {
    takeTunnel(g, music);
    return;
  }
  walkThroughEdge(g, music);
  if (g.mode != Mode::Play) return;

  stepFoes(g, music);
  stepShots(g, music);
  for (Drop& d : g.drops) {
    if (d.kind == 0) continue;
    if (--d.life == 0) d.kind = 0;
    if (d.kind != 0 && fabsf(d.x - g.x) < 12 && fabsf(d.y - g.y) < 12) {
      if (d.kind == 1) {
        g.hp = min<int16_t>(g.hp + 1, g.save.maxHp);
      } else if (d.kind == 3) {
        if (g.save.bombs < MAX_BOMBS) ++g.save.bombs;
      } else if (g.save.coins < 999) {
        g.save.coins += 5;
      }
      music.blip(1568);
      d.kind = 0;
    }
  }
  if (g.mode == Mode::Play) collect(g, music);
}

// ---- Drawing ----------------------------------------------------------------
void label(TFT_eSPI& d, const char* s, int16_t x, int16_t y, uint16_t color,
           uint8_t size = 1, uint8_t datum = MC_DATUM) {
  d.setTextFont(1);
  d.setTextSize(size);
  d.setTextDatum(datum);
  d.setTextColor(color);
  d.drawString(s, x, y);
}

// An asset centered on (cx, cy), `wide` pixels across; a disc if it is missing.
void picture(TFT_eSPI& d, const GameAssetImage* art, uint8_t which, int cx,
             int cy, int wide, bool flip = false, bool white = false) {
  const GameAssetImage& a = art[which];
  if (a.data == nullptr || a.width == 0) {
    d.fillCircle(cx, cy, wide / 2, white ? TFT_WHITE : TFT_ORANGE);
    return;
  }
  const int tall = wide * a.height / a.width;
  const uint16_t* pixels = a.pixels();
  for (int y = 0; y < tall; ++y) {
    const uint16_t* row = pixels + (y * a.height / tall) * a.width;
    for (int x = 0; x < wide; ++x) {
      int sx = x * a.width / wide;
      if (flip) sx = a.width - 1 - sx;
      if (row[sx] != CLEAR) {
        d.drawPixel(cx - wide / 2 + x, cy - tall / 2 + y,
                    white ? TFT_WHITE : row[sx]);
      }
    }
  }
}

struct Theme {
  uint16_t ground, speck, wall, wallTop, path;
};
// Meadow, woods, marsh, crags, sky; then the roosts.
constexpr Theme OUTSIDE[] = {
    {0x6D48, 0x8E49, 0x2B24, 0x3C66, 0xC54C},
    {0x44C6, 0x5566, 0x1A42, 0x2BC4, 0x9BC9},
    {0x4C4C, 0x5CEE, 0x2A47, 0x43AA, 0x7BCA},
    {0xA48F, 0xB551, 0x5A87, 0x7BCC, 0xC5B3},
    {0x9E1D, 0xBEFF, 0x6B90, 0xEF7E, 0xD6DC},
};
constexpr Theme INSIDE[] = {
    {0x49E4, 0x5A66, 0x7B07, 0xA429, 0}, {0x1A6A, 0x230C, 0x2B8A, 0x4D0D, 0},
    {0x40E2, 0x5143, 0x8A64, 0xC3A7, 0}, {0x31A7, 0x4229, 0x630D, 0x8C73, 0},
    {0x3206, 0x42A8, 0x6B66, 0xA5A9, 0}, {0x2106, 0x3188, 0x49ED, 0x7336, 0},
    {0x1884, 0x20E6, 0x4189, 0x62AE, 0}, {0x2985, 0x39E7, 0x5222, 0x8B66, 0},
    {0x10A8, 0x214C, 0x3A11, 0x8CDF, 0},
    {0x20C3, 0x3165, 0x5247, 0x7B6C, 0},  // the caves
};

void drawWall(TFT_eSPI& d, const RoomData& r, const Theme& th, int ty, int x,
              int y) {
  if (r.area == 0 && r.biome < 3) {  // a tree
    d.fillRect(x + 8, y + 12, 4, 8, 0x6A64);
    d.fillCircle(x + 10, y + 9, 9, th.wall);
    d.fillCircle(x + 8, y + 7, 4, th.wallTop);
  } else if (r.area == 0) {  // a boulder, or a cloud up high
    d.fillRoundRect(x + 1, y + 3, 18, 16, 7, th.wall);
    d.fillRoundRect(x + 3, y + 3, 13, 9, 5, th.wallTop);
  } else {  // a block
    d.fillRect(x, y, TILE, TILE, th.wall);
    d.fillRect(x, y, TILE, 4, th.wallTop);
    d.drawFastHLine(x, y + 12, TILE, th.ground);
    d.drawFastVLine(x + (ty & 1 ? 6 : 14), y + 4, 8, th.ground);
  }
}

// Low and wide with berries, so as not to pass for a tree.
void drawBush(TFT_eSPI& d, int x, int y, bool open) {
  if (open) {  // the tunnel, its leaves pushed aside
    d.fillCircle(x + 10, y + 10, 8, 0x6A64);
    d.fillCircle(x + 10, y + 11, 6, TFT_BLACK);
    d.fillCircle(x + 2, y + 5, 3, 0x2444);
    d.fillCircle(x + 17, y + 5, 3, 0x2444);
    return;
  }
  d.fillCircle(x + 6, y + 13, 6, 0x2444);
  d.fillCircle(x + 14, y + 13, 6, 0x2444);
  d.fillCircle(x + 10, y + 8, 7, 0x3D86);
  d.fillRect(x + 6, y + 8, 2, 2, TFT_RED);
  d.fillRect(x + 13, y + 11, 2, 2, TFT_RED);
  d.fillRect(x + 9, y + 14, 2, 2, TFT_RED);
}

void drawCompass(TFT_eSPI& d, int x, int y, int r, uint16_t needle) {
  d.fillCircle(x, y, r, TFT_BLACK);
  d.drawCircle(x, y, r, 0xFEA0);
  d.fillTriangle(x - 2, y, x + 2, y, x, y - r + 2, needle);
  d.fillTriangle(x - 2, y, x + 2, y, x, y + r - 2, TFT_WHITE);
}

void drawWand(TFT_eSPI& d, int x, int y) {
  d.drawLine(x - 5, y + 6, x + 2, y - 1, 0xC54C);
  d.drawLine(x - 4, y + 6, x + 3, y - 1, 0xC54C);
  d.fillRect(x + 1, y - 5, 5, 5, TFT_MAGENTA);
  d.fillRect(x + 3, y - 4, 1, 3, TFT_WHITE);
  d.fillRect(x + 2, y - 3, 3, 1, TFT_WHITE);
}

void drawBomb(TFT_eSPI& d, int x, int y, bool lit) {
  d.fillCircle(x, y + 1, 5, TFT_BLACK);
  d.drawCircle(x, y + 1, 5, TFT_DARKGREY);
  d.drawLine(x + 2, y - 3, x + 5, y - 6, 0xC54C);
  if (lit) d.fillRect(x + 4, y - 8, 3, 3, TFT_YELLOW);
}

// The treasure island has its own sand and sea.
constexpr Theme ISLE = {0xEE52, 0xCD6D, 0x2C45, 0x4DE8, 0};

void drawShrub(TFT_eSPI& d, int x, int y) {
  d.fillCircle(x + 6, y + 13, 6, 0x2C45);
  d.fillCircle(x + 14, y + 12, 6, 0x2C45);
  d.fillCircle(x + 10, y + 8, 6, 0x4DE8);
  d.fillRect(x + 8, y + 5, 2, 2, 0xAF0C);
}

void drawPalm(TFT_eSPI& d, int x, int y) {
  d.fillRect(x + 9, y + 7, 3, 12, 0x8AC4);
  d.fillTriangle(x + 10, y + 7, x, y + 9, x + 3, y + 2, 0x2C45);
  d.fillTriangle(x + 10, y + 7, x + 19, y + 9, x + 17, y + 2, 0x2C45);
  d.fillTriangle(x + 10, y + 7, x + 5, y, x + 15, y, 0x4DE8);
  d.fillCircle(x + 9, y + 8, 2, 0x6A64);
  d.fillCircle(x + 13, y + 8, 2, 0x6A64);
}

// Foam along each side of a water tile that laps the island.
void drawShore(TFT_eSPI& d, const RoomData& r, int tx, int ty, int x, int y) {
  const auto land = [&r](int cx, int cy) {
    return cx >= 0 && cx < COLS && cy >= 0 && cy < ROWS &&
           r.tiles[cy * COLS + cx] != '~';
  };
  if (land(tx, ty - 1)) d.fillRect(x, y, TILE, 3, 0xBF3F);
  if (land(tx, ty + 1)) d.fillRect(x, y + TILE - 3, TILE, 3, 0xBF3F);
  if (land(tx - 1, ty)) d.fillRect(x, y, 3, TILE, 0xBF3F);
  if (land(tx + 1, ty)) d.fillRect(x + TILE - 3, y, 3, TILE, 0xBF3F);
}

void drawTileAt(TFT_eSPI& d, const Game& g, const GameAssetImage* art,
                uint8_t room, int tx, int ty, int x, int y) {
  const RoomData& r = ROOMS[room];
  const bool isle = r.pickup == BOTTLE;
  const Theme& th = isle          ? ISLE
                    : r.area == 0 ? OUTSIDE[r.biome]
                                  : INSIDE[r.area - 1];
  const char t = tileAt(g, room, tx, ty);
  const uint32_t seed = (tx * 73 + ty * 151 + room * 37) & 0xFF;
  d.fillRect(x, y, TILE, TILE, t == ':' ? th.path : th.ground);
  d.fillRect(x + seed % 15 + 2, y + seed / 16 + 2, 2, 2, th.speck);
  switch (t) {
    case 'u':
    case 'U':
      drawBush(d, x, y, t == 'U');
      break;
    case 'X':  // marks the spot
      for (int i = -1; i <= 1; ++i) {
        d.drawLine(x + 3 + i, y + 3, x + 16 + i, y + 16, TFT_RED);
        d.drawLine(x + 16 + i, y + 3, x + 3 + i, y + 16, TFT_RED);
      }
      break;
    case '~':
    case 'w':
      d.fillRect(x, y, TILE, TILE, t == 'w' ? 0x4D7C : 0x22B6);
      d.drawFastHLine(x + 3 + (g.frame / 12 + tx) % 4, y + 6, 7, 0x9EDF);
      d.drawFastHLine(x + 8 - (g.frame / 12 + ty) % 4, y + 14, 7, 0x9EDF);
      if (isle) drawShore(d, r, tx, ty, x, y);
      if (room != g.room || g.boxAt != ty * COLS + tx) break;
      d.fillRect(x + 1, y + 1, 18, 18, 0xC3A7);
      d.drawRect(x + 1, y + 1, 18, 18, 0x6A64);
      d.drawLine(x + 2, y + 2, x + 17, y + 17, 0x6A64);
      d.drawLine(x + 17, y + 2, x + 2, y + 17, 0x6A64);
      break;
    case 'r':  // grass, some of it in flower
    case 'f':
    case 'p':
      d.fillRect(x, y, TILE, TILE, 0x6DC8);
      for (int i = 0; i < 3; ++i) {
        d.drawFastVLine(x + 3 + (seed + i * 7) % 14, y + 3 + i * 5, 4, 0x3CA5);
      }
      if (t == 'f') {
        d.fillCircle(x + 6, y + 7, 2, TFT_WHITE);
        d.fillCircle(x + 14, y + 13, 2, TFT_MAGENTA);
      }
      if (t == 'p') drawPalm(d, x, y);
      break;
    case 'm':
      drawShrub(d, x, y);
      break;
    case ',':  // a tuft
      for (int i = 0; i < 3; ++i) {
        d.drawFastVLine(x + 5 + i * 4, y + 8 + (i & 1) * 3, 6, th.wallTop);
      }
      if (seed % 3 == 0) d.fillRect(x + 8, y + 5, 3, 3, TFT_YELLOW);
      break;
    case '#':
      drawWall(d, r, th, ty, x, y);
      break;
    case 'b':
    case 's':
      drawWall(d, r, th, ty, x, y);
      if (t == 'b' || (g.save.gear & GEAR_MAP)) {  // a plain crack
        d.drawLine(x + 6, y + 3, x + 11, y + 9, TFT_BLACK);
        d.drawLine(x + 11, y + 9, x + 8, y + 16, TFT_BLACK);
        d.drawLine(x + 11, y + 9, x + 16, y + 12, TFT_BLACK);
        d.drawLine(x + 7, y + 3, x + 12, y + 9, TFT_WHITE);
      } else {  // only the sharp-eyed will notice
        d.drawLine(x + 9, y + 9, x + 11, y + 12, TFT_BLACK);
      }
      break;
    case '=':  // the beanstalk bridge
      d.fillRect(x, y, TILE, TILE, 0x22B6);
      d.fillRect(x, y + 2, TILE, 16, 0x4CA4);
      for (int i = 1; i < TILE; i += 5) {
        d.drawFastVLine(x + i, y + 3, 14, 0x8E68);
      }
      break;
    case 'c':
      d.fillRect(x, y, TILE, TILE, 0x8C51);
      d.drawLine(x + 4, y + 1, x + 11, y + 9, TFT_BLACK);
      d.drawLine(x + 11, y + 9, x + 7, y + 18, TFT_BLACK);
      d.drawLine(x + 11, y + 9, x + 18, y + 13, TFT_BLACK);
      break;
    case 'g':
      for (int i = 2; i < TILE; i += 5) d.fillRect(x + i, y, 2, TILE, 0xC618);
      d.fillRect(x, y + 8, TILE, 3, 0x8410);
      break;
    case 'x':
      d.fillRect(x + 6, y + 12, 8, 6, 0x8410);
      d.fillCircle(x + 10, y + 8, 6, TFT_RED);
      d.fillCircle(x + 8, y + 6, 2, TFT_WHITE);
      break;
    case 'v':
    case 'h': {
      const uint16_t stem = t == 'v' ? 0x3809 : 0x6A20;
      const uint16_t tip = t == 'v' ? 0x99DF : TFT_RED;
      for (int i = 0; i < 3; ++i) {
        d.drawLine(x, y + 3 + i * 7, x + 19, y + 8 + i * 4, stem);
        d.drawLine(x + 2 + i * 6, y, x + 8 + i * 4, y + 19, stem);
        d.fillRect(x + 3 + i * 6, y + 4 + (i * 7) % 13, 3, 3, tip);
      }
      break;
    }
    case 'L':
      d.fillRect(x, y, TILE, TILE, 0x6A64);
      picture(d, art, P_LOCK, x + 10, y + 10, 12);
      break;
    case 'D':
      if (foesAlive(g)) {
        d.fillRect(x, y, TILE, TILE, 0x39E7);
        for (int i = 3; i < TILE; i += 6) d.fillRect(x + i, y, 2, TILE, 0x8C71);
      }
      break;
    case 'O':
      d.fillRect(x, y, TILE, TILE, 0x3A11);
      d.drawCircle(x + 10, y + 10, 8, TFT_YELLOW);
      picture(d, art, P_EGG, x + 10, y + 10, 10);
      break;
    case 'E':  // the dark mouth of a roost
      d.fillRect(x, y, TILE, TILE, TFT_BLACK);
      d.drawFastHLine(x, y, TILE, 0x8410);
      break;
    case '+':
      if (r.sign == 3 || r.sign == 1) {  // someone to talk to
        picture(d, art, r.sign == 3 ? P_FROG : P_MAGE, x + 10, y + 9, 20);
      } else {
        d.fillRect(x + 8, y + 10, 4, 9, 0x6A64);
        d.fillRect(x + 2, y + 3, 16, 9, 0xC4C8);
        d.drawFastHLine(x + 5, y + 6, 10, 0x6A64);
        d.drawFastHLine(x + 5, y + 8, 7, 0x6A64);
      }
      break;
    default:
      break;
  }
}

void drawRoom(TFT_eSPI& d, const Game& g, const GameAssetImage* art,
              uint8_t room, int ox, int oy) {
  for (int ty = 0; ty < ROWS; ++ty) {
    for (int tx = 0; tx < COLS; ++tx) {
      const int x = ox + tx * TILE, y = oy + ty * TILE;
      if (x <= -TILE || x >= W || y <= -TILE || y >= H) continue;
      drawTileAt(d, g, art, room, tx, ty, x, y);
    }
  }
}

void drawFalcon(TFT_eSPI& d, const Game& g, const GameAssetImage* art, int x,
                int y) {
  if (g.hurt > 0 && (g.hurt / 3) % 2 == 0) return;
  const uint8_t step = g.moving ? P_WALK0 + (g.frame / 3) % 4 : P_WALK0;
  picture(d, art, step, x, y - 4, 24, g.faceLeft);
  if (g.swing > 0) {  // the peck
    const int bx = x + DX[g.dir] * 14, by = y + DY[g.dir] * 14;
    d.fillTriangle(bx + DX[g.dir] * 6, by + DY[g.dir] * 6, bx - DY[g.dir] * 4,
                   by + DX[g.dir] * 4, bx + DY[g.dir] * 4, by - DX[g.dir] * 4,
                   has(g, BEAK) ? TFT_YELLOW : TFT_WHITE);
  }
}

void drawFoe(TFT_eSPI& d, const Game& g, const GameAssetImage* art,
             const Foe& f) {
  const int x = static_cast<int>(f.x), y = static_cast<int>(f.y) + HUD;
  const bool big = isBoss(f.kind);
  const bool white = f.flash > 5;
  const bool toRight = g.x > f.x;
  uint8_t which = P_RAT;
  int wide = big ? 42 : 22;
  bool flip = false;
  switch (f.kind) {
    case RAT:
    case RAT_KING:
      which = P_RAT;
      wide = big ? 48 : 22;
      flip = !toRight;
      break;
    case FROG:
    case FROG_QUEEN:
    case GLOOM_FROG:
      which = f.state == 1 ? P_FROG_LEAP
                           : (f.timer < 8 ? P_FROG_PUFFED : P_FROG);
      wide = big ? 40 : 20;
      break;
    case FOX:
    case DUKE_FOX:
    case THORN_TWIN:
      which = f.state == 1 ? P_FOX_POUNCE : P_FOX;
      wide = big ? 42 : 24;
      flip = toRight;
      break;
    case GORILLA:
    case SILVERBACK:
      which = P_GORILLA;
      break;
    case THROWER:
    case RED_BARON:
      which = P_RED_GORILLA;
      break;
    case RACCOON:
    case MAGICCOON:
      which = P_MAGE;
      wide = big ? 40 : 22;
      break;
    case COSMIC_OWL:
      which = (g.frame / 6) % 2 ? P_OWL_UP : P_OWL_DOWN;
      wide = 66;
      break;
    default:
      break;
  }
  picture(d, art, which, x, y - 2, wide, flip, white);
  if (f.kind == RAT_KING || f.kind == FROG_QUEEN) {  // a crown
    for (int i = -1; i <= 1; ++i) {
      d.fillTriangle(x + i * 7 - 4, y - 19, x + i * 7 + 4, y - 19, x + i * 7,
                     y - 27, TFT_YELLOW);
    }
  }
  if (f.stun > 10) {
    d.fillRect(x - 6 + (g.frame % 8), y - 14, 2, 2, TFT_YELLOW);
    d.fillRect(x + 6 - (g.frame % 8), y - 11, 2, 2, TFT_WHITE);
  }
}

void drawFeather(TFT_eSPI& d, int x, int y, uint8_t fill) {  // 0, 1 or 2
  const uint16_t empty = 0x4208;
  d.fillRoundRect(x, y, 7, 8, 3, fill == 2 ? TFT_RED : empty);
  if (fill == 1) d.fillRect(x, y + 1, 4, 6, TFT_RED);
  d.drawFastVLine(x + 3, y + 1, 8, TFT_WHITE);
}

void drawHud(TFT_eSPI& d, const Game& g, const GameAssetImage* art) {
  d.fillRect(0, 0, W, HUD, TFT_BLACK);
  // Feathers, in up to two rows of twelve.
  for (uint8_t i = 0; i < g.save.maxHp / 2 && i < 24; ++i) {
    const int left = g.hp - i * 2;
    drawFeather(d, 3 + (i % 12) * 8, 1 + (i / 12) * 10,
                left >= 2 ? 2 : left == 1 ? 1 : 0);
  }
  char line[24];
  picture(d, art, P_COIN, 110, 6, 9);
  snprintf(line, sizeof(line), "%u", g.save.coins);
  label(d, line, 117, 6, TFT_WHITE, 1, ML_DATUM);
  picture(d, art, P_EGG, 110, 15, 9);
  snprintf(line, sizeof(line), "%u/8", min<uint8_t>(eggCount(g), 8));
  label(d, line, 117, 15, TFT_YELLOW, 1, ML_DATUM);
  const uint8_t area = roomOf(g).area;
  if (keysIn(g, area) > 0) {
    picture(d, art, P_KEY, 146, 6, 13);
    snprintf(line, sizeof(line), "%u", g.save.keys[area]);
    label(d, line, 155, 6, TFT_WHITE, 1, ML_DATUM);
  }
  // A roost's compass: green once its egg is taken, red while it is not.
  const bool compass = isRoost(area) && takenIn(g, area, COMPASS);
  const bool egg = isRoost(area) && takenIn(g, area, EGG);
  if (compass) drawCompass(d, 160, 14, 5, egg ? TFT_GREEN : TFT_RED);
  if (g.save.hasJar) {
    d.fillRoundRect(142, 11, 8, 9, 2, 0x9E7F);
    d.fillRect(144, 14, 4, 4, 0xFB2C);
  }
  // The tools carried.
  int x = 171;
  if (has(g, BALL)) {
    if (has(g, STORM)) {
      d.drawCircle(x, 10, 6, TFT_CYAN);
      d.drawCircle(x + 2, 10, 3, TFT_WHITE);
    } else {
      picture(d, art, P_BALL, x, 10, 12);
    }
    x += 13;
  }
  if (has(g, BEAN)) { picture(d, art, P_BEAN, x, 10, 12); x += 13; }
  if (has(g, DIVE)) {
    d.fillTriangle(x - 5, 5, x + 5, 5, x, 16, TFT_ORANGE);
    x += 13;
  }
  if (has(g, WATCH)) {
    picture(d, art, P_WATCH, x, 10, 12);
    if (g.watchRest > 0) d.drawFastHLine(x - 6, 18, g.watchRest / 30, TFT_CYAN);
    x += 13;
  }
  if (g.save.gear & GEAR_WAND) drawWand(d, x, 10);
  if (g.save.bombs > 0) {
    drawBomb(d, 235, 10, false);
    snprintf(line, sizeof(line), "%u", g.save.bombs);
    label(d, line, 243, 11, TFT_WHITE, 1, ML_DATUM);
  }
  if (g.save.gear & GEAR_BOX) {  // greyed while it is out on the water
    const uint16_t wood = g.boxAt < 0 ? 0xC3A7 : TFT_DARKGREY;
    d.fillRect(259, 5, 11, 11, wood);
    d.drawLine(259, 5, 269, 15, TFT_BLACK);
    d.drawLine(269, 5, 259, 15, TFT_BLACK);
  }
  // A map of the rooms seen in this area.
  const RoomData& here = roomOf(g);
  const int cellW = area == 0 ? 7 : 6, cellH = area == 0 ? 4 : 3;
  const bool chart = area == 0 && (g.save.gear & GEAR_CHART);
  for (uint16_t i = 0; i < ROOM_COUNT; ++i) {
    const RoomData& r = ROOMS[i];
    if (r.area != area) continue;
    // The compasses show what they mark whether or not it has been seen.
    const bool boss = compass && r.pickup == EGG;
    const bool mouth = chart && r.entrance != 0;
    if (!boss && !mouth && !getBit(g.save.visited, i)) continue;
    uint16_t color = r.entrance ? TFT_RED : TFT_DARKGREY;
    if (mouth && takenIn(g, r.entrance, EGG)) color = TFT_GREEN;
    if (boss) {
      color = egg ? TFT_GREEN : g.frame / 8 % 2 ? TFT_RED : TFT_WHITE;
    }
    if (i == g.room) color = TFT_YELLOW;
    d.fillRect(W - 46 + r.gx * cellW, 0 + r.gy * cellH + (here.area ? 1 : 0),
               cellW - 1, cellH - 1, color);
  }
}

void drawBox(TFT_eSPI& d, int y, int tall) {
  d.fillRoundRect(16, y, W - 32, tall, 6, TFT_BLACK);
  d.drawRoundRect(16, y, W - 32, tall, 6, TFT_YELLOW);
}

// The words of a sign or neighbor the falcon stands beside.
void drawSign(TFT_eSPI& d, const Game& g) {
  const RoomData& r = roomOf(g);
  if (r.sign == 0 || fabsf(g.x - 5.5f * TILE) > 24 ||
      fabsf(g.y - 3.5f * TILE) > 24) {
    return;
  }
  drawBox(d, H - 50, 44);
  const char* text = nest::SIGNS[r.sign];
  char line[56];
  int y = H - 42;
  while (*text != '\0') {
    const size_t n = strcspn(text, "\n");
    snprintf(line, sizeof(line), "%.*s", static_cast<int>(n), text);
    label(d, line, W / 2, y, TFT_WHITE);
    y += 12;
    text += n + (text[n] == '\n');
  }
}

void drawPlay(TFT_eSPI& d, const Game& g, const GameAssetImage* art) {
  const RoomData& r = roomOf(g);
  drawRoom(d, g, art, g.room, 0, HUD);

  const uint8_t what = pickupHere(g);
  if (what != NOTHING) {
    const int x = r.spotX * TILE + 10;
    const int y = r.spotY * TILE + 10 + HUD + (g.frame / 8 % 2);
    switch (what) {
      case KEY: picture(d, art, P_KEY, x, y, 18); break;
      case COINS: picture(d, art, P_COIN, x, y, 16); break;
      case EGG: picture(d, art, P_EGG, x, y, 18); break;
      case FEATHER: drawFeather(d, x - 3, y - 4, 2); break;
      case POUCH: drawBomb(d, x, y, false); break;
      case BOTTLE:
        d.fillRect(x - 2, y - 8, 4, 5, 0x9E7F);
        d.fillRect(x - 2, y - 10, 4, 2, 0x6A64);
        d.fillRoundRect(x - 5, y - 4, 10, 12, 3, 0x9E7F);
        d.fillRect(x - 3, y - 1, 6, 6, 0xF7BB);
        break;
      case COMPASS: drawCompass(d, x, y, 8, TFT_RED); break;
      case TROVE:  // a chest
        d.fillRect(x - 8, y - 4, 16, 11, 0xA3C6);
        d.fillRect(x - 8, y - 4, 16, 4, 0x6A64);
        d.fillRect(x - 2, y - 1, 4, 4, TFT_YELLOW);
        break;
      case SATCHEL:
        d.fillRoundRect(x - 7, y - 5, 14, 12, 4, 0x9BC9);
        d.drawFastHLine(x - 7, y - 1, 14, TFT_BLACK);
        d.fillRect(x - 2, y - 2, 4, 3, TFT_YELLOW);
        break;
      case HOARD:
        picture(d, art, P_COIN, x - 5, y + 2, 12);
        picture(d, art, P_COIN, x + 5, y + 2, 12);
        picture(d, art, P_COIN, x, y - 4, 12);
        break;
      case TOOL: {
        d.drawCircle(x, y, 10, TFT_WHITE);
        const uint8_t face = r.area == BALL ? P_BALL
                             : r.area == BEAN ? P_BEAN
                             : r.area == WATCH ? P_WATCH
                                               : P_EGG;
        picture(d, art, face, x, y, 14);
        break;
      }
      default: break;
    }
  }
  for (const Drop& drop : g.drops) {
    if (drop.kind == 0 || (drop.life < 60 && drop.life / 4 % 2)) continue;
    const int x = static_cast<int>(drop.x), y = static_cast<int>(drop.y) + HUD;
    if (drop.kind == 1) {
      d.fillCircle(x - 3, y, 3, 0xFB2C);
      d.fillCircle(x + 1, y - 2, 3, 0xFB2C);
      d.fillCircle(x + 4, y + 1, 3, 0xFB2C);
    } else if (drop.kind == 3) {
      drawBomb(d, x, y, false);
    } else {
      picture(d, art, P_COIN, x, y, 11);
    }
  }
  if (g.fuse > 0) {
    drawBomb(d, static_cast<int>(g.bombX), static_cast<int>(g.bombY) + HUD,
             g.fuse / 3 % 2 == 0);
  }
  for (const Foe& f : g.foes) {
    if (f.kind != 0) drawFoe(d, g, art, f);
  }
  drawFalcon(d, g, art, static_cast<int>(g.x), static_cast<int>(g.y) + HUD);
  if (g.stuck > 0) {  // held in ice
    const int x = static_cast<int>(g.x), y = static_cast<int>(g.y) + HUD;
    d.drawRoundRect(x - 13, y - 17, 26, 28, 4, TFT_CYAN);
    d.drawLine(x - 9, y - 13, x - 3, y - 15, TFT_WHITE);
    d.drawLine(x + 8, y + 2, x + 10, y + 7, TFT_WHITE);
  }
  if (g.prize > 0) {
    picture(d, art, P_INFINITY, static_cast<int>(g.prizeX),
            static_cast<int>(g.prizeY) + HUD - (PRIZE_FRAMES - g.prize) / 2,
            18);
  }
  if (g.flashBang > 0) {
    const int x = static_cast<int>(g.bombX), y = static_cast<int>(g.bombY) + HUD;
    const int reach = (8 - g.flashBang) * 5;
    d.fillCircle(x, y, reach, TFT_ORANGE);
    d.fillCircle(x, y, reach / 2, TFT_YELLOW);
  }
  for (const Shot& s : g.shots) {
    if (!s.live) continue;
    const int x = static_cast<int>(s.x), y = static_cast<int>(s.y) + HUD;
    if (s.type == BALL_SHOT) {
      picture(d, art, P_BALL, x, y, 10);
    } else if (s.type == GUST) {
      d.drawCircle(x, y, 7, TFT_CYAN);
      d.drawCircle(x, y, 4, TFT_WHITE);
    } else if (s.type == SPELL) {
      d.fillCircle(x, y, 4, TFT_CYAN);
      d.drawCircle(x, y, 5, TFT_MAGENTA);
    } else if (s.type == ROCK) {
      d.fillCircle(x, y, 4, 0x8C51);
      d.drawCircle(x, y, 4, TFT_BLACK);
    } else {
      d.fillCircle(x, y, 4, TFT_MAGENTA);
      d.fillCircle(x, y, 2, TFT_WHITE);
    }
  }
  if (r.dark) {  // only what is near can be seen
    const int cx = static_cast<int>(g.x), cy = static_cast<int>(g.y) + HUD;
    const int reach = has(g, LANTERN) ? 110 : 42;
    for (int y = HUD; y < H; ++y) {
      const int dy = y - cy;
      const int half = abs(dy) >= reach
                           ? 0
                           : static_cast<int>(sqrtf(reach * reach - dy * dy));
      if (half == 0) {
        d.drawFastHLine(0, y, W, TFT_BLACK);
        continue;
      }
      if (cx - half > 0) d.drawFastHLine(0, y, cx - half, TFT_BLACK);
      if (cx + half < W) d.drawFastHLine(cx + half, y, W - cx - half, TFT_BLACK);
    }
  }
  drawHud(d, g, art);
  if (g.mode == Mode::Shop || g.mode == Mode::Chart) return;
  if (g.messageTime > 0 && g.message != nullptr) {
    drawBox(d, HUD + 4, 18);
    label(d, g.message, W / 2, HUD + 13, TFT_WHITE);
  }
  drawSign(d, g);
}

void drawShop(TFT_eSPI& d, const Game& g, const GameAssetImage* art) {
  drawBox(d, HUD + 24, H - HUD - 28);
  picture(d, art, P_FROG, 40, HUD + 40, 24);
  label(d, "FROG TRADER", W / 2, HUD + 38, TFT_YELLOW, 2);
  char line[24];
  for (uint8_t i = 0; i < WARES; ++i) {
    const int y = HUD + 62 + i * 18;
    const char* gone = soldOut(g, i);
    if (i == g.pick) d.fillRoundRect(24, y - 8, W - 48, 17, 3, 0x2B24);
    const uint16_t color = gone != nullptr ? TFT_DARKGREY : TFT_WHITE;
    label(d, WARE_INFO[i].name, 34, y, color, 1, ML_DATUM);
    if (gone != nullptr) {
      snprintf(line, sizeof(line), "%s", gone);
    } else {
      snprintf(line, sizeof(line), "%u coins", WARE_INFO[i].price);
    }
    label(d, line, W - 34, y, color, 1, MR_DATUM);
  }
  label(d, g.messageTime > 0 ? g.message : WARE_INFO[g.pick].about, W / 2,
        H - 30, TFT_CYAN);
  label(d, "3 up   2 down   4 buy   1 leave", W / 2, H - 14, TFT_LIGHTGREY);
}

// The world compass: which roosts' eggs are home, and where each roost is.
void drawChart(TFT_eSPI& d, const Game& g, const GameAssetImage* art) {
  drawBox(d, 8, H - 16);
  label(d, "WORLD COMPASS", W / 2, 24, TFT_YELLOW, 2);
  char line[32];
  for (uint8_t n = 1; n <= ROOSTS; ++n) {
    const int y = 28 + n * 18;
    const bool home = takenIn(g, n, EGG);
    snprintf(line, sizeof(line), "%u %s", n, nest::ROOST_NAMES[n - 1]);
    label(d, line, 28, y, home ? TFT_GREEN : TFT_WHITE, 1, ML_DATUM);
    if (home) {
      picture(d, art, P_EGG, 160, y, 13);
    } else {
      label(d, n == ROOSTS && eggCount(g) < 8 ? "sealed" : "missing", 160, y,
            TFT_RED);
    }
  }
  constexpr int LEFT_EDGE = 196, TOP = 52, CELL = 17;
  for (uint16_t i = 0; i < ROOM_COUNT; ++i) {
    const RoomData& r = ROOMS[i];
    if (r.area != 0) continue;
    const int x = LEFT_EDGE + r.gx * CELL, y = TOP + r.gy * CELL;
    uint16_t color = getBit(g.save.visited, i) ? 0x52AA : 0x2104;
    if (r.entrance) color = takenIn(g, r.entrance, EGG) ? 0x0540 : 0xA000;
    d.fillRect(x, y, CELL - 2, CELL - 2, color);
    if (r.entrance) {
      snprintf(line, sizeof(line), "%u", r.entrance);
      label(d, line, x + 8, y + 8, TFT_WHITE);
    }
    if (i == g.room) d.drawRect(x - 1, y - 1, CELL, CELL, TFT_YELLOW);
  }
  if (g.save.gear & GEAR_EGG_MAP) {  // where Infinity eggs still hide
    for (size_t i = 0; i < sizeof(nest::HIDDEN) / sizeof(nest::HIDDEN[0]);
         ++i) {
      if (g.save.eggsFound >> i & 1) continue;
      const RoomData& h = ROOMS[nest::HIDDEN[i].room];
      for (uint16_t k = 0; k < ROOM_COUNT; ++k) {
        const RoomData& r = ROOMS[k];
        // An egg in a roost is shown on the screen with its door.
        if (r.area != 0 ||
            (h.area == 0 ? k != nest::HIDDEN[i].room : r.entrance != h.area)) {
          continue;
        }
        picture(d, art, P_INFINITY, LEFT_EDGE + r.gx * CELL + 12,
                TOP + r.gy * CELL + 4, 9);
      }
      if (h.area != 0) picture(d, art, P_INFINITY, 130, 28 + h.area * 18, 11);
    }
    label(d, "Little eggs: Infinity eggs", LEFT_EDGE + 50, TOP + 5 * CELL + 28,
          TFT_CYAN);
  }
  snprintf(line, sizeof(line), "%u of 8 eggs home",
           min<uint8_t>(eggCount(g), 8));
  label(d, line, LEFT_EDGE + 50, TOP + 5 * CELL + 14, TFT_WHITE);
  snprintf(line, sizeof(line), "Infinity eggs found: %u", infinityCount(g));
  label(d, line, 100, H - 34, TFT_CYAN);
  label(d, "Any button to close", W / 2, H - 20, TFT_LIGHTGREY);
}

void drawTitle(TFT_eSPI& d, const Game& g, const GameAssetImage* art) {
  d.fillScreen(0x1109);
  for (int i = 0; i < 40; ++i) {  // stars
    d.drawPixel((i * 97) % W, (i * 53) % 120, TFT_WHITE);
  }
  d.fillRect(0, 186, W, 54, 0x2B24);
  // The nest, woven of sticks, with the eggs won so far.
  for (int i = 0; i < 26; ++i) {
    d.drawLine(96 + i * 5, 178 + (i % 3) * 5, 120 + i * 4, 196 - (i % 4) * 4,
               i % 2 ? 0xA3C6 : 0x7AC4);
  }
  for (uint8_t i = 0; i < min<uint8_t>(eggCount(g), 8); ++i) {
    picture(d, art, P_EGG, 116 + i * 13, 180, 13);
  }
  picture(d, art, P_WALK0, 60, 168, 56);
  picture(d, art, (g.titleTime / 8) % 2 ? P_OWL_UP : P_OWL_DOWN, 266,
          100 + static_cast<int>(sinf(g.titleTime / 14.0f) * 6), 68);
  label(d, "NEST QUEST", W / 2 + 2, 34, TFT_BLACK, 4);
  label(d, "NEST QUEST", W / 2, 32, TFT_YELLOW, 4);
  label(d, "Eight golden eggs. One thieving owl.", W / 2, 60, TFT_WHITE);
  label(d, "1 left   2 down   3 up   4 right", W / 2, 84, TFT_LIGHTGREY);
  label(d, "Face a foe to peck it", W / 2, 96, TFT_LIGHTGREY);
  label(d, "Double-tap to use a tool", W / 2, 108, TFT_LIGHTGREY);
  label(d, "Hold still 3s to exit", W / 2, 120, TFT_LIGHTGREY);
  char line[48];
  if (g.hasSave) {
    snprintf(line, sizeof(line), "File %u: %u eggs, %u Infinity", g.slot + 1,
             min<uint8_t>(eggCount(g), 8), infinityCount(g));
  } else {
    snprintf(line, sizeof(line), "File %u: empty", g.slot + 1);
  }
  label(d, line, W / 2, 138, TFT_CYAN);
  label(d, g.hasSave ? "3: continue" : "3: begin", W / 2, 210, TFT_WHITE, 2);
  label(d, g.hasSave ? "2: other file   Hold 1: new game" : "2: other file",
        W / 2, 231, TFT_LIGHTGREY);
}

void drawScene(TFT_eSPI& d, const Game& g, const GameAssetImage* art,
               uint32_t heldMs) {
  switch (g.mode) {
    case Mode::Title:
      drawTitle(d, g, art);
      break;
    case Mode::Slide: {
      const int t = g.slide + 1;  // of 8
      const int sx = DX[g.slideDir] * W * t / 8;
      const int sy = DY[g.slideDir] * ROOM_H * t / 8;
      drawRoom(d, g, art, g.slideFrom, -sx, HUD - sy);
      drawRoom(d, g, art, g.room, DX[g.slideDir] * W - sx,
               HUD + DY[g.slideDir] * ROOM_H - sy);
      drawHud(d, g, art);
      break;
    }
    case Mode::Play:
      drawPlay(d, g, art);
      break;
    case Mode::Shop:
      drawPlay(d, g, art);
      drawShop(d, g, art);
      break;
    case Mode::Chart:
      drawPlay(d, g, art);
      drawChart(d, g, art);
      break;
    case Mode::Fallen:
      drawPlay(d, g, art);
      drawBox(d, 90, 60);
      label(d, "Down you go!", W / 2, 110, TFT_YELLOW, 2);
      label(d, "3: get back up (half your coins kept)", W / 2, 134, TFT_WHITE);
      break;
    case Mode::Won:
      drawTitle(d, g, art);
      drawBox(d, 70, 96);
      label(d, "THE EGGS ARE HOME!", W / 2, 90, TFT_YELLOW, 2);
      label(d, "The Cosmic Owl flies off empty-clawed,", W / 2, 114, TFT_WHITE);
      label(d, "and all nine roosts sing for the falcon.", W / 2, 126,
            TFT_WHITE);
      label(d, "3: back to the sky", W / 2, 150, TFT_LIGHTGREY);
      break;
  }
  if (heldMs >= EXIT_SHOW_MS) {
    d.fillRoundRect(20, 24, W - 40, 22, 4, TFT_BLACK);
    d.drawRoundRect(20, 24, W - 40, 22, 4, TFT_WHITE);
    d.fillRect(24, 38, (W - 48) * min(heldMs, EXIT_HOLD_MS) / EXIT_HOLD_MS, 4,
               TFT_YELLOW);
    label(d, "Keep holding to exit", W / 2, 31, TFT_WHITE);
  }
}
}  // namespace

void runNestQuest(TFT_eSPI& display) {
  waitForButtonRelease();

  // The frame buffer first, while the memory is still in one piece. If the
  // whole screen does not fit, draw it in bands.
  TFT_eSprite frame(&display);
  frame.setColorDepth(8);
  int16_t bandRows = H;
  if (frame.createSprite(W, bandRows) == nullptr) {
    bandRows = 80;
    frame.createSprite(W, bandRows);
  }

  // A missing picture is drawn as a plain disc.
  GameAssetImage art[PICTURES];
  for (uint8_t i = 0; i < PICTURES; ++i) {
    char path[40];
    snprintf(path, sizeof(path), "super/%s.rgb565", PICTURE_FILES[i]);
    loadGameAssetImage(path, "rgb565", art[i]);
  }

  const std::unique_ptr<Game> game(new Game);
  Game& g = *game;
  {
    Preferences preferences;
    preferences.begin("nestquest", true);
    g.slot = preferences.getUChar("slot", 0) % FILES;
    preferences.end();
  }
  readSave(g);
  g.room = g.save.room;
  Music music;
  music.begin();
  music.loop(TITLE_TUNE);

  uint32_t lastFrame = 0;
  uint32_t stillSince = 0;  // a button held with nothing moving
  uint32_t heldMs = 0;
  Button lastTap = Button::None;
  uint32_t lastTapAt = 0;
  Button titleDown = Button::None;
  uint32_t titleDownAt = 0;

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
    ++g.frame;
    ++g.titleTime;

    bool tool = false;
    if (pressed != Button::None) {
      tool = pressed == lastTap && lastFrame - lastTapAt < DOUBLE_TAP_MS;
      lastTap = tool ? Button::None : pressed;
      lastTapAt = lastFrame;
    }

    const float wasX = g.x, wasY = g.y;
    const uint8_t wasRoom = g.room;
    switch (g.mode) {
      case Mode::Title:
        if (pressed == Button::Button3) {
          startPlaying(g, music);
        } else if (pressed == Button::Button2) {
          g.slot = (g.slot + 1) % FILES;
          Preferences preferences;
          preferences.begin("nestquest", false);
          preferences.putUChar("slot", g.slot);
          preferences.end();
          readSave(g);
          g.room = g.save.room;
          music.blip(600);
        } else if (g.hasSave && held == Button::Button1) {
          if (titleDown != held) {
            titleDown = held;
            titleDownAt = lastFrame;
          } else if (lastFrame - titleDownAt > 1500) {
            newSave(g.save);
            writeSave(g);
            startPlaying(g, music);
          }
        } else {
          titleDown = Button::None;
        }
        break;
      case Mode::Play:
        if (g.messageTime > 0) --g.messageTime;
        stepPlay(g, held, tool, music);
        break;
      case Mode::Slide:
        if (++g.slide >= 7) g.mode = Mode::Play;
        break;
      case Mode::Fallen:
        if (pressed == Button::Button3) startPlaying(g, music);
        break;
      case Mode::Won:
        if (pressed == Button::Button3) startPlaying(g, music);
        break;
      case Mode::Chart:
        if (pressed != Button::None && g.titleTime > 15) {
          g.mode = Mode::Play;
          g.waitRelease = true;
        }
        break;
      case Mode::Shop:
        if (g.messageTime > 0) --g.messageTime;
        stepShop(g, pressed, music);
        break;
    }

    // Holding a button while something happens is just playing.
    const bool still = held != Button::None && g.stuck == 0 &&
                       g.room == wasRoom &&
                       fabsf(g.x - wasX) < 0.1f && fabsf(g.y - wasY) < 0.1f;
    // On the title, button 1 held starts over instead.
    if (still && !(g.mode == Mode::Title && held == Button::Button1)) {
      if (stillSince == 0) stillSince = lastFrame;
      heldMs = lastFrame - stillSince;
      if (heldMs >= EXIT_HOLD_MS) break;
    } else {
      stillSince = 0;
      heldMs = 0;
    }

    music.step();

    if (!frame.created()) {
      drawScene(display, g, art, heldMs);
    } else if (bandRows >= H) {
      drawScene(frame, g, art, heldMs);
      frame.pushSprite(0, 0);
    } else {
      for (int16_t top = 0; top < H; top += bandRows) {
        frame.resetViewport();
        frame.setViewport(0, -top, W, H, true);
        drawScene(frame, g, art, heldMs);
        frame.resetViewport();
        frame.pushSprite(0, top);
      }
    }
  }

  // Keep where the player had got to.
  if (g.mode != Mode::Title) writeSave(g);
  music.end();
  frame.deleteSprite();
  for (GameAssetImage& a : art) a.release();
  waitForButtonRelease();
}

void drawNestQuestIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  const int16_t left = x + 8;
  d.fillRect(left, y, 80, 58, 0x1109);  // night sky
  for (int i = 0; i < 12; ++i) {
    d.drawPixel(left + (i * 37) % 80, y + (i * 23) % 58, TFT_WHITE);
  }
  // The falcon, with the eight golden eggs in a ring about it.
  const int16_t cx = left + 40, cy = y + 29;
  GameAssetImage art[2];
  loadGameAssetImage("super/walk0.rgb565", "rgb565", art[0]);
  loadGameAssetImage("super/gold_egg.rgb565", "rgb565", art[1]);
  for (int i = 0; i < 8; ++i) {
    const float turn = i * 6.2832f / 8;
    picture(d, art, 1, cx + lroundf(sinf(turn) * 30),
            cy - lroundf(cosf(turn) * 22), 13);
  }
  picture(d, art, 0, cx, cy, 30);
  for (GameAssetImage& a : art) a.release();
}
