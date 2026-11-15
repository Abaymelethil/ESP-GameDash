// Dino Run for ESP32 + 1.8" ST7735 TFT (160x128 landscape)
// Board: ESP32 Dev Module | Same wiring/User_Setup.h as the other games in this loader.
//
// Controls: UP / SELECT = jump (also starts the game / restarts after a crash)
//           DOWN        = duck (hold). Holding DOWN while falling fast-falls.
// The high score is saved in the ESP32's flash and survives power-off.
//
// Looks and plays like the Chrome offline dino game:
//   * Sprites are pixel-for-pixel Chrome-style bitmaps (dino, ducking dino, cacti,
//     pterodactyl with flapping wings, outline clouds, speckled ground with bumps)
//   * Starts EASY and ramps up gradually. Everything is unlocked by score:
//         0 - 60   : lone small cactus only, wide gaps, slow
//        60 -      : pairs of small cacti
//       150 -      : big cactus
//       250 -      : triples of small cacti
//       300 -      : the first BIRDS - high ones you can simply run under
//       400 -      : bigger cactus groups + MID birds (duck under them or jump)
//       550 -      : LOW birds (jump them)  - speed keeps climbing until ~770
//   * Night mode fades in/out every 700 points (moon + stars), score blinks every 100
//   * Frame-locked physics: the game runs at the same speed no matter how long the
//     screen takes to draw (the old version ran its logic once per loop() pass)
//
// Wiring (same as snake.ino):
//   TFT: SCK=D18 MOSI=D23 CS=D5 DC=D21 RST=D22 LED=D13
//   Buttons (to GND, internal pull-ups): UP=D32 DOWN=D33 LEFT=D25 RIGHT=D26 SELECT=D27
//   Buzzer: D16 (passive/piezo buzzer, driven with tone())
//
// Sound: jump blip, a score-checkpoint chime every 100 points, and a low game-over
// buzz - modeled after the Chrome dino game's cues as closely as a single-tone piezo
// allows. Muted by default; tap DOWN three times quickly (within the game, on the
// title screen, while dead - any time) to toggle sound on/off. A short confirmation
// chirp plays when you turn it back on.

#include <TFT_eSPI.h>
#include "launcher_exit.h"   // hold UP+DOWN+SELECT to return to the loader
#include <Preferences.h>

#define BL_PIN 13
#define BL_ALWAYS_ON false   // true = ignore BL_PIN (wire LED to 3V3 instead)
#define SD_CS  4             // kept high so the SD card stays quiet on the shared bus
#define BUZZER_PIN 16        // passive piezo buzzer, driven with tone()

// Order matters: UP, DOWN, LEFT, RIGHT, SELECT
const uint8_t BTN_PINS[5] = {32, 33, 25, 26, 27};
#define B_UP     (1 << 0)
#define B_DOWN   (1 << 1)
#define B_LEFT   (1 << 2)
#define B_RIGHT  (1 << 3)
#define B_SELECT (1 << 4)

// ---------------- Screen / timing ----------------
const int W = 160, H = 128;
const int GY = 110;                // ground line (y of the horizon line)
const uint32_t FRAME_MS = 16;      // one game step per 16 ms (~60 fps)

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr = TFT_eSprite(&tft);
Preferences prefs;

// ---------------- Difficulty tuning ----------------
// Everything that makes the game harder over time lives here.
const float SPEED_START = 2.2f;      // px per frame at score 0 (calm)
const float SPEED_MAX   = 4.5f;      // top speed
const float SPEED_RAMP  = 0.0030f;   // speed gained per score point (max reached ~ score 770)
const float SCORE_PER_PX = 0.05f;    // score gained per pixel travelled
const float FIRST_SPAWN = 150.0f;    // px of empty road before the very first obstacle
const int   SCORE_FULL_DIFFICULTY = 800; // gaps shrink from roomy to tight until this score

// Dino physics: ~34 frames in the air (like Chrome's ~0.55 s hop), ~38 px peak.
// A longer hop = a wider timing window for the player, which keeps the start easy.
const float JUMP_V0 = 4.47f, GRAVITY = 0.263f, FASTFALL_MULT = 2.6f;
const float AIR_FRAMES = 2.0f * JUMP_V0 / GRAVITY;

// ---------------- Types (declared up top for Arduino's auto-prototypes) ----------------
struct Rect   { int x, y, w, h; };
struct Sprite { const uint32_t *rows; uint8_t w, h; };
struct Note   { uint16_t freq, ms; };   // one sound-effect tone (see the Sound section below)

enum State { TITLE, PLAYING, DEAD };
State state = TITLE;

