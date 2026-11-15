// GAME LOADER: permanent launcher for ESP32 + 1.8" ST7735 + SD card + 5 buttons
//
// This sketch lives in the "factory" partition (see partitions.csv). Installing games from
// the SD card only ever writes to the separate game slot (app0), so the loader itself is
// never overwritten. Only a USB upload can replace it.
//
// How it works:
//   1. Put game .bin files in a folder named /games on a FAT32 SD card.
//   2. Pick one and press SELECT. The loader flashes it into the game slot, then reboots into it.
//   3. In a game, hold UP + DOWN + SELECT for 1.5 s (see launcher_exit.h) to come back here.
//   4. Picking the same game again starts instantly (no re-flash) unless the file changed.
//
// Controls: UP/DOWN pick, LEFT/RIGHT page, SELECT install + play (or re-scan the SD card).
//
// Arduino IDE: board "ESP32 Dev Module", Flash Size 4MB. partitions.csv must sit in this
// sketch folder, and this loader must be uploaded over USB.

#include <TFT_eSPI.h>
#include <SPI.h>
#include <SD.h>
#include <Update.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

#define SD_CS  4
#define BL_PIN 13
#define BL_ALWAYS_ON false   // true = ignore BL_PIN (wire LED to 3V3 instead)
#define SD_HZ  4000000       // SD bus speed; raise to 10000000 if your wiring is solid

// Index order: UP, DOWN, LEFT, RIGHT, SELECT
const uint8_t BTN_PINS[5] = {32, 33, 25, 26, 27};
enum { B_UP = 0, B_DOWN, B_LEFT, B_RIGHT, B_SELECT };

const int W = 160, H = 128;
const int HDR = 16, FTR = 16, ROW_H = 16, ROWS_VIS = 6, MAX_GAMES = 40;

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
const uint16_t C_BG  = RGB(20, 20, 32);
const uint16_t C_HDR = RGB(60, 60, 90);
const uint16_t C_SEL = RGB(0, 90, 170);
const uint16_t C_FTR = RGB(30, 30, 45);

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite spr = TFT_eSprite(&tft);
Preferences prefs;

enum ScanStatus { SCAN_SD_FAIL, SCAN_NO_DIR, SCAN_EMPTY, SCAN_OK };
ScanStatus scanStatus = SCAN_SD_FAIL;

String names[MAX_GAMES];
uint32_t sizes[MAX_GAMES];
int nGames = 0, sel = 0, topIdx = 0;
String slotSig, slotName;    // which game is currently installed in the game slot
uint32_t slotSize = 0;

bool down[5], edge[5], rawPrev[5];
uint32_t rawChange[5], holdStart[5], lastFire[5];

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

bool anyEdge() {
  for (int i = 0; i < 5; i++) if (edge[i]) return true;
  return false;
}

bool fire(int i, uint32_t now) {     // press + auto-repeat when held
  if (edge[i]) {
    holdStart[i] = now;
    lastFire[i] = now;
    return true;
  }
  if (down[i] && (now - holdStart[i]) >= 400 && (now - lastFire[i]) >= 110) {
    lastFire[i] = now;
    return true;
  }
  return false;
}

// ---------------- Helpers ----------------

String shortName(const String& n) {
  String s = n;
  if (s.length() > 4 && s.substring(s.length() - 4).equalsIgnoreCase(".bin")) s = s.substring(0, s.length() - 4);
  if (s.length() > 17) s = s.substring(0, 17);
  return s;
}

void drawHeader(const char* right) {
  spr.fillRect(0, 0, W, HDR, C_HDR);
  spr.setTextDatum(ML_DATUM);
  spr.setTextColor(TFT_WHITE);
  spr.drawString("GAME LOADER", 4, 8, 2);
  if (right && right[0]) {
    spr.setTextDatum(MR_DATUM);
    spr.setTextColor(TFT_LIGHTGREY);
    spr.drawString(right, W - 4, 8, 1);
  }
}

void drawStatus(const char* title, const char* l1, const char* l2, uint16_t color) {
  spr.fillSprite(C_BG);
  drawHeader("");
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(color);
  spr.drawString(title, W / 2, 46, 2);
  spr.setTextColor(TFT_WHITE);
  spr.drawString(l1, W / 2, 70, 1);
  spr.drawString(l2, W / 2, 84, 1);
  spr.pushSprite(0, 0);
}

void showMessage(const char* title, const char* l1, const char* l2, uint16_t color) {
  drawStatus(title, l1, l2, color);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString("press a button", W / 2, 110, 1);
  spr.pushSprite(0, 0);
  while (true) {
    readButtons(millis());
    if (anyEdge()) break;
    delay(10);
  }
}

