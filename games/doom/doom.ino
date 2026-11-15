// DOOM — ESP32 + 1.8" ST7735 (160×128)
// Board: ESP32 Dev Module | Uses the same User_Setup.h as the SD/button tests
// Raycaster engine with procedural textures, floorcasting, enhanced sprites.
// Keep doom_art.h (title + shotgun artwork) in the same folder as this sketch.
//
// Controls:
//   UP / DOWN    : walk forward / backward
//   LEFT / RIGHT : turn (hold UP+LEFT/RIGHT to strafe-run in a curve)
//   SELECT       : shoot (shotgun)
// Goal: kill all 10 imps. Your best clear time is saved in flash.
//
// Wiring (unchanged):
//   TFT: SCK=D18 MOSI=D23 CS=D5 DC=D21 RST=D22 LED=D13
//   Buttons (to GND, internal pull-ups): UP=D32 DOWN=D33 LEFT=D25 RIGHT=D26 SELECT=D27

#include <TFT_eSPI.h>
#include "launcher_exit.h"   // hold UP+DOWN+SELECT to return to the loader
#include <Preferences.h>
#include <math.h>
#include "doom_art.h"      // title screen + shotgun artwork

#define BL_PIN 13
#define BL_ALWAYS_ON false   // true = ignore BL_PIN (wire LED to 3V3 instead)
#define SD_CS  4             // kept high so the SD card stays quiet on the shared bus

// Index order: UP, DOWN, LEFT, RIGHT, SELECT
const uint8_t BTN_PINS[5] = {32, 33, 25, 26, 27};
enum { B_UP = 0, B_DOWN, B_LEFT, B_RIGHT, B_SELECT };

// ======================== Tuning ========================
#define COL_STEP 1                    // 1 = sharpest picture, 2 = faster (2px-wide columns)
const float MOVE_SPEED    = 2.8f;     // player walk speed (cells/s)
const float TURN_SPEED    = 2.5f;     // turn speed (rad/s)
const float ENEMY_SPEED   = 1.2f;     // imp walk speed
const int   ENEMY_HP      = 3;        // shots to kill an imp
const uint32_t FIRE_DELAY = 320;      // ms between shots
const uint32_t PUMP_TIME  = 250;      // pump animation length
const uint32_t MUZZLE_MS  = 100;      // muzzle flash duration
const uint32_t HURT_MS    = 200;      // red vignette duration
const uint32_t SHAKE_MS   = 160;      // screen shake duration
const float LOS_RANGE     = 12.0f;    // enemy line-of-sight range

// ======================== Screen / World ========================
const int W = 160, H = 128;
const int VH = 108;                   // 3D view height (bottom 20px = HUD bar)
const int MAP_W = 24, MAP_H = 24;
const int N_ENEMIES = 10;

// 24×24 level: '#' grey stone, '2' red brick, '3' blue tech, '.' floor
// Layout: south start area → corridors → main combat hall → north rooms
const char* const MAP[MAP_H] = {
  "########################",  //  0 — border
  "#......#........#......#",  //  1 — north side rooms
  "#.3....#........#...3..#",  //  2 — blue tech accents
  "#......#........#......#",  //  3
  "##.#####........#####.##",  //  4 — corridor bottleneck
  "#......................#",  //  5 — upper combat zone
  "#....22..........22....#",  //  6 — red brick pillars
  "#......................#",  //  7
  "#.....##........##.....#",  //  8 — central columns
  "#.....##........##.....#",  //  9
  "#......................#",  // 10
  "#....22..........22....#",  // 11 — red brick pillars
  "#......................#",  // 12 — lower combat zone
  "##.#####........#####.##",  // 13 — corridor bottleneck
  "#......#........#......#",  // 14 — south side rooms
  "#.3....#........#...3..#",  // 15 — blue tech accents
  "#......#........#......#",  // 16
  "#......................#",  // 17 — south corridor
  "#....##....##....##....#",  // 18 — obstacle columns
  "#......................#",  // 19
  "#..##..........##......#",  // 20 — entry area pillars
  "#......................#",  // 21 — player start area
  "#......................#",  // 22
  "########################"   // 23 — border
};

const float SPAWN[N_ENEMIES][2] = {
  {3.5f,  2.5f}, {19.5f,  2.5f},   // north rooms
  {2.5f,  6.5f}, {21.5f,  6.5f},   // upper hall flanks
  {9.5f,  8.5f}, {14.5f,  8.5f},   // central columns
  {2.5f, 11.5f}, {21.5f, 11.5f},   // lower hall flanks
  {3.5f, 15.5f}, {19.5f, 15.5f}    // south rooms
};

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr = TFT_eSprite(&tft);
Preferences prefs;

enum State { TITLE, PLAYING, WON, DEAD };
State state = TITLE;

struct Enemy {
  float x, y;
  int hp;
  bool alive, aggro;
  uint32_t flashUntil, nextAtk;
  float bobPhase;
  uint32_t attackAnimUntil;   // brief lunge/glow while it's actively attacking
  uint8_t  attackType;        // 0 = melee claw, 1 = ranged fireball
  uint32_t burnUntil;         // corpse stays on fire until this time
};

struct RayHit { float dist; uint8_t type; uint8_t side; float frac; };

// Simple visual-only projectile so a ranged attack is something you can SEE coming,
// not just a stat check that quietly docks your HP.
struct Fireball { float ox, oy, tx, ty; uint32_t bornAt; bool active; };
#define MAX_FIREBALLS 6
#define FIREBALL_MS 260
#define BURN_MS 2000
#define COLLAPSE_MS 220
Fireball fireballs[MAX_FIREBALLS];

