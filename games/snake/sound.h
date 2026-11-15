// sound.h: piezo buzzer SFX for Snake, classic Nokia-Snake-style bleeps.
//
// Wiring: buzzer +  -> D16, buzzer -  -> GND  (passive piezo buzzer; uses tone()/PWM)
//
// Usage in the game sketch:
//   #include "sound.h"
//   void setup() { sndInit(); ... }
//   void loop()  { sndUpdate(); ... }              // anywhere in loop(), every iteration
//   handleInput(): call sndNoteDownPress() whenever DOWN was just pressed, BEFORE
//                  acting on it, so 3 quick presses toggle mute in any screen.
//   stepSnake(): sndPlaySeq(SND_EAT, SND_EAT_LEN) when an apple is eaten.
//   die():       sndPlaySeq(SND_DIE, SND_DIE_LEN).
//   startGame(): sndPlaySeq(SND_START, SND_START_LEN).
//   pause/resume/select clicks: sndPlaySeq(SND_CLICK, SND_CLICK_LEN).
//
// Sound is OFF by default every boot. Press DOWN three times quickly (within
// SND_TRIPLE_MS) to toggle mute on/off from any screen. A short confirmation
// blip plays only when sound is turned ON (obviously silent when turning it off).

#pragma once
#include <Arduino.h>

#ifndef BUZZER_PIN
#define BUZZER_PIN 16
#endif

// How fast 3 DOWN presses must land to count as the mute-toggle chord.
#ifndef SND_TRIPLE_MS
#define SND_TRIPLE_MS 900
#endif

static bool soundOn = false;   // muted by default, every boot

// ---- tiny note sequencer (non-blocking, so gameplay never stalls for a tune) ----
struct SndNote { uint16_t freq; uint16_t ms; };

// Classic-feel SFX: quick rising blip on eat, descending run on death,
// short clicks for UI, a little fanfare on game start.
static const SndNote SND_EAT[]      = { {1568, 40}, {2093, 70} };
static const SndNote SND_DIE[]      = { {392, 130}, {330, 130}, {262, 160}, {196, 280} };
static const SndNote SND_CLICK[]    = { {900, 25} };
static const SndNote SND_START[]    = { {1046, 60}, {1568, 100} };
static const SndNote SND_MUTE_ON[]  = { {1500, 50}, {2000, 70} };
#define SND_EAT_LEN     (sizeof(SND_EAT)     / sizeof(SndNote))
#define SND_DIE_LEN     (sizeof(SND_DIE)     / sizeof(SndNote))
#define SND_CLICK_LEN   (sizeof(SND_CLICK)   / sizeof(SndNote))
#define SND_START_LEN   (sizeof(SND_START)   / sizeof(SndNote))
#define SND_MUTE_ON_LEN (sizeof(SND_MUTE_ON) / sizeof(SndNote))

static const SndNote* sndSeq = nullptr;
static uint8_t  sndSeqLen   = 0;
static uint8_t  sndSeqIdx   = 0;
static uint32_t sndNoteT0   = 0;

static inline void sndInit() {
  pinMode(BUZZER_PIN, OUTPUT);
  noTone(BUZZER_PIN);
}

// Starts (or overrides) the currently playing note sequence. No-op while muted.
static inline void sndPlaySeq(const SndNote* seq, uint8_t len) {
  if (!soundOn || len == 0) return;
  sndSeq = seq; sndSeqLen = len; sndSeqIdx = 0; sndNoteT0 = millis();
  tone(BUZZER_PIN, seq[0].freq, seq[0].ms);
}

// Call every loop() iteration: advances multi-note sequences without blocking.
static inline void sndUpdate() {
  if (!sndSeq) return;
  if (millis() - sndNoteT0 >= sndSeq[sndSeqIdx].ms) {
    sndSeqIdx++;
    if (sndSeqIdx >= sndSeqLen) { sndSeq = nullptr; return; }
    sndNoteT0 = millis();
    tone(BUZZER_PIN, sndSeq[sndSeqIdx].freq, sndSeq[sndSeqIdx].ms);
  }
}

// Call whenever a fresh DOWN press is detected (any screen). Tracks the last
// three press times and toggles mute when they land inside SND_TRIPLE_MS.
static inline void sndNoteDownPress() {
  static uint32_t t[3] = {0, 0, 0};
  uint32_t now = millis();
  t[0] = t[1];
  t[1] = t[2];
  t[2] = now;
  if (t[0] != 0 && (t[2] - t[0]) < SND_TRIPLE_MS) {
    soundOn = !soundOn;
    t[0] = t[1] = t[2] = 0;                 // consume the chord, don't retrigger
    if (soundOn) {
      noTone(BUZZER_PIN);
      sndPlaySeq(SND_MUTE_ON, SND_MUTE_ON_LEN);   // audible confirmation, only when unmuting
    } else {
      sndSeq = nullptr;
      noTone(BUZZER_PIN);                          // cut off anything mid-play when muting
    }
  }
}
