#include "super_flashy_birds.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cmath>
#include <cstdlib>

#include "audio/audio_helper.h"
#include "game_assets.h"
#include "input/button_input.h"
#include "super_flashy_art.h"
#include "super_flashy_levels.h"

// Controls (one resistor-ladder ADC, so only one button reads at a time):
//   BTN1 left, BTN4 right, BTN3 jump, BTN2 duck (fast-fall in the air).
//   Double-press BTN1/BTN4 and keep holding it to run, or just keep holding
//   it for a second.
//   Hold BTN3 for 3 seconds to quit to level select.
//   Hold BTN2 for 3 seconds to pause and see how to play.
//   Carrying a box or ball: hold BTN2 briefly and let go to throw it, or for a
//   long time and let go to set it down.
// Because buttons cannot be held together, horizontal speed carries through a
// jump: releasing a direction keeps the speed for MOMENTUM_GRACE_MS (long enough
// to reach the jump button), and BTN1/BTN4 steer in the air.
namespace {
constexpr int16_t SCALE = 1;  // art pixels -> screen pixels (tiles match the 16 px boxes)
constexpr int16_t TILE = 16 * SCALE;
// The bird is drawn at its native art resolution (1:1) so it stays crisp and
// is one tile tall; the ground tiles use SCALE.
constexpr int16_t BIRD_SCALE = 1;
// Walk/idle frames are 32x32 art; the body (hitbox) is the 16 px in the middle.
constexpr int16_t PLAYER_W = 16 * BIRD_SCALE;
constexpr int16_t PLAYER_H = 32 * BIRD_SCALE;
constexpr int16_t DUCK_H = 16 * BIRD_SCALE;  // crouched: exactly one block tall
constexpr int16_t FRAME_ART = 32 * BIRD_SCALE;
// Walk animation advances at a fixed rate per game tick (30 ms): a whole
// number of ticks per frame keeps every frame on screen equally long.
constexpr float WALK_FRAMES_PER_TICK = 1.0f / 3.0f;  // 90 ms per frame
constexpr float RUN_FRAMES_PER_TICK = 1.0f / 2.0f;   // 60 ms per frame
constexpr int WALK_FRAME_COUNT = 8;
constexpr int16_t BIRD_SINK = 0;  // flat 2D: feet stand right on the surface
constexpr int16_t MAX_ROWS = LEVEL_MAX_ROWS;  // tallest level, in tiles

// ---- Levels -----------------------------------------------------------------
// Levels are drawn as text maps in levels/*.txt (see levels/README.md);
// tools/build_levels.py turns them into include/super_flashy_levels.h, which
// defines `Level` and the LEVELS table. PlatformIO runs it before each build.
static_assert(TILE == 16, "levels/*.txt maps assume 16 px tiles");
// Extra room for what MagiCcoon blasts turn bricks into, of each sort.
constexpr uint8_t BLAST_SPARES = 6;
constexpr uint8_t MAX_GORILLAS = LEVEL_MAX_GORILLAS + BLAST_SPARES;
constexpr uint16_t BOX_MAX = LEVEL_MAX_BOXES;
// The slots after the boxes hold the nests.
constexpr uint16_t BOX_SLOTS = BOX_MAX + LEVEL_MAX_NESTS;
// Only boxes that give something out need room for an egg, rat or bean.
// The spare slots after those are for eggs a blast makes out of plain bricks.
constexpr uint16_t SPECIAL_SLOTS = LEVEL_MAX_SPECIALS + BLAST_SPARES;
constexpr uint8_t FOX_MAX = LEVEL_MAX_FOXES + BLAST_SPARES;
// Spares for the ones the cosmic owl drops.
constexpr uint8_t FROG_MAX = LEVEL_MAX_FROGS + 3;
constexpr uint8_t MAGE_MAX = LEVEL_MAX_MAGES + 2;

const Level* level = &LEVELS[0];

int16_t worldW() { return level->tiles * TILE; }

constexpr uint16_t SKY = 0x5DFF;

constexpr uint32_t FRAME_MS = 30;
constexpr uint8_t MAX_SKIPPED = 2;    // ticks in a row without drawing
constexpr uint32_t MAX_CATCH_UP = 4;  // ticks owed before they are dropped
constexpr uint32_t DOUBLE_PRESS_MS = 750;
constexpr uint32_t RUN_HOLD_MS = 1000;  // holding a direction starts a run
constexpr uint32_t MOMENTUM_GRACE_MS = 350;
constexpr uint32_t JUMP_BUFFER_MS = 120;
constexpr float CROUCH_SPEED = 2.4f;  // walk while crouched
constexpr float STOMP_BOUNCE = -8.0f;
// Jump pressed as the bird lands on an enemy: it goes as high as a normal jump
// taken from one block above the enemy's feet.
constexpr uint32_t STOMP_BOOST_MS = 250;  // how late the press may come
// How far below an enemy's head the feet may have been and still stomp it.
constexpr float STOMP_REACH = 10.0f;
constexpr float PUSH_SPEED = 7.0f;  // knockback speed when a gorilla bumps the bird
constexpr uint32_t EXIT_HOLD_MS = 3000;
constexpr uint32_t EXIT_SHOW_MS = 1500;

constexpr float GRAVITY = 0.7f;
constexpr float JUMP_VELOCITY = -11.1f;  // full jump peaks about 82 px up
constexpr float JUMP_CUT_VELOCITY = -4.0f;  // released jump button early
constexpr float MAX_FALL = 14.0f;
constexpr float GLIDE_GRAVITY_FACTOR = 0.5f / 3.0f;  // pressing jump again midair
constexpr float GLIDE_MAX_FALL_FACTOR = 0.5f / 3.0f;
constexpr float GLIDE_SPEED_FACTOR = 1.5f;  // horizontal speed while gliding
constexpr float WALK_SPEED = 2.5f;
constexpr float RUN_SPEED = 4.5f;
constexpr float ACCEL = 0.5f;
constexpr float GROUND_FRICTION = 0.45f;
constexpr float AIR_ACCEL = 0.25f;
// Walking off the end of the ground: the edge tile's slope is not solid.
constexpr int16_t EDGE_INSET = 8 * SCALE;
constexpr int16_t FALL_RESET_DEPTH = 120;

// Gorillas: red ones always walk toward the player; normal ones patrol back
// and forth a few blocks around their start. Both occasionally hop a little.
constexpr int16_t GORILLA_W = 23;
constexpr int16_t GORILLA_H = 20;
constexpr int16_t GORILLA_SINK = 0;
// What has to fit when it drops: a block, less than it is drawn.
constexpr int16_t GORILLA_BODY = 16;
constexpr float GORILLA_INSET = (GORILLA_W - GORILLA_BODY) / 2.0f;
constexpr int16_t PATROL_RANGE = 6 * TILE;  // blocks each way from home
constexpr float PATROL_SPEED = 1.1f;
constexpr float CHASE_SPEED = 1.6f;
constexpr int GORILLA_HOP_ONE_IN = 60;  // per tick (~2 s on average)
constexpr float GORILLA_HOP_VELOCITY = -4.2f;  // small hop, about 12 px high

struct Player {
  float x;   // world x of the left side
  float y;   // world y of the feet
  float vx;
  float vy;
  bool onGround;
  bool facingRight;
  bool ducking;
  bool running;
  float stride;  // distance walked, drives the walk animation
};

struct Gorilla {
  float x;  // world x of the left side
  float y;  // world y of the feet
  float vy;
  float homeX;
  int8_t dir;  // patrol direction (normal gorillas)
  bool red;
  bool alive;
  float groundY;  // surface the gorilla walks on
  int16_t homeRow;  // the row it stands in; it stays on ground of this level
  uint8_t stun;     // ticks left stunned by a thrown box
  float knockVx;    // slide from that hit
  uint8_t carrier;  // 1 + the gorilla it stands on; 0 = none
  float rideDx;     // where it sits on that one's head
  bool falling;     // knocked or dropped off a stack
};

// Feet y of something standing in map row `row` (on the ground below it).
int16_t spawnY(int16_t row, int16_t screenH) { return screenH - row * TILE; }

int16_t columnAt(float worldX) {
  return static_cast<int16_t>(floorf(worldX / TILE));
}

// Chained wood that a key has opened, per column of the map: gone for good.
uint32_t gOpened[LEVEL_MAX_LOCK_COLS];

bool openedTile(int16_t col, int16_t row) {
  return col < LEVEL_MAX_LOCK_COLS && ((gOpened[col] >> row) & 1u);
}

bool solidTile(int16_t col, int16_t row) {
  if (col < 0 || col >= level->tiles || row < 0 || row >= 32) return false;
  return ((level->solid[col] >> row) & 1u) && !openedTile(col, row);
}

// ---- Wood, chains and locks -------------------------------------------------
// Wood is solid ground, and chains lie on it. A lock is a block of its own
// beside chained wood; a key opens it, and it and the chained wood joined to it
// disappear.
bool lockLayer(const uint32_t* mask, int16_t col, int16_t row) {
  if (mask == nullptr) return false;  // a map without any
  if (col < 0 || col >= level->tiles || row < 0 || row >= 32) return false;
  return ((mask[col] >> row) & 1u) && !openedTile(col, row);
}

bool woodTile(int16_t col, int16_t row) {
  return lockLayer(level->wood, col, row);
}

bool chainTile(int16_t col, int16_t row) {
  return lockLayer(level->chains, col, row);
}

bool lockTile(int16_t col, int16_t row) {
  return lockLayer(level->locks, col, row);
}

// ---- Direction blocks -------------------------------------------------------
// One-way tiles: they stop the bird only when it moves against their arrow (a
// right block stops leftward movement, an up block stops falling) and let it
// through the other three ways. To enemies they are ordinary tiles. The order
// matches the masks in Level::arrows.
enum ArrowDir : int8_t {
  ARROW_NONE = -1,
  ARROW_RIGHT,
  ARROW_LEFT,
  ARROW_UP,
  ARROW_DOWN
};

int8_t arrowAt(int16_t col, int16_t row) {
  if (col < 0 || col >= level->tiles || row < 0 || row >= 32) return ARROW_NONE;
  for (int8_t dir = ARROW_RIGHT; dir <= ARROW_DOWN; ++dir) {
    if ((level->arrows[col][dir] >> row) & 1u) return dir;
  }
  return ARROW_NONE;
}

// Yellow grass: collides like an up block, and a crouching bird drops through.
bool yellowTile(int16_t col, int16_t row) {
  if (col < 0 || col >= level->tiles || row < 0 || row >= 32) return false;
  return (level->yellow[col] >> row) & 1u;
}

// A solid tile that is not a direction block.
bool plainTile(int16_t col, int16_t row) {
  return solidTile(col, row) && arrowAt(col, row) == ARROW_NONE;
}

// True if the tile stops a bird that is moving in direction `moving`.
bool blocksBird(int16_t col, int16_t row, ArrowDir moving) {
  if (!solidTile(col, row)) return false;
  const int8_t arrow = arrowAt(col, row);
  if (arrow == ARROW_NONE) return true;
  constexpr ArrowDir OPPOSITE[] = {ARROW_LEFT, ARROW_RIGHT, ARROW_DOWN,
                                   ARROW_UP};
  return moving == OPPOSITE[arrow];
}

// True if the tile stops the head of a rising bird.
bool blocksJump(int16_t col, int16_t row) {
  return blocksBird(col, row, ARROW_UP);
}

// ---- Boxes, eggs and rats ---------------------------------------------------
// Boxes are half a tile (16 px) and float freely, so they use rectangle
// collision instead of the tile grid. Plain boxes break when the bird bumps
// them from below. Mystery boxes stay, darken and push an egg out of the top.
// Eggs: red refills the hearts, blue makes the bird faster for a while and
// green gives an extra life; now and then one is
// rotten: it hops and cracks open when the bird gets close, and a rat comes
// out that chases the bird and bites.
// Bean is a mystery box that holds a magic bean instead of an egg. Coin is a
// brick that gives up one coin, then darkens and stays instead of breaking.
// Hidden is a coin brick nobody can see: it counts as broken, so nothing
// touches or draws it, until the bird's head hits it from below. Then it
// gives its coin at once and stays as a used coin brick.
enum class BoxKind : uint8_t { Plain, Mystery, Bean, Nest, Coin, Hidden };

constexpr int16_t BOX_SIZE = TILE;  // boxes are exactly one tile

struct Box {
  int16_t x;  // world x of the left side
  int16_t y;  // top edge (screen y)
  int16_t w;
  int16_t h;
  BoxKind kind;
  bool broken;
  bool used;  // mystery box already opened
  uint8_t bump;  // little hop animation after a hit
  uint16_t slot;  // its place in eggs / beans (not used by plain bricks)
};

enum class EggState : uint8_t { None, Emerging, Idle, Hop, Open, Falling };

// Red refills hearts, blue is a speed boost, green is an extra life. A coin
// comes out of a coin brick and behaves like an egg that is never rotten.
// Gold and Infinity only come out of mystery boxes filled with them.
// A pocket watch (stops time) is placed in the map or in a mystery box by
// hand, or conjured from a brick by a blast; a box never picks one at random.
enum class EggKind : uint8_t { Red, Blue, Green, Coin, Gold, Infinity, Watch };

// What a filled mystery box holds: its kind in Level::boxes, less
// FILLED_BOX_KIND. The order matches MYSTERY in tools/build_levels.py.
enum class BoxContent : int8_t {
  Random = -1,
  Coin,
  Gold,
  Infinity,
  Green,
  Red,
  Blue,
  Rotten,
  Cardboard,
  Ball,
  Watch
};
constexpr int16_t FILLED_BOX_KIND = 4;
// A golden egg inside a box is listed with the level's golden eggs at this row
// less the box's, far below the map, so nothing draws or touches it there.
constexpr int16_t HIDDEN_GOLD_ROW = -100;
constexpr float ITEM_POP = -5.0f;  // a box or ball popping out

struct Egg {
  EggState state;
  float x;  // world x of the left side
  float y;  // world y of the bottom
  float vy;
  float restY;  // top of the box it sits on
  uint8_t timer;
  bool rotten;  // cracks open into a rat instead of being a powerup
  EggKind kind;
};

constexpr int16_t RAT_W = 30;  // super/rat.rgb565
constexpr int16_t RAT_H = 18;
constexpr int16_t RAT_SINK = 0;
constexpr float RAT_JUMP_VELOCITY = -6.0f;  // about 23 px: onto one block
constexpr float RAT_SIGHT_X = 180.0f;    // how far off it spots a key

struct Rat {
  bool active;
  float x;  // world x of the left side
  float y;  // world y of the feet
  float vy;
  bool facingRight;
  uint8_t stun;
  float knockVx;
  bool asleep;  // placed in the map: waits until the bird comes near
};

// Glow frogs puff their throats while they sit. The nearer the bird, the less
// they wait between hops, straight up and down. Often they make two quick darts
// of a block each to one side along the ground, and later back again.
constexpr int16_t FROG_W = 22;  // the sitting art; the other two are bigger
constexpr int16_t FROG_H = 20;
constexpr float FROG_HOP_VELOCITY = -8.2f;     // about 44 px high
constexpr float FROG_DASH_SPEED = 5.0f;  // sideways, about 3 blocks in 10 ticks
constexpr uint8_t FROG_DASH_GAP = 5;     // ticks between the two darts
constexpr int FROG_STROLL_ONE_IN = 40;  // per tick left alone (~1.2 s)
constexpr int FROG_SIDE_ONE_IN = 2;     // of its moves with the bird near
constexpr float FROG_NOTICE_DIST = 9 * TILE;   // starts hopping this close
constexpr float FROG_FRANTIC_DIST = 2 * TILE;  // hops fastest this close
constexpr uint8_t FROG_LONG_WAIT = 50;         // ticks sat between hops, far
constexpr uint8_t FROG_SHORT_WAIT = 3;         // and near
// After landing a jump it sits this long (2 s) before that wait even starts.
constexpr uint8_t FROG_JUMP_COOLDOWN = 2000 / 30;  // ticks of FRAME_MS
constexpr uint32_t FROG_PUFF_MS = 1200;

struct Frog {
  bool active;
  float x;  // world x of the left side
  float y;  // world y of the feet
  float vy;
  bool airborne;
  bool facingRight;
  uint8_t wait;  // ticks sat since the last landing
  uint8_t stun;
  float knockVx;
  float homeX;    // where its sideways dashes start from and return to
  float targetX;  // where this dash is heading
  float dashVx;   // 0 unless darting sideways
  uint8_t cooldown;  // ticks still to sit after a jump
  uint8_t dashesLeft;  // darts still to start after this one
  uint8_t dashGap;     // ticks until the next of them
};

// MagiCcoons stand still and fire red blasts at the bird. Every so often one
// fades out, stays gone a moment and fades back in somewhere close by. It
// cannot be touched, and cannot hurt, unless it is fully there.
constexpr int16_t MAGE_W = 20;  // body; the 25 px art overhangs it a little
constexpr int16_t MAGE_H = 23;
constexpr int16_t MAGE_ART_W = 25;       // super/mage.rgb565
constexpr int16_t MAGE_FIRE_ART_W = 37;  // super/mage_fire.rgb565, arm out
constexpr int16_t MAGE_ART_H = 25;
constexpr int16_t MAGE_GLOW_W = 13;  // super/mage_blast.rgb565
constexpr int16_t MAGE_GLOW_H = 14;
constexpr int16_t RING_W = 8;  // super/mage_ring.rgb565, the projectile
constexpr int16_t RING_H = 12;
constexpr float MAGE_RANGE_X = 11 * TILE;  // notices the bird this close
constexpr float MAGE_RANGE_Y = 7 * TILE;
// All in ticks of FRAME_MS.
constexpr uint16_t MAGE_STAY_TICKS = 2500 / 30;  // between teleports
constexpr uint16_t MAGE_FADE_TICKS = 225 / 30;   // each way
constexpr uint16_t MAGE_GONE_TICKS = 750 / 30;
constexpr uint8_t MAGE_SHOT_TICKS = 1360 / 30;  // between bursts
// A visit is only long enough for one burst, except every fourth, which has
// two: five bursts in four visits.
constexpr uint8_t MAGE_DOUBLE_EVERY = 4;
constexpr uint8_t MAGE_FIRST_SHOT_TICKS = 1000 / 30;  // after appearing
// A burst: the glow in front of the staff loads in, then three rings leave
// it one right behind the other.
constexpr uint8_t MAGE_CHARGE_TICKS = 5;
constexpr uint8_t MAGE_BURST_SHOTS = 3;
constexpr uint8_t MAGE_BURST_GAP = 2;
constexpr uint8_t MAGE_FIRE_TICKS =  // the firing pose is held
    MAGE_CHARGE_TICKS + (MAGE_BURST_SHOTS - 1) * MAGE_BURST_GAP + 3;
constexpr int16_t MAGE_JUMP_COLS = 12;  // farthest a teleport goes, in tiles
constexpr int16_t MAGE_JUMP_ROWS = 5;

enum class MageState : uint8_t { Here, FadeOut, Gone, FadeIn };

struct Mage {
  bool active;
  float x;  // world x of the left side
  float y;  // world y of the feet
  float vy;
  MageState state;
  uint16_t timer;    // ticks left in this state
  uint8_t shotWait;  // ticks until the next burst
  uint8_t visits;    // finished teleports, counted round MAGE_DOUBLE_EVERY
  uint8_t firing;    // ticks the firing pose still shows
  float shotX;       // where this burst's rings start, and their speed
  float shotY;
  float shotVx;
  float shotVy;
  bool facingRight;
  uint8_t stun;
  float knockVx;
  bool hasKey;   // drops it once no MagiCcoon is left on screen
  bool counted;  // its death has been dealt with
};

constexpr int16_t KEY_W = 16;  // its body, a block wide, so it fits in one
constexpr int16_t KEY_ART_W = 25;  // super/key.rgb565, hanging over each side
constexpr int16_t KEY_H = 16;
constexpr int16_t LOCK_H = 25;  // super/lock.rgb565, a tile wide
// The bottom 16 rows are the lock's block; the shackle above them spills onto
// the chained wood beside it.
constexpr int16_t LOCK_SPILL = LOCK_H - TILE;
constexpr int16_t LOCK_REACH = 3;  // how near the bird opens it
constexpr float KEY_POP = -6.0f;

// A key lying in the world, waiting to be picked up.
struct Key {
  bool active;
  float x;  // world x of the left side
  float y;  // world y of the bottom
  float vy;
  float homeX;  // where it comes back to if it falls down a pit
  float homeY;
  float vx;      // sliding after something thrown hit it
  uint16_t rat;  // 1 + the rat carrying it; 0 = nobody
};

constexpr uint8_t MAX_BLASTS = 24;
constexpr float BLAST_SPEED = 5.25f;
constexpr int16_t BLAST_HIT = 8;    // square around its middle that hurts
constexpr uint8_t BLAST_LIFE = 60;  // ticks, about 300 px of flight

struct Blast {
  float x;  // world position of the middle
  float y;
  float vx;
  float vy;
  uint8_t life;  // ticks left; 0 = unused
  uint16_t brick;  // 1 + the last brick it flew into, so each gets one chance
};

constexpr int BLAST_CHANGE_ONE_IN = 8;  // per ring per brick it flies into

// Timed effects and health for the bird.
struct Status {
  int hp;
  uint32_t invulnUntil;
  uint32_t speedBoostUntil;
  int lives;
  uint32_t timeStopUntil;  // the pocket watch
};

constexpr int16_t WATCH_W = 15;  // super/pocket_watch.rgb565
constexpr int16_t WATCH_H = 17;
// While the pocket watch runs, enemies and their blasts hang where they are
// and cannot hurt (they can still be stomped or hit), and the level timers
// stand still. What the bird does carries on.
bool gTimeStopped = false;
uint32_t gAnimMs = 0;  // millis(), held while time is stopped

constexpr int16_t EGG_SIZE = 16;
constexpr float EGG_EMERGE_SPEED = 2.0f;
constexpr float EGG_HOP_VELOCITY = -5.5f;
constexpr float EGG_TRIGGER_DIST = 44.0f;  // a rotten egg wakes at this distance
constexpr uint8_t EGG_OPEN_TICKS = 25;  // the broken shell stays this long
constexpr int ROTTEN_ONE_IN = 5;        // chance an egg is rotten
constexpr uint32_t BOOST_MS = 20000;  // speed boost
constexpr float BOOST_SPEED_FACTOR = 1.3f;
constexpr float RAT_SPEED = 1.5f;
constexpr int PLAYER_MAX_HP = 3;
constexpr int START_LIVES = 5;
// The secret level's place in LEVELS. It opens once every golden egg in the
// levels before it has been collected, and is shown as a star.
constexpr uint8_t STAR_LEVEL = 5;
constexpr uint16_t COINS_PER_LIFE = 100;
constexpr uint32_t INVULN_MS = 1500;
constexpr float HURT_KNOCKBACK = 3.5f;
constexpr float HURT_POP = -5.0f;

constexpr int16_t NEST_W = 40;  // super/nest.rgb565
constexpr int16_t NEST_H = 23;
constexpr int16_t NEST_SINK = 0;

Box boxes[BOX_SLOTS];  // slots from BOX_MAX on are nests (goals)
// eggs[box.slot] came out of that box; the slots after the boxes' hold the eggs
// and rats placed in the map.
Egg eggs[SPECIAL_SLOTS];
Rat rats[SPECIAL_SLOTS];  // rats[i] hatched from eggs[i]

// Foxes: very quick. They sleep until the bird is near, race at it, crouch,
// leap high, and at the top of the leap pounce forward.
enum class FoxState : uint8_t { Idle, Prowl, Windup, Leap, Pounce, Recover };

constexpr int16_t FOX_W = 31;  // super/fox.rgb565
constexpr int16_t FOX_H = 26;
constexpr int16_t FOX_CROUCH_W = 29;  // super/fox_pounce.rgb565
constexpr int16_t FOX_CROUCH_H = 21;
constexpr float FOX_RUN_SPEED = 2.8f;          // faster than a walking bird
constexpr float FOX_WAKE_DIST = 180.0f;
constexpr float FOX_POUNCE_RANGE = 110.0f;
constexpr uint8_t FOX_WINDUP_TICKS = 25;  // ~0.75 s crouch before the leap
constexpr int16_t FOX_SINK = 0;
constexpr uint8_t FOX_RECOVER_TICKS = 35;
constexpr float FOX_LEAP_VELOCITY = -10.5f;    // about 74 px, a bit lower than the bird
constexpr float FOX_POUNCE_VX = 6.0f;
constexpr float FOX_POUNCE_VY = 2.0f;

struct Fox {
  bool active;
  float x;  // world x of the left side
  float y;  // world y of the feet
  float vx;
  float vy;
  FoxState state;
  uint8_t timer;
  bool facingRight;
  uint8_t stun;
  float knockVx;
  float leapFrom;  // feet height it leapt from
};

Fox foxes[FOX_MAX];
Frog frogs[FROG_MAX];
Mage mages[MAGE_MAX];
Blast blasts[MAX_BLASTS];
// Room for every holder's key, and for the ones placed in the map.
constexpr uint8_t KEY_SLOTS = MAGE_MAX + LEVEL_MAX_PLACED_KEYS;
Key keys[KEY_SLOTS];
uint8_t gKeysOwed = 0;  // holders are dead, but other MagiCcoons are around
uint8_t gKeysHeld = 0;  // carried by the bird, through sublevels too

constexpr uint8_t STUN_TICKS = 70;  // about 2 s
constexpr float STUN_KNOCK_SPEED = 4.5f;
constexpr float STUN_KNOCK_FRICTION = 0.3f;

// ---- The cosmic owl ---------------------------------------------------------
// The final boss. It flies about the arena, swoops low across it (duck under or
// jump it), dives at the bird, teleports and drops enemies, pickups and things
// to throw. Five stomps or thrown things kill it, and it cannot be hurt for a
// while after each one. Its level has no nest: the dead owl drops an egg, and
// taking that finishes it.
enum class BossState : uint8_t {
  Appear,  // fading in
  Roam,    // figure eights
  LineUp,  // off to one side, ready to swoop
  Swoop,
  Aim,     // shaking above the bird before a dive
  Dive,
  Dazed,   // where the dive ended: harmless, and easy to stomp
  Rise,
  Summon,
  Vanish,  // fading out to teleport
  Gone,
};

constexpr int16_t BOSS_ART_W = 53;  // super/cosmic_owl_*.rgb565
constexpr int16_t BOSS_ART_H = 39;
constexpr int16_t BOSS_W = 32;  // its body; the wings overhang it
constexpr int16_t BOSS_H = 30;
constexpr uint8_t BOSS_HITS = 5;
constexpr uint32_t BOSS_INVULN_MS = 5000;
constexpr uint32_t BOSS_WATCH_MS = 5000;  // a pocket watch lasts this long here
constexpr uint8_t BOSS_MAX_MINIONS = 7;  // enemies around at once
constexpr uint8_t BOSS_MAX_ITEMS = 3;    // boxes and balls lying about
// All in ticks of FRAME_MS.
constexpr uint16_t BOSS_FADE_TICKS = 12;
constexpr uint16_t BOSS_GONE_TICKS = 18;
constexpr uint16_t BOSS_ROAM_TICKS = 45;
constexpr uint16_t BOSS_AIM_TICKS = 24;
constexpr uint16_t BOSS_SWOOP_TICKS = 75;
constexpr uint16_t BOSS_DAZED_TICKS = 50;
constexpr uint16_t BOSS_SUMMON_TICKS = 15;

struct Boss {
  bool active;
  BossState state;
  float x;  // world x of the body's left side
  float y;  // world y of the body's bottom
  float fromX;  // where a swoop began
  float fromY;
  float toX;  // where a swoop or dive is headed
  float toY;  // the bottom of the swoop, or where the dive lands
  uint16_t timer;
  uint16_t age;     // ticks alive, for the roaming path
  uint8_t attack;   // place in the order of attacks
  uint8_t hits;
  uint8_t summons;  // picks which enemy comes next
  uint8_t drops;    // picks the egg slot the next pickup takes
  bool diveNext;    // teleporting in to dive
  uint32_t invulnUntil;
  bool eggOut;  // dead, and its egg is there to be taken
  float eggX;   // world x of the egg's left side
  float eggY;   // world y of its bottom
  float eggVy;
  float floor;  // where the bird last stood: it flies at heights above this
  float left;   // the walls of its arena, world x
  float right;
};

Boss boss;

void slowKnock(float& vx) {
  vx = vx > 0 ? max(0.0f, vx - STUN_KNOCK_FRICTION)
              : min(0.0f, vx + STUN_KNOCK_FRICTION);
}

// Golden eggs: collectibles that hang where the map puts them. Dying restarts
// the level, so they all come back.
bool goldTaken[LEVEL_MAX_GOLDS];
uint8_t goldCount = 0;  // collected on this attempt
// Infinity eggs work the same, but how many there are is never shown.
bool infinityTaken[LEVEL_MAX_INFINITIES];
uint8_t infinityCount = 0;
// Coins are counted the same way.
bool coinTaken[LEVEL_MAX_COINS];
uint16_t coinCount = 0;
// Green eggs placed in the map: each one is an extra life.
bool greenTaken[LEVEL_MAX_GREENS];

// What this attempt has collected in each area (the main map, then each
// sublevel), for the end of level screen. The flags above only cover the area
// being played, and a sublevel's start over on every visit, so an egg picked up
// twice still counts once.
constexpr uint8_t AREA_MAX = 11;  // the main map and sublevels 0-9
uint8_t goldGot[AREA_MAX];        // bit i: that area's golden egg i
uint8_t infinityGot[AREA_MAX];    // how many infinity eggs
// What else is not to come back when an area is loaded again: bit i is the
// area's placed infinity or green egg i, and in slotGot its box of egg slot i,
// once emptied of an infinity or green egg.
uint32_t infinityPlacedGot[AREA_MAX];
uint32_t greenGot[AREA_MAX];
uint8_t slotGot[AREA_MAX][(LEVEL_MAX_SPECIALS + 7) / 8];

// The area being played: 0 for a level's main map, then its sublevels.
int areaNow() {
  for (uint8_t i = 0; i < LEVEL_COUNT; ++i) {
    const Level& main = LEVELS[i];
    if (level == &main) return 0;
    if (level >= main.subs && level < main.subs + main.subCount) {
      return min<int>(AREA_MAX - 1, 1 + (level - main.subs));
    }
  }
  return 0;
}

// True if box `i` of a map holds an infinity egg.
bool holdsInfinity(const Level& map, uint16_t i) {
  return map.boxes[i][2] ==
         FILLED_BOX_KIND + static_cast<int>(BoxContent::Infinity);
}

// A map's infinity eggs are numbered: the placed ones, then those in boxes, in
// the boxes' order. This is how many there are.
uint8_t mapInfinities(const Level& map) {
  uint8_t count = map.infinityCount;
  for (uint16_t i = 0; i < map.boxCount; ++i) count += holdsInfinity(map, i);
  return count;
}

// The egg in slot `slot` has been taken: a box it came out of stays empty.
void recordBoxEgg(uint16_t slot, EggKind kind) {
  if (slot >= LEVEL_MAX_SPECIALS ||
      (kind != EggKind::Infinity && kind != EggKind::Green)) {
    return;
  }
  slotGot[areaNow()][slot / 8] |= 1 << (slot % 8);
  if (kind != EggKind::Infinity) return;
  uint8_t number = level->infinityCount;
  for (uint16_t i = 0; i < level->boxCount; ++i) {
    if (!holdsInfinity(*level, i)) continue;
    if (boxes[i].slot == slot) {
      infinityPlacedGot[areaNow()] |= 1u << number;
      return;
    }
    ++number;
  }
}

void clearEggRecord() {
  memset(goldGot, 0, sizeof(goldGot));
  memset(infinityGot, 0, sizeof(infinityGot));
  memset(infinityPlacedGot, 0, sizeof(infinityPlacedGot));
  memset(greenGot, 0, sizeof(greenGot));
  memset(slotGot, 0, sizeof(slotGot));
}

// ---- Magic beans and vines --------------------------------------------------
// A bean box pushes out a bean. Walking into it sprouts a vine up to the top of
// the level; touching it while crouched picks it up instead. A carried bean
// is set down by holding crouch, and travels with the bird between areas.
enum class BeanState : uint8_t { None, Emerging, Free, Carried, Vine };

struct Bean {
  BeanState state;
  int16_t col;      // beans and vines stay on the tile grid
  float y;          // world y of the bottom (the vine's foot)
  float vy;
  float restY;      // top of the box it is coming out of
  bool armed;       // false until the bird stops touching a bean it handled
  float top;        // how high the vine has grown
};

// beans[box.slot] came out of that box; the extra slots are for beans carried
// in from another area.
constexpr uint16_t BEAN_SLOTS = SPECIAL_SLOTS + 4;
Bean beans[BEAN_SLOTS];

constexpr float VINE_GROW_SPEED = 6.0f;
constexpr float CLIMB_SPEED = 2.5f;
constexpr uint32_t BEAN_DROP_HOLD_MS = 1000;  // hold crouch to set it down

// ---- Cardboard boxes and tennis balls ---------------------------------------
// Loose items. Walking into one slides it; touching it while crouched picks it
// up. A held crouch throws it or sets it down. A thrown box knocks an enemy
// back and stuns it; a thrown ball kills it, except a gorilla, which blocks it.
enum class ItemKind : uint8_t { Cardboard, Ball };
enum class ItemState : uint8_t { None, Free, Carried };

struct Item {
  ItemState state;
  ItemKind kind;
  float x;  // world x of the left side
  float y;  // world y of the bottom
  float vx;
  float vy;
  bool thrown;  // hurts enemies until it comes to rest
  bool armed;   // false until the bird stops touching an item it handled
  float angle;  // how far a ball has turned, in radians (clockwise)
  bool knocked;  // hit out of a stack: slides through direction blocks
};

// The extra slots are for items carried in from another area.
constexpr uint8_t ITEM_SLOTS = LEVEL_MAX_ITEMS + 4 + BLAST_SPARES;
Item items[ITEM_SLOTS];

constexpr int16_t CARDBOARD_SIZE = 16;
constexpr int16_t BALL_SIZE = 12;
constexpr float ITEM_SLIDE_SPEED = 3.5f;  // at least this fast when walked into
constexpr float ITEM_FRICTION = 0.25f;
constexpr float STACK_KNOCK_SPEED = 6.0f;  // a box hit out of a stack
constexpr float ITEM_BOUNCE = 0.3f;  // speed kept after hitting something
constexpr float THROW_SPEED = 7.0f;
constexpr float BALL_THROW_SPEED = 11.0f;
// Fastest spin per tick; any quicker and it seems to turn backwards.
constexpr float BALL_MAX_SPIN = 0.7f;
constexpr float THROW_LIFT = -4.0f;
constexpr uint32_t THROW_HOLD_MS = 300;  // shorter is an ordinary crouch press
constexpr uint32_t ITEM_DROP_HOLD_MS = 1500;  // this long sets it down instead

int16_t itemSize(const Item& it) {
  return it.kind == ItemKind::Ball ? BALL_SIZE : CARDBOARD_SIZE;
}

// The last box the bird bumped this tick: enemies standing on it are knocked off.
const Box* bumpedBox = nullptr;

// An enemy that was knocked off: it tumbles away upside down and cannot hurt.
struct Corpse {
  bool active;
  const uint16_t* art;
  int16_t w;
  int16_t h;
  float x;  // world x of the left side
  float y;  // world y of the bottom
  float vx;
  float vy;
};

constexpr uint8_t MAX_CORPSES = 8;
constexpr float KNOCK_SPEED = 3.0f;
constexpr float KNOCK_POP = -6.0f;
Corpse corpses[MAX_CORPSES];

int16_t rowTop(int16_t row, int16_t screenH) {
  return screenH - (row + 1) * TILE;
}

int16_t rowBottom(int16_t row, int16_t screenH) { return screenH - row * TILE; }

// The bird's solid box: from its (visible) head down to the logical feet.
float boxHeight(const Player& p) {
  return (p.ducking ? DUCK_H : PLAYER_H) - BIRD_SINK;
}

// How far (px) the bird must overlap something to land on it or head-bump a box.
constexpr float SUPPORT_OVERLAP = 4.0f;

// Block the player at the sides of solid tiles. Only a bird that moved
// sideways into a tile is pushed back out; one already beside or over it
// (walking off a ledge, falling past it) just keeps falling, which avoids
// snapping sideways at cliff edges.
void resolveWalls(Player& p, float prevX, int16_t screenH,
                  bool keepSpeed = false) {
  const float top = p.y - boxHeight(p);
  const float bottom = p.y;
  // A corner the head has just come up into is a head bump, not a wall:
  // bumpHead deals with it, and the bird keeps its speed.
  const auto headBump = [&](float underside) {
    return p.vy < 0 && top < underside && top - p.vy >= underside - 4;
  };
  const int16_t first = columnAt(p.x);
  const int16_t last = columnAt(p.x + PLAYER_W - 0.01f);
  for (int16_t c = first; c <= last; ++c) {
    for (int16_t r = 0; r < MAX_ROWS; ++r) {
      if (!solidTile(c, r)) continue;
      if (rowTop(r, screenH) >= bottom - 1.0f || rowBottom(r, screenH) <= top) {
        continue;
      }
      if (p.vy < 0 && !blocksJump(c, r) &&
          top - p.vy >= rowBottom(r, screenH) - 1.0f) {
        continue;  // jumping up into a direction block from below
      }
      if (p.vy > 0 && !blocksBird(c, r, ARROW_DOWN) &&
          bottom - p.vy <= rowTop(r, screenH) + 1.0f) {
        continue;  // dropping into a direction block from above
      }
      if (r > 0 && blocksJump(c, r) && !plainTile(c, r - 1) &&
          headBump(rowBottom(r, screenH))) {
        continue;
      }
      if (prevX + PLAYER_W <= c * TILE + 0.01f) {
        if (!blocksBird(c, r, ARROW_RIGHT)) continue;
        p.x = c * TILE - PLAYER_W;  // came from the left
        if (!keepSpeed) p.vx = 0;
      } else if (prevX >= (c + 1) * TILE - 0.01f) {
        if (!blocksBird(c, r, ARROW_LEFT)) continue;
        p.x = (c + 1) * TILE;  // came from the right
        if (!keepSpeed) p.vx = 0;
      }
      break;
    }
  }
  // Floating boxes: push back out only if the bird came in from the side.
  for (const auto& b : boxes) {
    if (b.broken) continue;
    if (b.y >= bottom - 1.0f || b.y + b.h <= top) continue;
    if (p.x + PLAYER_W <= b.x || p.x >= b.x + b.w) continue;
    if (headBump(b.y + b.h) &&
        min(p.x + PLAYER_W, static_cast<float>(b.x + b.w)) -
                max(p.x, static_cast<float>(b.x)) >= SUPPORT_OVERLAP) {
      continue;
    }
    if (prevX + PLAYER_W <= b.x + 0.01f) {
      p.x = b.x - PLAYER_W;
      if (!keepSpeed) p.vx = 0;
    } else if (prevX >= b.x + b.w - 0.01f) {
      p.x = b.x + b.w;
      if (!keepSpeed) p.vx = 0;
    }
  }
}

// How far (px) the bird's box must overlap a column to stand on it. Landing on
// any overlapped column, not just the one under the center, means the bird
// can't fall through the corner of a block it jumped onto.

float columnOverlap(const Player& p, int16_t col) {
  const float left = max(p.x, static_cast<float>(col * TILE));
  const float right = min(p.x + PLAYER_W, static_cast<float>((col + 1) * TILE));
  return right - left;
}

// A cardboard box that is sitting still enough to be stood on.
bool standable(const Item& it) {
  return it.state == ItemState::Free && it.kind == ItemKind::Cardboard &&
         !it.thrown && it.vy == 0;
}

// Top of the highest intact box, cardboard ones included, under a span (at or
// below `fromY`), or 1e9.
float boxSurface(float x, float w, float fromY, float minOverlap) {
  float best = 1e9f;
  for (const auto& b : boxes) {
    if (b.broken) continue;
    const float overlap = min(x + w, static_cast<float>(b.x + b.w)) -
                          max(x, static_cast<float>(b.x));
    if (overlap < minOverlap) continue;
    if (b.y >= fromY - 4 && b.y < best) best = b.y;
  }
  for (const auto& it : items) {
    if (!standable(it)) continue;
    const float overlap = min(x + w, it.x + CARDBOARD_SIZE) - max(x, it.x);
    if (overlap < minOverlap) continue;
    const float top = it.y - CARDBOARD_SIZE;
    if (top >= fromY - 4 && top < best) best = top;
  }
  return best;
}

// Land on the highest walkable surface the feet reach this tick.
bool landOnSurface(Player& p, int16_t screenH) {
  if (p.vy < 0) return false;
  const float prevFeet = p.y - p.vy;
  float best = 1e9f;
  const int16_t first = columnAt(p.x);
  const int16_t last = columnAt(p.x + PLAYER_W - 0.01f);
  for (int16_t col = first; col <= last; ++col) {
    if (columnOverlap(p, col) < SUPPORT_OVERLAP) continue;
    for (int16_t r = 0; r < MAX_ROWS; ++r) {
      // A direction block above does not hide the floor under it.
      if (!blocksBird(col, r, ARROW_DOWN) || plainTile(col, r + 1)) continue;
      if (p.ducking && yellowTile(col, r)) continue;  // drops through
      const float surface = rowTop(r, screenH);
      if (surface >= prevFeet - 4 && surface < best) best = surface;
    }
  }
  best = min(best, boxSurface(p.x, PLAYER_W, prevFeet, SUPPORT_OVERLAP));
  if (best < 1e8f && p.y >= best) {
    p.y = best;
    p.vy = 0;
    return true;
  }
  return false;
}

// Y of the highest surface at or below `fromY` under a span of width `w`
// (needs `minOverlap` px over a column), or a negative value if there is none.
// `forBird` applies the direction block rules. `underArrows` (rats) lets the
// ground show through direction blocks standing on it, which they run through.
float surfaceBelow(float x, float w, float fromY, float minOverlap,
                   int16_t screenH, bool forBird = false,
                   bool skipYellow = false, bool underArrows = false) {
  float best = 1e9f;
  const int16_t first = columnAt(x);
  const int16_t last = columnAt(x + w - 0.01f);
  for (int16_t col = first; col <= last; ++col) {
    const float overlap = min(x + w, static_cast<float>((col + 1) * TILE)) -
                          max(x, static_cast<float>(col * TILE));
    if (overlap < minOverlap) continue;
    for (int16_t r = 0; r < MAX_ROWS; ++r) {
      const bool top = forBird ? blocksBird(col, r, ARROW_DOWN) &&
                                     !plainTile(col, r + 1)
                       : underArrows ? solidTile(col, r) && !plainTile(col, r + 1)
                               : solidTile(col, r) && !solidTile(col, r + 1);
      if (!top || (skipYellow && yellowTile(col, r))) continue;
      const float surface = rowTop(r, screenH);
      if (surface >= fromY - 4 && surface < best) best = surface;
    }
  }
  best = min(best, boxSurface(x, w, fromY, minOverlap));
  return best < 1e8f ? best : -1.0f;
}

// Where the bird would land (for its shadow); negative over a pit.
float landingY(const Player& p, int16_t screenH) {
  return surfaceBelow(p.x, PLAYER_W, p.y, SUPPORT_OVERLAP, screenH, true,
                      p.ducking);
}

// Last line of defence: if the bird still ended up inside a tile (a deep
// overlap), move it out by the shortest way instead of letting it sit inside.
void unstick(Player& p, int16_t screenH) {
  const float top = p.y - boxHeight(p);
  const int16_t first = columnAt(p.x);
  const int16_t last = columnAt(p.x + PLAYER_W - 0.01f);
  for (int16_t c = first; c <= last; ++c) {
    if (columnOverlap(p, c) < SUPPORT_OVERLAP) continue;
    for (int16_t r = 0; r < MAX_ROWS; ++r) {
      // Direction blocks are skipped: the bird may be passing through one.
      if (!plainTile(c, r)) continue;
      const float tileTop = rowTop(r, screenH);
      const float tileBottom = rowBottom(r, screenH);
      if (tileTop >= p.y - 2.0f || tileBottom <= top) continue;  // not inside
      const float up = p.y - tileTop;
      const float left = p.x + PLAYER_W - c * TILE;
      const float right = (c + 1) * TILE - p.x;
      if (!solidTile(c, r + 1) && up <= left && up <= right) {
        p.y = tileTop;  // stand on it
        p.vy = 0;
        p.onGround = true;
      } else if (left <= right) {
        p.x = c * TILE - PLAYER_W;
        p.vx = 0;
      } else {
        p.x = (c + 1) * TILE;
        p.vx = 0;
      }
      return;
    }
  }
}

// Bits that fly off a breaking brick, in the brick's own colors.
struct Particle {
  float x;
  float y;
  float vx;
  float vy;
  uint16_t color;
  uint8_t life;  // ticks left; 0 = unused
};

constexpr uint8_t MAX_PARTICLES = 32;
constexpr uint8_t PARTICLES_PER_BRICK = 10;
constexpr uint8_t PARTICLE_LIFE = 18;  // ticks, about half a second
Particle particles[MAX_PARTICLES];

void clearParticles() {
  for (auto& q : particles) q.life = 0;
}

void burstBrick(const Box& b) {
  uint8_t made = 0;
  for (auto& q : particles) {
    if (made == PARTICLES_PER_BRICK) break;
    if (q.life > 0) continue;
    uint16_t color = pgm_read_word(&sfbBox[random(sfbBoxWidth * sfbBoxHeight)]);
    if (color == SFB_TRANSPARENT) color = TFT_BROWN;
    q.x = b.x + random(b.w - 2);
    q.y = b.y + random(b.h - 2);
    q.vx = random(-30, 31) / 10.0f;
    q.vy = random(-50, -9) / 10.0f;
    q.color = color;
    q.life = PARTICLE_LIFE + random(7);
    ++made;
  }
}

void updateParticles() {
  for (auto& q : particles) {
    if (q.life == 0) continue;
    --q.life;
    q.vy += GRAVITY;
    q.x += q.vx;
    q.y += q.vy;
  }
}

BoxContent contentOf(const Box& b) {
  const int16_t i = &b - boxes;
  if (i >= level->boxCount || level->boxes[i][2] < FILLED_BOX_KIND) {
    return BoxContent::Random;
  }
  return static_cast<BoxContent>(level->boxes[i][2] - FILLED_BOX_KIND);
}

// The place in level->golds of the egg inside box b, or 0xFF.
uint8_t hiddenGoldIn(const Box& b) {
  const int16_t* spawn = level->boxes[&b - boxes];
  for (uint8_t i = 0; i < level->goldCount; ++i) {
    if (level->golds[i][0] == spawn[0] / TILE &&
        level->golds[i][1] == HIDDEN_GOLD_ROW - spawn[1] / TILE) {
      return i;
    }
  }
  return 0xFF;
}

// A cardboard box or tennis ball jumps out of the top of box b.
void popItem(const Box& b, ItemKind kind) {
  const int16_t size = kind == ItemKind::Ball ? BALL_SIZE : CARDBOARD_SIZE;
  for (auto& it : items) {
    if (it.state != ItemState::None) continue;
    it = {ItemState::Free,
          kind,
          b.x + (b.w - size) / 2.0f,
          static_cast<float>(b.y),
          0,
          ITEM_POP,
          false,
          true};
    break;
  }
}

// The bird bumped a box from below.
void hitBox(Box& b) {
  if (b.kind == BoxKind::Nest) return;
  bumpedBox = &b;
  if (b.kind == BoxKind::Plain) {
    b.broken = true;
    burstBrick(b);
    audioPlayTone(330, 40);
    return;
  }
  if (b.used) return;
  b.used = true;
  b.bump = 6;
  if (b.kind == BoxKind::Hidden) {
    b.broken = false;  // there for good now
    ++coinCount;
    audioPlayTone(1568, 60);
    return;
  }
  audioPlayTone(880, 40);
  if (b.kind == BoxKind::Bean) {
    const int16_t col = b.x / TILE;
    beans[b.slot] = {BeanState::Emerging, col, static_cast<float>(b.y + TILE),
                         0, static_cast<float>(b.y), true, 0};
    return;
  }
  const BoxContent content =
      b.kind == BoxKind::Mystery ? contentOf(b) : BoxContent::Random;
  if (content == BoxContent::Cardboard || content == BoxContent::Ball) {
    popItem(b, content == BoxContent::Ball ? ItemKind::Ball
                                           : ItemKind::Cardboard);
    return;
  }
  Egg& e = eggs[b.slot];
  e.restY = static_cast<float>(b.y);
  e.x = b.x + (b.w - EGG_SIZE) / 2.0f;
  e.y = e.restY + EGG_SIZE;  // starts hidden inside the box
  e.vy = 0;
  e.timer = 0;
  if (b.kind == BoxKind::Coin) {
    e.rotten = false;
    e.kind = EggKind::Coin;
  } else if (content != BoxContent::Random) {
    e.rotten = content == BoxContent::Rotten;
    e.kind = content == BoxContent::Coin       ? EggKind::Coin
             : content == BoxContent::Gold     ? EggKind::Gold
             : content == BoxContent::Infinity ? EggKind::Infinity
             : content == BoxContent::Green    ? EggKind::Green
             : content == BoxContent::Blue     ? EggKind::Blue
             : content == BoxContent::Watch    ? EggKind::Watch
                                               : EggKind::Red;
    // A golden egg remembers which of the level's it is.
    if (content == BoxContent::Gold) e.timer = hiddenGoldIn(b);
  } else {
    e.rotten = random(ROTTEN_ONE_IN) == 0;
    const long roll = random(5);  // red 40%, blue 40%, green 20%
    e.kind =
        roll < 2 ? EggKind::Red : (roll < 4 ? EggKind::Blue : EggKind::Green);
  }
  e.state = EggState::Emerging;
}

// Bump the head on the underside of a tile or box while rising.
void bumpHead(Player& p, int16_t screenH) {
  if (p.vy >= 0) return;
  const float height = boxHeight(p);
  const float head = p.y - height;
  const float prevHead = head - p.vy;
  for (auto& b : boxes) {
    // A hidden brick is only there for a head coming up from below.
    const bool hidden = b.kind == BoxKind::Hidden && !b.used;
    if (b.broken && !hidden) continue;
    const float overlap = min(p.x + PLAYER_W, static_cast<float>(b.x + b.w)) -
                          max(p.x, static_cast<float>(b.x));
    if (overlap < SUPPORT_OVERLAP) continue;
    const float bottom = b.y + b.h;
    if (head < bottom && prevHead >= bottom - 4) {
      p.y = bottom + height;
      p.vy = 0;
      hitBox(b);
      return;
    }
  }
  const int16_t first = columnAt(p.x);
  const int16_t last = columnAt(p.x + PLAYER_W - 0.01f);
  for (int16_t c = first; c <= last; ++c) {
    for (int16_t r = 0; r < MAX_ROWS; ++r) {
      // Only a tile's exposed underside counts. Internal seams inside a wall
      // must not stop a bird that is rising beside it.
      if (r == 0 || !blocksJump(c, r) || plainTile(c, r - 1)) continue;
      const float bottom = rowBottom(r, screenH);
      if (head < bottom && prevHead >= bottom - 4) {
        p.y = bottom + height;
        p.vy = 0;
        return;
      }
    }
  }
}


// World y of the top of the screen. The world scrolls vertically for levels
// taller than the screen; every world draw goes through this offset.
int16_t gCameraY = 0;
int16_t gClipTop = 0;
int16_t gClipBottom = 32767;

// True when the bird could stand up where it is: nothing solid (tile or box)
// in the extra height a standing bird takes above a crouching one. When this
// is false the bird is held in its crouch until it leaves from under the block.
bool hasHeadroom(const Player& p, int16_t screenH) {
  const float standTop = p.y - (PLAYER_H - BIRD_SINK);
  const float crouchTop = p.y - (DUCK_H - BIRD_SINK);
  const int16_t first = columnAt(p.x);
  const int16_t last = columnAt(p.x + PLAYER_W - 0.01f);
  for (int16_t c = first; c <= last; ++c) {
    for (int16_t r = 0; r < MAX_ROWS; ++r) {
      if (!solidTile(c, r)) continue;
      // A standing bird walking into a direction block must not be forced to
      // crouch; only standing up into a down one from below is stopped.
      const int8_t arrow = arrowAt(c, r);
      if (arrow != ARROW_NONE && (!p.ducking || arrow != ARROW_DOWN)) continue;
      if (rowTop(r, screenH) < crouchTop && rowBottom(r, screenH) > standTop) {
        return false;
      }
    }
  }
  for (const auto& b : boxes) {
    if (b.broken) continue;
    if (p.x + PLAYER_W <= b.x || p.x >= b.x + b.w) continue;
    if (b.y < crouchTop && b.y + b.h > standTop) return false;
  }
  return true;
}

void drawScaled(TFT_eSPI& d, int16_t x, int16_t y, int16_t w, int16_t h,
                const uint16_t* pixels, bool flip, int16_t destH,
                int16_t scale, bool upsideDown = false) {
  // Nearest-neighbor draw of a w x h sprite, scale wide and destH tall.
  y -= gCameraY;
  if (pixels == nullptr) return;
  if (y + destH <= gClipTop || y >= gClipBottom) return;
  if (y + destH <= 0 || y >= d.height()) return;  // off screen
  const int16_t destW = w * scale;
  int16_t firstRow = 0;
  int16_t lastRow = destH;
  if (y < gClipTop) firstRow = gClipTop - y;
  if (y + destH > gClipBottom) lastRow = gClipBottom - y;
  for (int16_t dy = firstRow; dy < lastRow; ++dy) {
    const int16_t sy = upsideDown ? h - 1 - dy * h / destH : dy * h / destH;
    int16_t runStart = -1;
    uint16_t runColor = 0;
    for (int16_t dx = 0; dx <= destW; ++dx) {
      uint16_t color = SFB_TRANSPARENT;
      if (dx < destW) {
        const int16_t sx = flip ? (w - 1 - dx / scale) : dx / scale;
        color = pgm_read_word(&pixels[sy * w + sx]);
      }
      if (runStart >= 0 && color != runColor) {
        d.drawFastHLine(x + runStart, y + dy, dx - runStart, runColor);
        runStart = -1;
      }
      if (runStart < 0 && color != SFB_TRANSPARENT) {
        runStart = dx;
        runColor = color;
      }
    }
  }
}

// Pixels of the 8-bit frame sprite, or null when drawing straight to the screen.
uint8_t* gFrameBuffer = nullptr;
// Without one, the buffer of the strip being drawn, holding rows from gClipTop.
uint8_t* gStripBuffer = nullptr;

// Unpack one row of the sky (RGB332) into `line`, sfbSkyWidth pixels long.
void skyRow(int16_t y, uint8_t* line) {
  if (sfbSkyRuns == nullptr || sfbSkyRows == nullptr || y < 0 ||
      y >= sfbSkyHeight) {
    memset(line, 0, sfbSkyWidth);
    return;
  }
  const uint8_t* run = sfbSkyRuns + sfbSkyRows[y];
  for (int16_t x = 0; x < sfbSkyWidth; run += 2) {
    const uint8_t length = run[0];
    memset(line + x, run[1], length);
    x += length;
  }
}

// The sky picture scrolled sideways by `offset`, wrapping, into an 8-bit frame
// buffer as wide as the sky.
void copySky(uint8_t* frame, int16_t offset, int16_t rows, int16_t first = 0) {
  uint8_t line[sfbSkyWidth];
  for (int16_t y = 0; y < rows && first + y < sfbSkyHeight; ++y) {
    skyRow(first + y, line);
    uint8_t* const target = frame + y * sfbSkyWidth;
    memcpy(target, line + offset, sfbSkyWidth - offset);
    memcpy(target + sfbSkyWidth - offset, line, offset);
  }
}

// In the game the sky scrolls at a quarter of the camera speed. It is copied
// straight into the buffer being drawn: the whole frame, or one strip of it.
// Without either, or without the picture, it is a flat color.
void drawSky(TFT_eSPI& d, int16_t cameraX) {
  uint8_t* target = gFrameBuffer;
  int16_t first = 0;
  int16_t rows = d.height();
  if (target == nullptr && gStripBuffer != nullptr) {
    target = gStripBuffer;
    first = gClipTop;
    rows = min<int16_t>(gClipBottom, d.height()) - first;
  }
  if (target == nullptr || d.width() != sfbSkyWidth || sfbSkyRuns == nullptr ||
      sfbSkyRows == nullptr) {
    d.fillRect(0, 0, d.width(), d.height(), SKY);
    return;
  }
  copySky(target, (cameraX / 4) % sfbSkyWidth, rows, first);
}

// Dirt / background tiles (the H cells of the map): drawn, never solid.
bool decorTile(int16_t col, int16_t row) {
  if (col < 0 || col >= level->tiles || row < 0 || row >= 32) return false;
  return (level->decor[col] >> row) & 1u;
}

// Grass of the plain kind: solid ground that is neither a direction block nor
// wood nor a lock.
bool turfTile(int16_t col, int16_t row) {
  return plainTile(col, row) && !woodTile(col, row) && !lockTile(col, row);
}

// True if any of the row is in the part of the screen being drawn.
bool rowShows(TFT_eSPI& d, int16_t row, int16_t screenH) {
  const int16_t y = rowTop(row, screenH) - gCameraY;
  return y + TILE > max<int16_t>(gClipTop, 0) &&
         y < min<int16_t>(gClipBottom, d.height());
}

// Where the boxes on screen are, for drawing: bit r of column gBoxFirst + i is
// set if an intact box stands in row r. Made once by drawGround, so that no tile
// has to search every box of a large level.
constexpr int16_t BOX_MASK_COLS = 320 / TILE + 4;
uint32_t gBoxMask[BOX_MASK_COLS];
int16_t gBoxFirst = 0;

void maskBoxes(int16_t cameraX, int16_t screenH) {
  memset(gBoxMask, 0, sizeof(gBoxMask));
  gBoxFirst = cameraX / TILE - 1;
  for (const auto& b : boxes) {
    if (b.broken || b.kind == BoxKind::Nest || b.x % TILE != 0 ||
        (screenH - b.y) % TILE != 0) {
      continue;
    }
    const int col = b.x / TILE - gBoxFirst;
    const int row = (screenH - b.y) / TILE - 1;
    if (col >= 0 && col < BOX_MASK_COLS && row >= 0 && row < 32) {
      gBoxMask[col] |= 1u << row;
    }
  }
}

bool boxShown(int16_t col, int16_t row) {
  const int i = col - gBoxFirst;
  return i >= 0 && i < BOX_MASK_COLS && row >= 0 && row < 32 &&
         ((gBoxMask[i] >> row) & 1u);
}

// Draw every tile of one layer with a single flat tile (the game is plain 2D).
void drawLayer(TFT_eSPI& d, bool (*solid)(int16_t, int16_t), const uint16_t* tile,
               int16_t cameraX, int16_t screenH) {
  const int16_t first = max(0, cameraX / TILE);
  const int16_t last = min<int16_t>(level->tiles - 1, (cameraX + d.width()) / TILE);
  for (int16_t col = first; col <= last; ++col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      if (!rowShows(d, row, screenH) || !solid(col, row)) continue;
      drawScaled(d, col * TILE - cameraX, rowTop(row, screenH), 16, 16, tile,
                 false, TILE, SCALE);
    }
  }
}