// ======================== State variables ========================
float px = 2.5f, py = 21.5f, pa = -1.5708f;
float dirX = 0, dirY = -1, planeX = 0.66f, planeY = 0;
int hp = 100, kills = 0;
bool newBest = false;
uint32_t hurtUntil = 0, muzzleUntil = 0, nextShot = 0;
uint32_t startMs = 0, endAt = 0, bestMs = 0, lastTick = 0, finalMs = 0;
uint32_t pumpUntil = 0, shakeUntil = 0, frameTime = 0;
float weaponBobPhase = 0;
float zBuf[W];
Enemy enemies[N_ENEMIES];

bool down[5], edge[5], rawPrev[5];
uint32_t rawChange[5];

// ======================== Fog / shade helpers ========================

static inline float fogFactor(float dist) {
  float f = 1.0f - (dist * dist) / 300.0f;
  return (f < 0.06f) ? 0.06f : f;
}

static inline uint16_t shade(int r, int g, int b, float bright) {
  return RGB(constrain((int)(r * bright), 0, 255),
             constrain((int)(g * bright), 0, 255),
             constrain((int)(b * bright), 0, 255));
}

// ======================== Input ========================

void readButtons(uint32_t now) {
  for (int i = 0; i < 5; i++) {
    edge[i] = false;
    bool raw = (digitalRead(BTN_PINS[i]) == LOW);
    if (raw != rawPrev[i]) { rawPrev[i] = raw; rawChange[i] = now; }
    if ((now - rawChange[i]) >= 20 && raw != down[i]) {
      down[i] = raw;
      if (raw) edge[i] = true;
    }
  }
}

bool anyEdge() {
  for (int i = 0; i < 5; i++) if (edge[i]) return true;
  return false;
}

// ======================== World helpers ========================

static inline uint8_t mapAt(int x, int y) {
  if (x < 0 || y < 0 || x >= MAP_W || y >= MAP_H) return 1;
  char c = MAP[y][x];
  if (c == '#') return 1;
  if (c == '2') return 2;
  if (c == '3') return 3;
  return 0;
}

bool freeCell(float x, float y) {
  int mx = (int)x, my = (int)y;
  if (x < 0 || y < 0 || mx >= MAP_W || my >= MAP_H) return false;
  return mapAt(mx, my) == 0;
}

void moveEntity(float& x, float& y, float mx, float my, float r) {
  if (mx != 0 && freeCell(x + mx + (mx > 0 ? r : -r), y)) x += mx;
  if (my != 0 && freeCell(x, y + my + (my > 0 ? r : -r))) y += my;
}

bool hasLOS(float x0, float y0, float x1, float y1) {
  float dx = x1 - x0, dy = y1 - y0;
  float dist = sqrtf(dx * dx + dy * dy);
  int n = (int)(dist / 0.2f) + 1;
  for (int i = 1; i < n; i++) {
    float x = x0 + dx * i / n, y = y0 + dy * i / n;
    if (!freeCell(x, y)) return false;
  }
  return true;
}

// DDA raycast — returns distance & wall info for the first wall hit
RayHit castRay(float ox, float oy, float rdx, float rdy) {
  int mx = (int)ox, my = (int)oy;
  float ddx = (rdx == 0) ? 1e30f : fabsf(1.0f / rdx);
  float ddy = (rdy == 0) ? 1e30f : fabsf(1.0f / rdy);
  int stepX, stepY;
  float sdx, sdy;
  if (rdx < 0) { stepX = -1; sdx = (ox - mx) * ddx; }
  else          { stepX =  1; sdx = (mx + 1.0f - ox) * ddx; }
  if (rdy < 0) { stepY = -1; sdy = (oy - my) * ddy; }
  else          { stepY =  1; sdy = (my + 1.0f - oy) * ddy; }

  int side = 0;
  uint8_t type = 1;
  for (int i = 0; i < 64; i++) {                         // increased from 40 for larger map
    if (sdx < sdy) { sdx += ddx; mx += stepX; side = 0; }
    else           { sdy += ddy; my += stepY; side = 1; }
    if (mx < 0 || my < 0 || mx >= MAP_W || my >= MAP_H) { type = 1; break; }
    type = mapAt(mx, my);
    if (type) break;
  }
  RayHit h;
  h.type = type; h.side = side;
  h.dist = (side == 0) ? (sdx - ddx) : (sdy - ddy);
  if (h.dist < 0.01f) h.dist = 0.01f;
  float wx = (side == 0) ? (oy + h.dist * rdy) : (ox + h.dist * rdx);
  h.frac = wx - floorf(wx);
  return h;
}

// ======================== Game logic ========================

void hurt(int dmg, uint32_t now) {
  hp -= dmg;
  hurtUntil = now + HURT_MS;
  shakeUntil = now + SHAKE_MS;
  if (hp <= 0) { hp = 0; state = DEAD; endAt = now; }
}

void startGame(uint32_t now) {
  px = 2.5f; py = 21.5f; pa = -1.5708f;
  dirX = cosf(pa); dirY = sinf(pa);
  planeX = -dirY * 0.66f; planeY = dirX * 0.66f;
  hp = 100; kills = 0; newBest = false;
  weaponBobPhase = 0;
  pumpUntil = 0; shakeUntil = 0; hurtUntil = 0; muzzleUntil = 0;
  for (int i = 0; i < N_ENEMIES; i++) {
    enemies[i].x = SPAWN[i][0];
    enemies[i].y = SPAWN[i][1];
    enemies[i].hp = ENEMY_HP;
    enemies[i].alive = true;
    enemies[i].aggro = false;
    enemies[i].flashUntil = 0;
    enemies[i].nextAtk = now + random(1500, 3000);
    enemies[i].bobPhase = (float)random(0, 628) / 100.0f;
    enemies[i].attackAnimUntil = 0;
    enemies[i].attackType = 0;
    enemies[i].burnUntil = 0;
  }
  for (int i = 0; i < MAX_FIREBALLS; i++) fireballs[i].active = false;
  startMs = now; nextShot = now; state = PLAYING;
}

