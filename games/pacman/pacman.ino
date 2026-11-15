// Pac-Man for ESP32 + 1.8" ST7735 TFT (160x128 landscape)
// Board: ESP32 Dev Module | Uses the same User_Setup.h and wiring as the Tetris sketch
//
// Features:
//   - 19x15 tile maze with ghost house, warp tunnel, 4 power pellets
//   - Pixel-smooth movement, sub-tile turning, and a short input buffer so corners feel forgiving
//   - Four ghosts with the classic personalities:
//       Blinky (red) chases you, Pinky (pink) ambushes ahead of you,
//       Inky (cyan) flanks using Blinky, Clyde (orange) chases then loses his nerve up close.
//     Scatter/chase waves, frightened mode, eyes that run home after being eaten
//   - Bonus fruit, extra life at 10000, faster ghosts and shorter fright time each level
//   - Animated title screen, READY! intro, death animation, flashing maze on level clear
//   - Best score is saved in flash and survives power-off
//
// Controls:
//   UP / DOWN / LEFT / RIGHT : steer (tap a direction early and Pac-Man turns at the next opening)
//   SELECT                   : pause. Any button resumes.
//   Any button starts the game from the title screen.
//   Hold UP + DOWN + SELECT for 1.5 s to return to the loader (launcher_exit.h).
//   Tap DOWN three times quickly (within ~0.7s) to mute/unmute sound. Muted by default.
//
// Wiring (unchanged):
//   TFT: SCK=D18 MOSI=D23 CS=D5 DC=D21 RST=D22 LED=D13
//   Buttons (to GND, internal pull-ups): UP=D32 DOWN=D33 LEFT=D25 RIGHT=D26 SELECT=D27
//   Buzzer (passive, PWM tone): D16 -> other leg to GND

#include <TFT_eSPI.h>
#include "launcher_exit.h"   // hold UP+DOWN+SELECT to return to the loader
#include "sound.h"           // buzzer on D16; triple-tap DOWN to mute/unmute (off by default)
#include <Preferences.h>
#include <math.h>

#define BL_PIN 13
#define BL_ALWAYS_ON false   // true = ignore BL_PIN (wire LED to 3V3 instead)
#define SD_CS  4             // kept high so the SD card stays quiet on the shared bus

// Index order: UP, DOWN, LEFT, RIGHT, SELECT
const uint8_t BTN_PINS[5] = {32, 33, 25, 26, 27};
enum { B_UP = 0, B_DOWN, B_LEFT, B_RIGHT, B_SELECT };

// Direction index = button index: 0 up, 1 down, 2 left, 3 right. (dir ^ 1) is the opposite.
const int8_t DX[4] = {0, 0, -1, 1};
const int8_t DY[4] = {-1, 1, 0, 0};

// ---------------- Game tuning (change these to taste) ----------------
const float    PAC_BASE       = 6.8f;    // Pac-Man speed in tiles per second
const float    GHOST_START    = 0.78f;   // ghost speed as a fraction of Pac-Man at level 1 ...
const float    GHOST_PER_LVL  = 0.03f;   // ... plus this much per level (up to level 8)
const float    FRIGHT_SPEED   = 0.50f;   // frightened ghosts move at this fraction of Pac-Man speed
const float    EYES_SPEED     = 16.0f;   // eaten ghosts (eyes) run home this fast
const float    EXIT_SPEED     = 4.5f;    // ghosts leaving the house
const int      START_LIVES    = 2;       // extra lives (shown as icons)
const int      EXTRA_LIFE_AT  = 10000;
const uint32_t INPUT_BUFFER   = 900;     // ms a tapped direction stays queued for the next opening
// Scatter / chase wave lengths in ms (even index = scatter, odd = chase, -1 = forever)
const int32_t  WAVES[8]       = {5000, 15000, 5000, 15000, 4000, 15000, 4000, -1};
// Frightened time in ms for levels 1..10 (0 = ghosts only turn around)
const int32_t  FRIGHT_MS[10]  = {6000, 5000, 4000, 3000, 2000, 1500, 1000, 800, 500, 0};
const uint16_t FRUIT_PTS[5]   = {100, 300, 500, 700, 1000};

// ---------------- Animation timing ----------------
const uint32_t FRAME_MS = 16;            // target ~60 fps (as fast as the SPI bus allows)

// ---------------- Screen layout ----------------
const int W = 160, H = 128;
const int COLS = 19, ROWS = 15, CELL = 8;
const int MX = 4;                        // maze left edge on screen
const int MAZE_W = COLS * CELL;          // 152
const int MAZE_H = ROWS * CELL;          // 120
const int HUD_Y  = 120;                  // score strip under the maze

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
const uint16_t C_WALL   = RGB(50, 70, 255);
const uint16_t C_FILL   = RGB(2, 2, 30);
const uint16_t C_DOOR   = RGB(255, 184, 222);
const uint16_t C_DOT    = RGB(255, 200, 180);
const uint16_t C_PAC    = RGB(255, 235, 0);
const uint16_t C_PANEL  = RGB(30, 32, 52);
const uint16_t C_EDGE   = RGB(78, 82, 116);
const uint16_t C_SHADOW = RGB(2, 2, 8);
const uint16_t C_GHOST[4] = {RGB(255, 0, 0), RGB(255, 184, 255), RGB(0, 255, 255), RGB(255, 184, 82)};
const uint16_t C_FRIGHT = RGB(33, 33, 255);

