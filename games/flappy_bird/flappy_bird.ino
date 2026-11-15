// Flappy Bird for ESP32 + 1.8" ST7735 TFT (160x128 landscape)
// Board: ESP32 Dev Module | Uses the same User_Setup.h as the SD/button tests
//
// Controls: press ANY of the 5 buttons to flap / start / restart.
// The high score is saved in the ESP32's flash and survives power-off.
//
// Wiring (unchanged):
//   TFT: SCK=D18 MOSI=D23 CS=D5 DC=D21 RST=D22 LED=D13
//   Buttons (to GND, internal pull-ups): UP=D32 DOWN=D33 LEFT=D25 RIGHT=D26 SELECT=D27

#include <TFT_eSPI.h>
#include "launcher_exit.h"   // hold UP+DOWN+SELECT to return to the loader
#include "buzzer.h"          // piezo buzzer SFX on D16; triple-tap DOWN to mute/unmute
#include <Preferences.h>

#define BL_PIN 13
#define BL_ALWAYS_ON false   // true = ignore BL_PIN (wire LED to 3V3 instead)
#define SD_CS  4             // kept high so the SD card stays quiet on the shared bus

const uint8_t BTN_PINS[5] = {32, 33, 25, 26, 27};

// ---------------- Game tuning (change these to taste) ----------------
const int   GAP        = 44;      // vertical gap between pipes (bigger = easier)
const int   PIPE_W     = 22;
const int   SPACING    = 84;      // horizontal distance between pipes
const float GRAV       = 0.32f;   // gravity per frame
const float FLAP_V     = -3.4f;   // upward speed on flap
const float SPEED      = 2.0f;    // scroll speed in pixels per frame
const uint32_t FRAME_MS = 30;     // ~33 frames per second

// ---------------- Screen layout ----------------
const int W = 160, H = 128;
const int GROUND_H = 14;
const int PLAY_H = H - GROUND_H;
const int BIRD_X = 40, BIRD_R = 6;      // BIRD_R = half the sprite height (hitbox is a bit smaller)
const int TITLE_BIRD_Y = 50;
const int N_PIPES = 3;

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
const uint16_t C_SKY        = RGB(112, 197, 206);
const uint16_t C_OUTLINE    = RGB(84, 56, 71);      // the dark brown-purple outline used all over the original
const uint16_t C_PIPE       = RGB(84, 200, 60);
const uint16_t C_PIPE_DARK  = RGB(40, 110, 30);
const uint16_t C_GRASS_EDGE = RGB(84, 128, 34);     // thin dark line around the ground's grass band
const uint16_t C_TAN        = RGB(222, 216, 149);   // ground dirt + scoreboard
const uint16_t C_TAN_LIGHT  = RGB(240, 236, 190);
const uint16_t C_ORANGE     = RGB(232, 100, 32);

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr   = TFT_eSprite(&tft);   // off-screen frame buffer = no flicker
TFT_eSprite bgSpr = TFT_eSprite(&tft);   // pre-rendered static background (clouds, city, bushes)
bool bgOK = false;
Preferences prefs;

struct Pipe { float x; int gapY; bool scored; };
struct WingFrame { uint8_t x, y, w, h; const char* px; };          // bird wing overlay (see pixel art below)
struct Glyph { char c; uint8_t w, y0, h; const char* bits; };      // logo-font letter (see pixel art below)
Pipe pipes[N_PIPES];

enum State { TITLE, PLAYING, DEAD };
State state = TITLE;

float birdY = PLAY_H / 2, vel = 0, scrollX = 0, birdAng = 0;
int score = 0, best = 0;
bool newBest = false;
uint32_t lastFrame = 0, deadAt = 0, lastEdge = 0;
bool pressed = false;
bool prevDown[5] = {false, false, false, false, false};

// =====================================================================
//  PIXEL ART: THE BIRD  (17 x 12, same size as the original sprite)
// =====================================================================
//  K outline   H light back   Y body   O belly shade   W eye white
//  L upper beak   R lower beak   C wing   S wing shade
const int BW = 17, BH = 12;
const char* const BIRD_BODY[BH] = {
  "....KKKKKK.......",
  "..KKHHHHYYKKKKKK.",
  ".KHHHHYYYYKKWWWKK",
  ".KHHYYYYYYKWWWKKK",
  ".KYYYYYYYYKWWWKKK",
  ".KYYYYYYYYKKWWWKK",
  ".KYYYYYYYYKKKKKKK",
  ".KYYYYYYYKLLLLLLK",
  ".KOOOOOOOKKKKKKKK",
  ".KOOOOOOOKRRRRRRK",
  ".KOOOOOOOOKKKKKK.",
  "..KKKKKKKKKK....."
};