// Launches a purely visual fireball from an enemy toward wherever the player was
// standing when it fired. Hit/miss is still resolved instantly in updatePlaying();
// this just gives that resolution something to look at.
void spawnFireball(float ex, float ey, uint32_t now) {
  for (int i = 0; i < MAX_FIREBALLS; i++) {
    if (!fireballs[i].active) {
      fireballs[i].ox = ex; fireballs[i].oy = ey;
      fireballs[i].tx = px; fireballs[i].ty = py;
      fireballs[i].bornAt = now;
      fireballs[i].active = true;
      return;
    }
  }
}

void shoot(uint32_t now) {
  muzzleUntil = now + MUZZLE_MS;
  pumpUntil = now + PUMP_TIME;
  RayHit wall = castRay(px, py, dirX, dirY);
  int best = -1;
  float bestDepth = wall.dist;
  for (int i = 0; i < N_ENEMIES; i++) {
    if (!enemies[i].alive) continue;
    float sx = enemies[i].x - px, sy = enemies[i].y - py;
    float depth = sx * dirX + sy * dirY;
    float lateral = fabsf(dirX * sy - dirY * sx);
    if (depth > 0.2f && depth < bestDepth && lateral < 0.35f) {
      best = i; bestDepth = depth;
    }
  }
  if (best >= 0) {
    Enemy& e = enemies[best];
    e.hp--;
    e.aggro = true;
    e.flashUntil = now + 120;
    if (e.hp <= 0) {
      e.alive = false;
      e.burnUntil = now + BURN_MS;
      kills++;
      if (kills >= N_ENEMIES) {
        state = WON; endAt = now;
        finalMs = now - startMs;
        if (bestMs == 0 || finalMs < bestMs) {
          bestMs = finalMs; newBest = true;
          prefs.putUInt("bestms", bestMs);
        }
      }
    }
  }
}

void updatePlaying(uint32_t now, float dt) {
  // Turning
  if (down[B_LEFT])  pa -= TURN_SPEED * dt;
  if (down[B_RIGHT]) pa += TURN_SPEED * dt;
  dirX = cosf(pa); dirY = sinf(pa);
  planeX = -dirY * 0.66f; planeY = dirX * 0.66f;

  // Movement + weapon bob
  float move = 0;
  if (down[B_UP])   move += MOVE_SPEED * dt;
  if (down[B_DOWN]) move -= MOVE_SPEED * dt;
  if (move != 0) {
    moveEntity(px, py, dirX * move, dirY * move, 0.22f);
    weaponBobPhase += dt * 8.0f;
  }

  // Shooting
  if (edge[B_SELECT] && now >= nextShot) {
    nextShot = now + FIRE_DELAY;
    shoot(now);
    if (state != PLAYING) return;
  }

  // Enemy AI
  for (int i = 0; i < N_ENEMIES; i++) {
    Enemy& e = enemies[i];
    if (!e.alive) continue;
    float dx = px - e.x, dy = py - e.y;
    float d = sqrtf(dx * dx + dy * dy);
    bool los = (d < LOS_RANGE) && hasLOS(e.x, e.y, px, py);
    if (los) e.aggro = true;
    if (e.aggro && d > 0.9f) {
      e.bobPhase += dt * 10.0f;
      moveEntity(e.x, e.y, dx / d * ENEMY_SPEED * dt, dy / d * ENEMY_SPEED * dt, 0.25f);
    }
    if (now >= e.nextAtk) {
      // NOTE: melee used to only fire below 1.1 and ranged only above 1.5 — anything
      // in between (very common once an imp is boxed in by a column) fell into a dead
      // zone where it would just stand there. Melee now covers up to 1.3 and ranged
      // covers everything from there out, so there's no gap where "near" means "idle".
      if (d < 1.3f) {                                        // melee claw
        e.attackAnimUntil = now + 260;
        e.attackType = 0;
        hurt(8, now);
        e.nextAtk = now + 900;
      } else if (los) {                                      // ranged fireball
        e.attackAnimUntil = now + 300;
        e.attackType = 1;
        spawnFireball(e.x, e.y, now);
        if (random(100) < 48) hurt(5, now);
        e.nextAtk = now + 1500 + random(0, 1000);
      }
      if (state != PLAYING) return;
    }
  }
}

// ======================== Procedural wall texture ========================

// Samples the baked-in material texture (see wall_textures.h) at wall-space (u, v),
// instead of computing a flat procedural color. The bitmap already carries per-pixel
// stone/brick grain and mortar shadow, so this just wraps + fogs + shades it — much
// more "real material" and far less "solid color block" than the old pure math version.
uint16_t wallTexel(uint8_t type, float u, float v, float fog) {
  const uint16_t* tex = (type == 1) ? texStone : (type == 2) ? texBrick : texTech;
  int tx = constrain((int)(u * WALL_TEX_SIZE), 0, WALL_TEX_SIZE - 1);
  int ty = constrain((int)(v * WALL_TEX_SIZE), 0, WALL_TEX_SIZE - 1);
  uint16_t c = pgm_read_word(tex + ty * WALL_TEX_SIZE + tx);
  int r = ((c >> 11) & 31) * 255 / 31;
  int g = ((c >> 5) & 63) * 255 / 63;
  int b = (c & 31) * 255 / 31;

  if (type == 3) {
    // Tech panels keep one dynamic touch a baked bitmap can't provide: a glowing
    // scan line that scrolls down the panel over time.
    float scan = fmodf((float)frameTime / 3000.0f + v, 1.0f);
    if (scan < 0.025f) { r = min(255, r + 75); g = min(255, g + 75); b = min(255, b + 75); }
  }

  r = constrain((int)(r * fog), 0, 255);
  g = constrain((int)(g * fog), 0, 255);
  b = constrain((int)(b * fog), 0, 255);
  return RGB(r, g, b);
}

// ======================== 3D Rendering ========================

