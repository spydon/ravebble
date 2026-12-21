#include <pebble.h>

#include "audio.h"

#define W PBL_DISPLAY_WIDTH
#define H PBL_DISPLAY_HEIGHT
#define CX (W / 2)
#define CY (H / 2)
#define RADIUS (CX < CY ? CX : CY)
#define QW (CX + 1)
#define QH (CY + 1)
#define ABS(v) ((v) < 0 ? -(v) : (v))
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

#define FRAME_MS 33
#define NUM_STARS 90
#define NUM_WAVES 6
#define NUM_RINGS 8
#define MAX_TAPS 5
#define OVERLAY_MS 1500
#define DROP_BEATS 8
#define AUTO_INTERVAL_MS 15000

#define BALL_RADIUS 92
#define BALL_SIZE (BALL_RADIUS + 1)
#define FIRE_ROWS 64
#define FIRE_ANGLES 256
#define NUM_BLOBS 5
#define NUM_SEEDS 10
#define NUM_BARS 24

#define PERSIST_MODE 1
#define PERSIST_PALETTE 2
#define PERSIST_BPM 3
#define PERSIST_AUTO 4
#define PERSIST_MIC 5

enum {
  MODE_PLASMA,
  MODE_TUNNEL,
  MODE_DISCO,
  MODE_KALEIDO,
  MODE_INFERNO,
  MODE_MOIRE,
  MODE_METABALLS,
  MODE_LASERS,
  MODE_VORONOI,
  MODE_WARP,
  MODE_TESSERACT,
  MODE_RINGS,
  MODE_SPECTRUM,
  MODE_BPM,  // last: auto mode skips it
  MODE_COUNT
};

static const char* const MODE_NAMES[MODE_COUNT] = {"PLASMA",    "TUNNEL",    "DISCO",    "KALEIDO", "INFERNO",
                                                   "MOIRE",     "METABALLS", "LASERS",   "VORONOI", "WARP",
                                                   "TESSERACT", "RINGS",     "SPECTRUM", "BPM"};

typedef struct {
  uint8_t r, g, b;
} Rgb;

typedef struct {
  const char* name;
  uint8_t count;
  Rgb stops[6];
} Palette;

static const Palette PALETTES[] = {
    {"NEON", 4, {{255, 0, 255}, {0, 255, 255}, {0, 0, 170}, {255, 0, 85}}},
    {"ACID", 4, {{0, 0, 0}, {0, 255, 0}, {255, 255, 0}, {255, 0, 255}}},
    {"LASER", 4, {{0, 0, 0}, {0, 0, 255}, {0, 255, 255}, {255, 255, 255}}},
    {"FIRE", 4, {{0, 0, 0}, {255, 0, 0}, {255, 170, 0}, {255, 255, 85}}},
    {"ULTRAVIOLET", 4, {{0, 0, 85}, {170, 0, 255}, {255, 0, 170}, {0, 255, 255}}},
    {"RAINBOW", 6, {{255, 0, 0}, {255, 255, 0}, {0, 255, 0}, {0, 255, 255}, {0, 0, 255}, {255, 0, 255}}},
};
#define PALETTE_COUNT ((int)ARRAY_LENGTH(PALETTES))

static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

typedef struct {
  int16_t x, y, z;
} Star;

typedef struct {
  int16_t x, y, r;
  bool alive;
} Wave;

typedef struct {
  int16_t r;
  uint8_t color;
  bool alive;
} Ring;

static Window* s_window;
static Layer* s_canvas;
static AppTimer* s_timer;

static uint8_t s_sin[256];
static uint8_t s_qrad[QH][QW];
static uint8_t s_qang[QH][QW];
static uint8_t s_depth[256];
static uint8_t s_dither[16][256];
static uint8_t s_bright[256];
static uint8_t s_glow[16][256];
static uint8_t s_xterm[W];
static uint8_t s_line[W / 2 + 1];
static uint8_t s_cool[256];
static uint8_t s_blob_map[256];

static union {
  struct {
    uint8_t lon[BALL_SIZE][BALL_SIZE];
    uint8_t lat[BALL_SIZE][BALL_SIZE];
    uint8_t shade[BALL_SIZE][BALL_SIZE];
  } disco;
  uint8_t fire[FIRE_ROWS][FIRE_ANGLES];
} s_scratch;

static int s_blob_x[NUM_BLOBS], s_blob_y[NUM_BLOBS];
static uint32_t s_blob_strength[NUM_BLOBS];
static int s_seed_x[NUM_SEEDS], s_seed_y[NUM_SEEDS];
static uint16_t s_seed_gap[NUM_SEEDS][NUM_SEEDS];
static uint8_t s_lit_seed;
static uint8_t s_beat_seed;
static uint8_t s_bars[NUM_BARS];
static uint8_t s_peaks[NUM_BARS];
static uint32_t s_random = 0x9E3779B9;

static Star s_stars[NUM_STARS];
static Wave s_waves[NUM_WAVES];
static Ring s_rings[NUM_RINGS];

static int s_mode;
static int s_palette;
static bool s_auto = true;
static uint32_t s_auto_since;
static uint16_t s_bpm = 128;
static bool s_mic_wanted = true;
static bool s_mic_live;
static uint16_t s_audio_bpm;   // the tracker's last tempo we applied, so a tapped tempo isn't undone
static uint8_t s_music = 255;  // how much music the mic hears, 0..255; full when not listening
static int s_music_x16;        // its one-second average, in 1/16
static bool s_playing = true;
static int s_built_music = -1;  // the s_music the palette was last built for
static uint8_t s_kick;

static time_t s_start_s;
static uint32_t s_now;
static uint32_t s_beat_origin;
static uint32_t s_last_beat;
static uint32_t s_beats_total;
static uint8_t s_phase;
static uint8_t s_pulse;
static uint32_t s_t;
static uint32_t s_time_fixed;
static uint32_t s_time_fine;
static uint32_t s_speed;
static uint32_t s_last_tick;
static uint32_t s_frame_ms = FRAME_MS;
static uint32_t s_drop_until;
static uint32_t s_last_drag_wave;

static uint32_t s_taps[MAX_TAPS];
static int s_tap_count;

static uint32_t s_overlay_until;
static char s_overlay_text[24];

static uint32_t now_ms(void) {
  time_t seconds;
  uint16_t millis;
  time_ms(&seconds, &millis);
  uint32_t now = (uint32_t)(seconds - s_start_s) * 1000 + millis;
  // In the emulator time_ms() reads a whole second behind for part of every second (the
  // milliseconds wrap before the seconds tick): put that second back, and hold through any other
  // small step back. Bigger steps are real clock changes and pass.
  static uint32_t s_latest;
  int32_t back = (int32_t)(s_latest - now);
  if (back > 0 && back < 2000) {
    if (back >= 850 && back <= 1050) {
      now += 1000;
    }
    if ((int32_t)(now - s_latest) < 0) {
      return s_latest;
    }
  }
  s_latest = now;
  return now;
}

static bool is_drop(void) { return s_now < s_drop_until; }

static GColor bright_color(uint8_t index) { return (GColor){.argb = s_bright[index]}; }

static GColor glow_color(uint8_t index) { return (GColor){.argb = s_glow[1][index]}; }

static uint8_t next_random(void) {
  s_random = s_random * 1664525u + 1013904223u;
  return s_random >> 24;
}

static void show_overlay(const char* text) {
  s_now = now_ms();  // some callers run before tick() has refreshed it
  strncpy(s_overlay_text, text, sizeof(s_overlay_text) - 1);
  s_overlay_text[sizeof(s_overlay_text) - 1] = '\0';
  s_overlay_until = s_now + OVERLAY_MS;
}