void drawProgress(const String& name, uint32_t done, uint32_t total) {
  char buf[32];
  spr.fillSprite(C_BG);
  drawHeader("");
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_YELLOW);
  spr.drawString("Installing...", W / 2, 34, 2);
  spr.setTextColor(TFT_WHITE);
  spr.drawString(shortName(name), W / 2, 58, 2);
  spr.drawRect(10, 76, 140, 14, TFT_WHITE);
  int w = (total > 0) ? (int)(136.0f * done / total) : 0;
  spr.fillRect(12, 78, w, 10, TFT_GREEN);
  unsigned pct = (total > 0) ? (unsigned)(100ULL * done / total) : 0;
  snprintf(buf, sizeof(buf), "%u%%   %lu KB", pct, (unsigned long)(done / 1024));
  spr.drawString(buf, W / 2, 106, 2);
  spr.pushSprite(0, 0);
}

// ---------------- SD scan + list ----------------

void scanGames() {
  nGames = 0;
  sel = 0;
  topIdx = 0;
  SD.end();
  if (!SD.begin(SD_CS, SPI, SD_HZ)) { scanStatus = SCAN_SD_FAIL; return; }

  File dir = SD.open("/games");
  if (!dir || !dir.isDirectory()) { scanStatus = SCAN_NO_DIR; return; }

  File f = dir.openNextFile();
  while (f) {
    if (!f.isDirectory()) {
      String n = f.name();
      String low = n;
      low.toLowerCase();
      if (low.endsWith(".bin") && !n.startsWith("._") && nGames < MAX_GAMES) {
        names[nGames] = n;
        sizes[nGames] = f.size();
        nGames++;
      }
    }
    f.close();
    f = dir.openNextFile();
  }
  dir.close();

  for (int i = 1; i < nGames; i++) {                 // sort A-Z
    String n = names[i];
    uint32_t s = sizes[i];
    int j = i - 1;
    while (j >= 0 && names[j].compareTo(n) > 0) {
      names[j + 1] = names[j];
      sizes[j + 1] = sizes[j];
      j--;
    }
    names[j + 1] = n;
    sizes[j + 1] = s;
  }
  scanStatus = nGames ? SCAN_OK : SCAN_EMPTY;
}

void drawList() {
  char buf[16];
  spr.fillSprite(C_BG);
  snprintf(buf, sizeof(buf), "%d games", nGames);
  drawHeader(scanStatus == SCAN_OK ? buf : "");

  spr.setTextDatum(MC_DATUM);
  if (scanStatus == SCAN_SD_FAIL) {
    spr.setTextColor(TFT_RED);
    spr.drawString("SD card not found", W / 2, 50, 2);
    spr.setTextColor(TFT_WHITE);
    spr.drawString("Insert a FAT32 card", W / 2, 72, 1);
    spr.drawString("SELECT = try again", W / 2, 86, 1);
  } else if (scanStatus == SCAN_NO_DIR) {
    spr.setTextColor(TFT_YELLOW);
    spr.drawString("No /games folder", W / 2, 50, 2);
    spr.setTextColor(TFT_WHITE);
    spr.drawString("Create /games on the SD", W / 2, 72, 1);
    spr.drawString("SELECT = re-scan", W / 2, 86, 1);
  } else if (scanStatus == SCAN_EMPTY) {
    spr.setTextColor(TFT_YELLOW);
    spr.drawString("No .bin files", W / 2, 50, 2);
    spr.setTextColor(TFT_WHITE);
    spr.drawString("Copy games into /games", W / 2, 72, 1);
    spr.drawString("SELECT = re-scan", W / 2, 86, 1);
  } else {
    for (int k = 0; k < ROWS_VIS; k++) {
      int idx = topIdx + k;
      if (idx >= nGames) break;
      int y = HDR + k * ROW_H;
      if (idx == sel) spr.fillRect(0, y, W, ROW_H, C_SEL);
      spr.setTextDatum(ML_DATUM);
      spr.setTextColor(TFT_WHITE);
      spr.drawString(shortName(names[idx]), 6, y + 8, 2);
      if (names[idx] == slotName) spr.fillCircle(W - 8, y + 8, 3, TFT_GREEN);   // installed in slot
    }
  }

  spr.fillRect(0, H - FTR, W, FTR, C_FTR);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString("UP/DN pick  SEL play", W / 2, H - 8, 1);
  spr.pushSprite(0, 0);
}

// ---------------- Install + boot ----------------

bool bootToSlot(const String& name) {
  const esp_partition_t* p = esp_ota_get_next_update_partition(NULL);
  if (!p) return false;
  if (esp_ota_set_boot_partition(p) != ESP_OK) return false;
  drawStatus("Starting...", shortName(name).c_str(), "", TFT_GREEN);
  delay(300);
  ESP.restart();
  return true;
}