// Helper for vertical sprite spans
void vspan(int x, int top, int h, float f0, float f1, uint16_t color) {
  int y0 = top + (int)(f0 * h);
  int y1 = top + (int)(f1 * h);
  if (y0 < 0) y0 = 0;
  if (y1 > VH) y1 = VH;
  if (y1 > y0) spr.drawFastVLine(x, y0, y1 - y0, color);
}

void render3D(uint32_t now) {
  // Compute muzzle flash lighting boost
  float muzzleLight = 0;
  if (now < muzzleUntil)
    muzzleLight = (float)(muzzleUntil - now) / (float)MUZZLE_MS;

  // Clear the 3D view to deep dark (handles horizon row & edges)
  spr.fillRect(0, 0, W, VH, RGB(5, 5, 8));

  // ---- Floor & Ceiling (raycasted checkerboard) ----
  float rdx0 = dirX - planeX, rdy0 = dirY - planeY;   // leftmost ray
  float rdx1 = dirX + planeX, rdy1 = dirY + planeY;   // rightmost ray
  int halfVH = VH / 2;

  for (int y = halfVH + 1; y < VH; y++) {
    float rowDist = (float)halfVH / (float)(y - halfVH);
    float fStepX = rowDist * (rdx1 - rdx0) / W;
    float fStepY = rowDist * (rdy1 - rdy0) / W;
    float fX = px + rowDist * rdx0;
    float fY = py + rowDist * rdy0;

    float fog = fogFactor(rowDist);
    if (muzzleLight > 0 && rowDist < 5.0f)
      fog = fminf(1.0f, fog + muzzleLight * (1.0f - rowDist / 5.0f) * 0.4f);

    int ceilY = VH - y;                                   // mirror row above horizon

    for (int x = 0; x < W; x++) {
      int tx = (int)fX, ty = (int)fY;
      int chk = ((tx & 1) ^ (ty & 1));
      // Cheap per-texel grime/wear noise (hashed from sub-tile position) so the
      // floor and ceiling read as worn stone instead of a flat checkerboard.
      int fxi = (int)(fX * 16.0f), fyi = (int)(fY * 16.0f);
      int n = ((fxi * 374761393 + fyi * 668265263) ^ (fxi * 2246822519u)) & 0x0F;
      int speck = n - 8;                                      // -8..7

      // Floor tile
      int fr = (chk ? 58 : 38) + speck;
      int fg = (chk ? 50 : 34) + speck;
      int fb = (chk ? 44 : 30) + speck * 3 / 4;
      spr.drawPixel(x, y, RGB(constrain((int)(fr * fog), 0, 255),
                               constrain((int)(fg * fog), 0, 255),
                               constrain((int)(fb * fog), 0, 255)));

      // Ceiling tile
      if (ceilY >= 0) {
        int cr = (chk ? 50 : 34) + speck * 3 / 4;
        int cg = (chk ? 50 : 34) + speck * 3 / 4;
        int cb = (chk ? 62 : 44) + speck;
        spr.drawPixel(x, ceilY, RGB(constrain((int)(cr * fog), 0, 255),
                                     constrain((int)(cg * fog), 0, 255),
                                     constrain((int)(cb * fog), 0, 255)));
      }
      fX += fStepX;
      fY += fStepY;
    }
  }

  // ---- Walls (per-pixel procedural textures) ----
  for (int col = 0; col < W; col += COL_STEP) {
    float camX = 2.0f * (col + COL_STEP / 2) / W - 1.0f;
    float rdx = dirX + planeX * camX;
    float rdy = dirY + planeY * camX;
    RayHit h = castRay(px, py, rdx, rdy);
    for (int k = 0; k < COL_STEP && col + k < W; k++) zBuf[col + k] = h.dist;

    int lh = (int)(VH / h.dist);
    int y0 = halfVH - lh / 2;
    int y1 = halfVH + lh / 2;
    int cy0 = (y0 < 0) ? 0 : y0;
    int cy1 = (y1 > VH) ? VH : y1;

    float sideDark = (h.side == 1) ? 0.75f : 1.0f;
    float fog = fogFactor(h.dist) * sideDark;
    if (muzzleLight > 0 && h.dist < 5.0f)
      fog = fminf(1.0f, fog + muzzleLight * (1.0f - h.dist / 5.0f) * 0.4f);

    for (int y = cy0; y < cy1; y++) {
      float v = (float)(y - y0) / (float)(y1 - y0);
      uint16_t c = wallTexel(h.type, h.frac, v, fog);
      for (int k = 0; k < COL_STEP && col + k < W; k++)
        spr.drawPixel(col + k, y, c);
    }
  }
}

// ======================== Enemy rendering ========================