// Wing overlays: x, y, w, h, pixels. Frame 0 = wing up, 1 = middle, 2 = down
const WingFrame WINGS[3] = {
  {2, 3, 7, 5,
    "..KK..."
    ".KCCK.."
    "KCCCCK."
    "KCCCCCK"
    ".KKKKK."},
  {2, 5, 7, 5,
    ".KKKK.."
    "KCCCCK."
    "KCCCCCK"
    "KSCCCK."
    ".KKKK.."},
  {2, 6, 7, 5,
    ".KKKK.."
    "KCCCCK."
    "KCCCCCK"
    ".KSSSK."
    "..KKK.."}
};

uint16_t birdPx[3][BW * BH];   // finished frames, 0 = transparent

uint16_t birdColor(char c) {
  switch (c) {
    case 'K': return C_OUTLINE;
    case 'H': return RGB(252, 240, 140);
    case 'Y': return RGB(248, 214, 40);
    case 'O': return RGB(240, 160, 30);
    case 'W': return RGB(255, 255, 255);
    case 'L': return RGB(250, 130, 44);
    case 'R': return RGB(226, 66, 34);
    case 'C': return RGB(252, 248, 224);
    case 'S': return RGB(236, 206, 130);
    default:  return 0;
  }
}

void buildBird() {
  for (int f = 0; f < 3; f++) {
    for (int y = 0; y < BH; y++)
      for (int x = 0; x < BW; x++) birdPx[f][y * BW + x] = birdColor(BIRD_BODY[y][x]);
    const WingFrame& w = WINGS[f];
    for (int y = 0; y < w.h; y++)
      for (int x = 0; x < w.w; x++) {
        uint16_t c = birdColor(w.px[y * w.w + x]);
        if (c) birdPx[f][(w.y + y) * BW + (w.x + x)] = c;
      }
  }
}

int birdFrame() {   // wing-flap cycle: middle, up, middle, down
  static const uint8_t SEQ[4] = {1, 0, 1, 2};
  return SEQ[(millis() / 80) & 3];
}

// Draws the bird centred on (cx, cy), tilted by ang radians (positive = nose down).
void drawBird(int cx, int cy, float ang, int frame) {
  float c = cosf(ang), s = sinf(ang);
  const int R = 11;
  for (int dy = -R; dy <= R; dy++) {
    for (int dx = -R; dx <= R; dx++) {
      float fx = dx + 0.5f, fy = dy + 0.5f;
      int sx = (int)floorf(fx * c + fy * s + BW / 2.0f);
      int sy = (int)floorf(-fx * s + fy * c + BH / 2.0f);
      if (sx < 0 || sx >= BW || sy < 0 || sy >= BH) continue;
      uint16_t col = birdPx[frame][sy * BW + sx];
      if (col) spr.drawPixel(cx + dx, cy + dy, col);
    }
  }
}

