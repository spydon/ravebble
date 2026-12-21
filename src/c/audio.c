#include "audio.h"

#include <string.h>

#define N 256       // FFT size: 16 ms at 16 kHz, 62.5 Hz per bin
#define SLOT_MS 20  // onset history has one slot per 20 ms of wall-clock time
#define FRAMES_PER_MIN 3000
#define HIST 200             // 4 s of onset strength for the tempo
#define MIN_LAG 15           // 200 BPM
#define MAX_LAG 50           // 60 BPM
#define MIN_HALF_LAG 17      // the fastest tempo the half-time fix may double to: 176 BPM
#define PRIOR_LAG_X10 234    // 128 BPM, the tempo the octave-error prior favours
#define TEMPO_EVERY 25       // re-estimate twice a second
#define THRESHOLD_FRAMES 25  // adaptive onset threshold over the last 0.5 s
#define MIN_ONSET_GAP 10     // 200 ms
#define MAX_STEP_BACK 4      // slots: queued frames and jitter; bigger steps back are real clock changes
#define BASS_BANDS 6         // below ~400 Hz, weighted double in the flux (kicks)
// Levels are log2 of power in 1/256 steps: 256 is 3 dB.
#define RANGE_Q8 2560  // 30 dB shown between silence and full
// Each band's noise floor is tracked by itself (minimum statistics: falls fast, rises slowly), and
// sound counts once it is this far above it. A fixed floor can't work: on a Pebble Round 2 the mic's
// self-noise peaks about as high as quiet music in the loudest band.
#ifndef NOISE_FALL
#define NOISE_FALL 32  // per frame: follow a quieter level within ~0.6 s
#endif
// Rise 3 dB a minute while quiet (the room got noisier) and 0.3 dB a minute while there is sound,
// so even a nonstop mix isn't learned as noise; pauses pull it down fast.
#define NOISE_RISE_FRAMES 12
#define NOISE_RISE_FRAMES_SOUND 120
// shortcut: margin and level span tuned on one watch; retune if silence still flickers or quiet
// music doesn't register.
#ifndef TOTAL_MARGIN_Q8
#define TOTAL_MARGIN_Q8 256  // 3 dB above the noise floor of the whole spectrum
#endif
// Whole-spectrum self-noise of a Pebble Round 2 mic in a quiet room: 3600..5000, tracked floor ~4050.
#define TOTAL_NOISE_START_Q8 4300
#ifndef NOISE_MARGIN_Q8
#define NOISE_MARGIN_Q8 768  // 9 dB above the noise floor
#endif
#define LEVEL_RANGE_Q8 768    // full loudness 9 dB above the margin
#define CEILING_RELEASE_Q8 4  // per frame: 30 dB in ~13 s
#define ABS(v) ((v) < 0 ? -(v) : (v))
#define MIN(a, b) ((a) < (b) ? (a) : (b))

static int16_t s_cos[N / 2], s_sin[N / 2], s_window[N];
static uint8_t s_edges[AUDIO_BANDS + 1];
static int32_t s_re[N], s_im[N];

static int32_t s_avg_log[AUDIO_BANDS];      // recent level per band, the onset reference
static int32_t s_slow_log[AUDIO_BANDS];     // ~320 ms average: steady enough to find the floor in
static int32_t s_noise[AUDIO_BANDS];        // noise floor per band
static int32_t s_total_avg, s_total_noise;  // the same for the power of the whole spectrum
// The level trackers above outlive audio_reset(): the room's noise doesn't change when capture
// restarts, and relearning it mid-song would take the song for noise.
static bool s_tracking;
static uint32_t s_age;   // frames since tracking started
static bool s_sounding;  // the last frame was above the noise floor
static int32_t s_ceiling;
static uint8_t s_bands[AUDIO_BANDS];
static uint8_t s_level;

static uint16_t s_flux[HIST];
static bool s_heard[HIST];  // false for slots whose frames were dropped
static uint32_t s_frames;   // slots filled since reset
static uint32_t s_first_slot;
static uint32_t s_last_onset;

static uint16_t s_bpm, s_candidate;
static uint8_t s_agree;