void drawEnemy(const Enemy& e, uint32_t now) {
  float sx = e.x - px, sy = e.y - py;
  float invDet = 1.0f / (planeX * dirY - dirX * planeY);
  float tx = invDet * (dirY * sx - dirX * sy);
  float ty = invDet * (-planeY * sx + planeX * sy);
  if (ty < 0.15f) return;

  int screenX = (int)((W / 2) * (1.0f + tx / ty));
  int h = (int)(VH / ty);

  // ---- Dead enemy → the actual imp sprite (standing pose), squashed flat and
  // blood-tinted, the way classic Doom corpses are literally just the monster
  // sprite flattened — not a plain colored box. Plays a quick pain-flash +
  // collapse the instant it dies. ----
  if (!e.alive) {
    uint32_t deathAt = (e.burnUntil > BURN_MS) ? e.burnUntil - BURN_MS : now;
    float collapseT = constrain((float)(now - deathAt) / (float)COLLAPSE_MS, 0.0f, 1.0f);

    int standH = (int)(h * 0.80f);
    int flatH  = max(4, h / 7);
    int curH   = standH - (int)((standH - flatH) * collapseT);
    if (curH < 2) return;
    int curW = max(4, standH * IMP_W / IMP_H);

    int bottom = VH / 2 + h / 2;
    int top = bottom - curH;
    int x0 = screenX - curW / 2, x1 = x0 + curW;
    if (bottom < 0 || top >= VH) return;
    if (ty >= zBuf[constrain(screenX, 0, W - 1)]) return;

    float fog = fogFactor(ty);
    float bloodMix = collapseT;                                 // 0 = normal lighting → 1 = blood-soaked
    float deathFlash = (1.0f - collapseT) * (1.0f - collapseT); // brief white-hot flash right at the kill

    int yA = max(0, top), yB = min(VH, bottom);
    for (int x = max(0, x0); x < x1 && x < W; x++) {
      if (ty >= zBuf[x]) continue;
      int sx = constrain((x - x0) * IMP_W / curW, 0, IMP_W - 1);
      for (int y = yA; y < yB; y++) {
        int sy = constrain((y - top) * IMP_H / curH, 0, IMP_H - 1);
        uint16_t c = pgm_read_word(impIdle + sy * IMP_W + sx);
        if (c == 0xF81F) continue;
        int r = ((c >> 11) & 31) * 255 / 31;
        int g = ((c >> 5) & 63) * 255 / 63;
        int b = (c & 31) * 255 / 31;
        r = (int)(r * (1.0f - bloodMix) + 70 * bloodMix);       // settle into a dark blood-brown
        g = (int)(g * (1.0f - bloodMix) + 14 * bloodMix);
        b = (int)(b * (1.0f - bloodMix) + 10 * bloodMix);
        if (deathFlash > 0.05f) {
          r = (int)(r + (255 - r) * deathFlash);
          g = (int)(g + (200 - g) * deathFlash);
          b = (int)(b + (200 - b) * deathFlash);
        }
        spr.drawPixel(x, y, shade(r, g, b, fog));
      }
    }

    // Flickering fire on top of the corpse — layered red→orange→yellow tongues that
    // sway, instead of flat vertical color bars, so it actually reads as flame.
    if (now < e.burnUntil) {
      float tBurn = (float)(e.burnUntil - now) / (float)BURN_MS;   // 1 -> 0
      int flameH = max(3, (int)(h * 0.26f * tBurn));
      for (int k = -2; k <= 2; k++) {
        int fx = screenX + k * max(1, curW / 5);
        if (fx < 0 || fx >= W || ty >= zBuf[fx]) continue;
        float flick = 0.5f + 0.5f * sinf((float)now * 0.02f + k * 2.1f + e.x * 5.0f);
        float sway  = sinf((float)now * 0.011f + k * 1.3f + e.y * 3.0f) * 1.5f;
        int fh = max(2, (int)(flameH * flick));
        int fBot = top, fTop = max(0, fBot - fh);
        for (int y = fTop; y < fBot; y++) {
          float f = (float)(fBot - y) / (float)fh;                 // 0 base, 1 tip
          int fxw = constrain(fx + (int)(sway * f), 0, W - 1);
          uint16_t fc = (f < 0.35f) ? shade(210, 20, 10, fog)
                      : (f < 0.7f)  ? shade(255, 110, 15, fog)
                                    : shade(255, 215, 90, fog);
          spr.drawPixel(fxw, y, fc);
        }
      }
    }
    return;
  }

  // ---- Living enemy → imp sprite (scaled per column, depth-tested) ----
  int sh = (int)(h * 0.80f);                                 // sprite height on screen
  if (sh < 4) return;
  int sw = sh * IMP_W / IMP_H;
  if (sw < 2) return;
  int x0 = screenX - sw / 2, x1 = x0 + sw;

  bool attacking = now < e.attackAnimUntil;

  // Pick the actual animation frame: mid-attack it's the claw-swipe / cast pose;
  // otherwise it steps through the walk cycle while closing distance (bobPhase
  // advances only while actually moving — see updatePlaying), or holds the idle
  // stance when standing still. This is what makes it walk — legs and arms move
  // frame to frame — instead of one static picture bouncing up and down.
  const uint16_t* frame;
  if (attacking) {
    frame = (e.attackType == 0) ? impAtkMelee : impAtkCast;
  } else if (e.aggro) {
    int fi = ((int)(e.bobPhase / (2.0f * (float)M_PI) * IMP_WALK_FRAMES)) % IMP_WALK_FRAMES;
    if (fi < 0) fi += IMP_WALK_FRAMES;
    frame = impWalk[fi];
  } else {
    frame = impIdle;
  }

  // Small, subtle step bob (the walk cycle itself now carries the "walking" read,
  // this just keeps a light bounce rather than the old big pogo-stick hop) + a
  // gentle side-to-side stagger.
  float bob = e.aggro ? fabsf(sinf(e.bobPhase)) * 0.035f : 0;
  int stagger = e.aggro ? (int)(sinf(e.bobPhase * 0.5f) * 1.4f) : 0;

  // Attack lunge: pop the imp up/forward for a beat when it swings or casts, so an
  // attack is something you visibly see happen instead of just an HP tick.
  float attackDur = (e.attackType == 0) ? 260.0f : 300.0f;
  float ta = attacking ? 1.0f - (float)(e.attackAnimUntil - now) / attackDur : 0.0f;
  float lunge = attacking ? sinf(ta * (float)M_PI) * (e.attackType == 0 ? 0.16f : 0.09f) : 0.0f;

  int bottom = VH / 2 + h / 2 - (int)(bob * h) + (int)(lunge * h * 0.15f);
  int top = bottom - sh - (int)(lunge * h);
  int spriteH = bottom - top;                                // actual on-screen span —
  if (spriteH < 2) return;                                   // the lunge changes this vs. sh, so
  x0 += stagger; x1 += stagger;                               // sampling below must use spriteH,
                                                               // not sh, or the extra height just
                                                               // clamps/repeats rows (looks warped).

  bool flash = now < e.flashUntil;
  int fogI = (int)(fogFactor(ty) * 256.0f);                  // 0..256
  int yA = max(0, top), yB = min(VH, bottom);

  for (int x = max(0, x0); x < x1 && x < W; x++) {
    if (ty >= zBuf[x]) continue;
    int sx = constrain((x - x0) * IMP_W / sw, 0, IMP_W - 1);
    for (int y = yA; y < yB; y++) {
      int sy = constrain((y - top) * IMP_H / spriteH, 0, IMP_H - 1);
      uint16_t c = pgm_read_word(frame + sy * IMP_W + sx);
      if (c == 0xF81F) continue;
      if (flash) {
        c = 0xFFFF;                                          // hit flash (being shot wins priority)
      } else {
        int r = ((c >> 11) & 31) * fogI >> 8;
        int g = ((c >> 5) & 63) * fogI >> 8;
        int b = (c & 31) * fogI >> 8;
        if (attacking) {                                     // hot glow while it's attacking
          int boost = (int)(9 * sinf(ta * (float)M_PI));
          r = min(31, r + boost);
        }
        c = (r << 11) | (g << 5) | b;
      }
      spr.drawPixel(x, y, c);
    }
  }
}