// =====================================================================
//  PIXEL ART: THE LOGO FONT  (chunky 2-pixel strokes, like the original)
// =====================================================================
const Glyph GLYPHS[] = {
  {'F', 7, 0, 10,
    "#######" "#######" "##....." "##....." "######."
    "######." "##....." "##....." "##....." "##....."},
  {'l', 2, 0, 10,
    "##" "##" "##" "##" "##" "##" "##" "##" "##" "##"},
  {'a', 6, 3, 7,
    ".####." "##..##" "....##" ".#####" "##..##" "##..##" ".#####"},
  {'p', 6, 3, 9,
    "#####." "##..##" "##..##" "##..##" "##..##" "##..##" "#####." "##...." "##...."},
  {'y', 6, 3, 9,
    "##..##" "##..##" "##..##" "##..##" ".#####" "....##" "....##" "....##" "#####."},
  {'B', 7, 0, 10,
    "######." "##...##" "##...##" "##...##" "######."
    "##...##" "##...##" "##...##" "##...##" "######."},
  {'i', 2, 0, 10,
    "##" "##" ".." "##" "##" "##" "##" "##" "##" "##"},
  {'r', 5, 3, 7,
    "##.##" "#####" "###.." "##..." "##..." "##..." "##..."},
  {'d', 6, 0, 10,
    "....##" "....##" "....##" ".#####" "##..##" "##..##" "##..##" "##..##" "##..##" ".#####"},
  {'G', 7, 0, 10,
    ".#####." "##...##" "##....." "##....." "##..###"
    "##...##" "##...##" "##...##" "##...##" ".#####."},
  {'m', 8, 3, 7,
    "#######." "##.##.##" "##.##.##" "##.##.##" "##.##.##" "##.##.##" "##.##.##"},
  {'e', 6, 3, 7,
    ".####." "##..##" "##..##" "######" "##...." "##..##" ".####."},
  {'O', 7, 0, 10,
    ".#####." "##...##" "##...##" "##...##" "##...##"
    "##...##" "##...##" "##...##" "##...##" ".#####."},
  {'v', 6, 3, 7,
    "##..##" "##..##" "##..##" "##..##" ".####." ".####." "..##.."}
};
const int N_GLYPHS = sizeof(GLYPHS) / sizeof(GLYPHS[0]);
const int LOGO_GAP = 2, LOGO_SPACE = 5, LOGO_ROWS = 12;

const Glyph* findGlyph(char c) {
  for (int i = 0; i < N_GLYPHS; i++) if (GLYPHS[i].c == c) return &GLYPHS[i];
  return nullptr;
}

int logoWidth(const char* s) {
  int w = 0;
  for (; *s; s++) {
    if (*s == ' ') { w += LOGO_SPACE; continue; }
    const Glyph* g = findGlyph(*s);
    if (g) w += g->w + LOGO_GAP;
  }
  return w - LOGO_GAP;
}

// Draws a logo whose letters have a 1px dark outline and a 3-band vertical gradient.
void drawLogo(const char* text, int cx, int top, uint16_t cTop, uint16_t cMid, uint16_t cBot) {
  int x0 = cx - logoWidth(text) / 2;
  for (int pass = 0; pass < 2; pass++) {          // pass 0 = outline, pass 1 = fill
    int x = x0;
    for (const char* p = text; *p; p++) {
      if (*p == ' ') { x += LOGO_SPACE; continue; }
      const Glyph* g = findGlyph(*p);
      if (!g) continue;
      for (int gy = 0; gy < g->h; gy++) {
        int row = g->y0 + gy;
        uint16_t col = (row < 4) ? cTop : (row < 8) ? cMid : cBot;
        for (int gx = 0; gx < g->w; gx++) {
          if (g->bits[gy * g->w + gx] != '#') continue;
          int px = x + gx, py = top + row;
          if (pass == 0) {
            for (int oy = -1; oy <= 1; oy++)
              for (int ox = -1; ox <= 1; ox++) spr.drawPixel(px + ox, py + oy, C_OUTLINE);
          } else {
            spr.drawPixel(px, py, col);
          }
        }
      }
      x += g->w + LOGO_GAP;
    }
  }
}

void drawFlappyLogo(int cx, int top) {     // cream -> lime -> green, like the original title
  drawLogo("Flappy Bird", cx, top, RGB(244, 252, 200), RGB(196, 236, 104), RGB(120, 194, 48));
}

void drawGameOverLogo(int cx, int top) {   // orange version used on the game-over screen
  drawLogo("Game Over", cx, top, RGB(255, 214, 110), RGB(252, 150, 50), RGB(226, 88, 30));
}