// Which sides of a tile touch another tile of the same kind.
constexpr uint8_t JOIN_UP = 1;
constexpr uint8_t JOIN_DOWN = 2;
constexpr uint8_t JOIN_LEFT = 4;
constexpr uint8_t JOIN_RIGHT = 8;

// Redraw the edges of a grass or cloud tile that join another one, so the two
// read as one piece. Vertically, the fringe rows give way to the body of the
// tile: a diagonal stripe that repeats every 16 px. Horizontally, the darkened
// bottom corners are filled in from the middle of the same row.
// tools/level_editor.py does the same.
void joinTile(const uint16_t* art, uint8_t joins, uint16_t* out) {
  const uint16_t base = pgm_read_word(&art[7 * 16 + 2]);
  const uint16_t stripe = pgm_read_word(&art[7 * 16 + 8]);
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      uint16_t color = pgm_read_word(&art[y * 16 + x]);
      if (((joins & JOIN_UP) && y <= 4) || ((joins & JOIN_DOWN) && y >= 11)) {
        color = (x + y + 3) % 16 < 5 ? stripe : base;
      } else if (y >= 11 && y <= 14 &&
                 (((joins & JOIN_LEFT) && x < 2) ||
                  ((joins & JOIN_RIGHT) && x >= 14))) {
        color = pgm_read_word(&art[y * 16 + (x + 8) % 16]);
      }
      out[y * 16 + x] = color;
    }
  }
}

// True if more of `is` runs up and down through the cell than side to side.
bool runsVertical(bool (*is)(int16_t, int16_t), int16_t col, int16_t row) {
  int across = 0;
  int upright = 0;
  for (int16_t c = col - 1; is(c, row); --c) ++across;
  for (int16_t c = col + 1; is(c, row); ++c) ++across;
  for (int16_t r = row - 1; is(col, r); --r) ++upright;
  for (int16_t r = row + 1; is(col, r); ++r) ++upright;
  return upright > across;
}

// The pixel at (x, y) inside a wood group: the middle color, with now and then
// a lighter or darker one. It depends only on where the pixel is in the map, so
// the speckles stay put.
uint16_t woodInside(uint16_t middle, uint32_t x, uint32_t y) {
  uint32_t h = x * 374761393u + y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  const uint32_t roll = (h ^ (h >> 16)) % 14;
  if (roll > 1) return middle;
  const int sixteenths = roll == 0 ? 21 : 11;  // lighter, darker
  const int r = min(31, (middle >> 11) * sixteenths / 16);
  const int g = min(63, ((middle >> 5) & 0x3F) * sixteenths / 16);
  const int b = min(31, (middle & 0x1F) * sixteenths / 16);
  return (r << 11) | (g << 5) | b;
}

// Wood faces along the longer line of wood through it: the art lies flat, and
// is turned on end for an upright one. Pieces facing the same way that lie
// side by side read as one thick beam: the light edge stays on the top (or
// left) of the whole, the dark one on the bottom (or right), and what is in
// between is the middle color, lightly speckled. tools/level_editor.py does the
// same.
void woodArt(int16_t col, int16_t row, bool vertical, uint16_t* out) {
  const auto joins = [&](int16_t c, int16_t r) {
    return woodTile(c, r) && runsVertical(woodTile, c, r) == vertical;
  };
  const bool light = vertical ? joins(col - 1, row) : joins(col, row + 1);
  const bool dark = vertical ? joins(col + 1, row) : joins(col, row - 1);
  const uint16_t middle = pgm_read_word(&sfbWood[3 * 16]);  // a plain row
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      const int along = vertical ? y : x;
      const int across = vertical ? x : y;
      out[y * 16 + x] = (light && across < 8) || (dark && across >= 8)
                            ? woodInside(middle, col * 16 + x, row * 16 + y)
                            : pgm_read_word(&sfbWood[across * 16 + along]);
    }
  }
}

constexpr int16_t CHAIN_H = 9;  // super/chain.rgb565, a tile long

// A chain follows its own longer line, or the grain of its wood.
void chainArt(int16_t col, int16_t row, bool woodVertical, uint16_t* out) {
  int across = 0;
  int upright = 0;
  // A lock beside it counts, so the chain runs into the shackle.
  const auto linked = [](int16_t c, int16_t r) {
    return chainTile(c, r) || lockTile(c, r);
  };
  if (linked(col - 1, row)) ++across;
  if (linked(col + 1, row)) ++across;
  if (linked(col, row - 1)) ++upright;
  if (linked(col, row + 1)) ++upright;
  const bool vertical = across == upright ? woodVertical : upright > across;
  for (int i = 0; i < 16 * 16; ++i) out[i] = SFB_TRANSPARENT;
  constexpr int OFF = (16 - CHAIN_H) / 2;  // centered across the tile
  for (int a = 0; a < CHAIN_H; ++a) {
    for (int b = 0; b < 16; ++b) {
      const int x = vertical ? a + OFF : b;
      const int y = vertical ? b : a + OFF;
      out[y * 16 + x] = pgm_read_word(&sfbChain[a * 16 + b]);
    }
  }
}

// The lock in the cell whose top left is at (x, top): x on screen, top in the
// world. Its shackle points at the chained wood beside it (above, if there is
// some, before below and the sides).
void drawLock(TFT_eSPI& d, int16_t col, int16_t row, int16_t x, int16_t top) {
  const bool above = chainTile(col, row + 1);
  const bool below = !above && chainTile(col, row - 1);
  const bool left = !above && !below && chainTile(col - 1, row);
  const bool right = !above && !below && !left && chainTile(col + 1, row);
  if (!left && !right) {
    drawScaled(d, x, below ? top : top - LOCK_SPILL, TILE, LOCK_H, sfbLock,
               false, LOCK_H, 1, below);
    return;
  }
  uint16_t turned[LOCK_H * TILE];  // on its side: LOCK_H wide
  for (int y = 0; y < TILE; ++y) {
    for (int dx = 0; dx < LOCK_H; ++dx) {
      const int sx = left ? TILE - 1 - y : y;
      const int sy = left ? dx : LOCK_H - 1 - dx;
      turned[y * LOCK_H + dx] = pgm_read_word(&sfbLock[sy * TILE + sx]);
    }
  }
  drawScaled(d, left ? x - LOCK_SPILL : x, top, LOCK_H, TILE, turned, false,
             TILE, 1);
}

void drawWood(TFT_eSPI& d, int16_t cameraX, int16_t screenH) {
  if (sfbWood == nullptr || sfbChain == nullptr || sfbLock == nullptr) return;
  const int16_t first = max(0, cameraX / TILE - 1);
  const int16_t last =
      min<int16_t>(level->tiles - 1, (cameraX + d.width()) / TILE + 1);
  uint16_t tile[16 * 16];
  for (int16_t col = first; col <= last; ++col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      if (!woodTile(col, row)) continue;
      const int16_t x = col * TILE - cameraX;
      const bool vertical = runsVertical(woodTile, col, row);
      woodArt(col, row, vertical, tile);
      drawScaled(d, x, rowTop(row, screenH), 16, 16, tile, false, TILE, SCALE);
      if (!chainTile(col, row)) continue;
      chainArt(col, row, vertical, tile);
      drawScaled(d, x, rowTop(row, screenH), 16, 16, tile, false, TILE, SCALE);
    }
  }
  // Locks last: the chains run behind their shackles.
  for (int16_t col = first; col <= last; ++col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      if (!lockTile(col, row)) continue;
      drawLock(d, col, row, col * TILE - cameraX, rowTop(row, screenH));
    }
  }
}

// Draw the grass (or cloud) tiles of one kind, joined to their own kind.
void drawGrassLayer(TFT_eSPI& d, bool (*same)(int16_t, int16_t),
                    const uint16_t* tile, int16_t cameraX, int16_t screenH) {
  if (tile == nullptr) return;
  const int16_t first = max(0, cameraX / TILE);
  const int16_t last =
      min<int16_t>(level->tiles - 1, (cameraX + d.width()) / TILE);
  uint16_t joined[16 * 16];
  for (int16_t col = first; col <= last; ++col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      if (!rowShows(d, row, screenH) || !same(col, row)) continue;
      const uint8_t joins = (same(col, row + 1) ? JOIN_UP : 0) |
                            (same(col, row - 1) ? JOIN_DOWN : 0) |
                            (same(col - 1, row) ? JOIN_LEFT : 0) |
                            (same(col + 1, row) ? JOIN_RIGHT : 0);
      if (joins != 0) joinTile(tile, joins, joined);
      drawScaled(d, col * TILE - cameraX, rowTop(row, screenH), 16, 16,
                 joins != 0 ? joined : tile, false, TILE, SCALE);
    }
  }
}

// True if something other than grass sits on top of a tile: dirt, a direction
// block or an intact box.
bool coveredAbove(int16_t col, int16_t row, int16_t screenH) {
  if (decorTile(col, row + 1) || woodTile(col, row + 1) ||
      lockTile(col, row + 1) ||
      (arrowAt(col, row + 1) != ARROW_NONE && !yellowTile(col, row + 1))) {
    return true;
  }
  return boxShown(col, row + 1);
}

// True while the level being played is a sublevel, not one of the main maps.
bool inSkyLevel() {
  for (const Level& main : LEVELS) {
    if (&main == level) return false;
  }
  return true;
}

// Grass of either color, for outlines and shading.
bool grassTile(int16_t col, int16_t row) {
  return turfTile(col, row) || yellowTile(col, row);
}

// Nothing at all is there: the sky shows.
bool skyTile(int16_t col, int16_t row, int16_t screenH) {
  if (col < 0 || col >= level->tiles || row < 0) return false;
  return !solidTile(col, row) && !decorTile(col, row) &&
         !boxShown(col, row);
}

// Darken a background tile along the edges and corners that meet the sky. If
// grass shades it from above, only what is darker still is drawn.
void drawSkyShade(TFT_eSPI& d, int16_t col, int16_t row, int16_t cameraX,
                  int16_t screenH, const uint16_t* art, bool underGrass) {
  struct Side {
    int8_t dc, dr;
  } sides[8];
  uint8_t count = 0;
  for (int8_t dr = -1; dr <= 1; ++dr) {
    for (int8_t dc = -1; dc <= 1; ++dc) {
      if ((dc != 0 || dr != 0) && skyTile(col + dc, row + dr, screenH)) {
        sides[count++] = {dc, dr};
      }
    }
  }
  if (count == 0 || art == nullptr) return;
  const int16_t left = col * TILE - cameraX;
  const int16_t top = rowTop(row, screenH) - gCameraY;
  for (int16_t py = 0; py < TILE; ++py) {
    const int16_t y = top + py;
    if (y < gClipTop || y >= gClipBottom || y < 0 || y >= d.height()) continue;
    const uint8_t already = underGrass && py < 9 ? (py < 5 ? 2 : 1) : 0;
    for (int16_t px = 0; px < TILE; ++px) {
      int16_t nearest = TILE;
      for (uint8_t i = 0; i < count; ++i) {
        // Rows count upward in the map, so +1 is the top edge on screen.
        const int16_t dx = sides[i].dc < 0   ? px
                           : sides[i].dc > 0 ? TILE - 1 - px
                                             : 0;
        const int16_t dy = sides[i].dr > 0   ? py
                           : sides[i].dr < 0 ? TILE - 1 - py
                                             : 0;
        nearest = min<int16_t>(nearest, max(dx, dy));
      }
      const uint8_t depth = nearest < 3 ? 2 : nearest < 6 ? 1 : 0;
      if (depth <= already) continue;
      const uint16_t color = pgm_read_word(&art[py * TILE + px]);
      if (color == SFB_TRANSPARENT) continue;
      const uint8_t keep = depth == 2 ? 9 : 12;  // sixteenths of the light
      const uint16_t r = ((color >> 11) * keep) >> 4;
      const uint16_t g = (((color >> 5) & 0x3F) * keep) >> 4;
      const uint16_t b = ((color & 0x1F) * keep) >> 4;
      d.drawPixel(left + px, y, (r << 11) | (g << 5) | b);
    }
  }
}

int safePitAt(int16_t col);

void drawGround(TFT_eSPI& d, int16_t cameraX, int16_t screenH) {
  // In sublevels the X ground is cloud, so is the H background, and the
  // direction blocks are the white ones.
  const bool cloud = inSkyLevel();
  maskBoxes(cameraX, screenH);
  drawLayer(d, decorTile, cloud ? sfbCloudBackground : sfbDirt, cameraX,
            screenH);  // dirt / background
  drawGrassLayer(d, turfTile, cloud ? sfbCloud : sfbGrass, cameraX, screenH);
  drawGrassLayer(d, yellowTile, sfbYellowGrass, cameraX, screenH);

  const uint16_t* const arrowArt[] = {sfbArrowRight, sfbArrowLeft, sfbArrowUp,
                                      sfbArrowDown};
  // Direction blocks connected to grass (directly or through other grassy
  // blocks) are grassy; tools/build_levels.py works out which.
  const uint16_t* const grassyArt[] = {sfbGrassyArrowRight, sfbGrassyArrowLeft,
                                       sfbGrassyArrowUp, sfbGrassyArrowDown};
  const uint16_t* const whiteArt[] = {sfbWhiteArrowRight, sfbWhiteArrowLeft,
                                      sfbWhiteArrowUp, sfbWhiteArrowDown};
  const int16_t first = max(0, cameraX / TILE);
  const int16_t last = min<int16_t>(level->tiles - 1, (cameraX + d.width()) / TILE);
  for (int16_t col = first; col <= last; ++col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      // Black outline on the sides and bottom of a grass tile that are not
      // touching another grass tile; the top only where something covers it.
      if (!rowShows(d, row, screenH)) continue;
      const bool yellow = yellowTile(col, row);
      if (woodTile(col, row) || lockTile(col, row)) {
        continue;  // drawn afterwards
      }
      if (yellow || turfTile(col, row)) {
        if (cloud && !yellow) continue;  // the cloud picture has its own edges
        const int16_t x = col * TILE - cameraX;
        const int16_t y = rowTop(row, screenH) - gCameraY;
        if (coveredAbove(col, row, screenH)) {
          d.drawFastHLine(x, y, TILE, TFT_BLACK);
        }
        if (!grassTile(col, row - 1)) {
          d.drawFastHLine(x, y + TILE - 1, TILE, TFT_BLACK);
        }
        if (!grassTile(col - 1, row)) d.drawFastVLine(x, y, TILE, TFT_BLACK);
        if (!grassTile(col + 1, row)) {
          d.drawFastVLine(x + TILE - 1, y, TILE, TFT_BLACK);
        }
        continue;
      }
      if (decorTile(col, row)) {
        // Grass shades the dirt directly underneath it.
        const bool underGrass = !cloud && grassTile(col, row + 1);
        if (underGrass) {
          drawScaled(d, col * TILE - cameraX, rowTop(row, screenH), 16, 16,
                     sfbDirtShadow, false, TILE, SCALE);
        }
        drawSkyShade(d, col, row, cameraX, screenH,
                     cloud ? sfbCloudBackground : sfbDirt, underGrass);
        continue;
      }
      const int8_t arrow = arrowAt(col, row);
      if (arrow == ARROW_NONE) continue;
      const bool grassy = (level->grassy[col] >> row) & 1u;
      drawScaled(d, col * TILE - cameraX, rowTop(row, screenH), 16, 16,
                 (cloud ? whiteArt : grassy ? grassyArt : arrowArt)[arrow],
                 false, TILE, SCALE);
    }
  }
  drawWood(d, cameraX, screenH);
  for (uint8_t i = 0; i < level->spotCount; ++i) {
    if (level->spots[i][1] != 0) continue;  // only the lowest row has pits
    drawScaled(d, level->spots[i][0] * TILE - cameraX, rowTop(0, screenH), 16,
               16, sfbSafePit, false, TILE, SCALE);
  }
}

