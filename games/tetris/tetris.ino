// Tetris for ESP32 + 1.8" ST7735 TFT (160x128 landscape)
// Board: ESP32 Dev Module | Uses the same User_Setup.h as the SD/button tests
//
// What's new in this version:
//   - Pixel-smooth motion: pieces glide down and slide sideways instead of jumping cell to cell
//   - Line clears: flash, wipe out from the centre with sparks, then the stack falls with gravity
//   - Glossy bevelled blocks, gradient well, lock flash, hard-drop trail + impact shake
//   - Real Tetris rules: SRS rotation with wall/floor kicks, 0.5 s lock delay, official gravity curve
//   - Animated intro title, rolling score counter, game-over fill animation
//   Tip: set SPI_FREQUENCY to 40000000 in User_Setup.h for the highest frame rate.
//
// Controls:
//   LEFT / RIGHT : move (hold to repeat)
//   SELECT       : rotate
//   DOWN         : soft drop (hold to fall faster)
//   UP           : hard drop (instantly slam the piece down)
//   LEFT + RIGHT together : pause. Any button resumes.
//   Any button starts the game from the title screen (first press skips the intro animation).
//   Press DOWN three times quickly : toggle buzzer sound on/off (starts OFF)
// The high score is saved in the ESP32's flash and survives power-off.
//
// Wiring (unchanged):
//   TFT: SCK=D18 MOSI=D23 CS=D5 DC=D21 RST=D22 LED=D13
//   Buttons (to GND, internal pull-ups): UP=D32 DOWN=D33 LEFT=D25 RIGHT=D26 SELECT=D27
//   Buzzer: D16 (passive piezo -> D16 and GND; driven with tone()/noTone())

#include <TFT_eSPI.h>
#include "launcher_exit.h"   // hold UP+DOWN+SELECT to return to the loader
#include <Preferences.h>
#include <math.h>

#define BL_PIN 13
#define BL_ALWAYS_ON false   // true = ignore BL_PIN (wire LED to 3V3 instead)
#define SD_CS  4             // kept high so the SD card stays quiet on the shared bus

// Index order: UP, DOWN, LEFT, RIGHT, SELECT
const uint8_t BTN_PINS[5] = {32, 33, 25, 26, 27};
enum { B_UP = 0, B_DOWN, B_LEFT, B_RIGHT, B_SELECT };

// ---------------- Game tuning (change these to taste) ----------------
// Fall time per row in ms for levels 1..15 (the official Tetris gravity curve).
const uint16_t GRAVITY_MS[15] = {1000, 793, 618, 473, 355, 262, 190, 135, 94, 64, 43, 28, 18, 11, 7};
const uint16_t MIN_DROP_MS     = 40;    // fastest allowed fall speed
const int      LINES_PER_LEVEL = 10;
const uint32_t DAS_MS          = 170;   // hold delay before left/right auto-repeat
const uint32_t ARR_MS          = 55;    // left/right auto-repeat rate
const uint32_t SOFT_MS         = 45;    // soft-drop repeat rate
const uint32_t LOCK_MS         = 500;   // a resting piece can still slide/rotate for this long
const uint8_t  MAX_LOCK_RESETS = 15;    // ...but each move only extends it this many times
const bool     GHOST           = true;  // show where the piece will land

// ---------------- Animation timing ----------------
const uint32_t FRAME_MS    = 16;        // target ~60 fps (runs as fast as the SPI bus allows)
const uint32_t FLASH_MS    = 220;       // line clear: rows flash white
const uint32_t WIPE_MS     = 240;       // line clear: cells vanish from the centre outwards
const uint32_t CLEAR_MS    = FLASH_MS + WIPE_MS;
const uint32_t COLLAPSE_MS = 170;       // stack above cleared rows falls
const uint32_t TRAIL_MS    = 160;       // hard-drop streak
const uint32_t INTRO_MS    = 1800;      // title drop-in length

// ---------------- Screen layout ----------------
const int W = 160, H = 128;
const int COLS = 10, ROWS = 16, CELL = 8;
const int BX = 8, BW = COLS * CELL;     // well left edge / width
const int PX = 98, PW = 60;             // info panel left edge / width

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
const uint16_t C_PANEL  = RGB(30, 32, 52);
const uint16_t C_EDGE   = RGB(78, 82, 116);
const uint16_t C_FRAME1 = RGB(120, 124, 150);
const uint16_t C_FRAME2 = RGB(52, 54, 76);
const uint16_t C_SHADOW = RGB(2, 2, 8);
const uint16_t C_GREY_B = RGB(96, 98, 112);
const uint16_t C_GREY_L = RGB(150, 152, 168);
const uint16_t C_GREY_D = RGB(52, 54, 68);

// Piece colours: I J L O S T Z
const uint8_t PC[7][3] = {
  {0, 220, 230}, {50, 90, 240}, {250, 150, 30}, {250, 220, 40},
  {70, 210, 70}, {170, 70, 220}, {230, 50, 50}
};
uint16_t colBase[7], colLt[7], colDk[7], colGl[7], colDim[7];
uint16_t gradRow[H], wellRow[H];         // pre-computed vertical gradients

// Each piece: 4 rotations, each a 4x4 grid packed into 16 bits (top row = highest nibble)
const uint16_t SHAPES[7][4] = {
  {0x0F00, 0x2222, 0x00F0, 0x4444},   // I
  {0x8E00, 0x6440, 0x0E20, 0x44C0},   // J
  {0x2E00, 0x4460, 0x0E80, 0xC440},   // L
  {0x6600, 0x6600, 0x6600, 0x6600},   // O
  {0x6C00, 0x4620, 0x06C0, 0x8C40},   // S
  {0x4E00, 0x4640, 0x0E40, 0x4C40},   // T
  {0xC600, 0x2640, 0x0C60, 0x4C80}    // Z
};