// =====================================================================
//  BACKGROUND / GROUND / BUTTON
// =====================================================================
void drawBackground(TFT_eSprite& s) {
  s.fillSprite(C_SKY);

  // clouds: white rim on top, pale mint body
  const uint16_t cloudWhite = RGB(250, 253, 246), cloudMint = RGB(214, 244, 204);
  static const uint8_t CLOUD_R[] = {9, 12, 8, 11, 10, 13, 8, 11};
  for (int i = 0, x = -2; x < W + 14; i++, x += 15)
    s.fillCircle(x, 76, CLOUD_R[i & 7], cloudWhite);
  for (int i = 0, x = -2; x < W + 14; i++, x += 15)
    s.fillCircle(x, 78, CLOUD_R[i & 7], cloudMint);
  s.fillRect(0, 80, W, 24, cloudMint);

  // city skyline
  const uint16_t bEdge = RGB(168, 214, 196), bFill = RGB(200, 236, 214), bWin = RGB(166, 216, 230);
  static const uint8_t CITY[][3] = {   // x, width, height
    {0, 13, 15}, {11, 14, 23}, {24, 11, 13}, {34, 13, 19}, {46, 15, 25}, {60, 11, 15},
    {70, 13, 21}, {82, 15, 13}, {96, 13, 27}, {108, 12, 17}, {119, 14, 21}, {132, 12, 15}, {143, 17, 24}
  };
  const int baseY = 102;
  for (unsigned i = 0; i < sizeof(CITY) / sizeof(CITY[0]); i++) {
    int x = CITY[i][0], w = CITY[i][1], h = CITY[i][2], y = baseY - h;
    s.fillRect(x, y, w, h, bEdge);
    s.fillRect(x + 1, y + 1, w - 2, h - 1, bFill);
    for (int wy = y + 4; wy < baseY - 3; wy += 4)
      for (int wx = x + 3; wx < x + w - 3; wx += 4) s.fillRect(wx, wy, 2, 2, bWin);
  }

  // bushes: dark rim first, then lighter fill so overlaps merge
  const uint16_t bushDark = RGB(74, 168, 62), bushLight = RGB(112, 214, 100);
  static const uint8_t BUSH_R[] = {8, 10, 7, 9, 10, 8, 9};
  for (int i = 0, x = 2; x < W + 12; i++, x += 12)
    s.fillCircle(x, 107, BUSH_R[i % 7] + 1, bushDark);
  for (int i = 0, x = 2; x < W + 12; i++, x += 12)
    s.fillCircle(x, 107, BUSH_R[i % 7], bushLight);
  s.fillRect(0, 108, W, PLAY_H - 108, bushLight);
}

void drawGround() {
  spr.fillRect(0, PLAY_H, W, GROUND_H, C_TAN);
  spr.drawFastHLine(0, PLAY_H, W, C_GRASS_EDGE);                // top edge
  const uint16_t stripeLight = RGB(200, 234, 96), stripeDark = RGB(112, 190, 44);
  int off = ((int)scrollX) % 8;
  for (int r = 0; r < 5; r++) {                                 // diagonal green stripes
    int y = PLAY_H + 1 + r;
    spr.drawFastHLine(0, y, W, stripeDark);
    for (int x = -8; x < W + 8; x += 8) spr.drawFastHLine(x - off + r, y, 4, stripeLight);
  }
  spr.drawFastHLine(0, PLAY_H + 6, W, C_GRASS_EDGE);            // bottom edge of the grass band
  spr.drawFastHLine(0, PLAY_H + 7, W, RGB(206, 176, 96));       // soft shadow on the dirt
}

void drawPlayButton(int cx, int cy) {
  const int w = 46, h = 26, x = cx - w / 2, y = cy - h / 2;
  spr.fillRoundRect(x, y, w, h, 5, C_OUTLINE);
  spr.fillRoundRect(x + 1, y + 1, w - 2, h - 2, 4, TFT_WHITE);
  spr.fillRect(x + 3, y + h / 2, w - 6, h / 2 - 4, RGB(226, 228, 226));   // grey lower half
  spr.fillTriangle(cx - 4, cy - 7, cx - 4, cy + 7, cx + 5, cy, RGB(38, 158, 70));
}

// ---------------- Input ----------------

bool pollButtons() {   // true once for each new press of any button
  bool edge = false;
  uint32_t now = millis();
  for (int i = 0; i < 5; i++) {
    bool down = (digitalRead(BTN_PINS[i]) == LOW);
    if (down && !prevDown[i]) {
      if (i == 1) soundNoteDownPress();   // BTN_PINS[1] = D33 = DOWN: feed the mute triple-tap counter
      if ((now - lastEdge) > 40) {
        edge = true;
        lastEdge = now;
      }
    }
    prevDown[i] = down;
  }
  return edge;
}

// ---------------- Game logic ----------------

int newGapY() {
  return random(16, PLAY_H - GAP - 16 + 1);
}

float farthestX() {
  float m = 0;
  for (int i = 0; i < N_PIPES; i++) if (pipes[i].x > m) m = pipes[i].x;
  return m;
}

