// Moto Racer v2 for ESP32 + 1.8" ST7735 TFT (160x128 landscape)
// Board: ESP32 Dev Module | Same wiring/User_Setup.h as dino.ino and the other games in this loader.
//
// v2: pseudo-3D "behind the bike" view. The road runs off to a horizon, bends left and
// right, traffic and trees scale with distance, and mountains drift behind you.
//
// Controls: LEFT / RIGHT = steer (the bends push you towards the outside, lean into them)
//           UP           = boost (hold)   - also starts / restarts the game
//           DOWN         = brake (hold)
//           SELECT       = pause / resume - also starts / restarts the game
//           UP+DOWN+SELECT (hold 1.5 s) = back to the loader
// Riding on the grass slows you right down (but it doesn't crash you).
// The high score is saved in the ESP32's flash and survives power-off.
//
// Difficulty ramps with your score: the bike's cruise speed climbs, the road starts to
// bend, traffic gets denser, and slow trucks show up after 150 points.
//
// Wiring (same as dino.ino):
//   TFT: SCK=D18 MOSI=D23 CS=D5 DC=D21 RST=D22 LED=D13
//   Buttons (to GND, internal pull-ups): UP=D32 DOWN=D33 LEFT=D25 RIGHT=D26 SELECT=D27
//   Buzzer: D16 (passive/piezo buzzer, driven with tone())
//
// Sound is muted by default. Tap DOWN three times quickly (any time) to toggle it,
// same as in dino.ino.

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
#define I_UP     0
#define I_DOWN   1
#define I_LEFT   2
#define I_RIGHT  3
#define I_SELECT 4

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

// ---------------- Screen / 3D camera ----------------
const int W = 160, H = 128;
const uint32_t FRAME_MS = 16;          // one game step per 16 ms (~60 fps)

const int   HZ   = 48;                 // horizon row; the ground fills rows HZ .. H-1
const int   NR   = H - HZ;             // number of ground rows (80)
const float CAM_K  = 12.0f;            // perspective constant: distance = CAM_K / rowFraction
const float RW     = 64.0f;            // road half-width in pixels on the bottom row
const float BIKE_P = 0.80f;            // the bike sits 80% of the way down the ground area
const float DZ_P   = CAM_K / BIKE_P;   // camera-to-bike distance (15 world units)
const int   BIKE_GROUND = HZ + (int)(BIKE_P * NR) - 1;   // screen row of the bike's tyre (111)

const int   NLANES   = 3;
const float LANE_W   = 2.0f / NLANES;  // road is -1 .. +1 across, three lanes
const float KERB_W   = 0.12f;          // kerb width as a fraction of road half-width
const float SEG_LEN  = 4.0f;           // length of one light/dark stripe along the road
const float INTEGRATE_D = 170.0f;      // road bends are only simulated out to this distance
const float CURVE_GAIN  = 0.0007f;     // how strongly a bend sweeps the far road sideways

// ---------------- Colours ----------------
const uint16_t COL_GRASS1  = RGB(52, 150, 64);
const uint16_t COL_GRASS2  = RGB(42, 130, 54);
const uint16_t COL_ROAD1   = RGB(80, 80, 90);
const uint16_t COL_ROAD2   = RGB(70, 70, 80);
const uint16_t COL_LANE    = RGB(235, 235, 235);
const uint16_t COL_KERB_R  = RGB(210, 40, 40);
const uint16_t COL_KERB_W  = RGB(240, 240, 240);
const uint16_t COL_FOG     = RGB(190, 222, 248);
const uint16_t SKY_TOP     = RGB(50, 120, 220);
const uint16_t SKY_HOR     = RGB(190, 224, 250);
const uint16_t COL_SUN     = RGB(255, 245, 190);
const uint16_t COL_SUN_GLO = RGB(235, 240, 245);
const uint16_t COL_MTN_FAR = RGB(120, 150, 200);
const uint16_t COL_MTN_NEAR= RGB(66, 112, 120);
const uint16_t COL_TREE_D  = RGB(18, 92, 38);
const uint16_t COL_TREE_L  = RGB(40, 130, 56);
const uint16_t COL_TRUNK   = RGB(98, 62, 34);
const uint16_t COL_BLACK   = RGB(0, 0, 0);
const uint16_t COL_WHITE   = RGB(255, 255, 255);
const uint16_t COL_GLASS   = RGB(30, 50, 80);
const uint16_t COL_TAIL    = RGB(255, 40, 40);
const uint16_t COL_TIRE    = RGB(18, 18, 22);
const uint16_t COL_SHADOW  = RGB(48, 48, 56);
const uint16_t COL_BIKE    = RGB(230, 30, 30);
const uint16_t COL_CHROME  = RGB(200, 200, 210);
const uint16_t COL_SUIT    = RGB(40, 70, 200);
const uint16_t COL_SUIT_L  = RGB(70, 110, 240);
const uint16_t COL_SUIT_D  = RGB(24, 40, 120);
const uint16_t COL_HELMET  = RGB(255, 210, 0);
const uint16_t COL_FLAME1  = RGB(255, 140, 20);
const uint16_t COL_FLAME2  = RGB(255, 240, 120);
const uint16_t COL_DUST    = RGB(170, 140, 95);
const uint16_t COL_TRAILER = RGB(205, 205, 212);
const uint16_t COL_DASH    = RGB(22, 22, 30);
const uint16_t COL_DASH_LN = RGB(90, 90, 105);
const uint16_t COL_LABEL   = RGB(140, 140, 160);
const uint16_t COL_HI      = RGB(255, 210, 60);
const uint16_t COL_GOOD    = RGB(60, 210, 90);

const uint16_t CAR_COLS[] = {
  RGB(220, 40, 40), RGB(40, 90, 225), RGB(240, 200, 30), RGB(40, 170, 80),
  RGB(235, 235, 235), RGB(170, 60, 200), RGB(240, 130, 30), RGB(30, 190, 200)
};
const int NCARCOLS = sizeof(CAR_COLS) / sizeof(CAR_COLS[0]);
const uint16_t TRUCK_COLS[] = { RGB(200, 50, 40), RGB(40, 90, 160), RGB(60, 130, 70) };