// ---------------- Sprites ----------------
// One uint32_t per row, most-significant bit = leftmost pixel, 1 = ink.
// (You can literally see the shapes in the 1s and 0s.)
static const uint32_t DINO_STAND_ROWS[24] PROGMEM = {
  0b0000000000001111111110,
  0b0000000000011111111111,
  0b0000000000011011111111,
  0b0000000000011111111111,
  0b0000000000011111111111,
  0b0000000000011111111111,
  0b0000000000011111100000,
  0b0000000000011111111100,
  0b1000000000111110000000,
  0b1000000011111110000000,
  0b1000000011111111000000,
  0b1100001111111111110000,
  0b1110011111111110010000,
  0b1111111111111110000000,
  0b1111111111111110000000,
  0b0111111111111110000000,
  0b0011111111111100000000,
  0b0001111111111000000000,
  0b0001111111111000000000,
  0b0000111111110000000000,
  0b0000011110110000000000,
  0b0000011100010000000000,
  0b0000010000010000000000,
  0b0000011100011000000000,
};
const Sprite DINO_STAND = { DINO_STAND_ROWS, 22, 24 };

static const uint32_t DINO_RUN1_ROWS[24] PROGMEM = {
  0b0000000000001111111110,
  0b0000000000011111111111,
  0b0000000000011011111111,
  0b0000000000011111111111,
  0b0000000000011111111111,
  0b0000000000011111111111,
  0b0000000000011111100000,
  0b0000000000011111111100,
  0b1000000000111110000000,
  0b1000000011111110000000,
  0b1000000011111111000000,
  0b1100001111111111110000,
  0b1110011111111110010000,
  0b1111111111111110000000,
  0b1111111111111110000000,
  0b0111111111111110000000,
  0b0011111111111100000000,
  0b0001111111111000000000,
  0b0001111111111000000000,
  0b0000111111110000000000,
  0b0000011110110000000000,
  0b0000011100010000000000,
  0b0000010000000000000000,
  0b0000011100000000000000,
};
const Sprite DINO_RUN1 = { DINO_RUN1_ROWS, 22, 24 };

static const uint32_t DINO_RUN2_ROWS[24] PROGMEM = {
  0b0000000000001111111110,
  0b0000000000011111111111,
  0b0000000000011011111111,
  0b0000000000011111111111,
  0b0000000000011111111111,
  0b0000000000011111111111,
  0b0000000000011111100000,
  0b0000000000011111111100,
  0b1000000000111110000000,
  0b1000000011111110000000,
  0b1000000011111111000000,
  0b1100001111111111110000,
  0b1110011111111110010000,
  0b1111111111111110000000,
  0b1111111111111110000000,
  0b0111111111111110000000,
  0b0011111111111100000000,
  0b0001111111111000000000,
  0b0001111111111000000000,
  0b0000111111110000000000,
  0b0000011110110000000000,
  0b0000000000110000000000,
  0b0000000000010000000000,
  0b0000000000011000000000,
};
const Sprite DINO_RUN2 = { DINO_RUN2_ROWS, 22, 24 };

static const uint32_t DINO_DEAD_ROWS[24] PROGMEM = {
  0b0000000000001111111110,
  0b0000000000011000111111,
  0b0000000000011010111111,
  0b0000000000011000111111,
  0b0000000000011111111111,
  0b0000000000011111111111,
  0b0000000000011111100000,
  0b0000000000011111111100,
  0b1000000000111110000000,
  0b1000000011111110000000,
  0b1000000011111111000000,
  0b1100001111111111110000,
  0b1110011111111110010000,
  0b1111111111111110000000,
  0b1111111111111110000000,
  0b0111111111111110000000,
  0b0011111111111100000000,
  0b0001111111111000000000,
  0b0001111111111000000000,
  0b0000111111110000000000,
  0b0000011110110000000000,
  0b0000011100010000000000,
  0b0000010000010000000000,
  0b0000011100011000000000,
};
const Sprite DINO_DEAD = { DINO_DEAD_ROWS, 22, 24 };

static const uint32_t DUCK_1_ROWS[13] PROGMEM = {
  0b000000000000000000001111111110,
  0b000000000000000000001101111111,
  0b000000000000000000001111111111,
  0b000000000000000000001111111111,
  0b110000000000000000001111110000,
  0b111100000000111111111111111000,
  0b001111111111111111111111111100,
  0b011111111111111111111111111100,
  0b001111111111111111111111110000,
  0b000111111111111111111111100000,
  0b000001111111111111111110000000,
  0b000000111000000011100000000000,
  0b000000111100000000000000000000,
};
const Sprite DUCK_1 = { DUCK_1_ROWS, 30, 13 };

static const uint32_t DUCK_2_ROWS[13] PROGMEM = {
  0b000000000000000000001111111110,
  0b000000000000000000001101111111,
  0b000000000000000000001111111111,
  0b000000000000000000001111111111,
  0b110000000000000000001111110000,
  0b111100000000111111111111111000,
  0b001111111111111111111111111100,
  0b011111111111111111111111111100,
  0b001111111111111111111111110000,
  0b000111111111111111111111100000,
  0b000001111111111111111110000000,
  0b000000111000000011100000000000,
  0b000000000000000011110000000000,
};
const Sprite DUCK_2 = { DUCK_2_ROWS, 30, 13 };