// Renders in-flight ranged-attack fireballs (see spawnFireball). Purely visual —
// the hit/miss was already resolved the instant the shot was fired.
void drawFireballs(uint32_t now) {
  for (int i = 0; i < MAX_FIREBALLS; i++) {
    if (!fireballs[i].active) continue;
    float t = (float)(now - fireballs[i].bornAt) / FIREBALL_MS;
    if (t >= 1.0f) { fireballs[i].active = false; continue; }

    float fx = fireballs[i].ox + (fireballs[i].tx - fireballs[i].ox) * t;
    float fy = fireballs[i].oy + (fireballs[i].ty - fireballs[i].oy) * t;
    float sx = fx - px, sy = fy - py;
    float invDet = 1.0f / (planeX * dirY - dirX * planeY);
    float tx2 = invDet * (dirY * sx - dirX * sy);
    float ty2 = invDet * (-planeY * sx + planeX * sy);
    if (ty2 < 0.15f) continue;

    int screenX = (int)((W / 2) * (1.0f + tx2 / ty2));
    if (screenX < -6 || screenX > W + 6) continue;
    int cx = constrain(screenX, 0, W - 1);
    if (ty2 >= zBuf[cx]) continue;

    int cy = VH / 2 - (int)((VH / ty2) * 0.04f);       // roughly chest height
    int rad = constrain((int)(5.0f / ty2), 1, 6);
    float pulse = 0.7f + 0.3f * sinf((float)now * 0.03f + i);

    spr.fillCircle(screenX, cy, rad + 2, RGB((int)(255 * pulse), 90, 10));
    spr.fillCircle(screenX, cy, rad, RGB(255, 190, 40));
    spr.fillCircle(screenX, cy, max(1, rad - 2), TFT_WHITE);
  }
}

void drawEnemies(uint32_t now) {
  int ord[N_ENEMIES];
  float d2[N_ENEMIES];
  for (int i = 0; i < N_ENEMIES; i++) {
    ord[i] = i;
    float dx = enemies[i].x - px, dy = enemies[i].y - py;
    d2[i] = dx * dx + dy * dy;
  }
  for (int i = 1; i < N_ENEMIES; i++) {                     // insertion sort far→near
    int k = ord[i]; float dk = d2[k]; int j = i - 1;
    while (j >= 0 && d2[ord[j]] < dk) { ord[j + 1] = ord[j]; j--; }
    ord[j + 1] = k;
  }
  for (int i = 0; i < N_ENEMIES; i++) {
    drawEnemy(enemies[ord[i]], now);                         // draws alive + dead (corpses)
  }
}

// ======================== Weapon rendering ========================

void drawWeapon(uint32_t now) {
  const int tipCol = 31;                       // barrel tip column inside the sprite

  // Weapon bob while walking
  int bobX = 0, bobY = 0;
  if (down[B_UP] || down[B_DOWN]) {
    bobX = (int)(sinf(weaponBobPhase) * 3);
    bobY = (int)(fabsf(cosf(weaponBobPhase * 2)) * 2);
  }

  // Recoil: gun jerks down/back on the shot, then the pump settles it
  int kick = 0;
  if (now < pumpUntil) {
    float t = (float)(pumpUntil - now) / (float)PUMP_TIME;   // 1 → 0
    kick = (int)(expf(-(1.0f - t) * 5.0f) * 7.0f) + (int)(sinf(t * M_PI) * 3);
  }

  int gx = W / 2 - tipCol + bobX;
  int gy = VH - GUN_H + bobY + kick;

  // Draw the sprite (GUN_KEY = transparent)
  for (int y = 0; y < GUN_H; y++) {
    int py2 = gy + y;
    if (py2 < 0 || py2 >= VH) continue;
    const uint16_t* row = gunImg + y * GUN_W;
    for (int x = 0; x < GUN_W; x++) {
      uint16_t c = pgm_read_word(row + x);
      if (c == GUN_KEY) continue;
      int px2 = gx + x;
      if (px2 >= 0 && px2 < W) spr.drawPixel(px2, py2, c);
    }
  }

  // ---- Muzzle flash at the barrel tip ----
  if (now < muzzleUntil) {
    float t = (float)(muzzleUntil - now) / (float)MUZZLE_MS;
    int sz = max(2, (int)(7 * t));
    int fx = gx + tipCol, fy = gy - 2;
    spr.fillCircle(fx, fy, sz + 4, RGB(255, 110, 15));
    spr.fillCircle(fx, fy, sz + 2, RGB(255, 200, 40));
    spr.fillCircle(fx, fy, max(1, sz), RGB(255, 245, 190));
    spr.fillCircle(fx, fy, max(1, sz / 2), TFT_WHITE);
    for (int i = 0; i < 6; i++) {                                   // spark streaks
      float a = (float)((frameTime * 3 + i * 60) % 360) * 0.01745f;
      int len = (int)(random(6, 16) * t);
      int ex = fx + (int)(cosf(a) * len);
      int ey = fy + (int)(sinf(a) * len);
      spr.drawLine(fx, fy, ex, constrain(ey, 0, VH - 1), TFT_YELLOW);
    }
  }

  // ---- Crosshair ----
  int chX = W / 2, chY = VH / 2;
  spr.drawFastHLine(chX - 6, chY, 4, RGB(200, 200, 200));
  spr.drawFastHLine(chX + 3, chY, 4, RGB(200, 200, 200));
  spr.drawFastVLine(chX, chY - 6, 4, RGB(200, 200, 200));
  spr.drawFastVLine(chX, chY + 3, 4, RGB(200, 200, 200));
  spr.drawPixel(chX, chY, RGB(255, 60, 60));
}