// ---------------- Tuning (speeds are world units per frame) ----------------
const float CRUISE_START = 0.65f;      // speed the bike settles at when you're not touching anything
const float CRUISE_MAX   = 1.30f;
const float CRUISE_RAMP  = 0.0008f;    // cruise speed gained per score point
const float BOOST_ADD    = 0.45f;      // extra speed while UP is held
const float BRAKE_MIN    = 0.25f;      // brakes slow you down to this
const float OFFROAD_MAX  = 0.38f;      // top speed on the grass
const float ACCEL        = 0.0095f;
const float COAST_DECEL  = 0.0075f;
const float BRAKE_DECEL  = 0.030f;
const float SPEED_CAP    = CRUISE_MAX + BOOST_ADD;   // used for the dashboard bar
const float STEER_SPEED  = 0.052f;     // lateral road units per frame (road is 2.0 wide)
const float STEER_ACC    = 0.010f;
const float CENTRIFUGAL  = 0.012f;     // how hard a bend pushes the bike to the outside
const float SCORE_PER_UNIT = 0.10f;
const int   SCORE_FULL_DIFFICULTY = 800;
const int   SCORE_FULL_CURVES     = 300;
const int   TRUCK_SCORE  = 150;
const float KMH_PER_UNIT = 125.0f;     // purely cosmetic: speed shown on the dashboard
const float BG_GAIN      = 1.1f;       // how far the mountains slide when the road bends

const float SPAWN_D      = 85.0f;      // traffic appears this far ahead of the bike
const float FIRST_SPAWN  = 8.0f;       // road travelled before the first vehicle
const float BIKE_HALF_W  = 0.075f;     // collision half-widths in road units
const float BIKE_LEN     = 1.5f;
const float BIKE_X_LIMIT = 1.32f;      // invisible barrier; roadside signs stand at 1.38

// ---------------- Types (declared up top for Arduino's auto-prototypes) ----------------
struct Note { uint16_t freq, ms; };    // one sound-effect tone
struct Glyph { char c; uint8_t r[7]; };

enum State { TITLE, PLAYING, DEAD };
State state = TITLE;

enum VKind { V_CAR, V_TRUCK };
struct Vehicle {
  float d;              // distance ahead of the bike (rear bumper); <0 once you've passed it
  float v;              // its own forward speed; you pass it at (your speed - v)
  float x;              // lateral position on the road (-1 .. 1)
  float len, wid;       // depth and width in world units
  uint16_t col;
  uint8_t kind;
  int8_t  lane;
  bool active;
};

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr = TFT_eSprite(&tft);
Preferences prefs;

// ---------------- Tiny 5x7 font for the big banners ----------------
const Glyph GLYPHS[] = {
  {'G', {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01110}},
  {'A', {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
  {'M', {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001}},
  {'E', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111}},
  {'O', {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
  {'V', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100}},
  {'R', {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001}},
  {'T', {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100}},
  {'C', {0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110}},
};

// ---------------- Bike / world state ----------------
float bikeX = 0, bikeVX = 0;           // lateral position on the road (-1 .. 1 is the asphalt)
float speed = 0;                       // world units per frame
bool  boosting = false, braking = false, offroad = false;
float playerZ = 0;                     // distance travelled along the road
float curveAmp = 0;                    // 0 = dead straight, 1 = full bends
float bgX = 0;                         // horizontal scroll of the mountains

const int MAXVEH = 8;
Vehicle veh[MAXVEH];
uint8_t vorder[MAXVEH];
float spawnCountdown = FIRST_SPAWN;

const float TREE_SP = 9.0f;            // spacing of roadside scenery along the road

// per-row projection tables (filled once in setup)
float    rowP[H], rowD[H];
uint8_t  rowFog[H];
bool     rowAlias[H];
uint16_t skyCol[HZ];
uint8_t  mtnFar[256], mtnNear[256];
// per-frame: where the road centre is on each screen row
int16_t  roadCx[H];
uint8_t  curFog = 0;                   // fog amount applied by fogc() while drawing a sprite

// ---------------- Run state ----------------
float scoreAcc = 0;
long  score = 0;
long  best = 0;
bool  newBest = false;
bool  paused = false;
int   flashFrames = 0;
int   deadFrames = 0;
int   frameCount = 0;

uint32_t lastFrame = 0;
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
bool     soundMuted = true;    // sound OFF by default
Note     sfxQueue[3];
uint8_t  sfxLen = 0, sfxIdx = 0;
bool     sfxActive = false;
uint32_t sfxNextAt = 0;

const Note SFX_START[]  = { {880, 60}, {1320, 90} };
const Note SFX_SCORE[]  = { {1568, 45}, {2093, 70} };
const Note SFX_DIE[]    = { {220, 110}, {110, 220} };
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
  sfxNextAt = millis() + nt.ms + 15;
}

// Triple-tap DOWN toggles mute, any time.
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
    if (!soundMuted) sfxPlay(SFX_UNMUTE, 1);
  }
}

// ---------------- Helpers ----------------
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int imin(int a, int b) { return a < b ? a : b; }

// t: 0 = all a, 255 = all b
static inline uint16_t mix565(uint16_t a, uint16_t b, uint8_t t) {
  uint32_t ia = 255 - t;
  uint32_t r  = (((a >> 11) & 31) * ia + ((b >> 11) & 31) * t) / 255;
  uint32_t g  = (((a >> 5) & 63) * ia + ((b >> 5) & 63) * t) / 255;
  uint32_t bl = ((a & 31) * ia + (b & 31) * t) / 255;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}
static inline uint16_t dimCol(uint16_t c)   { return (c >> 1) & 0x7BEF; }
static inline uint16_t lightCol(uint16_t c) { return mix565(c, COL_WHITE, 90); }
static inline uint16_t fogc(uint16_t c)        { return curFog ? mix565(c, COL_FOG, curFog) : c; }