// '#' wall, '.' dot, 'o' power pellet, ' ' empty, '-' ghost-house door.
// Row 7 is open at both ends: the warp tunnel.
const char* const MAZE[ROWS] = {
  "###################",
  "#o.......#.......o#",
  "#.###.##.#.##.###.#",
  "#.................#",
  "#.###.#.###.#.###.#",
  "#.....#.....#.....#",
  "#####.###-###.#####",
  "  ....##   ##....  ",
  "#####.#######.#####",
  "#.....#.....#.....#",
  "#.###.#.###.#.###.#",
  "#.................#",
  "#.###.##.#.##.###.#",
  "#o.......#.......o#",
  "###################"
};
const int TUNNEL_ROW = 7;
const int DOOR_X = 9, DOOR_Y = 6;        // ghosts leave through here
const int HOUSE_Y = 7, HOUSE_X0 = 8, HOUSE_X1 = 10;
const int PAC_START_X = 9, PAC_START_Y = 11;

// Title logo: 5x7 block letters (5 bits per row, leftmost = 0x10)
const uint8_t GL[6][7] = {
  {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},   // P
  {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},   // A
  {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},   // C
  {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},   // M
  {0x11, 0x19, 0x15, 0x15, 0x13, 0x11, 0x11},   // N
  {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}    // -
};
const uint8_t LOGO[7] = {0, 1, 2, 5, 3, 1, 4};  // P A C - M A N

// Ghost sprite: 8 wide, rows as bitmasks (0x80 = leftmost pixel)
const uint8_t G_BODY[7] = {0x3C, 0x7E, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const uint8_t G_FEET[2] = {0xDB, 0x6D};

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr = TFT_eSprite(&tft);   // off-screen buffer = no flicker
Preferences prefs;

enum State { ST_TITLE, ST_READY, ST_PLAY, ST_EATGHOST, ST_DYING, ST_CLEAR, ST_PAUSED, ST_OVER };
State state = ST_TITLE, pausedFrom = ST_PLAY;

enum { GM_HOUSE = 0, GM_EXIT, GM_ROAM, GM_EATEN };

struct Actor { int8_t tx, ty, dir; float p; };   // at tile (tx,ty), p of the way towards the next tile in dir

struct Ghost {
  Actor a;
  uint8_t id, mode;
  bool fright, hide;
  int32_t rel;                         // release time (ms of play clock)
};

uint32_t tNow = 0;                     // timestamp of the current loop pass (drawing / title)

bool wallT[ROWS][COLS];
uint8_t dots[ROWS][COLS];              // 0 none, 1 dot, 2 power pellet
int8_t distDoor[ROWS][COLS];           // BFS distance to the ghost-house door (for eaten ghosts)

Actor pac;
int8_t pacFace = 2;
float mouth = 0;
int8_t want = -1;                      // queued direction (-1 = none)
int32_t wantT = 0;

Ghost gh[4];

int score = 0, best = 0, lives = START_LIVES, level = 0;
bool newBest = false, extraGiven = false;
int dotsLeft = 0, dotsEaten = 0;
bool fruit1 = false, fruit2 = false;
int32_t fruitT = 0;

bool chase = false;
int waveIdx = 0;
int32_t waveT = 0, frightT = 0, gClock = 0;
int chain = 0;

int32_t readyT = 0, freezeT = 0, dieT = 0, clrT = 0;
uint32_t titleAt = 0, overAt = 0, lastFrame = 0;

const int32_t DIE_MS = 2100, CLEAR_MS = 2200;

struct Popup { float x, y; char s[8]; int16_t t; uint16_t col; };
Popup pops[3];

// button state
bool down[5], edge[5], rawPrev[5];
uint32_t rawChange[5];

// ---------------- Helpers ----------------

static inline int wrapX(int x) {
  while (x < 0) x += COLS;
  while (x >= COLS) x -= COLS;
  return x;
}

bool isWall(int x, int y) {
  if (y < 0 || y >= ROWS) return true;
  return wallT[y][wrapX(x)];
}
bool isHouse(int x, int y) { x = wrapX(x); return y == HOUSE_Y && x >= HOUSE_X0 && x <= HOUSE_X1; }
bool isDoor(int x, int y)  { return wrapX(x) == DOOR_X && y == DOOR_Y; }
bool canWalk(int x, int y) { return !isWall(x, y) && !isDoor(x, y) && !isHouse(x, y); }

static uint16_t blend(uint16_t a, uint16_t b, int t) {
  if (t <= 0) return a;
  if (t >= 255) return b;
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31;
  int br = b >> 11, bg2 = (b >> 5) & 63, bl = b & 31;
  return (uint16_t)(((ar + (br - ar) * t / 255) << 11) |
                    ((ag + (bg2 - ag) * t / 255) << 5) |
                    (ab + (bl - ab) * t / 255));
}

float easeOutBounce(float x) {
  const float n1 = 7.5625f, d1 = 2.75f;
  if (x < 1.0f / d1) return n1 * x * x;
  if (x < 2.0f / d1) { x -= 1.5f / d1;   return n1 * x * x + 0.75f; }
  if (x < 2.5f / d1) { x -= 2.25f / d1;  return n1 * x * x + 0.9375f; }
  x -= 2.625f / d1;
  return n1 * x * x + 0.984375f;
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
    if ((now - rawChange[i]) >= 15 && raw != down[i]) {
      down[i] = raw;
      if (raw) edge[i] = true;
    }
  }
}

// ---------------- Maze setup ----------------

void buildMaze() {
  for (int r = 0; r < ROWS; r++)
    for (int c = 0; c < COLS; c++)
      wallT[r][c] = (MAZE[r][c] == '#');

  // BFS from the door: how far is every walkable tile from the ghost house?
  memset(distDoor, 127, sizeof(distDoor));
  static int8_t qx[ROWS * COLS], qy[ROWS * COLS];
  int qh = 0, qt = 0;
  distDoor[DOOR_Y][DOOR_X] = 0;
  qx[qt] = DOOR_X; qy[qt] = DOOR_Y; qt++;
  while (qh < qt) {
    int x = qx[qh], y = qy[qh]; qh++;
    for (int d = 0; d < 4; d++) {
      int nx = wrapX(x + DX[d]), ny = y + DY[d];
      if (isWall(nx, ny) || distDoor[ny][nx] != 127) continue;
      distDoor[ny][nx] = distDoor[y][x] + 1;
      qx[qt] = nx; qy[qt] = ny; qt++;
    }
  }
}