static uint32_t isqrt(uint32_t value) {
  uint32_t result = 0;
  uint32_t bit = 1u << 30;
  while (bit > value) {
    bit >>= 2;
  }
  while (bit) {
    if (value >= result + bit) {
      value -= result + bit;
      result = (result >> 1) + bit;
    } else {
      result >>= 1;
    }
    bit >>= 2;
  }
  return result;
}

static uint8_t quantize(int value, int threshold) {
  int level = (value * 3 + threshold) >> 8;
  return level > 3 ? 3 : level;
}

static uint8_t pack_color(int r, int g, int b, int threshold) {
  return 0xC0 | (quantize(r, threshold) << 4) | (quantize(g, threshold) << 2) | quantize(b, threshold);
}

static Rgb mix(Rgb from, Rgb to, int fraction) {
  return (Rgb){from.r + (to.r - from.r) * fraction / 256, from.g + (to.g - from.g) * fraction / 256,
               from.b + (to.b - from.b) * fraction / 256};
}

static Rgb palette_rgb(int index) {
  const Palette* palette = &PALETTES[s_palette];
  int position = (index & 0xFF) * palette->count;
  int segment = position >> 8;
  return mix(palette->stops[segment], palette->stops[(segment + 1) % palette->count], position & 0xFF);
}

static Rgb brighten(Rgb color) {
  int peak = MAX(color.r, MAX(color.g, color.b));
  if (peak < 40) {
    return (Rgb){255, 255, 255};
  }
  return (Rgb){color.r * 255 / peak, color.g * 255 / peak, color.b * 255 / peak};
}

static Rgb glow_rgb(int index, Rgb low, Rgb high) {
  const Rgb black = {0, 0, 0};
  const Rgb white = {255, 255, 255};
  if (index < 100) {
    return mix(black, low, index * 256 / 100);
  }
  if (index < 190) {
    return mix(low, high, (index - 100) * 256 / 90);
  }
  return mix(high, white, (index - 190) * 256 / 66);
}

static Rgb dim(Rgb color, int brightness) {
  return (Rgb){color.r * brightness / 256, color.g * brightness / 256, color.b * brightness / 256};
}

static void build_palette(void) {
  // Without music the colors fade to 30%, so music starting is obvious.
  int brightness = 77 + 179 * s_music / 255;
  Rgb low = brighten(palette_rgb(48));
  Rgb high = brighten(palette_rgb(176));
  for (int i = 0; i < 256; i++) {
    Rgb color = dim(palette_rgb(i), brightness);
    Rgb glow = dim(glow_rgb(i, low, high), brightness);
    for (int d = 0; d < 16; d++) {
      int threshold = BAYER[d] * 16 + 8;
      s_dither[d][i] = pack_color(color.r, color.g, color.b, threshold);
      s_glow[d][i] = pack_color(glow.r, glow.g, glow.b, threshold);
    }
    Rgb bright = dim(brighten(palette_rgb(i)), brightness);
    s_bright[i] = pack_color(bright.r, bright.g, bright.b, 128);
  }
}

static void build_disco(void) {
  const int radius_squared = BALL_RADIUS * BALL_RADIUS;
  for (int y = 0; y < BALL_SIZE; y++) {
    int latitude = atan2_lookup(y, isqrt(MAX(0, radius_squared - y * y))) >> 8;
    for (int x = 0; x < BALL_SIZE; x++) {
      int distance_squared = x * x + y * y;
      if (distance_squared >= radius_squared) {
        s_scratch.disco.shade[y][x] = 0;
        continue;
      }
      int z = isqrt(radius_squared - distance_squared);
      s_scratch.disco.shade[y][x] = 40 + z * 215 / BALL_RADIUS;
      s_scratch.disco.lon[y][x] = atan2_lookup(x, z) >> 8;
      s_scratch.disco.lat[y][x] = latitude;
    }
  }
}

static void build_tables(void) {
  for (int i = 0; i < 256; i++) {
    s_sin[i] = 128 + sin_lookup(i * TRIG_MAX_ANGLE / 256) * 127 / TRIG_MAX_RATIO;
    s_depth[i] = (uint8_t)(5600 / (i + 4));
  }
  for (int y = 0; y < QH; y++) {
    for (int x = 0; x < QW; x++) {
      uint32_t radius = isqrt(x * x + y * y);
      s_qrad[y][x] = radius > 255 ? 255 : radius;
      s_qang[y][x] = atan2_lookup(y, x) >> 8;
    }
  }
  for (int i = 0; i < 256; i++) {
    s_cool[i] = rand() % 13;
    if (i < 130) {
      s_blob_map[i] = i * i / 171;
    } else if (i < 150) {
      s_blob_map[i] = 255;
    } else {
      s_blob_map[i] = 120 + ((i >> 2) & 15) * 4;
    }
  }
}

static void respawn_star(Star* star, bool anywhere) {
  star->x = (rand() % 2048) - 1024;
  star->y = (rand() % 2048) - 1024;
  star->z = anywhere ? 64 + rand() % 960 : 1024;
}

static void spawn_wave(int x, int y) {
  for (int i = 0; i < NUM_WAVES; i++) {
    if (!s_waves[i].alive) {
      s_waves[i] = (Wave){.x = x, .y = y, .r = 4, .alive = true};
      return;
    }
  }
}

static void spawn_ring(void) {
  for (int i = 0; i < NUM_RINGS; i++) {
    if (!s_rings[i].alive) {
      s_rings[i] = (Ring){.r = 0, .color = s_beats_total * 37, .alive = true};
      return;
    }
  }
}

static void enter_mode(void) {
  if (s_mode == MODE_DISCO) {
    build_disco();
  } else if (s_mode == MODE_INFERNO) {
    memset(s_scratch.fire, 0, sizeof(s_scratch.fire));
  }
}

static void set_mode(int mode) {
  s_mode = (mode + MODE_COUNT) % MODE_COUNT;
  s_auto_since = s_now;
  enter_mode();
  show_overlay(MODE_NAMES[s_mode]);
}

static void set_palette(int palette) {
  s_palette = (palette + PALETTE_COUNT) % PALETTE_COUNT;
  build_palette();
}

static void on_beat(void) {
  if (!s_playing) {
    return;  // no beat effects or auto switching in silence
  }
  s_beats_total++;
  spawn_ring();
  s_lit_seed = next_random() % NUM_SEEDS;
  s_beat_seed = next_random();
  if (!s_auto) {
    return;
  }
  // Auto mode stays on the BPM counter once chosen, and never cycles onto it.
  if (s_mode != MODE_BPM && s_now - s_auto_since >= AUTO_INTERVAL_MS) {
    set_palette(s_palette + 1);
    set_mode(s_mode + 1 == MODE_BPM ? 0 : s_mode + 1);
  }
}

static void update_beat(void) {
  if ((int32_t)(s_now - s_beat_origin) < 0) {
    // The clock stepped back past the origin: restart the beat here rather than underflow.
    s_beat_origin = s_now;
    s_last_beat = 0;
  }
  uint32_t elapsed = s_now - s_beat_origin;
  uint64_t position = (uint64_t)elapsed * s_bpm * 256 / 60000;
  uint32_t beat = (uint32_t)(position >> 8);
  s_phase = position & 0xFF;
  const int attack = 48;
  if (s_phase < attack) {
    s_pulse = 255 - s_sin[(uint8_t)(s_phase * 128 / attack + 64)];
  } else {
    s_pulse = s_sin[(uint8_t)((s_phase - attack) * 128 / (255 - attack) + 64)];
  }
  if (s_mic_live) {
    s_pulse = s_playing ? MAX(s_kick, s_pulse * audio_level() / 255) : 0;
  }
  // Forward only: a nudge of the beat origin must not replay a beat.
  if (beat > s_last_beat) {
    s_last_beat = beat;
    on_beat();
  }
}