// A bean with its bottom-left at (x, bottom): x on screen, bottom in the world.
void drawBean(TFT_eSPI& d, int16_t x, int16_t bottom, bool flip = false) {
  drawScaled(d, x, bottom - sfbBeanHeight, sfbBeanWidth, sfbBeanHeight, sfbBean,
             flip, sfbBeanHeight, 1);
}

// A copy of a 16 x 16 picture turned clockwise about its middle.
void turnTile(const uint16_t* art, float angle, uint16_t* out) {
  const float c = cosf(angle);
  const float s = sinf(angle);
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      const float dx = x - 7.5f;
      const float dy = y - 7.5f;
      const int sx = static_cast<int>(floorf(c * dx + s * dy + 8.0f));
      const int sy = static_cast<int>(floorf(-s * dx + c * dy + 8.0f));
      out[y * 16 + x] = sx < 0 || sx >= 16 || sy < 0 || sy >= 16
                            ? SFB_TRANSPARENT
                            : pgm_read_word(&art[sy * 16 + sx]);
    }
  }
}

// An item with its bottom-left at (x, bottom): x on screen, bottom in the
// world. The 16 px picture is centered on the item.
void drawItem(TFT_eSPI& d, const Item& it, int16_t x, int16_t bottom) {
  const int16_t s = itemSize(it);
  const uint16_t* art =
      it.kind == ItemKind::Ball ? sfbTennisBall : sfbCardboardBox;
  uint16_t turned[16 * 16];
  if (it.kind == ItemKind::Ball && it.angle != 0) {
    turnTile(art, it.angle, turned);
    art = turned;
  }
  drawScaled(d, x + s / 2 - 8, bottom - s / 2 - 8, 16, 16, art, false, 16, 1);
}

// A sprite dissolving: of every 16 pixels only `level` are drawn, in a fixed
// pattern. (x, y) is its top left: x on screen, y in the world.
void drawDissolved(TFT_eSPI& d, int16_t x, int16_t y, int16_t w, int16_t h,
                   const uint16_t* pixels, bool flip, uint8_t level) {
  constexpr uint8_t ORDER[4][4] = {
      {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  y -= gCameraY;
  if (pixels == nullptr || y + h <= gClipTop || y >= gClipBottom) return;
  for (int16_t dy = 0; dy < h; ++dy) {
    for (int16_t dx = 0; dx < w; ++dx) {
      if (ORDER[dy % 4][dx % 4] >= level) continue;
      const uint16_t color =
          pgm_read_word(&pixels[dy * w + (flip ? w - 1 - dx : dx)]);
      if (color != SFB_TRANSPARENT) d.drawPixel(x + dx, y + dy, color);
    }
  }
}

// Little stars over a stunned enemy; `top` is the world y of its head.
void drawStun(TFT_eSPI& d, int16_t centerX, int16_t top) {
  const int16_t y = top - gCameraY - 3;
  const int16_t swing = (millis() / 120) % 2 == 0 ? 0 : 3;
  for (int8_t i = -1; i <= 1; ++i) {
    d.fillRect(centerX + i * 7 + swing - 2, y - (i == 0 ? 2 : 0), 3, 3,
               TFT_YELLOW);
  }
}

// Placeholder art for the vine, until there is a picture for it.
void drawVines(TFT_eSPI& d, int16_t cameraX) {
  constexpr uint16_t STEM = 0x0480;
  for (const auto& n : beans) {
    if (n.state != BeanState::Vine) continue;
    const int16_t x = n.col * TILE - cameraX;
    if (x + TILE < 0 || x > d.width()) continue;
    const int16_t foot = static_cast<int16_t>(n.y) - gCameraY;
    const int16_t tip = static_cast<int16_t>(n.top) - gCameraY;
    for (int16_t y = foot; y > tip; y -= 8) {
      if (y < 0 || y - 8 > d.height()) continue;
      const int16_t part = min<int16_t>(8, y - tip);
      d.fillRect(x + 6, y - part, 4, part, STEM);
      const bool left = ((foot - y) / 8) % 2 == 0;
      d.fillEllipse(x + (left ? 3 : 12), y - 4, 3, 2, TFT_GREEN);
    }
  }
}

// The golden eggs collected so far, sitting in a nest drawn at (x, y). The
// front of the nest is drawn again over them so they sit inside it.
void drawNestEggs(TFT_eSPI& d, int16_t x, int16_t y) {
  int16_t count = 0;  // over the whole level
  for (const uint8_t got : goldGot) count += __builtin_popcount(got);
  if (count == 0 || sfbNest == nullptr) return;
  constexpr int16_t FRONT = 12;  // first nest row in front of the eggs
  const int16_t step = count > 1 ? min<int16_t>(11, 22 / (count - 1)) : 0;
  const int16_t left = x + (NEST_W - EGG_SIZE - step * (count - 1)) / 2;
  for (int16_t i = 0; i < count; ++i) {
    drawScaled(d, left + i * step, y + FRONT - EGG_SIZE + 3, 16, 16, sfbGoldEgg,
               false, EGG_SIZE, 1);
  }
  drawScaled(d, x, y + FRONT, NEST_W, NEST_H - FRONT, sfbNest + FRONT * NEST_W,
             false, NEST_H - FRONT, 1);
}

// A copy of a tile at 40% brightness.
void darkenTile(const uint16_t* art, uint16_t* out) {
  for (int i = 0; i < TILE * TILE; ++i) {
    const uint16_t color = pgm_read_word(&art[i]);
    if (color == SFB_TRANSPARENT) {
      out[i] = color;
      continue;
    }
    const uint16_t r = (color >> 11) * 2 / 5;
    const uint16_t g = ((color >> 5) & 0x3F) * 2 / 5;
    const uint16_t b = (color & 0x1F) * 2 / 5;
    out[i] = (r << 11) | (g << 5) | b;
  }
}

void drawGlowingEgg(TFT_eSPI& d, int16_t x, int16_t top, const uint16_t* art,
                    uint16_t glow);

// Golden eggs of this level saved by an earlier finish, counted over all its
// areas like the ones at the top of the screen. Those show silver in the level.
uint8_t gSavedGolds = 0;
uint16_t gSilverEgg[TILE * TILE];

// The golden egg picture with its color taken out.
void makeSilverEgg() {
  if (sfbGoldEgg == nullptr) return;
  for (int i = 0; i < TILE * TILE; ++i) {
    const uint16_t color = pgm_read_word(&sfbGoldEgg[i]);
    if (color == SFB_TRANSPARENT) {
      gSilverEgg[i] = color;
      continue;
    }
    // Brightness, 0 to 63.
    const uint16_t light = ((color >> 11) * 2 * 3 + ((color >> 5) & 0x3F) * 6 +
                            (color & 0x1F) * 2) /
                           10;
    gSilverEgg[i] = ((light >> 1) << 11) | (light << 5) |
                    min<uint16_t>(31, (light >> 1) + 2);  // a little blue
  }
}

// True if golden egg `i` of the area being played was saved before.
bool goldSaved(uint8_t i) {
  const int area = areaNow();
  int place = i;
  for (const Level& main : LEVELS) {
    if (area == 0 || level < main.subs || level >= main.subs + main.subCount) {
      continue;
    }
    place += main.goldCount;
    for (int before = 0; before < area - 1; ++before) {
      place += main.subs[before].goldCount;
    }
    break;
  }
  return place < 8 && ((gSavedGolds >> place) & 1);
}

const uint16_t* goldArt(uint8_t i) {
  return goldSaved(i) ? gSilverEgg : sfbGoldEgg;
}

void drawBoxesAndEggs(TFT_eSPI& d, int16_t cameraX) {
  const int16_t screenW = d.width();
  // Eggs first: one pushing out of a box is covered by the box art.
  for (const auto& e : eggs) {
    if (e.state == EggState::None) continue;
    const int16_t ex = static_cast<int16_t>(e.x) - cameraX;
    if (ex + EGG_SIZE < 0 || ex > screenW) continue;
    if (e.state == EggState::Idle &&
        (e.kind == EggKind::Gold || e.kind == EggKind::Infinity)) {
      const bool gold = e.kind == EggKind::Gold;
      const bool silver = gold && goldSaved(e.timer);
      drawGlowingEgg(d, ex, static_cast<int16_t>(e.y) - EGG_SIZE,
                     gold ? goldArt(e.timer) : sfbInfinityEgg,
                     gold && !silver ? 0xFFE0 : TFT_WHITE);
      continue;
    }
    const uint16_t* art = e.kind == EggKind::Gold       ? goldArt(e.timer)
                          : e.kind == EggKind::Infinity ? sfbInfinityEgg
                          : e.kind == EggKind::Blue     ? sfbBlueEgg
                          : e.kind == EggKind::Green ? sfbGreenEgg
                          : e.kind == EggKind::Coin  ? sfbCoin
                                                     : sfbEgg;
    if (e.state == EggState::Hop) art = sfbEggCracking;
    if (e.state == EggState::Open) art = sfbEggOpen;
    if (e.kind == EggKind::Watch && e.state != EggState::Open) {
      drawScaled(d, ex, static_cast<int16_t>(e.y) - WATCH_H, WATCH_W, WATCH_H,
                 sfbPocketWatch, false, WATCH_H, 1);
      continue;
    }
    drawScaled(d, ex, static_cast<int16_t>(e.y) - EGG_SIZE, 16, 16, art, false,
               EGG_SIZE, 1);
  }
  for (const auto& n : beans) {
    if (n.state != BeanState::Emerging && n.state != BeanState::Free) continue;
    drawBean(d, n.col * TILE - cameraX, static_cast<int16_t>(n.y));
  }
  for (const auto& b : boxes) {
    if (b.broken) continue;
    const int16_t bx = b.x - cameraX;
    if (bx + b.w < 0 || bx > screenW) continue;
    // A used coin brick is the brick darkened like a used mystery box.
    const bool coinBrick =
        b.kind == BoxKind::Coin || b.kind == BoxKind::Hidden;
    if (b.kind == BoxKind::Hidden && b.bump > 0) {
      drawScaled(d, bx, b.y - TILE - 2 * (7 - b.bump), 16, 16, sfbCoin, false,
                 16, 1);
    }
    uint16_t dark[TILE * TILE];
    const bool darkened = coinBrick && b.used && sfbBox != nullptr;
    if (darkened) darkenTile(sfbBox, dark);
    const uint16_t* art = darkened ? dark
                          : b.kind == BoxKind::Plain || coinBrick
                              ? sfbBox
                              : (b.kind == BoxKind::Nest
                                     ? sfbNest
                                     : (b.used ? sfbMysteryOff : sfbMystery));
    drawScaled(d, bx, b.y - b.bump, b.w, b.h, art, false, b.h, 1);
    if (b.kind == BoxKind::Nest) drawNestEggs(d, bx, b.y);
  }
}

// A rare egg in its 16 px cell (x on screen, top in the world): it swells and
// shrinks inside a dotted halo that grows and fades with it.
void drawGlowingEgg(TFT_eSPI& d, int16_t x, int16_t top, const uint16_t* art,
                    uint16_t glow) {
  constexpr uint32_t PULSE_MS = 1200;
  constexpr int16_t MAX_SIZE = 19;
  if (art == nullptr) return;
  const float pulse =
      0.5f + 0.5f * sinf((millis() % PULSE_MS) * 2.0f * PI / PULSE_MS);

  const int16_t cx = x + EGG_SIZE / 2;
  const int16_t cy = top + EGG_SIZE / 2 - gCameraY;
  const float radius = 9.0f + 4.0f * pulse;
  const int16_t reach = static_cast<int16_t>(radius) + 2;
  for (int16_t dy = -reach; dy <= reach; ++dy) {
    const int16_t y = cy + dy;
    if (y < gClipTop || y >= gClipBottom || y < 0 || y >= d.height()) continue;
    for (int16_t dx = -reach; dx <= reach; ++dx) {
      // A little taller than wide, like the egg.
      const float far = sqrtf(dx * dx + dy * dy * 0.8f);
      if (far > radius) continue;
      // Half the pixels near the egg, a quarter further out.
      const bool lit = far < radius - 3.0f ? ((cx + dx + y) & 1) == 0
                                           : ((cx + dx) & 1) == 0 && (y & 1) == 0;
      if (lit) d.drawPixel(cx + dx, y, glow);
    }
  }

  const int16_t size = EGG_SIZE - 1 + static_cast<int16_t>(pulse * 4.0f);
  const int16_t n = min(size, MAX_SIZE);
  uint16_t scaled[MAX_SIZE * MAX_SIZE];
  for (int16_t py = 0; py < n; ++py) {
    for (int16_t px = 0; px < n; ++px) {
      scaled[py * n + px] = pgm_read_word(
          &art[(py * EGG_SIZE / n) * EGG_SIZE + px * EGG_SIZE / n]);
    }
  }
  drawScaled(d, cx - n / 2, top + EGG_SIZE / 2 - n / 2, n, n, scaled, false, n,
             1);
}

void drawGoldEggs(TFT_eSPI& d, int16_t cameraX, int16_t screenH) {
  for (uint8_t i = 0; i < level->goldCount; ++i) {
    if (goldTaken[i]) continue;
    const int16_t x = level->golds[i][0] * TILE - cameraX;
    if (x + EGG_SIZE + 8 < 0 || x - 8 > d.width()) continue;
    drawGlowingEgg(d, x, rowTop(level->golds[i][1], screenH), goldArt(i),
                   goldSaved(i) ? TFT_WHITE : 0xFFE0);
  }
  for (uint8_t i = 0; i < level->infinityCount; ++i) {
    if (infinityTaken[i]) continue;
    const int16_t x = level->infinities[i][0] * TILE - cameraX;
    if (x + EGG_SIZE + 8 < 0 || x - 8 > d.width()) continue;
    drawGlowingEgg(d, x, rowTop(level->infinities[i][1], screenH),
                   sfbInfinityEgg, TFT_WHITE);
  }
  for (uint16_t i = 0; i < level->coinCount; ++i) {
    if (coinTaken[i]) continue;
    const int16_t x = level->coins[i][0] * TILE - cameraX;
    if (x + TILE < 0 || x > d.width()) continue;
    drawScaled(d, x, rowTop(level->coins[i][1], screenH), 16, 16, sfbCoin,
               false, TILE, SCALE);
  }
  for (uint8_t i = 0; i < level->greenCount; ++i) {
    if (greenTaken[i]) continue;
    const int16_t x = level->greens[i][0] * TILE - cameraX;
    if (x + EGG_SIZE < 0 || x > d.width()) continue;
    drawScaled(d, x, rowTop(level->greens[i][1], screenH), 16, 16, sfbGreenEgg,
               false, EGG_SIZE, 1);
  }
}

void drawHeart(TFT_eSPI& d, int16_t x, int16_t y, uint16_t color) {
  d.fillCircle(x + 3, y + 3, 3, color);
  d.fillCircle(x + 8, y + 3, 3, color);
  d.fillTriangle(x, y + 4, x + 11, y + 4, x + 5, y + 11, color);
}

struct Hud {
  uint32_t exitHeldMs;
  uint32_t pauseHeldMs;
  bool levelRecord;  // the level time would be a new best
  bool totalRecord;  // and the run's total would be
  bool fullRun;      // the run began at level 1, so its total is shown
  uint32_t speedLeftMs;
  int hp;
  int lives;
  bool blink;  // hide the bird this frame (just hurt)
  bool gliding;
  bool climbing;
  float sink;  // how far the bird is drawn below its feet line right now
  uint32_t levelMs;  // time on this level
  uint32_t totalMs;  // time since the first level
  bool dropReady;    // letting go of crouch now sets the carried item down
  uint8_t goldSlots;  // golden eggs in this level
  uint8_t goldMask;   // bit i set: the i-th from the left has been collected
  uint32_t timeLeftMs;  // of the pocket watch
};

// A hurt bird wears a bandage: a short slanted white strip across its wing.
// Draws it over the frame `art`, w wide, whose top left is at (left, top):
// left on screen, top in the world.
void drawBandage(TFT_eSPI& d, const uint16_t* art, int16_t w, int16_t left,
                 int16_t top, bool flip) {
  struct Wing {
    const uint16_t* art;
    int8_t x;  // the middle of the wing in that picture
    int8_t y;
  };
  const Wing wings[] = {{sfbBird, 5, 19},   {sfbWalk0, 8, 17},
                        {sfbWalk1, 9, 16},  {sfbWalk2, 15, 18},
                        {sfbWalk3, 11, 17}, {sfbWalk4, 7, 17},
                        {sfbWalk5, 8, 17},  {sfbWalk6, 17, 19},
                        {sfbWalk7, 15, 18}, {sfbDuck, 11, 4},
                        {sfbDive, 10, 6}};
  for (const auto& wing : wings) {
    if (art == nullptr || wing.art != art) continue;
    constexpr int8_t STRIP[6][2] = {{-3, -2}, {-2, -1}, {-1, -1},
                                    {0, 0},   {1, 1},   {2, 1}};
    for (const auto& dot : STRIP) {
      const int16_t x = wing.x + dot[0];
      d.drawFastVLine(left + (flip ? w - 1 - x : x) * BIRD_SCALE,
                      top + (wing.y + dot[1]) * BIRD_SCALE - gCameraY,
                      2 * BIRD_SCALE, TFT_WHITE);
    }
    return;
  }
}

// m:ss.t, e.g. 1:05.3
void formatTime(char* out, size_t size, uint32_t ms) {
  const uint32_t tenths = ms / 100;
  snprintf(out, size, "%lu:%02lu.%lu", static_cast<unsigned long>(tenths / 600),
           static_cast<unsigned long>((tenths / 10) % 60),
           static_cast<unsigned long>(tenths % 10));
}

// Terrain is drawn with the bird's feet sunk into the grass, but boxes are
// flat 2D art, so the bird stands right on top of them without the sink.
float targetSink(const Player& p, int16_t screenH) {
  const float landing = landingY(p, screenH);
  const float box = boxSurface(p.x, PLAYER_W, p.y, SUPPORT_OVERLAP);
  return (landing >= 0 && box < 1e8f && fabsf(box - landing) < 0.5f)
             ? 0.0f
             : static_cast<float>(BIRD_SINK);
}

// A MagiCcoon whose body starts at screen x `mx`.
void drawMage(TFT_eSPI& d, const Mage& m, int16_t mx) {
  if (!m.active || m.state == MageState::Gone) return;
  const bool fire = m.firing > 0;
  const uint16_t* art = fire ? sfbMageFire : sfbMage;
  const int16_t w = fire ? MAGE_FIRE_ART_W : MAGE_ART_W;
  // The art faces left, and the firing arm sticks out in front.
  int16_t left = mx - (MAGE_ART_W - MAGE_W) / 2;
  if (!m.facingRight) left -= w - MAGE_ART_W;
  const int16_t top = static_cast<int16_t>(m.y) - MAGE_ART_H;
  if (m.state == MageState::Here) {
    drawScaled(d, left, top, w, MAGE_ART_H, art, m.facingRight, MAGE_ART_H, 1);
  } else {
    const int done = MAGE_FADE_TICKS - m.timer;
    const int shown =
        m.state == MageState::FadeIn ? done : MAGE_FADE_TICKS - done;
    drawDissolved(d, left, top, w, MAGE_ART_H, art, m.facingRight,
                  shown * 16 / MAGE_FADE_TICKS);
  }
  if (fire && m.state == MageState::Here && sfbMageBlast != nullptr) {
    // The glow loads in column by column, from the right of the art (the
    // staff's side) to the left.
    const int elapsed = MAGE_FIRE_TICKS - m.firing;
    const int shown = min<int>(
        MAGE_GLOW_W, (elapsed + 1) * MAGE_GLOW_W / MAGE_CHARGE_TICKS);
    uint16_t glow[MAGE_GLOW_W * MAGE_GLOW_H];
    for (int y = 0; y < MAGE_GLOW_H; ++y) {
      for (int x = 0; x < MAGE_GLOW_W; ++x) {
        const int i = y * MAGE_GLOW_W + x;
        glow[i] = x >= MAGE_GLOW_W - shown ? pgm_read_word(&sfbMageBlast[i])
                                           : SFB_TRANSPARENT;
      }
    }
    const int16_t gx = m.facingRight ? left + w - 2 : left - MAGE_GLOW_W + 2;
    drawScaled(d, gx, static_cast<int16_t>(m.y) - 21, MAGE_GLOW_W, MAGE_GLOW_H,
               glow, m.facingRight, MAGE_GLOW_H, 1);
  }
  if (m.hasKey) {  // held up over its head, fading along with it
    const int16_t keyLeft = mx + (MAGE_W - KEY_ART_W) / 2;
    const int16_t keyTop = top - KEY_H + 2;
    if (m.state == MageState::Here) {
      drawScaled(d, keyLeft, keyTop, KEY_ART_W, KEY_H, sfbKey, m.facingRight,
                 KEY_H, 1);
    } else {
      const int done = MAGE_FADE_TICKS - m.timer;
      const int shown =
          m.state == MageState::FadeIn ? done : MAGE_FADE_TICKS - done;
      drawDissolved(d, keyLeft, keyTop, KEY_ART_W, KEY_H, sfbKey, m.facingRight,
                    shown * 16 / MAGE_FADE_TICKS);
    }
  }
  if (m.stun > 0) {
    drawStun(d, mx + MAGE_W / 2, static_cast<int16_t>(m.y) - MAGE_H);
  }
}

void drawBoss(TFT_eSPI& d, int16_t cameraX) {
  if (boss.eggOut) {
    drawGlowingEgg(d, static_cast<int16_t>(boss.eggX) - cameraX,
                   static_cast<int16_t>(boss.eggY) - EGG_SIZE, sfbGoldEgg,
                   0xFFE0);
  }
  if (!boss.active) return;
  // Its health, under the timers.
  for (uint8_t i = 0; i < BOSS_HITS; ++i) {
    const int16_t x = d.width() / 2 - 8 * BOSS_HITS + 16 * i + 1;
    d.fillRect(x, 17, 14, 6, i < BOSS_HITS - boss.hits ? 0xFEA0 : 0x4208);
    d.drawRect(x, 17, 14, 6, TFT_BLACK);
  }
  if (boss.state == BossState::Gone) return;
  // Flickering while it cannot be hurt.
  if (millis() < boss.invulnUntil && (millis() / 80) % 2 == 0) return;
  // The wings beat faster as it gets ready to dive, and rest while it is dazed.
  const uint32_t beat = boss.state == BossState::Aim ? 60 : 150;
  const uint16_t* art =
      boss.state == BossState::Dazed || (gAnimMs / beat) % 2 != 0 ? sfbOwlDown
                                                                  : sfbOwlUp;
  int16_t left = static_cast<int16_t>(boss.x) - cameraX -
                 (BOSS_ART_W - BOSS_W) / 2;
  if (boss.state == BossState::Aim) left += (boss.timer / 2) % 2 == 0 ? -2 : 2;
  const int16_t top = static_cast<int16_t>(boss.y) - BOSS_ART_H + 2;
  if (boss.state == BossState::Appear || boss.state == BossState::Vanish) {
    const int shown = boss.state == BossState::Appear
                          ? BOSS_FADE_TICKS - boss.timer
                          : boss.timer;
    drawDissolved(d, left, top, BOSS_ART_W, BOSS_ART_H, art, false,
                  shown * 16 / BOSS_FADE_TICKS);
  } else {
    drawScaled(d, left, top, BOSS_ART_W, BOSS_ART_H, art, false, BOSS_ART_H, 1);
  }
  if (boss.state == BossState::Dazed || boss.state == BossState::Summon) {
    drawStun(d, static_cast<int16_t>(boss.x) - cameraX + BOSS_W / 2, top + 4);
  }
}

void drawBlast(TFT_eSPI& d, const Blast& b, int16_t cameraX) {
  if (b.life == 0 || sfbMageRing == nullptr) return;
  // The ring, centered in a tile so it can be turned the way it flies.
  uint16_t tile[16 * 16];
  uint16_t turned[16 * 16];
  for (auto& pixel : tile) pixel = SFB_TRANSPARENT;
  for (int y = 0; y < RING_H; ++y) {
    for (int x = 0; x < RING_W; ++x) {
      tile[(y + (16 - RING_H) / 2) * 16 + x + (16 - RING_W) / 2] =
          pgm_read_word(&sfbMageRing[y * RING_W + x]);
    }
  }
  turnTile(tile, atan2f(b.vy, b.vx) - PI, turned);  // the art flies left
  drawScaled(d, static_cast<int16_t>(b.x) - 8 - cameraX,
             static_cast<int16_t>(b.y) - 8, 16, 16, turned, false, 16, 1);
}

// What the gorilla in the secret level's sublevel has to say, in a bubble over
// its head while the bird is near.
void drawGorillaSpeech(TFT_eSPI& d, const Player& p, const Gorilla* gorillas,
                       int16_t cameraX) {
  if (LEVEL_COUNT <= STAR_LEVEL) return;
  const Level& main = LEVELS[STAR_LEVEL];
  if (level < main.subs || level >= main.subs + main.subCount) return;
  constexpr const char* LINES[] = {
      "Thank you for saving me", "but the princes--Wait,",
      "wrong game! Your eggs are", "in another nest..."};
  constexpr int16_t W = 25 * 6 + 8;  // the longest line in the 6 px font
  constexpr int16_t H = 4 * 10 + 6;
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    const Gorilla& g = gorillas[i];
    if (!g.alive || fabsf(p.x - g.x) > 7 * TILE ||
        fabsf(p.y - g.y) > 5 * TILE) {
      continue;
    }
    const int16_t middle =
        static_cast<int16_t>(g.x) + GORILLA_W / 2 - cameraX;
    const int16_t head = static_cast<int16_t>(g.y) - GORILLA_H - gCameraY;
    const int16_t left = constrain(middle - W / 2, 2, d.width() - W - 2);
    const int16_t top = max<int16_t>(30, head - H - 8);  // under the HUD
    d.fillRoundRect(left, top, W, H, 5, TFT_WHITE);
    d.drawRoundRect(left, top, W, H, 5, TFT_BLACK);
    d.fillTriangle(middle - 4, top + H - 1, middle + 4, top + H - 1, middle,
                   top + H + 5, TFT_WHITE);
    d.setTextFont(1);
    d.setTextSize(1);
    d.setTextDatum(TC_DATUM);
    d.setTextColor(TFT_BLACK, TFT_WHITE);
    for (int line = 0; line < 4; ++line) {
      d.drawString(LINES[line], left + W / 2, top + 4 + 10 * line);
    }
    return;
  }
}

// Text smaller than the built-in font: 3 x 5 pixel letters, centered on x.
// It only has the letters the button hint needs.
void drawTinyText(TFT_eSPI& d, const char* text, int16_t x, int16_t y,
                  uint16_t color) {
  struct Glyph {
    char letter;
    uint16_t bits;  // five rows of three, the top row highest
  };
  constexpr Glyph GLYPHS[] = {
      {'H', 0b101101111101101}, {'o', 0b000000111101111},
      {'l', 0b010010010010010}, {'d', 0b001001111101111},
      {'2', 0b111001111100111}, {'3', 0b111001111001111},
      {':', 0b000010000010000}, {'h', 0b100100111101101},
      {'e', 0b111101111100111}, {'p', 0b000111101111100},
      {'q', 0b000111101111001}, {'u', 0b000000101101111},
      {'i', 0b010000010010010}, {'t', 0b010111010010011}};
  x -= strlen(text) * 4 / 2;
  for (; *text != '\0'; ++text, x += 4) {
    for (const Glyph& glyph : GLYPHS) {
      if (glyph.letter != *text) continue;
      for (int bit = 0; bit < 15; ++bit) {
        if ((glyph.bits >> (14 - bit)) & 1) {
          d.drawPixel(x + bit % 3, y + bit / 3, color);
        }
      }
    }
  }
}

void drawFrame(TFT_eSPI& d, const Player& p, const Gorilla* gorillas,
               int16_t cameraX, int16_t cameraY, int16_t screenH,
               const Hud& hud) {
  gCameraY = cameraY;
  drawSky(d, cameraX);

  drawGround(d, cameraX, screenH);
  drawBoxesAndEggs(d, cameraX);
  drawGoldEggs(d, cameraX, screenH);
  drawVines(d, cameraX);
  for (const auto& it : items) {
    if (it.state != ItemState::Free) continue;
    drawItem(d, it, static_cast<int16_t>(it.x) - cameraX,
             static_cast<int16_t>(it.y));
  }
  for (const auto& q : particles) {
    if (q.life == 0) continue;
    d.fillRect(static_cast<int16_t>(q.x) - cameraX,
               static_cast<int16_t>(q.y) - gCameraY, 3, 3, q.color);
  }

  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    const Gorilla& g = gorillas[i];
    if (!g.alive) continue;
    const int16_t gx = static_cast<int16_t>(g.x) - cameraX;
    if (gx + GORILLA_W < 0 || gx > d.width()) continue;
    drawScaled(d, gx, static_cast<int16_t>(g.y) - GORILLA_H + GORILLA_SINK,
               GORILLA_W, GORILLA_H, g.red ? sfbRedGorilla : sfbGorilla, false,
               GORILLA_H, 1);
    if (g.stun > 0) {
      drawStun(d, gx + GORILLA_W / 2, static_cast<int16_t>(g.y) - GORILLA_H);
    }
  }

  for (const auto& r : rats) {
    if (!r.active) continue;
    const int16_t rx = static_cast<int16_t>(r.x) - cameraX;
    if (rx + RAT_W < 0 || rx > d.width()) continue;
    drawScaled(d, rx, static_cast<int16_t>(r.y) - RAT_H + RAT_SINK, RAT_W, RAT_H, sfbRat,
               !r.facingRight, RAT_H, 1);  // the art faces right
    if (r.stun > 0) {
      drawStun(d, rx + RAT_W / 2, static_cast<int16_t>(r.y) - RAT_H);
    }
  }

  for (const auto& f : foxes) {
    if (!f.active) continue;
    const int16_t fx = static_cast<int16_t>(f.x) - cameraX;
    if (fx + FOX_W < 0 || fx > d.width()) continue;
    // It crouches while winding up to pounce. The art faces left.
    const bool crouched = f.state == FoxState::Windup;
    const int16_t w = crouched ? FOX_CROUCH_W : FOX_W;
    const int16_t h = crouched ? FOX_CROUCH_H : FOX_H;
    drawScaled(d, fx + (FOX_W - w) / 2,
               static_cast<int16_t>(f.y) - h + FOX_SINK, w, h,
               crouched ? sfbFoxPounce : sfbFox, f.facingRight, h, 1);
    if (f.stun > 0) {
      drawStun(d, fx + FOX_W / 2, static_cast<int16_t>(f.y) - FOX_H);
    }
  }

  for (uint8_t i = 0; i < FROG_MAX; ++i) {
    const Frog& f = frogs[i];
    if (!f.active) continue;
    const int16_t fx = static_cast<int16_t>(f.x) - cameraX;
    if (fx + FROG_W + 3 < 0 || fx - 3 > d.width()) continue;
    // The art faces left. Each frog puffs out of step with the others.
    const uint16_t* art = sfbFrog;
    int16_t w = FROG_W;
    int16_t h = FROG_H;
    int16_t left = fx;
    if (f.airborne || f.dashVx != 0) {
      art = sfbFrogLeaping;
      w = 24;
      h = 25;
      left = fx - 1;
    } else if ((gAnimMs / FROG_PUFF_MS + i) % 2 != 0) {
      art = sfbFrogPuffed;
      w = 25;
      if (!f.facingRight) left = fx + FROG_W - w;  // the throat swells forward
    }
    drawScaled(d, left, static_cast<int16_t>(f.y) - h, w, h, art,
               f.facingRight, h, 1);
    if (f.stun > 0) {
      drawStun(d, fx + FROG_W / 2, static_cast<int16_t>(f.y) - FROG_H);
    }
  }

  for (const auto& m : mages) {
    const int16_t mx = static_cast<int16_t>(m.x) - cameraX;
    const int16_t reach = MAGE_FIRE_ART_W + MAGE_GLOW_W;
    if (mx + reach < 0 || mx - reach > d.width()) continue;
    drawMage(d, m, mx);
  }
  drawBoss(d, cameraX);
  for (const auto& b : blasts) drawBlast(d, b, cameraX);
  for (const auto& k : keys) {
    if (!k.active) continue;
    drawScaled(d, static_cast<int16_t>(k.x) - cameraX -
                      (KEY_ART_W - KEY_W) / 2,
               static_cast<int16_t>(k.y) - KEY_H, KEY_ART_W, KEY_H, sfbKey, false,
               KEY_H, 1);
  }

  for (const auto& c : corpses) {
    if (!c.active) continue;
    const int16_t cx = static_cast<int16_t>(c.x) - cameraX;
    if (cx + c.w < 0 || cx > d.width()) continue;
    drawScaled(d, cx, static_cast<int16_t>(c.y) - c.h, c.w, c.h, c.art,
               c.vx < 0, c.h, 1, true);
  }

  // Shadow on the surface below the bird while airborne; it shrinks as the
  // bird gets higher so the landing spot is easy to judge.
  if (!p.onGround && !hud.climbing) {
    const float sy = landingY(p, screenH);
    if (sy >= 0) {
      const float height = max(0.0f, sy - p.y);
      const int16_t rx = max<int16_t>(
          4, static_cast<int16_t>(PLAYER_W / 2 - height / 12));
      const int16_t cx = static_cast<int16_t>(p.x + PLAYER_W / 2) - cameraX;
      // The bird's feet are drawn BIRD_SINK below its surface; match that.
      d.fillEllipse(cx, static_cast<int16_t>(sy + targetSink(p, screenH)) - 1 - gCameraY, rx, 3,
                    0x2104);
    }
  }

  // Walk cycle: left foot forward/up/forward/post/post2, then the same for the right foot (stand is the 16 px
  // StandStill art, the walk frames are 32 px wide).
  const uint16_t* const walk[WALK_FRAME_COUNT] = {
      sfbWalk1, sfbWalk0, sfbWalk4, sfbWalk5,   // left foot: up, forward, post, post 2
      sfbWalk3, sfbWalk2, sfbWalk6, sfbWalk7};  // right foot: up, forward, post, post 2
  const uint16_t* art = sfbBird;
  int16_t artW = 32;
  int16_t artH = 32;
  if (hud.gliding) {
    art = sfbDive;  // floating
    artW = sfbDiveWidth;
    artH = sfbDiveHeight;
  } else if (p.ducking) {
    art = sfbDuck;  // used on the ground and in the air
    artW = sfbDuckWidth;
    artH = sfbDuckHeight;
  } else if (!p.onGround) {
    art = sfbWalk1;  // foot tucked up while airborne
  } else if (fabsf(p.vx) > 0.3f) {
    art = walk[static_cast<int>(p.stride) % WALK_FRAME_COUNT];
  } else {
    artW = 16;  // StandStill
  }
  for (const auto& it : items) {  // carried: behind the bird's back
    if (it.state != ItemState::Carried || hud.blink || hud.dropReady) continue;
    drawItem(d, it,
             static_cast<int16_t>(p.x) - cameraX + (p.facingRight ? -9 : 9),
             static_cast<int16_t>(p.y) - (p.ducking ? 4 : 9));
  }
  if (gKeysHeld > 0 && !hud.blink) {  // a key rides on the bird's back
    drawScaled(d,
               static_cast<int16_t>(p.x) - cameraX + (p.facingRight ? -16 : 7),
               static_cast<int16_t>(p.y) - (p.ducking ? 18 : 24), KEY_ART_W, KEY_H,
               sfbKey, !p.facingRight, KEY_H, 1);
  }
  if (!hud.blink) {
    // Drawn at full size; only the crouch hitbox (DUCK_H) is one block tall.
    const int16_t destH = artH * BIRD_SCALE;
    const int16_t left = static_cast<int16_t>(p.x) -
                         (artW - 16) * BIRD_SCALE / 2 - cameraX;
    const int16_t top = static_cast<int16_t>(p.y + hud.sink) - destH;
    drawScaled(d, left, top, artW, artH, art, !p.facingRight, destH,
               BIRD_SCALE);
    if (hud.hp < PLAYER_MAX_HP) {
      drawBandage(d, art, artW, left, top, !p.facingRight);
    }
  }
  // Ready to be set down: held out in front of the bird instead.
  for (const auto& it : items) {
    if (it.state != ItemState::Carried || hud.blink || !hud.dropReady) continue;
    const int16_t ahead = p.facingRight ? PLAYER_W - 4 : 4 - itemSize(it);
    drawItem(d, it, static_cast<int16_t>(p.x) - cameraX + ahead,
             static_cast<int16_t>(p.y) - (p.ducking ? 0 : 6));
  }
  for (const auto& n : beans) {  // a carried bean rides on the bird's back
    if (n.state != BeanState::Carried || hud.blink) continue;
    drawBean(d,
             static_cast<int16_t>(p.x) - cameraX + (p.facingRight ? -6 : 7),
             static_cast<int16_t>(p.y) - (p.ducking ? 7 : 9), !p.facingRight);
  }

  drawGorillaSpeech(d, p, gorillas, cameraX);

  // Hearts (top right) and powerup timers (top left).
  for (int i = 0; i < PLAYER_MAX_HP; ++i) {
    drawHeart(d, d.width() - 14 * (PLAYER_MAX_HP - i) - 2, 4,
              i < hud.hp ? TFT_RED : 0x4208);
  }
  // The level's golden eggs, under the hearts: dark until each is collected.
  // They are in the order they lie in the level, left to right.
  if (hud.goldSlots > 0 && sfbGoldEgg != nullptr) {
    uint16_t dark[EGG_SIZE * EGG_SIZE];
    darkenTile(sfbGoldEgg, dark);
    for (uint8_t i = 0; i < hud.goldSlots; ++i) {
      // drawScaled takes world y, so add the camera offset back.
      drawScaled(d, d.width() - 2 - 15 * (hud.goldSlots - i), 18 + gCameraY, 16,
                 16, (hud.goldMask >> i) & 1 ? sfbGoldEgg : dark, false,
                 EGG_SIZE, 1);
    }
  }
  // Infinity eggs, left of the golden ones: only how many have been found.
  if (infinityCount > 0) {
    char countText[6];
    snprintf(countText, sizeof(countText), "%d", infinityCount);
    d.setTextFont(1);
    d.setTextSize(1);
    d.setTextDatum(TR_DATUM);
    d.setTextColor(TFT_WHITE);
    const int16_t right =
        d.width() - 4 - (hud.goldSlots > 0 ? 15 * hud.goldSlots + 2 : 0);
    d.drawString(countText, right, 22);
    drawScaled(d, right - 17 - d.textWidth(countText), 18 + gCameraY, 16, 16,
               sfbInfinityEgg, false, EGG_SIZE, 1);
  }
  // Coins collected.
  {
    char coinText[8];
    snprintf(coinText, sizeof(coinText), "%u", coinCount);
    d.setTextFont(1);
    d.setTextSize(1);
    d.setTextDatum(TR_DATUM);
    d.setTextColor(TFT_WHITE);
    const int16_t right = d.width() - 14 * PLAYER_MAX_HP - 6;  // by the hearts
    d.drawString(coinText, right, 6);
    drawScaled(d, right - 17 - d.textWidth(coinText), 2 + gCameraY, 16, 16,
               sfbCoin, false, 16, 1);
  }
  // Lives left (top left): the bird's head, x, and how many.
  {
    char livesText[12];
    snprintf(livesText, sizeof(livesText), "x %d", hud.lives);
    // drawScaled takes world y, so add the camera offset back.
    drawScaled(d, 4, 2 + gCameraY, 16, 12, sfbBird, false, 12, 1);
    d.setTextFont(1);
    d.setTextSize(1);
    d.setTextDatum(TL_DATUM);
    d.setTextColor(hud.lives >= 3   ? 0x04A0  // a darker green
                   : hud.lives == 2 ? TFT_YELLOW
                                    : TFT_RED);
    d.drawString(livesText, 23, 5);
  }
  const int16_t barY = 16;
  if (hud.speedLeftMs > 0) {
    d.fillRect(4, barY, 42, 8, TFT_BLACK);
    d.drawRect(4, barY, 42, 8, TFT_WHITE);
    d.fillRect(6, barY + 2, 38 * hud.speedLeftMs / BOOST_MS, 4, TFT_CYAN);
  }
  if (hud.timeLeftMs > 0) {  // under the speed bar
    d.fillRect(4, barY + 10, 42, 8, TFT_BLACK);
    d.drawRect(4, barY + 10, 42, 8, TFT_WHITE);
    d.fillRect(6, barY + 12, 38 * hud.timeLeftMs / BOOST_MS, 4, TFT_YELLOW);
  }

  // Timers (top center): this level, and the whole run if it began at level 1.
  // A time is green while it would still be a new best.
  {
    char level[16], total[16];
    formatTime(level, sizeof(level), hud.levelMs);
    formatTime(total, sizeof(total), hud.totalMs);
    const char* const parts[] = {"Lvl ", level, "  Total ", total};
    const int colors[] = {
        TFT_WHITE, hud.levelRecord ? TFT_GREEN : TFT_WHITE, TFT_WHITE,
        hud.totalRecord ? TFT_GREEN : TFT_WHITE};
    d.setTextFont(1);
    d.setTextSize(1);
    d.setTextDatum(TL_DATUM);
    int16_t w = 6;
    const int shown = hud.fullRun ? 4 : 2;  // without the total, or with
    for (int i = 0; i < shown; ++i) w += d.textWidth(parts[i]);
    int16_t x = d.width() / 2 - w / 2;
    d.fillRect(x, 2, w, 12, TFT_BLACK);
    d.drawRect(x - 1, 1, w + 2, 14, TFT_WHITE);
    x += 3;
    for (int i = 0; i < shown; ++i) {
      d.setTextColor(colors[i], TFT_BLACK);
      d.drawString(parts[i], x, 4);
      x += d.textWidth(parts[i]);
    }
  }

  // What holding the buttons does, along the bottom.
  drawTinyText(d, "Hold 2: help    Hold 3: quit", d.width() / 2,
               d.height() - 7, TFT_WHITE);

  // How far along a hold is.
  const bool quitting = hud.exitHeldMs >= EXIT_SHOW_MS;
  if (quitting || hud.pauseHeldMs >= EXIT_SHOW_MS) {
    const uint32_t heldMs = quitting ? hud.exitHeldMs : hud.pauseHeldMs;
    const int16_t w = d.width() - 40;
    d.fillRoundRect(20, 28, w, 22, 4, TFT_BLACK);
    d.drawRoundRect(20, 28, w, 22, 4, TFT_WHITE);
    d.fillRect(24, 42, (w - 8) * min<uint32_t>(heldMs, EXIT_HOLD_MS) /
                           EXIT_HOLD_MS, 4, TFT_YELLOW);
    d.setTextFont(1);
    d.setTextSize(1);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.setTextDatum(TC_DATUM);
    d.drawString(quitting ? "Keep holding BTN3 to quit"
                          : "Keep holding BTN2 to pause",
                 d.width() / 2, 32);
  }
}