// Clipped drawing helpers (so things can slide in from off-screen safely).
void fillBox(int x, int y, int w, int h, uint16_t c) {
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > W) w = W - x;
  if (y + h > H) h = H - y;
  if (w <= 0 || h <= 0) return;
  spr.fillRect(x, y, w, h, c);
}
static inline void hline(int x, int y, int w, uint16_t c) {
  if (y < 0 || y >= H) return;
  if (x < 0) { w += x; x = 0; }
  if (x + w > W) w = W - x;
  if (w <= 0) return;
  spr.drawFastHLine(x, y, w, c);
}
static inline void vline(int x, int y, int h, uint16_t c) {
  if (x < 0 || x >= W) return;
  if (y < 0) { h += y; y = 0; }
  if (y + h > H) h = H - y;
  if (h <= 0) return;
  spr.drawFastVLine(x, y, h, c);
}

float cruiseSpeed() {
  float c = CRUISE_START + score * CRUISE_RAMP;
  return c > CRUISE_MAX ? CRUISE_MAX : c;
}

float laneCenter(int lane) { return (lane - 1) * LANE_W; }

uint32_t hsh(int k, int s) {
  uint32_t x = (uint32_t)k * 374761393u + (uint32_t)s * 668265263u;
  x = (x ^ (x >> 13)) * 1274126177u;
  return x ^ (x >> 16);
}

// How much the road bends at world position z: >0 bends right, <0 bends left.
float curveAt(float z) {
  float c = sinf(z * 0.0090f) + 0.7f * sinf(z * 0.0041f + 1.3f);
  if (c > 0.35f) c -= 0.35f;          // dead zone = straight stretches between the bends
  else if (c < -0.35f) c += 0.35f;
  else c = 0;
  return c * curveAmp;
}

// Fill the lookup tables that never change (called once from setup).
void buildTables() {
  for (int y = HZ; y < H; y++) {
    float p = (y - HZ + 1) / (float)NR;
    rowP[y] = p;
    rowD[y] = CAM_K / p;
    float t = (0.30f - p) / 0.30f;                // haze builds up towards the horizon
    if (t < 0) t = 0;
    rowFog[y] = (uint8_t)(t * 190.0f);
    float zPerRow = rowD[y] * rowD[y] / (CAM_K * NR);   // world units covered by this screen row
    rowAlias[y] = (SEG_LEN / zPerRow) < 2.0f;     // stripes thinner than 2 rows would strobe
  }
  for (int y = 0; y < HZ; y++) skyCol[y] = mix565(SKY_TOP, SKY_HOR, (uint8_t)(y * 255 / (HZ - 1)));
  for (int i = 0; i < 256; i++) {                 // tileable mountain silhouettes
    float a = i * 6.2831853f / 256.0f;
    float hf = 15 + 7 * sinf(a * 3) + 4 * sinf(a * 7 + 1.0f) + 2.5f * sinf(a * 17 + 2.0f);
    float hn = 7 + 4 * sinf(a * 5 + 0.5f) + 2.5f * sinf(a * 11 + 2.5f) + 1.5f * sinf(a * 23);
    mtnFar[i]  = (uint8_t)(hf < 1 ? 1 : hf);
    mtnNear[i] = (uint8_t)(hn < 1 ? 1 : hn);
  }
}

// Work out where the middle of the road is on every screen row, including bends.
// Walks from the camera towards the horizon, integrating the bend twice (curvature ->
// heading -> sideways offset) so far-away road sweeps further than nearby road.
void buildRoad() {
  float X = 0, Xd = 0;
  float prevD = rowD[H - 1];
  for (int y = H - 1; y >= HZ; y--) {
    float d = rowD[y], p = rowP[y];
    float dd = d - prevD;
    prevD = d;
    if (d < INTEGRATE_D && dd > 0) {
      float c = curveAt(playerZ + d - DZ_P);
      Xd += c * CURVE_GAIN * dd;
      X  += Xd * dd;
    }
    roadCx[y] = (int16_t)(W / 2 + (X - bikeX) * RW * p);   // the camera follows the bike sideways
  }
}

// Project a point `rel` units in front of the camera at road-lateral `lat`.
// Returns false if it's too far away / too close to draw.
bool project(float rel, float lat, int &sx, int &gy, float &s) {
  curFog = 0;
  if (rel < 5.0f) return false;
  float p = CAM_K / rel;
  if (p < 0.06f) return false;
  gy = HZ + (int)(p * NR) - 1;
  s = RW * p;
  float cx;
  if (gy >= HZ && gy < H) cx = roadCx[gy];
  else cx = W / 2 - bikeX * s;                    // below the bottom row: no bend any more
  sx = (int)(cx + lat * s);
  curFog = (gy >= HZ && gy < H) ? rowFog[gy] : 0;
  return true;
}

// ---------------- Drawing ----------------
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
          if (GLYPHS[g].r[r] & (0x10 >> c)) fillBox(x + c * scale, y + r * scale, scale, scale, col);
    }
    x += 5 * scale + gap;
  }
}

void drawSky() {
  for (int y = 0; y < HZ; y++) hline(0, y, W, skyCol[y]);
  // sun (drifts with the bends, wraps round now and then)
  int sx = ((int)(-bgX * 0.3f) % 420 + 420) % 420 - 130;
  spr.fillCircle(sx, HZ - 22, 12, COL_SUN_GLO);
  spr.fillCircle(sx, HZ - 22, 8, COL_SUN);
  // two layers of mountains with parallax
  int offF = (int)floorf(bgX * 0.45f), offN = (int)floorf(bgX);
  for (int x = 0; x < W; x++) {
    int hf = mtnFar[(x + offF) & 255];
    vline(x, HZ - hf, hf, COL_MTN_FAR);
  }
  for (int x = 0; x < W; x++) {
    int hn = mtnNear[(x + offN) & 255];
    vline(x, HZ - hn, hn, COL_MTN_NEAR);
  }
}