static int32_t motion(uint32_t rate) { return (int32_t)((s_time_fixed * rate) >> 8); }

static int per_frame(int amount) { return amount * (int)s_frame_ms / FRAME_MS; }

static void update_stars(void) {
  int speed = per_frame(10 * (int)s_speed / (int)(23 * 16));
  for (int i = 0; i < NUM_STARS; i++) {
    Star* star = &s_stars[i];
    star->z -= speed;
    if (star->z < 16) {
      respawn_star(star, false);
    }
  }
}

static void update_fire(void) {
  int swirl = ((int)s_sin[(uint8_t)(s_t >> 1)] - 128) >> 6;
  uint8_t offset = motion(3);
  for (int r = FIRE_ROWS - 1; r >= 2; r--) {
    const uint8_t* below = s_scratch.fire[r - 1];
    const uint8_t* below2 = s_scratch.fire[r - 2];
    uint8_t* out = s_scratch.fire[r];
    uint8_t noise = r * 29 + offset;
    for (int a = 0; a < FIRE_ANGLES; a++) {
      int source = (a + swirl) & (FIRE_ANGLES - 1);
      int sum = below[(source - 1) & (FIRE_ANGLES - 1)] + below[source] + below[(source + 1) & (FIRE_ANGLES - 1)] +
                below2[source];
      int value = (sum >> 2) - s_cool[(uint8_t)(noise + a)];
      out[a] = value < 0 ? 0 : value;
    }
  }
  int base = 120 + (s_pulse >> 1) + (is_drop() ? 60 : 0);
  for (int a = 0; a < FIRE_ANGLES; a++) {
    int tongue = s_sin[(uint8_t)(a * 6 + motion(4))] >> 2;
    int value = base + tongue + (next_random() >> 2);
    s_scratch.fire[0][a] = s_scratch.fire[1][a] = MIN(255, value);
  }
}

static void update_spectrum(void) {
  int decay = per_frame(9);
  int fall = per_frame(3);
  for (int i = 0; i < NUM_BARS; i++) {
    int base = (s_sin[(uint8_t)(i * 37 + motion(5))] + s_sin[(uint8_t)(i * 11 - motion(7))]) >> 2;
    int weight = NUM_BARS - i;
    int target = base * (40 + 2 * weight) / 88 + s_pulse * weight / NUM_BARS * 2 / 3;
    target = !s_mic_live ? MIN(255, target) : s_playing ? audio_bands()[i] : 0;
    s_bars[i] = target > s_bars[i] ? target : MAX(target, s_bars[i] - decay);
    s_peaks[i] = s_bars[i] > s_peaks[i] ? s_bars[i] : MAX(s_bars[i], s_peaks[i] - fall);
  }
}

static void update_effects(void) {
  for (int i = 0; i < NUM_WAVES; i++) {
    if (s_waves[i].alive) {
      s_waves[i].r += per_frame(7);
      s_waves[i].alive = s_waves[i].r < 260;
    }
  }
  for (int i = 0; i < NUM_RINGS; i++) {
    if (s_rings[i].alive) {
      s_rings[i].r += per_frame(4);
      s_rings[i].alive = s_rings[i].r < 190;
    }
  }
  if (s_mode == MODE_WARP) {
    update_stars();
  } else if (s_mode == MODE_INFERNO) {
    update_fire();
    update_fire();
  } else if (s_mode == MODE_SPECTRUM) {
    update_spectrum();
  }
}

static void tick(void* context) {
  s_timer = app_timer_register(FRAME_MS, tick, NULL);
  s_now = now_ms();
  uint32_t elapsed = s_now - s_last_tick;
  s_frame_ms = elapsed > 100 ? 100 : elapsed;
  s_last_tick = s_now;
  s_kick = MAX(0, (int)s_kick - per_frame(20));
  update_beat();
  // Motion slows to ~10% without music.
  int32_t target = 23 * 16 * s_bpm / 128 * (is_drop() ? 2 : 1) * (26 + 230 * s_music / 255) / 256;
  if (s_speed == 0) {
    s_speed = target;
  }
  s_speed += (target - (int32_t)s_speed) * (int32_t)s_frame_ms / 400;
  s_time_fine += s_frame_ms * s_speed;
  s_time_fixed = s_time_fine >> 4;
  s_t = s_time_fixed >> 8;
  update_effects();
  layer_mark_dirty(s_canvas);
}

typedef void (*RowRenderer)(uint8_t* row, int y, int x0, int x1);
typedef void (*HalfSampler)(uint8_t* out, int y, int column0, int column1);

static uint8_t s_shift;
static uint8_t s_t1, s_t2, s_t3, s_t4;
static int s_c1x, s_c1y, s_c2x, s_c2y;

static inline uint8_t full_angle(int dx, int dy, uint8_t quadrant_angle) {
  if (dx >= 0) {
    return dy >= 0 ? quadrant_angle : (uint8_t)(256 - quadrant_angle);
  }
  return dy >= 0 ? (uint8_t)(128 - quadrant_angle) : (uint8_t)(128 + quadrant_angle);
}

static void plasma_row(uint8_t* row, int y, int x0, int x1) {
  const uint8_t* dither = s_dither[(y & 3) * 4];
  const uint8_t* radius = s_qrad[ABS(y - CY)];
  int y_term = s_sin[(uint8_t)(y * 2 - s_t2)];
  for (int x = x0; x <= x1; x++) {
    int value = s_xterm[x] + y_term + s_sin[(uint8_t)(x + y + s_t3)] + s_sin[(uint8_t)(radius[ABS(x - CX)] * 4 - s_t4)];
    uint8_t index = (value >> 2) + s_shift;
    row[x] = dither[(x & 3) * 256 + index];
  }
}

static void tunnel_row(uint8_t* row, int y, int x0, int x1) {
  const uint8_t* dither = s_dither[(y & 3) * 4];
  int dy = y - CY;
  const uint8_t* radius = s_qrad[ABS(dy)];
  const uint8_t* angle = s_qang[ABS(dy)];
  int hole = 16 + (s_pulse >> 4);
  for (int x = x0; x <= x1; x++) {
    int dx = x - CX;
    int ax = ABS(dx);
    uint8_t r = radius[ax];
    if (r < hole) {
      row[x] = GColorBlackARGB8;
      continue;
    }
    uint8_t depth = s_depth[r];
    uint8_t u = depth + s_t1;
    uint8_t v = full_angle(dx, dy, angle[ax]) + (depth >> 1) + s_t2;
    uint8_t checker = ((u >> 5) ^ (v >> 5)) & 1;
    uint8_t index = u + (checker ? 128 : 0) + s_shift;
    row[x] = dither[(x & 3) * 256 + index];
  }
}

static void kaleido_row(uint8_t* row, int y, int x0, int x1) {
  const uint8_t* dither = s_dither[(y & 3) * 4];
  int dy = y - CY;
  const uint8_t* radius = s_qrad[ABS(dy)];
  const uint8_t* angle = s_qang[ABS(dy)];
  for (int x = x0; x <= x1; x++) {
    int dx = x - CX;
    int ax = ABS(dx);
    uint8_t a = full_angle(dx, dy, angle[ax]) + s_t4;
    uint8_t segment = a & 31;
    if (a & 32) {
      segment = 31 - segment;
    }
    uint8_t r = radius[ax];
    int value = s_sin[(uint8_t)(segment * 8 + s_t1)] + s_sin[(uint8_t)(r * 3 - s_t2)] +
                s_sin[(uint8_t)(segment * 5 + r * 2 + s_t3)];
    uint8_t index = ((value * 85) >> 8) + s_shift;
    row[x] = dither[(x & 3) * 256 + index];
  }
}