void initGorillas(Gorilla* g, int16_t screenH) {
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    if (i >= level->gorillaCount) {
      g[i] = {0, 0, 0, 0, 1, false, false, 0, 0};
      continue;
    }
    const int16_t col = level->gorillas[i][0];
    const int16_t row = level->gorillas[i][1];
    const float x = col * TILE + (TILE - GORILLA_W) / 2.0f;
    const float y = static_cast<float>(spawnY(row, screenH));
    g[i] = {x, y, 0, x, static_cast<int8_t>(i % 2 == 0 ? 1 : -1),
            level->gorillas[i][2] != 0, true, y, row};
    // Drawn on top of another in the map: it starts on that one's head.
    for (uint8_t j = 0; j < i; ++j) {
      if (level->gorillas[j][0] == col && level->gorillas[j][1] == row - 1) {
        g[i].carrier = j + 1;
        g[i].y = g[i].groundY = g[j].y - GORILLA_H;
      }
    }
  }
}

// True if an intact brick or mystery box fills the cell.
bool boxAt(int16_t col, int16_t row, int16_t screenH) {
  for (const auto& b : boxes) {
    if (!b.broken && b.kind != BoxKind::Nest && b.x == col * TILE &&
        b.y == rowTop(row, screenH)) {
      return true;
    }
  }
  return false;
}

// While floating, enemies have a smaller bird to hit: its lower middle.
constexpr float GLIDE_HIT_H = 16.0f;
constexpr float GLIDE_HIT_INSET = 3.0f;  // off each side
bool gGliding = false;  // floating this tick

float enemyHitTop(const Player& p) {
  const float height = boxHeight(p);
  return p.y + BIRD_SINK - (gGliding ? min(height, GLIDE_HIT_H) : height);
}

float enemyHitInset() { return gGliding ? GLIDE_HIT_INSET : 0.0f; }

bool enemyOverlapX(const Player& p, float x, float w) {
  return p.x + PLAYER_W - enemyHitInset() > x && p.x + enemyHitInset() < x + w;
}

float gBirdPrevY = 0;   // the bird's y before this tick's movement
bool gStomped = false;  // an enemy was stomped this tick

// True if the bird came down this tick onto a head at height `top`. It goes by
// how far the bird moved, not by vy: landing on the ground in the same tick, or
// bouncing off another enemy, changes vy first.
bool cameDownOn(const Player& p, float top) {
  return p.y > gBirdPrevY + 0.01f && gBirdPrevY + BIRD_SINK <= top + STOMP_REACH;
}

float gStompApex = 0;  // how high a boost off the last stomp goes (world y)

// The speed that takes the bird from where it is up to gStompApex.
float stompBoostVelocity(const Player& p) {
  // A jump at speed s rises s*s / (2 g) - s / 2 in whole ticks.
  constexpr float JUMP_HEIGHT =
      JUMP_VELOCITY * JUMP_VELOCITY / (2 * GRAVITY) + JUMP_VELOCITY / 2;
  const float rise = max(0.0f, p.y - gStompApex);
  static_assert(JUMP_HEIGHT > 0, "a jump goes up");
  return -(GRAVITY / 2 + sqrtf(GRAVITY * GRAVITY / 4 + 2 * GRAVITY * rise));
}

// Bounce off an enemy whose feet are at `feet`.
void stompBounce(Player& p, float feet) {
  constexpr float JUMP_HEIGHT =
      JUMP_VELOCITY * JUMP_VELOCITY / (2 * GRAVITY) + JUMP_VELOCITY / 2;
  gStompApex = feet - TILE - JUMP_HEIGHT;
  p.vy = STOMP_BOUNCE;
  p.onGround = false;
  gStomped = true;
  audioPlayTone(990, 30);
}

bool bodyBlocked(float x, float y, int16_t w, int16_t h, ArrowDir moving,
                 int16_t screenH);
const Item* cardboardAt(float x, float y, int16_t s, const Item* self);

// Whether a rat stepping to nextX would walk into a gorilla's side.
bool gorillaInRatsWay(const Gorilla* gorillas, const Rat& r, float nextX) {
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    const Gorilla& g = gorillas[i];
    if (!g.alive || nextX + RAT_W <= g.x || nextX >= g.x + GORILLA_W ||
        r.y <= g.groundY - GORILLA_H || r.y - RAT_H >= g.groundY - 1.0f) {
      continue;
    }
    if ((g.x + GORILLA_W / 2.0f > r.x + RAT_W / 2.0f) == (nextX > r.x)) {
      return true;
    }
  }
  return false;
}

// A gorilla stepping to nextX shoves the cardboard boxes, loose keys and rats
// in its way along ahead of it. False, moving nothing, if one of them cannot go.
bool gorillaPush(const Gorilla& a, float nextX, int16_t screenH) {
  if (nextX == a.x) return true;
  const bool right = nextX > a.x;
  const ArrowDir way = right ? ARROW_RIGHT : ARROW_LEFT;
  // Judged from the ground, so a little hop does not step over anything.
  const auto inWay = [&](float x, float y, int16_t w, int16_t h) {
    return y > a.groundY - GORILLA_H && y - h < a.groundY - 1.0f &&
           x + w > nextX && x < nextX + GORILLA_W &&
           (x + w / 2.0f > nextX + GORILLA_W / 2.0f) == right;
  };
  const auto ahead = [&](int16_t w) {
    return right ? nextX + GORILLA_W : nextX - w;
  };
  const auto pushable = [&](const Item& it) {
    return it.state == ItemState::Free && it.kind == ItemKind::Cardboard &&
           !it.thrown && inWay(it.x, it.y, CARDBOARD_SIZE, CARDBOARD_SIZE);
  };
  const auto loose = [&](const Key& k) {
    return k.active && k.rat == 0 && inWay(k.x, k.y, KEY_W, KEY_H);
  };
  const auto shoved = [&](const Rat& r) {
    return r.active && inWay(r.x, r.y, RAT_W, RAT_H);
  };

  for (const auto& it : items) {
    if (!pushable(it)) continue;
    const float to = ahead(CARDBOARD_SIZE);
    const Item* other = cardboardAt(to, it.y, CARDBOARD_SIZE, &it);
    if (bodyBlocked(to, it.y, CARDBOARD_SIZE, CARDBOARD_SIZE, way, screenH) ||
        (other != nullptr &&
         other != cardboardAt(it.x, it.y, CARDBOARD_SIZE, &it))) {
      return false;
    }
  }
  for (const auto& k : keys) {
    if (loose(k) && bodyBlocked(ahead(KEY_W), k.y, KEY_W, KEY_H, way, screenH)) {
      return false;
    }
  }
  for (const auto& r : rats) {
    if (shoved(r) &&
        bodyBlocked(ahead(RAT_W), r.y, RAT_W, RAT_H, way, screenH)) {
      return false;
    }
  }
  for (auto& r : rats) {
    if (shoved(r)) r.x = ahead(RAT_W);
  }
  for (auto& it : items) {
    if (!pushable(it)) continue;
    it.x = ahead(CARDBOARD_SIZE);
    it.vx = 0;
  }
  for (auto& k : keys) {
    if (!loose(k)) continue;
    k.x = ahead(KEY_W);
    k.vx = 0;
  }
  return true;
}

// ---- Stacks of gorillas -----------------------------------------------------
// Gorillas stand on each other like cardboard boxes: the bottom one walks and
// hops, and the ones above ride it.

// True if a tile or box is anywhere in the w x h area with its bottom at y.
bool areaFilled(float x, float y, int16_t w, int16_t h, int16_t screenH) {
  for (int16_t col = columnAt(x); col <= columnAt(x + w - 0.01f); ++col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      if (rowTop(row, screenH) < y - 1.0f && rowBottom(row, screenH) > y - h &&
          (solidTile(col, row) || boxAt(col, row, screenH))) {
        return true;
      }
    }
  }
  return false;
}

// A box or key (a block wide, left side x, bottom y) with its middle over a
// one-block hole lines up with it, so that it drops in. True if it did.
bool slipIntoHole(float& x, float y, int16_t screenH) {
  const int16_t col = columnAt(x + TILE / 2.0f);
  if (fabsf(x - col * TILE) < 0.01f) return false;  // lined up already
  const auto ground = [&](int16_t c) {
    const float top = surfaceBelow(c * TILE, TILE, y, 4.0f, screenH);
    return top >= 0 && top < y + 4.0f;
  };
  const auto side = [&](int16_t c) {
    return ground(c) || areaFilled(c * TILE, y, TILE, TILE, screenH);
  };
  if (ground(col) || !side(col - 1) || !side(col + 1)) return false;
  x = col * TILE;
  return true;
}

// The same for a gorilla standing or sliding over a hole that has a floor: it
// still never steps into a bottomless one.
void gorillaIntoHole(Gorilla& a, int16_t screenH) {
  const int16_t col = columnAt(a.x + GORILLA_W / 2.0f);
  const int16_t under = a.homeRow - 1;
  const auto filled = [&](int16_t c, int16_t row) {
    return solidTile(c, row) || boxAt(c, row, screenH);
  };
  if (filled(col, under) || filled(col, a.homeRow) ||
      !(filled(col - 1, under) || filled(col - 1, a.homeRow)) ||
      !(filled(col + 1, under) || filled(col + 1, a.homeRow))) {
    return;
  }
  for (int16_t row = under - 1; row >= 0; --row) {
    if (!filled(col, row)) continue;
    a.x = col * TILE - GORILLA_INSET;
    a.falling = true;
    a.vy = 0;
    a.knockVx = 0;
    return;
  }
}

// How many gorillas are piled on gorilla i.
uint8_t gorillasAbove(const Gorilla* g, uint8_t i, uint8_t depth = 0) {
  uint8_t most = 0;
  for (uint8_t j = 0; j < MAX_GORILLAS && depth < MAX_GORILLAS; ++j) {
    if (j != i && g[j].alive && g[j].carrier == i + 1) {
      most = max<uint8_t>(most, 1 + gorillasAbove(g, j, depth + 1));
    }
  }
  return most;
}

void dropGorilla(Gorilla& a) {
  a.carrier = 0;
  a.falling = true;
  a.vy = 0;
  a.knockVx = 0;
}

// A thrown box knocks gorilla i off whatever it stands on, and those on it
// drop. With a block right above its head it cannot pop up: it is shoved one
// block along instead.
void knockGorilla(Gorilla* g, uint8_t i, float vx, int16_t screenH) {
  for (uint8_t j = 0; j < MAX_GORILLAS; ++j) {
    if (g[j].alive && g[j].carrier == i + 1) dropGorilla(g[j]);
  }
  Gorilla& a = g[i];
  const int16_t above =
      static_cast<int16_t>(floorf((screenH - (a.y - 2)) / TILE)) + 1;
  bool ceiling = false;
  for (int16_t col = columnAt(a.x + GORILLA_INSET);
       col <= columnAt(a.x + GORILLA_INSET + GORILLA_BODY - 0.01f); ++col) {
    if (solidTile(col, above) || boxAt(col, above, screenH)) ceiling = true;
  }
  dropGorilla(a);  // it lands again at once if there is still ground under it
  a.stun = STUN_TICKS;
  if (!ceiling) {
    a.vy = -3.0f;
    a.knockVx = vx;
    return;
  }
  const float x = a.x + (vx > 0 ? TILE : -TILE);
  if (x >= 0 && x + GORILLA_W <= worldW() &&
      !areaFilled(x + GORILLA_INSET, a.y, GORILLA_BODY, GORILLA_BODY,
                  screenH)) {
    a.x = x;
  }
}

// One tick through the air, until it lands on a gorilla or on the ground.
void fallGorilla(Gorilla* g, uint8_t i, int16_t screenH) {
  Gorilla& a = g[i];
  a.vy = min(a.vy + GRAVITY, MAX_FALL);
  if (a.knockVx != 0) {
    const float x = a.x + a.knockVx;
    if (x >= 0 && x + GORILLA_W <= worldW() &&
        !areaFilled(x + GORILLA_INSET, a.y, GORILLA_BODY, GORILLA_BODY,
                    screenH)) {
      a.x = x;
    } else {
      a.knockVx = 0;
    }
  }
  const float prevY = a.y;
  a.y += a.vy;
  if (a.vy < 0) return;
  for (uint8_t j = 0; j < MAX_GORILLAS; ++j) {
    const Gorilla& o = g[j];
    const float head = o.y - GORILLA_H;
    if (j == i || !o.alive || o.falling || o.knockVx != 0 ||
        prevY > head + 1.0f || a.y < head ||
        fabsf(o.x - a.x) > GORILLA_W / 2.0f) {
      continue;
    }
    a.carrier = j + 1;
    a.rideDx = a.x - o.x;
    a.y = a.groundY = head;
    a.vy = 0;
    a.falling = false;
    return;
  }
  // The highest tile or box under it that it has not already fallen past.
  const int16_t left = columnAt(a.x + GORILLA_INSET);
  const int16_t right =
      columnAt(a.x + GORILLA_INSET + GORILLA_BODY - 0.01f);
  for (int16_t row = MAX_ROWS - 1; row >= 0; --row) {
    const float top = rowTop(row, screenH);
    if (top < prevY - 4.0f || top > a.y) continue;
    if (!solidTile(left, row) && !boxAt(left, row, screenH) &&
        !solidTile(right, row) && !boxAt(right, row, screenH)) {
      continue;
    }
    a.y = a.groundY = top;
    a.homeRow = row + 1;
    a.homeX = a.x;  // it patrols around where it landed
    a.vy = 0;
    a.falling = false;
    return;
  }
  if (a.y > screenH + FALL_RESET_DEPTH) a.alive = false;
}

void updateGorillas(Gorilla* g, Player& p, int16_t screenH) {
  const float playerX = p.x + PLAYER_W / 2.0f;
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    Gorilla& a = g[i];
    if (!a.alive) continue;
    const float wasY = a.y;
    const bool stunned = a.stun > 0;
    if (a.carrier != 0) {
      const Gorilla& under = g[a.carrier - 1];
      const float x = under.x + a.rideDx;
      const float y = under.y - GORILLA_H;
      if (under.alive && !under.falling && fabsf(x - a.x) <= 8.0f &&
          fabsf(y - a.y) <= 8.0f) {
        a.x = x;
        a.y = a.groundY = y;
        a.vy = 0;
        if (stunned && !gTimeStopped) --a.stun;
      } else if (!gTimeStopped) {
        dropGorilla(a);  // what it stood on is gone
      }
    }
    if (a.carrier != 0) {
      // riding: nothing more to do
    } else if (a.falling) {
      if (!gTimeStopped) {
        if (stunned) --a.stun;
        fallGorilla(g, i, screenH);
        if (!a.alive) continue;
      }
    } else {
    float nextX = a.x;
      const uint8_t tall = gorillasAbove(g, i);
      if (gTimeStopped) {
        // Frozen where it is.
      } else if (stunned) {
        --a.stun;
        nextX = constrain(a.x + a.knockVx, 0.0f,
                          static_cast<float>(worldW() - GORILLA_W));
        slowKnock(a.knockVx);
      } else if (a.red) {
      const float dx = playerX - (a.x + GORILLA_W / 2.0f);
      if (dx > CHASE_SPEED) {
        nextX += CHASE_SPEED;
      } else if (dx < -CHASE_SPEED) {
        nextX -= CHASE_SPEED;
      }
    } else {
      nextX += a.dir * PATROL_SPEED;
      if (nextX > a.homeX + PATROL_RANGE) a.dir = -1;
      if (nextX < a.homeX - PATROL_RANGE) a.dir = 1;
    }
    // Gorillas never step into a pit or up onto a platform: both feet-edges
      // must stay over ground at their home level.
    const int16_t leftCol = columnAt(nextX);
    const int16_t rightCol = columnAt(nextX + GORILLA_W - 0.01f);
      const auto support = [&](int16_t col) {
        return solidTile(col, a.homeRow - 1) ||
               boxAt(col, a.homeRow - 1, screenH);
      };
      if (!gTimeStopped && support(leftCol) && support(rightCol) &&
          !solidTile(leftCol, a.homeRow) && !solidTile(rightCol, a.homeRow) &&
          !boxAt(leftCol, a.homeRow, screenH) &&
          !boxAt(rightCol, a.homeRow, screenH) &&
          (tall == 0 || !areaFilled(nextX, a.groundY - GORILLA_H, GORILLA_W,
                                    tall * GORILLA_H, screenH)) &&
          gorillaPush(a, nextX, screenH)) {
      a.x = nextX;
      } else if (!gTimeStopped && stunned && a.knockVx != 0 &&
                 !support(columnAt(nextX + GORILLA_W / 2.0f)) &&
                 !areaFilled(nextX + GORILLA_INSET, a.y, GORILLA_BODY,
                             GORILLA_BODY, screenH)) {
        a.x = nextX;
        a.falling = true;
        a.vy = 0;
        continue;
      } else if (!gTimeStopped && !a.red && !stunned) {
      a.dir = -a.dir;
    }

      if (!gTimeStopped) {
        if (!stunned && a.y >= a.groundY && a.vy >= 0 &&
            random(GORILLA_HOP_ONE_IN) == 0) {
      a.vy = GORILLA_HOP_VELOCITY;
    }
    a.vy += GRAVITY;
    a.y += a.vy;
    if (a.y >= a.groundY) {
      a.y = a.groundY;
      a.vy = 0;
          gorillaIntoHole(a, screenH);
        }
      }
    }

    // Stomp: landing on a gorilla's head from above kills it and bounces.
    const float feet = p.y + BIRD_SINK;
    const float headTop = a.y - GORILLA_H + GORILLA_SINK;
    const bool overlapX = enemyOverlapX(p, a.x, GORILLA_W);
    // A hopping gorilla may have risen into the bird, so its old head counts.
    const float wasHeadTop = wasY - GORILLA_H + GORILLA_SINK;
    if (overlapX && feet >= headTop &&
        cameDownOn(p, max(headTop, wasHeadTop))) {
      a.alive = false;
      stompBounce(p, a.y);
      continue;
    }

    // Any other bump pushes the player away from the gorilla.
    const float playerTop = enemyHitTop(p);
    const float gorillaBottom = a.y + GORILLA_SINK;
    if (!stunned && !gTimeStopped && overlapX && feet > headTop &&
        playerTop < gorillaBottom) {
      const bool pushRight =
          p.x + PLAYER_W / 2.0f >= a.x + GORILLA_W / 2.0f;
      const float beforePush = p.x;
      p.x = pushRight ? a.x + GORILLA_W : a.x - PLAYER_W;
      p.vx = pushRight ? PUSH_SPEED : -PUSH_SPEED;
      p.running = false;
      p.x = constrain(p.x, 0.0f, static_cast<float>(worldW() - PLAYER_W));
      resolveWalls(p, beforePush, screenH);
    }
  }
}

void initObjects(int16_t screenH) {
  clearParticles();
  for (auto& n : beans) n.state = BeanState::None;
  for (auto& it : items) it.state = ItemState::None;
  for (uint8_t i = 0; i < level->itemCount; ++i) {
    const ItemKind kind =
        level->items[i][2] != 0 ? ItemKind::Ball : ItemKind::Cardboard;
    const int16_t size = kind == ItemKind::Ball ? BALL_SIZE : CARDBOARD_SIZE;
    items[i] = {ItemState::Free,
                kind,
                level->items[i][0] * TILE + (TILE - size) / 2.0f,
                static_cast<float>(spawnY(level->items[i][1], screenH)),
                0,
                0,
                false,
                true};
  }
  for (auto& c : corpses) c.active = false;
  bumpedBox = nullptr;
  for (auto& taken : goldTaken) taken = false;
  goldCount = 0;
  for (auto& taken : infinityTaken) taken = false;
  infinityCount = 0;
  for (auto& taken : coinTaken) taken = false;
  for (auto& taken : greenTaken) taken = false;
  for (uint16_t i = 0; i < SPECIAL_SLOTS; ++i) {
    eggs[i] = {EggState::None, 0, 0, 0, 0, 0, false, EggKind::Red};
    rats[i] = {false, 0, 0, 0, true};
  }
  uint16_t specials = 0;
  for (uint16_t i = 0; i < BOX_SLOTS; ++i) {
    if (i < level->boxCount) {
      const int16_t* spawn = level->boxes[i];
      boxes[i] = {spawn[0], static_cast<int16_t>(screenH - spawn[1] - BOX_SIZE),
                  BOX_SIZE, BOX_SIZE,
                  spawn[2] < 0    ? BoxKind::Hidden
                  : spawn[2] == 3 ? BoxKind::Coin
                  : spawn[2] == 2 ? BoxKind::Bean
                  : spawn[2]    ? BoxKind::Mystery
                                : BoxKind::Plain,
                  spawn[2] < 0, false, 0, 0};
      if (spawn[2] > 0) boxes[i].slot = specials++;
    } else {
      boxes[i] = {0, 0, BOX_SIZE, BOX_SIZE, BoxKind::Plain, true, false, 0};
    }
  }
  // Eggs, rats and beans placed in the map take the slots after the boxes'.
  for (auto& k : keys) k.active = false;
  uint8_t placedKeys = 0;
  for (uint16_t i = 0; i < level->looseCount; ++i) {
    const int16_t col = level->loose[i][0];
    const float bottom = spawnY(level->loose[i][1], screenH);
    // red, blue, rotten, rat, watch, bean, key
    const int16_t type = level->loose[i][2];
    const uint16_t slot = specials++;
    if (type == 6) {
      const float x = col * TILE + (TILE - KEY_W) / 2.0f;
      keys[placedKeys++] = {true, x, bottom, 0, x, bottom};
    } else if (type == 5) {
      beans[slot] = {BeanState::Free, col, bottom, 0, bottom, false, 0};
    } else if (type == 3) {
      rats[slot] = {true, col * TILE + (TILE - RAT_W) / 2.0f, bottom, 0, false};
      rats[slot].asleep = true;
    } else {
      // A rotten egg looks like any red one until the bird comes near.
      eggs[slot] = {EggState::Idle,
                    static_cast<float>(col * TILE),
                    bottom,
                    0,
                    bottom,
                    0,
                    type == 2,
                    type == 1   ? EggKind::Blue
                    : type == 4 ? EggKind::Watch
                                : EggKind::Red};
    }
  }
  // Nests: bottom on the ground, centered over their column.
  for (uint8_t i = 0; i < level->nestCount; ++i) {
    const int16_t col = level->nests[i][0];
    const int16_t row = level->nests[i][1];
    boxes[BOX_MAX + i] = {
        static_cast<int16_t>(col * TILE + (TILE - NEST_W) / 2),
        static_cast<int16_t>(spawnY(row, screenH) - NEST_H + NEST_SINK),
        NEST_W, NEST_H,
        BoxKind::Nest, false, false, 0};
  }
  for (uint8_t i = 0; i < FROG_MAX; ++i) {
    if (i >= level->frogCount) {
      frogs[i] = {false, 0, 0, 0, false, false, 0, 0, 0, 0, 0, 0};
      continue;
    }
    const int16_t frogCol = level->frogs[i][0];
    const float frogX = frogCol * TILE + (TILE - FROG_W) / 2.0f;
    frogs[i] = {true,
                frogX,
                static_cast<float>(spawnY(level->frogs[i][1], screenH)),
                0, false, false, 0, 0, 0, frogX, frogX, 0};
  }
  for (auto& b : blasts) b.life = 0;
  for (auto& column : gOpened) column = 0;
  gKeysOwed = 0;
  for (uint8_t i = 0; i < MAGE_MAX; ++i) {
    mages[i] = {};
    if (i >= level->mageCount) continue;
    mages[i].active = true;
    mages[i].x = level->mages[i][0] * TILE + (TILE - MAGE_W) / 2.0f;
    mages[i].y = static_cast<float>(spawnY(level->mages[i][1], screenH));
    mages[i].state = MageState::Here;
    mages[i].timer = MAGE_STAY_TICKS;
    mages[i].shotWait = MAGE_FIRST_SHOT_TICKS;
    mages[i].hasKey = level->mages[i][2] != 0;
  }
  for (uint8_t i = 0; i < FOX_MAX; ++i) {
    if (i >= level->foxCount) {
      foxes[i] = {false, 0, 0, 0, 0, FoxState::Idle, 0, false};
      continue;
    }
    const int16_t foxCol = level->foxes[i][0];
    foxes[i] = {true, foxCol * TILE + (TILE - FOX_W) / 2.0f,
                static_cast<float>(spawnY(level->foxes[i][1], screenH)), 0, 0,
                FoxState::Idle, 0, false};
  }
  // Eggs already collected on this attempt do not come back.
  const int area = areaNow();
  for (uint8_t i = 0; i < level->goldCount; ++i) {
    goldTaken[i] = (goldGot[area] >> i) & 1;
    goldCount += goldTaken[i];
  }
  for (uint8_t i = 0; i < level->infinityCount; ++i) {
    infinityTaken[i] = (infinityPlacedGot[area] >> i) & 1;
  }
  infinityCount = infinityGot[area];
  for (uint8_t i = 0; i < level->greenCount; ++i) {
    greenTaken[i] = (greenGot[area] >> i) & 1;
  }
  for (uint16_t i = 0; i < level->boxCount; ++i) {
    Box& b = boxes[i];
    if (b.kind != BoxKind::Mystery) continue;
    const bool emptied =
        b.slot < LEVEL_MAX_SPECIALS &&
        (slotGot[area][b.slot / 8] >> (b.slot % 8)) & 1;
    const uint8_t gold = contentOf(b) == BoxContent::Gold ? hiddenGoldIn(b)
                                                          : 0xFF;
    if (emptied || (gold < level->goldCount && goldTaken[gold])) b.used = true;
  }
  boss = {};
  if (level->bossCol >= 0) {
    boss.active = true;
    boss.state = BossState::Appear;
    boss.timer = BOSS_FADE_TICKS;
    boss.x = level->bossCol * TILE + (TILE - BOSS_W) / 2.0f;
    boss.y = static_cast<float>(spawnY(level->bossRow, screenH));
    boss.floor = static_cast<float>(spawnY(level->startRow, screenH));
    // Its arena reaches to the first solid tiles either side of where it starts.
    int16_t left = level->bossCol;
    while (left > 0 && !solidTile(left - 1, level->bossRow)) --left;
    int16_t right = level->bossCol + 1;
    while (right < level->tiles && !solidTile(right, level->bossRow)) ++right;
    boss.left = left * TILE;
    boss.right = right * TILE;
  }
}

void hurtPlayer(Player& p, Status& st, uint32_t now, float fromX) {
  if (gTimeStopped || now < st.invulnUntil) return;
  --st.hp;
  st.invulnUntil = now + INVULN_MS;
  const bool pushRight = p.x + PLAYER_W / 2.0f >= fromX;
  p.vx = pushRight ? HURT_KNOCKBACK : -HURT_KNOCKBACK;
  p.vy = HURT_POP;
  p.onGround = false;
  p.running = false;
  audioPlayTone(180, 120);
}

// The bird touching an enemy that is w x h with its feet at (x, y): stomping
// from above kills it (returns true), anything else bites the bird.
bool touchEnemy(Player& p, Status& st, uint32_t now, float x, float y,
                float w, float h, bool stunned, float rose = 0) {
  const float top = y - h;
  const float pTop = enemyHitTop(p);
  const float pBottom = p.y + BIRD_SINK;
  const bool overlapX = enemyOverlapX(p, x, w);
  if (!overlapX || pBottom < top || pTop > y) return false;
  // An enemy that rose into the bird is judged by where its head was.
  if (cameDownOn(p, top + rose)) {
    stompBounce(p, y);
    return true;
  }
  if (!stunned) hurtPlayer(p, st, now, x + w / 2.0f);
  return false;
}

// A stunned rat or fox sliding back; walls and boxes stop it.
void slideKnocked(float& x, float y, float w, float& vx, int16_t screenH) {
  const float nextX = x + vx;
  const int16_t front = columnAt(vx > 0 ? nextX + w : nextX);
  const int16_t row = static_cast<int16_t>(floorf((screenH - (y - 2)) / TILE));
  if (!solidTile(front, row) && !boxAt(front, row, screenH) && nextX >= 0 &&
      nextX + w <= worldW()) {
    x = nextX;
  } else {
    vx = 0;
  }
  slowKnock(vx);
}

// What an egg or coin out of a box does for the player.
void takeEgg(EggKind kind, Status& st, uint32_t now, uint8_t gold) {
  if (kind == EggKind::Gold) {
    if (gold < level->goldCount && !goldTaken[gold]) {
      goldTaken[gold] = true;
      ++goldCount;
    }
  } else if (kind == EggKind::Infinity) {
    ++infinityCount;
  } else if (kind == EggKind::Coin) {
    ++coinCount;
  } else if (kind == EggKind::Blue) {
    st.speedBoostUntil = now + BOOST_MS;
  } else if (kind == EggKind::Watch) {
    // As long as a blue egg, but much shorter against the owl.
    st.timeStopUntil = now + (boss.active ? BOSS_WATCH_MS : BOOST_MS);
    gTimeStopped = true;
  } else if (kind == EggKind::Green) {
    ++st.lives;
  } else {
    st.hp = PLAYER_MAX_HP;
  }
  audioPlayTone(1320, 60);
}

// True if a frog at x could not be there: a wall or box where its body goes.
bool frogBlocked(float x, float y, int16_t screenH) {
  if (x < 0 || x + FROG_W > worldW()) return true;
  for (const float height : {2.0f, FROG_H - 2.0f}) {
    const int16_t row =
        static_cast<int16_t>(floorf((screenH - (y - height)) / TILE));
    for (const float side : {0.0f, FROG_W - 0.01f}) {
      const int16_t col = columnAt(x + side);
      if (solidTile(col, row) || boxAt(col, row, screenH)) return true;
    }
  }
  return false;
}

// True if a frog can dart along the ground to x `to`: level ground there and
// nothing in the way.
bool frogCanDash(const Frog& f, float to, int16_t screenH) {
  const float ground = surfaceBelow(to, FROG_W, f.y, 4.0f, screenH);
  if (ground < 0 || ground - f.y >= 4) return false;
  const float step = to > f.x ? 4.0f : -4.0f;
  for (float x = f.x; fabsf(to - x) > 4.0f; x += step) {
    if (frogBlocked(x + step, f.y, screenH)) return false;
  }
  return !frogBlocked(to, f.y, screenH);
}