// SRS wall kicks for clockwise rotation, indexed by the CURRENT rotation. {dx, dy}, y grows downward.
const int8_t KICK_JLSTZ[4][5][2] = {
  {{0, 0}, {-1, 0}, {-1, -1}, {0, 2}, {-1, 2}},
  {{0, 0}, {1, 0},  {1, 1},   {0, -2}, {1, -2}},
  {{0, 0}, {1, 0},  {1, -1},  {0, 2}, {1, 2}},
  {{0, 0}, {-1, 0}, {-1, 1},  {0, -2}, {-1, -2}}
};
const int8_t KICK_I[4][5][2] = {
  {{0, 0}, {-2, 0}, {1, 0},  {-2, 1},  {1, -2}},
  {{0, 0}, {-1, 0}, {2, 0},  {-1, -2}, {2, 1}},
  {{0, 0}, {2, 0},  {-1, 0}, {2, -1},  {-1, 2}},
  {{0, 0}, {1, 0},  {-2, 0}, {1, 2},   {-2, -1}}
};

// Title logo: 3x5 block letters (3 bits per row, leftmost = highest bit)
const uint8_t GLYPH[5][5] = {
  {7, 2, 2, 2, 2},   // T
  {7, 4, 7, 4, 7},   // E
  {7, 5, 7, 6, 5},   // R
  {7, 2, 2, 2, 7},   // I
  {7, 4, 7, 1, 7}    // S
};
const uint8_t LOGO[6]     = {0, 1, 0, 2, 3, 4};   // T E T R I S
const uint8_t LOGO_COL[6] = {6, 2, 3, 4, 0, 5};   // red orange yellow green cyan purple

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr = TFT_eSprite(&tft);   // off-screen buffer = no flicker
Preferences prefs;

enum State { TITLE, PLAYING, PAUSED, CLEARING, DEAD };
State state = TITLE;

uint32_t tNow = 0;                     // timestamp of the current loop pass (all game timing uses this)

uint8_t board[ROWS][COLS];             // 0 = empty, 1..7 = locked piece colour
uint8_t glow[ROWS][COLS];              // lock-flash brightness, decays to 0
int curType = 0, curRot = 0, curX = 3, curY = 0, nextType = 0;
float vx = 3, vy = 0;                  // smoothed on-screen position of the falling piece (in cells)
uint8_t bag[7];
int bagPos = 7;
int score = 0, dispScore = 0, best = 0, lines = 0, level = 0;
bool newBest = false;
uint32_t lastDrop = 0, lastFrame = 0, deadAt = 0, titleAt = 0, pauseAt = 0;
uint32_t groundedAt = 0, levelFlashAt = 0;
bool grounded = false, levelFlashOn = false;
uint8_t lockResets = 0;
int lowestY = 0;

// line-clear animation state
bool rowClearing[ROWS];
uint16_t vanMask[ROWS];                // bit per cell already wiped
int8_t rowStart[ROWS];                 // pixel offset each row starts its collapse from
int clearCount = 0, clearPhase = 0;    // phase 0 = flash+wipe, 1 = collapse
uint32_t clearStart = 0;

// effects
struct Particle { float x, y, vx, vy; int16_t life; uint16_t col; };
const int PARTS = 48;
Particle parts[PARTS];

struct Bg { float x, y, v; uint8_t t, r; };   // slow falling pieces behind the title
Bg bg[8];

struct Trail { bool on; int type, rot, x, y0px, y1row; uint32_t at; };
Trail trail = {false, 0, 0, 0, 0, 0, 0};

uint32_t shakeMs = 0, shakeTot = 1;
int shakeAmp = 0, shY = 0;

char popName[10];
int popPts = 0;
uint16_t popCol = 0xFFFF;
uint32_t popAt = 0;
bool popOn = false;

bool landed[6];                        // title letters that have hit the floor (for dust puffs)

// button state
bool down[5], edge[5], rawPrev[5], chordPrev = false;
uint32_t rawChange[5], holdStart[5], lastFire[5];

// ---------------- Sound (buzzer on D16) ----------------
// A single passive piezo can only sound one note at a time, so each effect is
// a short sequence of {freq, duration} steps stepped forward every loop() pass
// with tone()/noTone() (non-blocking -- needs arduino-esp32 core >= 2.0.3).
// The sequences below are square-wave approximations of the classic 8-bit
// move/rotate blips, line-clear jingles, level-up chime and game-over descent.
#define BUZZER_PIN 16
#define SLEN(a) (sizeof(a) / sizeof((a)[0]))

bool     soundOn = false;              // OFF by default
uint8_t  downTapCount = 0;
uint32_t downTapWindowStart = 0;
const uint32_t TAP_WINDOW_MS = 700;    // all 3 presses must land inside this window
bool     muteMsgOn = false;
uint32_t muteMsgAt = 0;

struct SndStep { uint16_t freq; uint16_t ms; };
const SndStep* sndSteps = nullptr;
uint8_t  sndLen = 0, sndIdx = 0;
uint32_t sndAt = 0;
bool     sndBusy = false;

const SndStep SND_MOVE[]     = {{190, 16}};
const SndStep SND_ROTATE[]   = {{450, 18}};
const SndStep SND_LOCK[]     = {{110, 35}};
const SndStep SND_SINGLE[]   = {{523, 55}, {784, 90}};
const SndStep SND_DOUBLE[]   = {{523, 50}, {659, 50}, {784, 100}};
const SndStep SND_TRIPLE[]   = {{523, 45}, {659, 45}, {784, 45}, {988, 110}};
const SndStep SND_TETRIS[]   = {{659, 65}, {784, 65}, {988, 65}, {1319, 170}};
const SndStep SND_LEVEL[]    = {{784, 55}, {988, 55}, {1319, 130}};
const SndStep SND_GAMEOVER[] = {{392, 110}, {330, 110}, {262, 110}, {196, 280}};
const SndStep SND_START[]    = {{523, 45}, {784, 100}};
const SndStep SND_PAUSE[]    = {{660, 40}};
const SndStep SND_MUTE_ON[]  = {{880, 55}, {1319, 90}};
const SndStep SND_MUTE_OFF[] = {{1319, 55}, {660, 90}};

// Plays even while muted -- only the mute/unmute toggle itself uses this.
void sndForce(const SndStep* steps, uint8_t len) {
  sndSteps = steps; sndLen = len; sndIdx = 0; sndAt = tNow; sndBusy = true;
  tone(BUZZER_PIN, steps[0].freq);
}