static int32_t log2_q8(uint64_t v) {
  if (v == 0) {
    return 0;
  }
  int msb = 63 - __builtin_clzll(v);
  uint32_t frac = msb >= 8 ? (uint32_t)(v >> (msb - 8)) & 0xFF : (uint32_t)(v << (8 - msb)) & 0xFF;
  return msb * 256 + (int32_t)frac;
}

void audio_init(void) {
  // No libm on the watch: rotate a unit vector by 2*pi/N, with cos and sin of the step from Taylor series.
  const double step = 6.283185307179586 / N;
  const double c1 = 1 - step * step / 2 + step * step * step * step / 24;
  const double s1 = step - step * step * step / 6 + step * step * step * step * step / 120;
  double c = 1, s = 0;
  for (int n = 0; n < N; n++) {
    if (n < N / 2) {
      s_cos[n] = (int16_t)(c * 32767);
      s_sin[n] = (int16_t)(s * 32767);
    }
    s_window[n] = (int16_t)((1 - c) * 16383);  // Hann
    double next = c * c1 - s * s1;
    s = s * c1 + c * s1;
    c = next;
  }
  // Log-spaced from bin 1 (62.5 Hz) to bin 128 (8 kHz), at least one bin per band.
  double edge = 1;
  for (int b = 0; b <= AUDIO_BANDS; b++) {
    int e = (int)(edge + 0.5);
    s_edges[b] = b == 0 ? 1 : (uint8_t)(e > s_edges[b - 1] ? e : s_edges[b - 1] + 1);
    edge *= 1.224053543;  // 128^(1/24)
  }
  s_edges[AUDIO_BANDS] = N / 2;
  s_tracking = false;
  s_ceiling = 0;
  audio_reset();
}

void audio_reset(void) {
  memset(s_bands, 0, sizeof(s_bands));
  memset(s_flux, 0, sizeof(s_flux));
  memset(s_heard, 0, sizeof(s_heard));
  s_level = 0;
  s_frames = 0;
  s_last_onset = 0;
  s_bpm = 0;  // a new session finds its own tempo instead of reapplying an old one
  s_candidate = 0;
  s_agree = 0;
}

static void fft(void) {
  for (int i = 1, j = 0; i < N; i++) {
    int bit = N >> 1;
    for (; j & bit; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      int32_t t = s_re[i];
      s_re[i] = s_re[j];
      s_re[j] = t;
      t = s_im[i];
      s_im[i] = s_im[j];
      s_im[j] = t;
    }
  }
  int stage = 0;
  for (int len = 2; len <= N; len <<= 1, stage++) {
    // Halve on every other stage: output is the DFT / 16, at most 2^19, so products fit int64.
    int shift = stage & 1;
    int half = len >> 1, stride = N / len;
    for (int i = 0; i < N; i += len) {
      for (int k = 0; k < half; k++) {
        int64_t wr = s_cos[k * stride], wi = -s_sin[k * stride];
        int a = i + k, b = a + half;
        int32_t xr = (int32_t)((s_re[b] * wr - s_im[b] * wi) >> 15);
        int32_t xi = (int32_t)((s_re[b] * wi + s_im[b] * wr) >> 15);
        s_re[b] = (s_re[a] - xr) >> shift;
        s_im[b] = (s_im[a] - xi) >> shift;
        s_re[a] = (s_re[a] + xr) >> shift;
        s_im[a] = (s_im[a] + xi) >> shift;
      }
    }
  }
}

static uint16_t flux_at(uint32_t frame) { return s_flux[frame % HIST]; }