// Starts one dart of a block (less if home is nearer) toward `side`, -1 or 1.
// False if it cannot go that way.
bool frogDart(Frog& f, float side, int16_t screenH) {
  float to = f.x + side * TILE;
  if ((f.homeX - f.x) * side > 0 && fabsf(f.homeX - f.x) < TILE) to = f.homeX;
  if (!frogCanDash(f, to, screenH)) return false;
  f.targetX = to;
  f.dashVx = side * FROG_DASH_SPEED;
  f.facingRight = side > 0;
  return true;
}

// Starts a sitting frog on its two darts: back toward home if it is away,
// otherwise whichever way has more room. False if there is nowhere to go.
bool frogDash(Frog& f, int16_t screenH) {
  float side;
  if (fabsf(f.x - f.homeX) > 2.0f) {
    side = f.homeX > f.x ? 1.0f : -1.0f;
  } else {
    f.homeX = f.x;
    side = random(2) == 0 ? -1.0f : 1.0f;
    if (!frogCanDash(f, f.x + side * 2 * TILE, screenH) &&
        (frogCanDash(f, f.x - side * 2 * TILE, screenH) ||
         !frogCanDash(f, f.x + side * TILE, screenH))) {
      side = -side;
    }
  }
  if (!frogDart(f, side, screenH)) {
    f.homeX = f.x;  // the way back is shut: this is home now
    return false;
  }
  f.dashesLeft = 1;
  return true;
}

void updateFrogs(Player& p, Status& st, uint32_t now, int16_t screenH) {
  const float playerX = p.x + PLAYER_W / 2.0f;
  for (auto& f : frogs) {
    if (!f.active) continue;
    if (gTimeStopped) {
      if (touchEnemy(p, st, now, f.x, f.y, FROG_W, FROG_H, true)) {
        f.active = false;
      }
      continue;
    }
    const float dx = playerX - (f.x + FROG_W / 2.0f);
    const float prevY = f.y;
    if (f.stun > 0) {
      --f.stun;
      slideKnocked(f.x, f.y, FROG_W, f.knockVx, screenH);
      f.homeX = f.x;  // knocked somewhere new
      f.dashVx = 0;
      f.dashesLeft = 0;
    } else if (f.dashVx != 0) {
      const float left = f.targetX - f.x;
      const bool arrives = fabsf(left) <= FROG_DASH_SPEED;
      const float nextX = f.x + (arrives ? left : f.dashVx);
      const float side = f.dashVx > 0 ? 1.0f : -1.0f;
      if (frogBlocked(nextX, f.y, screenH)) {
        f.dashVx = 0;
        f.dashesLeft = 0;
      } else {
        f.x = nextX;
        if (arrives) {
          f.dashVx = 0;
          f.dashGap = FROG_DASH_GAP;
          f.facingRight = side > 0;  // the second dart goes the same way
        }
      }
    } else if (f.dashesLeft > 0 && !f.airborne) {
      if (f.dashGap > 0) {
        --f.dashGap;
      } else {
        --f.dashesLeft;
        // No room: the second dart is dropped.
        frogDart(f, f.facingRight ? 1.0f : -1.0f, screenH);
      }
    }

    // Gravity always, so a frog falls if its brick breaks.
    f.vy = min(f.vy + GRAVITY, MAX_FALL);
    f.y += f.vy;
    if (f.vy < 0) {  // a low ceiling cuts the hop short
      const int16_t row = static_cast<int16_t>(
          floorf((screenH - (f.y - FROG_H)) / TILE));
      const int16_t col = columnAt(f.x + FROG_W / 2.0f);
      if (solidTile(col, row) || boxAt(col, row, screenH)) {
        f.y = prevY;
        f.vy = 0;
      }
    }
    const float surface = surfaceBelow(f.x, FROG_W, prevY, 4.0f, screenH);
    if (f.vy >= 0 && surface >= 0 && f.y >= surface) {
      f.y = surface;
      f.vy = 0;
      f.airborne = false;
    } else {
      f.airborne = true;
      f.wait = 0;
      f.dashVx = 0;
      f.dashesLeft = 0;
    }
    if (f.y > screenH + FALL_RESET_DEPTH) {
      f.active = false;
      continue;
    }

    const bool sitting = !f.airborne && f.stun == 0 && f.dashVx == 0 &&
                         f.dashesLeft == 0;
    if (sitting && f.cooldown > 0) {
      --f.cooldown;
      f.facingRight = dx > 0;
    } else if (sitting) {
      f.facingRight = dx > 0;
      bool hop = false;
      bool sideways = false;
      if (fabsf(dx) < FROG_NOTICE_DIST && fabsf(p.y - f.y) < 8 * TILE) {
        // 0 when frantic, 1 at the edge of noticing.
        const float away = constrain(
            (fabsf(dx) - FROG_FRANTIC_DIST) /
                (FROG_NOTICE_DIST - FROG_FRANTIC_DIST),
            0.0f, 1.0f);
        const float pause =
            FROG_SHORT_WAIT + away * (FROG_LONG_WAIT - FROG_SHORT_WAIT);
        if (++f.wait >= pause) {
          hop = true;
          sideways = random(FROG_SIDE_ONE_IN) == 0;
        }
      } else {
        f.wait = 0;
        hop = sideways = random(FROG_STROLL_ONE_IN) == 0;
      }
      if (hop) {
        f.wait = 0;
        const bool dashed = sideways && frogDash(f, screenH);
        // Left alone it only darts about; with the bird near it jumps whenever
        // it is not darting.
        const bool near = fabsf(dx) < FROG_NOTICE_DIST &&
                          fabsf(p.y - f.y) < 8 * TILE;
        if (!dashed && near) {
          f.vy = FROG_HOP_VELOCITY;
          f.airborne = true;
          f.cooldown = FROG_JUMP_COOLDOWN;
        }
      }
    }

    if (touchEnemy(p, st, now, f.x, f.y, FROG_W, FROG_H, f.stun > 0,
                   max(0.0f, prevY - f.y))) {
      f.active = false;
    }
  }
}

// Moves a faded-out MagiCcoon to a random place near where it was: on ground,
// with room for it, and not right on top of the bird. With no such place it
// stays where it is.
void teleportMage(Mage& m, const Player& p, int16_t screenH) {
  const int16_t fromCol = columnAt(m.x + MAGE_W / 2.0f);
  const int16_t fromRow = static_cast<int16_t>(lroundf((screenH - m.y) / TILE));
  const float playerX = p.x + PLAYER_W / 2.0f;
  float toX = m.x;
  float toY = m.y;
  int found = 0;
  for (int16_t dc = -MAGE_JUMP_COLS; dc <= MAGE_JUMP_COLS; ++dc) {
    if (abs(dc) < 2) continue;  // too close to look like a teleport
    for (int16_t dr = -MAGE_JUMP_ROWS; dr <= MAGE_JUMP_ROWS; ++dr) {
      const int16_t col = fromCol + dc;
      const int16_t row = fromRow + dr;
      if (row < 1 || row >= MAX_ROWS) continue;
      if (!solidTile(col, row - 1) && !boxAt(col, row - 1, screenH)) continue;
      const float x = col * TILE + (TILE - MAGE_W) / 2.0f;
      const float y = static_cast<float>(spawnY(row, screenH));
      if (x < 0 || x + MAGE_W > worldW()) continue;
      const float away = fabsf(playerX - (x + MAGE_W / 2.0f));
      if (away < 3 * TILE && fabsf(p.y - y) < 2 * TILE) continue;
      // Never so far that it would stop noticing the bird.
      if (away >= MAGE_RANGE_X || fabsf(p.y - y) >= MAGE_RANGE_Y) continue;
      bool room = true;  // two tiles high, and as wide as the body
      for (int16_t c = columnAt(x); c <= columnAt(x + MAGE_W - 0.01f); ++c) {
        for (int16_t r = row; r <= row + 1; ++r) {
          if (solidTile(c, r) || boxAt(c, r, screenH)) room = false;
        }
      }
      // Each place found so far is equally likely to be the one kept.
      if (room && random(++found) == 0) {
        toX = x;
        toY = y;
      }
    }
  }
  m.x = toX;
  m.y = toY;
  m.vy = 0;
}

// Starts a burst: its rings leave from the glow in front of the staff, all
// along one line, aimed where the bird is now.
void aimBurst(Mage& m, const Player& p) {
  const float x = m.facingRight ? m.x + MAGE_W + 18 : m.x - 18;
  const float y = m.y - 14;
  const float dx = p.x + PLAYER_W / 2.0f - x;
  const float dy = (enemyHitTop(p) + p.y) / 2.0f - y;
  const float length = max(1.0f, sqrtf(dx * dx + dy * dy));
  m.shotX = x;
  m.shotY = y;
  m.shotVx = dx / length * BLAST_SPEED;
  m.shotVy = dy / length * BLAST_SPEED;
  m.firing = MAGE_FIRE_TICKS;
}

// One ring of the burst.
void fireBlast(const Mage& m) {
  for (auto& b : blasts) {
    if (b.life > 0) continue;
    b = {m.shotX, m.shotY, m.shotVx, m.shotVy, BLAST_LIFE};
    audioPlayTone(1244, 50);
    return;
  }
}

// Blasts fly through every block and item; only the bird stops one.
void updateBlasts(Player& p, Status& st, uint32_t now) {
  if (gTimeStopped) return;
  constexpr float HALF = BLAST_HIT / 2.0f;
  for (auto& b : blasts) {
    if (b.life == 0) continue;
    --b.life;
    b.x += b.vx;
    b.y += b.vy;
    if (b.x < 0 || b.x > worldW()) {
      b.life = 0;
      continue;
    }
    if (enemyOverlapX(p, b.x - HALF, BLAST_HIT) &&
        b.y + HALF > enemyHitTop(p) && b.y - HALF < p.y + BIRD_SINK) {
      hurtPlayer(p, st, now, b.x - b.vx * 4);  // pushed the way it flew
      b.life = 0;
    }
  }
}

void updateMages(Player& p, Status& st, uint32_t now, int16_t screenH) {
  const float playerX = p.x + PLAYER_W / 2.0f;
  for (auto& m : mages) {
    if (!m.active) continue;
    if (gTimeStopped) {
      if (m.state == MageState::Here &&
          touchEnemy(p, st, now, m.x, m.y, MAGE_W, MAGE_H, true)) {
        m.active = false;
      }
      continue;
    }
    // Gravity, so it falls if its brick breaks.
    if (m.state != MageState::Gone) {
      const float prevY = m.y;
      m.vy = min(m.vy + GRAVITY, MAX_FALL);
      m.y += m.vy;
      const float surface = surfaceBelow(m.x, MAGE_W, prevY, 4.0f, screenH);
      if (surface >= 0 && m.y >= surface) {
        m.y = surface;
        m.vy = 0;
      }
      if (m.y > screenH + FALL_RESET_DEPTH) {
        m.active = false;
        continue;
      }
    }

    if (m.stun > 0) {  // no blasts or teleporting while stunned
      --m.stun;
      m.firing = 0;  // and a burst under way is lost
      slideKnocked(m.x, m.y, MAGE_W, m.knockVx, screenH);
    } else {
      const float dx = playerX - (m.x + MAGE_W / 2.0f);
      switch (m.state) {
        case MageState::Here:
          // It only acts with the bird around, so it does not wander off
          // from where the map put it before the bird gets there.
          if (fabsf(dx) >= MAGE_RANGE_X || fabsf(p.y - m.y) >= MAGE_RANGE_Y) {
            m.firing = 0;
            break;
          }
          if (m.timer > 0) --m.timer;
          if (m.shotWait > 0) --m.shotWait;
          if (m.firing > 0) {  // it holds still until the burst is out
            const int since = MAGE_FIRE_TICKS - m.firing - MAGE_CHARGE_TICKS;
            if (since >= 0 && since % MAGE_BURST_GAP == 0 &&
                since / MAGE_BURST_GAP < MAGE_BURST_SHOTS) {
              fireBlast(m);
            }
            --m.firing;
          } else if (m.timer == 0) {
            m.state = MageState::FadeOut;
            m.timer = MAGE_FADE_TICKS;
            audioPlayTone(466, 60);
          } else {
            m.facingRight = dx > 0;
            if (m.shotWait == 0) {
              aimBurst(m, p);
              // Longer than any visit, when this one gets no second burst.
              m.shotWait = m.visits == MAGE_DOUBLE_EVERY - 1 ? MAGE_SHOT_TICKS
                                                             : UINT8_MAX;
            }
          }
          break;
        case MageState::FadeOut:
          if (--m.timer == 0) {
            m.state = MageState::Gone;
            m.timer = MAGE_GONE_TICKS;
          }
          break;
        case MageState::Gone:
          if (--m.timer == 0) {
            teleportMage(m, p, screenH);
            m.facingRight = playerX > m.x + MAGE_W / 2.0f;
            m.state = MageState::FadeIn;
            m.timer = MAGE_FADE_TICKS;
            audioPlayTone(932, 60);
          }
          break;
        case MageState::FadeIn:
          if (--m.timer == 0) {
            m.visits = (m.visits + 1) % MAGE_DOUBLE_EVERY;
            m.state = MageState::Here;
            m.timer = MAGE_STAY_TICKS;
            m.shotWait = MAGE_FIRST_SHOT_TICKS;
          }
          break;
      }
    }

    if (m.state == MageState::Here &&
        touchEnemy(p, st, now, m.x, m.y, MAGE_W, MAGE_H, m.stun > 0)) {
      m.active = false;
    }
  }
  updateBlasts(p, st, now);
}

// Gorillas keep to one height, so one left on nothing gets a new one.
void settleGorillas(Gorilla* gorillas, int16_t screenH) {
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    Gorilla& g = gorillas[i];
    if (!g.alive || g.carrier != 0 || g.falling) continue;
    const int16_t under = g.homeRow - 1;
    const int16_t left = columnAt(g.x);
    const int16_t right = columnAt(g.x + GORILLA_W - 0.01f);
    if (solidTile(left, under) || boxAt(left, under, screenH) ||
        solidTile(right, under) || boxAt(right, under, screenH)) {
      continue;
    }
    float surface = surfaceBelow(g.x, GORILLA_W, g.groundY, 4.0f, screenH);
    if (surface < 0) surface = screenH + 2 * FALL_RESET_DEPTH;  // down a pit
    g.groundY = surface;
    g.homeRow = static_cast<int16_t>(lroundf((screenH - surface) / TILE));
  }
}

// ---- Bricks that blasts change ----------------------------------------------
enum class Conjured : uint8_t {
  Coin,
  GreenEgg,
  RedEgg,
  BlueEgg,
  Watch,
  Gorilla,
  RedGorilla,
  Fox,
  Cardboard,
  Ball,
  Count
};

// Turns the plain brick b into `what`. False, with the brick left alone, if
// there is no room for another of those.
bool conjure(Box& b, Conjured what, Gorilla* gorillas, int16_t screenH) {
  const float bottom = b.y + b.h;
  const float middle = b.x + b.w / 2.0f;
  const auto breakBrick = [&]() {
    burstBrick(b);
    b.broken = true;
  };
  switch (what) {
    case Conjured::Gorilla:
    case Conjured::RedGorilla:
      for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
        if (gorillas[i].alive) continue;
        breakBrick();
        const float x = middle - GORILLA_W / 2.0f;
        // It drops from where the brick was to whatever is below.
        float ground = surfaceBelow(x, GORILLA_W, bottom, 4.0f, screenH);
        if (ground < 0) ground = screenH + 2 * FALL_RESET_DEPTH;
        gorillas[i] = {x,
                       bottom,
                       0,
                       x,
                       static_cast<int8_t>(random(2) == 0 ? 1 : -1),
                       what == Conjured::RedGorilla,
                       true,
                       ground,
                       static_cast<int16_t>(lroundf((screenH - ground) / TILE))};
        return true;
      }
      return false;
    case Conjured::Fox:
      for (auto& f : foxes) {
        if (f.active) continue;
        breakBrick();
        f = {true, middle - FOX_W / 2.0f, bottom, 0, 0, FoxState::Idle, 0,
             false};
        return true;
      }
      return false;
    case Conjured::Cardboard:
    case Conjured::Ball:
      for (const auto& it : items) {
        if (it.state != ItemState::None) continue;
        breakBrick();
        popItem(b, what == Conjured::Ball ? ItemKind::Ball
                                          : ItemKind::Cardboard);
        return true;
      }
      return false;
    default:  // an egg or coin, left hanging where the brick was
      for (uint16_t i = LEVEL_MAX_SPECIALS; i < SPECIAL_SLOTS; ++i) {
        if (eggs[i].state != EggState::None) continue;
        breakBrick();
        const EggKind kind = what == Conjured::Coin       ? EggKind::Coin
                             : what == Conjured::GreenEgg ? EggKind::Green
                             : what == Conjured::RedEgg   ? EggKind::Red
                             : what == Conjured::BlueEgg  ? EggKind::Blue
                                                          : EggKind::Watch;
        eggs[i] = {EggState::Idle, middle - EGG_SIZE / 2.0f, bottom, 0, bottom,
                   0, false, kind};
        return true;
      }
      return false;
  }
}

// Now and then a ring flying through a plain brick turns it into something. The
// ring carries on either way.
void changeBricks(Gorilla* gorillas, int16_t screenH) {
  if (gTimeStopped) return;
  for (auto& blast : blasts) {
    if (blast.life == 0) continue;
    for (uint16_t i = 0; i < BOX_MAX; ++i) {
      Box& b = boxes[i];
      if (b.broken || b.kind != BoxKind::Plain) continue;
      if (blast.x < b.x || blast.x >= b.x + b.w || blast.y < b.y ||
          blast.y >= b.y + b.h) {
        continue;
      }
      if (blast.brick == i + 1) break;  // it has had its chance
      blast.brick = i + 1;
      const auto what = static_cast<Conjured>(
          random(static_cast<long>(Conjured::Count)));
      if (random(BLAST_CHANGE_ONE_IN) == 0 &&
          conjure(b, what, gorillas, screenH)) {
        settleGorillas(gorillas, screenH);  // any that stood on the brick
        audioPlayTone(1397, 100);
      }
      break;
    }
  }
}

// Opens the lock at (col, row): it, and all the chained wood joined to it,
// breaks apart.
void openLock(int16_t col, int16_t row, Gorilla* gorillas, int16_t screenH) {
  if (col >= LEVEL_MAX_LOCK_COLS) return;
  gOpened[col] |= 1u << row;
  const int16_t columns = min<int16_t>(level->tiles, LEVEL_MAX_LOCK_COLS);
  // Spread along the chains until nothing more joins.
  bool grew = true;
  while (grew) {
    grew = false;
    for (int16_t c = 0; c < columns; ++c) {
      const uint32_t beside = (gOpened[c] << 1) | (gOpened[c] >> 1) |
                              (c > 0 ? gOpened[c - 1] : 0) |
                              (c + 1 < columns ? gOpened[c + 1] : 0);
      const uint32_t more = level->chains[c] & beside & ~gOpened[c];
      if (more == 0) continue;
      gOpened[c] |= more;
      grew = true;
    }
  }
  const Box bits = {static_cast<int16_t>(col * TILE), rowTop(row, screenH),
                    TILE, TILE, BoxKind::Plain, true, false, 0, 0};
  burstBrick(bits);
  audioPlayTone(1760, 150);
  settleGorillas(gorillas, screenH);
}

// The key a MagiCcoon holds drops when it and every other MagiCcoon on screen
// are gone. The bird picks one up by touching it, and opens a lock with it by
// touching that. Something thrown into a key sends it sliding, and a rat that
// reaches one carries it off until the rat dies.
bool bodyBlocked(float x, float y, int16_t w, int16_t h, ArrowDir moving,
                 int16_t screenH);

bool ratHasKey(uint16_t rat) {
  for (const auto& k : keys) {
    if (k.active && k.rat == rat + 1) return true;
  }
  return false;
}

// Anything thrown or sliding that runs into the key knocks it along.
void knockKey(Key& k) {
  for (auto& it : items) {
    if (it.state != ItemState::Free || fabsf(it.vx) <= 0.5f) continue;
    const int16_t s = itemSize(it);
    if (it.x + s <= k.x || it.x >= k.x + KEY_W || it.y <= k.y - KEY_H ||
        it.y - s >= k.y) {
      continue;
    }
    // Only on the way in, not while bouncing back off it.
    if ((it.vx > 0) != (k.x + KEY_W / 2.0f >= it.x + s / 2.0f)) continue;
    k.vx = it.vx;
    it.vx = -it.vx * ITEM_BOUNCE;
    it.thrown = false;
    audioPlayTone(880, 40);
  }
}

void updateKeys(const Player& p, Gorilla* gorillas, int16_t screenW,
                int16_t screenH, float cameraY) {
  const int16_t viewH = min<int16_t>(screenH, 240);
  const float cameraX = constrain(p.x + PLAYER_W / 2 - screenW / 2, 0.0f,
                                  static_cast<float>(worldW() - screenW));
  int died = -1;
  for (uint8_t i = 0; i < level->mageCount && i < MAGE_MAX; ++i) {
    Mage& m = mages[i];
    if (m.active || m.counted) continue;
    m.counted = true;
    if (m.hasKey) {
      ++gKeysOwed;
      m.hasKey = false;
    }
    died = i;
  }
  if (died >= 0 && gKeysOwed > 0) {
    bool others = false;
    for (const auto& m : mages) {
      if (m.active && m.x + MAGE_W > cameraX && m.x < cameraX + screenW &&
          m.y > cameraY && m.y - MAGE_H < cameraY + viewH) {
        others = true;
      }
    }
    if (!others) {
      const float homeX =
          level->mages[died][0] * TILE + (TILE - KEY_W) / 2.0f;
      const float homeY =
          static_cast<float>(spawnY(level->mages[died][1], screenH));
      const bool fell = mages[died].y > screenH;
      for (auto& k : keys) {
        if (gKeysOwed == 0) break;
        if (k.active) continue;
        k = {true,
             fell ? homeX : mages[died].x + (MAGE_W - KEY_W) / 2.0f,
             fell ? homeY : mages[died].y,
             KEY_POP,
             homeX,
             homeY};
        --gKeysOwed;
        audioPlayTone(1568, 120);
      }
    }
  }

  const float top = p.y - boxHeight(p);
  for (auto& k : keys) {
    if (!k.active) continue;
    if (k.rat != 0) {
      const Rat& r = rats[k.rat - 1];
      if (r.active) {  // carried on its back
        k.x = r.x + (RAT_W - KEY_W) / 2.0f;
        k.y = r.y - RAT_H + 4;
        continue;
      }
      k.rat = 0;  // the rat is dead: the key pops up where it was
      k.y = r.y;
      k.vy = KEY_POP;
    }
    knockKey(k);
    if (k.vx != 0) {
      const ArrowDir way = k.vx > 0 ? ARROW_RIGHT : ARROW_LEFT;
      if (bodyBlocked(k.x + k.vx, k.y, KEY_W, KEY_H, way, screenH)) {
        k.vx = -k.vx * ITEM_BOUNCE;
      } else {
        k.x += k.vx;
      }
    }
    const float prevY = k.y;
    k.vy = min(k.vy + GRAVITY, MAX_FALL);
    k.y += k.vy;
    const float surface = surfaceBelow(k.x, KEY_W, prevY, 4.0f, screenH);
    if (k.vy >= 0 && surface >= 0 && k.y >= surface) {
      k.y = surface;
      k.vy = 0;
      k.vx = k.vx > 0 ? max(0.0f, k.vx - ITEM_FRICTION)
                      : min(0.0f, k.vx + ITEM_FRICTION);
      if (slipIntoHole(k.x, k.y, screenH)) k.vx = 0;
    }
    if (k.y > screenH + FALL_RESET_DEPTH) {
      k.x = k.homeX;
      k.y = k.homeY;
      k.vx = 0;
      k.vy = 0;
    }
    // Not on the way up, so it is seen to drop.
    if (k.vy >= 0 && p.x + PLAYER_W > k.x && p.x < k.x + KEY_W &&
        p.y > k.y - KEY_H && top < k.y) {
      k.active = false;
      ++gKeysHeld;
      audioPlayTone(1318, 100);
      continue;
    }
    if (gTimeStopped || k.vy < 0) continue;
    for (uint16_t i = 0; i < SPECIAL_SLOTS; ++i) {
      const Rat& r = rats[i];
      if (!r.active || r.asleep || r.stun > 0 || r.x + RAT_W <= k.x ||
          r.x >= k.x + KEY_W || r.y <= k.y - KEY_H || r.y - RAT_H >= k.y ||
          ratHasKey(i)) {
        continue;
      }
      k.rat = i + 1;
      k.vx = 0;
      k.vy = 0;
      audioPlayTone(660, 60);
      break;
    }
  }

  if (gKeysHeld == 0) return;
  const int16_t first = columnAt(p.x) - 1;
  const int16_t last = columnAt(p.x + PLAYER_W) + 1;
  for (int16_t col = first; col <= last; ++col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      if (!lockTile(col, row)) continue;
      const float lockTop = rowTop(row, screenH);
      if (p.x + PLAYER_W <= col * TILE - LOCK_REACH ||
          p.x >= (col + 1) * TILE + LOCK_REACH ||
          p.y <= lockTop - LOCK_REACH ||
          top >= lockTop + TILE + LOCK_REACH) {
        continue;
      }
      --gKeysHeld;
      openLock(col, row, gorillas, screenH);
      return;
    }
  }
}

void knockOff(const uint16_t* art, int16_t w, int16_t h, float x, float y,
              float fromX);

// What a rat stepping to nextX would walk into among the cardboard boxes: 0
// nothing, 1 a single box (it can hop onto it), 2 a box with another on it.
int cardboardInRatsWay(const Rat& r, float nextX) {
  int found = 0;
  for (const auto& it : items) {
    if (it.state != ItemState::Free || it.kind != ItemKind::Cardboard ||
        nextX + RAT_W <= it.x || nextX >= it.x + CARDBOARD_SIZE ||
        r.y <= it.y - CARDBOARD_SIZE + 1.0f || r.y - TILE >= it.y - 1.0f ||
        (it.x + CARDBOARD_SIZE / 2.0f > r.x + RAT_W / 2.0f) != (nextX > r.x)) {
      continue;
    }
    found = 1;
    for (const auto& o : items) {
      if (&o != &it && o.state == ItemState::Free &&
          o.kind == ItemKind::Cardboard &&
          fabsf(o.y - (it.y - CARDBOARD_SIZE)) < 2.0f &&
          min(o.x, it.x) + CARDBOARD_SIZE - max(o.x, it.x) > 4.0f) {
        return 2;
      }
    }
  }
  return found;
}

// The middle of the nearest loose key an awake rat can see, or -1. It looks
// along its own level and one block up or down, and over anything one block high
// but not through taller walls or stacks of boxes.
float keySeenByRat(const Rat& r, int16_t screenH) {
  const float eyeX = r.x + RAT_W / 2.0f;
  const int16_t row = static_cast<int16_t>(floorf((screenH - (r.y - 2)) / TILE));
  float seen = -1;
  float nearest = RAT_SIGHT_X;
  for (const auto& k : keys) {
    if (!k.active || k.rat != 0) continue;
    const float keyX = k.x + KEY_W / 2.0f;
    const float away = fabsf(keyX - eyeX);
    if (away >= nearest || k.y < r.y - TILE || k.y > r.y + TILE + 4) {
      continue;
    }
    bool hidden = false;
    for (int16_t col = columnAt(min(eyeX, keyX)); col <= columnAt(max(eyeX, keyX));
         ++col) {
      if ((plainTile(col, row) || boxAt(col, row, screenH)) &&
          (plainTile(col, row + 1) || boxAt(col, row + 1, screenH))) {
        hidden = true;
      }
    }
    if (hidden) continue;
    nearest = away;
    seen = keyX;
  }
  return seen;
}

bool updateObjects(Player& p, Status& st, uint32_t now, int16_t screenH,
                   const Gorilla* gorillas) {
  const float playerX = p.x + PLAYER_W / 2.0f;
  const float pTop = p.y - boxHeight(p);
  const float pBottom = p.y + BIRD_SINK;  // the feet are drawn this far down
  bool atNest = false;
  for (auto& b : boxes) {
    if (b.bump > 0) --b.bump;
    // Standing on the nest (feet on its top, mostly over it) ends the level.
    if (b.kind == BoxKind::Nest && p.onGround && fabsf(p.y - b.y) < 1.5f &&
        min(p.x + PLAYER_W, static_cast<float>(b.x + b.w)) -
                max(p.x, static_cast<float>(b.x)) >= 8.0f) {
      atNest = true;
    }
  }

  for (uint8_t i = 0; i < level->goldCount; ++i) {
    if (goldTaken[i]) continue;
    const float x = level->golds[i][0] * TILE;
    const float top = rowTop(level->golds[i][1], screenH);
    if (p.x + PLAYER_W > x && p.x < x + EGG_SIZE && pBottom > top &&
        pTop < top + EGG_SIZE) {
      goldTaken[i] = true;
      ++goldCount;
      audioPlayTone(1760, 60);
    }
  }
  for (uint8_t i = 0; i < level->infinityCount; ++i) {
    if (infinityTaken[i]) continue;
    const float x = level->infinities[i][0] * TILE;
    const float top = rowTop(level->infinities[i][1], screenH);
    if (p.x + PLAYER_W > x && p.x < x + EGG_SIZE && pBottom > top &&
        pTop < top + EGG_SIZE) {
      infinityTaken[i] = true;
      ++infinityCount;
      audioPlayTone(2093, 60);
    }
  }
  for (uint16_t i = 0; i < level->coinCount; ++i) {
    if (coinTaken[i]) continue;
    const float x = level->coins[i][0] * TILE;
    const float top = rowTop(level->coins[i][1], screenH);
    if (p.x + PLAYER_W > x && p.x < x + TILE && pBottom > top &&
        pTop < top + TILE) {
      coinTaken[i] = true;
      ++coinCount;
      audioPlayTone(1568, 30);
    }
  }
  for (uint8_t i = 0; i < level->greenCount; ++i) {
    if (greenTaken[i]) continue;
    const float x = level->greens[i][0] * TILE;
    const float top = rowTop(level->greens[i][1], screenH);
    if (p.x + PLAYER_W > x && p.x < x + EGG_SIZE && pBottom > top &&
        pTop < top + EGG_SIZE) {
      greenTaken[i] = true;
      ++st.lives;
      audioPlayTone(1320, 60);
    }
  }

  for (uint16_t i = 0; i < SPECIAL_SLOTS; ++i) {
    Egg& e = eggs[i];
    const float eggX = e.x + EGG_SIZE / 2.0f;
    switch (e.state) {
      case EggState::None:
        break;
      case EggState::Open:
        if (--e.timer == 0) e.state = EggState::None;
        break;
      case EggState::Emerging:
        e.y -= EGG_EMERGE_SPEED;
        if (e.y <= e.restY) {
          e.y = e.restY;
          e.state = EggState::Idle;
        }
        break;
      case EggState::Falling:  // dropped by the owl; it can be caught
        e.vy = min(e.vy + GRAVITY, MAX_FALL);
        e.y = min(e.y + e.vy, e.restY);
        if (p.x + PLAYER_W > e.x && p.x < e.x + EGG_SIZE &&
            pBottom > e.y - EGG_SIZE && pTop < e.y) {
          e.state = EggState::None;
          takeEgg(e.kind, st, now, e.timer);
        } else if (e.y >= e.restY) {
          e.state = EggState::Idle;
        }
        break;
      case EggState::Idle:
        if (e.rotten) {
          if (!gTimeStopped && fabsf(playerX - eggX) < EGG_TRIGGER_DIST &&
              fabsf(p.y - e.restY) < 6 * TILE) {
            e.vy = EGG_HOP_VELOCITY;
            e.state = EggState::Hop;
            audioPlayTone(520, 30);
          }
        } else if (p.x + PLAYER_W > e.x && p.x < e.x + EGG_SIZE &&
                   pBottom > e.y - EGG_SIZE && pTop < e.y) {
          // Grabbed.
          e.state = EggState::None;
          recordBoxEgg(i, e.kind);
          takeEgg(e.kind, st, now, e.timer);
        }
        break;
      case EggState::Hop:
        if (gTimeStopped) break;
        e.vy += GRAVITY;
        e.y += e.vy;
        if (e.y >= e.restY && e.vy > 0) {
          e.y = e.restY;
          e.state = EggState::Open;
          e.timer = EGG_OPEN_TICKS;
          rats[i] = {true, eggX - RAT_W / 2.0f, e.restY, -3.0f, playerX > eggX};
          audioPlayTone(140, 80);
        }
        break;
    }
  }

  for (auto& r : rats) {
    if (!r.active) continue;
    if (gTimeStopped) {  // frozen, but still there to stomp
      if (touchEnemy(p, st, now, r.x, r.y, RAT_W, RAT_H, true)) {
        r.active = false;
      }
      continue;
    }
    const float prevY = r.y;
    r.vy = min(r.vy + GRAVITY, MAX_FALL);
    r.y += r.vy;
    const float surface =
        surfaceBelow(r.x, RAT_W, prevY, 4.0f, screenH, false, false, true);
    if (r.vy >= 0 && surface >= 0 && r.y >= surface) {
      r.y = surface;
      r.vy = 0;
    } else if (r.asleep && surface < 0) {
      r.y = prevY;  // asleep over a bottomless drop: it waits where it is
      r.vy = 0;
    }
    if (r.y > screenH + FALL_RESET_DEPTH) {
      r.active = false;
      continue;
    }
    // Chase the bird along the ground, or go for a key it can see first; walls
    // stop it (it cannot climb).
    const float dx = playerX - (r.x + RAT_W / 2.0f);
    if (r.asleep && (r.stun > 0 || (fabsf(dx) < FOX_WAKE_DIST &&
                                    fabsf(p.y - r.y) < 8 * TILE))) {
      r.asleep = false;
    }
    if (r.stun > 0) {
      --r.stun;
      slideKnocked(r.x, r.y, RAT_W, r.knockVx, screenH);
    } else if (!r.asleep) {
      const float key = ratHasKey(&r - rats) ? -1 : keySeenByRat(r, screenH);
      const float toward = key >= 0 ? key - (r.x + RAT_W / 2.0f) : dx;
      if (fabsf(toward) > RAT_SPEED) {
        const float dir = toward > 0 ? 1.0f : -1.0f;
        r.facingRight = dir > 0;
        const float nextX = r.x + dir * RAT_SPEED;
        const int16_t front = columnAt(dir > 0 ? nextX + RAT_W : nextX);
        const int16_t row =
            static_cast<int16_t>(floorf((screenH - (r.y - 2)) / TILE));
        // Direction blocks do not stop a rat: it runs through them.
        const auto filled = [&](int16_t col, int16_t at) {
          return plainTile(col, at) || boxAt(col, at, screenH);
        };
        if (nextX >= 0 && nextX + RAT_W <= worldW() &&
            !gorillaInRatsWay(gorillas, r, nextX)) {
          const int box = cardboardInRatsWay(r, nextX);
          if (!filled(front, row) && box == 0) {
            // It steps down one block, but not off anything higher, and it
            // does not cross a one-block gap. Judged under its front paws.
            const auto under = [&](float x) {
              return surfaceBelow(x, 2, r.y, 0.5f, screenH, false, false, true);
            };
            const auto level = [&](float x) {
              const float ground = under(x);
              return ground >= 0 && ground - r.y < 4;
            };
            const float paws = dir > 0 ? r.x + RAT_W - 2 : r.x;
            const float nextPaws = paws + nextX - r.x;
            bool safe = r.vy != 0 || level(nextPaws);
            if (!safe) {
              // A gap narrower than a block, as between boxes a little apart,
              // is walked across: the rest of the rat is still on the ground.
              bool narrow = false;
              for (int ahead = 3; ahead < TILE - 3; ahead += 3) {
                narrow = narrow || (level(paws) && level(nextPaws + dir * ahead));
              }
              const float ground = under(nextPaws);
              safe = narrow || (ground >= 0 && ground - r.y <= TILE + 1 &&
                                !(level(paws) && level(nextPaws + dir * TILE)));
            }
            if (safe) r.x = nextX;
          } else if (r.vy == 0 && box != 2 && !filled(front, row + 1) &&
                     !filled(columnAt(r.x), row + 1) &&
                     !filled(columnAt(r.x + RAT_W - 0.01f), row + 1)) {
            r.vy = RAT_JUMP_VELOCITY;  // only one block up: hop onto it
          }
        }
      }
    }

    if (touchEnemy(p, st, now, r.x, r.y, RAT_W, RAT_H, r.stun > 0)) {
      r.active = false;
    }
  }

  for (auto& f : foxes) {
    if (!f.active) continue;
    if (gTimeStopped) {
      const float tall = f.state == FoxState::Windup ? FOX_CROUCH_H : FOX_H;
      if (touchEnemy(p, st, now, f.x, f.y, FOX_W, tall, true)) {
        f.active = false;
      }
      continue;
    }
    const float foxCenter = f.x + FOX_W / 2.0f;
    const float dx = playerX - foxCenter;
    const float dir = dx > 0 ? 1.0f : -1.0f;
    const float prevY = f.y;
    const bool stunned = f.stun > 0;
    bool airborne = f.state == FoxState::Leap || f.state == FoxState::Pounce;
    if (stunned) {
      // Knocked back: it slides, falls if pushed off a ledge, and then gets up.
      --f.stun;
      slideKnocked(f.x, f.y, FOX_W, f.knockVx, screenH);
      f.vy = min(f.vy + GRAVITY, MAX_FALL);
      f.y += f.vy;
      const float surface = surfaceBelow(f.x, FOX_W, prevY, 4.0f, screenH);
      if (f.vy >= 0 && surface >= 0 && f.y >= surface) {
        f.y = surface;
        f.vy = 0;
      }
      airborne = false;
    } else if (airborne) {
      f.vy = min(f.vy + GRAVITY, MAX_FALL);
      f.y += f.vy;
    } else {
      // Standing, unless what it stood on is gone.
      f.vy = min(f.vy + GRAVITY, MAX_FALL);
      f.y += f.vy;
      const float surface = surfaceBelow(f.x, FOX_W, prevY, 4.0f, screenH);
      if (surface >= 0 && f.y >= surface) {
        f.y = surface;
        f.vy = 0;
      }
    }
    if (!stunned) switch (f.state) {
      case FoxState::Idle:
        if (fabsf(dx) < FOX_WAKE_DIST && fabsf(p.y - f.y) < 8 * TILE) {
          f.state = FoxState::Prowl;
        }
        break;
      case FoxState::Prowl: {
        f.facingRight = dir > 0;
        const float nextX = f.x + dir * FOX_RUN_SPEED;
        const int16_t front = columnAt(dir > 0 ? nextX + FOX_W : nextX);
        const int16_t row =
            static_cast<int16_t>(floorf((screenH - (f.y - 2)) / TILE));
        // Races along the ground, but stops at walls and pit edges.
        const float ground = surfaceBelow(nextX, FOX_W, f.y, 4.0f, screenH);
        const bool safe = ground >= 0 && ground - f.y < 4;
        if (!solidTile(front, row) && !boxAt(front, row, screenH) && safe &&
            nextX >= 0 &&
            nextX + FOX_W <= worldW()) {
          f.x = nextX;
        }
        if (fabsf(dx) < FOX_POUNCE_RANGE) {
          f.state = FoxState::Windup;
          f.timer = FOX_WINDUP_TICKS;
        }
        break;
      }
      case FoxState::Windup:
        f.facingRight = dir > 0;
        if (--f.timer == 0) {
          f.state = FoxState::Leap;
          f.leapFrom = f.y;
          f.vy = FOX_LEAP_VELOCITY;
          audioPlayTone(700, 30);
        }
        break;
      case FoxState::Leap:
        f.facingRight = dir > 0;
        if (f.vy >= 0) {  // top of the leap: pounce forward
          f.state = FoxState::Pounce;
          f.vx = dir * FOX_POUNCE_VX;
          f.vy = FOX_POUNCE_VY;
          audioPlayTone(400, 40);
        }
        break;
      case FoxState::Pounce: {
        const float nextX = f.x + f.vx;
        const int16_t front = columnAt(f.vx > 0 ? nextX + FOX_W : nextX);
        const int16_t row =
            static_cast<int16_t>(floorf((screenH - (f.y - 2)) / TILE));
        if (!solidTile(front, row) && !boxAt(front, row, screenH) &&
            nextX >= 0 && nextX + FOX_W <= worldW()) {
          f.x = nextX;
        } else {
          f.vx = 0;
        }
        break;
      }
      case FoxState::Recover:
        if (--f.timer == 0) f.state = FoxState::Prowl;
        break;
    }

    // Land on whatever is underneath.
    if (airborne) {
      const float surface = surfaceBelow(f.x, FOX_W, prevY, 4.0f, screenH);
      if (f.vy >= 0 && surface >= 0 && f.y >= surface) {
        f.y = surface;
        f.vy = 0;
        f.vx = 0;
        f.state = FoxState::Recover;
        f.timer = FOX_RECOVER_TICKS;
      }
    }
    if (f.y > screenH + FALL_RESET_DEPTH) {
      f.active = false;
      continue;
    }
    // A fox that leaps up into a bird standing above it only knocks itself out.
    const bool leaping =
        f.state == FoxState::Leap || f.state == FoxState::Pounce;
    if (leaping && p.onGround && p.y <= f.leapFrom - TILE / 2 &&
        enemyOverlapX(p, f.x, FOX_W) &&
        p.y + BIRD_SINK >= f.y - FOX_H && enemyHitTop(p) <= f.y) {
      f.active = false;
      knockOff(sfbFox, FOX_W, FOX_H, f.x, f.y, p.x + PLAYER_W / 2.0f);
    } else if (touchEnemy(p, st, now, f.x, f.y, FOX_W,
                          f.state == FoxState::Windup ? FOX_CROUCH_H : FOX_H,
                          f.stun > 0)) {
      f.active = false;
    }
  }
  updateFrogs(p, st, now, screenH);
  updateMages(p, st, now, screenH);
  return atNest;
}