void sndPlay(const SndStep* steps, uint8_t len) {
  if (!soundOn) return;
  sndForce(steps, len);
}

// Call every loop() pass so multi-note effects step forward accurately.
void sndUpdate(uint32_t now) {
  if (!sndBusy) return;
  if (now - sndAt >= sndSteps[sndIdx].ms) {
    sndIdx++;
    if (sndIdx >= sndLen) { noTone(BUZZER_PIN); sndBusy = false; return; }
    sndAt = now;
    tone(BUZZER_PIN, sndSteps[sndIdx].freq);
  }
}

// ---------------- Helpers ----------------

static inline bool cellOn(uint16_t s, int r, int c) {
  return (s & (0x8000 >> (r * 4 + c))) != 0;
}

// Linear mix of two RGB565 colours: t=0 -> a, t=255 -> b
static uint16_t blend(uint16_t a, uint16_t b, int t) {
  if (t <= 0) return a;
  if (t >= 255) return b;
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31;
  int br = b >> 11, bg2 = (b >> 5) & 63, bl = b & 31;
  return (uint16_t)(((ar + (br - ar) * t / 255) << 11) |
                    ((ag + (bg2 - ag) * t / 255) << 5) |
                    (ab + (bl - ab) * t / 255));
}

void buildPalette() {
  for (int i = 0; i < 7; i++) {
    colBase[i] = RGB(PC[i][0], PC[i][1], PC[i][2]);
    colLt[i]   = blend(colBase[i], TFT_WHITE, 95);
    colDk[i]   = blend(colBase[i], TFT_BLACK, 110);
    colGl[i]   = blend(colBase[i], TFT_WHITE, 190);
    colDim[i]  = blend(RGB(14, 14, 32), colBase[i], 46);
  }
  for (int y = 0; y < H; y++) {
    int t = y * 255 / (H - 1);
    gradRow[y] = blend(RGB(10, 10, 28), RGB(26, 22, 58), t);
    wellRow[y] = blend(RGB(4, 4, 12), RGB(16, 18, 40), t);
  }
}

float easeOutBounce(float x) {
  const float n1 = 7.5625f, d1 = 2.75f;
  if (x < 1.0f / d1) return n1 * x * x;
  if (x < 2.0f / d1) { x -= 1.5f / d1;   return n1 * x * x + 0.75f; }
  if (x < 2.5f / d1) { x -= 2.25f / d1;  return n1 * x * x + 0.9375f; }
  x -= 2.625f / d1;
  return n1 * x * x + 0.984375f;
}

void shapeBounds(int type, int rot, int &c0, int &c1, int &r0, int &r1) {
  uint16_t s = SHAPES[type][rot];
  c0 = r0 = 4; c1 = r1 = -1;
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++)
      if (cellOn(s, r, c)) {
        if (c < c0) c0 = c;
        if (c > c1) c1 = c;
        if (r < r0) r0 = r;
        if (r > r1) r1 = r;
      }
}

// ---------------- Input ----------------

void readButtons(uint32_t now) {
  for (int i = 0; i < 5; i++) {
    edge[i] = false;
    bool raw = (digitalRead(BTN_PINS[i]) == LOW);
    if (raw != rawPrev[i]) {
      rawPrev[i] = raw;
      rawChange[i] = now;
    }
    if ((now - rawChange[i]) >= 20 && raw != down[i]) {
      down[i] = raw;
      if (raw) edge[i] = true;
    }
  }
}

bool fire(int i, uint32_t now, uint32_t delayMs, uint32_t rateMs) {   // press + auto-repeat
  if (edge[i]) {
    holdStart[i] = now;
    lastFire[i] = now;
    return true;
  }
  if (down[i] && (now - holdStart[i]) >= delayMs && (now - lastFire[i]) >= rateMs) {
    lastFire[i] = now;
    return true;
  }
  return false;
}

void resetHolds() {
  for (int i = 0; i < 5; i++) { holdStart[i] = tNow; lastFire[i] = tNow; }
}

// ---------------- Effects ----------------

void spawnPart(float x, float y, uint16_t col, int spread) {
  for (int i = 0; i < PARTS; i++) {
    if (parts[i].life > 0) continue;
    parts[i].x = x;
    parts[i].y = y;
    parts[i].vx = (float)random(-spread, spread + 1);
    parts[i].vy = -(float)random(20, 110);
    parts[i].life = (int16_t)random(260, 560);
    parts[i].col = col;
    return;
  }
}

void updateParticles(uint32_t dt) {
  float s = dt / 1000.0f;
  for (int i = 0; i < PARTS; i++) {
    Particle &p = parts[i];
    if (p.life <= 0) continue;
    p.life -= (int16_t)dt;
    if (p.life <= 0) { p.life = 0; continue; }
    p.vy += 260.0f * s;
    p.x += p.vx * s;
    p.y += p.vy * s;
  }
}

void shake(int amp, uint32_t ms) { shakeAmp = amp; shakeMs = shakeTot = ms; }

void popup(const char* s, int pts, uint16_t col) {
  strncpy(popName, s, sizeof(popName) - 1);
  popName[sizeof(popName) - 1] = 0;
  popPts = pts;
  popCol = col;
  popAt = tNow;
  popOn = true;
}

void initBg() {
  for (int i = 0; i < 8; i++) {
    bg[i].x = (float)random(0, W - 16);
    bg[i].y = (float)random(-20, H);
    bg[i].v = (float)random(10, 28);
    bg[i].t = (uint8_t)random(0, 7);
    bg[i].r = (uint8_t)random(0, 4);
  }
}

// ---------------- Game logic ----------------

bool fits(int type, int rot, int x, int y) {
  uint16_t s = SHAPES[type][rot];
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      if (!cellOn(s, r, c)) continue;
      int bx = x + c, by = y + r;
      if (bx < 0 || bx >= COLS || by >= ROWS) return false;
      if (by >= 0 && board[by][bx]) return false;
    }
  }
  return true;
}