static void moire_row(uint8_t* row, int y, int x0, int x1) {
  const uint8_t* dither = s_dither[(y & 3) * 4];
  int dy1 = y - s_c1y;
  int dy2 = y - s_c2y;
  int dy1_squared = dy1 * dy1;
  int dy2_squared = dy2 * dy2;
  for (int x = x0; x <= x1; x++) {
    int dx1 = x - s_c1x;
    int dx2 = x - s_c2x;
    int d1 = (dx1 * dx1 + dy1_squared) >> 8;
    int d2 = (dx2 * dx2 + dy2_squared) >> 8;
    uint8_t index = (((d1 ^ d2) & 7) << 5) + (uint8_t)(d1 + s_shift);
    row[x] = dither[(x & 3) * 256 + index];
  }
}

static uint8_t s_disco_rotation;
static uint8_t s_sparkle;

static uint8_t s_ray_rotation;
static uint8_t s_ray_level;

static void disco_row(uint8_t* row, int y, int x0, int x1) {
  int dy = y - CY;
  int ay = ABS(dy);
  bool ball_row = ay < BALL_RADIUS;
  const uint8_t* glow = s_glow[(y & 3) * 4];
  const uint8_t* angle = s_qang[ay];
  const uint8_t* shade_row = s_scratch.disco.shade[MIN(ay, BALL_RADIUS)];
  const uint8_t* lon_row = s_scratch.disco.lon[MIN(ay, BALL_RADIUS)];
  const uint8_t* lat_row = s_scratch.disco.lat[MIN(ay, BALL_RADIUS)];
  const uint8_t* highlight_row = s_qrad[ball_row ? ABS(dy + 34) : 0];
  for (int x = x0; x <= x1; x++) {
    int dx = x - CX;
    int ax = ABS(dx);
    int shade = ball_row && ax < BALL_SIZE ? shade_row[ax] : 0;
    if (!shade) {
      uint8_t a = full_angle(dx, dy, angle[ax]) + s_ray_rotation;
      row[x] = (a & 31) < 11 ? glow[(x & 3) * 256 + s_ray_level + ((a >> 5) & 1) * 30] : GColorBlackARGB8;
      continue;
    }
    int lon = dx < 0 ? -lon_row[ax] : lon_row[ax];
    int lat = dy < 0 ? -lat_row[ax] : lat_row[ax];
    uint8_t u = lon + s_disco_rotation;
    uint8_t v = lat + 64;
    int level;
    if ((u & 7) == 0 || (v & 7) == 0) {
      level = shade >> 3;
    } else {
      uint32_t tile = (u >> 3) | ((v >> 3) << 5);
      uint8_t hash = (tile * 2654435761u) >> 24;
      level = (shade * (96 + (hash & 127))) >> 8;
      int highlight = highlight_row[ABS(dx + 34)];
      if (highlight < 36) {
        level += (36 - highlight) * 5;
      }
      if ((uint8_t)(hash + s_sparkle) < 6) {
        level = 255;
      }
      level = MIN(255, level);
    }
    row[x] = glow[(x & 3) * 256 + level];
  }
}

static void inferno_row(uint8_t* row, int y, int x0, int x1) {
  const uint8_t* glow = s_glow[(y & 3) * 4];
  int dy = y - CY;
  const uint8_t* radius = s_qrad[ABS(dy)];
  const uint8_t* angle = s_qang[ABS(dy)];
  for (int x = x0; x <= x1; x++) {
    int dx = x - CX;
    int ax = ABS(dx);
    int ring = MIN(FIRE_ROWS - 1, radius[ax] >> 1);
    uint8_t heat = s_scratch.fire[ring][full_angle(dx, dy, angle[ax])];
    row[x] = glow[(x & 3) * 256 + heat];
  }
}

static void metaball_sampler(uint8_t* out, int y, int column0, int column1) {
  int dy_squared[NUM_BLOBS];
  for (int i = 0; i < NUM_BLOBS; i++) {
    int dy = y - s_blob_y[i];
    dy_squared[i] = dy * dy + 48;
  }
  for (int column = column0; column <= column1; column++) {
    int x = column * 2 + 1;
    uint32_t field = 0;
    for (int i = 0; i < NUM_BLOBS; i++) {
      int dx = x - s_blob_x[i];
      field += s_blob_strength[i] / (uint32_t)(dx * dx + dy_squared[i]);
    }
    out[column] = s_blob_map[MIN(255, field)];
  }
}

static void voronoi_sampler(uint8_t* out, int y, int column0, int column1) {
  int dy_squared[NUM_SEEDS];
  for (int i = 0; i < NUM_SEEDS; i++) {
    int dy = y - s_seed_y[i];
    dy_squared[i] = dy * dy;
  }
  for (int column = column0; column <= column1; column++) {
    int x = column * 2 + 1;
    int nearest = INT32_MAX;
    int second = INT32_MAX;
    int nearest_index = 0;
    int second_index = 1;
    for (int i = 0; i < NUM_SEEDS; i++) {
      int dx = x - s_seed_x[i];
      int distance = dx * dx + dy_squared[i];
      if (distance < nearest) {
        second = nearest;
        second_index = nearest_index;
        nearest = distance;
        nearest_index = i;
      } else if (distance < second) {
        second = distance;
        second_index = i;
      }
    }
    int edge = (second - nearest) / s_seed_gap[nearest_index][second_index];
    int level;
    if (edge < 1) {
      level = 255;
    } else if (edge < 5) {
      level = 210 - edge * 25;
    } else {
      level = MAX(12, 130 - edge * 3);
    }
    if (nearest_index == s_lit_seed) {
      level = MIN(255, level + 40 + (s_pulse >> 1));
    }
    out[column] = level;
  }
}

static void write_half_row(GBitmapDataRowInfo info, int y) {
  const uint8_t* glow = s_glow[(y & 3) * 4];
  for (int x = info.min_x; x <= info.max_x; x++) {
    info.data[x] = glow[(x & 3) * 256 + s_line[x >> 1]];
  }
}

static void render_half(GContext* ctx, HalfSampler sampler) {
  GBitmap* framebuffer = graphics_capture_frame_buffer(ctx);
  if (!framebuffer) {
    return;
  }
  int height = gbitmap_get_bounds(framebuffer).size.h;
  for (int y = 0; y + 1 < height; y += 2) {
    GBitmapDataRowInfo top = gbitmap_get_data_row_info(framebuffer, y);
    GBitmapDataRowInfo bottom = gbitmap_get_data_row_info(framebuffer, y + 1);
    sampler(s_line, y + 1, MIN(top.min_x, bottom.min_x) >> 1, MAX(top.max_x, bottom.max_x) >> 1);
    write_half_row(top, y);
    write_half_row(bottom, y + 1);
  }
  graphics_release_frame_buffer(ctx, framebuffer);
}

static void render_pixels(GContext* ctx, RowRenderer renderer) {
  GBitmap* framebuffer = graphics_capture_frame_buffer(ctx);
  if (!framebuffer) {
    return;
  }
  int height = gbitmap_get_bounds(framebuffer).size.h;
  for (int y = 0; y < height; y++) {
    GBitmapDataRowInfo info = gbitmap_get_data_row_info(framebuffer, y);
    renderer(info.data, y, info.min_x, info.max_x);
  }
  graphics_release_frame_buffer(ctx, framebuffer);
}