// ---- Knocking enemies off bumped boxes --------------------------------------
void knockOff(const uint16_t* art, int16_t w, int16_t h, float x, float y,
              float fromX) {
  const float vx = x + w / 2.0f >= fromX ? KNOCK_SPEED : -KNOCK_SPEED;
  for (auto& c : corpses) {
    if (c.active) continue;
    c = {true, art, w, h, x, y, vx, KNOCK_POP};
    break;
  }
  audioPlayTone(990, 30);
}

// Kill every enemy standing on box b; fromX is the bird that bumped it.
void knockEnemiesOn(const Box& b, Gorilla* gorillas, float fromX) {
  const auto standsOn = [&](float x, float w, float feet) {
    return fabsf(feet - b.y) <= 2.0f &&
           min(x + w, static_cast<float>(b.x + b.w)) -
                   max(x, static_cast<float>(b.x)) >= 2.0f;
  };
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    Gorilla& g = gorillas[i];
    // groundY, so a gorilla in the middle of a little hop still counts.
    if (!g.alive || !standsOn(g.x, GORILLA_W, g.groundY)) continue;
    g.alive = false;
    knockOff(g.red ? sfbRedGorilla : sfbGorilla, GORILLA_W, GORILLA_H, g.x, g.y,
             fromX);
  }
  for (auto& r : rats) {
    if (!r.active || !standsOn(r.x, RAT_W, r.y)) continue;
    r.active = false;
    knockOff(sfbRat, RAT_W, RAT_H, r.x, r.y, fromX);
  }
  for (auto& f : foxes) {
    if (!f.active || !standsOn(f.x, FOX_W, f.y)) continue;
    f.active = false;
    knockOff(sfbFox, FOX_W, FOX_H, f.x, f.y, fromX);
  }
  for (auto& f : frogs) {
    if (!f.active || !standsOn(f.x, FROG_W, f.y)) continue;
    f.active = false;
    knockOff(sfbFrog, FROG_W, FROG_H, f.x, f.y, fromX);
  }
  for (auto& m : mages) {
    if (!m.active || m.state != MageState::Here ||
        !standsOn(m.x, MAGE_W, m.y)) {
      continue;
    }
    m.active = false;
    knockOff(sfbMage, MAGE_ART_W, MAGE_ART_H, m.x, m.y, fromX);
  }
}

// A bird crawling on the ground breaks any brick it moves into from the side.
// Call before resolveWalls so the brick does not stop it.
void breakBricksAhead(const Player& p, float prevX, Gorilla* gorillas) {
  if (!p.onGround || !p.ducking) return;
  const float top = p.y - boxHeight(p);
  for (auto& b : boxes) {
    const bool brick = b.kind == BoxKind::Plain ||
                       (b.kind == BoxKind::Coin && !b.used);
    if (b.broken || !brick) continue;
    if (b.y >= p.y - 1.0f || b.y + b.h <= top) continue;
    if (p.x + PLAYER_W <= b.x || p.x >= b.x + b.w) continue;
    if (prevX + PLAYER_W > b.x + 0.01f && prevX < b.x + b.w - 0.01f) continue;
    hitBox(b);
    knockEnemiesOn(b, gorillas, p.x + PLAYER_W / 2.0f);
    bumpedBox = nullptr;  // already dealt with
  }
}

void updateCorpses(int16_t screenH) {
  for (auto& c : corpses) {
    if (!c.active) continue;
    c.vy = min(c.vy + GRAVITY, MAX_FALL);
    c.x += c.vx;
    c.y += c.vy;
    if (c.y - c.h > screenH + FALL_RESET_DEPTH) c.active = false;
  }
}

// ---- Items ------------------------------------------------------------------
int carriedBean();

int carriedItem() {
  for (int i = 0; i < ITEM_SLOTS; ++i) {
    if (items[i].state == ItemState::Carried) return i;
  }
  return -1;
}

// True if something w x h at (x, bottom y) would be stopped by a tile or box
// while moving in direction `moving`.
bool bodyBlocked(float x, float y, int16_t w, int16_t h, ArrowDir moving,
                 int16_t screenH) {
  if (x < 0 || x + w > worldW()) return true;
  const float top = y - h;
  for (int16_t c = columnAt(x); c <= columnAt(x + w - 0.01f); ++c) {
    for (int16_t r = 0; r < MAX_ROWS; ++r) {
      if (!blocksBird(c, r, moving)) continue;
      if (rowTop(r, screenH) < y - 1.0f && rowBottom(r, screenH) > top) {
        return true;
      }
    }
  }
  for (const auto& b : boxes) {
    if (b.broken) continue;
    if (x + w > b.x && x < b.x + b.w && b.y < y - 1.0f && b.y + b.h > top) {
      return true;
    }
  }
  return false;
}

// The same for a square item s px across.
bool itemBlocked(float x, float y, int16_t s, ArrowDir moving,
                 int16_t screenH) {
  return bodyBlocked(x, y, s, s, moving, screenH);
}

// The cardboard box, other than `self`, that overlaps something s px square at
// (x, bottom y), or null.
const Item* cardboardAt(float x, float y, int16_t s, const Item* self) {
  for (const auto& o : items) {
    if (&o == self || o.state != ItemState::Free ||
        o.kind != ItemKind::Cardboard) {
      continue;
    }
    if (x + s > o.x && x < o.x + CARDBOARD_SIZE &&
        y - 1.0f > o.y - CARDBOARD_SIZE && y - s < o.y - 1.0f) {
      return &o;
    }
  }
  return nullptr;
}

// A thrown item collects the eggs and coins it flies through. A rotten egg is
// not collected: it wakes and cracks open.
void itemCollects(const Item& it, Status& st, uint32_t now, int16_t screenH) {
  const float s = itemSize(it);
  const auto hits = [&](float x, float top) {
    return it.x + s > x && it.x < x + EGG_SIZE && it.y > top &&
           it.y - s < top + EGG_SIZE;
  };
  // Takes the ones placed in the map that it touches, and says how many.
  const auto sweep = [&](const int16_t(*spots)[2], uint16_t count,
                         bool* taken, uint16_t tone) {
    uint16_t got = 0;
    for (uint16_t i = 0; i < count; ++i) {
      if (taken[i] ||
          !hits(spots[i][0] * TILE, rowTop(spots[i][1], screenH))) {
        continue;
      }
      taken[i] = true;
      ++got;
      audioPlayTone(tone, 40);
    }
    return got;
  };
  goldCount += sweep(level->golds, level->goldCount, goldTaken, 1760);
  infinityCount +=
      sweep(level->infinities, level->infinityCount, infinityTaken, 2093);
  coinCount += sweep(level->coins, level->coinCount, coinTaken, 1568);
  st.lives += sweep(level->greens, level->greenCount, greenTaken, 1320);

  for (auto& e : eggs) {
    if (e.state != EggState::Idle || !hits(e.x, e.y - EGG_SIZE)) continue;
    if (e.rotten) {
      e.vy = EGG_HOP_VELOCITY;
      e.state = EggState::Hop;
      audioPlayTone(520, 30);
    } else {
      e.state = EggState::None;
      takeEgg(e.kind, st, now, e.timer);
    }
  }
}

// A thrown item meeting an enemy. True if it hit one.
bool itemHitsEnemy(const Item& it, Gorilla* gorillas, int16_t screenH) {
  const float s = itemSize(it);
  const auto hits = [&](float x, float y, float w, float h) {
    return it.x + s > x && it.x < x + w && it.y > y - h && it.y - s < y;
  };
  const bool ball = it.kind == ItemKind::Ball;
  const float knock = it.vx > 0 ? STUN_KNOCK_SPEED : -STUN_KNOCK_SPEED;
  const float fromX = it.x + s / 2.0f - it.vx * 4;  // where it came from
  // Of stacked gorillas, the one it meets most squarely takes the hit.
  int struck = -1;
  float nearest = 1e9f;
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    const Gorilla& g = gorillas[i];
    if (!g.alive || !hits(g.x, g.y, GORILLA_W, GORILLA_H)) continue;
    const float off = fabsf((g.y - GORILLA_H / 2.0f) - (it.y - s / 2.0f));
    if (off >= nearest) continue;
    nearest = off;
    struck = i;
  }
  if (struck >= 0) {
    Gorilla& g = gorillas[struck];
    if (ball) {
      audioPlayTone(330, 40);  // it blocks the ball, which just bounces off
    } else {
      knockGorilla(gorillas, struck, knock, screenH);
      audioPlayTone(250, 60);
    }
    return true;
  }
  for (auto& r : rats) {
    if (!r.active || !hits(r.x, r.y, RAT_W, RAT_H)) continue;
    if (ball) {
      r.active = false;
      knockOff(sfbRat, RAT_W, RAT_H, r.x, r.y, fromX);
    } else {
      r.stun = STUN_TICKS;
      r.knockVx = knock;
      audioPlayTone(250, 60);
    }
    return true;
  }
  for (auto& f : foxes) {
    if (!f.active || !hits(f.x, f.y, FOX_W, FOX_H)) continue;
    if (ball) {
      f.active = false;
      knockOff(sfbFox, FOX_W, FOX_H, f.x, f.y, fromX);
    } else {
      f.stun = STUN_TICKS;
      f.knockVx = knock;
      f.vx = 0;
      f.vy = 0;
      f.state = FoxState::Prowl;
      audioPlayTone(250, 60);
    }
    return true;
  }
  for (auto& f : frogs) {
    if (!f.active || !hits(f.x, f.y, FROG_W, FROG_H)) continue;
    if (ball) {
      f.active = false;
      knockOff(sfbFrog, FROG_W, FROG_H, f.x, f.y, fromX);
    } else {
      f.stun = STUN_TICKS;
      f.knockVx = knock;
      f.vy = 0;
      f.wait = 0;
      f.dashVx = 0;
      f.dashesLeft = 0;
      audioPlayTone(250, 60);
    }
    return true;
  }
  for (auto& m : mages) {
    if (!m.active || m.state != MageState::Here ||
        !hits(m.x, m.y, MAGE_W, MAGE_H)) {
      continue;
    }
    if (ball) {
      m.active = false;
      knockOff(sfbMage, MAGE_ART_W, MAGE_ART_H, m.x, m.y, fromX);
    } else {
      m.stun = STUN_TICKS;
      m.knockVx = knock;
      m.firing = 0;
      audioPlayTone(250, 60);
    }
    return true;
  }
  return false;
}

// Moves an item to the far side of the direction blocks that start in the
// column at `front`, whichever way they point. False if there are none there or
// no room beyond them.
bool pastArrows(Item& it, bool right, float front, int16_t screenH) {
  const int16_t s = itemSize(it);
  const auto arrowsIn = [&](int16_t col) {
    for (int16_t row = 0; row < MAX_ROWS; ++row) {
      if (solidTile(col, row) && arrowAt(col, row) != ARROW_NONE &&
          rowTop(row, screenH) < it.y - 1.0f &&
          rowBottom(row, screenH) > it.y - s) {
        return true;
      }
    }
    return false;
  };
  int16_t col = columnAt(front);
  if (!arrowsIn(col)) return false;
  while (arrowsIn(col)) col += right ? 1 : -1;
  const float x = right ? col * TILE : (col + 1) * TILE - s;
  if (itemBlocked(x, it.y, s, right ? ARROW_RIGHT : ARROW_LEFT, screenH)) {
    return false;
  }
  it.x = x;
  return true;
}

// A cardboard box resting on another, or with one resting on it.
bool stackedBox(const Item& box) {
  for (const auto& o : items) {
    if (&o == &box || o.state != ItemState::Free ||
        o.kind != ItemKind::Cardboard ||
        min(o.x, box.x) + CARDBOARD_SIZE - max(o.x, box.x) < 4.0f) {
      continue;
    }
    if (fabsf(o.y - CARDBOARD_SIZE - box.y) < 2.0f ||
        fabsf(box.y - CARDBOARD_SIZE - o.y) < 2.0f) {
      return true;
    }
  }
  return false;
}

// A thrown tennis ball about to meet a stacked box sends it out of the stack,
// and one about to meet a box sitting still on its own pushes it along.
bool knockStackedBox(const Item& ball) {
  const float x = ball.x + ball.vx;
  const float y = ball.y + ball.vy;
  Item* struck = nullptr;
  float nearest = 1e9f;
  for (auto& o : items) {
    if (o.state != ItemState::Free || o.kind != ItemKind::Cardboard ||
        x + BALL_SIZE <= o.x || x >= o.x + CARDBOARD_SIZE ||
        y <= o.y - CARDBOARD_SIZE || y - BALL_SIZE >= o.y ||
        (!stackedBox(o) && (o.vx != 0 || o.vy != 0))) {
      continue;
    }
    const float off =
        fabsf((o.y - CARDBOARD_SIZE / 2.0f) - (y - BALL_SIZE / 2.0f));
    if (off >= nearest) continue;
    nearest = off;
    struck = &o;
  }
  if (struck == nullptr) return false;
  struck->vx = ball.vx > 0 ? STACK_KNOCK_SPEED : -STACK_KNOCK_SPEED;
  // Only one knocked out of a stack goes through direction blocks.
  struck->knocked = stackedBox(*struck);
  struck->thrown = false;
  audioPlayTone(250, 60);
  return true;
}

// A bird standing up against direction blocks throws through them.
void throwThroughArrows(Item& it, const Player& p, int16_t screenH) {
  // The column just past the bird's front.
  pastArrows(it, p.facingRight,
             p.facingRight ? p.x + PLAYER_W + 2.0f : p.x - 2.0f, screenH);
}

void updateItems(const Player& p, Gorilla* gorillas, Status& st, uint32_t now,
                 int16_t screenH) {
  for (auto& it : items) {
    if (it.state != ItemState::Free) continue;
    const int16_t s = itemSize(it);

    if (it.thrown && it.kind == ItemKind::Ball && fabsf(it.vx) > 0.5f &&
        knockStackedBox(it)) {
      it.thrown = false;
      it.vx = -it.vx * ITEM_BOUNCE;
    }

    // A thrown tennis ball flies through direction blocks, whichever way they
    // point (ARROW_NONE: only ordinary tiles and boxes stop it). They still
    // hold it up when it comes down on one.
    const bool piercing = it.thrown && it.kind == ItemKind::Ball;

    // Sideways.
    if (it.vx != 0) {
      const ArrowDir way = piercing   ? ARROW_NONE
                           : it.vx > 0 ? ARROW_RIGHT
                                       : ARROW_LEFT;
      // Boxes that already overlap are let apart.
      const Item* other = cardboardAt(it.x + it.vx, it.y, s, &it);
      if (itemBlocked(it.x + it.vx, it.y, s, way, screenH) ||
          (other != nullptr && other != cardboardAt(it.x, it.y, s, &it))) {
        const bool right = it.vx > 0;
        if (!it.knocked ||
            !pastArrows(it, right,
                        right ? it.x + s + it.vx : it.x + it.vx, screenH)) {
          it.vx = -it.vx * ITEM_BOUNCE;
        }
      } else {
        it.x += it.vx;
        if (it.kind == ItemKind::Ball) {
          // It turns as if rolling that far.
          const float spin = constrain(it.vx / (BALL_SIZE / 2.0f),
                                       -BALL_MAX_SPIN, BALL_MAX_SPIN);
          it.angle = fmodf(it.angle + spin, 2.0f * PI);
        }
      }
    }

    // Up and down.
    const float prevY = it.y;
    it.vy = min(it.vy + GRAVITY, MAX_FALL);
    if (it.vy < 0 && itemBlocked(it.x, it.y + it.vy, s,
                                 piercing ? ARROW_NONE : ARROW_UP, screenH)) {
      it.vy = 0;
    }
    it.y += it.vy;
    // Every direction block holds it up, whichever way its arrow points.
    const float surface = surfaceBelow(it.x, s, prevY, 4.0f, screenH);
    if (it.vy >= 0 && surface >= 0 && it.y >= surface) {
      it.y = surface;
      it.vy = 0;
      it.vx = it.vx > 0 ? max(0.0f, it.vx - ITEM_FRICTION)
                        : min(0.0f, it.vx + ITEM_FRICTION);
      if (it.vx == 0) it.thrown = it.knocked = false;
      if (it.kind == ItemKind::Cardboard &&
          slipIntoHole(it.x, it.y, screenH)) {
        it.vx = 0;
      }
    }
    if (it.y > screenH + FALL_RESET_DEPTH) {
      it.state = ItemState::None;  // lost down a pit
      continue;
    }

    if (it.thrown) itemCollects(it, st, now, screenH);
    if (it.thrown && itemHitsEnemy(it, gorillas, screenH)) {
      it.thrown = false;
      it.vx = -it.vx * ITEM_BOUNCE;
    }

    const bool touching = p.x + PLAYER_W > it.x && p.x < it.x + s &&
                          p.y > it.y - s && p.y - boxHeight(p) < it.y;
    if (!touching) {
      it.armed = true;
      continue;
    }
    if (!it.armed) continue;
    if (p.ducking) {
      if (carriedItem() < 0 && carriedBean() < 0) {
        it.state = ItemState::Carried;
        it.thrown = it.knocked = false;
        audioPlayTone(784, 40);
      }
      continue;
    }
    // Walked into: it slides away ahead of the bird.
    const bool right = it.x + s / 2.0f >= p.x + PLAYER_W / 2.0f;
    if (right ? p.vx > 0.3f : p.vx < -0.3f) {
      const float speed = max(ITEM_SLIDE_SPEED, fabsf(p.vx) + 1.5f);
      it.vx = right ? speed : -speed;
      it.thrown = it.knocked = false;
    }
  }
}

void throwItem(Item& it, const Player& p, int16_t screenH) {
  const int16_t s = itemSize(it);
  it.state = ItemState::Free;
  it.x = constrain(p.x + (PLAYER_W - s) / 2.0f, 0.0f,
                   static_cast<float>(worldW() - s));
  it.y = p.y - (p.ducking ? 0 : 8);
  const float speed =
      it.kind == ItemKind::Ball ? BALL_THROW_SPEED : THROW_SPEED;
  it.vx = (p.facingRight ? speed : -speed) + p.vx * 0.3f;
  it.vy = THROW_LIFT;
  it.thrown = true;
  it.knocked = false;
  it.armed = false;
  throwThroughArrows(it, p, screenH);
  audioPlayTone(600, 40);
}

// Set the carried item down in the cell just in front of the bird. False (it
// stays carried) if something is in the way.
bool placeItem(Item& it, const Player& p, int16_t screenH) {
  const int16_t col = p.facingRight ? columnAt(p.x + PLAYER_W - 0.01f) + 1
                                    : columnAt(p.x) - 1;
  const int16_t row =
      static_cast<int16_t>(floorf((screenH - (p.y - 1)) / TILE));
  if (col < 0 || col >= level->tiles || solidTile(col, row)) return false;
  const int16_t s = itemSize(it);
  float x = col * TILE + (TILE - s) / 2.0f;
  float bottom = rowBottom(row, screenH);
  // Cardboard boxes already there: it goes on top of them, up to a stack of
  // three.
  for (uint8_t tries = 0; tries < 2; ++tries) {
    const Item* under = cardboardAt(x, bottom, s, &it);
    if (under == nullptr) break;
    x = under->x + (CARDBOARD_SIZE - s) / 2.0f;
    bottom = under->y - CARDBOARD_SIZE;
  }
  if (cardboardAt(x, bottom, s, &it) != nullptr ||
      itemBlocked(x, bottom, s, ARROW_UP, screenH)) {
    return false;
  }
  it.state = ItemState::Free;
  it.x = x;
  it.y = bottom;
  it.vx = 0;
  it.vy = 0;
  it.thrown = false;
  it.armed = false;
  audioPlayTone(523, 40);
  return true;
}

// ---- Beans and vines --------------------------------------------------------
int carriedBean() {
  for (int i = 0; i < BEAN_SLOTS; ++i) {
    if (beans[i].state == BeanState::Carried) return i;
  }
  return -1;
}

// skyY is the world y of the highest the camera can see.
void updateBeans(const Player& p, int16_t screenH, float skyY) {
  for (auto& n : beans) {
    if (n.state == BeanState::Vine) {
      n.top = max(skyY, n.top - VINE_GROW_SPEED);
      continue;
    }
    if (n.state == BeanState::Emerging) {
      n.y -= EGG_EMERGE_SPEED;
      if (n.y <= n.restY) {
        n.y = n.restY;
        n.state = BeanState::Free;
      }
      continue;
    }
    if (n.state != BeanState::Free) continue;

    // Falls unless something is under it.
    const float prevY = n.y;
    n.vy = min(n.vy + GRAVITY, MAX_FALL);
    n.y += n.vy;
    // Direction blocks treat it like the bird: only an up one holds it.
    const float surface =
        surfaceBelow(n.col * TILE, TILE, prevY, 4.0f, screenH, true);
    if (surface < 0 || n.y < surface) {
      if (n.y > screenH + FALL_RESET_DEPTH) {
        // Down a pit: it drops out of the sky again where it fell.
        n.y = skyY;
        n.vy = 0;
      }
      continue;
    }
    n.y = surface;
    n.vy = 0;

    const float left = n.col * TILE;
    const bool touching = p.x + PLAYER_W > left + 2 &&
                          p.x < left + TILE - 2 && p.y > n.y - TILE &&
                          p.y - boxHeight(p) < n.y;
    if (!touching) {
      n.armed = true;
      continue;
    }
    if (!n.armed) continue;
    if (!p.ducking) {
      n.state = BeanState::Vine;
      n.top = n.y;
      audioPlayTone(1046, 120);
    } else if (carriedBean() < 0 && carriedItem() < 0) {
      n.state = BeanState::Carried;  // it rides on the bird's back
      audioPlayTone(784, 40);
    }
  }
}

// Put the carried bean in the cell just in front of the bird. False (it stays
// on the bird's back) if something is in the way.
bool placeBean(Bean& n, const Player& p, int16_t screenH) {
  const int16_t col = p.facingRight ? columnAt(p.x + PLAYER_W - 0.01f) + 1
                                    : columnAt(p.x) - 1;
  const int16_t row =
      static_cast<int16_t>(floorf((screenH - (p.y - 1)) / TILE));
  if (col < 0 || col >= level->tiles || solidTile(col, row)) return false;
  const float top = rowTop(row, screenH);
  for (const auto& b : boxes) {
    if (!b.broken && b.x < (col + 1) * TILE && b.x + b.w > col * TILE &&
        b.y < top + TILE && b.y + b.h > top) {
      return false;
    }
  }
  n.state = BeanState::Free;
  n.col = col;
  n.y = rowBottom(row, screenH);
  n.vy = 0;
  n.armed = true;
  audioPlayTone(523, 40);
  return true;
}

// A vine the bird is touching, or -1.
int findVine(const Player& p) {
  for (int i = 0; i < BEAN_SLOTS; ++i) {
    const Bean& n = beans[i];
    if (n.state != BeanState::Vine) continue;
    const float center = n.col * TILE + TILE / 2.0f;
    if (fabsf(p.x + PLAYER_W / 2.0f - center) <= 12.0f && p.y > n.top - 4 &&
        p.y - boxHeight(p) < n.y) {
      return i;
    }
  }
  return -1;
}

// Where sublevel `number` is in main.subs (sublevel 0 if there is no such one),
// or -1.
int sublevelNumbered(const Level& main, int number) {
  for (const int wanted : {number, 0}) {
    for (uint8_t i = 0; i < main.subCount; ++i) {
      if (main.subNumbers[i] == wanted) return i;
    }
  }
  return -1;
}

// ---- Safe pits --------------------------------------------------------------
// A bean spot on the lowest row of a map is a safe pit: a bird that drops
// through it goes to that sublevel instead of dying.

// The sublevel the safe pit in this column asks for, or -1 if there is no pit.
int safePitAt(int16_t col) {
  for (uint8_t i = 0; i < level->spotCount; ++i) {
    if (level->spots[i][0] == col && level->spots[i][1] == 0) {
      return level->spots[i][2];
    }
  }
  return -1;
}

// The column with solid ground, and no pit, nearest to `col`; the side given
// by `side` (-1 left, 1 right) is tried first.
int16_t groundBeside(int16_t col, int side) {
  for (int16_t away = 1; away < level->tiles; ++away) {
    for (const int way : {side, -side}) {
      const int16_t at = col + way * away;
      if (at >= 0 && at < level->tiles && level->solid[at] != 0 &&
          safePitAt(at) < 0) {
        return at;
      }
    }
  }
  return col;
}

// Which sublevel (index into main.subs) a vine planted at (col, row) of the
// map `here` leads to, or -1 if it leads nowhere. An exact spot beats a column
// mark; the rest go to sublevel 0.
int sublevelFor(const Level& here, const Level& main, int16_t col,
                int16_t row) {
  int wanted = -1;
  for (const int16_t atRow : {row, static_cast<int16_t>(-1)}) {
    for (uint8_t i = 0; wanted < 0 && i < here.spotCount; ++i) {
      if (here.spots[i][0] == col && here.spots[i][1] == atRow) {
        wanted = here.spots[i][2];
      }
    }
  }
  return sublevelNumbered(main, wanted);
}

// ---- The cosmic owl's behaviour --------------------------------------------
// Straight toward (x, y); true once it is there.
bool bossFlyTo(float x, float y, float speed) {
  const float dx = x - boss.x;
  const float dy = y - boss.y;
  const float distance = sqrtf(dx * dx + dy * dy);
  if (distance <= speed) {
    boss.x = x;
    boss.y = y;
    return true;
  }
  boss.x += dx / distance * speed;
  boss.y += dy / distance * speed;
  return false;
}

void bossEnter(BossState state, uint16_t ticks = 0) {
  boss.state = state;
  boss.timer = ticks;
}

uint8_t bossMinions(const Gorilla* gorillas) {
  uint8_t count = 0;
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) count += gorillas[i].alive;
  for (const auto& r : rats) count += r.active;
  for (const auto& f : foxes) count += f.active;
  for (const auto& f : frogs) count += f.active;
  for (const auto& m : mages) count += m.active;
  return count;
}

// Drops the next enemy around x = middle: a red gorilla, a rat, a glow frog, a
// fox or a MagiCcoon.
void bossDropEnemy(Gorilla* gorillas, float middle, int16_t screenH) {
  const float bottom = boss.y;
  const uint8_t which = boss.summons++ % 5;
  if (which == 0) {
    for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
      if (gorillas[i].alive) continue;
      const float x = middle - GORILLA_W / 2.0f;
      float ground = surfaceBelow(x, GORILLA_W, bottom, 4.0f, screenH);
      if (ground < 0) ground = boss.floor;
      gorillas[i] = {x,
                     bottom,
                     0,
                     x,
                     static_cast<int8_t>(random(2) == 0 ? 1 : -1),
                     true,
                     true,
                     ground,
                     static_cast<int16_t>(lroundf((screenH - ground) / TILE))};
      return;
    }
  } else if (which == 1) {
    // Rats live in the egg slots; these are the spare ones.
    for (uint16_t i = LEVEL_MAX_SPECIALS; i < SPECIAL_SLOTS; ++i) {
      if (rats[i].active) continue;
      rats[i] = {true, middle - RAT_W / 2.0f, bottom, 0, true};
      return;
    }
  } else if (which == 2) {
    for (auto& f : frogs) {
      if (f.active) continue;
      const float x = middle - FROG_W / 2.0f;
      f = {true, x, bottom, 0, true, false, 0, 0, 0, x, x, 0};
      return;
    }
  } else if (which == 3) {
    for (auto& f : foxes) {
      if (f.active) continue;
      f = {true, middle - FOX_W / 2.0f, bottom, 0, 0, FoxState::Idle, 0, false};
      return;
    }
  } else {
    for (auto& m : mages) {
      if (m.active) continue;
      m = {};
      m.active = true;
      m.x = middle - MAGE_W / 2.0f;
      m.y = bottom;
      m.state = MageState::FadeIn;
      m.timer = MAGE_FADE_TICKS;
      return;
    }
  }
}

// Drops an egg, watch or coin. They take the spare egg slots in turn, so a new
// one replaces the oldest still lying about.
void bossDropPickup(float middle, int16_t screenH) {
  // Coins are the commonest; extra lives and watches are rare.
  constexpr EggKind KINDS[] = {
      EggKind::Coin, EggKind::Coin, EggKind::Coin, EggKind::Coin,
      EggKind::Coin, EggKind::Red,  EggKind::Red,  EggKind::Red,
      EggKind::Blue, EggKind::Blue, EggKind::Green, EggKind::Watch};
  const uint16_t slot =
      LEVEL_MAX_SPECIALS + boss.drops++ % (SPECIAL_SLOTS - LEVEL_MAX_SPECIALS);
  const float x = middle - EGG_SIZE / 2.0f;
  float ground = surfaceBelow(x, EGG_SIZE, boss.y, 4.0f, screenH);
  if (ground < 0) ground = boss.floor;
  eggs[slot] = {EggState::Falling,
                x,
                boss.y,
                0,
                ground,
                0,
                false,
                KINDS[random(sizeof(KINDS) / sizeof(KINDS[0]))]};
}

// Drops a tennis ball or cardboard box, unless enough are lying about.
void bossDropItem(float middle) {
  uint8_t lying = 0;
  for (const auto& it : items) lying += it.state == ItemState::Free;
  if (lying >= BOSS_MAX_ITEMS) return;
  for (auto& it : items) {
    if (it.state != ItemState::None) continue;
    const ItemKind kind =
        random(3) == 0 ? ItemKind::Cardboard : ItemKind::Ball;
    const int16_t size = kind == ItemKind::Ball ? BALL_SIZE : CARDBOARD_SIZE;
    it = {ItemState::Free, kind, middle - size / 2.0f, boss.y, 0, 0, false,
          true};
    return;
  }
}

// A shower from under the owl, spread out: enemies, two pickups and something
// to throw.
void bossSummon(Gorilla* gorillas, int16_t screenH) {
  constexpr float SPREAD = 28.0f;
  const auto at = [&](int place) {
    return constrain(boss.x + BOSS_W / 2.0f + place * SPREAD,
                     boss.left + TILE, boss.right - TILE);
  };
  // Two at first, three once it has been hit twice.
  const uint8_t enemies = boss.hits < 2 ? 2 : 3;
  for (uint8_t i = 0; i < enemies; ++i) {
    if (bossMinions(gorillas) >= BOSS_MAX_MINIONS) break;
    bossDropEnemy(gorillas, at(i - 1), screenH);
  }
  bossDropPickup(at(-2), screenH);
  bossDropPickup(at(2), screenH);
  bossDropItem(at(0));
  audioPlayTone(311, 120);
}

// The owl is dead: it tumbles away with everything it called in, and leaves
// its egg behind.
void bossDie(Gorilla* gorillas, float fromX) {
  boss.active = false;
  knockOff(sfbOwlUp, BOSS_ART_W, BOSS_ART_H,
           boss.x - (BOSS_ART_W - BOSS_W) / 2.0f, boss.y, fromX);
  for (uint8_t i = 0; i < MAX_GORILLAS; ++i) {
    Gorilla& g = gorillas[i];
    if (!g.alive) continue;
    g.alive = false;
    knockOff(g.red ? sfbRedGorilla : sfbGorilla, GORILLA_W, GORILLA_H, g.x, g.y,
             fromX);
  }
  for (auto& r : rats) {
    if (!r.active) continue;
    r.active = false;
    knockOff(sfbRat, RAT_W, RAT_H, r.x, r.y, fromX);
  }
  for (auto& f : foxes) {
    if (!f.active) continue;
    f.active = false;
    knockOff(sfbFox, FOX_W, FOX_H, f.x, f.y, fromX);
  }
  for (auto& f : frogs) {
    if (!f.active) continue;
    f.active = false;
    knockOff(sfbFrog, FROG_W, FROG_H, f.x, f.y, fromX);
  }
  for (auto& m : mages) {
    if (!m.active) continue;
    m.active = false;
    knockOff(sfbMage, MAGE_ART_W, MAGE_ART_H, m.x, m.y, fromX);
  }
  for (auto& b : blasts) b.life = 0;  // and any rings still in the air
  boss.eggOut = true;
  boss.eggX = boss.x + (BOSS_W - EGG_SIZE) / 2.0f;
  boss.eggY = boss.y;
  boss.eggVy = EGG_HOP_VELOCITY;  // it pops up, then falls
  audioPlayTone(1760, 400);
}

