// Snake for ESP32 + 1.8" ST7735 TFT (160x128 landscape)
// Board: ESP32 Dev Module | Uses the same User_Setup.h as the SD/button tests
//
// Controls: UP / DOWN / LEFT / RIGHT steer the snake.
//           SELECT pauses and resumes. Any button starts the game.
// The high score is saved in the ESP32's flash and survives power-off.
//
// What's new in this version:
//   * Pixel-smooth snake movement (the body glides between grid cells instead of jumping)
//   * Rounded, shaded body with tapered tail, spots, blinking tongue and eyes that look ahead
//   * Apple pops in, bobs, and bursts into particles with a "+1" when eaten
//   * A swallow bulge travels down the body after eating
//   * Crash animation: flash, screen shake, X eyes, sliding game-over card with score count-up
//   * Animated intro card on boot (card drops in, letters bounce in, snake eats an apple)
//
// Wiring (unchanged):
//   TFT: SCK=D18 MOSI=D23 CS=D5 DC=D21 RST=D22 LED=D13
//   Buttons (to GND, internal pull-ups): UP=D32 DOWN=D33 LEFT=D25 RIGHT=D26 SELECT=D27
//   Buzzer (passive piezo): D16
//
// Sound: off by default. Triple-press DOWN quickly to mute/unmute (works on any screen).

#include <TFT_eSPI.h>
          #include "launcher_exit.h"   // hold UP+DOWN+SELECT to return to the loader
#include "sound.h"                     // buzzer SFX + triple-press-DOWN mute toggle
#include <Preferences.h>

#define BL_PIN 13
#define BL_ALWAYS_ON false   // true = ignore BL_PIN (wire LED to 3V3 instead)
#define SD_CS  4             // kept high so the SD card stays quiet on the shared bus

// Order matters: UP, DOWN, LEFT, RIGHT, SELECT
const uint8_t BTN_PINS[5] = {32, 33, 25, 26, 27};
#define B_UP     (1 << 0)
#define B_DOWN   (1 << 1)
#define B_LEFT   (1 << 2)
#define B_RIGHT  (1 << 3)
#define B_SELECT (1 << 4)

// ---------------- Game tuning (change these to taste) ----------------
const bool WRAP_WALLS = false;   // true = snake wraps around the edges instead of dying
const int  START_MS   = 150;     // time between snake steps at the start (bigger = slower)
const int  MIN_MS     = 60;      // fastest the snake will ever go
const int  SPEEDUP_MS = 3;       // how much faster it gets per apple eaten
const int  INTRO_MS   = 3900;    // length of the intro card animation (any button skips it)

// ---------------- Screen layout ----------------
const int W = 160, H = 128;
const int CELL = 8;
const int COLS = 20, ROWS = 14;
const int TOP = 16;              // height of the score bar
const int MAXLEN = COLS * ROWS;
const uint32_t FRAME_MS = 16;    // draw as fast as the display allows (~50-60 fps)

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
const uint16_t C_BG_A   = RGB(170, 215, 81);
const uint16_t C_BG_B   = RGB(162, 209, 73);
const uint16_t C_HUD    = RGB(74, 117, 44);
const uint16_t C_WALL   = RGB(60, 95, 35);
const uint16_t C_SNAKE2 = RGB(90, 140, 245);   // body colour near the head
const uint16_t C_TAIL   = RGB(40, 72, 180);    // body colour near the tail
const uint16_t C_HEAD   = RGB(50, 90, 210);
const uint16_t C_PANEL  = RGB(40, 40, 55);
const uint16_t C_SHADOW = RGB(128, 176, 62);   // soft drop shadow on the grass
const uint16_t C_CARD   = RGB(26, 50, 30);

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr = TFT_eSprite(&tft);   // off-screen buffer = no flicker
Preferences prefs;

enum State { INTRO, TITLE, PLAYING, PAUSED, DEAD };
State state = INTRO;