void drawRoad() {
  for (int y = HZ; y < H; y++) {
    float p = rowP[y];
    int cx = roadCx[y];
    float hwf = RW * p;
    int hw = (int)(hwf + 0.5f);
    int kw = (int)(hwf * KERB_W + 0.5f);
    if (kw < 1) kw = 1;

    uint16_t g, r, k;
    bool dash = false;
    if (rowAlias[y]) {                      // too far to resolve the stripes: use the average
      g = mix565(COL_GRASS1, COL_GRASS2, 128);
      r = mix565(COL_ROAD1, COL_ROAD2, 128);
      k = mix565(COL_KERB_R, COL_KERB_W, 128);
    } else {
      float z = playerZ + rowD[y] - DZ_P;
      int seg = ((int)floorf(z / SEG_LEN)) & 1;
      g = seg ? COL_GRASS1 : COL_GRASS2;
      r = seg ? COL_ROAD1 : COL_ROAD2;
      k = seg ? COL_KERB_R : COL_KERB_W;
      dash = seg;
    }
    uint16_t lane = COL_LANE;
    uint8_t f = rowFog[y];
    if (f) { g = mix565(g, COL_FOG, f); r = mix565(r, COL_FOG, f); k = mix565(k, COL_FOG, f); lane = mix565(lane, COL_FOG, f); }

    hline(0, y, W, g);
    hline(cx - hw - kw, y, 2 * hw + 2 * kw + 1, k);
    hline(cx - hw, y, 2 * hw + 1, r);
    if (dash) {
      int lw = imax(1, (int)(hwf * 0.035f + 0.5f));
      for (int l = -1; l <= 1; l += 2) {
        int lx = cx + (int)(l * hwf / NLANES) - lw / 2;
        hline(lx, y, lw, lane);
      }
    }
  }
}

// ----- roadside scenery -----
void drawTree(int sx, int gy, float s, int type) {
  if (s < 3.0f) {                           // far away: a dark smudge
    fillBox(sx - 1, gy - (int)(s * 0.8f), 2, (int)(s * 0.8f) + 1, fogc(COL_TREE_D));
    return;
  }
  int tw = imax(1, (int)(s * 0.07f));
  int th = imax(1, (int)(s * 0.18f));
  if (type <= 2) {                          // pine
    fillBox(sx - tw / 2, gy - th, tw, th, fogc(COL_TRUNK));
    int y0 = gy - th;
    int fw = (int)(s * 0.58f), h1 = (int)(s * 0.50f);
    spr.fillTriangle(sx - fw / 2, y0, sx + fw / 2, y0, sx, y0 - h1, fogc(COL_TREE_D));
    int fw2 = (int)(s * 0.44f), y1 = y0 - (int)(s * 0.26f);
    spr.fillTriangle(sx - fw2 / 2, y1, sx + fw2 / 2, y1, sx, y1 - (int)(s * 0.50f), fogc(COL_TREE_L));
  } else if (type <= 4) {                   // round tree
    int r = imax(2, (int)(s * 0.26f));
    fillBox(sx - tw / 2, gy - th - r / 2, tw, th + r / 2, fogc(COL_TRUNK));
    int cy = gy - th - r + 1;
    spr.fillCircle(sx, cy, r, fogc(COL_TREE_D));
    spr.fillCircle(sx - r / 3, cy - r / 3, imax(1, (r * 2) / 3), fogc(COL_TREE_L));
  } else {                                  // road sign on a post
    int ph = imax(2, (int)(s * 0.45f));
    fillBox(sx, gy - ph, imax(1, tw / 2 + 1), ph, fogc(COL_CHROME));
    int bw = imax(3, (int)(s * 0.30f)), bh = imax(2, (int)(s * 0.20f));
    fillBox(sx - bw / 2, gy - ph - bh + 1, bw, bh, fogc(COL_HI));
    if (bw >= 5) fillBox(sx - bw / 2 + 1, gy - ph - bh / 2, bw - 2, 1, fogc(COL_BLACK));
  }
}

void drawScenery() {
  float base = playerZ - DZ_P;
  int kMax = (int)floorf((base + 130.0f) / TREE_SP);
  int kMin = (int)ceilf((base + 6.0f) / TREE_SP);
  for (int k = kMax; k >= kMin; k--) {      // far to near
    for (int side = 1; side >= 0; side--) {
      uint32_t h = hsh(k, side);
      if ((h & 7) == 0) continue;           // leave some gaps
      float z = k * TREE_SP + side * TREE_SP * 0.5f;
      float rel = z - base;
      if (rel < 6.0f || rel > 130.0f) continue;
      int type = (int)((h >> 4) % 6);
      float lat = 1.5f + (float)((h >> 8) % 100) * 0.013f;
      if (type == 5) lat = 1.38f;
      if (side == 0) lat = -lat;
      int sx, gy; float s;
      if (!project(rel, lat, sx, gy, s)) continue;
      drawTree(sx, gy, s, type);
    }
  }
  curFog = 0;
}