static const uint32_t DUCK_DEAD_ROWS[13] PROGMEM = {
  0b000000000000000000001111111110,
  0b000000000000000000001010111111,
  0b000000000000000000001000111111,
  0b000000000000000000001111111111,
  0b110000000000000000001111110000,
  0b111100000000111111111111111000,
  0b001111111111111111111111111100,
  0b011111111111111111111111111100,
  0b001111111111111111111111110000,
  0b000111111111111111111111100000,
  0b000001111111111111111110000000,
  0b000000111000000011100000000000,
  0b000000111100000011110000000000,
};
const Sprite DUCK_DEAD = { DUCK_DEAD_ROWS, 30, 13 };

static const uint32_t CACTUS_S_ROWS[18] PROGMEM = {
  0b0000110000,
  0b0001111000,
  0b0001111000,
  0b0001111000,
  0b0001111011,
  0b0001111011,
  0b1101111011,
  0b1101111011,
  0b1101111011,
  0b1101111011,
  0b1101111111,
  0b1101111111,
  0b1111111000,
  0b1111111000,
  0b0001111000,
  0b0001111000,
  0b0001111000,
  0b0001111000,
};
const Sprite CACTUS_S = { CACTUS_S_ROWS, 10, 18 };

static const uint32_t CACTUS_L_ROWS[25] PROGMEM = {
  0b0000011100000,
  0b0000111110000,
  0b0000111110000,
  0b0000111110000,
  0b0000111110000,
  0b0000111110111,
  0b0000111110111,
  0b0000111110111,
  0b0000111110111,
  0b1110111110111,
  0b1110111110111,
  0b1110111110111,
  0b1110111110111,
  0b1110111111111,
  0b1110111111111,
  0b1110111111111,
  0b1111111110000,
  0b1111111110000,
  0b1111111110000,
  0b0000111110000,
  0b0000111110000,
  0b0000111110000,
  0b0000111110000,
  0b0000111110000,
  0b0000111110000,
};
const Sprite CACTUS_L = { CACTUS_L_ROWS, 13, 25 };

static const uint32_t BIRD_UP_ROWS[20] PROGMEM = {
  0b00000000100000000000000,
  0b00000000110000000000000,
  0b00000000111000000000000,
  0b00000100011100000000000,
  0b00001110011100000000000,
  0b00011110011110000000000,
  0b00111110011111100000000,
  0b01111110011111100000000,
  0b11111111111111100000000,
  0b00000001111111110000000,
  0b00000001111111111000000,
  0b00000000111111111111111,
  0b00000000001111111111000,
  0b00000000001111111111110,
  0b00000000000111111110000,
  0b00000000000000000000000,
  0b00000000000000000000000,
  0b00000000000000000000000,
  0b00000000000000000000000,
  0b00000000000000000000000,
};
const Sprite BIRD_UP = { BIRD_UP_ROWS, 23, 20 };

static const uint32_t BIRD_DOWN_ROWS[20] PROGMEM = {
  0b00000000000000000000000,
  0b00000000000000000000000,
  0b00000000000000000000000,
  0b00001110000000000000000,
  0b00011110000000000000000,
  0b00011110000000000000000,
  0b01111111000000000000000,
  0b01111111000000000000000,
  0b11111111111111100000000,
  0b00000001111111111000000,
  0b00000000111111111111111,
  0b00000000011111111111000,
  0b00000000011111111111110,
  0b00000000011111111110000,
  0b00000000011111111100000,
  0b00000000011100000000000,
  0b00000000011100000000000,
  0b00000000011000000000000,
  0b00000000011000000000000,
  0b00000000010000000000000,
};
const Sprite BIRD_DOWN = { BIRD_DOWN_ROWS, 23, 20 };

static const uint32_t CLOUD_ROWS[8] PROGMEM = {
  0b000000000111110000000000,
  0b000000011000001100111100,
  0b000000100000000011000010,
  0b000111000000000000000001,
  0b011000000000000000000001,
  0b100000000000000000000001,
  0b010000000000000000000010,
  0b001111111111111111111100,
};
const Sprite CLOUD = { CLOUD_ROWS, 24, 8 };

const int BIRD_W = 23, BIRD_H = 20;
const int CLOUD_W = 24;