int nextFromBag() {                    // 7-bag: every piece appears once per 7
  if (bagPos >= 7) {
    for (int i = 0; i < 7; i++) bag[i] = i;
    for (int i = 6; i > 0; i--) {
      int j = random(0, i + 1);
      uint8_t t = bag[i]; bag[i] = bag[j]; bag[j] = t;
    }
    bagPos = 0;
  }
  return bag[bagPos++];
}

void die() {
  state = DEAD;
  deadAt = tNow;
  dispScore = score;
  if (score > best) {
    best = score;
    newBest = true;
    prefs.putUInt("best", (uint32_t)best);
  }
  shake(3, 250);
  sndPlay(SND_GAMEOVER, SLEN(SND_GAMEOVER));
}

bool spawn() {
  curType = nextType;
  nextType = nextFromBag();
  curRot = 0;
  curX = 3;
  curY = 0;
  vx = (float)curX;
  vy = -1.0f;                          // slides in from above
  lastDrop = tNow;
  grounded = false;
  lockResets = 0;
  lowestY = 0;
  return fits(curType, curRot, curX, curY);
}

uint32_t dropInterval() {
  int i = (level < 14) ? level : 14;
  uint32_t v = GRAVITY_MS[i];
  return (v < MIN_DROP_MS) ? MIN_DROP_MS : v;
}

// Call after a successful move/rotate: a resting piece gets its lock timer restarted (limited times).
void nudged(uint32_t now) {
  if (!fits(curType, curRot, curX, curY + 1) && lockResets < MAX_LOCK_RESETS) {
    lockResets++;
    grounded = true;
    groundedAt = now;
  }
}

bool tryMove(int dx, int dy) {
  if (fits(curType, curRot, curX + dx, curY + dy)) {
    curX += dx;
    curY += dy;
    return true;
  }
  return false;
}

bool tryRotate() {                     // clockwise, with official SRS kicks
  if (curType == 3) return false;      // O piece looks the same in every rotation
  int nr = (curRot + 1) & 3;
  const int8_t (*k)[2] = (curType == 0) ? KICK_I[curRot] : KICK_JLSTZ[curRot];
  for (int i = 0; i < 5; i++) {
    int nx = curX + k[i][0], ny = curY + k[i][1];
    if (fits(curType, nr, nx, ny)) {
      curRot = nr;
      curX = nx;
      curY = ny;
      vx = (float)curX;                // snap sideways so the new shape never overlaps a wall mid-slide
      if (curY > lowestY) { lowestY = curY; lockResets = 0; }
      return true;
    }
  }
  return false;
}

void beginClear() {
  static const int pts[5] = {0, 100, 300, 500, 800};
  static const char* const names[5] = {"", "SINGLE", "DOUBLE", "TRIPLE", "TETRIS!"};
  int gain = pts[clearCount] * (level + 1);
  score += gain;
  lines += clearCount;
  int nl = lines / LINES_PER_LEVEL;
  bool leveledUp = (nl != level);
  if (leveledUp) { level = nl; levelFlashOn = true; levelFlashAt = tNow; }
  popup(names[clearCount], gain, clearCount == 4 ? TFT_YELLOW : TFT_WHITE);
  if (clearCount == 4) shake(3, 320);
  if (leveledUp) {                     // one voice only: level-up chime wins over the clear jingle
    sndPlay(SND_LEVEL, SLEN(SND_LEVEL));
  } else switch (clearCount) {
    case 1: sndPlay(SND_SINGLE, SLEN(SND_SINGLE)); break;
    case 2: sndPlay(SND_DOUBLE, SLEN(SND_DOUBLE)); break;
    case 3: sndPlay(SND_TRIPLE, SLEN(SND_TRIPLE)); break;
    case 4: sndPlay(SND_TETRIS, SLEN(SND_TETRIS)); break;
  }
  memset(vanMask, 0, sizeof(vanMask));
  state = CLEARING;
  clearPhase = 0;
  clearStart = tNow;
}

bool cellGone(int c, uint32_t t) {     // has column c of a clearing row been wiped yet?
  if (t < FLASH_MS) return false;
  float wipe = (t - FLASH_MS) * 5.0f / WIPE_MS;        // 0..5
  float d = fabsf(c - 4.5f);                            // 0.5 at the centre .. 4.5 at the edges
  return wipe > d - 0.5f;
}

void compactBoard() {                  // remove cleared rows, remember how far each row must fall
  uint8_t tmp[ROWS][COLS];
  memset(tmp, 0, sizeof(tmp));
  memset(rowStart, 0, sizeof(rowStart));
  int dst = ROWS - 1;
  for (int src = ROWS - 1; src >= 0; src--) {
    if (rowClearing[src]) continue;
    memcpy(tmp[dst], board[src], COLS);
    rowStart[dst] = (int8_t)((src - dst) * CELL);
    dst--;
  }
  memcpy(board, tmp, sizeof(board));
  memset(rowClearing, 0, sizeof(rowClearing));
  memset(vanMask, 0, sizeof(vanMask));
}

void lockPiece() {
  uint16_t s = SHAPES[curType][curRot];
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      if (!cellOn(s, r, c)) continue;
      int bx = curX + c, by = curY + r;
      if (by >= 0 && by < ROWS && bx >= 0 && bx < COLS) {
        board[by][bx] = curType + 1;
        glow[by][bx] = 255;
      }
    }
  }
  clearCount = 0;
  for (int r = 0; r < ROWS; r++) {
    bool full = true;
    for (int c = 0; c < COLS; c++) {
      if (!board[r][c]) { full = false; break; }
    }
    rowClearing[r] = full;
    if (full) clearCount++;
  }
  if (clearCount) beginClear();
  else {
    sndPlay(SND_LOCK, SLEN(SND_LOCK));
    if (!spawn()) die();
  }
}

void hardDrop() {
  int y0 = (int)lroundf(vy * CELL);    // where the piece visually is right now
  int n = 0;
  while (fits(curType, curRot, curX, curY + 1)) { curY++; n++; }
  score += 2 * n;
  if (curY * CELL - y0 > CELL) {
    trail.on = true;
    trail.type = curType;
    trail.rot = curRot;
    trail.x = curX;
    trail.y0px = y0;
    trail.y1row = curY;
    trail.at = tNow;
  }
  shake(2, 150);
  lockPiece();
}

