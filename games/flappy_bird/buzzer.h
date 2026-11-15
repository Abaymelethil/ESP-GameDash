// buzzer.h: piezo buzzer sound effects for the flappy bird game.
//
// Wiring: buzzer +  -> D16, buzzer - -> GND  (change BUZZER_PIN below if needed).
//
// Usage in the game sketch (keep this file in the same folder as the .ino):
//   #include "buzzer.h"
//   void setup() { soundInit(); ... }
//   void loop()  { soundUpdate(); ... }   // call every loop iteration, it's non-blocking
//   soundFlap();    // call when the bird flaps
//   soundScore();   // call when the score increments
//   soundDie();     // call when the bird dies (plays the hit thud + falling run)
//
// Mute: OFF by default. Triple-press the DOWN button within ~0.7s to toggle
// mute on/off; the setting is remembered across power cycles. Feed every
// debounced DOWN-button press edge into soundNoteDownPress() (see pollButtons()
// in the .ino) — it does its own tap counting, independent of normal gameplay input.

#pragma once
#include <Arduino.h>
#include <Preferences.h>

#ifndef BUZZER_PIN
#define BUZZER_PIN 16
#endif

#define SND_MAX_STEPS     10
#define SND_TAP_WINDOW_MS 700    // max gap between taps to still count as the same triple-press

struct SndStep { uint16_t freq; uint16_t ms; };   // freq == 0 means "silence" for that long

static bool     sndMuted = true;     // OFF by default
static SndStep  sndSeq[SND_MAX_STEPS];
static uint8_t  sndLen = 0;
static uint8_t  sndIdx = 0;
static uint32_t sndStepStart = 0;
static bool     sndPlaying = false;

static uint8_t  sndTapCount = 0;
static uint32_t sndTapFirst = 0;

// ---- tiny non-blocking step sequencer (square-wave beeps, no delay() ever) ----
static inline void soundApplyStep() {
  if (sndSeq[sndIdx].freq > 0) tone(BUZZER_PIN, sndSeq[sndIdx].freq);
  else                         noTone(BUZZER_PIN);
  sndStepStart = millis();
}

static inline void soundPlayRaw(const SndStep* steps, uint8_t n) {   // bypasses mute check
  if (n > SND_MAX_STEPS) n = SND_MAX_STEPS;
  for (uint8_t i = 0; i < n; i++) sndSeq[i] = steps[i];
  sndLen = n;
  sndIdx = 0;
  sndPlaying = true;
  soundApplyStep();
}

static inline void soundPlay(const SndStep* steps, uint8_t n) {
  if (sndMuted) return;
  soundPlayRaw(steps, n);
}

// Call every loop() iteration. Advances the current sound effect, if any.
static inline void soundUpdate() {
  if (!sndPlaying) return;
  if (millis() - sndStepStart >= sndSeq[sndIdx].ms) {
    sndIdx++;
    if (sndIdx >= sndLen) {
      noTone(BUZZER_PIN);
      sndPlaying = false;
      return;
    }
    soundApplyStep();
  }
}

// ---- Sound effects, tuned to echo the classic Flappy Bird SFX on a plain piezo buzzer ----
static inline void soundFlap() {                 // quick upward chirp = wing flap
  static const SndStep s[] = { {700, 12}, {950, 10} };
  soundPlay(s, 2);
}
static inline void soundScore() {                 // bright two-note "ding" = passing a pipe
  static const SndStep s[] = { {988, 55}, {0, 15}, {1319, 90} };
  soundPlay(s, 3);
}
static inline void soundDie() {                    // low thud, then a descending run = hit + fall
  static const SndStep s[] = {
    {140, 70}, {0, 15}, {110, 90}, {0, 60},
    {560, 55}, {440, 55}, {330, 55}, {220, 55}, {150, 80}
  };
  soundPlay(s, 9);
}

// ---- Mute persistence (own NVS namespace so it never collides with the game's "flappy" prefs) ----
static inline void soundLoadMute() {
  Preferences p;
  p.begin("flpbuzz", true);            // read-only
  sndMuted = p.getBool("mute", true);  // default: OFF
  p.end();
}
static inline void soundSaveMute() {
  Preferences p;
  p.begin("flpbuzz", false);
  p.putBool("mute", sndMuted);
  p.end();
}

static inline void soundInit() {
  pinMode(BUZZER_PIN, OUTPUT);
  noTone(BUZZER_PIN);
  soundLoadMute();
}

static inline bool soundIsMuted() { return sndMuted; }

// Feed this every debounced DOWN-button press edge (see pollButtons()).
// Three presses within SND_TAP_WINDOW_MS of each other toggles mute.
static inline void soundNoteDownPress() {
  uint32_t now = millis();
  if (sndTapCount == 0 || (now - sndTapFirst) > SND_TAP_WINDOW_MS) {
    sndTapCount = 1;
    sndTapFirst = now;
    return;
  }
  sndTapCount++;
  if (sndTapCount >= 3) {
    sndTapCount = 0;
    sndMuted = !sndMuted;
    soundSaveMute();
    if (!sndMuted) {                                  // confirmation beep, only audible when turning ON
      static const SndStep s[] = { {900, 40}, {0, 30}, {1200, 60} };
      soundPlayRaw(s, 3);
    } else {
      noTone(BUZZER_PIN);
      sndPlaying = false;
    }
  }
}