static uint16_t estimate_tempo(void) {
  int32_t mean = 0, heard = 0;
  for (int i = 0; i < HIST; i++) {
    if (s_heard[i]) {
      mean += s_flux[i];
      heard++;
    }
  }
  if (heard < HIST / 4) {
    return 0;
  }
  mean /= heard;
  static int32_t x[HIST];  // static: app stacks are small
  int64_t energy = 0;
  int32_t held = 0;
  int gap = 0;
  for (int i = 0; i < HIST; i++) {
    uint32_t slot = (s_frames + i) % HIST;  // oldest first
    // A dropped slot holds the last heard value, for two slots at most. Masking it out instead
    // fails when the app drops every other frame, as in the emulator: some lags then never pair
    // two heard slots. Holding longer would smear one sound into a fake rhythm.
    gap = s_heard[slot] ? 0 : gap + 1;
    held = s_heard[slot] ? s_flux[slot] - mean : gap <= 2 ? held : 0;
    x[i] = held;
    energy += (int64_t)x[i] * x[i];
  }
  if (energy < HIST * 64) {
    return 0;  // no rhythm to speak of
  }
  static int64_t ac[2 * MAX_LAG + 2];
  for (int lag = MIN_LAG - 1; lag <= 2 * MAX_LAG + 1; lag++) {
    int64_t sum = 0;
    for (int i = 0; i + lag < HIST; i++) {
      sum += (int64_t)x[i] * x[i + lag];
    }
    ac[lag] = sum * HIST / (HIST - lag);  // unbiased
  }
  static int64_t score[MAX_LAG + 1];
  int best = 0;
  for (int lag = MIN_LAG; lag <= MAX_LAG; lag++) {
    int weight = 2 * PRIOR_LAG_X10 - ABS(10 * lag - PRIOR_LAG_X10);
    if (lag < MIN_HALF_LAG) {
      weight = weight * 3 / 4;  // above 176 BPM is rare: there, double time of 90 BPM is likelier
    }
    // Comb: the true beat period also repeats at twice the lag, its offbeat half does not.
    score[lag] = (ac[lag] + ac[2 * lag] / 2) * weight;
    if (score[lag] > 0 && (best == 0 || score[lag] > score[best])) {
      best = lag;
    }
  }
  if (best == 0) {
    return 0;
  }
  // Keep the current tempo (or its double or half) while it is still most of the periodicity:
  // fills and breaks briefly favour 2:3 periods. Compared on the plain autocorrelation, since the
  // tempo prior would hold on to an old tempo near 128 BPM after a real change.
  if (s_bpm) {
    int current = (FRAMES_PER_MIN + s_bpm / 2) / s_bpm;
    int keep = 0;
    for (int octave = 0; octave < 3; octave++) {
      int centre = octave == 0 ? current : octave == 1 ? current * 2 : current / 2;
      for (int lag = centre - 1; lag <= centre + 1; lag++) {
        if (lag >= MIN_LAG && lag <= MAX_LAG && (keep == 0 || ac[lag] > ac[keep])) {
          keep = lag;
        }
      }
    }
    // Not when the kept lag is three times the new one: a real 2:3 or 3:1 tempo change.
    if (keep && ac[keep] > 0 && ac[keep] * 10 >= ac[best] * 8 && ABS(keep - 3 * best) > 2) {
      best = keep;
    }
  }
  // Dance music: through a speaker with little bass, the snare on 2 and 4 makes half time look
  // strongest. Take the faster octave when it is at least half as periodic, for half times of
  // 88 BPM or less only, so 90-110 BPM songs with offbeat hats aren't doubled.
  int half = ac[best / 2] >= ac[(best + 1) / 2] ? best / 2 : (best + 1) / 2;
  if (best >= 2 * MIN_HALF_LAG && ac[half] * 2 > ac[best] && ac[half] * 5 >= energy) {
    best = half;
  }
  if (best == 0 || ac[best] * 5 < energy) {
    return 0;  // weak periodicity
  }
  // Parabolic interpolation for a sub-frame lag: one frame is ~6 BPM near 128.
  int64_t l = ac[best - 1], m = ac[best], r = ac[best + 1];
  int64_t denominator = l - 2 * m + r;
  int32_t lag_x64 = best * 64;
  if (denominator < 0) {
    int64_t delta = (l - r) * 32 / denominator;
    lag_x64 += (int32_t)(delta > 32 ? 32 : delta < -32 ? -32 : delta);
  }
  lag_x64 = lag_x64 < MIN_LAG * 64 ? MIN_LAG * 64 : lag_x64 > MAX_LAG * 64 ? MAX_LAG * 64 : lag_x64;  // 60..200
  return (uint16_t)((FRAMES_PER_MIN * 64 + lag_x64 / 2) / lag_x64);
}

static bool near(int a, int b) { return ABS(a - b) * 25 <= b; }  // within 4%

// An estimate at twice or half a known tempo is the same beat counted at another level
// (offbeat hi-hats): read it at the known level so the tempo doesn't flip between them.
static int same_octave(int estimate, int reference) {
  if (reference && near(estimate, reference * 2)) {
    return estimate / 2;
  }
  if (reference && near(estimate * 2, reference)) {
    return estimate * 2;
  }
  return estimate;
}