void resetGame() {
  birdY = PLAY_H / 2;
  vel = 0;
  birdAng = 0;
  score = 0;
  newBest = false;
  for (int i = 0; i < N_PIPES; i++) {
    pipes[i].x = W + 30 + i * SPACING;
    pipes[i].gapY = newGapY();
    pipes[i].scored = false;
  }
}

bool hitPipe() {
  for (int i = 0; i < N_PIPES; i++) {
    const Pipe& p = pipes[i];
    if (BIRD_X + BIRD_R - 1 > p.x && BIRD_X - BIRD_R + 1 < p.x + PIPE_W) {
      if (birdY - BIRD_R + 1 < p.gapY || birdY + BIRD_R - 1 > p.gapY + GAP) return true;
    }
  }
  return false;
}

void die() {
  soundDie();
  state = DEAD;
  deadAt = millis();
  vel = 0;
  if (score > best) {
    best = score;
    newBest = true;
    prefs.putUInt("best", (uint32_t)best);
  }
}

void easeAngle(float target) {
  birdAng += (target - birdAng) * 0.35f;
}

void update(bool press) {
  if (state == TITLE) {
    scrollX += SPEED;
    birdY = TITLE_BIRD_Y + sinf(millis() / 180.0f) * 3;
    birdAng = 0;
    if (press) {
      resetGame();
      state = PLAYING;
      vel = FLAP_V;
      soundFlap();
    }
    return;
  }

  if (state == PLAYING) {
    scrollX += SPEED;
    if (press) { vel = FLAP_V; soundFlap(); }
    vel += GRAV;
    birdY += vel;
    if (birdY < BIRD_R) { birdY = BIRD_R; vel = 0; }   // bump the ceiling
    // tilt up while rising, nose-dive while falling (like the original)
    float target = vel * 0.2f;
    if (target < -0.45f) target = -0.45f;
    if (target > 1.57f) target = 1.57f;
    easeAngle(target);

    for (int i = 0; i < N_PIPES; i++) {
      pipes[i].x -= SPEED;
      if (!pipes[i].scored && pipes[i].x + PIPE_W < BIRD_X - BIRD_R) {
        pipes[i].scored = true;
        score++;
        soundScore();
      }
      if (pipes[i].x + PIPE_W + 2 < 0) {               // recycle off-screen pipe
        pipes[i].x = farthestX() + SPACING;
        pipes[i].gapY = newGapY();
        pipes[i].scored = false;
      }
    }

    if (birdY + BIRD_R >= PLAY_H) {
      birdY = PLAY_H - BIRD_R;
      die();
    } else if (hitPipe()) {
      die();
    }
    return;
  }

  // DEAD: bird drops nose-first to the ground, then any button returns to the title screen
  easeAngle(1.57f);
  if (birdY + BIRD_R < PLAY_H) {
    vel += GRAV;
    birdY += vel;
    if (birdY + BIRD_R > PLAY_H) birdY = PLAY_H - BIRD_R;
  }
  if (press && (millis() - deadAt) > 600) state = TITLE;
}

// ---------------- Drawing ----------------

// Text with a dark outline (the original's look). Set the datum before calling.
void outlinedText(const char* s, int x, int y, int font, uint16_t color = TFT_WHITE) {
  spr.setTextColor(C_OUTLINE);
  for (int oy = -1; oy <= 1; oy++)
    for (int ox = -1; ox <= 1; ox++)
      if (ox || oy) spr.drawString(s, x + ox, y + oy, font);
  spr.setTextColor(color);
  spr.drawString(s, x, y, font);
}

void drawPipe(const Pipe& p) {
  int x = (int)p.x;
  int bottomY = p.gapY + GAP;
  // top pipe
  spr.fillRect(x, 0, PIPE_W, p.gapY - 6, C_PIPE);
  spr.drawRect(x, 0, PIPE_W, p.gapY - 6, C_PIPE_DARK);
  spr.fillRect(x - 2, p.gapY - 8, PIPE_W + 4, 8, C_PIPE);
  spr.drawRect(x - 2, p.gapY - 8, PIPE_W + 4, 8, C_PIPE_DARK);
  // bottom pipe
  spr.fillRect(x, bottomY + 8, PIPE_W, PLAY_H - bottomY - 8, C_PIPE);
  spr.drawRect(x, bottomY + 8, PIPE_W, PLAY_H - bottomY - 8, C_PIPE_DARK);
  spr.fillRect(x - 2, bottomY, PIPE_W + 4, 8, C_PIPE);
  spr.drawRect(x - 2, bottomY, PIPE_W + 4, 8, C_PIPE_DARK);
}