void startGame() {
  memset(board, 0, sizeof(board));
  memset(glow, 0, sizeof(glow));
  memset(rowClearing, 0, sizeof(rowClearing));
  memset(vanMask, 0, sizeof(vanMask));
  memset(rowStart, 0, sizeof(rowStart));
  for (int i = 0; i < PARTS; i++) parts[i].life = 0;
  trail.on = false;
  popOn = false;
  levelFlashOn = false;
  score = 0; dispScore = 0; lines = 0; level = 0;
  newBest = false;
  clearCount = 0;
  bagPos = 7;
  nextType = nextFromBag();
  state = PLAYING;
  if (!spawn()) die();
  resetHolds();
  sndPlay(SND_START, SLEN(SND_START));
}

void enterTitle() {
  state = TITLE;
  titleAt = tNow;
  for (int i = 0; i < 6; i++) landed[i] = false;
}

void handleInput(uint32_t now) {
  // Triple-press DOWN within TAP_WINDOW_MS toggles the buzzer, in any game state.
  if (edge[B_DOWN]) {
    if (downTapCount > 0 && (now - downTapWindowStart) > TAP_WINDOW_MS) downTapCount = 0;
    if (downTapCount == 0) downTapWindowStart = now;
    downTapCount++;
    if (downTapCount >= 3) {
      downTapCount = 0;
      soundOn = !soundOn;
      muteMsgOn = true;
      muteMsgAt = now;
      if (soundOn) sndForce(SND_MUTE_ON, SLEN(SND_MUTE_ON));
      else         sndForce(SND_MUTE_OFF, SLEN(SND_MUTE_OFF));
    }
  }

  bool anyEdge = false;
  for (int i = 0; i < 5; i++) if (edge[i]) anyEdge = true;

  bool chord = down[B_LEFT] && down[B_RIGHT];
  bool chordEdge = chord && !chordPrev;
  chordPrev = chord;

  switch (state) {
    case TITLE:
      if (anyEdge && (now - titleAt) > 350) {
        if ((now - titleAt) < INTRO_MS) titleAt = now - INTRO_MS;   // first press skips the drop-in
        else startGame();
      }
      break;

    case DEAD:
      if (anyEdge && (now - deadAt) > 1100) enterTitle();
      break;

    case PAUSED:
      if (anyEdge) {
        uint32_t gap = now - pauseAt;  // keep fall progress and lock timer exactly where they were
        lastDrop += gap;
        groundedAt += gap;
        state = PLAYING;
        resetHolds();
        sndPlay(SND_PAUSE, SLEN(SND_PAUSE));
      }
      break;

    case CLEARING:
      break;

    case PLAYING: {
      if (chordEdge) { state = PAUSED; pauseAt = now; sndPlay(SND_PAUSE, SLEN(SND_PAUSE)); return; }
      if (fire(B_LEFT,  now, DAS_MS, ARR_MS) && tryMove(-1, 0)) { nudged(now); sndPlay(SND_MOVE, SLEN(SND_MOVE)); }
      if (fire(B_RIGHT, now, DAS_MS, ARR_MS) && tryMove(1, 0)) { nudged(now); sndPlay(SND_MOVE, SLEN(SND_MOVE)); }
      if (edge[B_SELECT] && tryRotate()) { nudged(now); sndPlay(SND_ROTATE, SLEN(SND_ROTATE)); }
      if (edge[B_UP]) { hardDrop(); return; }
      if (fire(B_DOWN, now, SOFT_MS, SOFT_MS) && fits(curType, curRot, curX, curY + 1)) {
        curY++;
        score++;
        lastDrop = now;
        if (curY > lowestY) { lowestY = curY; lockResets = 0; }
      }
    } break;
  }
}

void updatePlaying(uint32_t now) {
  uint32_t iv = dropInterval();
  bool canFall = fits(curType, curRot, curX, curY + 1);
  for (int n = 0; n < 6 && canFall && (now - lastDrop) >= iv; n++) {
    curY++;
    lastDrop += iv;
    if (curY > lowestY) { lowestY = curY; lockResets = 0; }
    canFall = fits(curType, curRot, curX, curY + 1);
  }
  if (canFall) { grounded = false; return; }
  if (!grounded) { grounded = true; groundedAt = now; }
  lastDrop = now;                       // gravity restarts fresh if the piece slides off a ledge
  if ((now - groundedAt) >= LOCK_MS) lockPiece();
}

void updateClearing(uint32_t now) {
  uint32_t t = now - clearStart;
  if (clearPhase == 0) {
    for (int r = 0; r < ROWS; r++) {
      if (!rowClearing[r]) continue;
      for (int c = 0; c < COLS; c++) {
        if ((vanMask[r] & (1 << c)) || !cellGone(c, t)) continue;
        vanMask[r] |= (1 << c);
        uint16_t col = colBase[board[r][c] - 1];
        spawnPart(BX + c * CELL + 4, r * CELL + 4, col, 70);
        spawnPart(BX + c * CELL + 4, r * CELL + 4, colLt[board[r][c] - 1], 70);
      }
    }
    if (t >= CLEAR_MS) {
      compactBoard();
      clearPhase = 1;
      clearStart = now;
    }
  } else if (t >= COLLAPSE_MS) {
    memset(rowStart, 0, sizeof(rowStart));
    clearCount = 0;
    state = PLAYING;
    resetHolds();
    if (!spawn()) die();
  }
}

// ---------------- Drawing ----------------

void shadowText(const char* s, int x, int y, int font, uint16_t color = TFT_WHITE) {
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_BLACK);
  spr.drawString(s, x + 1, y + 1, font);
  spr.setTextColor(color);
  spr.drawString(s, x, y, font);
}

// Glossy bevelled block: light top/left edge, dark bottom/right edge, tiny specular dot.
void drawBlockRaw(int x, int y, int s, uint16_t b, uint16_t l, uint16_t d, uint16_t gl) {
  int w = s - 1;
  spr.fillRect(x, y, w, w, b);
  spr.drawFastHLine(x, y, w, l);
  spr.drawFastVLine(x, y, w, l);
  spr.drawFastHLine(x, y + w - 1, w, d);
  spr.drawFastVLine(x + w - 1, y, w, d);
  if (w >= 6) spr.drawPixel(x + 1, y + 1, gl);
}