void fillDots() {
  dotsLeft = 0;
  for (int r = 0; r < ROWS; r++)
    for (int c = 0; c < COLS; c++) {
      char ch = MAZE[r][c];
      dots[r][c] = (ch == '.') ? 1 : (ch == 'o') ? 2 : 0;
      if (dots[r][c]) dotsLeft++;
    }
  dotsEaten = 0;
  fruit1 = fruit2 = false;
}

// ---------------- Level parameters ----------------

int lvlIdx(int cap) { return level < cap ? level : cap; }
float pacSpeed()   { return PAC_BASE * (frightT > 0 ? 1.08f : 1.0f); }
float ghostBase()  { return PAC_BASE * (GHOST_START + GHOST_PER_LVL * lvlIdx(7)); }
int32_t frightTime() { return FRIGHT_MS[lvlIdx(9)]; }

// ---------------- Actors ----------------

void flipActor(Actor &a) {             // turn around, even in the middle of a tile
  if (a.dir < 0) return;
  if (a.p > 0) {
    a.tx = wrapX(a.tx + DX[a.dir]);
    a.ty = a.ty + DY[a.dir];
    a.p = 1.0f - a.p;
  }
  a.dir = a.dir ^ 1;
}

void addScore(int n) {
  score += n;
  if (!extraGiven && score >= EXTRA_LIFE_AT) {
    extraGiven = true;
    if (lives < 5) lives++;
    playSeq(SND_EXTRALIFE, 3, tNow);
  }
}

void addPopup(float tx, float ty, int pts, uint16_t col) {
  int slot = 0;
  for (int i = 0; i < 3; i++) if (pops[i].t <= 0) { slot = i; break; }
  pops[slot].x = MX + tx * CELL + CELL / 2;
  pops[slot].y = ty * CELL + CELL / 2;
  snprintf(pops[slot].s, sizeof(pops[slot].s), "%d", pts);
  pops[slot].t = 900;
  pops[slot].col = col;
}

void resetActors() {
  pac.tx = PAC_START_X; pac.ty = PAC_START_Y; pac.dir = -1; pac.p = 0;
  pacFace = 2; mouth = 0; want = -1; wantT = 0;

  static const int8_t SX[4] = {9, 9, 8, 10};
  static const int8_t SY[4] = {5, 7, 7, 7};
  static const int32_t REL[4] = {0, 600, 3500, 6500};
  float scale = 1.0f - 0.07f * lvlIdx(8);
  for (int i = 0; i < 4; i++) {
    Ghost &g = gh[i];
    g.id = i;
    g.a.tx = SX[i]; g.a.ty = SY[i]; g.a.p = 0;
    g.a.dir = (i == 0) ? 2 : -1;
    g.mode = (i == 0) ? GM_ROAM : GM_HOUSE;
    g.fright = false;
    g.hide = false;
    g.rel = (int32_t)(REL[i] * scale);
  }
  waveIdx = 0; waveT = WAVES[0]; chase = false;
  frightT = 0; gClock = 0; fruitT = 0; chain = 0;
  for (int i = 0; i < 3; i++) pops[i].t = 0;
}

void initLevel() {
  fillDots();
  resetActors();
}

void startGame() {
  score = 0; lives = START_LIVES; level = 0;
  newBest = false; extraGiven = false;
  initLevel();
  state = ST_READY;
  readyT = 900;
  playSeq(SND_START, 4, tNow);
}

void enterTitle() {
  state = ST_TITLE;
  titleAt = tNow;
}

void gameOver() {
  state = ST_OVER;
  overAt = tNow;
  if (score > best) {
    best = score;
    newBest = true;
    prefs.putUInt("best", (uint32_t)best);
  }
}

// ---------------- Pac-Man movement ----------------

void pacDecide() {                     // called when Pac-Man is exactly on a tile centre
  if (want >= 0 && canWalk(pac.tx + DX[want], pac.ty + DY[want])) {
    pac.dir = want;
  } else if (pac.dir >= 0 && !canWalk(pac.tx + DX[pac.dir], pac.ty + DY[pac.dir])) {
    pac.dir = -1;
  }
}

void startFright() {
  chain = 0;
  int32_t ft = frightTime();
  for (int i = 0; i < 4; i++) {
    Ghost &g = gh[i];
    if (g.mode == GM_EATEN) continue;
    if (ft > 0) g.fright = true;
    if (g.mode == GM_ROAM) flipActor(g.a);
  }
  frightT = ft;
}

void pacArrive() {
  uint8_t &c = dots[pac.ty][pac.tx];
  if (c == 1) {
    c = 0; dotsLeft--; dotsEaten++;
    addScore(10);
    soundChomp(tNow);
  } else if (c == 2) {
    c = 0; dotsLeft--; dotsEaten++;
    addScore(50);
    startFright();
    playSeq(SND_POWER, 2, tNow);
  }
}

void updateWant(uint32_t dt) {         // keeps a tapped direction queued for a moment
  if (want >= 0) {
    if (down[want]) wantT = INPUT_BUFFER;
    else { wantT -= (int32_t)dt; if (wantT <= 0) want = -1; }
  }
  if (want < 0) {
    for (int i = 0; i < 4; i++) if (down[i]) { want = i; wantT = INPUT_BUFFER; break; }
  }
}