uint8_t sx[MAXLEN], sy[MAXLEN];   // snake cells, index 0 = head
uint8_t ox[MAXLEN], oy[MAXLEN];   // where each cell was one step ago (for smooth movement)
int16_t vx[MAXLEN], vy[MAXLEN];   // on-screen pixel positions used for drawing
int vn = 0;
int len = 3;
int8_t dirX = 1, dirY = 0;
int8_t qdx[2], qdy[2];            // queued turns (lets you tap two turns quickly)
int qn = 0;
uint8_t foodX = 0, foodY = 0;
int score = 0, best = 0;
bool newBest = false;
uint32_t lastStep = 0, lastFrame = 0, deadAt = 0, pausedAt = 0;
uint32_t introStart = 0, titleStart = 0;
uint32_t lastEdge[5] = {0, 0, 0, 0, 0};
bool prevDown[5] = {false, false, false, false, false};

// eating effects
uint32_t stepCount = 0, eatStep = 0;
bool     bulgeOn = false;
uint32_t foodAt = 0;              // when the current apple pops into view
uint8_t  eatX = 0, eatY = 0;      // the apple that was just eaten
uint32_t burstAt = 0;
bool     burstOn = false;
uint32_t scoreFlashAt = 0;

// ---------------- Small helpers ----------------

float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

float easeOutCubic(float p) { p = 1.0f - p; return 1.0f - p * p * p; }

float easeOutBack(float p) {
  const float c1 = 1.70158f, c3 = c1 + 1.0f;
  float q = p - 1.0f;
  return 1.0f + c3 * q * q * q + c1 * q * q;
}

float easeOutBounce(float x) {
  const float n1 = 7.5625f, d1 = 2.75f;
  if (x < 1.0f / d1)        return n1 * x * x;
  else if (x < 2.0f / d1)   { x -= 1.5f / d1;   return n1 * x * x + 0.75f; }
  else if (x < 2.5f / d1)   { x -= 2.25f / d1;  return n1 * x * x + 0.9375f; }
  else                      { x -= 2.625f / d1; return n1 * x * x + 0.984375f; }
}

