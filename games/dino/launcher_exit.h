// launcher_exit.h: add to any game so it can return to the permanent game loader.
//
// Hold UP + DOWN + SELECT for 1.5 seconds to go back to the loader.
//
// Usage in a game sketch (keep this file in the same folder as the .ino):
//   #include "launcher_exit.h"
//   void setup() { exitChordAtBoot(); ... }   // first line: lets you escape a crashing game
//   void loop()  { exitChordCheck();  ... }   // first line: works while the game is running
//
// The pins below must match your buttons: UP=32, DOWN=33, SELECT=27.

#pragma once
#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

#ifndef EXIT_HOLD_MS
#define EXIT_HOLD_MS 1500
#endif

static inline bool exitChordHeld() {
  return digitalRead(32) == LOW && digitalRead(33) == LOW && digitalRead(27) == LOW;
}

static inline void goToLauncher() {
  const esp_partition_t* f = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
  if (f) esp_ota_set_boot_partition(f);   // pointing at the factory app = boot the loader next
  ESP.restart();
}

// Call first thing in setup(). Hold the chord while pressing reset/power-on to escape a game
// that crashes shortly after starting.
static inline void exitChordAtBoot() {
  pinMode(32, INPUT_PULLUP);
  pinMode(33, INPUT_PULLUP);
  pinMode(27, INPUT_PULLUP);
  delay(20);
  uint32_t t0 = millis();
  while (exitChordHeld()) {
    if (millis() - t0 > EXIT_HOLD_MS) goToLauncher();
    delay(10);
  }
}

// Call at the top of loop().
static inline void exitChordCheck() {
  static uint32_t since = 0;
  if (!exitChordHeld()) { since = 0; return; }
  if (since == 0) since = millis();
  else if (millis() - since > EXIT_HOLD_MS) goToLauncher();
}