static void update_tempo(int estimate) {
  if (estimate == 0) {
    return;
  }
  // Double the current tempo isn't folded back down: it goes through the candidate check below
  // like any new tempo, so a half-time start can move up, but not on one stray estimate.
  bool faster = s_bpm && estimate * MIN_HALF_LAG <= FRAMES_PER_MIN && near(estimate, s_bpm * 2);
  if (!faster) {
    estimate = same_octave(estimate, s_bpm);
    if (s_bpm && near(estimate, s_bpm)) {
      s_bpm = (uint16_t)((s_bpm * 3 + estimate + 2) / 4);  // follow drift
      // A confirmed tempo wipes a half-built challenger, except double time: half time and double
      // time alternate while a half-time lock moves up, and either agrees with the beat.
      if (!(s_candidate && near(s_candidate, s_bpm * 2))) {
        s_candidate = 0;
        s_agree = 0;
      }
      return;
    }
  }
  // A new tempo must show up three times in a row (1.5 s) before it replaces the old one.
  // The same beat at another octave still agrees, but the latest estimate's octave is kept, so a
  // lone first estimate doesn't decide it.
  if (s_candidate && near(same_octave(estimate, s_candidate), s_candidate)) {
    s_candidate = (uint16_t)estimate;
    if (++s_agree >= 2) {
      s_bpm = s_candidate;
      s_candidate = 0;
      s_agree = 0;
    }
  } else {
    s_candidate = (uint16_t)estimate;
    s_agree = 0;
  }
}