// ----- vehicles (seen from behind) -----
void drawCarRear(int cx, int gy, int w, uint16_t col) {
  if (w < 3) w = 3;
  int h = (w * 3) / 4;
  if (h < 2) h = 2;
  int x0 = cx - w / 2;
  if (w < 7) {                              // far away: a coloured block with a red band
    fillBox(x0, gy - h + 1, w, h, fogc(col));
    fillBox(x0, gy - h / 2, w, 1, fogc(COL_TAIL));
    return;
  }
  int wh = imax(1, h / 3), ww = imax(1, w / 6);
  fillBox(x0 - 1, gy, w + 2, 1, fogc(COL_SHADOW));
  int cabH = imax(2, (h * 45) / 100);
  int cabIn = (w * 15) / 100;
  int cabX = x0 + cabIn, cabW = w - 2 * cabIn;
  fillBox(cabX, gy - h + 1, cabW, cabH, fogc(dimCol(col)));                       // roof / cabin
  fillBox(cabX + 1, gy - h + 2, cabW - 2, imax(1, cabH - 2), fogc(COL_GLASS));    // rear window
  int bodyY = gy - h + cabH;
  int bodyH = imax(1, gy - bodyY - wh / 3);
  fillBox(x0, bodyY, w, bodyH, fogc(col));                                        // boot / bumper
  fillBox(x0 + 1, bodyY, w - 2, 1, fogc(lightCol(col)));                          // glint on the boot lid
  int lw = imax(2, (w * 22) / 100), lh = imax(1, (h * 14) / 100);
  fillBox(x0, bodyY + 1, lw, lh, fogc(COL_TAIL));                                 // tail lights
  fillBox(x0 + w - lw, bodyY + 1, lw, lh, fogc(COL_TAIL));
  fillBox(x0, gy - imax(1, h / 8) - wh / 3, w, imax(1, h / 8), fogc(dimCol(col)));// bumper shadow
  if (w >= 14) fillBox(cx - 2, bodyY + lh + 2, 5, 2, fogc(COL_WHITE));            // number plate
  fillBox(x0, gy - wh + 1, ww, wh, fogc(COL_TIRE));                               // rear wheels
  fillBox(x0 + w - ww, gy - wh + 1, ww, wh, fogc(COL_TIRE));
}

void drawTruckRear(int cx, int gy, int w, uint16_t col) {
  if (w < 3) w = 3;
  int h = (w * 12) / 10;
  int x0 = cx - w / 2;
  if (w < 7) {
    fillBox(x0, gy - h + 1, w, h, fogc(COL_TRAILER));
    fillBox(x0, gy - h + 1, w, imax(1, h / 4), fogc(col));
    return;
  }
  int wh = imax(2, (h * 22) / 100), ww = imax(1, w / 6);
  fillBox(x0 - 1, gy, w + 2, 1, fogc(COL_SHADOW));
  int boxH = h - wh / 2 - 1;
  fillBox(x0, gy - h + 1, w, boxH, fogc(COL_TRAILER));                            // trailer doors
  fillBox(x0, gy - h + 1, w, 1, fogc(lightCol(COL_TRAILER)));
  fillBox(x0 + 1, gy - h + 1 + (h * 18) / 100, w - 2, imax(1, (h * 14) / 100), fogc(col)); // livery band
  fillBox(cx, gy - h + 2, 1, boxH - 2, fogc(RGB(140, 140, 150)));                 // door seam
  int uy = gy - h + 1 + boxH;
  fillBox(x0 + 1, uy, w - 2, imax(1, gy - uy - wh / 3), fogc(COL_SHADOW));        // chassis
  int lh = imax(1, h / 10), lw = imax(2, w / 6);
  fillBox(x0, uy - lh - 1, lw, lh, fogc(COL_TAIL));                               // tail lights
  fillBox(x0 + w - lw, uy - lh - 1, lw, lh, fogc(COL_TAIL));
  fillBox(x0 - 1, gy - wh + 1, ww + 1, wh, fogc(COL_TIRE));                       // wheels
  fillBox(x0 + w - ww, gy - wh + 1, ww + 1, wh, fogc(COL_TIRE));
}

void drawVehicle(const Vehicle &v) {
  int sx, gy; float s;
  if (!project(v.d + DZ_P, v.x, sx, gy, s)) return;
  int w = (int)(v.wid * s + 0.5f);
  if (v.kind == V_CAR) drawCarRear(sx, gy, w, v.col);
  else drawTruckRear(sx, gy, w, v.col);
  curFog = 0;
}

// ----- the bike, seen from behind. L leans the whole rider; higher parts lean further -----
static inline int leanAt(int L, int up) { return (L * up) / 22; }

void bikePiece(int bx, int gy, int L, int dx, int up, int w, int h, uint16_t c) {
  fillBox(bx + dx + leanAt(L, up + h / 2), gy - up - h + 1, w, h, c);
}

void drawBike(int bx, int gy) {
  int L = (int)roundf(bikeVX / STEER_SPEED * 4.0f);       // lean: -4 .. +4 px at the helmet
  if (state == DEAD) L = 9;

  // dust kicked up on the grass
  if (offroad && state == PLAYING && speed > 0.15f) {
    for (int i = 0; i < 4; i++)
      spr.fillCircle(bx + (int)random(-8, 9), gy - (int)random(0, 5), 1 + (int)random(0, 2), COL_DUST);
  }

  // shadow
  fillBox(bx - 6, gy, 12, 1, COL_SHADOW);

  // exhaust flames when boosting
  if (boosting && state == PLAYING) {
    int len = 3 + (int)random(0, 4);
    for (int side = -1; side <= 1; side += 2) {
      int ex = bx + side * 5 + (side > 0 ? 1 : 0) + leanAt(L, 3);
      spr.fillTriangle(ex - 1, gy - 1, ex + 2, gy - 1, ex + (side > 0 ? 1 : 0), gy - 1 + len, COL_FLAME1);
      spr.fillTriangle(ex, gy - 1, ex + 1, gy - 1, ex, gy - 1 + len / 2, COL_FLAME2);
    }
  }

  bikePiece(bx, gy, L, -6, 1, 2, 5, COL_CHROME);          // exhausts
  bikePiece(bx, gy, L,  4, 1, 2, 5, COL_CHROME);
  bikePiece(bx, gy, L, -2, 0, 4, 7, COL_TIRE);            // rear tyre
  bikePiece(bx, gy, L,  0, 1, 1, 5, RGB(70, 70, 78));     // tread highlight
  bikePiece(bx, gy, L, -3, 7, 6, 2, COL_BIKE);            // tail fairing
  bikePiece(bx, gy, L, -1, 8, 2, 1, (braking && state == PLAYING) ? RGB(255, 120, 120) : COL_TAIL);
  if (braking && state == PLAYING) {                      // brake light glow
    bikePiece(bx, gy, L, -3, 6, 6, 1, COL_TAIL);
  }
  bikePiece(bx, gy, L, -5, 8, 11, 4, COL_SUIT_D);         // hips / thighs
  bikePiece(bx, gy, L, -4, 9, 9, 3, COL_SUIT);
  bikePiece(bx, gy, L, -4, 12, 9, 6, COL_SUIT);           // back
  bikePiece(bx, gy, L,  0, 12, 1, 6, COL_WHITE);          // racing stripe
  bikePiece(bx, gy, L, -6, 18, 13, 3, COL_SUIT_L);        // shoulders
  bikePiece(bx, gy, L, -8, 16, 3, 3, COL_SUIT);           // arms reaching for the bars
  bikePiece(bx, gy, L,  6, 16, 3, 3, COL_SUIT);
  bikePiece(bx, gy, L, -10, 17, 3, 2, COL_CHROME);        // handlebar ends / mirrors
  bikePiece(bx, gy, L,  8, 17, 3, 2, COL_CHROME);
  int hx = bx + leanAt(L, 24), hy = gy - 23;              // helmet
  spr.fillCircle(hx, hy, 3, COL_HELMET);
  fillBox(hx - 1, hy - 2, 1, 1, lightCol(COL_HELMET));
  fillBox(hx, hy - 1, 1, 4, COL_TAIL);                    // helmet stripe
}