void updatePac(uint32_t dt) {
  float d = pacSpeed() * dt / 1000.0f;
  if (pac.dir >= 0 && pac.p > 0 && want == (pac.dir ^ 1)) {   // reverse instantly, mid-tile
    flipActor(pac);
    pacFace = pac.dir;
  }
  for (int guard = 0; d > 0 && guard < 8; guard++) {
    if (pac.p == 0) {
      pacDecide();
      if (pac.dir < 0) break;
      pacFace = pac.dir;
    }
    float need = 1.0f - pac.p;
    if (d < need) {
      pac.p += d;
      mouth += d * 1.6f;
      d = 0;
    } else {
      d -= need;
      mouth += need * 1.6f;
      pac.p = 0;
      pac.tx = wrapX(pac.tx + DX[pac.dir]);
      pac.ty = pac.ty + DY[pac.dir];
      pacArrive();
    }
  }
}

// ---------------- Ghost movement ----------------

void ghostTarget(const Ghost &g, int &tx, int &ty) {
  static const int8_t CX[4] = {17, 1, 17, 1};     // scatter corners: red TR, pink TL, cyan BR, orange BL
  static const int8_t CY[4] = {0, 0, 14, 14};
  if (!chase) { tx = CX[g.id]; ty = CY[g.id]; return; }
  int f = (pac.dir >= 0) ? pac.dir : pacFace;
  switch (g.id) {
    case 0: tx = pac.tx; ty = pac.ty; break;                              // Blinky: straight at you
    case 1: tx = pac.tx + 4 * DX[f]; ty = pac.ty + 4 * DY[f]; break;      // Pinky: 4 tiles ahead
    case 2: {                                                            // Inky: mirror Blinky through a point 2 ahead
      int ax = pac.tx + 2 * DX[f], ay = pac.ty + 2 * DY[f];
      tx = 2 * ax - gh[0].a.tx; ty = 2 * ay - gh[0].a.ty;
    } break;
    default: {                                                           // Clyde: chase, but retreat when close
      int dx = g.a.tx - pac.tx, dy = g.a.ty - pac.ty;
      if (dx * dx + dy * dy > 36) { tx = pac.tx; ty = pac.ty; }
      else { tx = CX[3]; ty = CY[3]; }
    }
  }
}

void roamDecide(Ghost &g) {
  static const int8_t ORDER[4] = {0, 2, 1, 3};    // tie-break priority: up, left, down, right
  int cand[4], cnt = 0, best = -1;
  long bd = 0x7fffffffL;
  int tx = 0, ty = 0;
  if (!g.fright) ghostTarget(g, tx, ty);
  for (int k = 0; k < 4; k++) {
    int d = ORDER[k];
    if (g.a.dir >= 0 && d == (g.a.dir ^ 1)) continue;             // ghosts never reverse on their own
    int nx = wrapX(g.a.tx + DX[d]), ny = g.a.ty + DY[d];
    if (!canWalk(nx, ny)) continue;
    cand[cnt++] = d;
    long dd = (long)(nx - tx) * (nx - tx) + (long)(ny - ty) * (ny - ty);
    if (dd < bd) { bd = dd; best = d; }
  }
  if (cnt == 0) {                                                  // dead end: turn around
    if (g.a.dir >= 0) g.a.dir = g.a.dir ^ 1;
    return;
  }
  g.a.dir = g.fright ? cand[random(0, cnt)] : best;
}

void exitDecide(Ghost &g) {
  if (g.a.tx == DOOR_X && g.a.ty == DOOR_Y - 1) {                 // out of the house: join the maze
    g.mode = GM_ROAM;
    g.a.dir = -1;
    roamDecide(g);
  } else if (g.a.tx != DOOR_X) {
    g.a.dir = (g.a.tx < DOOR_X) ? 3 : 2;
  } else {
    g.a.dir = 0;
  }
}

void eatenDecide(Ghost &g) {
  if (g.a.tx == DOOR_X && g.a.ty == DOOR_Y) { g.a.dir = 1; return; }
  static const int8_t ORDER[4] = {0, 2, 1, 3};
  int best = -1, bd = 127;
  for (int k = 0; k < 4; k++) {
    int d = ORDER[k];
    int nx = wrapX(g.a.tx + DX[d]), ny = g.a.ty + DY[d];
    if (isWall(nx, ny)) continue;
    if (distDoor[ny][nx] < bd) { bd = distDoor[ny][nx]; best = d; }
  }
  g.a.dir = best;
}

void ghostArrive(Ghost &g) {
  if (g.mode == GM_EATEN && g.a.tx == DOOR_X && g.a.ty == HOUSE_Y) {   // back home: revive and leave again
    g.mode = GM_EXIT;
    g.fright = false;
  }
}

float ghostSpeed(const Ghost &g) {
  if (g.mode == GM_EATEN) return EYES_SPEED;
  if (g.mode == GM_EXIT) return EXIT_SPEED;
  float s = g.fright ? PAC_BASE * FRIGHT_SPEED : ghostBase();
  if (g.a.ty == TUNNEL_ROW && (g.a.tx <= 1 || g.a.tx >= COLS - 2)) s *= 0.5f;   // slow in the tunnel
  return s;
}

void updateGhost(Ghost &g, uint32_t dt) {
  if (g.mode == GM_HOUSE) return;
  float d = ghostSpeed(g) * dt / 1000.0f;
  for (int guard = 0; d > 0 && guard < 10; guard++) {
    if (g.a.p == 0) {
      if (g.mode == GM_ROAM) roamDecide(g);
      else if (g.mode == GM_EXIT) exitDecide(g);
      else eatenDecide(g);
      if (g.a.dir < 0) break;
    }
    float need = 1.0f - g.a.p;
    if (d < need) {
      g.a.p += d;
      d = 0;
    } else {
      d -= need;
      g.a.p = 0;
      g.a.tx = wrapX(g.a.tx + DX[g.a.dir]);
      g.a.ty = g.a.ty + DY[g.a.dir];
      ghostArrive(g);
    }
  }
}