void drawBlockType(int type, int x, int y, int s, int g) {   // g = 0..255 white glow
  uint16_t b = colBase[type], l = colLt[type], d = colDk[type], gl = colGl[type];
  if (g > 0) {
    b = blend(b, TFT_WHITE, g);
    l = blend(l, TFT_WHITE, g);
    d = blend(d, TFT_WHITE, g / 2);
    gl = blend(gl, TFT_WHITE, g);
  }
  drawBlockRaw(x, y, s, b, l, d, gl);
}

void drawFlatShape(int type, int rot, int px, int py, int s, uint16_t col) {
  uint16_t sh = SHAPES[type][rot];
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++)
      if (cellOn(sh, r, c)) spr.fillRect(px + c * s, py + r * s, s - 1, s - 1, col);
}

void drawShapeCentered(int type, int rot, int cx, int cy, int s) {
  int c0, c1, r0, r1;
  shapeBounds(type, rot, c0, c1, r0, r1);
  int w = (c1 - c0 + 1) * s, h = (r1 - r0 + 1) * s;
  int ox = cx - w / 2 - c0 * s, oy = cy - h / 2 - r0 * s;
  uint16_t sh = SHAPES[type][rot];
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++)
      if (cellOn(sh, r, c)) drawBlockType(type, ox + c * s, oy + r * s, s, 0);
}

void drawBackground() {
  for (int y = 0; y < H; y++) spr.drawFastHLine(0, y, W, gradRow[y]);
}

void drawBoard(uint32_t now) {
  int oy = shY;

  // well + frame + faint grid dots
  for (int y = 0; y < H; y++) spr.drawFastHLine(BX, y, BW, wellRow[y]);
  spr.drawFastVLine(BX - 2, 0, H, C_FRAME1);
  spr.drawFastVLine(BX - 1, 0, H, C_FRAME2);
  spr.drawFastVLine(BX + BW, 0, H, C_FRAME2);
  spr.drawFastVLine(BX + BW + 1, 0, H, C_FRAME1);
  for (int r = 0; r < ROWS; r++) {
    uint16_t dot = blend(wellRow[r * CELL + CELL - 1], TFT_WHITE, 38);
    for (int c = 0; c < COLS; c++) spr.drawPixel(BX + c * CELL + CELL - 1, r * CELL + CELL - 1, dot);
  }

  // hard-drop streak (behind the blocks)
  int age = (int)(now - trail.at);
  if (trail.on && age < (int)TRAIL_MS) {
    int a = 130 * ((int)TRAIL_MS - age) / (int)TRAIL_MS;
    uint16_t sh = SHAPES[trail.type][trail.rot];
    for (int c = 0; c < 4; c++) {
      int r0 = -1;
      for (int r = 0; r < 4; r++) if (cellOn(sh, r, c)) { r0 = r; break; }
      if (r0 < 0) continue;
      int ya = trail.y0px + r0 * CELL, yb = (trail.y1row + r0) * CELL;
      if (yb <= ya) continue;
      int x = BX + (trail.x + c) * CELL;
      for (int b = 0; b < 4; b++) {     // fades out towards where the piece started
        int ys = ya + (yb - ya) * b / 4, ye = ya + (yb - ya) * (b + 1) / 4;
        spr.fillRect(x, ys + oy, CELL - 1, ye - ys, blend(wellRow[64], colBase[trail.type], a * (b + 1) / 4));
      }
    }
  }

  // locked blocks
  bool clr0 = (state == CLEARING && clearPhase == 0);
  bool clr1 = (state == CLEARING && clearPhase == 1);
  int ct = (clr0 || clr1) ? (int)(now - clearStart) : 0;
  float k = clr1 ? fminf(1.0f, ct / (float)COLLAPSE_MS) : 1.0f;
  for (int r = 0; r < ROWS; r++) {
    int ry = r * CELL + oy;
    if (clr1 && rowStart[r]) ry += (int)lroundf(rowStart[r] * (1.0f - k * k));   // accelerating fall
    for (int c = 0; c < COLS; c++) {
      uint8_t v = board[r][c];
      if (!v) continue;
      int g = glow[r][c];
      if (clr0 && rowClearing[r]) {
        if (vanMask[r] & (1 << c)) continue;
        g = ct * 255 / (int)FLASH_MS;
        if (g > 225) g = 225;
      }
      drawBlockType(v - 1, BX + c * CELL, ry, CELL, g);
    }
  }

  // ghost + falling piece
  if (state == PLAYING || state == PAUSED) {
    uint16_t sh = SHAPES[curType][curRot];
    if (GHOST) {
      int gy = curY;
      while (fits(curType, curRot, curX, gy + 1)) gy++;
      if (gy > curY) {
        for (int r = 0; r < 4; r++)
          for (int c = 0; c < 4; c++) {
            if (!cellOn(sh, r, c) || gy + r < 0) continue;
            spr.drawRect(BX + (curX + c) * CELL, (gy + r) * CELL + oy, CELL - 1, CELL - 1, colDk[curType]);
          }
      }
    }
    int px = BX + (int)lroundf(vx * CELL);
    int py = (int)lroundf(vy * CELL) + oy;
    int pg = 0;                          // piece brightens as its lock timer runs out
    if (grounded && state == PLAYING) {
      pg = (int)(now - groundedAt) * 90 / (int)LOCK_MS;
      if (pg > 90) pg = 90;
    }
    for (int r = 0; r < 4; r++)
      for (int c = 0; c < 4; c++)
        if (cellOn(sh, r, c)) drawBlockType(curType, px + c * CELL, py + r * CELL, CELL, pg);
  }

  // game over: well fills with grey from the bottom
  if (state == DEAD) {
    int n = (int)((now - deadAt) / 40);
    if (n > ROWS) n = ROWS;
    for (int r = ROWS - n; r < ROWS; r++)
      for (int c = 0; c < COLS; c++)
        drawBlockRaw(BX + c * CELL, r * CELL + oy, CELL, C_GREY_B, C_GREY_L, C_GREY_D, C_GREY_L);
  }

  // "DOUBLE +300" style popup
  if (popOn) {
    int pa = (int)(now - popAt);
    if (pa < 1000) {
      char b[12];
      int y = 46 - pa / 60;
      shadowText(popName, BX + BW / 2, y, 2, popCol);
      snprintf(b, sizeof(b), "+%d", popPts);
      shadowText(b, BX + BW / 2, y + 14, 1, TFT_WHITE);
    }
  }
}