bool audio_process(const int16_t* samples, size_t count, uint32_t now_ms) {
  if (count < N) {
    return false;
  }
  samples += count - N;
  int32_t dc = 0;
  for (int i = 0; i < N; i++) {
    dc += samples[i];
  }
  dc /= N;
  for (int i = 0; i < N; i++) {
    s_re[i] = ((samples[i] - dc) * s_window[i]) >> 14;
    s_im[i] = 0;
  }
  fft();

  int32_t logs[AUDIO_BANDS];
  int32_t loudest = 0;
  uint64_t total = 0;
  for (int b = 0; b < AUDIO_BANDS; b++) {
    uint64_t power = 0;
    for (int k = s_edges[b]; k < s_edges[b + 1]; k++) {
      power += (uint64_t)((int64_t)s_re[k] * s_re[k] + (int64_t)s_im[k] * s_im[k]);
    }
    total += power;
    // Average per bin so wide treble bands don't outshine narrow bass ones.
    logs[b] = log2_q8(power / (uint32_t)(s_edges[b + 1] - s_edges[b]));
    loudest = logs[b] > loudest ? logs[b] : loudest;
  }

  // Automatic gain: the ceiling jumps up to the loudest band and sinks slowly.
  s_ceiling = loudest > s_ceiling ? loudest : s_ceiling - CEILING_RELEASE_Q8;
  int32_t gain_floor = s_ceiling - RANGE_Q8;

  int32_t total_log = log2_q8(total);
  bool start = !s_tracking;
  s_tracking = true;
  s_age++;
  int rise_frames = s_sounding ? NOISE_RISE_FRAMES_SOUND : NOISE_RISE_FRAMES;
  uint32_t flux = 0;
  for (int b = 0; b < AUDIO_BANDS; b++) {
    if (start) {
      // Never start above the mic's own noise (per bin: the whole spectrum's over 128 bins), so
      // starting mid-song still sees the song as sound; it settles onto the real floor from there.
      s_avg_log[b] = s_slow_log[b] = logs[b];
      s_noise[b] = MIN(logs[b] + NOISE_MARGIN_Q8, TOTAL_NOISE_START_Q8 - 7 * 256);
    }
    int32_t gate = s_noise[b] + NOISE_MARGIN_Q8;
    int32_t floor = gate > gain_floor ? gate : gain_floor;
    int32_t v = (logs[b] - floor) * 255 / RANGE_Q8;
    s_bands[b] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    // Spectral flux against a moving average rather than the previous frame, so a frame after
    // dropped ones still compares with something recent. Rises only, above the noise floor.
    int32_t rise = logs[b] - (s_avg_log[b] > floor ? s_avg_log[b] : floor);
    if (rise > 0) {
      flux += (uint32_t)rise * (b < BASS_BANDS ? 2 : 1);
    }
    s_avg_log[b] += (logs[b] - s_avg_log[b]) / 4;
    s_slow_log[b] += (logs[b] - s_slow_log[b]) / 16;
    if (s_slow_log[b] < s_noise[b]) {
      s_noise[b] += (s_slow_log[b] - s_noise[b]) / NOISE_FALL;
    } else if (s_age % rise_frames == 0) {
      s_noise[b]++;
    }
  }
  // Whether there is sound at all comes from the whole spectrum's power: summed over 127 bins it
  // barely fluctuates in noise, unlike any single band, so a small margin tells music from silence.
  if (start) {
    s_total_avg = total_log;
    // Never start above the mic's own noise, so starting mid-song still sees the song as sound.
    s_total_noise =
        total_log + TOTAL_MARGIN_Q8 < TOTAL_NOISE_START_Q8 ? total_log + TOTAL_MARGIN_Q8 : TOTAL_NOISE_START_Q8;
  }
  s_total_avg += (total_log - s_total_avg) / 4;
  if (s_total_avg < s_total_noise) {
    s_total_noise += (s_total_avg - s_total_noise) / NOISE_FALL;
  } else if (s_age % rise_frames == 0) {
    s_total_noise++;
  }
  int32_t above = s_total_avg - s_total_noise - TOTAL_MARGIN_Q8;
  s_sounding = above > 0;
  int32_t above_now = total_log - s_total_noise - TOTAL_MARGIN_Q8;
  int32_t level = above * 255 / LEVEL_RANGE_Q8;
  s_level = (uint8_t)(level < 0 ? 0 : level > 255 ? 255 : level);

  // Timing comes from the clock, not the frame count: a busy app task drops mic frames, which
  // leave empty slots, and frames queued up behind each other share a slot.
  // Nothing above the noise floor: no onset, and nothing for the tempo to lock to.
  uint16_t strength = above_now <= 0 ? 0 : (uint16_t)(flux > 65535 ? 65535 : flux);
  uint32_t slot = now_ms / SLOT_MS;
  uint32_t position = slot - s_first_slot;
  int32_t step = (int32_t)(position - s_frames);  // 0: the next slot; -1: the latest again
  if (s_frames == 0 || step < -MAX_STEP_BACK || step >= HIST) {
    // First frame, or the clock jumped: start over rather than file frames in the wrong slots.
    memset(s_flux, 0, sizeof(s_flux));
    memset(s_heard, 0, sizeof(s_heard));
    s_first_slot = slot;
    s_frames = 0;
    s_last_onset = 0;
    position = 0;
  }
  uint32_t before = s_frames;
  if (s_frames > 0 && step < 0) {
    // Frames queued up behind each other share a slot, and the clock can step back a little:
    // keep the stronger frame in the latest slot.
    uint16_t* current = &s_flux[(s_frames - 1) % HIST];
    if (strength <= *current) {
      return false;
    }
    *current = strength;
  } else {
    while (s_frames < position) {
      s_heard[s_frames % HIST] = false;
      s_flux[s_frames++ % HIST] = 0;
    }
    s_heard[s_frames % HIST] = true;
    s_flux[s_frames++ % HIST] = strength;
  }

  // Onset: a rise well above the recent average, at least MIN_ONSET_GAP after the last one.
  bool onset = false;
  if (s_frames > THRESHOLD_FRAMES + 1) {
    uint32_t sum = 0, heard = 1;
    for (uint32_t f = s_frames - 1 - THRESHOLD_FRAMES; f < s_frames - 1; f++) {
      sum += flux_at(f);
      heard += s_heard[f % HIST];
    }
    uint32_t threshold = sum / heard * 3 / 2 + 256;
    onset = strength > threshold && (s_last_onset == 0 || s_frames - s_last_onset >= MIN_ONSET_GAP);
    if (onset) {
      s_last_onset = s_frames;
    }
  }

  if (s_frames >= HIST && s_frames / TEMPO_EVERY != before / TEMPO_EVERY) {
    update_tempo(estimate_tempo());
  }
  return onset;
}

const uint8_t* audio_bands(void) { return s_bands; }

uint8_t audio_level(void) { return s_level; }

uint16_t audio_bpm(void) { return s_bpm; }