bool installAndBoot(int i) {
  File f = SD.open("/games/" + names[i], FILE_READ);
  if (!f) {
    showMessage("Can't open file", shortName(names[i]).c_str(), "", TFT_RED);
    return false;
  }
  uint32_t sz = f.size();
  String sig = names[i] + "|" + String(sz) + "|" + String((uint32_t)f.getLastWrite());

  if (sig == slotSig) {                    // this exact file is already in the game slot
    f.close();
    if (bootToSlot(names[i])) return true;
    f = SD.open("/games/" + names[i], FILE_READ);   // slot unusable: fall through and re-install
    if (!f) return false;
  }

  if (sz > slotSize) {
    f.close();
    showMessage("Too big", "Game is larger than", "the game slot", TFT_RED);
    return false;
  }

  prefs.remove("sig");                     // slot is about to change; forget what was in it
  prefs.remove("name");
  slotSig = "";
  slotName = "";

  if (!Update.begin(sz)) {
    char msg[24];
    snprintf(msg, sizeof(msg), "error %d", (int)Update.getError());
    f.close();
    showMessage("Can't start update", msg, "", TFT_RED);
    return false;
  }

  static uint8_t buf[4096];
  uint32_t done = 0;
  drawProgress(names[i], 0, sz);
  while (done < sz) {
    int n = f.read(buf, sizeof(buf));
    if (n <= 0) break;
    if (Update.write(buf, n) != (size_t)n) break;
    done += n;
    if (((done / 4096) & 3) == 0 || done == sz) drawProgress(names[i], done, sz);
  }
  f.close();

  if (done != sz || !Update.end(true)) {
    char msg[24];
    snprintf(msg, sizeof(msg), "error %d", (int)Update.getError());
    Update.abort();
    showMessage("Install failed", msg, (done != sz) ? "SD read/write problem" : "Not a valid app .bin?", TFT_RED);
    return false;
  }

  slotSig = sig;                           // Update.end() already set the game slot as the boot target
  slotName = names[i];
  prefs.putString("sig", sig);
  prefs.putString("name", names[i]);
  drawStatus("Starting...", shortName(names[i]).c_str(), "", TFT_GREEN);
  delay(300);
  ESP.restart();
  return true;
}

// ---------------- Arduino entry points ----------------

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("game loader boot");

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);
  if (!BL_ALWAYS_ON) {
    pinMode(BL_PIN, OUTPUT);
    digitalWrite(BL_PIN, HIGH);
  }
  for (int i = 0; i < 5; i++) {
    pinMode(BTN_PINS[i], INPUT_PULLUP);
    down[i] = edge[i] = rawPrev[i] = false;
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

  // The loader must run from the factory partition and a game slot must exist
  const esp_partition_t* run = esp_ota_get_running_partition();
  const esp_partition_t* slot = esp_ota_get_next_update_partition(NULL);
  bool ok = run && slot && run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY;
  Serial.printf("flash %u KB, running subtype %d, slot size %u\n",
                (unsigned)(ESP.getFlashChipSize() / 1024), run ? (int)run->subtype : -1, slot ? (unsigned)slot->size : 0);
  if (!ok) {
    while (true) showMessage("Bad partitions", "Put partitions.csv in", "this folder + USB upload", TFT_RED);
  }
  slotSize = slot->size;

  prefs.begin("loader", false);
  slotSig = prefs.getString("sig", "");
  slotName = prefs.getString("name", "");

  drawStatus("Reading SD card...", "", "", TFT_WHITE);
  scanGames();
  drawList();
}

void loop() {
  uint32_t now = millis();
  readButtons(now);
  bool redraw = false;

  if (fire(B_UP, now) && sel > 0) { sel--; redraw = true; }
  if (fire(B_DOWN, now) && sel < nGames - 1) { sel++; redraw = true; }
  if (edge[B_LEFT])  { sel = (sel - ROWS_VIS < 0) ? 0 : sel - ROWS_VIS; redraw = true; }
  if (edge[B_RIGHT]) { sel = (sel + ROWS_VIS > nGames - 1) ? nGames - 1 : sel + ROWS_VIS; if (sel < 0) sel = 0; redraw = true; }

  if (edge[B_SELECT]) {
    if (scanStatus == SCAN_OK && nGames > 0) {
      installAndBoot(sel);                 // restarts on success; returns only on failure
    } else {
      drawStatus("Reading SD card...", "", "", TFT_WHITE);
      scanGames();
    }
    redraw = true;
  }

  if (sel < topIdx) topIdx = sel;
  if (sel >= topIdx + ROWS_VIS) topIdx = sel - ROWS_VIS + 1;
  if (redraw) drawList();
}