static void prepare_pixel_frame(void) {
  uint32_t t = s_t;
  s_t1 = t;
  s_t2 = motion(3) >> 1;
  s_t3 = t >> 1;
  s_t4 = motion(5) >> 2;
  s_shift = t >> 1;
  if (s_mode == MODE_PLASMA) {
    int frequency = 24 + (s_sin[(uint8_t)(t >> 3)] >> 3);
    for (int x = 0; x < W; x++) {
      s_xterm[x] = s_sin[(uint8_t)((x * frequency >> 3) + s_t1)];
    }
  } else if (s_mode == MODE_MOIRE) {
    int32_t a1 = motion(90);
    int32_t a2 = motion(130) + TRIG_MAX_ANGLE / 3;
    int swing = 50 + (s_pulse >> 3);
    s_c1x = CX + cos_lookup(a1) * swing / TRIG_MAX_RATIO;
    s_c1y = CY + sin_lookup(a1 * 2) * swing / TRIG_MAX_RATIO;
    s_c2x = CX + cos_lookup(-a2) * swing / TRIG_MAX_RATIO;
    s_c2y = CY + sin_lookup(a2) * swing / TRIG_MAX_RATIO;
  } else if (s_mode == MODE_DISCO) {
    s_disco_rotation = t >> 1;
    s_ray_rotation = t / 3;
    s_ray_level = 45 + (s_pulse >> 3);
    s_sparkle = s_beat_seed + (t >> 2);
  } else if (s_mode == MODE_METABALLS) {
    for (int i = 0; i < NUM_BLOBS; i++) {
      int32_t a = motion(50 + i * 17) + i * 13000;
      int32_t b = motion(37 + i * 11) + i * 7000;
      s_blob_x[i] = CX + cos_lookup(a) * 72 / TRIG_MAX_RATIO;
      s_blob_y[i] = CY + sin_lookup(b) * 72 / TRIG_MAX_RATIO;
      int radius = 22 + (s_sin[(uint8_t)(t + i * 50)] >> 4) + (s_pulse >> 4);
      s_blob_strength[i] = radius * radius * 150;
    }
  } else if (s_mode == MODE_VORONOI) {
    for (int i = 0; i < NUM_SEEDS; i++) {
      int32_t a = motion(20 + i * 7) + i * 6553;
      int32_t b = motion(27 + i * 5) + i * 4100;
      int reach = 25 + (i * 23) % 90;
      s_seed_x[i] = CX + cos_lookup(a) * reach / TRIG_MAX_RATIO;
      s_seed_y[i] = CY + sin_lookup(b) * reach / TRIG_MAX_RATIO;
    }
    for (int i = 0; i < NUM_SEEDS; i++) {
      for (int j = i + 1; j < NUM_SEEDS; j++) {
        int dx = s_seed_x[i] - s_seed_x[j];
        int dy = s_seed_y[i] - s_seed_y[j];
        uint16_t gap = MAX(1, 2 * isqrt(dx * dx + dy * dy));
        s_seed_gap[i][j] = s_seed_gap[j][i] = gap;
      }
    }
  }
}

static GPoint polar(GPoint origin, int32_t angle, int length) {
  return GPoint(origin.x + cos_lookup(angle) * length / TRIG_MAX_RATIO,
                origin.y + sin_lookup(angle) * length / TRIG_MAX_RATIO);
}

static void draw_thick_line(GContext* ctx, GPoint a, GPoint b, int width) {
  graphics_context_set_stroke_width(ctx, 1);
  bool steep = ABS(b.y - a.y) > ABS(b.x - a.x);
  for (int offset = -(width / 2); offset < width - width / 2; offset++) {
    int ox = steep ? offset : 0;
    int oy = steep ? 0 : offset;
    graphics_draw_line(ctx, GPoint(a.x + ox, a.y + oy), GPoint(b.x + ox, b.y + oy));
  }
}

typedef struct {
  uint8_t* data;
  int16_t min_x, max_x;
} FrameRow;

static FrameRow s_frame_rows[H];
static GBitmap* s_frame;

static bool frame_begin(GContext* ctx) {
  s_frame = graphics_capture_frame_buffer(ctx);
  if (!s_frame) {
    return false;
  }
  int height = MIN(H, gbitmap_get_bounds(s_frame).size.h);
  for (int y = 0; y < H; y++) {
    if (y < height) {
      GBitmapDataRowInfo info = gbitmap_get_data_row_info(s_frame, y);
      s_frame_rows[y] = (FrameRow){info.data, info.min_x, info.max_x};
    } else {
      s_frame_rows[y] = (FrameRow){NULL, 1, 0};
    }
  }
  return true;
}

static void frame_end(GContext* ctx) { graphics_release_frame_buffer(ctx, s_frame); }

static inline void frame_plot(int x, int y, uint8_t solid, int glow_index) {
  if ((unsigned)y >= H) {
    return;
  }
  const FrameRow* row = &s_frame_rows[y];
  if (x < row->min_x || x > row->max_x) {
    return;
  }
  row->data[x] = glow_index < 0 ? solid : s_glow[(y & 3) * 4 + (x & 3)][glow_index];
}

static void frame_line(GPoint a, GPoint b, int width, uint8_t solid, int glow_index) {
  int dx = ABS(b.x - a.x);
  int dy = -ABS(b.y - a.y);
  int sx = a.x < b.x ? 1 : -1;
  int sy = a.y < b.y ? 1 : -1;
  bool steep = -dy > dx;
  int half = width / 2;
  int error = dx + dy;
  int x = a.x;
  int y = a.y;
  while (true) {
    for (int offset = -half; offset < width - half; offset++) {
      if (steep) {
        frame_plot(x + offset, y, solid, glow_index);
      } else {
        frame_plot(x, y + offset, solid, glow_index);
      }
    }
    if (x == b.x && y == b.y) {
      break;
    }
    int doubled = 2 * error;
    if (doubled >= dy) {
      error += dy;
      x += sx;
    }
    if (doubled <= dx) {
      error += dx;
      y += sy;
    }
  }
}

static void frame_square(GPoint center, int radius, uint8_t solid) {
  for (int y = center.y - radius; y <= center.y + radius; y++) {
    for (int x = center.x - radius; x <= center.x + radius; x++) {
      frame_plot(x, y, solid, -1);
    }
  }
}

static void fill_black(GContext* ctx) {
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(0, 0, W, H), 0, GCornerNone);
}

static void draw_lasers(GContext* ctx) {
  fill_black(ctx);
  const GPoint origins[] = {PBL_IF_ROUND_ELSE(GPoint(CX - 75, CY + 90), GPoint(CX - 70, H - 14)),
                            PBL_IF_ROUND_ELSE(GPoint(CX + 75, CY + 90), GPoint(CX + 70, H - 14)),
                            PBL_IF_ROUND_ELSE(GPoint(CX, CY - 115), GPoint(CX, 12))};
  const int beams = 5;
  int32_t fan = TRIG_MAX_ANGLE / 28 + (s_pulse * TRIG_MAX_ANGLE / 6000);
  int width = 1 + (s_pulse >> 6) + (is_drop() ? 2 : 0);
  if (!frame_begin(ctx)) {
    return;
  }
  for (int o = 0; o < 3; o++) {
    int32_t base = o == 2 ? TRIG_MAX_ANGLE / 4 : TRIG_MAX_ANGLE * 3 / 4;
    int32_t sweep = sin_lookup(motion(60 * (o + 1)) + o * 9000) * (TRIG_MAX_ANGLE / 7) / TRIG_MAX_RATIO;
    for (int b = 0; b < beams; b++) {
      int32_t angle = base + sweep + (b - beams / 2) * fan;
      frame_line(origins[o], polar(origins[o], angle, 300), width, s_bright[(uint8_t)(o * 85 + b * 14 + s_t)], -1);
    }
  }
  frame_end(ctx);
  graphics_context_set_fill_color(ctx, GColorWhite);
  for (int o = 0; o < 3; o++) {
    graphics_fill_circle(ctx, origins[o], 3 + (s_pulse >> 6));
  }
}