void updateWaves(uint32_t dt) {
  if (frightT > 0 || WAVES[waveIdx] < 0) return;
  waveT -= (int32_t)dt;
  if (waveT > 0) return;
  waveIdx++;
  waveT = WAVES[waveIdx];
  chase = (waveIdx & 1) != 0;
  for (int i = 0; i < 4; i++) if (gh[i].mode == GM_ROAM) flipActor(gh[i].a);   // classic: everyone turns around
}

// ---------------- Collisions & flow ----------------

void actorPos(const Actor &a, float &x, float &y) {
  x = a.tx + ((a.dir >= 0) ? DX[a.dir] * a.p : 0.0f);
  y = a.ty + ((a.dir >= 0) ? DY[a.dir] * a.p : 0.0f);
}

void checkCollisions() {
  float px, py;
  actorPos(pac, px, py);
  bool ate = false;
  for (int i = 0; i < 4; i++) {
    Ghost &g = gh[i];
    if (g.mode != GM_ROAM) continue;
    float gx, gy;
    actorPos(g.a, gx, gy);
    float dx = fabsf(gx - px), dy = fabsf(gy - py);
    if (dx > COLS / 2.0f) dx = COLS - dx;
    if (dx * dx + dy * dy >= 0.36f) continue;
    if (g.fright) {                                                   // ghost gets eaten
      int pts = 200 << (chain < 3 ? chain : 3);
      chain++;
      addScore(pts);
      addPopup(gx, gy, pts, RGB(0, 255, 255));
      g.mode = GM_EATEN;
      g.fright = false;
      g.hide = true;
      ate = true;
      playSeq(SND_EATGHOST, 2, tNow);
    } else {                                                          // Pac-Man gets caught
      state = ST_DYING;
      dieT = 0;
      playSeq(SND_DEATH, 4, tNow);
      return;
    }
  }
  if (ate) {
    state = ST_EATGHOST;
    freezeT = 650;
  }
}

void afterDeath() {
  if (lives > 0) {
    lives--;
    resetActors();
    state = ST_READY;
    readyT = 1600;
  } else {
    gameOver();
  }
}

void updatePlay(uint32_t dt) {
  gClock += dt;
  updateWant(dt);
  updateWaves(dt);
  if (frightT > 0) {
    frightT -= (int32_t)dt;
    if (frightT <= 0) {
      frightT = 0;
      for (int i = 0; i < 4; i++) gh[i].fright = false;
    }
  }
  for (int i = 0; i < 4; i++)                                         // let the next ghost out
    if (gh[i].mode == GM_HOUSE && gClock >= gh[i].rel) { gh[i].mode = GM_EXIT; gh[i].a.dir = -1; }

  updatePac(dt);
  for (int i = 0; i < 4; i++) updateGhost(gh[i], dt);
  checkCollisions();
  if (state != ST_PLAY) return;

  // bonus fruit appears under the ghost house
  if (!fruit1 && dotsEaten >= 30) { fruit1 = true; fruitT = 9500; }
  if (!fruit2 && dotsEaten >= 70) { fruit2 = true; fruitT = 9500; }
  if (fruitT > 0) {
    fruitT -= (int32_t)dt;
    float px, py;
    actorPos(pac, px, py);
    float dx = px - 9.0f, dy = py - 9.0f;
    if (dx * dx + dy * dy < 0.4f) {
      int pts = FRUIT_PTS[lvlIdx(4)];
      addScore(pts);
      addPopup(9, 9, pts, RGB(255, 160, 60));
      fruitT = 0;
      playSeq(SND_FRUIT, 1, tNow);
    }
  }

  if (dotsLeft <= 0) {
    state = ST_CLEAR;
    clrT = 0;
    playSeq(SND_LEVELCLEAR, 3, tNow);
  }
}

void updateGame(uint32_t dt) {
  for (int i = 0; i < 3; i++) if (pops[i].t > 0) pops[i].t -= (int16_t)dt;
  switch (state) {
    case ST_READY:
      updateWant(dt);
      readyT -= (int32_t)dt;
      if (readyT <= 0) state = ST_PLAY;
      break;
    case ST_PLAY:
      updatePlay(dt);
      break;
    case ST_EATGHOST:
      freezeT -= (int32_t)dt;
      if (freezeT <= 0) {
        for (int i = 0; i < 4; i++) gh[i].hide = false;
        state = ST_PLAY;
      }
      break;
    case ST_DYING:
      dieT += (int32_t)dt;
      if (dieT >= DIE_MS) afterDeath();
      break;
    case ST_CLEAR:
      clrT += (int32_t)dt;
      if (clrT >= CLEAR_MS) {
        level++;
        initLevel();
        state = ST_READY;
        readyT = 2000;
      }
      break;
    default: break;
  }
}