// ======================== Damage vignette ========================

void drawDamageVignette(uint32_t now) {
  if (now >= hurtUntil) return;
  float intensity = (float)(hurtUntil - now) / (float)HURT_MS;
  for (int i = 0; i < 5; i++) {
    float a = intensity * (1.0f - (float)i / 5.0f);
    if (a < 0.04f) break;
    uint16_t col = RGB(min(255, (int)(225 * a)), 0, 0);
    spr.drawRect(i, i, W - i * 2, VH - i * 2, col);
  }
}

// ======================== HUD ========================

void drawFace(int cx, int cy) {
  uint16_t skin = RGB(215, 175, 135);
  uint16_t hair = RGB(82, 52, 32);

  spr.fillRoundRect(cx - 5, cy - 6, 11, 13, 2, skin);
  spr.fillRect(cx - 4, cy - 6, 9, 3, hair);

  if (hp > 75) {                                             // confident grin
    spr.fillRect(cx - 3, cy - 1, 2, 2, TFT_WHITE);
    spr.fillRect(cx + 2, cy - 1, 2, 2, TFT_WHITE);
    spr.drawPixel(cx - 2, cy, TFT_BLACK);
    spr.drawPixel(cx + 3, cy, TFT_BLACK);
    spr.drawFastHLine(cx - 2, cy + 3, 5, RGB(165, 85, 62));
    spr.drawFastHLine(cx - 1, cy + 4, 3, RGB(165, 85, 62));
  } else if (hp > 50) {                                      // alert
    spr.fillRect(cx - 3, cy - 1, 2, 2, TFT_WHITE);
    spr.fillRect(cx + 2, cy - 1, 2, 2, TFT_WHITE);
    spr.drawPixel(cx - 3, cy, TFT_BLACK);
    spr.drawPixel(cx + 2, cy, TFT_BLACK);
    spr.drawFastHLine(cx - 1, cy + 3, 3, RGB(165, 85, 62));
  } else if (hp > 25) {                                      // hurt
    spr.drawFastHLine(cx - 3, cy, 2, TFT_BLACK);
    spr.drawFastHLine(cx + 2, cy, 2, TFT_BLACK);
    spr.drawPixel(cx + 4, cy + 1, TFT_RED);
    spr.drawPixel(cx + 4, cy + 2, TFT_RED);
    spr.drawFastHLine(cx - 1, cy + 3, 3, RGB(165, 85, 62));
    spr.drawPixel(cx - 2, cy + 4, RGB(165, 85, 62));
  } else {                                                   // near death
    spr.drawFastHLine(cx - 3, cy + 1, 2, TFT_BLACK);
    spr.drawFastHLine(cx + 2, cy + 1, 2, TFT_BLACK);
    spr.fillRect(cx - 1, cy + 3, 3, 2, RGB(82, 32, 22));
    spr.drawPixel(cx + 4, cy, TFT_RED);
    spr.drawPixel(cx + 4, cy + 1, TFT_RED);
    spr.drawPixel(cx + 4, cy + 2, TFT_RED);
    spr.drawPixel(cx - 4, cy + 2, TFT_RED);
    spr.drawPixel(cx - 4, cy + 3, TFT_RED);
  }
}

void drawHud(uint32_t now) {
  char buf[20];

  // Background + borders
  spr.fillRect(0, VH, W, H - VH, RGB(52, 36, 32));
  spr.drawFastHLine(0, VH, W, RGB(105, 82, 62));             // top highlight
  spr.drawFastHLine(0, VH + 1, W, RGB(72, 52, 42));          // subtle 2nd line

  // Health bar frame + fill
  spr.drawRect(2, VH + 3, 46, 7, RGB(92, 72, 58));
  spr.fillRect(3, VH + 4, 44, 5, RGB(32, 22, 18));
  int barW = constrain(hp * 42 / 100, 0, 42);
  uint16_t barCol;
  if      (hp > 60) barCol = RGB(42, 205, 42);
  else if (hp > 30) barCol = RGB(225, 205, 32);
  else              barCol = RGB(225, 42, 32);
  if (barW > 0) spr.fillRect(4, VH + 4, barW, 5, barCol);

  // HP number
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(hp > 30 ? TFT_WHITE : TFT_RED);
  snprintf(buf, sizeof(buf), "%d%%", hp);
  spr.drawString(buf, 4, VH + 12, 1);

  // Doom face
  drawFace(W / 2, VH + 10);

  // Kill counter (right side)
  spr.setTextDatum(TR_DATUM);
  spr.setTextColor(TFT_WHITE);
  snprintf(buf, sizeof(buf), "%d/%d", kills, N_ENEMIES);
  spr.drawString(buf, W - 3, VH + 3, 1);

  // Timer (right side, below kills)
  if (state == PLAYING) {
    uint32_t elapsed = now - startMs;
    snprintf(buf, sizeof(buf), "%lu.%lus", (unsigned long)(elapsed / 1000),
             (unsigned long)((elapsed % 1000) / 100));
    spr.setTextColor(TFT_LIGHTGREY);
    spr.drawString(buf, W - 3, VH + 12, 1);
  }
}

// ======================== Title screen ========================