// ---------------- Tiny 5x7 font for the GAME OVER banner ----------------
// Each glyph is 7 rows of 5 bits.
struct Glyph { char c; uint8_t r[7]; };
const Glyph GLYPHS[] = {
  {'G', {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01110}},
  {'A', {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
  {'M', {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001}},
  {'E', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111}},
  {'O', {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
  {'V', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100}},
  {'R', {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001}},
};

// ---------------- Dino ----------------
const int DINO_X = 22;

float dinoY = 0;          // height above ground (0 = grounded)
float dinoVel = 0;
bool  jumping = false;
bool  ducking = false;
int   legFrame = 0, legTick = 0;
int   jumpBuffer = 0;     // a press just before landing still counts

// ---------------- Obstacles ----------------
enum ObKind { OB_CACTUS_S, OB_CACTUS_L, OB_BIRD };
enum BirdLevel { BIRD_LOW = 0, BIRD_MID = 1, BIRD_HIGH = 2 };
const int BIRD_LIFT[3] = { 0, 10, 26 };   // px between the ground and the bird's lowest pixel

struct Obstacle {
  float x;            // left edge on screen
  float vOff;         // birds fly a touch faster/slower than the ground scrolls
  int16_t w, h;       // overall size (clusters included)
  int16_t lift;       // birds: height above ground
  uint8_t kind, count;
  bool active;
};
const int MAXOBS = 4;
Obstacle obs[MAXOBS];
float spawnCountdown = FIRST_SPAWN;
int   birdFlap = 0, flapTick = 0;
bool  birdIntro[3] = { false, false, false };   // each bird type gets introduced once, right when it unlocks

// What can spawn, and from which score on. Weights are relative.
struct SpawnDef { uint8_t kind, count, level; int16_t minScore; uint8_t weight; };
const SpawnDef SPAWNS[] = {
  { OB_CACTUS_S, 1, 0,          0, 40 },
  { OB_CACTUS_S, 2, 0,         60, 25 },
  { OB_CACTUS_L, 1, 0,        150, 25 },
  { OB_CACTUS_S, 3, 0,        250, 15 },
  { OB_BIRD,     1, BIRD_HIGH, 300, 10 },   // first birds: harmless, just run under
  { OB_CACTUS_L, 2, 0,        400, 15 },
  { OB_BIRD,     1, BIRD_MID,  400, 14 },   // duck (or jump)
  { OB_BIRD,     1, BIRD_LOW,  550, 12 },   // jump
  { OB_CACTUS_L, 3, 0,        650,  8 },
};
const int NSPAWNS = sizeof(SPAWNS) / sizeof(SPAWNS[0]);

// ---------------- Run state ----------------
float speed = SPEED_START;
float scoreAcc = 0;
long  score = 0;
long  best = 0;
bool  newBest = false;
float nightF = 0;          // 0 = day, 1 = night (fades)
float groundScroll = 0;
int   flashFrames = 0;     // score blink after every 100 points

struct Cloud { float x; int y; };
Cloud clouds[3] = { {30, 24}, {95, 40}, {150, 18} };

// Ground speckles: generated once, then scrolled. x is in a GROUND_TEX px wide loop.
const int GROUND_TEX = 320;
struct Speck { uint16_t x; uint8_t dy, len; };
const int NSPECKS = 46;
Speck specks[NSPECKS];
const int NBUMPS = 2;
uint16_t bumps[NBUMPS] = { 90, 236 };

const int NSTARS = 7;
const uint8_t STAR_X[NSTARS] = { 12, 38, 62, 91, 118, 139, 150 };
const uint8_t STAR_Y[NSTARS] = { 30, 14, 44, 22, 52, 34, 20 };

uint32_t lastFrame = 0;
int      deadFrames = 0;
int      frameCount = 0;
uint32_t lastEdge[5] = {0, 0, 0, 0, 0};
bool     prevDown[5] = {false, false, false, false, false};
uint8_t  pendingPressed = 0;

// ---------------- Input ----------------
uint8_t pollButtons() {   // bitmask of buttons that were just pressed (rising edge)
  uint8_t mask = 0;
  uint32_t now = millis();
  for (int i = 0; i < 5; i++) {
    bool down = (digitalRead(BTN_PINS[i]) == LOW);
    if (down && !prevDown[i] && (now - lastEdge[i]) > 40) {
      mask |= (1 << i);
      lastEdge[i] = now;
    }
    prevDown[i] = down;
  }
  return mask;
}
bool isHeld(int i) { return digitalRead(BTN_PINS[i]) == LOW; }

// ---------------- Sound ----------------
// A passive buzzer only plays one square-wave tone at a time, so effects are just
// short note sequences (Note is declared up top with the other types, for the same
// auto-prototype reason as Rect/Sprite). tone(pin, freq, ms) is non-blocking on its
// own (it auto-stops after ms), so a tiny scheduler chains 2-note effects without
// ever blocking loop().
bool     soundMuted = true;   // sound OFF by default
Note     sfxQueue[3];
uint8_t  sfxLen = 0, sfxIdx = 0;
bool     sfxActive = false;
uint32_t sfxNextAt = 0;

// Jump: a short, high blip - the closest a single tone gets to Chrome's jump "boop".
const Note SFX_JUMP[]   = { {1500, 60} };
// Score checkpoint (every 100 pts): a quick 2-note rising chime, echoing the
// Chrome dino's "achievement" ding.
const Note SFX_SCORE[]  = { {1568, 45}, {2093, 70} };
// Game over: a low 2-note descending buzz, standing in for the crash/thud sound.
const Note SFX_DIE[]    = { {220, 110}, {130, 180} };
// Unmute confirmation: one short upward chirp so you know it's back on.
const Note SFX_UNMUTE[] = { {1800, 90} };

void sfxPlay(const Note *notes, uint8_t n) {
  if (soundMuted) return;
  for (uint8_t i = 0; i < n && i < 3; i++) sfxQueue[i] = notes[i];
  sfxLen = n; sfxIdx = 0; sfxActive = true; sfxNextAt = millis();
}

void sfxService() {   // call every loop() pass; advances any queued notes
  if (!sfxActive) return;
  if ((int32_t)(millis() - sfxNextAt) < 0) return;
  if (sfxIdx >= sfxLen) { sfxActive = false; return; }
  Note &nt = sfxQueue[sfxIdx++];
  tone(BUZZER_PIN, nt.freq, nt.ms);
  sfxNextAt = millis() + nt.ms + 15;   // small gap so the two notes read as separate
}

// Triple-tap DOWN (within TAP_WINDOW_MS of each other) toggles mute. Independent of
// game state so it works on the title screen, mid-run, or after dying.
const uint32_t TAP_WINDOW_MS = 600;
uint32_t downTapAt = 0;
uint8_t  downTapStreak = 0;

void handleMuteToggle(uint8_t pressedNow) {
  if (!(pressedNow & B_DOWN)) return;
  uint32_t now = millis();
  if (downTapStreak > 0 && (now - downTapAt) <= TAP_WINDOW_MS) downTapStreak++;
  else downTapStreak = 1;
  downTapAt = now;
  if (downTapStreak >= 3) {
    downTapStreak = 0;
    soundMuted = !soundMuted;
    if (!soundMuted) sfxPlay(SFX_UNMUTE, 1);   // audible confirmation only when turning ON
  }
}

// ---------------- Helpers ----------------
bool overlap(const Rect &a, const Rect &b) {
  return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
}
Rect shrink(Rect r, int m) { return { r.x + m, r.y + m, r.w - 2 * m, r.h - 2 * m }; }

uint16_t gray(int v) {
  if (v < 0) v = 0;
  if (v > 255) v = 255;
  return spr.color565(v, v, v);
}

// Draw a 1-bit sprite as horizontal runs (fast, and clipped by the sprite).
void drawSprite(const Sprite &s, int x, int y, uint16_t col) {
  for (int r = 0; r < s.h; r++) {
    int yy = y + r;
    if (yy < 0 || yy >= H) continue;
    uint32_t m = pgm_read_dword(&s.rows[r]);
    if (!m) continue;
    int c = 0;
    while (c < s.w) {
      if (m & (1UL << (s.w - 1 - c))) {
        int start = c;
        while (c < s.w && (m & (1UL << (s.w - 1 - c)))) c++;
        spr.drawFastHLine(x + start, yy, c - start, col);
      } else {
        c++;
      }
    }
  }
}

const Sprite &dinoSprite() {
  if (state == DEAD) return ducking ? DUCK_DEAD : DINO_DEAD;
  if (ducking)       return legFrame ? DUCK_2 : DUCK_1;
  if (jumping || state == TITLE) return DINO_STAND;
  return legFrame ? DINO_RUN2 : DINO_RUN1;
}

int dinoTop() { return GY - dinoSprite().h - (int)dinoY; }

// ---------------- Collision ----------------
int dinoBoxes(Rect out[2]) {
  int top = dinoTop();
  if (ducking) {
    out[0] = shrink({ DINO_X + 2, top + 4, 26, 9 }, 1);
    return 1;
  }
  out[0] = shrink({ DINO_X + 11, top,     11, 8  }, 1);   // head
  out[1] = shrink({ DINO_X + 3,  top + 8, 12, 16 }, 1);   // body + legs
  return 2;
}

Rect obstacleBox(const Obstacle &o) {
  if (o.kind == OB_BIRD) {
    int top = GY - o.lift - BIRD_H;
    return { (int)o.x + 3, top + 5, 17, 11 };
  }
  int top = GY + 2 - o.h;
  return { (int)o.x + 2, top + 2, o.w - 4, o.h - 2 };   // a little forgiving around the arms
}

// ---------------- Drawing ----------------
void drawGround(uint16_t fg) {
  spr.drawFastHLine(0, GY, W, fg);
  int off = (int)groundScroll % GROUND_TEX;

  for (int i = 0; i < NSPECKS; i++) {
    int sx = ((int)specks[i].x - off) % GROUND_TEX;
    if (sx < 0) sx += GROUND_TEX;
    if (sx > GROUND_TEX - 8) sx -= GROUND_TEX;
    if (sx >= W) continue;
    spr.drawFastHLine(sx, GY + 2 + specks[i].dy, specks[i].len, fg);
  }
  for (int i = 0; i < NBUMPS; i++) {
    int sx = ((int)bumps[i] - off) % GROUND_TEX;
    if (sx < 0) sx += GROUND_TEX;
    if (sx > GROUND_TEX - 10) sx -= GROUND_TEX;
    if (sx >= W) continue;
    spr.drawFastHLine(sx + 1, GY - 1, 5, fg);   // little hump on the horizon
    spr.drawFastHLine(sx + 2, GY - 2, 3, fg);
  }
}

void drawObstacle(const Obstacle &o, uint16_t fg) {
  int x = (int)o.x;
  if (o.kind == OB_BIRD) {
    int top = GY - o.lift - BIRD_H;
    drawSprite(birdFlap ? BIRD_DOWN : BIRD_UP, x, top, fg);
    return;
  }
  const Sprite &s = (o.kind == OB_CACTUS_S) ? CACTUS_S : CACTUS_L;
  int top = GY + 2 - s.h;
  for (int i = 0; i < o.count; i++) drawSprite(s, x + i * (s.w + 1), top, fg);
}

void drawBigText(const char *str, int cx, int y, int scale, int gap, uint16_t col) {
  int n = strlen(str);
  int total = 0;
  for (int i = 0; i < n; i++) total += (str[i] == ' ' ? 4 * scale : 5 * scale) + (i < n - 1 ? gap : 0);
  int x = cx - total / 2;
  for (int i = 0; i < n; i++) {
    if (str[i] == ' ') { x += 4 * scale + gap; continue; }
    for (unsigned g = 0; g < sizeof(GLYPHS) / sizeof(GLYPHS[0]); g++) {
      if (GLYPHS[g].c != str[i]) continue;
      for (int r = 0; r < 7; r++)
        for (int c = 0; c < 5; c++)
          if (GLYPHS[g].r[r] & (0x10 >> c)) spr.fillRect(x + c * scale, y + r * scale, scale, scale, col);
    }
    x += 5 * scale + gap;
  }
}

void drawRestartIcon(int cx, int cy, uint16_t fg, uint16_t bg) {
  spr.fillRoundRect(cx - 12, cy - 11, 24, 22, 5, fg);
  // ring with a gap at the top-right
  for (int dy = -8; dy <= 8; dy++) {
    for (int dx = -8; dx <= 8; dx++) {
      float d = sqrtf((float)(dx * dx + dy * dy));
      if (d < 4.2f || d > 6.4f) continue;
      if (dx > 0 && dy < 0 && dx > -dy * 0.35f) continue;   // the gap
      spr.drawPixel(cx + dx, cy + dy, bg);
    }
  }
  // arrow head at the top of the ring, pointing clockwise (to the right)
  spr.fillTriangle(cx - 1, cy - 9, cx - 1, cy - 2, cx + 5, cy - 5, bg);
}

void drawHUD(uint16_t fgCol, uint16_t hiCol, uint16_t bg) {
  char buf[16];
  spr.setTextDatum(TR_DATUM);
  bool blinkOff = (flashFrames > 0) && ((flashFrames / 6) % 2 == 0);
  if (!blinkOff) {
    snprintf(buf, sizeof(buf), "%05ld", score);
    spr.setTextColor(fgCol, bg);
    spr.drawString(buf, W - 4, 5, 1);
  }
  if (best > 0) {
    snprintf(buf, sizeof(buf), "HI %05ld", best);
    spr.setTextColor(hiCol, bg);
    spr.drawString(buf, W - 40, 5, 1);
  }
  spr.setTextDatum(TL_DATUM);
}

void drawScene() {
  int   nf = (int)(nightF * 100);
  uint16_t bg    = gray(255 - 255 * nf / 100);
  uint16_t fg    = gray(83 + 117 * nf / 100);      // Chrome's #535353, inverted at night
  uint16_t hi    = gray(117 + 50 * nf / 100);
  uint16_t cloud = gray(215 - 145 * nf / 100);
  spr.fillSprite(bg);

  // night sky: moon + stars
  if (nf > 15) {
    uint16_t star = gray(190 * nf / 100);
    for (int i = 0; i < NSTARS; i++) spr.drawPixel(STAR_X[i], STAR_Y[i], star);
    spr.drawFastHLine(STAR_X[1] - 1, STAR_Y[1], 3, star);
    spr.drawFastVLine(STAR_X[4], STAR_Y[4] - 1, 3, star);
    spr.fillCircle(126, 32, 7, star);
    spr.fillCircle(130, 30, 6, bg);
  }

  for (int i = 0; i < 3; i++) drawSprite(CLOUD, (int)clouds[i].x, clouds[i].y, cloud);
  drawGround(fg);
  for (int i = 0; i < MAXOBS; i++) if (obs[i].active) drawObstacle(obs[i], fg);
  drawSprite(dinoSprite(), DINO_X, dinoTop(), fg);
  drawHUD(fg, hi, bg);

  spr.setTextColor(fg, bg);
  spr.setTextDatum(TC_DATUM);
  if (state == TITLE) {
    if ((frameCount / 30) % 2 == 0) spr.drawString("PRESS UP TO START", W / 2, 50, 1);
  } else if (state == DEAD) {
    drawBigText("GAME OVER", W / 2, 20, 2, 4, fg);
    if (newBest && ((deadFrames / 18) % 2 == 0)) spr.drawString("NEW BEST!", W / 2, 40, 1);
    drawRestartIcon(W / 2, 62, fg, bg);
    if (deadFrames > 25) spr.drawString("press UP to retry", W / 2, GY + 12, 1);   // under the ground: never overlaps the dino
  }
  spr.setTextDatum(TL_DATUM);
}

// ---------------- Game logic ----------------

void resetGame() {
  dinoY = 0; dinoVel = 0; jumping = false; ducking = false;
  legFrame = 0; legTick = 0; jumpBuffer = 6;   // the press that starts the run is also a jump
  for (int i = 0; i < MAXOBS; i++) obs[i].active = false;
  spawnCountdown = FIRST_SPAWN;                 // calm opening stretch
  speed = SPEED_START;
  scoreAcc = 0; score = 0; nightF = 0; newBest = false; flashFrames = 0;
  groundScroll = 0;
  for (int i = 0; i < 3; i++) birdIntro[i] = false;
  state = PLAYING;
}

void spawnObstacle() {
  int slot = -1;
  for (int i = 0; i < MAXOBS; i++) if (!obs[i].active) { slot = i; break; }
  if (slot < 0) { spawnCountdown = 20; return; }

  const SpawnDef *pick = NULL;
  // A new kind of bird shows up as soon as it unlocks, so the player meets it promptly
  for (int i = 0; i < NSPAWNS; i++) {
    if (SPAWNS[i].kind == OB_BIRD && score >= SPAWNS[i].minScore && !birdIntro[SPAWNS[i].level]) {
      pick = &SPAWNS[i];
      birdIntro[SPAWNS[i].level] = true;
      break;
    }
  }
  if (!pick) {
    int total = 0;
    for (int i = 0; i < NSPAWNS; i++) if (score >= SPAWNS[i].minScore) total += SPAWNS[i].weight;
    int r = random(0, total);
    pick = &SPAWNS[0];
    for (int i = 0; i < NSPAWNS; i++) {
      if (score < SPAWNS[i].minScore) continue;
      if (r < SPAWNS[i].weight) { pick = &SPAWNS[i]; break; }
      r -= SPAWNS[i].weight;
    }
  }

  Obstacle &o = obs[slot];
  o.active = true;
  o.x = W + 8;
  o.kind = pick->kind;
  o.count = pick->count;
  o.vOff = 0; o.lift = 0;
  if (o.kind == OB_CACTUS_S)      { o.w = o.count * (CACTUS_S.w + 1) - 1; o.h = CACTUS_S.h; }
  else if (o.kind == OB_CACTUS_L) { o.w = o.count * (CACTUS_L.w + 1) - 1; o.h = CACTUS_L.h; }
  else {
    o.w = BIRD_W; o.h = BIRD_H;
    o.lift = BIRD_LIFT[pick->level];
    o.vOff = (random(0, 100) - 30) * 0.005f;   // -0.15 .. +0.35 px/frame
  }

  // Gap to the next obstacle: comfortably longer than a jump's travel while the game
  // is young, tightening a little as the score climbs.
  float diff = (float)score / SCORE_FULL_DIFFICULTY;
  if (diff > 1) diff = 1;
  float gap = speed * AIR_FRAMES * (0.80f - 0.18f * diff) + 24.0f + random(0, 46);
  spawnCountdown = o.w + gap;
}

void updateObstacles() {
  spawnCountdown -= speed;
  if (spawnCountdown <= 0) spawnObstacle();
  for (int i = 0; i < MAXOBS; i++) {
    if (!obs[i].active) continue;
    obs[i].x -= speed + obs[i].vOff;
    if (obs[i].x + obs[i].w < -2) obs[i].active = false;
  }
}

void die() {
  state = DEAD;
  deadFrames = 0;
  sfxPlay(SFX_DIE, 2);
  if (score > best) { best = score; newBest = true; prefs.putUInt("best", (uint32_t)best); }
}

void updateDino(uint8_t pressed) {
  if (pressed & (B_UP | B_SELECT)) jumpBuffer = 6;
  else if (jumpBuffer > 0) jumpBuffer--;
  bool downHeld = isHeld(1);   // index 1 = DOWN

  if (!jumping) {
    if (jumpBuffer > 0) { jumping = true; dinoVel = JUMP_V0; jumpBuffer = 0; ducking = false; sfxPlay(SFX_JUMP, 1); }
    else ducking = downHeld;
  }
  if (jumping) {
    float g = (downHeld && dinoVel < 0) ? GRAVITY * FASTFALL_MULT : GRAVITY;
    dinoVel -= g;
    dinoY += dinoVel;
    if (dinoY <= 0) { dinoY = 0; dinoVel = 0; jumping = false; }
  } else {
    if (++legTick >= 6) { legTick = 0; legFrame ^= 1; }
  }
}

void updateRun() {
  scoreAcc += speed * SCORE_PER_PX;
  while (scoreAcc >= 1.0f) {
    scoreAcc -= 1.0f;
    score++;
    if (score % 100 == 0) { flashFrames = 42; sfxPlay(SFX_SCORE, 2); }
  }
  if (flashFrames > 0) flashFrames--;

  speed = SPEED_START + score * SPEED_RAMP;
  if (speed > SPEED_MAX) speed = SPEED_MAX;

  float target = (((score / 700) % 2) == 1) ? 1.0f : 0.0f;   // night every other 700 points
  if (nightF < target) nightF = min(target, nightF + 0.025f);
  else if (nightF > target) nightF = max(target, nightF - 0.025f);

  groundScroll += speed;
  for (int i = 0; i < 3; i++) {
    clouds[i].x -= 0.3f;
    if (clouds[i].x < -CLOUD_W) { clouds[i].x = W + random(0, 60); clouds[i].y = 16 + random(0, 40); }
  }
  if (++flapTick >= 10) { flapTick = 0; birdFlap ^= 1; }
}

void checkCollisions() {
  Rect d[2];
  int nd = dinoBoxes(d);
  for (int i = 0; i < MAXOBS; i++) {
    if (!obs[i].active) continue;
    Rect ob = obstacleBox(obs[i]);
    for (int k = 0; k < nd; k++) if (overlap(d[k], ob)) { die(); return; }
  }
}

void stepGame(uint8_t pressed) {
  frameCount++;
  if (state == TITLE) {
    if (pressed & (B_UP | B_SELECT)) resetGame();
  } else if (state == PLAYING) {
    updateDino(pressed);
    updateRun();
    updateObstacles();
    checkCollisions();
  } else {   // DEAD
    deadFrames++;
    if ((pressed & (B_UP | B_SELECT)) && deadFrames > 18) resetGame();
  }
}

// ---------------- Arduino entry points ----------------

void setup() {
  exitChordAtBoot();
  Serial.begin(115200);
  delay(200);
  Serial.println("dino boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  for (int i = 0; i < 5; i++) pinMode(BTN_PINS[i], INPUT_PULLUP);

  pinMode(BUZZER_PIN, OUTPUT);
  noTone(BUZZER_PIN);   // stay silent until a sound effect fires (muted by default anyway)

  tft.init();
  tft.setRotation(3);
  tft.fillScreen(TFT_WHITE);

  spr.setColorDepth(16);
  if (!spr.createSprite(W, H)) {
    tft.setTextColor(TFT_RED, TFT_BLACK);
    tft.drawString("Not enough RAM", 4, 4, 2);
    while (true) delay(1000);
  }

  prefs.begin("dino", false);
  best = (long)prefs.getUInt("best", 0);

  randomSeed(esp_random());

  // scatter the ground speckles (deterministic, so the ground looks the same every run)
  uint32_t s = 12345;
  for (int i = 0; i < NSPECKS; i++) {
    s = s * 1664525u + 1013904223u;
    specks[i].x   = (i * GROUND_TEX / NSPECKS) + ((s >> 16) % (GROUND_TEX / NSPECKS - 4));
    specks[i].dy  = (s >> 8) % 5;
    specks[i].len = 1 + ((s >> 24) % 5);
  }

  lastFrame = millis();
  state = TITLE;
}

void loop() {
  exitChordCheck();
  uint8_t pressedNow = pollButtons();
  handleMuteToggle(pressedNow);      // triple-tap DOWN = toggle sound, any time
  pendingPressed |= pressedNow;      // never miss a tap between frames
  sfxService();                      // advance any queued sound-effect notes

  uint32_t now = millis();
  int steps = 0;
  // Fixed-timestep: one game step per FRAME_MS. If drawing ran long, catch up
  // (max 3 steps) so the game speed doesn't depend on how slow the display is.
  while ((uint32_t)(now - lastFrame) >= FRAME_MS && steps < 3) {
    lastFrame += FRAME_MS;
    stepGame(pendingPressed);
    pendingPressed = 0;
    steps++;
  }
  if (steps == 0) return;
  if ((uint32_t)(now - lastFrame) >= FRAME_MS) lastFrame = now;   // gave up catching up

  drawScene();
  spr.pushSprite(0, 0);
}
