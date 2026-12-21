#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Music analysis of 16 kHz mono microphone frames: a log-spaced spectrum, the loudness,
// kick/snare onsets (spectral flux with an adaptive threshold) and the tempo (autocorrelation
// of the onset strength over the last 4 seconds).

#define AUDIO_BANDS 24

void audio_init(void);

// Forget the history, e.g. when capture restarts.
void audio_reset(void);

// Feed one frame (the mic delivers 320 samples, 20 ms) with the time it arrived. Returns true
// when it holds an onset.
bool audio_process(const int16_t* samples, size_t count, uint32_t now_ms);

// Band levels 0..255, bass first.
const uint8_t* audio_bands(void);

// Loudness 0..255.
uint8_t audio_level(void);

// Tempo in BPM, or 0 until the music has a steady beat.
uint16_t audio_bpm(void);