static GPoint project_star(const Star* star, int z, int32_t c, int32_t s) {
  int px = star->x * 150 / z;
  int py = star->y * 150 / z;
  return GPoint(CX + (px * c - py * s) / TRIG_MAX_RATIO, CY + (px * s + py * c) / TRIG_MAX_RATIO);
}

static void draw_warp(GContext* ctx) {
  fill_black(ctx);
  int32_t twist = sin_lookup(motion(20)) * (TRIG_MAX_ANGLE / 16) / TRIG_MAX_RATIO;
  int32_t c = cos_lookup(twist);
  int32_t s = sin_lookup(twist);
  int tail = 60 + s_pulse / 2 + (is_drop() ? 160 : 0);
  for (int i = 0; i < NUM_STARS; i++) {
    Star* star = &s_stars[i];
    GPoint head = project_star(star, star->z, c, s);
    int dx = head.x - CX;
    int dy = head.y - CY;
    if (dx * dx + dy * dy > 140 * 140) {
      respawn_star(star, false);
      continue;
    }
    graphics_context_set_stroke_width(ctx, star->z < 250 ? 3 : star->z < 550 ? 2 : 1);
    graphics_context_set_stroke_color(ctx, bright_color(i * 7 + s_t));
    graphics_draw_line(ctx, project_star(star, star->z + tail, c, s), head);
  }
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, GPoint(CX, CY), 2 + (s_pulse >> 5));
}

static void draw_polygon(GContext* ctx, int sides, int radius, int32_t rotation) {
  GPoint first = polar(GPoint(CX, CY), rotation, radius);
  GPoint previous = first;
  for (int i = 1; i <= sides; i++) {
    GPoint next = i == sides ? first : polar(GPoint(CX, CY), rotation + i * TRIG_MAX_ANGLE / sides, radius);
    graphics_draw_line(ctx, previous, next);
    previous = next;
  }
}

static void draw_rings(GContext* ctx) {
  fill_black(ctx);
  for (int i = 0; i < NUM_RINGS; i++) {
    Ring* ring = &s_rings[i];
    if (!ring->alive) {
      continue;
    }
    graphics_context_set_stroke_width(ctx, 2 + (190 - ring->r) / 24);
    graphics_context_set_stroke_color(ctx, bright_color(ring->color));
    graphics_draw_circle(ctx, GPoint(CX, CY), ring->r);
  }

  int radius = 55 + (s_pulse >> 3);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_context_set_stroke_color(ctx, bright_color(s_t));
  draw_polygon(ctx, 3, radius, motion(150));
  graphics_context_set_stroke_color(ctx, bright_color(s_t + 128));
  draw_polygon(ctx, 3, radius, -motion(150) + TRIG_MAX_ANGLE / 2);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_context_set_stroke_color(ctx, bright_color(s_t + 64));
  draw_polygon(ctx, 6, radius / 2 + 10, motion(300));

  const int dots = 24;
  int lead = (s_beats_total * 8 + (s_playing ? s_phase / 32 : 0)) % dots;  // still in silence
  for (int i = 0; i < dots; i++) {
    int distance = (lead - i + dots) % dots;
    if (distance > 4) {
      continue;
    }
    GPoint point = polar(GPoint(CX, CY), i * TRIG_MAX_ANGLE / dots - TRIG_MAX_ANGLE / 4, RADIUS * 116 / 130);
    graphics_context_set_fill_color(ctx, distance == 0 ? GColorWhite : bright_color(s_t + i * 10));
    graphics_fill_circle(ctx, point, 6 - distance);
  }
}

static void draw_disco(GContext* ctx) {
  const GPoint center = GPoint(CX, CY);
  render_pixels(ctx, disco_row);
  const int spots = 20;
  for (int i = 0; i < spots; i++) {
    int32_t angle = -motion(60) + i * TRIG_MAX_ANGLE / spots + (i & 1) * 1000;
    int distance = 100 + (i * 37) % 28;
    graphics_context_set_fill_color(ctx, bright_color(i * 13 + s_shift));
    graphics_fill_circle(ctx, polar(center, angle, distance), 2 + ((i + s_beats_total) & 1) + (s_pulse >> 7));
  }
  graphics_context_set_stroke_color(ctx, GColorLightGray);
  draw_thick_line(ctx, GPoint(CX, 0), GPoint(CX, CY - BALL_RADIUS), 2);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_context_set_stroke_color(ctx, GColorWhite);
  graphics_context_set_fill_color(ctx, GColorWhite);
  for (int k = 0; k < 4; k++) {
    uint8_t hash = (uint8_t)((s_beat_seed + k * 67) * 157);
    int32_t angle = hash * (TRIG_MAX_ANGLE / 256);
    GPoint point = polar(center, angle, 20 + (hash * 7) % 55);
    int size = 4 + (s_pulse >> 4);
    graphics_draw_line(ctx, GPoint(point.x - size, point.y), GPoint(point.x + size, point.y));
    graphics_draw_line(ctx, GPoint(point.x, point.y - size), GPoint(point.x, point.y + size));
    graphics_fill_circle(ctx, point, 1);
  }
}

static void rotate_pair(int32_t* a, int32_t* b, int32_t angle) {
  int32_t c = cos_lookup(angle);
  int32_t s = sin_lookup(angle);
  int32_t rotated_a = (*a * c - *b * s) / TRIG_MAX_RATIO;
  int32_t rotated_b = (*a * s + *b * c) / TRIG_MAX_RATIO;
  *a = rotated_a;
  *b = rotated_b;
}

static void draw_tesseract(GContext* ctx) {
  fill_black(ctx);
  GPoint points[16];
  int32_t depth[16];
  int normal_speed = 23 * 16 * s_bpm / 128;
  int scale = 46 + MAX(0, (int)s_speed - normal_speed) * 10 / normal_speed;
  for (int v = 0; v < 16; v++) {
    int32_t x = (v & 1) ? 1024 : -1024;
    int32_t y = (v & 2) ? 1024 : -1024;
    int32_t z = (v & 4) ? 1024 : -1024;
    int32_t w = (v & 8) ? 1024 : -1024;
    rotate_pair(&x, &w, motion(70));
    rotate_pair(&y, &w, motion(45));
    rotate_pair(&z, &w, motion(25));
    rotate_pair(&x, &z, motion(33));
    rotate_pair(&y, &z, motion(21));
    int32_t hyper = (4096 << 10) / (4096 - w);
    x = x * hyper >> 10;
    y = y * hyper >> 10;
    z = z * hyper >> 10;
    int32_t perspective = (6144 << 10) / (6144 - z);
    points[v] = GPoint(CX + ((x * perspective >> 10) * scale >> 10), CY + ((y * perspective >> 10) * scale >> 10));
    depth[v] = w;
  }
  if (!frame_begin(ctx)) {
    return;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int a = 0; a < 16; a++) {
      for (int bit = 1; bit < 16; bit <<= 1) {
        int b = a ^ bit;
        if (b < a) {
          continue;
        }
        int index = MIN(255, MAX(0, ((depth[a] + depth[b]) / 2 + 2048) >> 4));
        if (pass == 0) {
          frame_line(points[a], points[b], 7, 0, 30 + index / 4 + (s_pulse >> 2));
        } else {
          frame_line(points[a], points[b], index > 160 ? 3 : 2, s_bright[(uint8_t)(index + s_shift)], -1);
        }
      }
    }
  }
  frame_end(ctx);
  graphics_context_set_fill_color(ctx, GColorWhite);
  for (int v = 0; v < 16; v++) {
    graphics_fill_circle(ctx, points[v], depth[v] > 0 ? 3 : 2);
  }
}

