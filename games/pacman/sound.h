// sound.h: classic-style buzzer sound effects for the Pac-Man ESP32 build.
//
// Hardware: a PASSIVE buzzer on D16 (needs a PWM square wave to make a pitch - an
// active buzzer only buzzes at one fixed tone and won't work here). Wire the other
// buzzer leg to GND.
//
// Usage in the game sketch:
//   #include "sound.h"
//   void setup() { soundInit(); ... }
//   void loop()  {
//     ... readButtons(tNow); ...
//     if (edge[B_DOWN]) soundMuteTap(tNow);   // 3 taps on DOWN within ~0.7s toggles mute
//     ...
//     soundUpdate(tNow, sirenWant);           // call every loop() pass, not just every game frame
//   }
//
// Sound is OFF by default - the player has to triple-tap DOWN once to turn it on, and
// again to turn it back off, from any screen (title, playing, paused, game over).
//
// This is a tiny non-blocking note sequencer built on tone()/noTone(). A real buzzer is
// one voice at a time, so short effects (chomp, eat-ghost, death...) briefly take over
// from the background siren and it resumes automatically once they finish.

#pragma once
#include <Arduino.h>

#ifndef BUZZER_PIN
#define BUZZER_PIN 16
#endif

struct SoundStep { uint16_t freq; uint16_t ms; };   // freq 0 = rest; {0,0} terminates a sequence

// Short chiptune stand-ins for the classic arcade cues - not a transcription of the
// original score, just quick blips/glissandos in the same spirit, sized for a tiny buzzer.
const SoundStep SND_CHOMP1[]     = {{240, 35}, {0, 0}};
const SoundStep SND_CHOMP2[]     = {{480, 35}, {0, 0}};
const SoundStep SND_POWER[]      = {{760, 60}, {600, 60}, {500, 60}, {400, 60}, {0, 0}};
const SoundStep SND_EATGHOST[]   = {{300, 40}, {500, 40}, {700, 40}, {950, 60}, {0, 0}};
const SoundStep SND_DEATH[]      = {{900, 120}, {700, 120}, {520, 120}, {400, 120}, {300, 150}, {220, 150}, {150, 260}, {0, 0}};
const SoundStep SND_EXTRALIFE[]  = {{523, 80}, {659, 80}, {784, 80}, {1047, 170}, {0, 0}};
const SoundStep SND_FRUIT[]      = {{600, 50}, {900, 90}, {0, 0}};
const SoundStep SND_START[]      = {{392, 120}, {523, 120}, {659, 120}, {784, 220}, {0, 0}};
const SoundStep SND_LEVELCLEAR[] = {{523, 70}, {659, 70}, {784, 70}, {1047, 70}, {784, 70}, {1047, 200}, {0, 0}};

bool soundOn = false;   // muted by default

static const SoundStep* curSeq = nullptr;
static uint8_t  curIdx = 0, curPriority = 0;
static uint32_t curEnd = 0;
static bool     chompToggle = false;

// ---- background siren: a quiet idle warble that fills the gaps between effects ----
static bool     sirenActive = false;
static bool     sirenHi = false;
static uint32_t sirenNext = 0;

static inline void soundInit() {
  pinMode(BUZZER_PIN, OUTPUT);
  noTone(BUZZER_PIN);
}

// Queue a short effect. An effect already playing only gets interrupted by one of
// equal or higher priority (e.g. a dot-chomp can't cut off the death wail).
static inline void playSeq(const SoundStep* seq, uint8_t priority, uint32_t now) {
  if (!soundOn) return;
  if (curSeq && curPriority > priority) return;
  curSeq = seq; curIdx = 0; curPriority = priority; curEnd = now;
}

static inline void soundChomp(uint32_t now) {
  chompToggle = !chompToggle;
  playSeq(chompToggle ? SND_CHOMP1 : SND_CHOMP2, 1, now);
}

// Call whenever DOWN gets a fresh press edge, from any screen. Three taps inside
// ~0.7s flips mute on/off; slower taps don't count.
static inline void soundMuteTap(uint32_t now) {
  static uint32_t tapT[3] = {0, 0, 0};
  static uint8_t  tapN = 0;
  tapT[0] = tapT[1]; tapT[1] = tapT[2]; tapT[2] = now;
  tapN++;
  if (tapN < 3) return;
  tapN = 0;
  if (now - tapT[0] <= 700) {
    soundOn = !soundOn;
    curSeq = nullptr; curPriority = 0;
    sirenActive = false;
    noTone(BUZZER_PIN);
  }
}

// Call every loop() pass (not just every game frame) so note timing stays tight.
// sirenWant: true while the background siren should hum (state==ST_PLAY, not frightened).
static inline void soundUpdate(uint32_t now, bool sirenWant) {
  if (!soundOn) return;

  if (curSeq && now >= curEnd) {
    SoundStep s = curSeq[curIdx];
    if (s.freq == 0 && s.ms == 0) {
      curSeq = nullptr; curPriority = 0;
      noTone(BUZZER_PIN);
    } else {
      if (s.freq) tone(BUZZER_PIN, s.freq); else noTone(BUZZER_PIN);
      curEnd = now + s.ms;
      curIdx++;
    }
  }
  if (curSeq) { sirenActive = false; return; }   // an effect is still playing - let it finish

  if (sirenWant) {
    if (!sirenActive || now >= sirenNext) {
      sirenHi = !sirenHi;
      tone(BUZZER_PIN, sirenHi ? 220 : 180);
      sirenNext = now + 220;
    }
    sirenActive = true;
  } else if (sirenActive) {
    noTone(BUZZER_PIN);
    sirenActive = false;
  }
}