void shadowText(const char* s, int x, int y, int font, uint16_t color = TFT_WHITE) {
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_BLACK);
  spr.drawString(s, x + 1, y + 1, font);
  spr.setTextColor(color);
  spr.drawString(s, x, y, font);
}

void drawTitle(uint32_t now) {
  char buf[24];

  // Full-screen cover artwork
  for (int y = 0; y < TITLE_IMG_H; y++) {
    const uint16_t* row = titleImg + y * TITLE_IMG_W;
    for (int x = 0; x < TITLE_IMG_W; x++)
      spr.drawPixel(x, y, pgm_read_word(row + x));
  }

  // Darken a strip at the bottom so the text stays readable
  for (int y = H - 20; y < H; y++) {
    int keep = 3 + (y - (H - 20)) / 5;            // fade 3/8 → 7/8 darker
    for (int x = 0; x < W; x++) {
      uint16_t c = spr.readPixel(x, y);
      int r = ((c >> 11) & 31) * (8 - keep) / 8;
      int g = ((c >> 5) & 63) * (8 - keep) / 8;
      int b = (c & 31) * (8 - keep) / 8;
      spr.drawPixel(x, y, (r << 11) | (g << 5) | b);
    }
  }

  // Best time (top-right corner, small)
  if (bestMs) {
    snprintf(buf, sizeof(buf), "Best %lu.%lus",
             (unsigned long)(bestMs / 1000), (unsigned long)((bestMs % 1000) / 100));
    spr.setTextDatum(BC_DATUM);
    spr.setTextColor(TFT_BLACK);
    spr.drawString(buf, W / 2 + 1, H - 12 + 1, 1);
    spr.setTextColor(TFT_YELLOW);
    spr.drawString(buf, W / 2, H - 12, 1);
  }

  // Blinking prompt
  if ((now / 500) % 2 == 0) shadowText("PRESS ANY BUTTON", W / 2, H - 6, 1, TFT_WHITE);
}

// ======================== End screen ========================

void drawEnd(uint32_t now) {
  char buf[24];
  spr.fillRoundRect(18, 22, 124, 76, 6, RGB(42, 42, 58));
  spr.drawRoundRect(18, 22, 124, 76, 6, RGB(150, 150, 170));
  spr.drawRoundRect(19, 23, 122, 74, 5, RGB(80, 80, 100));
  spr.setTextDatum(MC_DATUM);
  if (state == WON) {
    spr.setTextColor(TFT_GREEN);
    spr.drawString("YOU WIN!", W / 2, 36, 2);
    spr.setTextColor(TFT_WHITE);
    snprintf(buf, sizeof(buf), "Time: %lu.%lus",
             (unsigned long)(finalMs / 1000), (unsigned long)((finalMs % 1000) / 100));
    spr.drawString(buf, W / 2, 54, 2);
    if (newBest) {
      spr.setTextColor(TFT_YELLOW);
      spr.drawString("New best time!", W / 2, 72, 2);
    } else {
      snprintf(buf, sizeof(buf), "Best: %lu.%lus",
               (unsigned long)(bestMs / 1000), (unsigned long)((bestMs % 1000) / 100));
      spr.setTextColor(TFT_WHITE);
      spr.drawString(buf, W / 2, 72, 2);
    }
  } else {
    spr.setTextColor(TFT_RED);
    spr.drawString("YOU DIED", W / 2, 38, 2);
    spr.setTextColor(TFT_WHITE);
    snprintf(buf, sizeof(buf), "Imps left: %d", N_ENEMIES - kills);
    spr.drawString(buf, W / 2, 58, 2);
  }
  if (now - endAt > 700) {
    spr.setTextColor(TFT_LIGHTGREY);
    spr.drawString("press a button", W / 2, 90, 1);
  }
}

// ======================== Main draw ========================

void draw(uint32_t now) {
  frameTime = now;

  if (state == TITLE) {
    drawTitle(now);
  } else {
    render3D(now);
    drawEnemies(now);
    drawFireballs(now);
    drawWeapon(now);
    drawDamageVignette(now);
    drawHud(now);
    if (state == WON || state == DEAD) drawEnd(now);
  }

  // Screen shake offset
  int shOX = 0, shOY = 0;
  if (now < shakeUntil) {
    shOX = (int)random(-2, 3);
    shOY = (int)random(-2, 3);
  }
  spr.pushSprite(shOX, shOY);
}

// ======================== Arduino entry points ========================

void setup() {
  exitChordAtBoot();
  Serial.begin(115200);
  delay(200);
  Serial.println("DOOM boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  for (int i = 0; i < 5; i++) {
    pinMode(BTN_PINS[i], INPUT_PULLUP);
    down[i] = edge[i] = rawPrev[i] = false;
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

  prefs.begin("doomlite", false);
  bestMs = prefs.getUInt("bestms", 0);

  randomSeed(esp_random());
  dirX = cosf(pa); dirY = sinf(pa);
  planeX = -dirY * 0.66f; planeY = dirX * 0.66f;
  lastTick = millis();

  Serial.printf("Free heap: %u bytes\n", ESP.getFreeHeap());
}

void loop() {
  exitChordCheck();
  uint32_t now = millis();
  readButtons(now);
  float dt = (now - lastTick) / 1000.0f;
  if (dt > 0.1f) dt = 0.1f;
  lastTick = now;

  switch (state) {
    case TITLE:
      if (anyEdge()) startGame(now);
      break;
    case PLAYING:
      updatePlaying(now, dt);
      break;
    case WON:
    case DEAD:
      if (anyEdge() && (now - endAt) > 700) state = TITLE;
      break;
  }
  draw(now);

  // FPS counter (Serial only)
  static uint32_t fpsTimer = 0;
  static int fpsCount = 0;
  fpsCount++;
  if (now - fpsTimer >= 2000) {
    Serial.printf("FPS: %d\n", fpsCount / 2);
    fpsCount = 0;
    fpsTimer = now;
  }
}