static void draw_spectrum(GContext* ctx) {
  fill_black(ctx);
  const GPoint center = GPoint(CX, CY);
  int inner = (42 + (s_pulse >> 4)) * RADIUS / 130;
  const int reach = 78 * RADIUS / 130;
  graphics_context_set_fill_color(ctx, glow_color(60 + s_pulse / 3));
  graphics_fill_circle(ctx, center, inner - 8);
  graphics_context_set_stroke_width(ctx, 2);
  graphics_context_set_stroke_color(ctx, bright_color(s_shift));
  graphics_draw_circle(ctx, center, inner - 3);
  if (!frame_begin(ctx)) {
    return;
  }
  for (int side = -1; side <= 1; side += 2) {
    for (int i = 0; i < NUM_BARS; i++) {
      int32_t angle = TRIG_MAX_ANGLE * 3 / 4 + side * (2 * i + 1) * (TRIG_MAX_ANGLE / 2) / (NUM_BARS * 2);
      int length = s_bars[i] * reach / 255;
      frame_line(polar(center, angle, inner + 2), polar(center, angle, inner + 2 + length), 4,
                 s_bright[(uint8_t)(i * 10 + s_shift)], -1);
      frame_square(polar(center, angle, inner + 7 + s_peaks[i] * reach / 255), 1, GColorWhiteARGB8);
    }
  }
  frame_end(ctx);
}

// The tempo in big digits, a ring that kicks on every beat, the four beats of the bar, and what
// the tempo comes from.
static void draw_bpm(GContext* ctx) {
  fill_black(ctx);
  const GPoint center = GPoint(CX, CY);
  graphics_context_set_stroke_color(ctx, bright_color(s_shift));
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_circle(ctx, center, RADIUS * 3 / 4 + (s_pulse >> 4));
  for (int i = 0; i < 4; i++) {
    bool current = s_playing && (int)(s_beats_total % 4) == i;
    graphics_context_set_fill_color(ctx, current ? GColorWhite : bright_color(s_shift + 64));
    graphics_fill_circle(ctx, GPoint(CX - 39 + i * 26, CY + 40), current ? 7 : 4);
  }
  static char digits[8];
  snprintf(digits, sizeof(digits), "%d", s_bpm);
  graphics_context_set_text_color(ctx, s_playing ? GColorWhite : bright_color(s_shift));
  graphics_draw_text(ctx, digits, fonts_get_system_font(FONT_KEY_LECO_60_NUMBERS_AM_PM), GRect(0, CY - 48, W, 64),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);
  const char* source = !s_mic_live ? "TAP TEMPO" : !s_playing ? "NO MUSIC" : s_audio_bpm ? "LISTENING" : "FINDING BEAT";
  graphics_draw_text(ctx, source, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), GRect(0, CY - 72, W, 24),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);
}

static void draw_waves(GContext* ctx) {
  for (int i = 0; i < NUM_WAVES; i++) {
    Wave* wave = &s_waves[i];
    if (!wave->alive) {
      continue;
    }
    graphics_context_set_stroke_width(ctx, wave->r < 120 ? 5 : 3);
    graphics_context_set_stroke_color(ctx, wave->r < 40 ? GColorWhite : bright_color(s_t + wave->r));
    graphics_draw_circle(ctx, GPoint(wave->x, wave->y), wave->r);
  }
}

static void draw_overlay(GContext* ctx) {
  if (s_now >= s_overlay_until) {
    return;
  }
  GRect box = GRect(CX - 85, CY - 22, 170, 44);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, box, 10, GCornersAll);
  graphics_context_set_stroke_color(ctx, bright_color(s_t));
  graphics_context_set_stroke_width(ctx, 2);
  graphics_draw_round_rect(ctx, box, 10);
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, s_overlay_text, fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD),
                     GRect(box.origin.x, box.origin.y + 2, box.size.w, box.size.h), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
}

static bool strobe_active(void) { return is_drop() && (s_phase < 24 || (s_phase >= 128 && s_phase < 152)); }

static void canvas_render(GContext* ctx) {
  graphics_context_set_antialiased(ctx, false);
  if (strobe_active()) {
    graphics_context_set_fill_color(ctx, (s_beats_total & 1) ? GColorWhite : bright_color(s_t));
    graphics_fill_rect(ctx, GRect(0, 0, W, H), 0, GCornerNone);
    draw_overlay(ctx);
    return;
  }

  prepare_pixel_frame();
  switch (s_mode) {
    case MODE_PLASMA:
      render_pixels(ctx, plasma_row);
      break;
    case MODE_TUNNEL:
      render_pixels(ctx, tunnel_row);
      break;
    case MODE_KALEIDO:
      render_pixels(ctx, kaleido_row);
      break;
    case MODE_MOIRE:
      render_pixels(ctx, moire_row);
      break;
    case MODE_LASERS:
      draw_lasers(ctx);
      break;
    case MODE_WARP:
      draw_warp(ctx);
      break;
    case MODE_RINGS:
      draw_rings(ctx);
      break;
    case MODE_DISCO:
      draw_disco(ctx);
      break;
    case MODE_INFERNO:
      render_pixels(ctx, inferno_row);
      break;
    case MODE_METABALLS:
      render_half(ctx, metaball_sampler);
      break;
    case MODE_VORONOI:
      render_half(ctx, voronoi_sampler);
      break;
    case MODE_TESSERACT:
      draw_tesseract(ctx);
      break;
    case MODE_SPECTRUM:
      draw_spectrum(ctx);
      break;
    case MODE_BPM:
      draw_bpm(ctx);
      break;
  }
  draw_waves(ctx);
  draw_overlay(ctx);
}

static void canvas_update(Layer* layer, GContext* ctx) { canvas_render(ctx); }

static void tap_tempo(void) {
  if (s_tap_count > 0 && s_now - s_taps[s_tap_count - 1] > 2000) {
    s_tap_count = 0;
  }
  if (s_tap_count == MAX_TAPS) {
    memmove(s_taps, s_taps + 1, sizeof(s_taps[0]) * (MAX_TAPS - 1));
    s_tap_count--;
  }
  s_taps[s_tap_count++] = s_now;
  if (s_tap_count >= 3) {
    uint32_t interval = (s_now - s_taps[0]) / (s_tap_count - 1);
    uint32_t bpm = (60000 + interval / 2) / interval;
    s_bpm = bpm < 60 ? 60 : bpm > 200 ? 200 : bpm;
    static char text[16];
    snprintf(text, sizeof(text), "%d BPM", s_bpm);
    show_overlay(text);
  }
  s_beat_origin = s_now;
  s_last_beat = 0;
  on_beat();
}

static void touch_handler(const TouchEvent* event, void* context) {
  s_now = now_ms();
  if (event->type == TouchEvent_Touchdown) {
    spawn_wave(event->x, event->y);
    tap_tempo();
  } else if (event->type == TouchEvent_PositionUpdate && s_now - s_last_drag_wave > 120) {
    spawn_wave(event->x, event->y);
    s_last_drag_wave = s_now;
  }
}

static void accel_tap_handler(AccelAxisType axis, int32_t direction) {
  s_now = now_ms();
  s_drop_until = s_now + DROP_BEATS * 60000 / s_bpm;
  show_overlay("DROP!");
  vibes_short_pulse();
}

// Change the tempo keeping the beat phase from the last update_beat(), so nothing jumps.
static void set_tempo(uint16_t bpm) {
  s_bpm = bpm;
  s_beat_origin = s_now - (uint32_t)((uint64_t)s_phase * 60000 / s_bpm / 256);
  s_last_beat = 0;
}