void drawCrashBurst(int cx, int cy) {
  int r = deadFrames * 2;
  if (r > 20) r = 20;
  for (int k = 0; k < 8; k++) {
    float a = k * 0.7854f;
    spr.drawLine(cx, cy, cx + (int)(cosf(a) * r), cy + (int)(sinf(a) * r), COL_HELMET);
    float b = a + 0.3927f;
    spr.drawLine(cx, cy, cx + (int)(cosf(b) * r * 0.6f), cy + (int)(sinf(b) * r * 0.6f), COL_FLAME1);
  }
  spr.fillCircle(cx, cy, r / 4 + 1, COL_WHITE);
}

// Streaks flying past at the sides when you're going fast.
void drawSpeedLines() {
  int n = boosting ? 9 : (speed > 1.1f ? 4 : 0);
  if (n == 0) return;
  uint16_t col = mix565(COL_WHITE, COL_FOG, 40);
  for (int i = 0; i < n; i++) {
    float lat = ((i & 1) ? 1.0f : -1.0f) * (1.30f + (float)((i * 29) % 11) * 0.11f);
    float t = frameCount * 0.045f + i * 0.173f;
    t -= floorf(t);
    float p0 = 0.28f + 0.72f * t, p1 = p0 + 0.05f + 0.10f * t;
    int y0 = HZ + (int)(p0 * NR) - 1, y1 = HZ + (int)(p1 * NR) - 1;
    if (y0 < HZ || y1 >= H) continue;
    int x0 = roadCx[y0] + (int)(lat * RW * p0);
    int x1 = roadCx[y1] + (int)(lat * RW * p1);
    spr.drawLine(x0, y0, x1, y1, col);
  }
}

void drawHud() {
  char buf[24];
  // top bar: score left, best right
  spr.fillRect(0, 0, W, 10, COL_DASH);
  spr.drawFastHLine(0, 10, W, COL_DASH_LN);
  spr.setTextDatum(TL_DATUM);
  bool blinkOff = (flashFrames > 0) && ((flashFrames / 6) % 2 == 0);
  spr.setTextColor(COL_LABEL, COL_DASH);
  spr.drawString("SCORE", 2, 1, 1);
  if (!blinkOff) {
    snprintf(buf, sizeof(buf), "%05ld", score);
    spr.setTextColor(COL_WHITE, COL_DASH);
    spr.drawString(buf, 38, 1, 1);
  }
  spr.setTextDatum(TR_DATUM);
  snprintf(buf, sizeof(buf), "%05ld", best);
  spr.setTextColor(COL_HI, COL_DASH);
  spr.drawString(buf, W - 2, 1, 1);
  spr.setTextColor(COL_LABEL, COL_DASH);
  spr.drawString("BEST", W - 38, 1, 1);

  // speedometer, bottom left
  spr.fillRect(0, H - 17, 54, 17, COL_DASH);
  spr.drawRect(0, H - 17, 54, 17, COL_DASH_LN);
  spr.setTextDatum(TL_DATUM);
  snprintf(buf, sizeof(buf), "%3d", (int)(speed * KMH_PER_UNIT));
  spr.setTextColor(COL_WHITE, COL_DASH);
  spr.drawString(buf, 4, H - 15, 1);
  spr.setTextColor(COL_LABEL, COL_DASH);
  spr.drawString("KM/H", 26, H - 15, 1);
  int bw = (int)(46.0f * speed / SPEED_CAP);
  if (bw > 46) bw = 46;
  if (bw > 0) spr.fillRect(4, H - 5, bw, 3, boosting ? COL_FLAME1 : COL_GOOD);

  // status + sound, bottom right
  spr.setTextDatum(TR_DATUM);
  spr.setTextColor(COL_LABEL, COL_DASH);
  spr.fillRect(W - 49, H - 10, 49, 10, COL_DASH);
  spr.drawString(soundMuted ? "SND OFF" : "SND ON", W - 3, H - 9, 1);
  spr.setTextDatum(TC_DATUM);
  if (offroad && state == PLAYING) {
    spr.setTextColor(COL_TAIL);
    spr.drawString("OFFROAD", W / 2, 14, 1);
  } else if (boosting && state == PLAYING) {
    spr.setTextColor(COL_FLAME1);
    spr.drawString("BOOST!", W / 2, 14, 1);
  }
  spr.setTextDatum(TL_DATUM);
}