void panelBox(int x, int y, int w, int h) {
  spr.fillRoundRect(x, y, w, h, 3, C_PANEL);
  spr.drawRoundRect(x, y, w, h, 3, C_EDGE);
}

void statRow(const char* label, const char* value, int y, uint16_t col) {
  spr.setTextDatum(ML_DATUM);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString(label, PX + 5, y, 1);
  spr.setTextDatum(MR_DATUM);
  spr.setTextColor(col);
  spr.drawString(value, PX + PW - 5, y, 1);
}

void drawPanel(uint32_t now) {
  char buf[16];
  int cx = PX + PW / 2;

  panelBox(PX, 2, PW, 40);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString("NEXT", cx, 8, 1);
  drawShapeCentered(nextType, 0, cx, 27, 6);

  panelBox(PX, 46, PW, 28);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString("SCORE", cx, 52, 1);
  snprintf(buf, sizeof(buf), "%d", dispScore);
  spr.setTextColor(TFT_WHITE);
  spr.drawString(buf, cx, 65, 2);

  panelBox(PX, 78, PW, 48);
  snprintf(buf, sizeof(buf), "%d", lines);
  statRow("LINES", buf, 87, TFT_WHITE);
  snprintf(buf, sizeof(buf), "%d", level + 1);
  bool lf = levelFlashOn && (now - levelFlashAt) < 700 && (((now - levelFlashAt) / 100) & 1) == 0;
  statRow("LEVEL", buf, 101, lf ? TFT_YELLOW : TFT_WHITE);
  snprintf(buf, sizeof(buf), "%d", best);
  statRow("HI", buf, 115, TFT_YELLOW);
}

void drawParticles() {
  for (int i = 0; i < PARTS; i++) {
    Particle &p = parts[i];
    if (p.life <= 0) continue;
    uint16_t c = (p.life < 140) ? blend(p.col, TFT_BLACK, 255 - p.life * 255 / 140) : p.col;
    int s = (p.life > 200) ? 2 : 1;
    spr.fillRect((int)p.x, (int)p.y, s, s, c);
  }
}

void drawTitle(uint32_t now) {
  int32_t t = (int32_t)(now - titleAt);
  char buf[16];

  for (int i = 0; i < 8; i++)
    drawFlatShape(bg[i].t, bg[i].r, (int)bg[i].x, (int)bg[i].y, 5, colDim[bg[i].t]);

  // block-letter logo: each letter drops in and bounces, then a shine sweeps across
  const int LC = 7, LGAP = 3, LW = 3 * LC;
  const int LOGO_W = 6 * LW + 5 * LGAP;
  const int LOGO_X = (W - LOGO_W) / 2, LOGO_Y = 12;
  for (int pass = 0; pass < 2; pass++) {          // pass 0 = drop shadow, pass 1 = blocks
    for (int i = 0; i < 6; i++) {
      int32_t lt = t - i * 220;
      if (lt < 0) continue;
      float p = fminf(1.0f, lt / 650.0f);
      int y0 = LOGO_Y - (int)((1.0f - easeOutBounce(p)) * (LOGO_Y + 5 * LC + 4));
      int x0 = LOGO_X + i * (LW + LGAP);
      const uint8_t* g = GLYPH[LOGO[i]];
      for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 3; c++) {
          if (!(g[r] & (4 >> c))) continue;
          int x = x0 + c * LC, y = y0 + r * LC;
          if (pass == 0) { spr.fillRect(x + 2, y + 2, LC - 1, LC - 1, C_SHADOW); continue; }
          int sh = 0;
          if (t > (int32_t)INTRO_MS) {
            int32_t ph = (t - (int32_t)INTRO_MS) % 2800;
            if (ph < 900) {
              float sweep = -24.0f + ph * (LOGO_W + 60) / 900.0f;
              float u = (x + LC / 2 - LOGO_X) + (y + LC / 2 - LOGO_Y) * 0.6f;
              float d = fabsf(u - sweep);
              if (d < 12.0f) sh = (int)(200.0f * (1.0f - d / 12.0f));
            }
          }
          drawBlockType(LOGO_COL[i], x, y, LC, sh);
        }
      }
    }
  }

  // one of each piece, gently bobbing
  if (t > 1500) {
    for (int i = 0; i < 7; i++) {
      int cy = 66 + (int)lroundf(sinf(t * 0.004f + i * 0.9f) * 2.5f);
      drawShapeCentered(i, 0, 80 + (i - 3) * 21, cy, 4);
    }
  }

  if (t > 1400) {
    int a = 140 + (int)(115.0f * sinf(t * 0.006f));           // pulsing prompt
    shadowText("PRESS ANY BUTTON", W / 2, 92, 2, blend(RGB(90, 90, 120), TFT_WHITE, a));
    snprintf(buf, sizeof(buf), "BEST %d", best);
    shadowText(buf, W / 2, 112, 2, TFT_YELLOW);
  }
}

void drawPause() {
  for (int y = 0; y < H; y++)                                  // dim the well with a dither
    for (int x = BX + (y & 1); x < BX + BW; x += 2) spr.drawPixel(x, y, TFT_BLACK);
  spr.fillRoundRect(BX + 4, 48, 72, 32, 4, C_PANEL);
  spr.drawRoundRect(BX + 4, 48, 72, 32, 4, TFT_WHITE);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_WHITE);
  spr.drawString("PAUSED", BX + 40, 60, 2);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString("press a button", BX + 40, 73, 1);
}