static void set_music(int music) {
  s_music = (uint8_t)music;
  // Hysteresis: starts above 96, stops below 24.
  // Hysteresis on the one-second average. Measured on a Pebble Time 2: room sounds average up to
  // ~170 for a second, music holds 210-254.
  if (!s_playing && s_music > 150) {
    s_playing = true;
    // Make the start unmistakable: a flash, a shockwave and two beats of drop.
    s_drop_until = MAX(s_drop_until, s_now + 2 * 60000 / s_bpm);
    spawn_wave(CX, CY);
  } else if (s_playing && s_music < 48) {
    s_playing = false;
  }
  // Rebuilding the palette is costly: only on a big change, and to land exactly on dark or full.
  if (s_built_music < 0 || ABS((int)s_music - s_built_music) >= 32 ||
      ((s_music == 0 || s_music == 255) && s_music != s_built_music)) {
    s_built_music = s_music;
    build_palette();
  }
}

// Not listening: visuals run at full strength on the beat clock, as before the microphone.
static void mic_gone(void) {
  s_mic_live = false;
  s_playing = true;
  set_music(255);
}

static void mic_data(const int16_t* samples, size_t count, void* context) {
  s_now = now_ms();
  // Kicks and tempo only count while music plays: room sounds make onsets too.
  if (audio_process(samples, count, s_now) && s_playing && (int32_t)(s_now - s_beat_origin) >= 0) {
    s_kick = 255;
    // Pull the beat clock a quarter of the way to onsets near a beat; offbeats are left alone.
    // Same phase formula as update_beat(), so the two never drift apart.
    uint8_t phase = (uint8_t)((uint64_t)(s_now - s_beat_origin) * s_bpm * 256 / 60000);
    if (phase < 64) {
      s_beat_origin += (uint32_t)phase * 60000 / s_bpm / 256 / 4;
    } else if (phase >= 192) {
      s_beat_origin -= (uint32_t)(256 - phase) * 60000 / s_bpm / 256 / 4;
    }
  }
  // Music presence: the loudness averaged over about a second (time constant 32 frames), so a
  // door, a voice or a clap doesn't count as music the way a steady song does.
  int music_target = audio_level() * 16;
  s_music_x16 += (music_target - s_music_x16 + (music_target > s_music_x16 ? 31 : -31)) / 32;
  set_music(s_music_x16 / 16);
  uint16_t bpm = audio_bpm();
  if (s_playing && bpm >= 60 && bpm <= 200 && bpm != s_audio_bpm) {
    s_audio_bpm = bpm;
    update_beat();
    set_tempo(bpm);
  }
}

static void mic_stopped(MicCaptureStopReason reason, void* context) {
  mic_gone();
  if (reason == MicCaptureStopReasonPermissionRevoked) {
    show_overlay("MIC DENIED");
  }
}

static void start_mic(void) {
  if (!s_mic_wanted || mic_capture_is_active()) {
    return;
  }
  MicCaptureStartResult result =
      mic_capture_start((MicCaptureHandlers){.data = mic_data, .stopped = mic_stopped}, NULL);
  s_mic_live = result == MicCaptureStartOk;
  if (s_mic_live) {
    audio_reset();
    s_audio_bpm = 0;
    s_playing = false;
    s_music_x16 = 0;
    set_music(0);
  } else if (result == MicCaptureStartErrPermissionDenied) {
    show_overlay("ALLOW MIC");
  }
}

// Stop listening as soon as something covers the app; start again once it's fully back, after
// whatever took focus (e.g. dictation) has let go of the microphone.
static void will_focus(bool in_focus) {
  if (!in_focus) {
    mic_capture_stop();
    mic_gone();
  }
}

static void did_focus(bool in_focus) {
  if (in_focus) {
    start_mic();
  }
}

static void up_click(ClickRecognizerRef recognizer, void* context) { set_mode(s_mode - 1); }

static void down_click(ClickRecognizerRef recognizer, void* context) { set_mode(s_mode + 1); }

static void select_click(ClickRecognizerRef recognizer, void* context) {
  set_palette(s_palette + 1);
  show_overlay(PALETTES[s_palette].name);
}

static void select_long_click(ClickRecognizerRef recognizer, void* context) {
  s_auto = !s_auto;
  s_auto_since = s_now;
  show_overlay(s_auto ? "AUTO ON" : "AUTO OFF");
}

static void down_long_click(ClickRecognizerRef recognizer, void* context) {
  s_mic_wanted = !s_mic_wanted;
  if (s_mic_wanted) {
    start_mic();
    if (s_mic_live) {
      show_overlay("MIC ON");
    } else if (strcmp(s_overlay_text, "ALLOW MIC") != 0) {
      show_overlay("NO MIC");
    }
  } else {
    mic_capture_stop();
    mic_gone();
    show_overlay("MIC OFF");
  }
}

static void click_config_provider(void* context) {
  window_single_click_subscribe(BUTTON_ID_UP, up_click);
  window_single_click_subscribe(BUTTON_ID_DOWN, down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click);
  window_long_click_subscribe(BUTTON_ID_SELECT, 500, select_long_click, NULL);
  window_long_click_subscribe(BUTTON_ID_DOWN, 500, down_long_click, NULL);
}

static void window_load(Window* window) {
  Layer* root = window_get_root_layer(window);
  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, canvas_update);
  layer_add_child(root, s_canvas);
}

static void window_unload(Window* window) { layer_destroy(s_canvas); }

static void load_settings(void) {
  if (persist_exists(PERSIST_MODE)) {
    s_mode = persist_read_int(PERSIST_MODE) % MODE_COUNT;
  }
  if (persist_exists(PERSIST_PALETTE)) {
    s_palette = persist_read_int(PERSIST_PALETTE) % PALETTE_COUNT;
  }
  if (persist_exists(PERSIST_BPM)) {
    s_bpm = persist_read_int(PERSIST_BPM);
  }
  if (persist_exists(PERSIST_AUTO)) {
    s_auto = persist_read_bool(PERSIST_AUTO);
  }
  if (persist_exists(PERSIST_MIC)) {
    s_mic_wanted = persist_read_bool(PERSIST_MIC);
  }
  if (s_bpm < 60 || s_bpm > 200) {
    s_bpm = 128;
  }
}

static void save_settings(void) {
  persist_write_int(PERSIST_MODE, s_mode);
  persist_write_int(PERSIST_PALETTE, s_palette);
  persist_write_int(PERSIST_BPM, s_bpm);
  persist_write_bool(PERSIST_AUTO, s_auto);
  persist_write_bool(PERSIST_MIC, s_mic_wanted);
}

static void init(void) {
  time_ms(&s_start_s, NULL);
  srand(time(NULL));
  load_settings();
  build_tables();
  audio_init();
  build_palette();
  enter_mode();
  for (int i = 0; i < NUM_STARS; i++) {
    respawn_star(&s_stars[i], true);
  }

  s_window = window_create();
  window_set_background_color(s_window, GColorBlack);
  window_set_click_config_provider(s_window, click_config_provider);
  window_set_window_handlers(s_window, (WindowHandlers){
                                           .load = window_load,
                                           .unload = window_unload,
                                       });
  window_stack_push(s_window, true);

  touch_service_subscribe(touch_handler, NULL);
  accel_tap_service_subscribe(accel_tap_handler);
  light_enable(true);

  s_now = now_ms();
  s_beat_origin = s_now;
  s_last_tick = s_now;
  show_overlay(MODE_NAMES[s_mode]);
  s_timer = app_timer_register(FRAME_MS, tick, NULL);
  app_focus_service_subscribe_handlers((AppFocusHandlers){.will_focus = will_focus, .did_focus = did_focus});
  start_mic();
}

static void deinit(void) {
  app_timer_cancel(s_timer);
  mic_capture_stop();
  app_focus_service_unsubscribe();
  touch_service_unsubscribe();
  accel_tap_service_unsubscribe();
  light_enable(false);
  save_settings();
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