// A stomp or a thrown thing landed. Nothing happens while it is flickering. A
// hit that does count sets stopped time going again.
void bossHit(Gorilla* gorillas, Status& st, uint32_t now, float fromX) {
  if (now < boss.invulnUntil) return;
  st.timeStopUntil = 0;
  gTimeStopped = false;
  if (++boss.hits >= BOSS_HITS) {
    bossDie(gorillas, fromX);
    return;
  }
  boss.invulnUntil = now + BOSS_INVULN_MS;
  bossEnter(BossState::Rise);
  audioPlayTone(220, 200);
}

// Picks what comes after roaming.
void bossAttack(const Player& p, float left, float right) {
  enum class Attack : uint8_t { Swoop, Dive, Summon, Teleport };
  constexpr Attack ORDER[] = {
      Attack::Summon, Attack::Swoop,    Attack::Summon, Attack::Dive,
      Attack::Summon, Attack::Teleport, Attack::Summon, Attack::Swoop,
      Attack::Summon, Attack::Dive};
  const Attack next = ORDER[boss.attack];
  boss.attack = (boss.attack + 1) % (sizeof(ORDER) / sizeof(ORDER[0]));
  // Swoops and summons start from the side away from the bird.
  const float farSide =
      p.x + PLAYER_W / 2.0f < (boss.left + boss.right) / 2.0f ? right : left;
  switch (next) {
    case Attack::Swoop:
      boss.toX = farSide;
      bossEnter(BossState::LineUp);
      break;
    case Attack::Dive:
      bossEnter(BossState::Aim, BOSS_AIM_TICKS);
      break;
    case Attack::Summon:
      boss.toX = farSide;
      bossEnter(BossState::Summon, BOSS_SUMMON_TICKS);
      break;
    case Attack::Teleport:
      boss.diveNext = true;
      bossEnter(BossState::Vanish, BOSS_FADE_TICKS);
      audioPlayTone(466, 60);
      break;
  }
}

// One tick of the owl's flying.
void moveBoss(const Player& p, Gorilla* gorillas, int16_t screenH) {
  // It gets quicker with every hit.
  const float haste = 1.0f + 0.12f * boss.hits;
  if (p.onGround) boss.floor = p.y;
  // Kept clear of the timers when the bird is near the top of the map.
  const float highest = max(50.0f + BOSS_H / 2, boss.floor - 154.0f);
  const float hover = max(highest + 5.0f, boss.floor - 109.0f);
  const float left = boss.left + 2.0f;
  const float right = max(left, boss.right - BOSS_W - 2.0f);
  const float middle = (boss.left + boss.right) / 2.0f;
  const float overBird =
      constrain(p.x + (PLAYER_W - BOSS_W) / 2.0f, left, right);
  ++boss.age;
  switch (boss.state) {
    case BossState::Appear:
      if (--boss.timer == 0) {
        if (boss.diveNext) {
          boss.diveNext = false;
          bossEnter(BossState::Aim, BOSS_AIM_TICKS);
        } else {
          bossEnter(BossState::Roam, BOSS_ROAM_TICKS);
        }
      }
      break;
    case BossState::Roam: {
      const float angle = boss.age * 0.04f * haste;
      bossFlyTo(left + (right - left) * (0.5f + 0.5f * sinf(angle)),
                hover + 30.0f * sinf(2.0f * angle), 4.0f * haste);
      if (--boss.timer == 0) bossAttack(p, left, right);
      break;
    }
    case BossState::LineUp:
      if (bossFlyTo(boss.toX, hover, 5.0f * haste)) {
        boss.fromX = boss.x;
        boss.fromY = boss.y;
        boss.toX = boss.x < middle - BOSS_W / 2.0f ? right : left;
        // Low enough to need ducking or jumping, but clear of a crouched bird.
        boss.toY = max(hover, p.y - 19.0f);
        bossEnter(BossState::Swoop,
                  static_cast<uint16_t>(BOSS_SWOOP_TICKS / haste));
        audioPlayTone(587, 150);
      }
      break;
    case BossState::Swoop: {
      const uint16_t total = static_cast<uint16_t>(BOSS_SWOOP_TICKS / haste);
      --boss.timer;
      const float t = 1.0f - static_cast<float>(boss.timer) / total;
      boss.x = boss.fromX + (boss.toX - boss.fromX) * t;
      // Down quickly, level along the bottom, and up again.
      boss.y = boss.fromY + (boss.toY - boss.fromY) *
                                min(1.0f, 2.0f * sinf(PI * t));
      if (boss.timer == 0) bossEnter(BossState::Roam, BOSS_ROAM_TICKS / 2);
      break;
    }
    case BossState::Aim:
      bossFlyTo(overBird, highest + 15.0f, 5.0f * haste);
      if (--boss.timer == 0) {
        // It commits to where the bird is now.
        boss.toX = overBird;
        boss.toY = surfaceBelow(overBird, BOSS_W, p.y - 1.0f, 4.0f, screenH);
        if (boss.toY < 0) boss.toY = boss.floor;
        bossEnter(BossState::Dive);
        audioPlayTone(880, 100);
      }
      break;
    case BossState::Dive:
      if (bossFlyTo(boss.toX, boss.toY, 7.0f * haste)) {
        bossEnter(BossState::Dazed, BOSS_DAZED_TICKS - 4 * boss.hits);
        audioPlayTone(130, 100);
      }
      break;
    case BossState::Dazed:
      if (--boss.timer == 0) bossEnter(BossState::Rise);
      break;
    case BossState::Rise:
      if (bossFlyTo(boss.x, hover, 4.0f * haste)) {
        bossEnter(BossState::Roam, BOSS_ROAM_TICKS);
      }
      break;
    case BossState::Summon:
      // The wait only starts once it has got there.
      if (bossFlyTo(boss.toX, highest + 30.0f, 5.0f * haste) &&
          --boss.timer == 0) {
        bossSummon(gorillas, screenH);
        bossEnter(BossState::Roam, BOSS_ROAM_TICKS);
      }
      break;
    case BossState::Vanish:
      if (--boss.timer == 0) bossEnter(BossState::Gone, BOSS_GONE_TICKS);
      break;
    case BossState::Gone:
      if (--boss.timer == 0) {
        // Back right above the bird, ready to dive.
        boss.x = overBird;
        boss.y = highest + 15.0f;
        bossEnter(BossState::Appear, BOSS_FADE_TICKS);
        audioPlayTone(932, 60);
      }
      break;
  }
}

// The egg falls to whatever is below. True once the bird takes it, which it can
// only after it has landed, so that the last stomp does not snatch it unseen.
bool updateBossEgg(const Player& p, int16_t screenH) {
  const float prevY = boss.eggY;
  boss.eggVy = min(boss.eggVy + GRAVITY, MAX_FALL);
  boss.eggY += boss.eggVy;
  float surface = surfaceBelow(boss.eggX, EGG_SIZE, prevY, 4.0f, screenH);
  if (surface < 0) surface = screenH - TILE;  // never lost down a pit
  if (boss.eggVy < 0 || boss.eggY < surface) return false;
  boss.eggY = surface;
  boss.eggVy = 0;
  if (p.x + PLAYER_W <= boss.eggX || p.x >= boss.eggX + EGG_SIZE ||
      p.y <= boss.eggY - EGG_SIZE || p.y - boxHeight(p) >= boss.eggY) {
    return false;
  }
  boss.eggOut = false;
  audioPlayTone(2093, 120);
  return true;
}

// True when the owl's egg has been taken, which finishes the level.
bool updateBoss(Player& p, Gorilla* gorillas, Status& st, uint32_t now,
                int16_t screenH) {
  if (boss.eggOut) return updateBossEgg(p, screenH);
  if (!boss.active) return false;
  const float prevY = boss.y;
  if (!gTimeStopped) moveBoss(p, gorillas, screenH);
  // Faded out, even partly, it cannot be touched.
  if (boss.state == BossState::Appear || boss.state == BossState::Vanish ||
      boss.state == BossState::Gone) {
    return false;
  }

  // Thrown boxes and balls bounce off it, flickering or not.
  for (auto& it : items) {
    if (it.state != ItemState::Free || !it.thrown) continue;
    const float s = itemSize(it);
    if (it.x + s <= boss.x || it.x >= boss.x + BOSS_W ||
        it.y <= boss.y - BOSS_H || it.y - s >= boss.y) {
      continue;
    }
    const float fromX = it.x + s / 2.0f - it.vx * 4;
    it.thrown = false;
    it.vx = -it.vx * ITEM_BOUNCE;
    audioPlayTone(330, 40);
    bossHit(gorillas, st, now, fromX);
    if (!boss.active) return false;
  }

  const float top = boss.y - BOSS_H;
  if (!enemyOverlapX(p, boss.x, BOSS_W) || p.y + BIRD_SINK < top ||
      enemyHitTop(p) > boss.y) {
    return false;
  }
  if (cameDownOn(p, top + max(0.0f, prevY - boss.y))) {
    stompBounce(p, boss.y);
    bossHit(gorillas, st, now, p.x + PLAYER_W / 2.0f);
  } else if (boss.state != BossState::Dazed && now >= boss.invulnUntil) {
    hurtPlayer(p, st, now, boss.x + BOSS_W / 2.0f);
  }
  return false;
}

// Everything in the main level that is kept while the bird is in a sublevel.
struct AreaState {
  Box boxes[BOX_SLOTS];
  Egg eggs[SPECIAL_SLOTS];
  Rat rats[SPECIAL_SLOTS];
  Bean beans[BEAN_SLOTS];
  Item items[ITEM_SLOTS];
  Fox foxes[FOX_MAX];
  Frog frogs[FROG_MAX];
  Mage mages[MAGE_MAX];
  Key keys[KEY_SLOTS];
  Boss boss;
  uint8_t keysOwed;
  uint32_t opened[LEVEL_MAX_LOCK_COLS];
  Gorilla gorillas[MAX_GORILLAS];
  bool goldTaken[LEVEL_MAX_GOLDS];
  uint8_t goldCount;
  bool infinityTaken[LEVEL_MAX_INFINITIES];
  uint8_t infinityCount;
  bool coinTaken[LEVEL_MAX_COINS];
  bool greenTaken[LEVEL_MAX_GREENS];
};

// Several KB, so it is only held while the game runs. Null if there was no
// room, and then the vines lead nowhere.
AreaState* mainArea = nullptr;

struct AreaRoom {
  AreaRoom() { mainArea = static_cast<AreaState*>(malloc(sizeof(AreaState))); }
  ~AreaRoom() {
    free(mainArea);
    mainArea = nullptr;
  }
};

void saveArea(const Gorilla* gorillas) {
  if (mainArea == nullptr) return;
  memcpy(mainArea->boxes, boxes, sizeof(boxes));
  memcpy(mainArea->eggs, eggs, sizeof(eggs));
  memcpy(mainArea->rats, rats, sizeof(rats));
  memcpy(mainArea->beans, beans, sizeof(beans));
  memcpy(mainArea->items, items, sizeof(items));
  memcpy(mainArea->foxes, foxes, sizeof(foxes));
  memcpy(mainArea->frogs, frogs, sizeof(frogs));
  memcpy(mainArea->mages, mages, sizeof(mages));
  memcpy(mainArea->keys, keys, sizeof(keys));
  mainArea->boss = boss;
  mainArea->keysOwed = gKeysOwed;
  memcpy(mainArea->opened, gOpened, sizeof(gOpened));
  memcpy(mainArea->gorillas, gorillas, sizeof(mainArea->gorillas));
  memcpy(mainArea->goldTaken, goldTaken, sizeof(goldTaken));
  mainArea->goldCount = goldCount;
  memcpy(mainArea->infinityTaken, infinityTaken, sizeof(infinityTaken));
  mainArea->infinityCount = infinityCount;
  memcpy(mainArea->coinTaken, coinTaken, sizeof(coinTaken));
  memcpy(mainArea->greenTaken, greenTaken, sizeof(greenTaken));
}

void restoreArea(Gorilla* gorillas) {
  if (mainArea == nullptr) return;
  memcpy(boxes, mainArea->boxes, sizeof(boxes));
  memcpy(eggs, mainArea->eggs, sizeof(eggs));
  memcpy(rats, mainArea->rats, sizeof(rats));
  memcpy(beans, mainArea->beans, sizeof(beans));
  memcpy(items, mainArea->items, sizeof(items));
  memcpy(foxes, mainArea->foxes, sizeof(foxes));
  memcpy(frogs, mainArea->frogs, sizeof(frogs));
  memcpy(mages, mainArea->mages, sizeof(mages));
  memcpy(keys, mainArea->keys, sizeof(keys));
  boss = mainArea->boss;
  gKeysOwed = mainArea->keysOwed;
  memcpy(gOpened, mainArea->opened, sizeof(gOpened));
  for (auto& b : blasts) b.life = 0;
  memcpy(gorillas, mainArea->gorillas, sizeof(mainArea->gorillas));
  memcpy(goldTaken, mainArea->goldTaken, sizeof(goldTaken));
  goldCount = mainArea->goldCount;
  memcpy(infinityTaken, mainArea->infinityTaken, sizeof(infinityTaken));
  infinityCount = mainArea->infinityCount;
  memcpy(coinTaken, mainArea->coinTaken, sizeof(coinTaken));
  memcpy(greenTaken, mainArea->greenTaken, sizeof(greenTaken));
  clearParticles();
  for (auto& c : corpses) c.active = false;
  bumpedBox = nullptr;
}

// Take the carried bean out of the current area, if there is one.
bool takeCarriedBean(Bean& out) {
  const int i = carriedBean();
  if (i < 0) return false;
  out = beans[i];
  beans[i].state = BeanState::None;
  return true;
}

// Bring a carried bean into the current area.
void giveCarriedBean(const Bean& bean) {
  int slot = SPECIAL_SLOTS;
  while (slot < BEAN_SLOTS - 1 && beans[slot].state != BeanState::None) ++slot;
  beans[slot] = bean;
}

// The same for a carried box or ball.
bool takeCarriedItem(Item& out) {
  const int i = carriedItem();
  if (i < 0) return false;
  out = items[i];
  items[i].state = ItemState::None;
  return true;
}

void giveCarriedItem(const Item& item) {
  int slot = 0;
  while (slot < ITEM_SLOTS - 1 && items[slot].state != ItemState::None) ++slot;
  items[slot] = item;
}

// ---- Going between the main level and a sublevel ----------------------------
// The picture breaks up into bigger and bigger blocks, more and more of them
// black; the new place comes into view the same way backwards.
constexpr uint8_t WIPE_STEPS = 6;
// {block size in pixels, blocks in sixteen that are black}
constexpr uint8_t WIPE[WIPE_STEPS][2] = {{2, 0},  {4, 0},   {8, 3},
                                         {16, 7}, {16, 11}, {16, 16}};
constexpr uint32_t WIPE_STEP_MS = 35;

// Applies one step to `rows` rows of an 8-bit frame, w wide, whose first row is
// row `top` of the screen.
void pixelate(uint8_t* frame, int16_t w, int16_t rows, int16_t top,
              uint8_t block, uint8_t black) {
  for (int16_t by = -(top % block); by < rows; by += block) {
    const int16_t first = max<int16_t>(0, by);
    const int16_t end = min<int16_t>(rows, by + block);
    const int16_t middle = constrain(by + block / 2, first, end - 1);
    for (int16_t bx = 0; bx < w; bx += block) {
      const int16_t width = min<int16_t>(block, w - bx);
      uint32_t h = (bx / block) * 374761393u +
                   ((top + by) / block) * 668265263u;
      h = (h ^ (h >> 13)) * 1274126177u;
      const uint8_t color = ((h ^ (h >> 16)) % 16) < black
                                ? 0
                                : frame[middle * w + bx + width / 2];
      for (int16_t y = first; y < end; ++y) {
        memset(frame + y * w + bx, color, width);
      }
    }
  }
}

// Add what has been collected in the area being played to the level's record.
void recordEggs(const Level& main) {
  const int area = level == &main ? 0 : 1 + static_cast<int>(level - main.subs);
  if (area < 0 || area >= AREA_MAX) return;
  for (uint8_t i = 0; i < level->goldCount; ++i) {
    if (goldTaken[i]) goldGot[area] |= 1 << i;
  }
  infinityGot[area] = max(infinityGot[area], infinityCount);
  for (uint8_t i = 0; i < level->infinityCount; ++i) {
    if (infinityTaken[i]) infinityPlacedGot[area] |= 1u << i;
  }
  for (uint8_t i = 0; i < level->greenCount; ++i) {
    if (greenTaken[i]) greenGot[area] |= 1u << i;
  }
}

// ---- End of level screen ----------------------------------------------------
constexpr const char* SAVE_SPACE = "sfbirds";
constexpr const char* BEST_KEY = "bestMs";  // fastest run through every level

// The best saved time, or 0 if no run has been finished. `finishedMs` is the
// time of a run that has just been finished (0 if none), saved if it is faster.
uint32_t bestRunTime(uint32_t finishedMs, bool& newBest) {
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  uint32_t best = preferences.getUInt(BEST_KEY, 0);
  newBest = finishedMs > 0 && (best == 0 || finishedMs < best);
  if (newBest) {
    best = finishedMs;
    preferences.putUInt(BEST_KEY, best);
  }
  preferences.end();
  return best;
}

// Which of a level's golden eggs this attempt has collected, over all its
// areas: bit i is the i-th, main map first. `total` is how many there are.
uint8_t goldsGot(const Level& main, uint8_t& total) {
  uint8_t got = 0;
  total = 0;
  for (uint8_t area = 0; area <= main.subCount && area < AREA_MAX; ++area) {
    const Level& map = area == 0 ? main : main.subs[area - 1];
    for (uint8_t i = 0; i < map.goldCount && total < 8; ++i, ++total) {
      if ((goldGot[area] >> i) & 1) got |= 1 << total;
    }
  }
  return got;
}

// The golden eggs of LEVELS[index] collected in any run that finished it.
uint8_t savedGolds(uint8_t index) {
  char key[8];
  snprintf(key, sizeof(key), "gold%u", index);
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  const uint8_t got = preferences.getUChar(key, 0);
  preferences.end();
  return got;
}

// Adds what was collected to the saved record, as the level is finished.
void saveGolds(uint8_t index) {
  uint8_t total = 0;
  const uint8_t before = savedGolds(index);
  const uint8_t after = before | goldsGot(LEVELS[index], total);
  if (after == before) return;
  char key[8];
  snprintf(key, sizeof(key), "gold%u", index);
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  preferences.putUChar(key, after);
  preferences.end();
}

// The infinity eggs of LEVELS[index] found in any run that finished it, one bit
// each, over all its areas.
uint32_t savedInfinities(uint8_t index) {
  char key[8];
  snprintf(key, sizeof(key), "inf%u", index);
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  const uint32_t got = preferences.getUInt(key, 0);
  preferences.end();
  return got;
}

void saveInfinities(uint8_t index) {
  const Level& main = LEVELS[index];
  const uint32_t before = savedInfinities(index);
  uint32_t after = before;
  uint8_t place = 0;
  for (uint8_t area = 0; area <= main.subCount && area < AREA_MAX; ++area) {
    const uint8_t count = mapInfinities(area == 0 ? main : main.subs[area - 1]);
    for (uint8_t i = 0; i < count && place < 32; ++i, ++place) {
      if ((infinityPlacedGot[area] >> i) & 1) after |= 1u << place;
    }
  }
  if (after == before) return;
  char key[8];
  snprintf(key, sizeof(key), "inf%u", index);
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  preferences.putUInt(key, after);
  preferences.end();
}

// The fastest finish of LEVELS[index] on its own, or 0 if it has none.
uint32_t savedLevelTime(uint8_t index) {
  char key[8];
  snprintf(key, sizeof(key), "time%u", index);
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  const uint32_t ms = preferences.getUInt(key, 0);
  preferences.end();
  return ms;
}

void saveLevelTime(uint8_t index, uint32_t ms) {
  const uint32_t best = savedLevelTime(index);
  if (best != 0 && best <= ms) return;
  char key[8];
  snprintf(key, sizeof(key), "time%u", index);
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  preferences.putUInt(key, ms);
  preferences.end();
}

// How many levels can be played: the secret one only once it has been earned.
uint8_t levelsOpen() {
  if (LEVEL_COUNT <= STAR_LEVEL) return LEVEL_COUNT;
  for (uint8_t i = 0; i < STAR_LEVEL; ++i) {
    uint8_t total = 0;
    goldsGot(LEVELS[i], total);
    if ((savedGolds(i) & ((1 << total) - 1)) != (1 << total) - 1) {
      return STAR_LEVEL;
    }
  }
  return LEVEL_COUNT;
}

// Drawn straight to the screen: it does not move.
void drawLevelEnd(TFT_eSPI& d, const Level& main, uint8_t number, bool last,
                  uint32_t levelMs, uint32_t totalMs, int lives,
                  bool fullRun) {
  constexpr uint16_t BACK = 0x0008;  // dark blue
  constexpr int16_t LEFT = 14;
  constexpr int16_t ROW = 22;
  constexpr int16_t STEP = 18;  // between egg pictures
  const int16_t right = d.width() - LEFT;
  gCameraY = 0;
  gClipTop = 0;
  gClipBottom = d.height();
  d.fillScreen(BACK);
  d.setTextFont(1);
  d.setTextSize(2);

  char text[32];
  d.setTextDatum(TC_DATUM);
  d.setTextColor(TFT_YELLOW, BACK);
  if (last) {
    snprintf(text, sizeof(text), "ALL LEVELS COMPLETE!");
  } else {
    snprintf(text, sizeof(text), "LEVEL %d COMPLETE!", number);
  }
  d.drawString(text, d.width() / 2, 8);

  int16_t y = 36;
  const auto row = [&](const char* label, const char* value, uint16_t color) {
    d.setTextDatum(TL_DATUM);
    d.setTextColor(TFT_WHITE, BACK);
    d.drawString(label, LEFT, y);
    d.setTextDatum(TR_DATUM);
    d.setTextColor(color, BACK);
    d.drawString(value, right, y);
    y += ROW;
  };
  formatTime(text, sizeof(text), levelMs);
  // This level's time has been saved by now, so it is the best if it matches.
  row("Level time", text,
      levelMs <= savedLevelTime(number - 1) ? TFT_GREEN : TFT_WHITE);
  if (fullRun) {  // the run's total, and the best there has been
    formatTime(text, sizeof(text), totalMs);
    const int16_t totalY = y;
    row("Total time", text, TFT_WHITE);
    bool newBest = false;
    const uint32_t best = bestRunTime(number == STAR_LEVEL && fullRun ? totalMs : 0, newBest);
    if (newBest) {  // the total set it: show that one in green too
      d.setTextDatum(TR_DATUM);
      d.setTextColor(TFT_GREEN, BACK);
      d.drawString(text, right, totalY);
    }
    if (best > 0) {
      formatTime(text, sizeof(text), best);
    } else {
      snprintf(text, sizeof(text), "--");
    }
    row(newBest ? "NEW BEST TIME!" : "Best time", text,
        newBest ? TFT_YELLOW : TFT_WHITE);
  }

  // Golden eggs: every one in the level, dark if it was missed.
  uint8_t golds = 0;
  const uint8_t got = goldsGot(main, golds);
  uint16_t infinities = 0;
  for (uint8_t area = 0; area <= main.subCount && area < AREA_MAX; ++area) {
    infinities += infinityGot[area];
  }
  uint16_t dark[EGG_SIZE * EGG_SIZE];
  if (sfbGoldEgg != nullptr) darkenTile(sfbGoldEgg, dark);
  row("Golden eggs", golds == 0 ? "--" : "", TFT_WHITE);
  for (uint8_t i = 0; i < golds && sfbGoldEgg != nullptr; ++i) {
    drawScaled(d, right - STEP * (golds - i) + 2, y - ROW, 16, 16,
               (got >> i) & 1 ? sfbGoldEgg : dark, false, EGG_SIZE, 1);
  }
  // Infinity eggs: only the ones collected, never how many there are. With none
  // there is no row at all, so nothing hints that the level has any.
  if (infinities > 0 && infinities <= 6) {
    row("Infinity eggs", "", TFT_WHITE);
    for (uint16_t i = 0; i < infinities; ++i) {
      drawScaled(d, right - STEP * (infinities - i) + 2, y - ROW, 16, 16,
                 sfbInfinityEgg, false, EGG_SIZE, 1);
    }
  } else if (infinities > 6) {  // too many to line up
    snprintf(text, sizeof(text), "x%u", infinities);
    row("Infinity eggs", text, TFT_WHITE);
    drawScaled(d, right - d.textWidth(text) - STEP, y - ROW, 16, 16,
               sfbInfinityEgg, false, EGG_SIZE, 1);
  }
  snprintf(text, sizeof(text), "%d", lives);
  row("Lives", text, TFT_WHITE);
  snprintf(text, sizeof(text), "%u", coinCount);
  row("Coins", text, TFT_WHITE);

  // What each button does, in the order the buttons sit.
  const char* const actions[4] = {"Redo", "Restart", "Quit",
                                  last ? "Level 1" : "Next"};
  const int16_t slot = d.width() / 4;
  const int16_t top = d.height() - 42;
  d.setTextDatum(TC_DATUM);
  for (uint8_t i = 0; i < 4; ++i) {
    const int16_t x = i * slot;
    d.fillRoundRect(x + 2, top, slot - 4, 40, 5, TFT_BLACK);
    d.drawRoundRect(x + 2, top, slot - 4, 40, 5, TFT_YELLOW);
    snprintf(text, sizeof(text), "%d", i + 1);
    d.setTextSize(2);
    d.setTextColor(TFT_YELLOW, TFT_BLACK);
    d.drawString(text, x + slot / 2, top + 5);
    d.setTextSize(1);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.drawString(actions[i], x + slot / 2, top + 27);
  }
  d.setTextSize(1);
}

// A fresh press of any button. Whatever was held at the nest does not count.
Button waitForChoice() {
  delay(500);  // so mashing jump does not skip the screen
  waitForButtonRelease();
  readButtonEvent();
  Button choice = Button::None;
  while (choice == Button::None) {
    delay(10);
    choice = readButtonEvent();
  }
  waitForButtonRelease();
  return choice;
}

// Running out of lives. It stays until a button is pressed.
void showGameOver(TFT_eSPI& d) {
  gCameraY = 0;
  gClipTop = 0;
  gClipBottom = d.height();
  d.fillScreen(TFT_BLACK);
  d.setTextFont(1);
  d.setTextDatum(MC_DATUM);
  d.setTextSize(4);
  d.setTextColor(TFT_RED, TFT_BLACK);
  d.drawString("GAME OVER", d.width() / 2, 50);
  // The bird's face, as on the death screen.
  drawScaled(d, d.width() / 2 - 40, 90, 16, 12, sfbBird, false, 60, 5);
  d.setTextSize(2);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.drawString("Out of lives", d.width() / 2, 172);
  d.setTextSize(1);
  d.drawString("Press any button to start over", d.width() / 2,
               d.height() - 30);
  waitForChoice();
}

// ---- Level select -----------------------------------------------------------
// How many levels, counting from the first, have been beaten. Each one opens
// the next.
constexpr const char* BEATEN_KEY = "beaten";

uint8_t levelsBeaten() {
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  uint8_t beaten = preferences.getUChar(BEATEN_KEY, 0);
  // Saved by the earlier rule, once level 5 had been finished.
  if (preferences.getBool("select", false)) beaten = max<uint8_t>(beaten, 5);
  preferences.end();
  return beaten;
}

// Records that LEVELS[index] has been finished.
void saveBeaten(uint8_t index) {
  if (index < levelsBeaten()) return;
  Preferences preferences;
  preferences.begin(SAVE_SPACE, false);
  preferences.putUChar(BEATEN_KEY, index + 1);
  preferences.end();
}

// Controls, over the whole screen until a button is pressed.
void showHowToPlay(TFT_eSPI& d) {
  constexpr uint16_t BACK = 0x0008;  // dark blue
  constexpr const char* ROWS[][2] = {
      {"1 / 4", "Move left / right"},
      {"", "Press twice or keep holding to run"},
      {"3", "Jump (hold to go higher)"},
      {"", "Press again in the air to glide"},
      {"2", "Crouch / stand up"},
      {"", ""},
      {"Stomp", "Land on enemies; jump as you land"},
      {"", "to bounce higher"},
      {"Carry", "Crouch onto a box, ball or bean"},
      {"", "Hold 2 a moment to throw, longer to set down"},
      {"Vines", "3 climbs, 2 goes down, 1 / 4 steps off"},
      {"Pause", "Hold 2 for 3 seconds"},
      {"Quit", "Hold 3 for 3 seconds"}};
  d.fillScreen(BACK);
  d.setTextFont(1);
  d.setTextSize(2);
  d.setTextDatum(TC_DATUM);
  d.setTextColor(TFT_YELLOW, BACK);
  d.drawString("HOW TO PLAY", d.width() / 2, 10);
  d.setTextSize(1);
  d.setTextDatum(TL_DATUM);
  int16_t y = 40;
  for (const auto& row : ROWS) {
    d.setTextColor(TFT_YELLOW, BACK);
    d.drawString(row[0], 8, y);
    d.setTextColor(TFT_WHITE, BACK);
    d.drawString(row[1], 50, y);
    y += 14;
  }
  d.setTextDatum(TC_DATUM);
  d.drawString("Press any button to go back", d.width() / 2, d.height() - 16);
  waitForChoice();
}

// A five-pointed star centered on (x, y).
void drawStar(TFT_eSPI& d, int16_t x, int16_t y, int16_t radius,
              uint16_t color) {
  int16_t px[10];
  int16_t py[10];
  for (int i = 0; i < 10; ++i) {
    const float angle = PI * i / 5.0f - PI / 2.0f;  // the first points up
    const float reach = i % 2 == 0 ? radius : radius * 0.45f;
    px[i] = x + lroundf(cosf(angle) * reach);
    py[i] = y + lroundf(sinf(angle) * reach);
  }
  for (int i = 0; i < 10; ++i) {
    d.fillTriangle(x, y, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10],
                   color);
  }
}

// Shown on the way in. BTN1 and BTN4 move and BTN3 plays. BTN2 goes back to the
// menu, or held, shows how to play. Returns the level's place in LEVELS, or -1
// to leave.
int chooseLevel(TFT_eSPI& d) {
  constexpr uint16_t BACK = 0x0008;  // dark blue
  constexpr int16_t PER_ROW = 5;
  constexpr int16_t SIZE = 48;
  constexpr int16_t STEP = 58;
  constexpr uint32_t HELP_HOLD_MS = 600;
  int picked = 0;
  const uint8_t beaten = levelsBeaten();
  const bool starEarned = levelsOpen() == LEVEL_COUNT;
  const auto playable = [&](int i) {
    return i <= beaten && (i < STAR_LEVEL || starEarned);
  };
  bool redraw = true;  // everything, not just the boxes
  gCameraY = 0;
  gClipTop = 0;
  gClipBottom = d.height();
  uint16_t dark[EGG_SIZE * EGG_SIZE];
  if (sfbGoldEgg != nullptr) darkenTile(sfbGoldEgg, dark);
  waitForButtonRelease();  // the press that opened the game does not count
  readButtonEvent();
  while (true) {
    if (redraw) {
      redraw = false;
      d.fillScreen(BACK);
      d.setTextFont(1);
      d.setTextSize(2);
      d.setTextDatum(TC_DATUM);
      d.setTextColor(TFT_YELLOW, BACK);
      d.drawString("SELECT LEVEL", d.width() / 2, 8);
      d.setTextSize(1);
      d.setTextColor(TFT_WHITE, BACK);
      // The best times of levels 1-5 added up, once each has one.
      uint32_t sum = 0;
      bool complete = true;
      for (uint8_t i = 0; i < STAR_LEVEL && i < LEVEL_COUNT; ++i) {
        const uint32_t ms = savedLevelTime(i);
        complete = complete && ms > 0;
        sum += ms;
      }
      char total[16] = "--:--";
      if (complete) formatTime(total, sizeof(total), sum);
      // Beside it, the infinity eggs found out of all there are in the game.
      int found = 0;
      int there = 0;
      for (uint8_t i = 0; i < LEVEL_COUNT; ++i) {
        const Level& main = LEVELS[i];
        found += __builtin_popcount(savedInfinities(i));
        there += mapInfinities(main);
        for (uint8_t sub = 0; sub < main.subCount && sub + 1 < AREA_MAX; ++sub) {
          there += mapInfinities(main.subs[sub]);
        }
      }
      char line[48], eggs[24];
      snprintf(line, sizeof(line), "Total best 1-5: %s", total);
      snprintf(eggs, sizeof(eggs), "found: %d/%d", found, there);
      constexpr int16_t GAP = 16;
      constexpr int16_t ICON = 20;  // the egg and the space after it
      int16_t left =
          (d.width() - d.textWidth(line) - GAP - ICON - d.textWidth(eggs)) / 2;
      d.setTextDatum(TL_DATUM);
      d.drawString(line, left, 29);
      left += d.textWidth(line) + GAP;
      drawScaled(d, left, 25, 16, 16, sfbInfinityEgg, false, EGG_SIZE, 1);
      d.drawString(eggs, left + ICON, 29);
      d.setTextDatum(TC_DATUM);
      d.drawString("1/4: choose  3: play  2: menu (hold: help)",
                   d.width() / 2, d.height() - 16);
      if (!starEarned && LEVEL_COUNT > STAR_LEVEL) {
        d.drawString("Find every golden egg to open the star", d.width() / 2,
                     d.height() - 30);
      }
    }
    for (int i = 0; i < LEVEL_COUNT; ++i) {
      const int inRow = min<int>(PER_ROW, LEVEL_COUNT - i / PER_ROW * PER_ROW);
      const int16_t x = (d.width() - inRow * STEP + STEP - SIZE) / 2 +
                        (i % PER_ROW) * STEP;
      const int16_t y = 44 + i / PER_ROW * (SIZE + 32);
      // A locked level is dim, with a dim number.
      const uint16_t fill = i == picked      ? TFT_YELLOW
                            : playable(i)    ? 0x4208
                                             : 0x2104;
      const uint16_t ink = !playable(i)  ? 0x8410
                           : i == picked ? TFT_BLACK
                                         : TFT_WHITE;
      d.fillRoundRect(x, y, SIZE, SIZE, 6, fill);
      d.setTextColor(ink, fill);
      d.setTextDatum(MC_DATUM);
      d.setTextSize(2);
      char number[4];
      snprintf(number, sizeof(number), "%d", i + 1);
      const bool hasBoss = LEVELS[i].bossCol >= 0;
      if (i == STAR_LEVEL) {
        drawStar(d, x + SIZE / 2, y + SIZE / 2 + 1, 18, ink);
      } else {
        d.drawString(number, x + SIZE / 2, y + SIZE / 2 - (hasBoss ? 6 : 0));
      }
      if (hasBoss) {
        d.setTextSize(1);
        d.drawString("BOSS", x + SIZE / 2, y + SIZE - 10);
      }
      // Its golden eggs below, dark until collected, as during play.
      uint8_t total = 0;
      goldsGot(LEVELS[i], total);
      const uint8_t saved = savedGolds(i);
      for (uint8_t egg = 0; egg < total && sfbGoldEgg != nullptr; ++egg) {
        drawScaled(d, x + SIZE / 2 - (15 * total + 1) / 2 + 15 * egg,
                   y + SIZE + 3, 16, 16,
                   (saved >> egg) & 1 ? sfbGoldEgg : dark, false, EGG_SIZE, 1);
      }
      // And its best time, under them.
      char time[16] = "--:--";
      const uint32_t best = savedLevelTime(i);
      if (best > 0) formatTime(time, sizeof(time), best);
      d.setTextSize(1);
      d.setTextDatum(TC_DATUM);
      d.setTextColor(TFT_WHITE, BACK);
      d.drawString(time, x + SIZE / 2, y + SIZE + 21);
    }
    Button choice = Button::None;
    while (choice == Button::None) {
      delay(10);
      choice = readButtonEvent();
    }
    if (choice == Button::Button1) {
      picked = (picked + LEVEL_COUNT - 1) % LEVEL_COUNT;
    } else if (choice == Button::Button4) {
      picked = (picked + 1) % LEVEL_COUNT;
    } else if (choice == Button::Button2) {
      // A short press leaves; a held one explains the controls.
      const uint32_t since = millis();
      while (readButton() == Button::Button2 &&
             millis() - since < HELP_HOLD_MS) {
        delay(10);
      }
      if (millis() - since < HELP_HOLD_MS) return -1;
      audioPlayTone(880, 30);
      showHowToPlay(d);
      redraw = true;
      continue;
    } else if (playable(picked)) {
      return picked;
    } else {
      audioPlayTone(180, 120);  // still locked
      continue;
    }
    audioPlayTone(880, 30);
  }
}