void handleInput(uint32_t now) {
  bool anyEdge = false;
  for (int i = 0; i < 5; i++) if (edge[i]) anyEdge = true;

  switch (state) {
    case ST_TITLE:
      if (anyEdge && (now - titleAt) > 350) startGame();
      break;
    case ST_OVER:
      if (anyEdge && (now - overAt) > 1100) enterTitle();
      break;
    case ST_PAUSED:
      if (anyEdge) { state = pausedFrom; want = -1; }
      break;
    case ST_READY:
    case ST_PLAY:
      if (edge[B_SELECT]) { pausedFrom = state; state = ST_PAUSED; break; }
      for (int i = 0; i < 4; i++) if (edge[i]) { want = i; wantT = INPUT_BUFFER; }
      break;
    default: break;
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

// Pac-Man as a filled disc with a wedge cut out towards (ux,uy); a = half-angle of the mouth in radians.
void drawPac(float cx, float cy, float r, float ux, float uy, float a) {
  int x0 = (int)floorf(cx - r), x1 = (int)ceilf(cx + r);
  int y0 = (int)floorf(cy - r), y1 = (int)ceilf(cy + r);
  float r2 = r * r;
  for (int iy = y0; iy < y1; iy++) {
    for (int ix = x0; ix < x1; ix++) {
      float dx = ix + 0.5f - cx, dy = iy + 0.5f - cy;
      if (dx * dx + dy * dy > r2) continue;
      if (a > 0.001f) {
        float along = dx * ux + dy * uy;
        float perp = fabsf(-dx * uy + dy * ux);
        if (atan2f(perp, along) < a) continue;
      }
      spr.drawPixel(ix, iy, C_PAC);
    }
  }
}

// look: 0 = normal eyes, 1 = frightened face, 2 = eyes only (eaten)
void drawGhostSprite(int x, int y, int s, uint16_t col, int look, int dir, int foot, uint16_t face) {
  if (look != 2) {
    for (int r = 0; r < 8; r++) {
      uint8_t row = (r < 7) ? G_BODY[r] : G_FEET[foot & 1];
      for (int c = 0; c < 8; c++)
        if (row & (0x80 >> c)) spr.fillRect(x + c * s, y + r * s, s, s, col);
    }
  }
  if (look == 1) {
    spr.fillRect(x + 2 * s, y + 3 * s, s, s, face);
    spr.fillRect(x + 5 * s, y + 3 * s, s, s, face);
    for (int c = 1; c <= 6; c++) spr.fillRect(x + c * s, y + ((c & 1) ? 5 : 6) * s, s, s, face);
  } else {
    if (dir < 0) dir = 2;
    for (int e = 1; e <= 5; e += 4) {
      spr.fillRect(x + e * s, y + 2 * s, 2 * s, 3 * s, TFT_WHITE);
      int px = e + (dir == 3 ? 1 : 0);
      int py = 3 + (dir == 1 ? 1 : 0) - (dir == 0 ? 1 : 0);
      spr.fillRect(x + px * s, y + py * s, s, s, C_FRIGHT);
    }
  }
}

void drawGhostAt(const Ghost &g, float fx, float fy, uint32_t now) {
  int x = MX + (int)lroundf(fx * CELL), y = (int)lroundf(fy * CELL);
  int foot = (now / 110) & 1;
  int bob = 0;
  if (g.mode == GM_HOUSE) bob = (int)lroundf(sinf(now * 0.012f + g.id * 1.7f) * 1.5f);

  if (g.mode == GM_EATEN) {
    drawGhostSprite(x, y, 1, 0, 2, g.a.dir, 0, 0);
  } else if (g.fright) {
    bool flash = frightT < 1600 && (((now / 180) & 1) == 0);
    drawGhostSprite(x, y + bob, 1, flash ? TFT_WHITE : C_FRIGHT, 1, g.a.dir, foot,
                    flash ? RGB(255, 0, 0) : RGB(255, 184, 174));
  } else {
    drawGhostSprite(x, y + bob, 1, C_GHOST[g.id], 0, g.a.dir, foot, 0);
  }
}

void drawGhost(const Ghost &g, uint32_t now) {
  if (g.hide) return;
  float fx, fy;
  actorPos(g.a, fx, fy);
  drawGhostAt(g, fx, fy, now);
  if (fx < 0) drawGhostAt(g, fx + COLS, fy, now);                 // tunnel wrap: draw the other half too
  if (fx > COLS - 1) drawGhostAt(g, fx - COLS, fy, now);
}

void drawPacGame(uint32_t now) {
  float fx, fy;
  actorPos(pac, fx, fy);
  float ux = DX[pacFace], uy = DY[pacFace];
  float a;
  if (state == ST_DYING) {
    if (dieT < 600) a = 0.35f;
    else {
      float k = (dieT - 600) / 1300.0f;
      if (k > 1) k = 1;
      a = 0.35f + k * (3.14159f - 0.35f);
    }
    ux = 0; uy = -1;
    if (dieT >= 600) fx = pac.tx, fy = pac.ty;
  } else {
    float ph = fmodf(mouth, 2.0f);
    float tri = fabsf(ph - 1.0f);                                 // 0..1 triangle wave
    a = 0.08f + 0.62f * tri;
    if (pac.dir < 0 && state != ST_READY) a = 0.30f;
    if (state == ST_READY) a = 0.0f;                              // closed mouth while waiting
  }
  for (int copy = 0; copy < 3; copy++) {
    float cx = fx + (copy == 1 ? COLS : copy == 2 ? -COLS : 0);
    if (copy == 1 && fx > 0.0f) continue;
    if (copy == 2 && fx < COLS - 1.0f) continue;
    drawPac(MX + cx * CELL + 4.0f, fy * CELL + 4.0f, 3.9f, ux, uy, a);
  }
}

void drawMaze(uint32_t now) {
  uint16_t lc = C_WALL;
  if (state == ST_CLEAR) lc = (((clrT / 250) & 1) == 0) ? TFT_WHITE : C_WALL;
  for (int r = 0; r < ROWS; r++) {
    for (int c = 0; c < COLS; c++) {
      if (!wallT[r][c]) continue;
      int x = MX + c * CELL, y = r * CELL;
      spr.fillRect(x, y, CELL, CELL, C_FILL);
      bool up = r > 0 && !wallT[r - 1][c], dn = r < ROWS - 1 && !wallT[r + 1][c];
      bool lf = c > 0 && !wallT[r][c - 1], rt = c < COLS - 1 && !wallT[r][c + 1];
      if (up) spr.drawFastHLine(x, y, CELL, lc);
      if (dn) spr.drawFastHLine(x, y + CELL - 1, CELL, lc);
      if (lf) spr.drawFastVLine(x, y, CELL, lc);
      if (rt) spr.drawFastVLine(x + CELL - 1, y, CELL, lc);
      // inner corners: both neighbours are wall but the diagonal is open
      if (r > 0 && c > 0 && !wallT[r - 1][c - 1] && wallT[r - 1][c] && wallT[r][c - 1]) spr.drawPixel(x, y, lc);
      if (r > 0 && c < COLS - 1 && !wallT[r - 1][c + 1] && wallT[r - 1][c] && wallT[r][c + 1]) spr.drawPixel(x + CELL - 1, y, lc);
      if (r < ROWS - 1 && c > 0 && !wallT[r + 1][c - 1] && wallT[r + 1][c] && wallT[r][c - 1]) spr.drawPixel(x, y + CELL - 1, lc);
      if (r < ROWS - 1 && c < COLS - 1 && !wallT[r + 1][c + 1] && wallT[r + 1][c] && wallT[r][c + 1]) spr.drawPixel(x + CELL - 1, y + CELL - 1, lc);
    }
  }
  spr.fillRect(MX + DOOR_X * CELL, DOOR_Y * CELL + 3, CELL, 2, C_DOOR);
}

void drawDots(uint32_t now) {
  bool blink = ((now / 200) & 1) == 0;
  for (int r = 0; r < ROWS; r++) {
    for (int c = 0; c < COLS; c++) {
      uint8_t v = dots[r][c];
      if (!v) continue;
      int x = MX + c * CELL, y = r * CELL;
      if (v == 1) spr.fillRect(x + 3, y + 3, 2, 2, C_DOT);
      else if (blink || state == ST_PAUSED) spr.fillCircle(x + 4, y + 4, 3, C_DOT);
    }
  }
}

void drawFruit() {
  if (fruitT <= 0) return;
  if (fruitT < 2000 && ((fruitT / 150) & 1)) return;             // blinks before it disappears
  int x = MX + 9 * CELL, y = 9 * CELL;
  switch (lvlIdx(4)) {
    case 0:                                                       // cherries
      spr.drawLine(x + 2, y + 4, x + 5, y + 1, RGB(60, 200, 60));
      spr.drawLine(x + 5, y + 4, x + 5, y + 1, RGB(60, 200, 60));
      spr.fillCircle(x + 2, y + 5, 2, TFT_RED);
      spr.fillCircle(x + 5, y + 5, 2, TFT_RED);
      break;
    case 1:                                                       // strawberry
      spr.fillTriangle(x + 0, y + 2, x + 7, y + 2, x + 3, y + 7, TFT_RED);
      spr.drawFastHLine(x + 1, y + 1, 5, RGB(60, 200, 60));
      break;
    case 2:                                                       // orange
      spr.fillCircle(x + 4, y + 4, 3, RGB(255, 150, 20));
      spr.drawPixel(x + 4, y + 0, RGB(60, 200, 60));
      break;
    case 3:                                                       // apple
      spr.fillCircle(x + 4, y + 4, 3, TFT_RED);
      spr.drawFastVLine(x + 4, y, 2, RGB(60, 200, 60));
      break;
    default:                                                      // melon
      spr.fillCircle(x + 4, y + 4, 3, RGB(90, 200, 90));
      spr.drawFastHLine(x + 2, y + 4, 4, RGB(200, 255, 200));
      break;
  }
}

void drawPopups() {
  for (int i = 0; i < 3; i++) {
    if (pops[i].t <= 0) continue;
    int y = (int)pops[i].y - (900 - pops[i].t) / 90;
    shadowText(pops[i].s, (int)pops[i].x, y, 1, pops[i].col);
  }
}

void drawHud(uint32_t now) {
  char b[16];
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(TFT_WHITE);
  snprintf(b, sizeof(b), "%d", score);
  spr.drawString(b, 3, HUD_Y, 1);

  int hi = (score > best) ? score : best;
  snprintf(b, sizeof(b), "HI %d", hi);
  spr.setTextColor(TFT_YELLOW);
  spr.drawString(b, 46, HUD_Y, 1);

  snprintf(b, sizeof(b), "L%d", level + 1);
  spr.setTextColor(RGB(140, 200, 255));
  spr.drawString(b, 104, HUD_Y, 1);

  int n = (lives < 4) ? lives : 4;
  for (int i = 0; i < n; i++) drawPac(153.0f - i * 9, HUD_Y + 4.0f, 3.5f, -1, 0, 0.6f);
}

void drawBox(int x, int y, int w, int h, uint16_t edgeCol) {
  spr.fillRoundRect(x, y, w, h, 4, C_PANEL);
  spr.drawRoundRect(x, y, w, h, 4, edgeCol);
}

void drawPause() {
  drawBox(38, 44, 84, 34, TFT_WHITE);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_WHITE);
  spr.drawString("PAUSED", W / 2, 56, 2);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString("press a button", W / 2, 70, 1);
}

void drawGameOver(uint32_t now) {
  int32_t t = (int32_t)(now - overAt) - 300;
  if (t < 0) return;
  float p = fminf(1.0f, t / 320.0f);
  int y = 24 - (int)((1.0f - p) * (1.0f - p) * 100.0f);
  char buf[24];
  drawBox(26, y, 108, 68, TFT_WHITE);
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
  if (t > 700) {
    spr.setTextColor(blend(RGB(80, 80, 100), TFT_WHITE, 140 + (int)(115.0f * sinf(now * 0.008f))));
    spr.drawString("press a button", W / 2, y + 60, 1);
  }
}

void drawGame(uint32_t now) {
  drawMaze(now);
  if (state != ST_CLEAR || clrT < 300) drawDots(now);
  drawFruit();

  bool ghostsVisible = !(state == ST_CLEAR || (state == ST_DYING && dieT >= 600));
  bool pacVisible = (state != ST_EATGHOST) && !(state == ST_DYING && dieT >= 600 + 1300 + 100);
  if (pacVisible) drawPacGame(now);
  if (ghostsVisible) for (int i = 0; i < 4; i++) drawGhost(gh[i], now);

  spr.fillRect(0, 0, MX, MAZE_H, TFT_BLACK);                      // trim the tunnel wrap at the screen edges
  spr.fillRect(MX + MAZE_W, 0, W - MX - MAZE_W, MAZE_H, TFT_BLACK);

  drawPopups();
  drawHud(now);

  if (state == ST_READY) {
    int cx = MX + 9 * CELL + 4, cy = 9 * CELL + 4;
    spr.fillRect(cx - 22, cy - 6, 44, 12, TFT_BLACK);
    spr.setTextDatum(MC_DATUM);
    spr.setTextColor(C_PAC);
    spr.drawString("READY!", cx, cy, 1);
  }
  if (state == ST_PAUSED) drawPause();
  else if (state == ST_OVER) drawGameOver(now);
}

void drawTitle(uint32_t now) {
  int32_t t = (int32_t)(now - titleAt);
  char buf[16];

  spr.drawFastHLine(0, 3, W, C_WALL);
  spr.drawFastHLine(0, 6, W, C_WALL);
  spr.drawFastHLine(0, 121, W, C_WALL);
  spr.drawFastHLine(0, 124, W, C_WALL);

  // block-letter logo: each letter drops in and bounces
  const int LC = 3, LW = 5 * LC, LGAP = 3;
  const int LOGO_W = 7 * LW + 6 * LGAP;
  const int LX = (W - LOGO_W) / 2, LY = 12;
  for (int pass = 0; pass < 2; pass++) {                          // pass 0 = drop shadow, pass 1 = letters
    for (int i = 0; i < 7; i++) {
      int32_t lt = t - i * 130;
      if (lt < 0) continue;
      float p = fminf(1.0f, lt / 520.0f);
      int y0 = LY - (int)((1.0f - easeOutBounce(p)) * (LY + 7 * LC + 4));
      int x0 = LX + i * (LW + LGAP);
      const uint8_t* g = GL[LOGO[i]];
      for (int r = 0; r < 7; r++) {
        for (int c = 0; c < 5; c++) {
          if (!(g[r] & (0x10 >> c))) continue;
          int x = x0 + c * LC, y = y0 + r * LC;
          if (pass == 0) { spr.fillRect(x + 2, y + 2, LC, LC, C_SHADOW); continue; }
          spr.fillRect(x, y, LC, LC, RGB(205, 150, 0));
          spr.fillRect(x, y, LC - 1, LC - 1, RGB(255, 235, 30));
        }
      }
    }
  }

  // Pac-Man chases the ghosts, then they turn the tables
  if (t > 900) {
    int32_t c = (t - 900) % 14000;
    bool phaseB = c >= 7000;
    int32_t cc = phaseB ? c - 7000 : c;
    float pacx = phaseB ? (-100.0f + cc * 0.04f) : (170.0f - cc * 0.04f);
    int cy = 62;
    for (int x = 6; x < W; x += 12) spr.fillRect(x, cy - 1, 2, 2, C_DOT);
    float ph = fmodf(now * 0.012f, 2.0f);
    float a = 0.10f + 0.62f * fabsf(ph - 1.0f);
    drawPac(pacx + 8.0f, cy, 7.8f, phaseB ? 1.0f : -1.0f, 0.0f, a);
    int foot = (now / 130) & 1;
    for (int i = 0; i < 4; i++) {
      int gx = (int)(pacx + (i + 1) * 21.0f);
      if (gx < -16 || gx > W) continue;
      if (phaseB) drawGhostSprite(gx, cy - 8, 2, C_FRIGHT, 1, 3, foot, RGB(255, 184, 174));
      else        drawGhostSprite(gx, cy - 8, 2, C_GHOST[i], 0, 2, foot, 0);
    }
  }

  if (t > 1300) {
    int a = 140 + (int)(115.0f * sinf(t * 0.006f));              // pulsing prompt
    shadowText("PRESS ANY BUTTON", W / 2, 92, 2, blend(RGB(90, 90, 120), TFT_WHITE, a));
    snprintf(buf, sizeof(buf), "BEST %d", best);
    shadowText(buf, W / 2, 111, 2, TFT_YELLOW);
  }
}

void draw(uint32_t now) {
  spr.fillSprite(TFT_BLACK);
  if (state == ST_TITLE) drawTitle(now);
  else drawGame(now);
  spr.pushSprite(0, 0);
}

// ---------------- Arduino entry points ----------------

void setup() {
  exitChordAtBoot();
  Serial.begin(115200);
  delay(200);
  Serial.println("pacman boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  soundInit();
  for (int i = 0; i < 5; i++) pinMode(BTN_PINS[i], INPUT_PULLUP);
  delay(5);
  for (int i = 0; i < 5; i++) {         // start from the real button state so a held button isn't a "press"
    bool raw = (digitalRead(BTN_PINS[i]) == LOW);
    down[i] = rawPrev[i] = raw;
    edge[i] = false;
    rawChange[i] = 0;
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

  prefs.begin("pacman", false);
  best = (int)prefs.getUInt("best", 0);

  randomSeed(esp_random());
  buildMaze();
  fillDots();
  resetActors();
  tNow = millis();
  lastFrame = tNow;
  enterTitle();
}

void loop() {
  exitChordCheck();
  tNow = millis();
  readButtons(tNow);
  if (edge[B_DOWN]) soundMuteTap(tNow);
  handleInput(tNow);

  bool sirenWant = (state == ST_PLAY) && frightT <= 0 && dotsLeft > 0;
  soundUpdate(tNow, sirenWant);

  if (tNow - lastFrame >= FRAME_MS) {
    uint32_t dt = tNow - lastFrame;
    if (dt > 50) dt = 50;
    lastFrame = tNow;
    updateGame(dt);
    draw(tNow);
  }
}