void drawScene() {
  buildRoad();
  drawSky();
  drawRoad();
  drawScenery();
  drawSpeedLines();

  // sort traffic far -> near
  int n = 0;
  for (int i = 0; i < MAXVEH; i++) if (veh[i].active) vorder[n++] = i;
  for (int a = 1; a < n; a++) {
    uint8_t key = vorder[a];
    int b = a - 1;
    while (b >= 0 && veh[vorder[b]].d < veh[key].d) { vorder[b + 1] = vorder[b]; b--; }
    vorder[b + 1] = key;
  }
  for (int i = 0; i < n; i++) if (veh[vorder[i]].d >= 0) drawVehicle(veh[vorder[i]]);

  int jit = (offroad && state == PLAYING && speed > 0.15f) ? (int)random(-1, 2) : 0;
  int bx = W / 2;                         // bike is always screen-centred
  drawBike(bx, BIKE_GROUND + jit);

  for (int i = 0; i < n; i++) if (veh[vorder[i]].d < 0) drawVehicle(veh[vorder[i]]);
  if (state == DEAD) drawCrashBurst(bx, BIKE_GROUND - 12);

  int cx = W / 2;
  spr.setTextDatum(TC_DATUM);
  if (state == TITLE) {
    fillBox(cx - 56, 14, 112, 66, COL_BLACK);
    spr.drawRect(cx - 56, 14, 112, 66, COL_HELMET);
    drawBigText("MOTO RACER", cx, 19, 2, 1, COL_HELMET);
    spr.setTextColor(COL_FLAME1, COL_BLACK);
    spr.drawString("V2  3D EDITION", cx, 36, 1);
    spr.setTextColor(COL_WHITE, COL_BLACK);
    spr.drawString("LEFT/RIGHT  STEER", cx, 47, 1);
    spr.drawString("UP BOOST", cx, 56, 1);
    spr.drawString("DOWN BRAKE", cx, 65, 1);
    if ((frameCount / 30) % 2 == 0) {
      spr.setTextColor(COL_GOOD, COL_BLACK);
      spr.drawString("PRESS UP TO START", cx, 94, 1);
    }
  } else if (state == DEAD) {
    char buf[24];
    fillBox(cx - 56, 16, 112, 56, COL_BLACK);
    spr.drawRect(cx - 56, 16, 112, 56, COL_TAIL);
    drawBigText("GAME OVER", cx, 22, 2, 1, COL_TAIL);
    spr.setTextColor(COL_WHITE, COL_BLACK);
    snprintf(buf, sizeof(buf), "SCORE %05ld", score);
    spr.drawString(buf, cx, 42, 1);
    if (newBest && ((deadFrames / 18) % 2 == 0)) {
      spr.setTextColor(COL_HI, COL_BLACK);
      spr.drawString("NEW BEST!", cx, 53, 1);
    }
    if (deadFrames > 40) {
      spr.setTextColor(COL_GOOD, COL_BLACK);
      spr.drawString("press UP to retry", cx, 62, 1);
    }
  } else if (paused) {
    fillBox(cx - 40, 40, 80, 28, COL_BLACK);
    spr.drawRect(cx - 40, 40, 80, 28, COL_WHITE);
    spr.setTextColor(COL_WHITE, COL_BLACK);
    spr.drawString("PAUSED", cx, 46, 1);
    spr.drawString("SELECT = resume", cx, 57, 1);
  }
  spr.setTextDatum(TL_DATUM);

  drawHud();
}

// ---------------- Game logic ----------------
void resetGame() {
  for (int i = 0; i < MAXVEH; i++) veh[i].active = false;
  bikeX = 0;
  bikeVX = 0;
  speed = 0.30f;
  playerZ = 0;
  boosting = braking = offroad = false;
  spawnCountdown = FIRST_SPAWN;
  scoreAcc = 0; score = 0; newBest = false; flashFrames = 0;
  curveAmp = 0;
  paused = false;
  state = PLAYING;
  sfxPlay(SFX_START, 2);
}

void spawnVehicle() {
  int slot = -1;
  for (int i = 0; i < MAXVEH; i++) if (!veh[i].active) { slot = i; break; }
  if (slot < 0) { spawnCountdown = 8; return; }

  bool truck = (score >= TRUCK_SCORE) && (random(0, 100) < 25);
  float len = truck ? 9.0f : 4.0f;
  int lane = random(0, NLANES);

  // Never wall off the road: refuse if this lane's entry is busy, or if the other
  // two lanes both have something near the entry point already.
  uint8_t busy = 0;
  bool sameLane = false;
  for (int i = 0; i < MAXVEH; i++) {
    if (!veh[i].active) continue;
    if (veh[i].lane == lane) { if (veh[i].d > SPAWN_D - len - 14.0f) sameLane = true; }
    else if (veh[i].d > SPAWN_D - 30.0f) busy |= (1 << veh[i].lane);
  }
  if (sameLane || __builtin_popcount(busy) >= 2) { spawnCountdown = 5; return; }

  Vehicle &v = veh[slot];
  v.active = true;
  v.kind = truck ? V_TRUCK : V_CAR;
  v.len = len;
  v.wid = truck ? 0.54f : 0.44f;
  v.lane = lane;
  v.x = laneCenter(lane) + (float)random(-4, 5) * 0.01f;
  v.d = SPAWN_D;
  v.v = truck ? (0.18f + random(0, 17) * 0.01f) : (0.20f + random(0, 21) * 0.01f);
  v.col = truck ? TRUCK_COLS[random(0, 3)] : CAR_COLS[random(0, NCARCOLS)];

  float diff = (float)score / SCORE_FULL_DIFFICULTY;
  if (diff > 1) diff = 1;
  spawnCountdown = 45.0f - 18.0f * diff + random(0, 20);
}