void drawTitle() {
  char buf[24];
  drawFlappyLogo(W / 2, 14);
  drawPlayButton(W / 2, 84);
  if (best > 0) {
    snprintf(buf, sizeof(buf), "BEST %d", best);
    spr.setTextDatum(MC_DATUM);
    outlinedText(buf, W / 2, 106, 1);
  }
}

void drawGameOver() {
  char buf[24];
  drawGameOverLogo(W / 2, 8);

  const int px = 24, py = 32, pw = 112, ph = 56;
  spr.fillRoundRect(px, py, pw, ph, 5, C_OUTLINE);
  spr.fillRoundRect(px + 1, py + 1, pw - 2, ph - 2, 4, C_TAN_LIGHT);
  spr.fillRoundRect(px + 2, py + 2, pw - 4, ph - 4, 3, C_TAN);

  spr.setTextDatum(ML_DATUM);
  spr.setTextColor(C_ORANGE);
  spr.drawString("SCORE", px + 10, py + 15, 1);
  spr.drawString("BEST",  px + 10, py + 40, 1);
  if (newBest) {
    spr.setTextColor(TFT_RED);
    spr.drawString("NEW", px + 46, py + 40, 1);
  }

  spr.setTextDatum(MR_DATUM);
  snprintf(buf, sizeof(buf), "%d", score);
  outlinedText(buf, px + pw - 10, py + 15, 2);
  snprintf(buf, sizeof(buf), "%d", best);
  outlinedText(buf, px + pw - 10, py + 40, 2);

  if (millis() - deadAt > 600) {
    spr.setTextDatum(MC_DATUM);
    outlinedText("press a button", W / 2, 99, 1);
  }
}

void draw() {
  if (bgOK) memcpy(spr.getPointer(), bgSpr.getPointer(), W * H * 2);
  else      drawBackground(spr);

  if (state != TITLE) {
    for (int i = 0; i < N_PIPES; i++) drawPipe(pipes[i]);
  }

  int frame = (state == DEAD || birdAng > 1.0f) ? 1 : birdFrame();
  drawBird(state == TITLE ? W / 2 : BIRD_X, (int)birdY, birdAng, frame);
  drawGround();                               // ground draws over the bird so it sinks in on impact

  if (state == PLAYING) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", score);
    spr.setTextDatum(MC_DATUM);
    outlinedText(buf, W / 2, 16, 4);
  } else if (state == TITLE) {
    drawTitle();
  } else {
    drawGameOver();
  }
  spr.pushSprite(0, 0);
}

// ---------------- Arduino entry points ----------------

void setup() {
  exitChordAtBoot();
  Serial.begin(115200);
  delay(200);
  Serial.println("flappy boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  for (int i = 0; i < 5; i++) pinMode(BTN_PINS[i], INPUT_PULLUP);
  soundInit();   // D16 buzzer; loads the saved mute state (OFF by default)

  tft.init();
  tft.setRotation(3);
  tft.fillScreen(TFT_BLACK);

  spr.setColorDepth(16);
  if (!spr.createSprite(W, H)) {
    tft.setTextColor(TFT_RED, TFT_BLACK);
    tft.drawString("Not enough RAM", 4, 4, 2);
    while (true) delay(1000);
  }

  // Static background lives in its own buffer; if RAM is short we just redraw it every frame.
  bgSpr.setColorDepth(16);
  bgOK = (bgSpr.createSprite(W, H) != nullptr);
  if (bgOK) drawBackground(bgSpr);

  buildBird();

  prefs.begin("flappy", false);
  best = (int)prefs.getUInt("best", 0);

  randomSeed(esp_random());
  resetGame();
  lastFrame = millis();
}

void loop() {
  exitChordCheck();
  soundUpdate();                       // advance any in-progress SFX, never blocks
  if (pollButtons()) pressed = true;   // poll every loop so no press is missed

  uint32_t now = millis();
  if (now - lastFrame >= FRAME_MS) {
    lastFrame = now;
    update(pressed);
    pressed = false;
    draw();
  }
}