void drawGameOver(uint32_t now) {
  int32_t t = (int32_t)(now - deadAt) - 640;                   // after the well has filled
  if (t < 0) return;
  float p = fminf(1.0f, t / 320.0f);
  int y = 34 - (int)((1.0f - p) * (1.0f - p) * 110.0f);        // slides down and eases in
  char buf[24];
  spr.fillRoundRect(26, y, 108, 68, 6, C_PANEL);
  spr.drawRoundRect(26, y, 108, 68, 6, TFT_WHITE);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_RED);
  spr.drawString("GAME OVER", W / 2, y + 11, 2);
  spr.setTextColor(TFT_WHITE);
  snprintf(buf, sizeof(buf), "Score: %d", score);
  spr.drawString(buf, W / 2, y + 28, 2);
  if (newBest) {
    spr.setTextColor(((now / 250) & 1) ? TFT_YELLOW : TFT_WHITE);
    snprintf(buf, sizeof(buf), "NEW BEST %d", best);
  } else {
    spr.setTextColor(TFT_WHITE);
    snprintf(buf, sizeof(buf), "Best: %d", best);
  }
  spr.drawString(buf, W / 2, y + 44, 2);
  if (t > 460) {
    spr.setTextColor(blend(RGB(80, 80, 100), TFT_WHITE, 140 + (int)(115.0f * sinf(now * 0.008f))));
    spr.drawString("press a button", W / 2, y + 60, 1);
  }
}

void draw(uint32_t now) {
  drawBackground();
  if (state == TITLE) {
    drawTitle(now);
  } else {
    drawBoard(now);
    drawPanel(now);
  }
  drawParticles();
  if (state == PAUSED) drawPause();
  else if (state == DEAD) drawGameOver(now);
  if (muteMsgOn) {
    if (now - muteMsgAt < 900) {
      shadowText(soundOn ? "SOUND ON" : "SOUND OFF", W / 2, 6, 1, soundOn ? TFT_GREEN : TFT_LIGHTGREY);
    } else muteMsgOn = false;
  }
  spr.pushSprite(0, 0);
}

// ---------------- Per-frame animation state ----------------

void updateVisuals(uint32_t now, uint32_t dt) {
  // lock flash fades out
  int dec = (int)(dt * 255 / 220);
  if (dec < 1) dec = 1;
  for (int r = 0; r < ROWS; r++)
    for (int c = 0; c < COLS; c++)
      if (glow[r][c]) glow[r][c] = (glow[r][c] > dec) ? glow[r][c] - dec : 0;

  updateParticles(dt);

  if (dispScore < score) {                                      // score counts up
    int d = (score - dispScore) >> 3;
    dispScore += (d < 1) ? 1 : d;
  }

  if (shakeMs > dt) shakeMs -= dt; else shakeMs = 0;
  shY = (int)lroundf(shakeAmp * (float)shakeMs / (float)shakeTot);

  if (state == PLAYING) {                                       // glide the piece toward its true position
    uint32_t iv = dropInterval();
    float frac = 0.0f;
    if (fits(curType, curRot, curX, curY + 1)) {
      frac = (float)(now - lastDrop) / (float)iv;
      if (frac > 1.0f) frac = 1.0f;
    }
    float ty = curY + frac;
    vx += (curX - vx) * fminf(1.0f, dt / 30.0f);
    if (iv < 120) vy = ty;
    else vy += (ty - vy) * fminf(1.0f, dt / 24.0f);
  }

  if (state == TITLE) {
    float s = dt / 1000.0f;
    for (int i = 0; i < 8; i++) {
      bg[i].y += bg[i].v * s;
      if (bg[i].y > H) {
        bg[i].y = -18.0f;
        bg[i].x = (float)random(0, W - 16);
        bg[i].t = (uint8_t)random(0, 7);
        bg[i].r = (uint8_t)random(0, 4);
        bg[i].v = (float)random(10, 28);
      }
    }
    int32_t t = (int32_t)(now - titleAt);
    for (int i = 0; i < 6; i++) {                               // dust puff when a letter lands
      if (landed[i] || t - i * 220 < 240) continue;
      landed[i] = true;
      float cx = 9 + i * 24 + 10;
      for (int k = 0; k < 5; k++) spawnPart(cx + random(-9, 10), 12 + 35, RGB(150, 150, 175), 45);
    }
  }
}

// ---------------- Arduino entry points ----------------

void setup() {
  exitChordAtBoot();
  Serial.begin(115200);
  delay(200);
  Serial.println("tetris boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  pinMode(BUZZER_PIN, OUTPUT);
  noTone(BUZZER_PIN);          // stay silent; soundOn starts false anyway
  for (int i = 0; i < 5; i++) pinMode(BTN_PINS[i], INPUT_PULLUP);
  delay(5);
  for (int i = 0; i < 5; i++) {         // start from the real button state so a held button isn't a "press"
    bool raw = (digitalRead(BTN_PINS[i]) == LOW);
    down[i] = rawPrev[i] = raw;
    edge[i] = false;
    rawChange[i] = holdStart[i] = lastFire[i] = 0;
  }

  tft.init();
  tft.setRotation(3);
  tft.fillScreen(TFT_BLACK);

  spr.setColorDepth(16);
  if (!spr.createSprite(W, H)) {
    tft.setTextColor(TFT_RED, TFT_BLACK);
    tft.drawString("Not enough RAM", 4, 4, 2);
    while (true) delay(1000);
  }

  prefs.begin("tetris", false);
  best = (int)prefs.getUInt("best", 0);

  randomSeed(esp_random());
  buildPalette();
  memset(board, 0, sizeof(board));
  memset(glow, 0, sizeof(glow));
  for (int i = 0; i < PARTS; i++) parts[i].life = 0;
  initBg();
  nextType = nextFromBag();
  tNow = millis();
  lastFrame = tNow;
  enterTitle();
}

void loop() {
  exitChordCheck();
  tNow = millis();
  sndUpdate(tNow);
  readButtons(tNow);
  handleInput(tNow);

  if (state == PLAYING) updatePlaying(tNow);
  else if (state == CLEARING) updateClearing(tNow);

  if (tNow - lastFrame >= FRAME_MS) {
    uint32_t dt = tNow - lastFrame;
    if (dt > 50) dt = 50;
    lastFrame = tNow;
    updateVisuals(tNow, dt);
    draw(tNow);
  }
}