// Shown when the bird dies with lives left: its face, a cross and how many
// lives remain. It stays until a button is pressed. Running out of lives has
// the game over banner instead.
void showDeath(TFT_eSPI& d, int lives) {
  constexpr int16_t HEAD_ROWS = 12;  // of the 16 x 32 standing picture
  constexpr int16_t ZOOM = 5;
  constexpr int16_t FACE_W = 16 * ZOOM;
  constexpr int16_t FACE_H = HEAD_ROWS * ZOOM;
  constexpr int16_t CROSS = 24;  // the white X, this wide and high
  constexpr int16_t GAP = 24;
  gCameraY = 0;
  gClipTop = 0;
  gClipBottom = d.height();
  d.fillScreen(TFT_BLACK);
  d.setTextFont(1);
  d.setTextSize(6);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  char count[8];
  snprintf(count, sizeof(count), "%d", lives);
  // Face, cross and count in a row, centered.
  const int16_t width = FACE_W + GAP + CROSS + GAP + d.textWidth(count);
  int16_t x = (d.width() - width) / 2;
  const int16_t middle = d.height() / 2 - 10;
  drawScaled(d, x, middle - FACE_H / 2, 16, HEAD_ROWS, sfbBird, false, FACE_H,
             ZOOM);
  x += FACE_W + GAP;
  for (int16_t i = 0; i < 5; ++i) {  // thick strokes
    d.drawLine(x + i, middle - CROSS / 2, x + CROSS - 5 + i, middle + CROSS / 2,
               TFT_WHITE);
    d.drawLine(x + CROSS - 5 + i, middle - CROSS / 2, x + i, middle + CROSS / 2,
               TFT_WHITE);
  }
  x += CROSS + GAP;
  d.setTextDatum(ML_DATUM);
  d.drawString(count, x, middle);
  d.setTextSize(1);
  d.setTextDatum(MC_DATUM);
  d.drawString("Press any button", d.width() / 2, d.height() - 30);
  waitForChoice();
}

void respawn(Player& p, int16_t screenH) {
  p = {static_cast<float>(level->startCol * TILE),
       static_cast<float>(spawnY(level->startRow, screenH)),
       0, 0, true, true, false, false, 0};
}
}  // namespace

void copySuperFlashySky(uint8_t* frame, int16_t offset) {
  copySky(frame, offset, sfbSkyHeight);
}

void drawSuperFlashySky(TFT_eSPI& d, int16_t offset, int16_t width,
                        int16_t height) {
  if (sfbSkyRuns == nullptr || sfbSkyRows == nullptr || width <= 0 ||
      height <= 0) {
    d.fillRect(0, 0, width, height, 0x5DFF);
    return;
  }
  if (offset < 0) offset = 0;
  offset %= sfbSkyWidth;
  uint8_t line[sfbSkyWidth];
  const int16_t rows = height < sfbSkyHeight ? height : sfbSkyHeight;
  for (int16_t y = 0; y < rows; ++y) {
    skyRow(y, line);
    int16_t x = 0;
    while (x < width) {
      const uint8_t color = line[(x + offset) % sfbSkyWidth];
      int16_t end = x + 1;
      while (end < width && line[(end + offset) % sfbSkyWidth] == color) {
        ++end;
      }
      d.drawFastHLine(x, y, end - x, d.color8to16(color));
      x = end;
    }
  }
}

void drawSuperFlashySkyThumbnail(TFT_eSPI& d, int16_t x, int16_t y, int16_t w,
                                 int16_t h) {
  if (sfbSkyRuns == nullptr || sfbSkyRows == nullptr) {
    d.fillRect(x, y, w, h, 0x5DFF);
    return;
  }
  uint8_t line[sfbSkyWidth];
  for (int16_t dy = 0; dy < h; ++dy) {
    skyRow(dy * sfbSkyHeight / h, line);
    for (int16_t dx = 0; dx < w; ++dx) {
      d.drawPixel(x + dx, y + dy, d.color8to16(line[dx * sfbSkyWidth / w]));
    }
  }
}

void drawSuperFlashyBirdsIcon(TFT_eSPI& d, int16_t x, int16_t y) {
  drawSuperFlashySkyThumbnail(d, x, y, 80, 58);
  if (sfbGrass == nullptr || sfbBird == nullptr) return;
  for (int16_t i = 0; i < 5; ++i) {
    const uint16_t* tile = sfbGrass;
    for (int16_t ty = 0; ty < 16; ++ty) {
      for (int16_t tx = 0; tx < 16; ++tx) {
        const uint16_t c =
            pgm_read_word(&tile[ty * 16 + tx]);
        if (c != SFB_TRANSPARENT) d.drawPixel(x + i * 16 + tx, y + 42 + ty, c);
      }
    }
  }
  // A mystery box over a brick on the right edge, and a golden egg on the
  // ground at the left.
  const auto stamp = [&](const uint16_t* art, int16_t left, int16_t top) {
    for (int16_t ty = 0; ty < 16; ++ty) {
      for (int16_t tx = 0; tx < 16; ++tx) {
        const uint16_t c = pgm_read_word(&art[ty * 16 + tx]);
        if (c != SFB_TRANSPARENT) d.drawPixel(left + tx, top + ty, c);
      }
    }
  };
  stamp(sfbMystery, x + 64, y + 6);
  stamp(sfbBox, x + 64, y + 22);
  stamp(sfbGoldEgg, x, y + 26);
  for (int16_t ty = 0; ty < 32; ++ty) {
    for (int16_t tx = 0; tx < 16; ++tx) {
      const uint16_t c = pgm_read_word(&sfbBird[ty * 16 + tx]);
      if (c != SFB_TRANSPARENT) d.drawPixel(x + 32 + tx, y + 14 + ty, c);
    }
  }
}

void runSuperFlashyBirds(TFT_eSPI& display) {
  const int16_t screenW = display.width();
  const int16_t screenH = display.height();
  // Take the frame buffer before the sprites, so it is one contiguous block.
  // Loading the art first splits the heap and this allocation fails, which
  // makes every tile paint straight to the panel.
  TFT_eSprite frame(&display);
  frame.setColorDepth(8);
  frame.createSprite(screenW, screenH);
  const AreaRoom areaRoom;

  SuperFlashyAssets art;
  bool fullFrame = frame.created();
  const auto loadArt = [&](bool withSky) {
    art.release();
    return loadSuperFlashyAssets(art, withSky);
  };
  if (fullFrame) {
    if (!loadArt(true)) {
      frame.deleteSprite();
      fullFrame = false;
      if (!loadArt(true) && !loadArt(false)) {
        display.fillScreen(TFT_BLACK);
        display.setTextDatum(MC_DATUM);
        display.setTextColor(TFT_WHITE, TFT_BLACK);
        display.drawString("Game art unavailable", display.width() / 2,
                           display.height() / 2);
        delay(1200);
        return;
      }
    }
  } else if (!loadArt(true) && !loadArt(false)) {
    display.fillScreen(TFT_BLACK);
    display.setTextDatum(MC_DATUM);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString("Game art unavailable", display.width() / 2,
                       display.height() / 2);
    delay(1200);
    return;
  }
  int16_t stripRows = screenH;
  if (!fullFrame) {
    // Wider strips mean fewer passes. 120 rows is half a screen.
    const int16_t choices[] = {120, 80, 48};
    const auto tryStrips = [&]() {
      for (int16_t rows : choices) {
        frame.setColorDepth(8);
        frame.createSprite(screenW, rows);
        if (frame.created()) {
          stripRows = rows;
          return true;
        }
      }
      return false;
    };
    if (!tryStrips()) {
      art.sky.release();
      tryStrips();
    }
  }
  bindSuperFlashyArt(art);

  waitForButtonRelease();
  audioBegin();

  gFrameBuffer =
      fullFrame ? static_cast<uint8_t*>(frame.getPointer()) : nullptr;
  gStripBuffer = !fullFrame && frame.created()
                     ? static_cast<uint8_t*>(frame.getPointer())
                     : nullptr;

  const int startLevel = chooseLevel(display);
  waitForButtonRelease();  // the press that chose it is not a jump
  // Only a run from level 1 can set a best time.
  bool fullRun = startLevel == 0;
  uint8_t levelIndex = max(0, startLevel);
  level = &LEVELS[levelIndex];
  int16_t worldH = level->rows * TILE;  // physics "screenH": the world bottom
  float cameraYf = 0;
  bool snapCamera = true;

  Player p;
  respawn(p, worldH);
  Gorilla gorillas[MAX_GORILLAS];
  initGorillas(gorillas, worldH);
  clearEggRecord();
  initObjects(worldH);
  gKeysHeld = 0;
  coinCount = 0;  // from here on they carry over, through levels and deaths
  Status status = {PLAYER_MAX_HP, 0, 0, START_LIVES};
  // What the bird had when this level began, for redoing it.
  int startHp = status.hp;
  int startLives = status.lives;
  uint16_t startCoins = 0;
  clearEggRecord();
  float visualSink = BIRD_SINK;

  // Double-press detection: when a direction button is pressed again within
  // DOUBLE_PRESS_MS of its last press, running turns on until it is released.
  Button lastDirection = Button::None;
  uint32_t lastDirectionPress = 0;
  Button steadyDirection = Button::None;  // held without a break
  uint32_t steadySince = 0;
  uint32_t exitHeldSince = 0;
  uint32_t pauseHeldSince = 0;
  bool crouchBeforeHold = false;  // to undo the toggle of a press that pauses
  // The times to beat (0: none yet), read from storage as a level starts.
  bool unusedNewBest = false;
  uint32_t levelBest = savedLevelTime(levelIndex);
  gSavedGolds = savedGolds(levelIndex);
  makeSilverEgg();
  uint32_t runBest = bestRunTime(0, unusedNewBest);
  uint32_t lastDirectionHeld = 0;
  uint32_t jumpBufferUntil = 0;
  uint32_t stompBoostUntil = 0;  // a jump press until then boosts off a stomp
  bool stompBoosting = false;    // rising from a boost: letting go keeps it
  bool crouchWanted = false;  // BTN2 toggles it
  uint32_t levelMs = 0;  // time on the current level (running through deaths)
  uint32_t totalMs = 0;  // time across all levels
  uint32_t lastTick = millis();
  bool gliding = false;       // toggled by jump in the air; ends on landing
  uint32_t lastFrame = millis();
  uint8_t skipped = 0;  // ticks in a row that were not drawn
  Button pendingDirection = Button::None;
  bool pendingJump = false;
  bool pendingCrouch = false;
  int climbing = -1;          // index of the vine being climbed
  bool inSublevel = false;
  int16_t vineCol = 0;        // column of the vine that led to the sublevel
  bool exitNeedsRelease = false;  // BTN3 was used for climbing
  uint32_t crouchHoldStart = 0;   // crouch pressed while carrying something
  bool dropCued = false;          // beeped: letting go now sets the item down
  int pitNumber = -1;             // sublevel of the safe pit it dropped into
  int16_t pitCol = 0;
  Hud shownHud = {};              // what the last frame showed, for wipes
  int16_t shownCameraX = 0;
  int16_t shownCameraY = 0;

  // One wipe over the scene as it is now: out to black, or back in from it.
  const auto wipe = [&](bool reveal, int16_t cameraX, int16_t cameraY) {
    if (!frame.created()) return;
    const int16_t band = fullFrame ? screenH : stripRows;
    for (uint8_t i = 0; i < WIPE_STEPS; ++i) {
      const uint8_t* step = WIPE[reveal ? WIPE_STEPS - 1 - i : i];
      for (int16_t top = 0; top < screenH; top += band) {
        const int16_t rows = min<int16_t>(band, screenH - top);
        gClipTop = top;
        gClipBottom = top + rows;
        frame.resetViewport();
        frame.fillSprite(TFT_BLACK);
        if (!fullFrame) frame.setViewport(0, -top, screenW, screenH, true);
        drawFrame(frame, p, gorillas, cameraX, cameraY, worldH, shownHud);
        frame.resetViewport();
        pixelate(static_cast<uint8_t*>(frame.getPointer()), screenW, rows, top,
                 step[0], step[1]);
        frame.pushSprite(0, top);
      }
      delay(WIPE_STEP_MS);
    }
    gClipTop = 0;
    gClipBottom = screenH;
  };
  // After switching maps: bring the bird's new surroundings into view.
  const auto wipeIn = [&]() {
    shownHud.exitHeldMs = 0;
    shownHud.blink = false;
    shownHud.gliding = false;
    shownHud.climbing = false;
    shownHud.sink = BIRD_SINK;
    const int16_t cameraX = constrain(
        static_cast<int16_t>(p.x + PLAYER_W / 2 - screenW / 2), 0,
        worldW() - screenW);
    const int16_t cameraY = static_cast<int16_t>(
        constrain(p.y - screenH * 0.6f, min<float>(0, worldH - screenH),
                  max<float>(0, worldH - screenH)));
    wipe(true, cameraX, cameraY);
    lastTick = lastFrame = millis();  // the wipes are not play time
  };
  // Into sublevel `target`. From the main level, falling out later drops the
  // bird back in above column returnCol.
  const auto enterSublevel = [&](int target, int16_t returnCol) {
    audioPlayTone(1568, 150);
    wipe(false, shownCameraX, shownCameraY);
    const Level& main = LEVELS[levelIndex];
    Bean carriedAlong;
    const bool bringBean = takeCarriedBean(carriedAlong);
    Item itemAlong;
    const bool bringItem = takeCarriedItem(itemAlong);
    if (!inSublevel) {
      vineCol = returnCol;
      saveArea(gorillas);
    }
    inSublevel = true;
    level = &main.subs[target];
    worldH = level->rows * TILE;
    respawn(p, worldH);
    if (level->startRow < 0) {  // no S in the sublevel: drop in
      p.y = min<float>(0, worldH - screenH);
      p.onGround = false;
    }
    initGorillas(gorillas, worldH);
    initObjects(worldH);
    if (bringBean) giveCarriedBean(carriedAlong);
    if (bringItem) giveCarriedItem(itemAlong);
    snapCamera = true;
    crouchWanted = false;
    gliding = false;
    climbing = -1;
    jumpBufferUntil = 0;
    wipeIn();
  };

  while (startLevel >= 0) {
    const uint32_t now = millis();
    const Button sampledEvent = readButtonEvent();
    const Button held = readButton();
    if (sampledEvent == Button::Button1 ||
        sampledEvent == Button::Button4) {
      pendingDirection = sampledEvent;
    } else if (sampledEvent == Button::Button3) {
      pendingJump = true;
    } else if (sampledEvent == Button::Button2) {
      pendingCrouch = true;
    }
    if (now - lastFrame < FRAME_MS) {
      delay(2);
      continue;
    }
    // One tick of the game every FRAME_MS, however long drawing takes: when
    // ticks are owed, they run without drawing so the game does not slow down.
    // After a long stall the owed ones are dropped instead.
    lastFrame = now - lastFrame > MAX_CATCH_UP * FRAME_MS ? now
                                                          : lastFrame + FRAME_MS;

    // Level and total timers (a long stall, like the end of level screen,
    // does not count).
    const uint32_t dt = min<uint32_t>(now - lastTick, 100);
    lastTick = now;
    gTimeStopped = now < status.timeStopUntil;
    if (!gTimeStopped) {
      levelMs += dt;
      totalMs += dt;
      gAnimMs = now;
    }

    const Button event = pendingDirection;
    pendingDirection = Button::None;

    if (event == Button::Button1 || event == Button::Button4) {
      if (event == lastDirection && now - lastDirectionPress <= DOUBLE_PRESS_MS) {
        p.running = true;
      }
      lastDirection = event;
      lastDirectionPress = now;
    }

    // Pause: hold BTN2 as long as it takes to quit. Not on a vine, where
    // holding it climbs down.
    uint32_t pauseHeld = 0;
    if (held == Button::Button2 && climbing < 0) {
      if (pauseHeldSince == 0) pauseHeldSince = now;
      pauseHeld = now - pauseHeldSince;
    } else {
      pauseHeldSince = 0;
    }
    if (pauseHeld >= EXIT_HOLD_MS) {
      crouchWanted = crouchBeforeHold;
      crouchHoldStart = 0;  // what is carried stays carried
      showHowToPlay(display);
      // Nothing that runs out did so while the game was paused.
      const uint32_t after = millis();
      const uint32_t paused = after - now;
      for (uint32_t* until :
           {&status.invulnUntil, &status.speedBoostUntil,
            &status.timeStopUntil, &boss.invulnUntil}) {
        if (*until > now) *until += paused;
      }
      pauseHeldSince = 0;
      pendingDirection = Button::None;
      pendingJump = false;
      pendingCrouch = false;
      lastDirectionHeld = 0;
      lastTick = lastFrame = after;
      continue;
    }

    // Quit: hold BTN3 for EXIT_HOLD_MS.
    bool quitHeld = false;
    uint32_t exitHeld = 0;
    if (held != Button::Button3) exitNeedsRelease = false;
    if (climbing >= 0 && held == Button::Button3) exitNeedsRelease = true;
    if (held == Button::Button3 && !exitNeedsRelease) {
      if (exitHeldSince == 0) exitHeldSince = now;
      exitHeld = now - exitHeldSince;
      if (exitHeld >= EXIT_HOLD_MS) {
        quitHeld = true;
      }
    } else {
      exitHeldSince = 0;
    }

    const bool wantLeft = held == Button::Button1;
    const bool wantRight = held == Button::Button4;
    const bool wantJump = held == Button::Button3;
    if (wantLeft || wantRight) lastDirectionHeld = now;
    // The world y of the highest the camera can see.
    const float skyY = min<float>(0, worldH - screenH);

    // A direction press steps off a vine.
    if (climbing >= 0 &&
        (event == Button::Button1 || event == Button::Button4)) {
      climbing = -1;
      p.vx = event == Button::Button1 ? -WALK_SPEED : WALK_SPEED;
    }

    // A jump needs a fresh press (holding BTN3 to exit must not bounce).
    if (pendingJump) {
      pendingJump = false;
      const int vine = climbing < 0 ? findVine(p) : -1;
      if (vine >= 0) {  // grab the vine
        climbing = vine;
        exitNeedsRelease = true;
        exitHeldSince = 0;
        jumpBufferUntil = 0;
        gliding = false;
        crouchWanted = false;
        p.running = false;
      } else if (climbing < 0 && now < stompBoostUntil) {
        p.vy = stompBoostVelocity(p);
        p.onGround = false;
        stompBoostUntil = 0;
        stompBoosting = true;
        jumpBufferUntil = 0;
        gliding = false;
        audioPlayTone(1100, 60);
      } else if (climbing < 0) {
        jumpBufferUntil = now + JUMP_BUFFER_MS;
        // Pressing jump again while already in the air toggles the glide.
        if (!p.onGround) gliding = !gliding;
      }
    }
    const bool coasting = now - lastDirectionHeld < MOMENTUM_GRACE_MS;

    if (!wantLeft && !wantRight && p.onGround && !coasting &&
        fabsf(p.vx) <= WALK_SPEED) {
      p.running = false;
    }
    if ((wantLeft && p.vx > 0 && p.onGround) ||
        (wantRight && p.vx < 0 && p.onGround)) {
      p.running = false;  // turning around ends the run
    }
    const Button direction = wantLeft || wantRight ? held : Button::None;
    if (direction != steadyDirection) {
      steadyDirection = direction;
      steadySince = now;
    } else if (direction != Button::None && p.onGround && !p.ducking &&
               now - steadySince >= RUN_HOLD_MS) {
      p.running = true;
    }

    // BTN2 toggles the crouch (one block tall). If a block is overhead the bird
    // is held crouched even after toggling off, and stands up by itself as soon
    // as it is out from under it.
    // Crouch toggles as usual. Carrying a bean, the toggle waits for the button
    // to be let go: held for a second, it sets the bean down instead.
    if (pendingCrouch) {
      pendingCrouch = false;
      crouchBeforeHold = crouchWanted;
      if (climbing >= 0) {
        // Held, it climbs down.
      } else if (carriedBean() >= 0 || carriedItem() >= 0) {
        crouchHoldStart = now;
        dropCued = false;
      } else {
        crouchWanted = !crouchWanted;
      }
    }
    if (crouchHoldStart != 0) {
      const int carried = carriedBean();
      const int item = carriedItem();
      if (climbing >= 0 || (carried < 0 && item < 0)) {
        crouchHoldStart = 0;
      } else if (item >= 0) {
        // Decided on release: a tap toggles the crouch, a hold throws, a long
        // hold sets the item down.
        const uint32_t heldMs = now - crouchHoldStart;
        if (held == Button::Button2) {
          if (heldMs >= ITEM_DROP_HOLD_MS && !dropCued) {
            dropCued = true;
            audioPlayTone(440, 30);
          }
        } else {
          crouchHoldStart = 0;
          if (heldMs >= ITEM_DROP_HOLD_MS) {
            if (placeItem(items[item], p, worldH)) {
              crouchWanted = true;
              p.vx = 0;
              lastDirectionHeld = 0;
            }
          } else if (heldMs >= THROW_HOLD_MS) {
            throwItem(items[item], p, worldH);
          } else {
            crouchWanted = !crouchWanted;
          }
        }
      } else if (held != Button::Button2) {
        crouchWanted = !crouchWanted;  // a short press
        crouchHoldStart = 0;
      } else if (now - crouchHoldStart >= BEAN_DROP_HOLD_MS) {
        crouchHoldStart = 0;
        if (placeBean(beans[carried], p, worldH)) {
          crouchWanted = true;  // set down from a crouch
          p.vx = 0;
          lastDirectionHeld = 0;
        }
      }
    }
    if (climbing >= 0) {
      // On a vine: hold jump to go up, crouch to go down, else hang. Blocks
      // do not stop a climbing bird.
      const Bean& vine = beans[climbing];
      p.x = vine.col * TILE + (TILE - PLAYER_W) / 2.0f;
      p.vx = 0;
      p.vy = 0;
      p.onGround = false;
      p.ducking = false;
      stompBoosting = false;
      if (wantJump) p.y -= CLIMB_SPEED;
      if (held == Button::Button2) p.y += CLIMB_SPEED;
      if (p.y < vine.top) p.y = vine.top;
      if (held == Button::Button2 && p.y >= vine.y) {  // climbed down
        p.y = vine.y;
        p.onGround = true;
        climbing = -1;
      }
      gBirdPrevY = p.y;  // climbing never stomps
    } else {
      gBirdPrevY = p.y;
      p.ducking = crouchWanted || !hasHeadroom(p, worldH);
      if (p.ducking) p.running = false;

      // Horizontal movement (a crouched bird has its own speed).
      const float speedMul = now < status.speedBoostUntil ? BOOST_SPEED_FACTOR : 1.0f;
      const float maxSpeed =
          p.ducking ? CROUCH_SPEED : (p.running ? RUN_SPEED : WALK_SPEED) * speedMul;
      if (wantLeft || wantRight) {
      const float dir = wantLeft ? -1.0f : 1.0f;
      p.facingRight = !wantLeft;
      const float accel = p.onGround ? ACCEL : AIR_ACCEL;
      p.vx += dir * accel;
      if (fabsf(p.vx) > maxSpeed) {
        p.vx = dir * maxSpeed;
      }
    } else if (p.onGround && !coasting) {
      p.vx = p.vx > 0 ? max(0.0f, p.vx - GROUND_FRICTION)
                      : min(0.0f, p.vx + GROUND_FRICTION);
    }  // no friction in the air: momentum carries the jump
      if (p.ducking && p.onGround && fabsf(p.vx) > maxSpeed) {
        // Crouching while moving fast: slow down to the crouch walking speed.
        p.vx = p.vx > 0 ? max(maxSpeed, p.vx - GROUND_FRICTION)
                        : min(-maxSpeed, p.vx + GROUND_FRICTION);
      }

    // Jump (variable height) and gravity.
    if (p.onGround && now < jumpBufferUntil) {
      jumpBufferUntil = 0;
      p.vy = JUMP_VELOCITY;
      p.onGround = false;
      audioPlayTone(660, 25);
    }
      if (p.vy >= 0) stompBoosting = false;
      if (!wantJump && !stompBoosting && p.vy < JUMP_CUT_VELOCITY) {
      p.vy = JUMP_CUT_VELOCITY;
    }
      // Gliding cuts gravity (and the fall speed) while the bird is falling.
      p.vy += (gliding && p.vy >= 0) ? GRAVITY * GLIDE_GRAVITY_FACTOR : GRAVITY;
      const float maxFall = gliding ? MAX_FALL * GLIDE_MAX_FALL_FACTOR : MAX_FALL;
      if (p.vy > maxFall) p.vy = maxFall;

    const float prevX = p.x;
      // Gliding covers more ground; vx itself is untouched, so the extra speed
      // ends as soon as the glide does.
      p.x += gliding ? p.vx * GLIDE_SPEED_FACTOR : p.vx;
    if (p.onGround && !p.ducking && fabsf(p.vx) > 0.3f) {
      p.stride += p.running ? RUN_FRAMES_PER_TICK : WALK_FRAMES_PER_TICK;
    } else if (p.onGround) {
      p.stride = 0;  // start every walk from the first frame
    }
    p.y += p.vy;

    // Keep the player inside the world's left and right bounds in the air.
      // A gliding bird keeps its speed against a wall, and goes on once past it.
      if (p.x < 0) { p.x = 0; if (!gliding) p.vx = 0; }
      if (p.x + PLAYER_W > worldW()) {
        p.x = worldW() - PLAYER_W;
        if (!gliding) p.vx = 0;
      }

    // Land on a surface under the bird's center (a pit has none), bump the
    // head on tile undersides, and block the sides of solid tiles.
      p.onGround = landOnSurface(p, worldH);
      breakBricksAhead(p, prevX, gorillas);
      resolveWalls(p, prevX, worldH, gliding && !p.onGround);
      bumpHead(p, worldH);
      unstick(p, worldH);
    }
    if (p.onGround) gliding = false;
    const bool fell = p.y > worldH + FALL_RESET_DEPTH;
    if (fell && !inSublevel) audioPlayTone(220, 120);
    // Whether the bird is dropping through a safe pit: noted as it passes the
    // lowest row, so drifting sideways further down does not matter.
    if (p.y <= worldH - TILE / 2) {
      pitNumber = -1;
    } else if (pitNumber < 0 && climbing < 0) {
      for (const float at : {p.x + PLAYER_W / 2.0f, p.x,
                             p.x + PLAYER_W - 0.01f}) {
        pitNumber = safePitAt(columnAt(at));
        if (pitNumber >= 0) {
          pitCol = columnAt(at);
          break;
        }
      }
    }

    if (bumpedBox != nullptr) {
      knockEnemiesOn(*bumpedBox, gorillas, p.x + PLAYER_W / 2.0f);
      bumpedBox = nullptr;
    }
    updateItems(p, gorillas, status, now, worldH);
    gStomped = false;
    gGliding = gliding;
    updateGorillas(gorillas, p, worldH);
    updateParticles();
    updateCorpses(worldH);
    bool levelDone = updateObjects(p, status, now, worldH, gorillas);
    if (updateBoss(p, gorillas, status, now, worldH)) levelDone = true;
    updateKeys(p, gorillas, screenW, worldH, cameraYf);
    changeBricks(gorillas, worldH);
    updateBeans(p, worldH, skyY);
    recordEggs(LEVELS[levelIndex]);
    if (gStomped) {
      if (now < jumpBufferUntil) {  // pressed just before landing
        p.vy = stompBoostVelocity(p);
        stompBoosting = true;
        stompBoostUntil = 0;
        jumpBufferUntil = 0;
        gliding = false;
        audioPlayTone(1100, 60);
      } else {
        stompBoosting = false;
        stompBoostUntil = now + STOMP_BOOST_MS;
      }
    }
    while (coinCount >= COINS_PER_LIFE) {
      coinCount -= COINS_PER_LIFE;
      ++status.lives;
      audioPlayTone(1760, 150);
    }
    // Being bitten or bumped knocks the bird off a vine.
    if (climbing >= 0 && (p.vx != 0 || p.vy != 0)) climbing = -1;

    bool gameOver = false;
    // Off the screen through a safe pit, it goes to the pit's sublevel.
    const int pitTarget =
        pitNumber >= 0 && mainArea != nullptr
            ? sublevelNumbered(LEVELS[levelIndex], pitNumber)
            : -1;
    if (pitTarget >= 0 && status.hp > 0 && p.y - boxHeight(p) > worldH) {
      pitNumber = -1;
      // Coming back out, it lands beside the pit, on the side it came from.
      enterSublevel(pitTarget, groundBeside(pitCol, p.facingRight ? -1 : 1));
    } else if (fell && inSublevel && status.hp > 0) {
      // Falling out of a sublevel is safe: drop back in from the sky above the
      // vine that led there.
      wipe(false, shownCameraX, shownCameraY);
      Bean carriedAlong;
      const bool bringBean = takeCarriedBean(carriedAlong);
      Item itemAlong;
      const bool bringItem = takeCarriedItem(itemAlong);
      inSublevel = false;
      level = &LEVELS[levelIndex];
      worldH = level->rows * TILE;
      restoreArea(gorillas);
      if (bringBean) giveCarriedBean(carriedAlong);
      if (bringItem) giveCarriedItem(itemAlong);
      p = {static_cast<float>(vineCol * TILE),
           min<float>(0, worldH - screenH),
           0, 0, false, p.facingRight, false, false, 0};
      snapCamera = true;
      crouchWanted = false;
      gliding = false;
      climbing = -1;
      wipeIn();
    } else if (fell || status.hp <= 0) {
      levelDone = false;  // dying on the nest does not count
      gameOver = --status.lives <= 0;
      climbing = -1;
      if (!gameOver) {  // try this level again, from the main map
        showDeath(display, status.lives);
        // The press that left the screen is not meant for the next try.
        lastDirectionHeld = 0;
        exitHeldSince = 0;
        pendingDirection = Button::None;
        pendingJump = false;
        pendingCrouch = false;
        inSublevel = false;
        level = &LEVELS[levelIndex];
        worldH = level->rows * TILE;
        respawn(p, worldH);
        initGorillas(gorillas, worldH);
        clearEggRecord();
        initObjects(worldH);
        gKeysHeld = 0;
        snapCamera = true;
        crouchWanted = false;
        gliding = false;
        status = {PLAYER_MAX_HP, 0, 0, status.lives};
      }
    } else if (climbing >= 0 && p.y <= skyY + 0.5f) {
      // Climbed off the top of the screen.
      const Bean& vine = beans[climbing];
      const int16_t row =
          static_cast<int16_t>(lroundf((worldH - vine.y) / TILE));
      const Level& main = LEVELS[levelIndex];
      const int target = sublevelFor(*level, main, vine.col, row);
      if (target >= 0 && mainArea != nullptr) enterSublevel(target, vine.col);
    }
    // Ease the sink so the bird glides on and off boxes instead of popping.
    const float sinkTarget = targetSink(p, worldH);
    visualSink += constrain(sinkTarget - visualSink, -3.0f, 3.0f);
    // Which of the level's golden eggs are collected, over all its areas.
    uint8_t goldSlots = 0;
    const uint8_t goldMask =
        goldsGot(LEVELS[levelIndex], goldSlots) | gSavedGolds;
    const Hud hud = {
        exitHeld, pauseHeld,
        levelBest == 0 || levelMs < levelBest,
        // Only a run from level 1 through level 5 has a total to beat.
        fullRun && levelIndex < STAR_LEVEL &&
            (runBest == 0 || totalMs < runBest),
        fullRun,
        now < status.speedBoostUntil ? status.speedBoostUntil - now : 0,
        status.hp, status.lives,
        now < status.invulnUntil && (now / 100) % 2 == 0, gliding,
        climbing >= 0, visualSink,
        levelMs, totalMs,
        crouchHoldStart != 0 && dropCued, goldSlots, goldMask,
        now < status.timeStopUntil ? status.timeStopUntil - now : 0};

    // Camera follows the player, clamped to the world. A world shorter than
    // the screen sits at the bottom of it.
    int16_t cameraX = static_cast<int16_t>(p.x + PLAYER_W / 2 - screenW / 2);
    cameraX = constrain(cameraX, 0, worldW() - screenW);
    const float camLo = min<float>(0, worldH - screenH);
    const float camHi = max<float>(0, worldH - screenH);
    const float wantY = constrain(p.y - screenH * 0.6f, camLo, camHi);
    if (snapCamera) {
      cameraYf = wantY;
      snapCamera = false;
    } else {
      cameraYf += (wantY - cameraYf) * 0.2f;
    }
    const int16_t cameraY = static_cast<int16_t>(cameraYf);

    shownHud = hud;
    shownCameraX = cameraX;
    shownCameraY = cameraY;

    const auto drawScene = [&](TFT_eSPI& target) {
      drawFrame(target, p, gorillas, cameraX, cameraY, worldH, hud);
    };
    const bool behind =
        millis() - lastFrame >= FRAME_MS && skipped < MAX_SKIPPED;
    skipped = behind ? skipped + 1 : 0;
    if (behind) {
      // Draw on a later tick.
    } else if (fullFrame) {
      gClipTop = 0;
      gClipBottom = screenH;
      drawScene(frame);
      frame.pushSprite(0, 0);
    } else if (frame.created()) {
      // Each strip draws only its own rows, so the frame costs one pass.
      for (int16_t top = 0; top < screenH; top += stripRows) {
        gClipTop = top;
        gClipBottom = top + stripRows;
        frame.resetViewport();
        frame.fillSprite(TFT_BLACK);
        frame.setViewport(0, -top, screenW, screenH, true);
        drawScene(frame);
        frame.resetViewport();
        frame.pushSprite(0, top);
      }
      gClipTop = 0;
      gClipBottom = screenH;
    } else {
      gClipTop = 0;
      gClipBottom = screenH;
      drawScene(display);
    }

    if (levelDone || gameOver || quitHeld) {
      if (levelDone || gameOver) {
        audioPlayTone(gameOver ? 160 : 1320, gameOver ? 300 : 80);
      }
      Button choice = Button::None;
      if (gameOver) {
        showGameOver(display);
      } else if (!levelDone) {
        choice = Button::Button3;  // quit part way through
      } else {
        saveBeaten(levelIndex);
        saveGolds(levelIndex);
        saveInfinities(levelIndex);
        saveLevelTime(levelIndex, levelMs);
        delay(600);  // a moment on the nest first
        drawLevelEnd(display, LEVELS[levelIndex], levelIndex + 1,
                     levelIndex + 1 >= levelsOpen(), levelMs, totalMs,
                     status.lives, fullRun);
        choice = waitForChoice();
      }
      // Quitting after a level goes back to level select, and only from there
      // out of the game.
      int picked = -1;
      if (choice == Button::Button3) {
        picked = chooseLevel(display);
        if (picked < 0) break;
        waitForButtonRelease();  // the press that chose it is not a jump
      }
      lastTick = millis();
      levelMs = 0;
      if (picked >= 0) {  // a fresh start at the level chosen
        levelIndex = picked;
        fullRun = picked == 0;
        totalMs = 0;
        status.hp = PLAYER_MAX_HP;
        status.lives = START_LIVES;
        coinCount = 0;
      } else if (gameOver || choice == Button::Button2) {  // restart the game
        levelIndex = 0;
        fullRun = true;
        totalMs = 0;
        status.hp = PLAYER_MAX_HP;
        status.lives = START_LIVES;
        coinCount = 0;
      } else if (choice == Button::Button1) {
        // Redo: hearts, lives and coins go back; the total time runs on.
        status.hp = startHp;
        status.lives = startLives;
        coinCount = startCoins;
      } else {
        levelIndex = (levelIndex + 1) % levelsOpen();
        if (levelIndex == 0) {  // a new run
          totalMs = 0;
          fullRun = true;
        }
      }
      startHp = status.hp;
      startLives = status.lives;
      startCoins = coinCount;
      clearEggRecord();
      pendingDirection = Button::None;
      pendingJump = false;
      pendingCrouch = false;
      exitHeldSince = 0;
      lastDirectionHeld = 0;
      level = &LEVELS[levelIndex];
      levelBest = savedLevelTime(levelIndex);
      gSavedGolds = savedGolds(levelIndex);
      runBest = bestRunTime(0, unusedNewBest);
      worldH = level->rows * TILE;
      inSublevel = false;
      climbing = -1;
      snapCamera = true;
      crouchWanted = false;
      gliding = false;
      respawn(p, worldH);
      initGorillas(gorillas, worldH);
      initObjects(worldH);
      gKeysHeld = 0;
      status.invulnUntil = 0;
      status.speedBoostUntil = 0;
      status.timeStopUntil = 0;
      visualSink = BIRD_SINK;
      jumpBufferUntil = 0;
      lastFrame = millis();
    }
  }

  audioEnd();
  frame.deleteSprite();
  gFrameBuffer = nullptr;
  gStripBuffer = nullptr;
  art.release();
  waitForButtonRelease();
}