uint16_t blend565(uint16_t a, uint16_t b, uint8_t al) {   // al: 0 = a, 255 = b
  uint32_t r1 = (a >> 11) & 31, g1 = (a >> 5) & 63, b1 = a & 31;
  uint32_t r2 = (b >> 11) & 31, g2 = (b >> 5) & 63, b2 = b & 31;
  uint32_t r = (r1 * (255 - al) + r2 * al) / 255;
  uint32_t g = (g1 * (255 - al) + g2 * al) / 255;
  uint32_t bl = (b1 * (255 - al) + b2 * al) / 255;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

uint8_t ramp(int32_t t, int32_t start, int32_t dur) {     // 0..255 fade-in
  if (t <= start) return 0;
  if (t >= start + dur) return 255;
  return (uint8_t)(((t - start) * 255) / dur);
}

// ---------------- Input ----------------

uint8_t pollButtons() {   // bitmask of buttons that were just pressed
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

void queueDir(int8_t ddx, int8_t ddy) {
  int8_t ldx = qn ? qdx[qn - 1] : dirX;
  int8_t ldy = qn ? qdy[qn - 1] : dirY;
  if (ddx == ldx && ddy == ldy) return;      // already going that way
  if (ddx == -ldx && ddy == -ldy) return;    // no 180-degree turns
  if (qn < 2) {
    qdx[qn] = ddx;
    qdy[qn] = ddy;
    qn++;
  }
}

// ---------------- Game logic ----------------

uint32_t stepInterval() {
  int v = START_MS - score * SPEEDUP_MS;
  return (v < MIN_MS) ? MIN_MS : v;
}

void die() {
  state = DEAD;
  deadAt = millis();
  if (score > best) {
    best = score;
    newBest = true;
    prefs.putUInt("best", (uint32_t)best);
  }
  sndPlaySeq(SND_DIE, SND_DIE_LEN);
}

void placeFood() {
  if (len >= MAXLEN) { die(); return; }      // board is full: you win (ends the game)
  while (true) {
    foodX = random(0, COLS);
    foodY = random(0, ROWS);
    bool onSnake = false;
    for (int i = 0; i < len; i++) {
      if (sx[i] == foodX && sy[i] == foodY) { onSnake = true; break; }
    }
    if (!onSnake) break;
  }
  foodAt = millis();
}

void startGame() {
  len = 3;
  sx[0] = COLS / 2;     sy[0] = ROWS / 2;
  sx[1] = COLS / 2 - 1; sy[1] = ROWS / 2;
  sx[2] = COLS / 2 - 2; sy[2] = ROWS / 2;
  memcpy(ox, sx, len);
  memcpy(oy, sy, len);
  dirX = 1; dirY = 0;
  qn = 0;
  score = 0;
  newBest = false;
  bulgeOn = false;
  burstOn = false;
  stepCount = 0;
  placeFood();
  state = PLAYING;
  lastStep = millis();
  sndPlaySeq(SND_START, SND_START_LEN);
}

void stepSnake() {
  if (qn > 0) {                               // apply the next queued turn
    dirX = qdx[0];
    dirY = qdy[0];
    qdx[0] = qdx[1];
    qdy[0] = qdy[1];
    qn--;
  }

  int nx = sx[0] + dirX;
  int ny = sy[0] + dirY;
  if (WRAP_WALLS) {
    nx = (nx + COLS) % COLS;
    ny = (ny + ROWS) % ROWS;
  } else if (nx < 0 || nx >= COLS || ny < 0 || ny >= ROWS) {
    die();
    return;
  }

  bool eat = (nx == foodX && ny == foodY);
  int checkLen = eat ? len : len - 1;         // the tail moves away unless we grow
  for (int i = 0; i < checkLen; i++) {
    if (sx[i] == nx && sy[i] == ny) { die(); return; }
  }

  memcpy(ox, sx, len);                        // remember old positions for smooth drawing
  memcpy(oy, sy, len);

  bool grew = false;
  if (eat && len < MAXLEN) { len++; grew = true; }
  for (int i = len - 1; i > 0; i--) {
    sx[i] = sx[i - 1];
    sy[i] = sy[i - 1];
  }
  sx[0] = nx;
  sy[0] = ny;
  if (grew) { ox[len - 1] = sx[len - 1]; oy[len - 1] = sy[len - 1]; }   // new tail starts in place
  stepCount++;

  if (eat) {
    eatX = foodX; eatY = foodY;
    burstAt = millis() + (stepInterval() * 9) / 10;   // burst when the head visually arrives
    burstOn = true;
    eatStep = stepCount;
    bulgeOn = true;
    scoreFlashAt = millis();
    score++;
    placeFood();
    foodAt = burstAt;                                  // next apple pops in after the burst
    sndPlaySeq(SND_EAT, SND_EAT_LEN);
  }
}

void handleInput(uint8_t p) {
  if (!p) return;
  if (p & B_DOWN) sndNoteDownPress();   // track for the triple-press mute/unmute chord
  switch (state) {
    case INTRO:
      state = TITLE;
      titleStart = millis();
      break;
    case TITLE:
      startGame();
      break;
    case PLAYING:
      if (p & B_UP)    queueDir(0, -1);
      if (p & B_DOWN)  queueDir(0, 1);
      if (p & B_LEFT)  queueDir(-1, 0);
      if (p & B_RIGHT) queueDir(1, 0);
      if (p & B_SELECT) { state = PAUSED; pausedAt = millis(); sndPlaySeq(SND_CLICK, SND_CLICK_LEN); }
      break;
    case PAUSED:
      if (p & B_SELECT) {
        lastStep += millis() - pausedAt;        // don't lose or gain progress while paused
        state = PLAYING;
        sndPlaySeq(SND_CLICK, SND_CLICK_LEN);
      }
      break;
    case DEAD:
      if (millis() - deadAt > 1100) { state = TITLE; titleStart = millis(); }
      break;
  }
}

// ---------------- Drawing helpers ----------------

void fadeText(const char* s, int x, int y, int font, uint16_t color, uint8_t a, uint16_t bg) {
  if (!a) return;
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(blend565(bg, TFT_BLACK, a));
  spr.drawString(s, x + 1, y + 1, font);
  spr.setTextColor(blend565(bg, color, a));
  spr.drawString(s, x, y, font);
}

void shadowText(const char* s, int x, int y, int font, uint16_t color = TFT_WHITE) {
  fadeText(s, x, y, font, color, 255, C_BG_A);
}

void drawBg(bool full) {
  for (int cy = 0; cy < ROWS + (full ? 2 : 0); cy++) {
    int y = (full ? 0 : TOP) + cy * CELL;
    if (y >= H) break;
    for (int cx = 0; cx < COLS; cx++) {
      spr.fillRect(cx * CELL, y, CELL, CELL, ((cx + cy) & 1) ? C_BG_A : C_BG_B);
    }
  }
}

// Straight "tube" between two points: rectangle if axis-aligned, chain of circles if diagonal.
void drawLink(int x0, int y0, int x1, int y1, int r, uint16_t c) {
  int dx = x1 - x0, dy = y1 - y0;
  if (dx == 0 && dy == 0) return;
  if (dx == 0) {
    spr.fillRect(x0 - r, (y0 < y1 ? y0 : y1), 2 * r + 1, abs(dy) + 1, c);
  } else if (dy == 0) {
    spr.fillRect((x0 < x1 ? x0 : x1), y0 - r, abs(dx) + 1, 2 * r + 1, c);
  } else {
    int m = (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);
    int steps = m / 2 + 1;
    for (int k = 1; k < steps; k++) spr.fillCircle(x0 + dx * k / steps, y0 + dy * k / steps, r, c);
  }
}

int bodyR(int i, int n) { return (i == n - 1 && n > 4) ? 2 : 3; }   // tapered tail tip

// Draws the snake from the pixel positions in vx[]/vy[] (index 0 = head).
// dx,dy = facing direction, bulgeF = swallow bulge position along the body (-1 = none).
void renderSnake(int n, int dx, int dy, float bulgeF, uint8_t flash, bool dead, bool tongue) {
  if (n < 1) return;

  // soft shadow first
  for (int i = n - 1; i >= 1; i--) {
    int r = bodyR(i, n);
    drawLink(vx[i] + 1, vy[i] + 2, vx[i - 1] + 1, vy[i - 1] + 2, r, C_SHADOW);
    spr.fillCircle(vx[i] + 1, vy[i] + 2, r, C_SHADOW);
  }
  spr.fillCircle(vx[0] + 1, vy[0] + 2, 4, C_SHADOW);

  // body, tail to head, with a colour gradient and darker spots
  for (int i = n - 1; i >= 1; i--) {
    int r = bodyR(i, n);
    uint16_t c = blend565(C_SNAKE2, C_TAIL, (uint8_t)((i * 200) / n));
    if (flash) c = blend565(c, TFT_RED, flash);
    drawLink(vx[i], vy[i], vx[i - 1], vy[i - 1], r, c);
    spr.fillCircle(vx[i], vy[i], r, c);
    if (!flash && (i % 3) == 2 && i < n - 1) {
      spr.fillCircle(vx[i], vy[i], 1, blend565(c, TFT_BLACK, 70));
    }
  }

  // swallow bulge sliding down the body
  if (bulgeF >= 0 && bulgeF < n - 1) {
    int k = (int)bulgeF;
    float f = bulgeF - k;
    int bx = vx[k] + (int)((vx[k + 1] - vx[k]) * f);
    int by = vy[k] + (int)((vy[k + 1] - vy[k]) * f);
    uint16_t c = blend565(C_SNAKE2, C_TAIL, (uint8_t)((k * 200) / n));
    if (flash) c = blend565(c, TFT_RED, flash);
    spr.fillCircle(bx, by, 4, c);
    spr.drawPixel(bx - 1, by - 2, blend565(c, TFT_WHITE, 120));
  }

  // head
  int hx = vx[0], hy = vy[0];
  if (tongue) {
    int tx = hx + dx * 8, ty = hy + dy * 8;
    spr.drawLine(hx + dx * 4, hy + dy * 4, tx, ty, TFT_RED);
    spr.drawPixel(tx - dy, ty + dx, TFT_RED);
    spr.drawPixel(tx + dy, ty - dx, TFT_RED);
  }
  uint16_t hc = flash ? blend565(C_HEAD, TFT_RED, flash) : C_HEAD;
  spr.fillCircle(hx, hy, 4, hc);
  spr.drawPixel(hx - 2, hy - 2, blend565(hc, TFT_WHITE, 110));

  for (int s = -1; s <= 1; s += 2) {          // two eyes, looking where the snake is going
    int ex = hx + dx - dy * s * 3;
    int ey = hy + dy + dx * s * 3;
    spr.fillCircle(ex, ey, 1, TFT_WHITE);
    if (dead) {
      spr.drawLine(ex - 1, ey - 1, ex + 1, ey + 1, TFT_BLACK);
      spr.drawLine(ex - 1, ey + 1, ex + 1, ey - 1, TFT_BLACK);
    } else {
      spr.drawPixel(ex + dx, ey + dy, TFT_BLACK);
    }
  }
}

void drawApple(int cx, int cy, float scale, int bob) {
  if (scale <= 0.05f) return;
  int r = (int)(3.0f * scale + 0.5f);
  if (r < 1) r = 1;
  spr.drawFastHLine(cx - 2, cy + 5, 5, C_SHADOW);
  spr.drawFastHLine(cx - 1, cy + 6, 3, C_SHADOW);
  spr.fillCircle(cx, cy + 1 + bob, r, RGB(215, 30, 30));
  if (r >= 3) {
    spr.drawPixel(cx - 1, cy + bob, RGB(255, 170, 170));
    spr.drawFastVLine(cx, cy - 3 + bob, 2, RGB(110, 70, 20));
    spr.fillRect(cx + 1, cy - 3 + bob, 2, 1, RGB(40, 150, 40));
  }
}

int appleBob(uint32_t now) { return (int)floorf(sinf(now / 230.0f) + 0.5f); }

void drawBurst(int x, int y, int32_t age) {
  if (age < 0 || age > 500) return;
  float t = age / 1000.0f;
  for (int k = 0; k < 10; k++) {
    float a = k * 0.628f + 0.3f;
    float sp = 45.0f + (k % 3) * 22.0f;
    float px = x + cosf(a) * sp * t;
    float py = y + sinf(a) * sp * t + 90.0f * t * t;
    uint16_t col = (k % 3 == 0) ? TFT_WHITE : ((k & 1) ? TFT_RED : TFT_YELLOW);
    if (age < 250)      spr.fillCircle((int)px, (int)py, 2, col);
    else if (age < 400) spr.fillCircle((int)px, (int)py, 1, col);
    else                spr.drawPixel((int)px, (int)py, col);
  }
}

// ---------------- Game drawing ----------------

float progress() {   // how far the snake is between its last step and its next one (0..1)
  if (state == DEAD) return 1.0f;
  uint32_t ref = (state == PAUSED) ? pausedAt : millis();
  int32_t d = (int32_t)(ref - lastStep);
  return clamp01((float)d / (float)stepInterval());
}

void buildVisual(float t) {
  vn = len;
  for (int i = 0; i < len; i++) {
    int ax = ox[i], ay = oy[i], bx = sx[i], by = sy[i];
    if (abs(bx - ax) > 1 || abs(by - ay) > 1) { ax = bx; ay = by; }   // wrapped: snap
    vx[i] = (int16_t)((ax + (bx - ax) * t) * CELL + CELL / 2 + 0.5f);
    vy[i] = (int16_t)(TOP + (ay + (by - ay) * t) * CELL + CELL / 2 + 0.5f);
  }
}

void drawHud(uint32_t now) {
  char buf[16];
  spr.fillRect(0, 0, W, TOP, C_HUD);
  spr.setTextColor((now - scoreFlashAt) < 260 ? TFT_YELLOW : TFT_WHITE);
  spr.setTextDatum(ML_DATUM);
  snprintf(buf, sizeof(buf), "Score %d", score);
  spr.drawString(buf, 4, 8, 2);
  spr.setTextColor(TFT_WHITE);
  spr.setTextDatum(MR_DATUM);
  snprintf(buf, sizeof(buf), "Best %d", score > best ? score : best);
  spr.drawString(buf, W - 4, 8, 2);
}

void drawGameOver(uint32_t now) {
  int32_t age = (int32_t)(now - deadAt);
  if (age < 550) return;
  float e = easeOutBack(clamp01((age - 550) / 350.0f));
  int py = (int)(132 + (34 - 132) * e);      // slides up from below the screen
  char buf[24];
  spr.fillRoundRect(26, py, 108, 70, 6, C_PANEL);
  spr.drawRoundRect(26, py, 108, 70, 6, TFT_WHITE);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_RED);
  spr.drawString("GAME OVER", W / 2, py + 11, 2);

  int shown = (int)(score * clamp01((age - 700) / 500.0f) + 0.5f);   // score counts up
  spr.setTextColor(TFT_WHITE);
  snprintf(buf, sizeof(buf), "Score: %d", shown);
  spr.drawString(buf, W / 2, py + 28, 2);

  if (newBest && age > 1200 && ((age / 250) & 1) == 0) {
    spr.setTextColor(TFT_YELLOW);
    spr.drawString("NEW BEST!", W / 2, py + 45, 2);
  } else if (!newBest || age <= 1200) {
    snprintf(buf, sizeof(buf), "Best: %d", best);
    spr.setTextColor(TFT_LIGHTGREY);
    spr.drawString(buf, W / 2, py + 45, 2);
  }
  if (age > 1100) {
    spr.setTextColor(TFT_LIGHTGREY);
    spr.drawString("press a button", W / 2, py + 61, 1);
  }
}

void drawGame(uint32_t now) {
  drawBg(false);
  if (!WRAP_WALLS) spr.drawRect(0, TOP, W, H - TOP, C_WALL);

  // apple (or the one just eaten, until the head reaches it)
  if (burstOn && now < burstAt) {
    drawApple(eatX * CELL + 4, TOP + eatY * CELL + 4, 1.0f, 0);
  }
  if (now >= foodAt) {
    float p = clamp01((now - foodAt) / 300.0f);
    drawApple(foodX * CELL + 4, TOP + foodY * CELL + 4, easeOutBack(p), appleBob(now));
  }

  // snake
  float t = progress();
  buildVisual(t);
  float bF = -1;
  if (bulgeOn) {
    bF = (float)((int32_t)(stepCount - eatStep)) - 1.0f + t;
    if (bF >= len - 1) bulgeOn = false;
  }
  uint8_t flash = 0;
  if (state == DEAD) {
    uint32_t age = now - deadAt;
    if (age < 600 && ((age / 100) & 1) == 0) flash = 170;
  }
  bool tongue = (state == PLAYING) && ((now % 1600) < 220);
  renderSnake(vn, dirX, dirY, bF, flash, state == DEAD, tongue);

  // eat effects
  if (burstOn) {
    int bx = eatX * CELL + 4, by = TOP + eatY * CELL + 4;
    int32_t age = (int32_t)(now - burstAt);
    drawBurst(bx, by, age);
    if (age >= 0 && age < 700) {
      int yy = by - 6 - (int)(10.0f * easeOutCubic(age / 700.0f));
      uint8_t a = (age > 400) ? (uint8_t)((700 - age) * 255 / 300) : 255;
      fadeText("+1", bx, yy, 2, TFT_YELLOW, a, C_BG_A);
    } else if (age >= 700) {
      burstOn = false;
    }
  }

  drawHud(now);

  if (state == PAUSED) {
    spr.fillRoundRect(20, 36, 120, 58, 6, C_PANEL);
    spr.drawRoundRect(20, 36, 120, 58, 6, TFT_WHITE);
    fadeText("PAUSED", W / 2, 56, 4, TFT_WHITE, 255, C_PANEL);
    uint8_t a = (uint8_t)(170 + 85 * sinf(now / 250.0f));
    fadeText("SELECT to resume", W / 2, 82, 1, TFT_LIGHTGREY, a, C_PANEL);
  } else if (state == DEAD) {
    drawGameOver(now);
  }
}

// ---------------- Intro card / title screen ----------------
// One scene serves both: during the intro the card drops in, the letters bounce in and the
// snake crawls across and eats an apple. On the title screen everything is already in place
// and the snake keeps crawling in a loop.

const int32_t EAT_T   = 1900;     // when (in snake time) the head reaches the apple
const int32_t CRAWL_MS = 3200;    // how long the snake takes to cross the screen
const int32_t LOOP_MS  = 4000;    // title screen animation loop length
const int APPLE_X = 138;

float pathY(float x) { return 114.0f + 3.0f * sinf(x * 0.13f + 1.0f); }

void drawScene(int32_t cardT, int32_t snakeT, int32_t appleT, uint32_t now) {
  drawBg(true);

  // --- card drops in with a little overshoot ---
  float pc = clamp01(cardT / 600.0f);
  int off = (int)(-(1.0f - easeOutBack(pc)) * 90.0f);
  const int cx = 18, cw = 124, ch = 80;
  int cy = 4 + off;
  spr.fillRoundRect(cx + 3, cy + 4, cw, ch, 8, C_SHADOW);
  spr.fillRoundRect(cx, cy, cw, ch, 8, C_CARD);
  spr.drawRoundRect(cx, cy, cw, ch, 8, RGB(140, 200, 80));
  spr.drawRoundRect(cx + 2, cy + 2, cw - 4, ch - 4, 6, RGB(48, 88, 42));

  // --- "SNAKE" letters bounce in one by one ---
  const char* T = "SNAKE";
  int wc[5], total = 0;
  for (int i = 0; i < 5; i++) {
    char b[2] = {T[i], 0};
    wc[i] = spr.textWidth(b, 4);
    total += wc[i] + 2;
  }
  total -= 2;
  int lx = W / 2 - total / 2;
  spr.setTextDatum(ML_DATUM);
  for (int i = 0; i < 5; i++) {
    int32_t st = 450 + i * 90;
    if (cardT >= st) {
      float p = clamp01((cardT - st) / 380.0f);
      int dyy = (int)(-(1.0f - easeOutBounce(p)) * 30.0f);
      char b[2] = {T[i], 0};
      int ly = cy + 20 + dyy;
      spr.setTextColor(TFT_BLACK);
      spr.drawString(b, lx + 1, ly + 1, 4);
      spr.setTextColor(RGB(190, 235, 90));
      spr.drawString(b, lx, ly, 4);
    }
    lx += wc[i] + 2;
  }

  // --- underline grows, then the smaller texts fade in ---
  int rl = (int)(90 * (ramp(cardT, 900, 500) / 255.0f));
  if (rl > 0) spr.drawFastHLine(W / 2 - rl / 2, cy + 37, rl, RGB(90, 140, 50));
  fadeText("ESP32 EDITION", W / 2, cy + 46, 1, RGB(190, 225, 150), ramp(cardT, 1300, 400), C_CARD);
  char buf[24];
  if (best > 0) {
    snprintf(buf, sizeof(buf), "Best: %d", best);
    fadeText(buf, W / 2, cy + 60, 2, TFT_YELLOW, ramp(cardT, 1700, 400), C_CARD);
  } else {
    fadeText("Eat. Grow. Repeat.", W / 2, cy + 60, 1, TFT_WHITE, ramp(cardT, 1700, 400), C_CARD);
  }
  fadeText("SELECT = pause", W / 2, cy + 73, 1, RGB(120, 160, 100), ramp(cardT, 2000, 400), C_CARD);

  // --- apple + crawling snake along the bottom ---
  int ay = (int)pathY((float)APPLE_X);
  if (appleT >= 0 && snakeT < EAT_T) {
    drawApple(APPLE_X, ay, easeOutBack(clamp01(appleT / 300.0f)), appleBob(now));
  }
  if (snakeT >= EAT_T) drawBurst(APPLE_X, ay, snakeT - EAT_T);

  if (snakeT >= 0 && snakeT < CRAWL_MS) {
    const int N = 14;
    float headX = -8.0f + snakeT * 0.0767f;
    vn = N;
    for (int i = 0; i < N; i++) {
      float x = headX - 5.0f * i;
      vx[i] = (int16_t)x;
      vy[i] = (int16_t)(pathY(x) + 0.5f);
    }
    float bF = (snakeT > EAT_T) ? (snakeT - EAT_T) / 65.0f : -1.0f;   // apple travels down the body
    renderSnake(N, 1, 0, bF, 0, false, (now % 1600) < 220);
  }

  // --- pulsing prompt ---
  uint8_t pulse = (uint8_t)(170 + 85 * sinf(now / 260.0f));
  uint8_t a = (uint8_t)(((uint32_t)pulse * ramp(cardT, 2300, 300)) / 255);
  fadeText("Press any button", W / 2, 95, 2, TFT_WHITE, a, C_BG_A);
}

void draw() {
  uint32_t now = millis();
  int shx = 0, shy = 0;

  if (state == INTRO) {
    int32_t t = (int32_t)(now - introStart);
    drawScene(t, t - 700, t - 500, now);
  } else if (state == TITLE) {
    int32_t st = (int32_t)((now - titleStart) % LOOP_MS);
    drawScene(99999, st, st, now);
  } else {
    drawGame(now);
    if (state == DEAD) {                      // screen shake right after the crash
      int32_t age = (int32_t)(now - deadAt);
      if (age < 450) {
        int amp = 3 - (age * 3) / 450;
        if (amp > 0) { shx = (int)random(-amp, amp + 1); shy = (int)random(-amp, amp + 1); }
      }
    }
  }
  spr.pushSprite(shx, shy);
}

// ---------------- Arduino entry points ----------------

void setup() {
  exitChordAtBoot();
  Serial.begin(115200);
  delay(200);
  Serial.println("snake boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  for (int i = 0; i < 5; i++) pinMode(BTN_PINS[i], INPUT_PULLUP);
  sndInit();   // buzzer stays silent until unmuted (triple-press DOWN)

  tft.init();
  tft.setRotation(3);
  tft.fillScreen(TFT_BLACK);

  spr.setColorDepth(16);
  if (!spr.createSprite(W, H)) {
    tft.setTextColor(TFT_RED, TFT_BLACK);
    tft.drawString("Not enough RAM", 4, 4, 2);
    while (true) delay(1000);
  }

  prefs.begin("snake", false);
  best = (int)prefs.getUInt("best", 0);

  randomSeed(esp_random());
  state = INTRO;
  introStart = millis();
  lastFrame = millis();
}

void loop() {
  exitChordCheck();
  handleInput(pollButtons());                 // poll every loop so no press is missed
  sndUpdate();                                 // advance any playing SFX note-by-note

  uint32_t now = millis();

  if (state == INTRO && (now - introStart) >= (uint32_t)INTRO_MS) {
    state = TITLE;
    titleStart = now - (INTRO_MS - 700);      // keeps the snake animation continuous
  }

  if (state == PLAYING) {
    uint32_t iv = stepInterval();
    if ((now - lastStep) >= iv) {
      lastStep += iv;                         // fixed cadence = even, jitter-free movement
      if ((now - lastStep) >= iv) lastStep = now;   // fell far behind: resync
      stepSnake();
    }
  }

  if (now - lastFrame >= FRAME_MS) {
    lastFrame = now;
    draw();
  }
}