void updateTraffic() {
  spawnCountdown -= speed;
  if (spawnCountdown <= 0) spawnVehicle();

  for (int i = 0; i < MAXVEH; i++) {
    if (!veh[i].active) continue;
    veh[i].d += veh[i].v - speed;
  }
  // Same-lane vehicles queue up instead of driving through each other.
  for (int i = 0; i < MAXVEH; i++) {
    if (!veh[i].active) continue;
    for (int j = 0; j < MAXVEH; j++) {
      if (i == j || !veh[j].active || veh[j].lane != veh[i].lane) continue;
      if (veh[j].d > veh[i].d && veh[i].d + veh[i].len + 3.0f > veh[j].d) {
        veh[i].d = veh[j].d - veh[i].len - 3.0f;
        veh[i].v = veh[j].v;
      }
    }
  }
  for (int i = 0; i < MAXVEH; i++) {
    if (!veh[i].active) continue;
    if (veh[i].d < -8.0f || veh[i].d > SPAWN_D + 30.0f) veh[i].active = false;
  }
}

void die() {
  state = DEAD;
  deadFrames = 0;
  boosting = braking = false;
  speed = 0;
  bikeVX = 0;
  sfxPlay(SFX_DIE, 2);
  if (score > best) { best = score; newBest = true; prefs.putUInt("best", (uint32_t)best); }
}

void checkCollisions() {
  for (int i = 0; i < MAXVEH; i++) {
    if (!veh[i].active) continue;
    if (veh[i].d > BIKE_LEN || veh[i].d + veh[i].len < 0) continue;      // not level with the bike
    if (fabsf(bikeX - veh[i].x) < BIKE_HALF_W + veh[i].wid * 0.5f) { die(); return; }
  }
}

void updateBike() {
  bool up = isHeld(I_UP), down = isHeld(I_DOWN);
  bool left = isHeld(I_LEFT), right = isHeld(I_RIGHT);

  // steering
  float tvx = 0;
  if (left)  tvx -= STEER_SPEED;
  if (right) tvx += STEER_SPEED;
  if (bikeVX < tvx) bikeVX = fminf(tvx, bikeVX + STEER_ACC);
  else if (bikeVX > tvx) bikeVX = fmaxf(tvx, bikeVX - STEER_ACC);
  bikeX += bikeVX;

  // bends fling you towards the outside
  bikeX -= curveAt(playerZ) * speed * CENTRIFUGAL;

  if (bikeX < -BIKE_X_LIMIT) { bikeX = -BIKE_X_LIMIT; bikeVX = 0; }
  if (bikeX >  BIKE_X_LIMIT) { bikeX =  BIKE_X_LIMIT; bikeVX = 0; }

  // grass?
  offroad = fabsf(bikeX) > 1.0f + KERB_W;

  // speed
  boosting = up && !down && !offroad;
  braking  = down;
  float target = cruiseSpeed();
  if (boosting) target += BOOST_ADD;
  if (braking)  target = BRAKE_MIN;
  if (offroad)  target = fminf(target, OFFROAD_MAX);
  if (speed < target) speed = fminf(target, speed + ACCEL);
  else speed = fmaxf(target, speed - (braking ? BRAKE_DECEL : (offroad ? 0.025f : COAST_DECEL)));
}

void updateRun() {
  scoreAcc += speed * SCORE_PER_UNIT;
  while (scoreAcc >= 1.0f) {
    scoreAcc -= 1.0f;
    score++;
    if (score % 100 == 0) { flashFrames = 42; sfxPlay(SFX_SCORE, 2); }
  }
  if (flashFrames > 0) flashFrames--;
  playerZ += speed;
  float amp = (float)score / SCORE_FULL_CURVES;     // road is straight at first, then starts to bend
  curveAmp = amp > 1 ? 1 : amp;
  bgX += curveAt(playerZ + 10.0f) * speed * BG_GAIN;
}

void stepGame(uint8_t pressed) {
  frameCount++;
  if (state == TITLE) {
    playerZ += 0.45f;
    bikeX = 0.25f * sinf(frameCount * 0.025f);
    if (pressed & (B_UP | B_SELECT)) resetGame();
  } else if (state == PLAYING) {
    if ((pressed & B_SELECT) && !(isHeld(I_UP) && isHeld(I_DOWN))) paused = !paused;
    if (paused) return;
    updateBike();
    updateRun();
    updateTraffic();
    checkCollisions();
  } else {   // DEAD
    deadFrames++;
    if ((pressed & (B_UP | B_SELECT)) && deadFrames > 40) resetGame();
  }
}

// ---------------- Arduino entry points ----------------
void setup() {
  exitChordAtBoot();
  Serial.begin(115200);
  delay(200);
  Serial.println("moto racer v2 boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  for (int i = 0; i < 5; i++) pinMode(BTN_PINS[i], INPUT_PULLUP);

  pinMode(BUZZER_PIN, OUTPUT);
  noTone(BUZZER_PIN);

  tft.init();
  tft.setRotation(3);
  tft.fillScreen(TFT_BLACK);

  spr.setColorDepth(16);
  if (!spr.createSprite(W, H)) {
    tft.setTextColor(TFT_RED, TFT_BLACK);
    tft.drawString("Not enough RAM", 4, 4, 2);
    while (true) delay(1000);
  }

  prefs.begin("moto", false);
  best = (long)prefs.getUInt("best", 0);

  randomSeed(esp_random());
  buildTables();
  for (int i = 0; i < MAXVEH; i++) veh[i].active = false;
  bikeX = 0;
  speed = 0;

  lastFrame = millis();
  state = TITLE;
}

void loop() {
  exitChordCheck();
  uint8_t pressedNow = pollButtons();
  handleMuteToggle(pressedNow);      // triple-tap DOWN = toggle sound, any time
  pendingPressed |= pressedNow;      // never miss a tap between frames
  sfxService();

  uint32_t now = millis();
  int steps = 0;
  // Fixed timestep: one game step per FRAME_MS, catching up (max 3) if drawing ran long.
  while ((uint32_t)(now - lastFrame) >= FRAME_MS && steps < 3) {
    lastFrame += FRAME_MS;
    stepGame(pendingPressed);
    pendingPressed = 0;
    steps++;
  }
  if (steps == 0) return;
  if ((uint32_t)(now - lastFrame) >= FRAME_MS) lastFrame = now;

  drawScene();
  spr.pushSprite(0, 0);
}
