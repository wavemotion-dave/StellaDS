/*
 * Experimental fixed-point SpeakJet implementation.
 * Copyright (c) 2026 Andrew Davie
 * SPDX-License-Identifier: MIT
 *
 * This is a separate implementation of the API in speakjet.h. Do not link it
 * together with speakjet.c. The synthesis core uses Q15 values, Q32 oscillator
 * phases and Q30 filter state; sj_render_q15 does not use floating point.
 */
#include "speakjetfp.h"

#include <limits.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define Q 32768
#define CHIP_RATE 8026
#define NTONE 5
#define MAX_SEGMENTS 32
#define FX_MORE 0x8000

enum { K_VOWEL, K_GLIDE, K_NASAL, K_VFRIC, K_FRIC, K_STOP, K_VSTOP, K_AFFR };
enum {
  FX_VOICED = 1, FX_EXP = 2, FX_DECAY = 4, FX_BUMP = 8,
  FX_EXPDECAY = 16, FX_NSWEEP = 32, FX_PULSED = 64, FX_FADE = 128,
  FX_ALL = 256, FX_WANDER = 512, FX_SINE = 1024, FX_TRI = 2048,
  FX_SQUARE = 3072, FX_ONE = 4096, FX_BUZZ = 8192, FX_SMOOTH = 16384
};
#define FX_SHAPE 3072

typedef struct allophone {
  uint8_t kind, ms, f1, f2, f3, a1, a2, a3, nf, nw, na, cp;
  int8_t lv;
  uint8_t cb, ob;
  int8_t og;
  uint8_t cl;
  int8_t rl;
  uint8_t wf, rr, tc, th, ba;
  int8_t bl;
  uint8_t aa, hp, nd, gh, gm, pa, pt, pf, pd, pp;
} allophone;

#include "speakjet_tables.c"
#include "speakjetfp_tables.c"

typedef struct frame {
  int32_t f[NTONE], a[NTONE], lv, nf, nw, na;
} frame;

typedef struct segment {
  frame from, to;
  int ticks, gate;
  int16_t pa, pb;
  int8_t lr;
  uint16_t flags;
  bool voiced;
} segment;

typedef struct pcm_sound {
  int16_t* samples;
  uint32_t length;
  unsigned shift;
} pcm_sound;

enum { ROM_WORDS = 127, ROM_BYTES = 32, ROM_VARIANTS = 768,
       ROM_STATES = 64, ROM_PREPARE_STEPS = 32768 };
typedef struct rom_segment {
  uint32_t start, length;
  unsigned position;
} rom_segment;

typedef struct rom_word {
  uint8_t commands[ROM_BYTES];
  unsigned length, count;
  rom_segment segments[ROM_BYTES];
  pcm_sound sound;
  sj_controls initial, controls;
  bool needed;
  unsigned next_variant;
} rom_word;

struct sjfp_rom_bank {
  rom_word *words;
  unsigned count, capacity;
  size_t bytes;
  bool stream_words;
};

typedef struct rom_layout {
  const uint8_t *bank, *phrases;
  unsigned phrase_count, word_count;
  bool frantic_phrases;
  bool generated_phrases;
  uint8_t sequences[32][5];
} rom_layout;

struct sj_chip {
  uint8_t buf[SJ_BUFFER_SIZE];
  int head, count, executing, pending_code;
  uint8_t volume, speed, pitch, bend, repeat;
  bool fast, slow, stress, relax;
  bool scp, esc, hold;
  uint32_t sval;
  int slen;
  uint8_t mtype, maddr;
  uint16_t reg[16];
  uint32_t sph[NTONE];
  int eage;

  segment seg[MAX_SEGMENTS];
  int nseg, cur, tick, elapsed, total, attack, release;
  uint32_t segment_position, segment_step, segment_error, segment_remainder;
  int copies, copy_code, active_code;
  bool sounding, speaking, joined, effect, pon, aplain, vafter, vstarted;
  int prev_code, vcount;
  frame last;
  uint32_t phase[NTONE], rnd, rnj;
  int period, ptick;
  int64_t nz[2], hp[4];
  int32_t hpcoef;
  int32_t noise_centre, noise_width, noise_r2, noise_a1, noise_gain;
  bool noise_coefficients_valid;
  int32_t xa[NTONE], xv, fsl[NTONE], ftg[NTONE], fsa[NTONE];
  int fsn[NTONE], fslon, fsv;
  int32_t wander, am, bed, bedhold, vprev, bscale;
  int32_t wfloor, thump, thk, thlp, fxburst, fxbk, fxblp;
  int onset, onset_from, fxburst_ticks;
  int32_t onset_gain, release_gain;
  int32_t lpa, lpr;
  uint32_t lpphase, lpstep;
  int lpt;
  int32_t bzbuf[1024];
  uint32_t bzpos;
  int bzclk;
  int32_t held, ring[64];
  int64_t hpout, z[2], ringw, lastsnd, outbase;
  uint32_t outpos, outfrac;
  uint32_t output_rate;
  int32_t output_a, output_b, output_c;
  int output;
  int32_t volume_scale;
  bool idle_settled;
  const sjfp_rom_bank* rom_bank;
  const rom_word* rom_word;
  const rom_segment* rom_segment;
  uint8_t rom_prefix[ROM_BYTES];
  unsigned rom_length, rom_tick, rom_fade;
  int32_t rom_last, rom_from;
  bool rom_matching, rom_mismatch;
  sj_controls rom_controls;
  sj_controls rom_history[ROM_BYTES];
  uint32_t rom_boundaries;
  bool rom_controls_valid;
#if ATARIVOX_PROFILE
  sjfp_rom_stats rom_stats;
#endif
};

static const char *const names[] = {
  "IY", "IH", "EY", "EH", "AY", "AX", "UX", "OH", "AW", "OW", "UH", "UW", "MM", "NE", "NO", "NGE", "NGO", "LE",
  "LO", "WW", "RR", "IYRR", "EYRR", "AXRR", "AWRR", "OWRR", "EYIY", "OHIY", "OWIY", "OHIH", "IYEH", "EHLL",
  "IYUW", "AXUW", "IHWW", "AYWW", "OWWW", "JH", "VV", "ZZ", "ZH", "DH", "BE", "BO", "EB", "OB", "DE", "DO", "ED",
  "OD", "GE", "GO", "EG", "OG", "CH", "HE", "HO", "WH", "FF", "SE", "SO", "SH", "TH", "TT", "TU", "TS", "KE", "KO",
  "EK", "OK", "PE", "PO", "R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "A0", "A1", "A2", "A3", "A4",
  "A5", "A6", "A7", "A8", "A9", "B0", "B1", "B2", "B3", "B4", "B5", "B6", "B7", "B8", "B9", "C0", "C1", "C2", "C3",
  "C4", "C5", "C6", "C7", "C8", "C9", "D0", "D1", "D2", "D3", "D4", "D5", "D6", "D7", "D8", "D9", "D10", "D11",
  "M0", "M1", "M2"
};

static int32_t sat32(int64_t x) {
  return x > INT32_MAX ? INT32_MAX : x < INT32_MIN ? INT32_MIN : (int32_t)x;
}

static int64_t rounded_div(int64_t x, int64_t d) {
  /* ARM's arithmetic shift rounds down; correct negative ties away from zero. */
  if (d == Q)
    return (x + Q / 2 - (x < 0)) >> 15;
  return x >= 0 ? (x + d / 2) / d : -((-x + d / 2) / d);
}

static int32_t mulq(int32_t a, int32_t b) {
  return sat32(rounded_div((int64_t)a * b, Q));
}

static int32_t ratio(int64_t a, int64_t b) {
  return b ? sat32(rounded_div(a * Q, b)) : 0;
}

static int32_t mix(int32_t a, int32_t b, int32_t t) {
  if (a == b) return a;
  return sat32((int64_t)a + rounded_div(((int64_t)b - a) * t, Q));
}

static int ticks(int ms) { return (ms * CHIP_RATE + 500) / 1000; }

static const int32_t sine_quarter[65] = {
  0, 804, 1608, 2411, 3212, 4011, 4808, 5602,
  6393, 7180, 7962, 8740, 9512, 10279, 11039, 11793,
  12540, 13279, 14010, 14733, 15447, 16151, 16846, 17531,
  18205, 18868, 19520, 20160, 20788, 21403, 22006, 22595,
  23170, 23732, 24279, 24812, 25330, 25833, 26320, 26791,
  27246, 27684, 28106, 28511, 28899, 29269, 29622, 29957,
  30274, 30572, 30853, 31114, 31357, 31581, 31786, 31972,
  32138, 32286, 32413, 32522, 32610, 32679, 32729, 32758,
  32768
};

static int32_t sin_phase(uint32_t phase) {
  unsigned quadrant = phase >> 30;
  uint32_t pos = phase & 0x3fffffffu;
  if (quadrant & 1)
    pos = 0x40000000u - pos;
  unsigned index = pos >> 24;
  int32_t y = sine_quarter[index];
  if (index < 64)
    y += (int32_t)(((int64_t)(sine_quarter[index + 1] - y) *
                    (pos & 0xffffffu) + 0x800000) / 0x1000000);
  return quadrant >= 2 ? -y : y;
}

static uint32_t phase_step(int32_t hz) {
  if (hz <= 0)
    return 0;
  /* 131072/8000 = 2048/125. Split before scaling to use 32-bit division;
   * unsigned wrap preserves the low 32 bits of the original Q32 step. */
  uint32_t whole = (uint32_t)hz / 125u;
  uint32_t remainder = (uint32_t)hz - whole * 125u;
  return (whole << 11) + (remainder << 11) / 125u;
}

/* Half-decibel steps; Q15 with enough integer headroom for positive gains. */
static int32_t db_gain(int half_db) {
  return db_table[half_db + 128];
}

static int32_t volume_gain(uint8_t v) {
  /* The measured volume curve, interpolated in half-decibel steps. */
  if (!v)
    return 0;
  int32_t db;
  if (v < 16)
    db = -31 * Q - (16 - v) * 39322;
  else if (v < 32)
    db = -31 * Q + (int32_t)((int64_t)(v - 16) * 284 * Q / 160);
  else if (v < 64)
    db = -85197 + (int32_t)((int64_t)(v - 32) * 2 * Q / 160);
  else if (v < 96)
    db = -72090 + (int32_t)((int64_t)(v - 64) * 22 * Q / 320);
  else
    db = (int32_t)((int64_t)(v - 96) * 44 * Q / 310);
  int whole = db / Q;
  int32_t frac = db - whole * Q;
  if (frac < 0) {
    whole--;
    frac += Q;
  }
  return mix(db_gain(whole), db_gain(whole + 1), frac);
}

static int32_t noise(sj_chip *sj) {
  sj->rnd = sj->rnd * 1664525u + 1013904223u;
  return (int32_t)(sj->rnd >> 17) - 16384;
}

static int32_t noise_jitter(sj_chip *sj) {
  sj->rnj = sj->rnj * 1664525u + 1013904223u;
  return (int32_t)(sj->rnj >> 17) - 16384;
}

static uint32_t isqrt64(uint64_t n) {
  uint64_t bit = (uint64_t)1 << 62, result = 0;
  while (bit > n)
    bit >>= 2;
  while (bit) {
    if (n >= result + bit) {
      n -= result + bit;
      result = (result >> 1) + bit;
    } else {
      result >>= 1;
    }
    bit >>= 2;
  }
  return (uint32_t)result;
}

/* exp(-x), x >= 0, by repeated squaring of 1/(1+x/16). */
static int32_t exp_neg(int32_t x) {
  if (x <= 0)
    return Q;
  int32_t y = ratio(Q, Q + x / 16);
  for (int i = 0; i < 4; i++)
    y = mulq(y, y);
  return y;
}

static int32_t bent(int hz, int bend) {
  if (hz <= 0)
    return 0;
  hz += bend;
  return hz > 0 ? hz * Q : 0;
}

static frame silent_frame(void) {
  frame f;
  memset(&f, 0, sizeof f);
  f.lv = Q;
  return f;
}

static frame allo_frame(const allophone *a, bool second, int bend) {
  if (a->kind == K_GLIDE)
    return allo_frame(&allophones[second ? a->f2 : a->f1], false, bend);
  frame f = silent_frame();
  const uint8_t *g = NULL;
  if (second)
    for (int i = 0; i < ALLOG_N; i++)
      if (allog[i][0] == a - allophones)
        g = &allog[i][1];
  f.f[0] = bent((g ? g[0] : a->f1) * 16, bend);
  f.f[1] = bent((g ? g[1] : a->f2) * 16, bend);
  f.f[2] = bent((g ? g[2] : a->f3) * 16, bend);
  f.a[0] = a->a1 * Q;
  f.a[1] = a->a2 * Q;
  f.a[2] = a->a3 * Q;
  f.lv = db_gain(a->lv);
  f.nf = a->nf * 16 * Q;
  f.nw = a->nw * 16 * Q;
  f.na = a->na * Q;
  return f;
}

static frame frame_mix(frame a, const frame *b, int32_t t) {
  for (int i = 0; i < NTONE; i++) {
    a.f[i] = mix(a.f[i], b->f[i], t);
    a.a[i] = mix(a.a[i], b->a[i], t);
  }
  a.lv = mix(a.lv, b->lv, t);
  a.nf = mix(a.nf, b->nf, t);
  a.nw = mix(a.nw, b->nw, t);
  a.na = mix(a.na, b->na, t);
  return a;
}

static void add_segment(sj_chip *sj, int duration, frame a, frame b, bool voiced) {
  if (duration <= 0 || sj->nseg >= MAX_SEGMENTS)
    return;
  segment *s = &sj->seg[sj->nseg++];
  memset(s, 0, sizeof *s);
  s->ticks = duration;
  s->from = a;
  s->to = b;
  s->voiced = voiced;
}

static int speed_ms(const sj_chip *sj, int ms, bool effect, bool vowel) {
  if (effect)
    return (ms * (147 - sj->speed) + 16) / 33;
  if (vowel && sj->speed > 115)
    return (ms * (1559 - 10 * sj->speed) + 237) / 474;
  if (vowel && sj->speed < 114)
    return (ms * (1493 - 10 * sj->speed) + 176) / 353;
  if (sj->speed <= 114)
    return (ms * (162 - sj->speed) + 24) / 48;
  return ms;
}

static int next_sound(const sj_chip *sj, int pos) {
  while (pos < sj->count) {
    int c = sj->buf[(sj->head + pos) % SJ_BUFFER_SIZE];
    if (c >= 128 && c <= 254)
      return c;
    if (c == 7 || c == 8 || c == 14 || c == 15 || c == 16)
      pos++;
    else if (c == 20 || c == 21 || c == 22 || c == 23 || c == 26)
      pos += 2;
    else
      return -1;
  }
  return -1;
}

static void start_segments(sj_chip *sj) {
  sj->cur = sj->tick = sj->elapsed = sj->total = 0;
  for (int i = 0; i < sj->nseg; i++)
    sj->total += sj->seg[i].ticks;
  sj->sounding = sj->nseg != 0;
  memset(sj->nz, 0, sizeof sj->nz);
  memset(sj->hp, 0, sizeof sj->hp);
}

static void play_allophone(sj_chip *sj, int code, bool copy) {
  const allophone *a = &allophones[code - 128];
  int bend = 44 * (sj->bend - 5) + (sj->bend < 5 ? 22 : 0);
  bool vowel = a->kind == K_VOWEL || a->kind == K_GLIDE;
  sj->aplain = code <= 139;
  sj->vafter = sj->joined && sj->prev_code >= 128 && sj->prev_code <= 199 &&
               (allophones[sj->prev_code - 128].kind == K_VSTOP ||
                (sj->prev_code >= 140 && sj->prev_code <= 144));
  int ms = (copy ? a->cp : a->ms) * 5;
  if (!copy && a->kind != K_STOP && a->kind != K_AFFR) {
    if (sj->fast && a->kind != K_VSTOP)
      ms = ms * 2 / 3;
    if (sj->slow)
      ms = ms * 4 / 3;
  }
  ms = speed_ms(sj, ms, false, vowel);
  if (vowel && sj->pitch > 88)
    ms += ms * 16 * (sj->pitch - 88) / 6200;
  int duration = ticks(ms);
  if (duration < 1)
    duration = 1;
  frame tgt = allo_frame(a, false, bend);
  frame end = allo_frame(a, true, bend);
  frame from = (sj->joined || copy) ? sj->last : tgt;
  frame silence = silent_frame();
  if (!sj->joined && !copy) {
    for (int k = 0; k < NTONE; k++)
      from.a[k] = 0;
    from.na = 0;
  }
  sj->nseg = 0;
  if (a->kind == K_STOP || a->kind == K_VSTOP || a->kind == K_AFFR) {
    int closure_ms = copy ? 20 : (a->cl ? a->cl : 30);
    if (!copy && sj->joined && closure_ms < 45)
      closure_ms = 45;
    int closure = ticks(speed_ms(sj, closure_ms, false, false));
    if (copy && a->kind != K_AFFR) {
      if (closure >= duration)
        closure = duration - 1;
      duration -= closure;
    }
    if (a->kind == K_VSTOP) {
      frame bar = tgt;
      bar.a[1] = mulq(bar.a[1], 3932);
      bar.a[2] = mulq(bar.a[2], 3932);
      bar.na = 0;
      add_segment(sj, closure, (sj->joined || copy) ? from : bar, bar, true);
    } else {
      add_segment(sj, closure, silence, silence, false);
    }
    add_segment(sj, duration, tgt, end, a->kind == K_VSTOP ||
                (a->kind == K_AFFR && a->a1 + a->a2 + a->a3 > 0));
  } else if (a->kind == K_GLIDE) {
    int hold = duration * (a->gh ? a->gh : 20) / 100;
    int move = duration * (a->gm ? a->gm : 70) / 100;
    int transition = hold < ticks(25) ? hold : ticks(25);
    add_segment(sj, transition, from, tgt, true);
    add_segment(sj, hold - transition, tgt, tgt, true);
    add_segment(sj, move, tgt, end, true);
    add_segment(sj, duration - hold - move, end, end, true);
  } else {
    bool voiced = a->kind != K_FRIC;
    int transition = voiced ? ticks(25) : 0;
    if (transition > duration)
      transition = duration;
    add_segment(sj, transition, from, tgt, voiced);
    add_segment(sj, duration - transition, tgt, tgt, voiced);
  }
  sj->effect = false;
  sj->attack = (sj->joined || copy) ? 0 : ticks(a->aa ? a->aa :
                 a->kind == K_FRIC || a->kind == K_STOP ? 3 :
                 a->kind == K_NASAL ? 25 : 35);
  if (a->ob && !sj->joined)
    sj->attack = 0;
  sj->pon = vowel && !a->aa && !sj->joined && !copy;
  sj->release = ticks(a->rr ? a->rr : a->kind == K_FRIC ? 3 : 30);
  if (sj->copies > 0)
    sj->release = 0;
  sj->onset = copy ? 0 : ticks(a->ob);
  sj->onset_from = 0;
  if ((a->kind == K_STOP || a->kind == K_VSTOP || a->kind == K_AFFR) &&
      sj->nseg > 1)
    for (int i = 0; i < sj->nseg - 1; i++)
      sj->onset_from += sj->seg[i].ticks;
  /* The onset boost is measured from silence, not across a voiced join. */
  if (sj->joined && sj->onset_from == 0 && a->kind == K_VFRIC)
    sj->onset = 0;
  sj->onset_gain = db_gain(a->og);
  sj->release_gain = a->rl ? db_gain(a->rl) : Q;
  sj->wfloor = a->wf * Q / 256;
  sj->thump = a->th * Q / 64;
  int th_hz = a->tc ? a->tc * 32 : 800;
  sj->thk = Q - exp_neg(ratio((int64_t)th_hz * 205887, 8000 * Q));
  sj->thlp = 0;
  sj->fxburst = 0;
  sj->lpa = a->pa * Q / 1024;
  sj->lpt = ticks(a->pt);
  sj->lpphase = (uint32_t)a->pp << 24;
  sj->lpstep = (uint32_t)((uint64_t)(a->pf ? a->pf : 62) *
                          ((uint64_t)1 << 32) / CHIP_RATE);
  sj->lpr = exp_neg(ratio(1000, (a->pd ? a->pd : 25) * CHIP_RATE));
  sj->bscale = Q;
  int next = next_sound(sj, sj->executing);
  if (next >= 128 && sj->nseg > 0 && !copy) {
    segment *last = &sj->seg[sj->nseg - 1];
    int cut = ticks(last->voiced && next <= 199 &&
                    allophones[next - 128].kind != K_FRIC &&
                    allophones[next - 128].kind != K_STOP ? 30 : 15);
    if (last->ticks > cut + 1)
      last->ticks -= cut;
    sj->release = 0;
  }
  int hp_hz = a->hp ? a->hp * 16 : 400;
  sj->hpcoef = ratio(8000 * Q, 8000 * Q + (int64_t)205887 * hp_hz);
  start_segments(sj);
}

typedef struct fxpart {
  uint16_t ms, fa[NTONE], fb[NTONE], v[NTONE], ve[NTONE], nf, nw;
  uint8_t nv, gate;
  uint16_t flags;
  int8_t lv, lr;
  int16_t pa, pb;
} fxpart;

static const uint8_t *fx_decode(const uint8_t *q, fxpart *f) {
  memset(f, 0, sizeof *f);
  f->ms = (uint16_t)(q[0] | q[1] << 8);
  q += 2;
  uint8_t h = *q++;
  f->flags = *q++;
  if (h & 128)
    f->flags |= (uint16_t)(*q++ << 8);
  f->lv = (int8_t)*q++;
  int n = h & 3;
  if (f->flags & FX_MORE)
    n += *q++;
  if (n > NTONE)
    n = NTONE;
  for (int k = 0; k < n; k++) {
    f->fa[k] = (uint16_t)(q[0] | q[1] << 8);
    f->fb[k] = (uint16_t)(q[2] | q[3] << 8);
    f->v[k] = (uint16_t)(q[4] | q[5] << 8);
    q += 6;
  }
  if (h & 4) {
    f->nf = (uint16_t)(q[0] | q[1] << 8);
    f->nw = (uint16_t)(q[2] | q[3] << 8);
    f->nv = q[4];
    q += 5;
  }
  if (h & 8)
    f->gate = *q++;
  if (h & 16) {
    f->pa = (int16_t)(uint16_t)(q[0] | q[1] << 8);
    f->pb = (int16_t)(uint16_t)(q[2] | q[3] << 8);
    q += 4;
  }
  if (h & 32)
    f->lr = (int8_t)*q++;
  for (int k = 0; k < NTONE; k++)
    f->ve[k] = (h & 64) && k < n ?
      (uint16_t)(q[2 * k] | q[2 * k + 1] << 8) : f->v[k];
  if (h & 64)
    q += 2 * n;
  return q;
}

static int32_t log2q(int32_t x) {
  uint64_t v = (uint64_t)(uint32_t)x * Q;
  int e = 0;
  while (v < ((uint64_t)1 << 30)) {
    v *= 2;
    e--;
  }
  while (v >= ((uint64_t)2 << 30)) {
    v /= 2;
    e++;
  }
  int32_t result = e * Q;
  for (int i = 1; i <= 15; i++) {
    v = (v * v + ((uint64_t)1 << 29)) >> 30;
    if (v >= ((uint64_t)2 << 30)) {
      v >>= 1;
      result += Q >> i;
    }
  }
  return result;
}

static int32_t pow2q(int32_t x) {
  static const int32_t roots[15] = {
    1518500250, 1276901417, 1170923762, 1121280436, 1097253708,
    1085434106, 1079572136, 1076653033, 1075196443, 1074468888,
    1074105294, 1073923544, 1073832680, 1073787251, 1073764537
  };
  int whole = x / Q;
  int fraction = x - whole * Q;
  if (fraction < 0) {
    whole--;
    fraction += Q;
  }
  int64_t v = (int64_t)1 << 30;
  for (int i = 0; i < 15; i++)
    if (fraction & (Q >> (i + 1)))
      v = (v * roots[i] + ((int64_t)1 << 29)) >> 30;
  if (whole >= 0) {
    if (whole > 15)
      return INT32_MAX;
    v *= (int64_t)1 << whole;
  } else {
    if (whole < -30)
      return 0;
    v >>= -whole;
  }
  return sat32((v + Q / 2) / Q);
}

static int32_t db_gain_fraction(int32_t db) {
  int whole = db / Q;
  int32_t frac = db - whole * Q;
  if (frac < 0) {
    whole--;
    frac += Q;
  }
  return mix(db_gain(whole), db_gain(whole + 1), frac);
}

static void play_effect(sj_chip *sj, int code) {
  const uint8_t *q = fxdata + fxat[code - 200];
  const uint8_t *end = fxdata + fxat[code - 199];
  int bend = 44 * (sj->bend - 5) + (sj->bend < 5 ? 22 : 0);
  sj->nseg = 0;
  while (q < end) {
    fxpart p;
    q = fx_decode(q, &p);
    frame a = silent_frame(), b = silent_frame();
    for (int k = 0; k < NTONE; k++) {
      a.f[k] = bent(p.fa[k], bend);
      b.f[k] = bent(p.fb[k], bend);
      a.a[k] = p.v[k] * 16;
      b.a[k] = p.ve[k] * 16;
    }
    if (code >= 240 && code <= 251) {
      static const int row[4] = {697, 770, 852, 941};
      static const int col[3] = {1209, 1336, 1477};
      int d = code - 240;
      int r = d == 0 || d > 9 ? 3 : (d - 1) / 3;
      int c = d == 0 ? 1 : d == 10 ? 0 : d == 11 ? 2 : (d - 1) % 3;
      a.f[0] = b.f[0] = bent(row[r], bend);
      a.f[1] = b.f[1] = bent(col[c], bend);
      a.f[2] = b.f[2] = 0;
      a.a[0] = b.a[0] = a.a[1] = b.a[1] = 31 * Q;
      a.a[2] = b.a[2] = 0;
    }
    a.lv = b.lv = db_gain(p.lv);
    a.nf = b.nf = p.nf * Q;
    a.nw = b.nw = p.nw * Q;
    a.na = b.na = p.nv * Q;
    int duration = (int)(((int64_t)p.ms * CHIP_RATE * (147 - sj->speed) +
                          66000) / 132000);
    int index = sj->nseg;
    add_segment(sj, duration, a, b, (p.flags & (FX_VOICED | FX_PULSED)) != 0);
    if (sj->nseg != index) {
      segment *s = &sj->seg[index];
      s->flags = p.flags;
      s->gate = ticks(p.gate);
      s->pa = p.pa;
      s->pb = p.pb;
      s->lr = p.lr;
    }
  }
  sj->effect = true;
  sj->pon = false;
  sj->onset = sj->onset_from = 0;
  sj->onset_gain = sj->release_gain = Q;
  sj->thump = sj->wfloor = sj->lpa = 0;
  const uint8_t *structure = fxs[code - 200];
  sj->fxburst = structure[2] * Q / 64;
  int burst_hz = structure[3] ? structure[3] * 32 : 800;
  sj->fxbk = Q - exp_neg(ratio((int64_t)burst_hz * 205887, 8000 * Q));
  sj->fxblp = 0;
  sj->fxburst_ticks = ticks(structure[5] ? structure[5] : 5);
  sj->bscale = structure[6] ? structure[6] * Q / 100 : Q;
  sj->attack = ticks(fxs[code - 200][0]);
  sj->release = ticks(fxs[code - 200][1] ? fxs[code - 200][1] : 25);
  int hp_hz = fxs[code - 200][4] * 16;
  sj->hpcoef = hp_hz ? ratio(8000 * Q, 8000 * Q + (int64_t)205887 * hp_hz) : 0;
  start_segments(sj);
}

static int32_t noise_band(sj_chip *sj, int32_t centre, int32_t width,
                          int32_t excitation, int32_t hpcoef) {
  if (!sj->noise_coefficients_valid ||
      centre != sj->noise_centre || width != sj->noise_width) {
    int32_t x = mulq(width > 10 * Q ? width : 10 * Q, 102944) / CHIP_RATE;
    int32_t r = exp_neg(x);
    uint32_t phase = 0;
    if (centre > 0) {
      /* 131072/8026 = 65536/4013; the scaled remainder fits in 32 bits. */
      uint32_t whole = (uint32_t)centre / 4013u;
      uint32_t remainder = (uint32_t)centre - whole * 4013u;
      phase = (whole << 16) + (remainder << 16) / 4013u;
    }
    int32_t c = sin_phase(phase + 0x40000000u);
    int32_t r2 = mulq(r, r);
    int32_t oneplus = Q + r2;
    int32_t term = mulq(oneplus, oneplus) - 4 * mulq(r2, mulq(c, c));
    if (term < 0)
      term = 0;
    int32_t power = mulq(Q - r2, ratio(term, oneplus));
    sj->noise_r2 = r2;
    sj->noise_a1 = 2 * mulq(r, c);
    sj->noise_gain = (int32_t)isqrt64((uint64_t)(power > 0 ? power : 0) * Q);
    sj->noise_centre = centre;
    sj->noise_width = width;
    sj->noise_coefficients_valid = true;
  }
  int64_t y = (int64_t)sj->noise_gain * excitation +
              rounded_div((int64_t)sj->noise_a1 * sj->nz[0] -
                          (int64_t)sj->noise_r2 * sj->nz[1], Q);
  const int64_t limit = (int64_t)8 * Q * Q;
  if (y > limit)
    y = limit;
  else if (y < -limit)
    y = -limit;
  sj->nz[1] = sj->nz[0];
  sj->nz[0] = y;
  if (hpcoef) {
    for (int k = 0; k < 2; k++) {
      int64_t o = rounded_div((int64_t)hpcoef *
                              (sj->hp[k * 2 + 1] + y - sj->hp[k * 2]), Q);
      sj->hp[k * 2] = y;
      sj->hp[k * 2 + 1] = o;
      y = o;
    }
  }
  return sat32(rounded_div(y, Q));
}

static int32_t output_stage(sj_chip *sj, int32_t v, bool voice, bool vbed) {
  v = mulq(v, sj->volume_scale);
  if (sj->effect)
    v = sat32((int64_t)v + mulq(2294, mulq(v, v)));
  int32_t r = noise(sj);
  if (voice || sj->effect) {
    int32_t magnitude = v == INT32_MIN ? INT32_MAX : abs(v);
    int32_t decay = mulq(sj->bedhold, 32564);
    sj->bedhold = magnitude > decay ? magnitude : decay;
  }
  if (voice) {
    v = sat32((int64_t)v + mulq(1573, mulq(r, sj->bedhold)));
  } else {
    int32_t pole = sj->effect ? Q / 2 : 22641;
    sj->bed = sat32((int64_t)sj->bed +
                     mulq(pole, sat32((int64_t)v - sj->vprev - sj->bed)));
    int32_t depth = sj->effect ? 1534 : 2556;
    int32_t bed = mulq(mulq(depth, sj->bscale), mulq(2 * r, sj->bed));
    v = sat32((int64_t)v + bed);
    if (sj->effect)
      v = sat32((int64_t)v + mulq(vbed ? 3146 : 1573, mulq(r, sj->bedhold)));
  }
  sj->vprev = v;
  return v;
}

static bool scp_audible(const sj_chip *sj) {
  return sj->volume && (sj->reg[11] | sj->reg[12] | sj->reg[13] |
                        sj->reg[14] | sj->reg[15]);
}

static int32_t scp_tick(sj_chip *sj) {
  int ctl = sj->reg[8], rate = sj->reg[0], env = Q;
  if (ctl & 0xc0) {
    if (!rate)
      env = 0;
    else {
      int period = (8000 + rate - 1) / rate;
      switch (rate) {
      case 44: case 51: case 53: case 56: case 63: case 77:
      case 87: case 88: case 92: case 104: case 127: case 151: period++;
      }
      if (sj->eage >= period)
        sj->eage = 0;
      if (!sj->eage && (ctl & 0x40))
        memset(sj->sph, 0, 3 * sizeof sj->sph[0]);
      int age = sj->eage++;
      switch (ctl & 3) {
      case 1: env = (Q + sin_phase(((uint32_t)ratio(age, period) << 17) + 0x40000000u)) / 2; break;
      case 2: env = ratio(age, period); break;
      case 3: env = ratio(age, period) < Q / 2 ? Q : 0; break;
      default: env = age < 58 ? Q - (age * Q + 29) / 58 : 0; break;
      }
    }
  }
  int32_t s13 = 0, s45 = 0;
  for (int k = 0; k < NTONE; k++) {
    int32_t value = sj->reg[11 + k] * sin_phase(sj->sph[k]);
    if (k < 3)
      s13 += value;
    else
      s45 += value;
    int32_t hz = sj->reg[1 + k] * Q;
    if (k >= 3 && sj->reg[6])
      hz = mulq(hz, Q + (int32_t)((int64_t)sj->reg[6] * noise(sj) * 2 / 255));
    sj->sph[k] += phase_step(hz);
  }
  int32_t v = ctl & 0x40 ? -mulq(s13 / 128, env) : mulq(s13 / 128, 19661);
  v += mulq(mulq(s45 / 128, 9830), ctl & 0x80 ? (Q + env) / 2 : Q);
  return output_stage(sj, mulq(v, 64632), true, false);
}

static void next_command(sj_chip *sj);

static void finish_sound(sj_chip *sj) {
  sj->rom_segment = NULL;
  if (sj->copies > 0 && sj->copy_code >= 128 && sj->copy_code <= 199) {
    sj->copies--;
    play_allophone(sj, sj->copy_code, true);
    return;
  }
  if (sj->active_code >= 128) {
    sj->prev_code = sj->active_code;
    sj->fast = sj->slow = sj->stress = sj->relax = false;
  }
  sj->head = (sj->head + sj->executing) % SJ_BUFFER_SIZE;
  sj->count -= sj->executing;
  sj->executing = 0;
  sj->sounding = false;
}

static void rom_miss(sj_chip *sj, unsigned n) {
  sj->rom_matching = false;
  sj->rom_mismatch = true;
#if ATARIVOX_PROFILE
  if (!sj->rom_stats.misses) {
    unsigned length = sj->rom_length;
    if (length > sizeof sj->rom_stats.prefix) length = sizeof sj->rom_stats.prefix;
    memcpy(sj->rom_stats.prefix, sj->rom_prefix, length);
    unsigned future = n;
    while (length < sizeof sj->rom_stats.prefix && future < (unsigned)sj->count)
      sj->rom_stats.prefix[length++] = sj->buf[(sj->head + future++) % SJ_BUFFER_SIZE];
    sj->rom_stats.prefix_length = length;
  }
  ++sj->rom_stats.misses;
#else
  (void)n;
#endif
}

static bool rom_controls_equal(const sj_controls *a, const sj_controls *b) {
  return a->volume == b->volume && a->speed == b->speed &&
         a->pitch == b->pitch && a->bend == b->bend && a->repeat == b->repeat &&
         a->fast == b->fast && a->slow == b->slow &&
         a->stress == b->stress && a->relax == b->relax;
}

static void rom_track_word(sj_chip *sj, unsigned n) {
  bool complete = false, continued = false;
  if (sj->rom_matching) {
    for (unsigned w = 0; w < sj->rom_bank->count; ++w) {
      const rom_word *word = &sj->rom_bank->words[w];
      if (!word->needed || word->length < sj->rom_length ||
          memcmp(word->commands, sj->rom_prefix, sj->rom_length) ||
          (word->count && sj->rom_controls_valid &&
           !rom_controls_equal(&word->controls, &sj->rom_controls))) continue;
      if (word->length == sj->rom_length) complete = true;
      if (word->length < sj->rom_length + n) continue;
      bool fits = true;
      unsigned compare = word->length - sj->rom_length;
      if (compare > (unsigned)sj->count) compare = sj->count;
      for (unsigned i = 0; i < compare; ++i)
        if (word->commands[sj->rom_length + i] != sj->buf[(sj->head + i) % SJ_BUFFER_SIZE])
          fits = false;
      if (fits) continued = true;
    }
    if (complete && sj->rom_length)
      sj->rom_boundaries |= 1u << (sj->rom_length - 1);
    /* A literal pause can also prefix a longer word. Retain its possible
     * boundary until received bytes distinguish the two interpretations. */
    if (!complete && !continued && sj->rom_matching) {
      for (unsigned offset = sj->rom_length; offset > 0; --offset) {
        if (!(sj->rom_boundaries & (1u << (offset - 1)))) continue;
        sj_controls controls;
        bool has_controls = false;
        for (unsigned at = offset; at < sj->rom_length;) {
          uint8_t code = sj->rom_prefix[at];
          if (code <= 6 || code == 30 || code >= 128) {
            controls = sj->rom_history[at];
            has_controls = true;
            break;
          }
          at += sj_command_size(code);
        }
        if (!has_controls) {
          uint8_t code = sj->buf[sj->head];
          if (code <= 6 || code == 30 || code >= 128) {
            sj_get_controls(sj, &controls);
            has_controls = true;
          }
        }
        unsigned length = sj->rom_length - offset;
        bool found = false;
        for (unsigned w = 0; w < sj->rom_bank->count; ++w) {
          const rom_word *word = &sj->rom_bank->words[w];
          if (!word->needed || word->length < length + n ||
              memcmp(word->commands, sj->rom_prefix + offset, length) ||
              (word->count && has_controls &&
               !rom_controls_equal(&word->controls, &controls))) continue;
          bool fits = true;
          for (unsigned i = 0; i < n; ++i)
            if (word->commands[length + i] != sj->buf[(sj->head + i) % SJ_BUFFER_SIZE])
              fits = false;
          if (fits) { found = true; break; }
        }
        if (!found) continue;
        memmove(sj->rom_prefix, sj->rom_prefix + offset, length);
        memmove(sj->rom_history, sj->rom_history + offset, length * sizeof sj->rom_history[0]);
        sj->rom_length = length;
        sj->rom_boundaries = offset == 32 ? 0 : sj->rom_boundaries >> offset;
        sj->rom_word = NULL;
        sj->rom_controls_valid = has_controls;
        if (has_controls) sj->rom_controls = controls;
        return;
      }
    }
  }
  if (!sj->rom_matching || (complete && !continued)) {
    sj->rom_length = 0;
    sj->rom_matching = true;
    sj->rom_word = NULL;
    sj->rom_controls_valid = false;
    sj->rom_boundaries = 0;
  }
}

static bool rom_start(sj_chip *sj, unsigned n) {
  if (!sj->rom_matching) return false;
  const rom_word *match = NULL;
  unsigned match_score = 0;
  bool match_exact = false;
  for (unsigned w = 0; w < sj->rom_bank->count; ++w) {
    const rom_word *word = &sj->rom_bank->words[w];
    if (!word->needed || word->length < sj->rom_length ||
        (sj->rom_bank->stream_words &&
         !rom_controls_equal(&word->controls, &sj->rom_controls)) ||
        memcmp(word->commands, sj->rom_prefix, sj->rom_length)) continue;
    unsigned future = word->length - sj->rom_length;
    unsigned available = sj->count - n;
    unsigned compare = available < future ? available : future;
    bool fits = true;
    for (unsigned i = 0; i < compare; ++i)
      if (word->commands[sj->rom_length + i] != sj->buf[(sj->head + n + i) % SJ_BUFFER_SIZE])
        fits = false;
    if (!fits || (!sj->rom_bank->stream_words && available > future &&
        sj->buf[(sj->head + n + future) % SJ_BUFFER_SIZE] != 31)) continue;
    /* A compatible word supplies only the current received phoneme, not its
     * future commands. Keep that context until new bytes exclude it. */
    if (sj->rom_bank->stream_words) {
      unsigned score = compare;
      bool exact = available == future;
      if (!match || score > match_score ||
          (score == match_score && exact && !match_exact) ||
          (score == match_score && exact == match_exact && word == sj->rom_word)) {
        match = word;
        match_score = score;
        match_exact = exact;
      }
    } else {
      if (!match) match = word;
      if (word == sj->rom_word) { match = word; break; }
    }
  }
  if (!match) {
    rom_miss(sj, n);
    return false;
  }
  unsigned position = sj->rom_length - n;
  for (unsigned i = 0; i < match->count; ++i) {
    if (match->segments[i].position != position) continue;
    const rom_segment *segment = &match->segments[i];
    if (sj->rom_word == match && sj->rom_segment == segment) return true;
    unsigned elapsed = 0;
    if (sj->sounding)
      elapsed = sj->rom_segment ? sj->rom_tick : sj->elapsed;
    /* A newly resolved context can have a shorter release. Finish the current
     * context rather than jumping backwards or reading past the new table. */
    if (elapsed >= segment->length) return sj->rom_segment != NULL;
    sj->rom_word = match;
    sj->rom_segment = segment;
    sj->rom_tick = elapsed;
    sj->rom_fade = elapsed || !segment->start ? 0 : 32;
    sj->rom_from = sj->rom_last;
    sj->copies = 0;
    if (sj->active_code >= 128) sj->repeat = 0;
    sj->joined = false;
    sj->sounding = true;
    return true;
  }
  rom_miss(sj, n);
  return false;
}

static int32_t rom_tick(sj_chip *sj) {
#if ATARIVOX_PROFILE
  ++sj->rom_stats.cached;
#endif
  const pcm_sound *sound = &sj->rom_word->sound;
  uint32_t index = sj->rom_segment->start + sj->rom_tick;
  int32_t sample = sound->samples[index] * (1 << sound->shift);
  if (sj->rom_fade < 32) {
    ++sj->rom_fade;
    sample = sat32(((int64_t)sj->rom_from * (32 - sj->rom_fade) +
                    (int64_t)sample * sj->rom_fade) / 32);
  }
  sj->rom_last = sample;
  if (++sj->rom_tick >= sj->rom_segment->length) finish_sound(sj);
  return sample;
}

static int32_t segment_fraction(sj_chip *sj, int length) {
  if (length <= 1)
    return Q;
  uint32_t denominator = (uint32_t)length - 1;
  if (!sj->tick) {
    sj->segment_position = 0;
    sj->segment_step = Q / denominator;
    sj->segment_remainder = Q % denominator;
    sj->segment_error = denominator / 2;
  }
  /* Exact rounded tick*Q/denominator, with division only at segment start. */
  int32_t position = (int32_t)sj->segment_position;
  sj->segment_position += sj->segment_step;
  sj->segment_error += sj->segment_remainder;
  if (sj->segment_error >= denominator) {
    sj->segment_error -= denominator;
    sj->segment_position++;
  }
  return position;
}

static int32_t synth_tick(sj_chip *sj) {
  if (!sj->sounding)
    next_command(sj);
  if (sj->rom_segment)
    return rom_tick(sj);
  if (!sj->sounding) {
    sj->ptick = 0;
    sj->vstarted = false;
    sj->vcount = 0;
    sj->rom_last = 0;
    if (!scp_audible(sj)) return 0;
#if ATARIVOX_PROFILE
    ++sj->rom_stats.full;
    ++sj->rom_stats.no_prefix;
#endif
    return scp_tick(sj);
  }
#if ATARIVOX_PROFILE
  ++sj->rom_stats.full;
  if (!sj->rom_matching) ++sj->rom_stats.no_prefix;
#endif
  const segment *s = &sj->seg[sj->cur];
  int32_t t = segment_fraction(sj, s->ticks);
  frame f = frame_mix(s->from, &s->to, t);
  if (s->flags & (FX_EXP | FX_EXPDECAY)) {
    for (int k = 0; k < NTONE; k++) {
      int32_t a = s->from.f[k], b = s->to.f[k];
      if ((s->flags & FX_EXP) && a > 0 && b > 0)
        f.f[k] = pow2q(mix(log2q(a), log2q(b), t));
      else if (s->flags & FX_EXPDECAY)
        f.f[k] = mix(b, a, exp_neg(4 * t));
    }
  }
  if (s->lr)
    f.lv = mulq(f.lv, db_gain_fraction(s->lr * t));
  if (s->flags & FX_SMOOTH) {
    if (!sj->elapsed)
      memcpy(sj->xa, f.a, sizeof sj->xa);
    for (int k = 0; k < NTONE; k++) {
      bool onoff = f.a[k] < Q / 2 || sj->xa[k] < Q / 2 ||
                   (sj->xa[k] < f.a[k] / 2 && sj->xa[k] < 2 * Q);
      sj->xa[k] = onoff ? sj->xa[k] + (f.a[k] - sj->xa[k]) / 24 : f.a[k];
      f.a[k] = sj->xa[k];
    }
  } else {
    memcpy(sj->xa, f.a, sizeof sj->xa);
  }
  if (sj->effect) {
    if (!sj->fslon) {
      for (int k = 0; k < NTONE; k++) {
        sj->fsl[k] = sj->ftg[k] = f.f[k];
        sj->fsn[k] = 0;
      }
      sj->fslon = 1;
    }
    bool voiced = (s->flags & (FX_VOICED | FX_PULSED)) != 0;
    bool plain = !voiced && !sj->fsv;
    sj->fsv = voiced;
    for (int k = 0; k < NTONE; k++) {
      int32_t target = f.f[k];
      bool was = sj->fsa[k] > 0;
      sj->fsa[k] = f.a[k];
      if (f.a[k] <= 0 || !was) {
        sj->fsl[k] = sj->ftg[k] = target;
        sj->fsn[k] = 0;
      } else {
        if (plain && sj->ftg[k] > 0 && target > 0 &&
            ((int64_t)target * 4 > (int64_t)sj->ftg[k] * 5 ||
             (int64_t)sj->ftg[k] * 4 > (int64_t)target * 5)) {
          sj->fsl[k] = (int32_t)(((int64_t)sj->fsl[k] + target) / 2);
          sj->fsn[k] = 12;
        } else if (sj->fsn[k] > 0) {
          sj->fsn[k]--;
        } else {
          sj->fsl[k] = target;
        }
        sj->ftg[k] = target;
        f.f[k] = sj->fsl[k];
      }
    }
  } else {
    sj->fslon = 0;
  }
  sj->last = f;
  int32_t v = 0, env = Q;
  int32_t want = s->voiced && sj->pitch ? Q : 0;
  if (!(s->flags & FX_SMOOTH) || !sj->elapsed)
    sj->xv = want;
  else if (want > sj->xv)
    sj->xv += (want - sj->xv) / 24;
  else
    sj->xv = want;
  if (s->voiced && sj->pitch) {
    if (sj->ptick <= 0) {
      int32_t rate = sj->pitch * Q + mix(s->pa * Q, s->pb * Q, t);
      if (rate < 10 * Q)
        rate = 10 * Q;
      int step = (int)((int64_t)rate * 2 / 8000);
      sj->period = s->flags & (FX_VOICED | FX_PULSED) ?
        (int)(((int64_t)8000 * Q + rate - 1) / rate) : 65536 / step + 1;
      if ((s->flags & (FX_VOICED | FX_PULSED)) && rate % Q == 0) {
        switch (rate / Q) {
        case 44: case 51: case 53: case 56: case 63: case 77:
        case 87: case 88: case 92: case 104: case 127: case 151: sj->period++;
        }
      }
      sj->ptick = sj->period;
      if (!sj->vstarted)
        sj->vcount = 0;
      if (!sj->effect && sj->aplain && !sj->vafter && ++sj->vcount == 3)
        sj->ptick += 12;
      if (!sj->effect && !sj->joined && sj->active_code >= 128 &&
          sj->active_code <= 199 &&
          (allophones[sj->active_code - 128].kind == K_VOWEL ||
           allophones[sj->active_code - 128].kind == K_GLIDE ||
           (sj->active_code >= 145 && sj->active_code <= 148)) &&
          sj->total - sj->elapsed < ticks(25)) {
        int left = sj->total - sj->elapsed;
        sj->ptick += (14 * (ticks(25) - left) + ticks(25) / 2) / ticks(25);
      }
      sj->vstarted = true;
    }
    if (sj->ptick == sj->period && !(s->flags & FX_PULSED))
      memset(sj->phase, 0, 3 * sizeof sj->phase[0]);
    int age = sj->period - sj->ptick;
    switch (s->flags & FX_SHAPE) {
    case FX_SINE: env = (Q + sin_phase(((uint32_t)ratio(age, sj->period) << 17) + 0x40000000u)) / 2; break;
    case FX_TRI: env = ratio(age, sj->period); break;
    case FX_SQUARE: env = ratio(age, sj->period) < Q / 2 ? Q : 0; break;
    default: env = age <= 0 ? 0 : age < 58 ? Q - (age * Q + 29) / 58 : 0; break;
    }
    int count = !(s->flags & FX_VOICED) || (s->flags & FX_ALL) ? 3 :
                s->flags & FX_ONE ? 1 : 2;
    for (int k = 0; k < NTONE; k++) {
      if (k >= count && k >= 3 && f.a[k] <= 0 && f.f[k] <= 0)
        continue;
      int32_t tone = mulq(f.a[k], sin_phase(sj->phase[k]));
      if (k < count) {
        int32_t part = mulq(mulq(tone / 128, env), sj->xv);
        v -= s->flags & FX_PULSED ? mulq(part, 19661) : part;
      } else {
        v += mulq(tone / 128, 19661);
      }
      (void)noise_jitter(sj);
      sj->phase[k] += phase_step(f.f[k]);
    }
    sj->ptick--;
  } else {
    sj->ptick = 0;
    sj->vstarted = false;
    sj->vcount = 0;
    sj->wander += mulq(1802, mulq(5134, noise_jitter(sj)) - sj->wander);
    sj->am += mulq(1638, mulq(35896, noise_jitter(sj)) - sj->am);
    for (int k = 0; k < NTONE; k++) {
      v += mulq(mulq(f.a[k], sin_phase(sj->phase[k])) / 128, 19661);
      int32_t hz = (s->flags & FX_WANDER) ? mulq(f.f[k], Q + sj->wander) : f.f[k];
      sj->phase[k] += phase_step(hz);
    }
    v = mulq(v, Q + mulq(sj->am, s->flags & FX_WANDER ? Q : 1966));
  }
  if (f.na > 0) {
    int32_t nf = f.nf, level = Q;
    if ((s->flags & FX_NSWEEP) && s->gate > 0) {
      int32_t p = ratio(sj->tick % s->gate, s->gate);
      int32_t sweep = p < Q / 2 ? p * 2 : (Q - p) * 2;
      nf = mulq(nf, Q / 2 + mulq(44237, sweep));
      level = exp_neg(mulq(18863, sweep));
    }
    int32_t ex = noise(sj);
    if (s->flags & FX_BUZZ) {
      int vper = sj->pitch ? 8000 / sj->pitch + 1 : 92;
      if (sj->bzclk <= 0)
        sj->bzclk = vper;
      ex = sj->bzclk == vper ?
        (int32_t)isqrt64((uint64_t)vper * Q * Q / 12) : 0;
      sj->bzclk--;
      int32_t rate = sj->pitch * Q + mix(s->pa * Q, s->pb * Q, t);
      if (rate < 10 * Q)
        rate = 10 * Q;
      int per = (int)(((int64_t)8000 * Q + rate - 1) / rate);
      if (per > 1023)
        per = 1023;
      int32_t old = sj->bzbuf[(sj->bzpos - (unsigned)per) & 1023];
      sj->bzbuf[sj->bzpos++ & 1023] = ex;
      ex = mulq(ex - mulq(19661, old), 28098) / 4;
    }
    int32_t hp = sj->hpcoef;
    if (sj->effect && !hp && (s->flags & FX_NSWEEP))
      hp = 29315;
    int32_t y = noise_band(sj, nf, f.nw, ex, hp);
    if (hp)
      y = sat32((int64_t)y + mulq(sj->wfloor, ex));
    if (sj->thump && sj->elapsed < ticks(16)) {
      sj->thlp += mulq(sj->thk, ex - sj->thlp);
      y = sat32((int64_t)y + mulq(mulq(sj->thump, sj->thlp),
                                   Q - ratio(sj->elapsed, ticks(16))));
    }
    if (s->flags & FX_ALL)
      level = mulq(level, env);
    v = sat32((int64_t)v + mulq(mulq(mulq(y, f.na) / 128, 28180), level));
  }
  v = mulq(v, f.lv);
  if (s->gate && !(s->flags & FX_NSWEEP) &&
      sj->tick % s->gate >= s->gate * 69 / 100)
    v = mulq(v, 655);
  if (s->flags & FX_DECAY)
    v = mulq(v, exp_neg(mulq(132036, t)));
  if (s->flags & FX_FADE)
    v = mulq(v, Q - t);
  if (s->flags & FX_BUMP)
    v = mulq(v, sin_phase((uint32_t)t << 16));
  if (sj->attack && sj->elapsed < sj->attack) {
    int32_t a = ratio(sj->elapsed, sj->attack);
    v = mulq(v, sj->pon ? Q / 4 + mulq(3 * Q / 4, a) : a);
  }
  if (sj->release && sj->total - sj->elapsed < sj->release)
    v = mulq(v, ratio(sj->total - sj->elapsed, sj->release));
  if (sj->onset && sj->elapsed >= sj->onset_from &&
      sj->elapsed < sj->onset_from + sj->onset)
    v = mulq(v, sj->onset_gain);
  if (sj->onset_from && sj->elapsed >= sj->onset_from)
    v = mulq(v, sj->release_gain);
  if (sj->fxburst && sj->elapsed < sj->fxburst_ticks) {
    sj->fxblp += mulq(sj->fxbk, 2 * noise(sj) - sj->fxblp);
    v = sat32((int64_t)v + mulq(mulq(sj->fxburst, sj->fxblp),
                                Q - ratio(sj->elapsed, sj->fxburst_ticks)));
  }
  if (sj->lpa && sj->elapsed >= sj->lpt) {
    int32_t rise = Q - exp_neg(ratio((int64_t)(sj->elapsed - sj->lpt) * 1000,
                                      25 * CHIP_RATE));
    v = sat32((int64_t)v + mulq(mulq(sj->lpa, sin_phase(sj->lpphase)), rise));
    sj->lpphase += sj->lpstep;
    sj->lpa = mulq(sj->lpa, sj->lpr);
  }
  bool voice = s->voiced && !(s->flags & (FX_VOICED | FX_PULSED));
  bool vbed = (s->flags & FX_VOICED) && !(s->flags & (FX_ALL | FX_SMOOTH));
  v = output_stage(sj, v, voice, vbed);
  sj->elapsed++;
  if (++sj->tick >= s->ticks) {
    sj->tick = 0;
    if (++sj->cur >= sj->nseg)
      finish_sound(sj);
  }
  if (sj->rom_bank) sj->rom_last = v;
  return v;
}

static void reset_controls(sj_chip *sj) {
  sj->volume = SJ_DEFAULT_VOLUME;
  sj->volume_scale = volume_gain(sj->volume);
  sj->speed = SJ_DEFAULT_SPEED;
  sj->pitch = SJ_DEFAULT_PITCH;
  sj->bend = SJ_DEFAULT_BEND;
  sj->repeat = 0;
  sj->fast = sj->slow = sj->stress = sj->relax = false;
}

void sj_power_on(sj_chip *sj) {
  memset(sj, 0, sizeof *sj);
  reset_controls(sj);
  sj->pending_code = -1;
  sj->prev_code = -1;
  sj->rnd = 0x12345678u;
  sj->rnj = 0x9e3779b9u;
  sjfp_set_sample_rate(sj, SJ_SAMPLE_RATE);
  sj->idle_settled = true;
}

sj_chip *sj_new(void) {
  sj_chip *sj = calloc(1, sizeof *sj);
  if (sj)
    sj_power_on(sj);
  return sj;
}

void sj_free(sj_chip *sj) { free(sj); }

void sj_reset(sj_chip *sj) {
  sj->head = sj->count = sj->executing = 0;
  sj->pending_code = -1;
  reset_controls(sj);
  sj->rom_matching = false;
  if (sj->rom_segment) sj->sounding = false;
  sj->rom_segment = NULL;
}

void sj_seed(sj_chip *sj, uint32_t seed) {
  uint32_t r = seed;
  for (int k = 0; k < NTONE; k++) {
    r = r * 1664525u + 1013904223u;
    sj->phase[k] = r & 0xffffff00u;
  }
  sj->rnd = r;
}

int sj_command_size(uint8_t code) {
  switch (code) {
  case 20: case 21: case 22: case 23: case 24:
  case 25: case 26: case 28: case 29: case 30: return 2;
  default: return 1;
  }
}

static bool scp_byte(sj_chip *sj, uint8_t c) {
  if (sj->esc) {
    sj->esc = false;
    if (c >= '0' && c <= '9') {
      sj->scp = c == '0';
      sj->sval = 0;
      sj->slen = 0;
      sj->mtype = sj->maddr = 0;
      return true;
    }
    if (sj->scp) {
      sj->scp = false;
      return true;
    }
    return false;
  }
  if (c == '\\') {
    sj->esc = true;
    return true;
  }
  if (!sj->scp)
    return false;
  if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')) {
    if (sj->slen < 16) {
      sj->slen++;
      if (c <= '9')
        sj->sval = sj->sval * 10 + (c - '0');
    }
    return true;
  }
  uint32_t v = sj->sval;
  sj->sval = 0;
  sj->slen = 0;
  switch (c) {
  case 'H': sj->mtype = (uint8_t)v; break;
  case 'J': sj->maddr = (uint8_t)v; break;
  case 'N':
    if (!sj->mtype && sj->maddr < 16) {
      int a = sj->maddr;
      if (a == 7) {
        sj->volume = v > 127 ? 127 : (uint8_t)v;
        sj->volume_scale = volume_gain(sj->volume);
      } else if (a <= 5)
        sj->reg[a] = (uint16_t)(v > 3999 ? 3999 : v);
      else if (a >= 11)
        sj->reg[a] = (uint16_t)(v > 31 ? 31 : v);
      else if (a == 6 || a == 8)
        sj->reg[a] = (uint16_t)(v > 255 ? 255 : v);
    }
    break;
  case 'R': sj->count = sj->executing; break;
  case 'S': sj->hold = true; break;
  case 'T': sj->hold = false; break;
  case 'W': sj_power_on(sj); break;
  case 'X': sj->scp = false; break;
  default: break;
  }
  return true;
}

bool sj_write(sj_chip *sj, uint8_t code, uint8_t data) {
  const bool scp_opening = (!sj->scp && !sj->esc && code == '\\') ||
                           (sj->esc && code == '0');
  if (sj_command_size(code) == 1 && scp_byte(sj, code)) {
    if (!scp_opening) sj->rom_matching = false;
    return true;
  }
  int n = sj_command_size(code);
  if (sj->count + n > SJ_BUFFER_SIZE)
    return false;
  sj->buf[(sj->head + sj->count) % SJ_BUFFER_SIZE] = code;
  if (n == 2)
    sj->buf[(sj->head + sj->count + 1) % SJ_BUFFER_SIZE] = data;
  sj->count += n;
  if (sj->rom_bank && sj->rom_matching && sj->sounding)
    rom_start(sj, sj->executing);
  return true;
}

bool sj_write_byte(sj_chip *sj, uint8_t byte) {
  if (sj->pending_code >= 0) {
    uint8_t code = (uint8_t)sj->pending_code;
    sj->pending_code = -1;
    return sj_write(sj, code, byte);
  }
  if (sj->scp || sj->esc)
    return sj_write(sj, byte, 0);
  if (sj_command_size(byte) == 2) {
    sj->pending_code = byte;
    return true;
  }
  return sj_write(sj, byte, 0);
}

bool sj_buffer_half_full(const sj_chip *sj) { return sj->count > SJ_BUFFER_HALF_FULL; }
bool sj_speaking(const sj_chip *sj) { return sj->speaking; }
int sj_buffered(const sj_chip *sj) { return sj->count; }

void sj_get_controls(const sj_chip *sj, sj_controls *c) {
  c->volume = sj->volume;
  c->speed = sj->speed;
  c->pitch = sj->pitch;
  c->bend = sj->bend;
  c->repeat = sj->repeat;
  c->fast = sj->fast;
  c->slow = sj->slow;
  c->stress = sj->stress;
  c->relax = sj->relax;
  c->pending_code = sj->pending_code;
}

void sj_set_controls(sj_chip *sj, const sj_controls *c) {
  sj->volume = c->volume > 127 ? 127 : c->volume;
  sj->volume_scale = volume_gain(sj->volume);
  sj->speed = c->speed > 127 ? 127 : c->speed;
  sj->pitch = c->pitch;
  sj->bend = c->bend > 15 ? 15 : c->bend;
  sj->repeat = c->repeat;
  sj->fast = c->fast;
  sj->slow = c->slow;
  sj->stress = c->stress;
  sj->relax = c->relax;
  sj->pending_code = c->pending_code >= 0 && c->pending_code < 256 &&
                     sj_command_size((uint8_t)c->pending_code) == 2 ?
                     c->pending_code : -1;
}

const char *sj_sound_name(uint8_t code) {
  return code >= 128 && code <= 254 ? names[code - 128] : NULL;
}

static void apply_control(sj_chip *sj, uint8_t code, uint8_t data) {
  switch (code) {
  case 7: sj->fast = true; break;
  case 8: sj->slow = true; break;
  case 14: sj->stress = true; break;
  case 15: sj->relax = true; break;
  case 20:
    sj->volume = data > 127 ? 127 : data;
    sj->volume_scale = volume_gain(sj->volume);
    break;
  case 21: sj->speed = data > 127 ? 127 : data; break;
  case 22: sj->pitch = data; break;
  case 23: sj->bend = data > 15 ? 15 : data; break;
  case 26: sj->repeat = data; break;
  case 31: reset_controls(sj); break;
  default: break;
  }
}

static void next_command(sj_chip *sj) {
  static const int pauses[7] = {20, 90, 188, 648, 15, 30, 59};
  while (sj->count > 0 && !sj->sounding && !sj->hold) {
    uint8_t code = sj->buf[sj->head];
    int n = sj_command_size(code);
    uint8_t data = n == 2 ? sj->buf[(sj->head + 1) % SJ_BUFFER_SIZE] : 0;
    sj->executing = n;
    sj->active_code = code;
    if (sj->rom_bank) {
      if (sj->rom_bank->stream_words) rom_track_word(sj, n);
      if (code == 31) {
        sj->rom_length = 0;
        sj->rom_matching = true;
        sj->rom_word = NULL;
        sj->rom_controls_valid = false;
        sj->rom_boundaries = 0;
      }
      if (sj->rom_matching) {
        if (sj->rom_length + n > ROM_BYTES) {
          rom_miss(sj, n);
        } else {
          if (sj->rom_bank->stream_words)
            sj_get_controls(sj, &sj->rom_history[sj->rom_length]);
          sj->rom_prefix[sj->rom_length++] = code;
          if (n == 2) sj->rom_prefix[sj->rom_length++] = data;
        }
      }
      if (code <= 6 || code == 30 || (code >= 128 && code <= 254)) {
        if (sj->rom_bank->stream_words && !sj->rom_controls_valid) {
          sj_get_controls(sj, &sj->rom_controls);
          sj->rom_controls_valid = true;
        }
        if (rom_start(sj, n)) return;
      }
    }
    if (code <= 6 || code == 30) {
      int ms = code == 30 ? data * 10 : speed_ms(sj, pauses[code], true, false);
      frame silence = silent_frame();
      sj->nseg = 0;
      add_segment(sj, ticks(ms), silence, silence, false);
      sj->attack = sj->release = 0;
      sj->effect = false;
      sj->joined = false;
      sj->copies = 0;
      start_segments(sj);
    } else if (code >= 128 && code <= 199) {
      sj->copies = sj->repeat > 1 ? sj->repeat - 1 : 0;
      sj->copy_code = code;
      play_allophone(sj, code, false);
      sj->repeat = 0;
      sj->joined = next_sound(sj, n) >= 128;
    } else if (code >= 200 && code <= 254) {
      sj->copies = 0;
      play_effect(sj, code);
      sj->repeat = 0;
      sj->joined = false;
    } else {
      apply_control(sj, code, data);
    }
    if (!sj->sounding) {
      sj->head = (sj->head + n) % SJ_BUFFER_SIZE;
      sj->count -= n;
      sj->executing = 0;
    }
  }
}

static unsigned rom_address(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

static uint32_t rom_get32(const uint8_t* data) {
  return rom_address(data) | (uint32_t)rom_address(data + 2) << 16;
}

static bool rom_allocate(sjfp_rom_bank *bank, unsigned capacity, enum sjfp_rom_result *result) {
  bank->words = calloc(capacity, sizeof *bank->words);
  if (!bank->words) {
    *result = SJFP_ROM_NOMEM;
    return false;
  }
  bank->capacity = capacity;
  return true;
}

static bool rom_thumb_arguments(const uint8_t *image, size_t size, unsigned call,
                                unsigned arguments[2]) {
  arguments[0] = arguments[1] = UINT_MAX;
  for (unsigned at = call - 6; at < call; at += 2) {
    unsigned op = rom_address(image + at);
    if ((op & 0xfe00) == 0x4800) {
      unsigned literal = ((at + 4) & ~3u) + (op & 255) * 4;
      if (literal > size - 4) return false;
      arguments[(op >> 8) & 1] = rom_get32(image + literal);
    } else if (op == 0x2100) {
      arguments[1] = 0;
    } else if ((op & 0xf800) != 0x6000 && (op & 0xf800) != 0x7000 &&
               (op & 0xf800) != 0x8000) {
      arguments[0] = arguments[1] = UINT_MAX;
    }
  }
  return arguments[0] != UINT_MAX && arguments[1] != UINT_MAX;
}

static bool rom_extract_ruby(const uint8_t *image, size_t size, sjfp_rom_bank *bank,
                             rom_layout *layout, enum sjfp_rom_result *result) {
  bool cdfj = false;
  for (unsigned at = 0; at + 12 <= 0x800; at += 4)
    if (!memcmp(image + at, "CDFJCDFJCDFJ", 12)) { cdfj = true; break; }
  if (!cdfj) return false;
  unsigned entry;
  /* ARM queue: copy an FF-terminated first stream, then append an optional
   * second stream, bounded by its 64-byte staging buffer. */
  for (entry = 0x800; entry + 0x58 <= size - 0x1000; entry += 2) {
    const uint8_t *p = image + entry;
    if (rom_address(p) == 0xb570 && (rom_address(p + 2) & 0xff00) == 0x4d00 &&
        rom_address(p + 4) == 0x682b && rom_address(p + 6) == 0x2b00 &&
        (rom_address(p + 8) & 0xff00) == 0xd100 &&
        (rom_address(p + 10) & 0xff00) == 0x4c00 &&
        rom_address(p + 12) == 0x5cc6 && rom_address(p + 18) == 0x54e6 &&
        rom_address(p + 20) == 0x2eff && rom_address(p + 24) == 0x3301 &&
        rom_address(p + 26) == 0x2b40 && rom_address(p + 30) == 0x001a &&
        rom_address(p + 32) == 0x2900 && rom_address(p + 54) == 0x28ff &&
        rom_address(p + 62) == 0xbc70) break;
  }
  if (entry + 0x58 > size - 0x1000) return false;
  if (!rom_allocate(bank, ROM_VARIANTS, result)) return false;
  unsigned calls = 0;
  for (unsigned at = 0x800; at + 4 <= size - 0x1000; at += 2) {
    unsigned hi = rom_address(image + at), lo = rom_address(image + at + 2);
    if ((hi & 0xf800) != 0xf000 || (lo & 0xf800) != 0xf800) continue;
    int32_t displacement = ((hi & 0x7ff) << 12) | ((lo & 0x7ff) << 1);
    if (displacement & 0x400000) displacement -= 0x800000;
    if ((int32_t)(at + 4) + displacement != (int32_t)entry) continue;
    unsigned arguments[2];
    if (!rom_thumb_arguments(image, size, at, arguments) || !arguments[0]) return false;
    ++calls;
    for (unsigned a = 0; a < 2; ++a) {
      unsigned address = arguments[a];
      if (!address) continue;
      if (address < size - 0x1000 || address >= size || bank->count == ROM_WORDS)
        return false;
      rom_word *word = &bank->words[bank->count];
      word->length = 0;
      memset(word->commands, 0, sizeof word->commands);
      while (image[address] != 255) {
        uint8_t code = image[address++];
        if (!(code <= 8 || code == 14 || code == 15 ||
              (code >= 20 && code <= 23) || code == 26 || code == 30 ||
              code == 31 || code >= 128)) return false;
        unsigned bytes = sj_command_size(code);
        if (word->length + bytes > ROM_BYTES || address + bytes - 1 >= size) return false;
        word->commands[word->length++] = code;
        if (bytes == 2) word->commands[word->length++] = image[address++];
      }
      if (!word->length) return false;
      unsigned i = 0;
      while (i < bank->count && (bank->words[i].length != word->length ||
             memcmp(bank->words[i].commands, word->commands, word->length))) ++i;
      if (i == bank->count) ++bank->count;
    }
  }
  if (calls < 2 || bank->count < 3) return false;
  bank->stream_words = true;
  layout->word_count = layout->phrase_count = bank->count;
  return true;
}

static bool rom_extract_frantic(const uint8_t *image, size_t size, sjfp_rom_bank *bank,
                                rom_layout *layout, enum sjfp_rom_result *result) {
  static const uint8_t startup[] = {
    0x0f,0x48,0x02,0x68,0x00,0x2a,0x14,0xd4,0x01,0x32,0x02,0x60,0x01,0x2a,0x10,0xd1,
    0x00,0x20,0x0c,0x49,0x0c,0x4a,0x89,0x1a,0x04,0x39,0x01,0xd4,0x50,0x50,0xfb,0xd1,
    0x0a,0x48,0x0b,0x49,0x0b,0x4a,0x89,0x1a,0x04,0x39,0x02,0xd4,0x43,0x58,0x53,0x50
  };
  static const uint8_t dispatch[] = {
    0x70,0xb5,0x00,0x25,0x2b,0x48,0x43,0x68,0x9d,0x73,0x5b,0x78,0x9b,0x07,0x2a,0xd5,
    0x29,0x4b,0x5a,0x69,0x01,0x6c,0x52,0x00,0x51,0x5e,0x9a,0x69,0x8c,0x5c,0xff,0x2c,
    0x29,0xd0,0xaa,0x42,0x0a,0xd0,0x89,0x18,0x01,0x39,0x09,0x78,0x15,0x29,0x1d,0xd1
  };
  static const uint8_t phrase_dispatch[] = {
    0xd9,0x68,0x80,0x6b,0x49,0x00,0x1a,0x69,0x09,0x5e,0x89,0x5c,0xff,0x29,0xef,0xd0,
    0x25,0x29,0x0e,0xd1
  };
  bool cdfj = false, found = false;
  for (unsigned at = 0; at + 12 <= 0x800; at += 4)
    if (!memcmp(image + at, "PLUSCDFJ\x01\0\0\0", 12)) { cdfj = true; break; }
  if (!cdfj) return false;
  unsigned entry = rom_get32(image + 0x17f8) & ~1u;
  if (entry > size - 0x60 || memcmp(image + entry, startup, sizeof startup)) return false;
  unsigned data = rom_get32(image + entry + 0x4c);
  if (rom_get32(image + entry + 0x50) != 0x4000164c ||
      rom_get32(image + entry + 0x54) != 0x40001600 ||
      data > size - 68) return false;
  for (unsigned at = entry + sizeof startup; at + 0xc0 <= size; at += 2)
    if (!memcmp(image + at, dispatch, sizeof dispatch) &&
        !memcmp(image + at + 0x76, phrase_dispatch, sizeof phrase_dispatch) &&
        rom_get32(image + at + 0xb4) == 0x40001600 &&
        rom_get32(image + at + 0xb8) == 0x4000164c &&
        rom_get32(image + at + 0xbc) == 0x400017cc) {
      found = true;
      break;
    }
  if (!found) return false;
  unsigned words = rom_get32(image + data + 64);
  unsigned phrases = rom_get32(image + data + 56);
  if (words >= size || phrases <= words || phrases > size - 2 ||
      phrases - words != 37 * 2) return false;
  unsigned cursor = rom_address(image + words);
  if (cursor < data + 68 || cursor >= size) return false;
  if (!rom_allocate(bank, ROM_VARIANTS, result)) return false;
  for (unsigned w = 0; w < 37; ++w) {
    if (rom_address(image + words + w * 2) != cursor || cursor >= size) return false;
    rom_word *word = &bank->words[bank->count++];
    while (cursor < size && image[cursor] != 255) {
      uint8_t code = image[cursor++];
      if (!(code <= 8 || code == 14 || code == 15 ||
            (code >= 20 && code <= 23) || code == 26 || code == 30 ||
            code == 31 || (code >= 128 && code <= 254))) return false;
      unsigned bytes = sj_command_size(code);
      if (word->length + bytes > ROM_BYTES || cursor + bytes - 1 >= size) return false;
      word->commands[word->length++] = code;
      if (bytes == 2) word->commands[word->length++] = image[cursor++];
    }
    if (!word->length || cursor == size) return false;
    ++cursor;
  }
  unsigned count = 0;
  while (phrases + 2 * count + 1 < size &&
         rom_address(image + phrases + 2 * count) == cursor) {
    if (count == 127) return false;
    unsigned length = 0;
    while (cursor < size && image[cursor] != 255) {
      uint8_t token = image[cursor++];
      if (token > 37 ||
          (token == 37 && (count >= 20 || cursor == size || image[cursor] != 255)))
        return false;
      if (++length > 127) return false;
    }
    if (!length || cursor == size) return false;
    ++cursor;
    ++count;
  }
  if (count < 24) return false;
  while (cursor < size)
    if (image[cursor++] != 255) return false;
  bank->stream_words = true;
  layout->bank = image;
  layout->phrases = image + phrases;
  layout->word_count = 37;
  layout->phrase_count = count;
  layout->frantic_phrases = true;
  return true;
}

static bool rom_finish_strat_word(sjfp_rom_bank *bank) {
  rom_word *word = &bank->words[bank->count];
  if (!word->length) return false;
  unsigned i = 0;
  while (i < bank->count && (bank->words[i].length != word->length ||
         memcmp(bank->words[i].commands, word->commands, word->length))) ++i;
  if (i == bank->count) ++bank->count;
  else memset(word, 0, sizeof *word);
  return bank->count < ROM_WORDS;
}

static bool rom_extract_stratovox(const uint8_t *image, size_t size, sjfp_rom_bank *bank,
                                  rom_layout *layout, enum sjfp_rom_result *result) {
  bool dpc = false;
  for (unsigned at = 0; at + 4 <= 0xc00; ++at)
    if (!memcmp(image + at, "DPC+", 4)) { dpc = true; break; }
  if (!dpc) return false;
  unsigned producers = 0;
  for (unsigned offset = 0xc00; offset + 0x1000 <= size; offset += 0x1000) {
    const uint8_t *p = image + offset;
    for (unsigned at = 0; at + 30 <= 0x1000; ++at) {
      const uint8_t *driver = p + at;
      if (driver[0] != 0xad || driver[1] != 0x80 || driver[2] != 2 ||
          driver[3] != 0x29 || driver[4] != 2 || driver[5] != 0xf0 ||
          driver[7] != 0xa0 || driver[8] != 0 || driver[9] != 0xb1 ||
          driver[11] != 0x49 || driver[12] != 255 || driver[13] != 0xf0 ||
          driver[15] != 0x85 || driver[17] != 0xe6 || driver[18] != driver[10] ||
          driver[19] != 0xd0 || driver[20] != 2 || driver[21] != 0xe6 ||
          driver[22] != (uint8_t)(driver[10] + 1) || driver[23] != 0x38 ||
          driver[24] != 0xad || driver[25] != 0x81 || driver[26] != 2 ||
          driver[27] != 0x29 || driver[28] != 0xfe) continue;
      const uint8_t pointer = driver[10];
      for (unsigned pos = 0; pos + 8 <= 0x1000; ++pos) {
        const uint8_t *code = p + pos;
        if (code[0] != 0xa9 || code[2] != 0x85 || code[3] != pointer ||
            code[4] != 0xa9 || code[6] != 0x85 ||
            code[7] != (uint8_t)(pointer + 1)) continue;
        unsigned address = code[1] | (unsigned)code[5] << 8;
        if (address < 0x8000 || address >= 0xf000) return false;
        unsigned cursor = address & 0xfff;
        if (cursor + 5 > 0x1000 || memcmp(p + cursor, "\\0R", 3)) return false;
        cursor += 3;
        if (p[cursor] == 'V') ++cursor;
        if (p[cursor++] != 'X') return false;
        if (cursor >= 0x1000) return false;
        if (p[cursor] == 255) { ++producers; continue; }
        if (!bank->words && !rom_allocate(bank, ROM_VARIANTS, result)) return false;
        if (bank->count >= ROM_WORDS) return false;
        rom_word *word = &bank->words[bank->count];
        while (cursor < 0x1000 && p[cursor] != 255) {
          uint8_t value = p[cursor++];
          if (!(value <= 8 || value == 14 || value == 15 ||
                (value >= 20 && value <= 23) || value == 26 || value == 30 ||
                value == 31 || (value >= 128 && value <= 254))) return false;
          if (value == 31 && word->length) {
            if (!rom_finish_strat_word(bank)) return false;
            word = &bank->words[bank->count];
          }
          unsigned bytes = sj_command_size(value);
          if (word->length + bytes > ROM_BYTES || cursor + bytes - 1 >= 0x1000)
            return false;
          word->commands[word->length++] = value;
          if (bytes == 2) word->commands[word->length++] = p[cursor++];
        }
        if (cursor == 0x1000 || !rom_finish_strat_word(bank)) return false;
        ++producers;
      }
      break;
    }
  }
  if (producers < 2 || bank->count < 2) return false;
  bank->stream_words = true;
  layout->word_count = layout->phrase_count = bank->count;
  return true;
}

static bool rom_extract_stratogems(const uint8_t *image, size_t size, sjfp_rom_bank *bank,
                                    rom_layout *layout, enum sjfp_rom_result *result) {
  static const uint8_t serial[] = {
    0x49,0xff,0xf0,0x21,0x85,0xef,0xe6,0xd8,0xd0,0x02,0xe6,0xd9,0x38,
    0xad,0x81,0x02,0x29,0xfe,0x69,0x00,0x8d,0x81,0x02,0xc0,0x09,0xf0
  };
  static const uint8_t fetch[] = {
    0x0c,0xfb,0x1f,0xb1,0xd8,0x0c,0xf6,0x1f,0x4c
  };
  if (size != 32768) return false;
  const uint8_t *code = image + 0x2000, *speech = image + 0x7000;
  unsigned driver = 0;
  for (; driver + sizeof serial < 0xf80; ++driver)
    if (!memcmp(code + driver, serial, sizeof serial)) break;
  if (driver + sizeof serial >= 0xf80 ||
      memcmp(speech + 0xfb0, fetch, sizeof fetch) ||
      rom_address(speech + 0xfb9) != 0x3000 + driver) return false;
  unsigned first = UINT_MAX, second = UINT_MAX;
  for (unsigned at = 0; at + 14 < 0xf80; ++at) {
    const uint8_t *p = code + at;
    if (p[0] == 0xbd && p[3] == 0x85 && p[4] == 0xd8 &&
        p[5] == 0xbd && p[8] == 0x85 && p[9] == 0xd9 &&
        p[10] == 0xf8 && p[11] == 0x18)
      first = at;
    if (p[0] == 0xbd && p[3] == 0x85 && p[4] == 0xd9 &&
        p[5] == 0xbd && p[8] == 0x85 && p[9] == 0xd8 &&
        p[10] == 0xe0 && p[11] == 15)
      second = at;
  }
  if (first == UINT_MAX || second == UINT_MAX) return false;
  unsigned lo1 = rom_address(code + first + 1), hi1 = rom_address(code + first + 6);
  unsigned hi2 = rom_address(code + second + 1), lo2 = rom_address(code + second + 6);
  if (lo1 < 0x3000 || hi1 < 0x3000 || hi2 < 0x3000 || lo2 < 0x3000 ||
      lo1 > 0x3ff6 || hi1 > 0x3ff6 || hi2 > 0x3ff0 || lo2 > 0x3ff0)
    return false;
  unsigned addresses[32], count = 0;
  for (unsigned i = 0; i < 26; ++i) {
    unsigned low = i < 10 ? code[(lo1 & 0xfff) + i] : code[(lo2 & 0xfff) + i - 10];
    unsigned high = i < 10 ? code[(hi1 & 0xfff) + i] : code[(hi2 & 0xfff) + i - 10];
    if ((high & 0x7f) != 0x70 && (high & 0x7f) != 0x71 &&
        (high & 0x7f) != 0x72 && (high & 0x7f) != 0x73) return false;
    addresses[count++] = ((high & 15) << 8) | low;
  }
  for (unsigned at = 0; at + 8 <= 0xf80; ++at) {
    const uint8_t *p = code + at;
    if (p[0] != 0xa9 || p[2] != 0x85 || p[3] != 0xd8 ||
        p[4] != 0xa9 || p[6] != 0x85 || p[7] != 0xd9) continue;
    if ((p[5] & 0x7c) != 0x70) return false;
    unsigned address = ((p[5] & 15) << 8) | p[1];
    if (speech[address] == 255) continue;
    unsigned i = 0;
    while (i < count && addresses[i] != address) ++i;
    if (i == count) {
      if (count == 32) return false;
      addresses[count++] = address;
    }
  }
  if (count < 28 || !rom_allocate(bank, ROM_VARIANTS, result)) return false;
  for (unsigned p = 0; p < count; ++p) {
    unsigned at = addresses[p], parts = 0;
    if (speech[at] == '\\') {
      if (at + 4 >= 0xf80 || memcmp(speech + at, "\\0RX", 4)) return false;
      at += 4;
    }
    memset(layout->sequences[p], 255, sizeof layout->sequences[p]);
    while (at < 0xf80 && speech[at] != 255) {
      if (parts == 4 || bank->count == ROM_WORDS) return false;
      rom_word *word = &bank->words[bank->count];
      layout->sequences[p][parts++] = bank->count++;
      while (at < 0xf80 && speech[at] != 255) {
        uint8_t code_byte = speech[at];
        if (!(code_byte <= 8 || code_byte == 14 || code_byte == 15 ||
              (code_byte >= 20 && code_byte <= 23) || code_byte == 26 ||
              code_byte == 30 || code_byte == 31 ||
              (code_byte >= 128 && code_byte <= 254))) return false;
        unsigned bytes = sj_command_size(code_byte);
        if (at + bytes >= 0xf80) return false;
        if (word->length + bytes > ROM_BYTES) break;
        for (unsigned i = 0; i < bytes; ++i)
          word->commands[word->length++] = speech[at++];
      }
      if (!word->length) return false;
    }
    if (!parts || at == 0xf80) return false;
  }
  bank->stream_words = true;
  layout->phrase_count = count;
  layout->word_count = bank->count;
  layout->generated_phrases = true;
  return true;
}

static bool rom_extract_wizard(const uint8_t *image, size_t size, sjfp_rom_bank *bank,
                               rom_layout *layout, enum sjfp_rom_result *result) {
  for (unsigned offset = 0x1000; offset + 0x1000 <= size; offset += 0x1000) {
    const uint8_t *p = image + offset;
    for (unsigned entry = 0; entry + 0x91 < 0x1000; ++entry) {
      const uint8_t *driver = p + entry;
      if (driver[0] != 0xe0 || driver[1] != 255 || driver[2] != 0xf0 ||
          driver[3] != 0x11 || driver[4] != 0x8a || driver[5] != 0x0a ||
          driver[6] != 0xaa || driver[7] != 0xbd || driver[0x0c] != 0xbd ||
          driver[0x1a] != 0xad || driver[0x1b] != 0x80 || driver[0x1c] != 2 ||
          driver[0x46] != 0xc9 || driver[0x47] != 1 ||
          driver[0x51] != 0xbd || driver[0x56] != 0xbd ||
          driver[0x78] != 0x8d || driver[0x79] != 0x81 || driver[0x7a] != 2) continue;
      unsigned phrases = rom_address(driver + 8);
      unsigned low = rom_address(driver + 0x52), high = rom_address(driver + 0x57);
      if (rom_address(driver + 0x0d) != phrases + 1 ||
          low <= 0xd000 + entry + 0x91 || high <= low || high - low > 223 ||
          high - low < 3 || high + high - low >= phrases || phrases >= 0xdfff) return false;
      unsigned count = high - low;
      if (!rom_allocate(bank, ROM_VARIANTS, result)) return false;
      bank->stream_words = true;
      bank->count = count + 32;
      for (unsigned i = 0; i < count; ++i) {
        unsigned address = p[low - 0xd000 + i] | (unsigned)p[high - 0xd000 + i] << 8;
        if (address < 0xd000 + entry + 0x91 || address >= low) return false;
        rom_word *word = &bank->words[i];
        for (unsigned at = address; ; ++at) {
          if (at >= low) return false;
          uint8_t byte = p[at - 0xd000];
          if (byte == 255) break;
          if (word->length == ROM_BYTES) return false;
          word->commands[word->length++] = byte;
        }
        if (!word->length) return false;
        for (unsigned at = 0; at < word->length;) {
          uint8_t code = word->commands[at++];
          if (!(code <= 8 || code == 14 || code == 15 ||
                (code >= 20 && code <= 23) || code == 26 || code == 30 ||
                code == 31 || (code >= 128 && code <= 199))) return false;
          if (sj_command_size(code) == 2 && ++at > word->length) return false;
        }
      }
      layout->bank = p;
      layout->phrases = p + phrases - 0xd000;
      layout->word_count = count;
      for (unsigned i = 0; i < 127 && phrases + 2 * i + 1 < 0xe000; ++i) {
        unsigned address = rom_address(layout->phrases + 2 * i);
        if (address < high + count || address >= phrases) break;
        for (unsigned at = address; ; ++at) {
          if (at >= phrases) return false;
          uint8_t token = p[at - 0xd000];
          if (token == 255) break;
          if (token >= 32) {
            if (token - 32u >= count) return false;
          } else {
            if (!(token <= 8 || token == 14 || token == 15 || token == 31)) return false;
            rom_word *literal = &bank->words[count + token];
            literal->commands[0] = token;
            literal->length = 1;
          }
        }
        ++layout->phrase_count;
      }
      return layout->phrase_count > 1;
    }
  }
  return false;
}

static bool rom_scan_word(sj_chip *source, const rom_word *word, const sj_controls *initial,
                          sj_controls *first, sj_controls *end, bool *sounds) {
  sj_power_on(source);
  sj_set_controls(source, initial);
  *sounds = false;
  for (unsigned at = 0; at < word->length;) {
    uint8_t code = word->commands[at++];
    uint8_t data = sj_command_size(code) == 2 ? word->commands[at++] : 0;
    if (!*sounds && (code <= 6 || code == 30 || code >= 128)) {
      sj_get_controls(source, first);
      *sounds = true;
    }
    if (code >= 128) {
      source->repeat = 0;
      source->fast = source->slow = source->stress = source->relax = false;
    } else
      apply_control(source, code, data);
  }
  sj_get_controls(source, end);
  return true;
}

static bool rom_add_variant(sjfp_rom_bank *bank, sj_chip *source, unsigned index,
                            const sj_controls *initial, sj_controls *end) {
  rom_word *raw = &bank->words[index];
  sj_controls first;
  bool sounds;
  if (!rom_scan_word(source, raw, initial, &first, end, &sounds)) return false;
  if (!sounds) {
    raw->needed = true;
    return true;
  }
  unsigned tail = index;
  for (;;) {
    unsigned i = tail;
    rom_word *word = &bank->words[i];
    if (rom_controls_equal(&word->controls, &first)) {
      word->needed = true;
      return true;
    }
    if (!word->next_variant) break;
    tail = word->next_variant;
  }
  if (bank->count == bank->capacity) return false;
  rom_word *word = &bank->words[bank->count++];
  *word = *raw;
  word->next_variant = 0;
  bank->words[tail].next_variant = bank->count - 1;
  word->initial = *initial;
  word->controls = first;
  word->needed = true;
  return true;
}

typedef struct rom_limits {
  sjfp_rom_abort abort;
  void *context;
  bool expired;
} rom_limits;

static bool rom_aborted(rom_limits *limits) {
  if (limits->abort && limits->abort(limits->context)) limits->expired = true;
  return limits->expired;
}

static bool rom_prepare_streams(sjfp_rom_bank *bank, sj_chip *source, const rom_layout *layout,
                                sj_controls *states, rom_limits *limits) {
  sj_power_on(source);
  sj_get_controls(source, &states[0]);
  unsigned count = 1;
  unsigned steps = 0;
  for (unsigned i = 0; i < bank->count; ++i) {
    if (rom_aborted(limits)) return false;
    rom_word *word = &bank->words[i];
    if (!word->length) continue;
    sj_controls end;
    bool sounds;
    word->initial = states[0];
    if (!rom_scan_word(source, word, &word->initial, &word->controls, &end, &sounds)) return false;
  }
  for (unsigned s = 0; s < count; ++s) {
    for (unsigned p = 0; p < layout->phrase_count; ++p) {
      for (unsigned swap = 0; swap < (layout->frantic_phrases ? 4u : layout->phrases ? 2u : 1u); ++swap) {
        sj_controls state = states[s];
        const uint8_t *phrase = layout->generated_phrases ? layout->sequences[p] : layout->phrases ?
            layout->bank + rom_address(layout->phrases + 2 * p) -
                (layout->frantic_phrases ? 0 : 0xd000) : NULL;
        for (unsigned at = 0; phrase ? *phrase != 255 : at == 0; ++at) {
          if (rom_aborted(limits) || ++steps > ROM_PREPARE_STEPS) return false;
          unsigned index = p;
          if (phrase) {
            uint8_t token = *phrase++;
            /* Frantic's final token selects one of four alternate phrases. */
            if (layout->generated_phrases)
              index = token;
            else if (layout->frantic_phrases)
              index = token == 37 ? 20 + swap : token;
            else {
              index = token < 32 ? layout->word_count + token : token - 32u;
              if (token >= 32 && index == 1) index += swap;
            }
          }
          sj_controls end;
          if (!rom_add_variant(bank, source, index, &state, &end)) return false;
          state = end;
        }
        unsigned i = 0;
        while (i < count && !rom_controls_equal(&states[i], &state)) ++i;
        if (i == count) {
          if (count == ROM_STATES) return false;
          states[count++] = state;
        }
      }
    }
  }
  return true;
}

static bool rom_extract(const uint8_t *image, size_t size, sjfp_rom_bank *bank,
                        rom_layout *layout, enum sjfp_rom_result *result) {
  /* Gorf's CDFJ+ speech bank uses D000 addresses and a low-byte phrase
   * directory. Derive table locations from the driver, not a ROM identity. */
  if (!image || size != 32768) return false;
  const uint8_t *p = image + 0x1800;
  if (p[0] != 0x2c || p[1] != 0xf4 || p[2] != 0x1f || p[3] != 0x4c) {
    if (rom_extract_ruby(image, size, bank, layout, result)) return true;
    if (bank->words || *result == SJFP_ROM_NOMEM) return false;
    if (rom_extract_frantic(image, size, bank, layout, result)) return true;
    if (bank->words || *result == SJFP_ROM_NOMEM) return false;
    if (rom_extract_stratovox(image, size, bank, layout, result)) return true;
    if (bank->words || *result == SJFP_ROM_NOMEM) return false;
    if (rom_extract_stratogems(image, size, bank, layout, result)) return true;
    if (bank->words || *result == SJFP_ROM_NOMEM) return false;
    return rom_extract_wizard(image, size, bank, layout, result);
  }
  unsigned entry = rom_address(p + 4);
  if (entry < 0xd000 || entry > 0xdf00) return false;
  const uint8_t *driver = p + entry - 0xd000;
  /* Gorf builds differ in the driver's length, so find the word table lookup
   * and the serial store by their instructions, not at fixed offsets. */
  if (driver[0] != 0xa6 || driver[2] != 0x30 || driver[6] != 0xc9 ||
      driver[7] != 255 || driver[0x0a] != 0xbd || driver[0x0f] != 0xa0 ||
      driver[0x10] != 0xd0 || driver[0x11] != 0xe0) return false;
  unsigned lookup = 0, output = 0;
  for (unsigned at = 0x13; at < 0xc0 && entry - 0xd000 + at + 16 <= 0x1000; ++at) {
    const uint8_t *q = driver + at;
    /* CMP #n / BNE / CLC / ADC zp / TAX / LDA lo,X / STA zp / LDA hi,X */
    if (!lookup && q[0] == 0xc9 && q[2] == 0xd0 && q[4] == 0x18 && q[5] == 0x65 &&
        q[7] == 0xaa && q[8] == 0xbd && q[11] == 0x85 && q[13] == 0xbd) lookup = at;
    /* STA $0281 */
    if (!output && q[0] == 0x8d && q[1] == 0x81 && q[2] == 2) output = at;
  }
  if (!lookup || !output) return false;
  const unsigned variant = driver[lookup + 1];
  unsigned phrases = rom_address(driver + 0x0b);
  unsigned low = rom_address(driver + lookup + 9);
  unsigned high = rom_address(driver + lookup + 14);
  if (phrases < 0xd006 || low <= phrases || high <= low || high >= entry ||
      high - low != entry - high || high - low > ROM_WORDS) return false;
  bank->count = high - low;
  if (!rom_allocate(bank, ROM_WORDS, result)) return false;
  unsigned first = 0xffff;
  for (unsigned i = 0; i < bank->count; ++i) {
    unsigned address = p[low - 0xd000 + i] | (unsigned)p[high - 0xd000 + i] << 8;
    if (address <= phrases || address >= low) return false;
    if (address < first) first = address;
    rom_word *word = &bank->words[i];
    word->needed = true;
    word->commands[0] = 31;
    word->commands[1] = 22;
    word->length = 2;
    for (unsigned at = address; ; ++at) {
      if (at >= low) return false;
      uint8_t byte = p[at - 0xd000];
      if (byte == 255) break;
      if (word->length == ROM_BYTES) return false;
      word->commands[word->length++] = byte;
    }
    if (word->length < 3) return false;
    for (unsigned at = 3; at < word->length;) {
      uint8_t code = word->commands[at++];
      if (!(code <= 8 || code == 14 || code == 15 || code == 20 || code == 21 ||
            code == 22 || code == 23 || code == 30 || (code >= 128 && code <= 199))) return false;
      if (sj_command_size(code) == 2 && ++at > word->length) return false;
    }
  }
  if (first - phrases > 64 || driver[0x12] >= first - phrases || bank->count <= variant) return false;
  for (unsigned i = 0; i < first - phrases; ++i) {
    unsigned at = 0xd000 + p[phrases - 0xd000 + i] + (i >= driver[0x12] ? 256 : 0);
    for (;;) {
      if (at < 0xd006 || at >= phrases) return false;
      uint8_t word = p[at++ - 0xd000];
      if ((word & 127) >= bank->count) return false;
      if (word & 128) break;
    }
  }
  return true;
}

sjfp_rom_bank* sjfp_new_rom_bank_bounded(const uint8_t* image, size_t size,
                                       enum sjfp_rom_result* result,
                                       sjfp_cache_progress progress, void* context,
                                       sjfp_rom_abort abort, void* abort_context) {
  rom_limits limits = {abort, abort_context, false};
  *result = SJFP_ROM_NOMEM;
  sjfp_rom_bank *bank = calloc(1, sizeof *bank);
  if (!bank) return NULL;
  rom_layout layout = {0};
  *result = SJFP_ROM_UNSUPPORTED;
  if (!rom_extract(image, size, bank, &layout, result)) {
    sjfp_free_rom_bank(bank);
    return NULL;
  }
  if (rom_aborted(&limits)) {
    *result = SJFP_ROM_TIMEOUT;
    sjfp_free_rom_bank(bank);
    return NULL;
  }
  sj_chip *source = sj_new();
  *result = SJFP_ROM_NOMEM;
  int32_t *raw = malloc(CHIP_RATE * 4 * sizeof *raw);
  if (!source || !raw) {
    sj_free(source);
    free(raw);
    sjfp_free_rom_bank(bank);
    return NULL;
  }
  if (progress) progress(context, 0, bank->count);
  if (bank->stream_words) {
    sj_controls *states = malloc(ROM_STATES * sizeof *states);
    if (!states) goto failed;
    bool prepared = rom_prepare_streams(bank, source, &layout, states, &limits);
    free(states);
    if (limits.expired) goto timed_out;
    if (!prepared) goto invalid;
  }
  bank->bytes = sizeof *bank + bank->capacity * sizeof *bank->words;
  for (unsigned w = 0; w < bank->count; ++w) {
    if (rom_aborted(&limits)) goto timed_out;
    rom_word *word = &bank->words[w];
    if (!word->needed) {
      if (progress) progress(context, w + 1, bank->count);
      continue;
    }
    sj_power_on(source);
    if (bank->stream_words) sj_set_controls(source, &word->initial);
    for (unsigned i = 0; i < word->length; ++i)
      if (!sj_write_byte(source, word->commands[i])) goto invalid;
    unsigned length = 0;
    uint32_t peak = 0;
    while (source->count || source->sounding) {
      if (!(length & 255) && rom_aborted(&limits)) goto timed_out;
      if (!source->sounding) {
        next_command(source);
        if (!source->sounding) break;
        if (word->count == ROM_BYTES || source->total <= 0) goto invalid;
        rom_segment *segment = &word->segments[word->count++];
        segment->position = source->head;
        segment->start = length;
        segment->length = 0;
      }
      if (length == CHIP_RATE * 4) goto invalid;
      raw[length] = synth_tick(source);
      ++word->segments[word->count - 1].length;
      uint32_t magnitude = raw[length] < 0 ? (uint32_t)(-(int64_t)raw[length]) : (uint32_t)raw[length];
      if (magnitude > peak) peak = magnitude;
      ++length;
    }
    pcm_sound *sound = &word->sound;
    sound->length = length;
    unsigned limit = (bank->stream_words ? 6 : 2) * 1024 * 1024;
    if (bank->bytes + length * sizeof(int16_t) > limit) goto invalid;
    while (peak > 32767) { ++sound->shift; peak >>= 1; }
    if (length) {
      sound->samples = malloc(length * sizeof *sound->samples);
      if (!sound->samples) goto failed;
      for (unsigned i = 0; i < length; ++i)
        sound->samples[i] = (int16_t)(raw[i] / (1 << sound->shift));
      bank->bytes += length * sizeof *sound->samples;
    }
    if (progress) progress(context, w + 1, bank->count);
  }
  if (rom_aborted(&limits)) goto timed_out;
  sj_free(source);
  free(raw);
  *result = SJFP_ROM_OK;
  return bank;
invalid:
  *result = SJFP_ROM_UNSUPPORTED;
  goto failed;
timed_out:
  *result = SJFP_ROM_TIMEOUT;
failed:
  sj_free(source);
  free(raw);
  sjfp_free_rom_bank(bank);
  return NULL;
}

sjfp_rom_bank* sjfp_new_rom_bank(const uint8_t* image, size_t size,
                               enum sjfp_rom_result* result,
                               sjfp_cache_progress progress, void* context) {
  return sjfp_new_rom_bank_bounded(image, size, result, progress, context, NULL, NULL);
}

enum { ROM_DISK_VERSION = 1, ROM_DISK_HEADER = 64, ROM_DISK_WORD = 58 };
static const uint8_t rom_disk_magic[8] = {'S', 'J', 'A', 'V', 'C', 'A', 'C', 'H'};

/* Keep stdio/SD transfer buffers in main RAM, off the small ARM9 DTCM stack. */
typedef struct rom_disk_workspace {
  uint8_t header[ROM_DISK_HEADER], word[ROM_DISK_WORD], segment[9];
  uint32_t samples[128];
} rom_disk_workspace;

static uint32_t rom_disk_hash(uint32_t hash, const uint8_t* data, unsigned size) {
  while (size--) hash = (hash ^ *data++) * 16777619u;
  return hash;
}

static void rom_put16(uint8_t* data, uint16_t value) {
  data[0] = value;
  data[1] = value >> 8;
}

static void rom_put32(uint8_t* data, uint32_t value) {
  rom_put16(data, value);
  rom_put16(data + 2, value >> 16);
}

static uint16_t rom_get16(const uint8_t* data) {
  return data[0] | (uint16_t)data[1] << 8;
}

typedef struct rom_disk_stream {
  FILE* file;
  uint32_t hash, remaining;
} rom_disk_stream;

static bool rom_disk_read(rom_disk_stream* stream, uint8_t* data, unsigned size) {
  if (size > stream->remaining || fread(data, 1, size, stream->file) != size) return false;
  stream->remaining -= size;
  stream->hash = rom_disk_hash(stream->hash, data, size);
  return true;
}

static bool rom_disk_write(rom_disk_stream* stream, const uint8_t* data, unsigned size) {
  if (size > stream->remaining || fwrite(data, 1, size, stream->file) != size) return false;
  stream->remaining -= size;
  stream->hash = rom_disk_hash(stream->hash, data, size);
  return true;
}

static bool rom_disk_read_samples(rom_disk_stream* stream, pcm_sound* sound,
                                  rom_disk_workspace* workspace) {
  uint8_t* samples = (uint8_t*)workspace->samples;
  for (unsigned at = 0; at < sound->length;) {
    unsigned n = sound->length - at;
    if (n > sizeof workspace->samples / 2) n = sizeof workspace->samples / 2;
    if (!rom_disk_read(stream, samples, n * 2)) return false;
    for (unsigned i = 0; i < n; ++i) {
      int16_t sample = (int16_t)rom_get16(samples + 2 * i);
      int64_t scaled = (int64_t)sample * (1 << sound->shift);
      if (scaled < INT32_MIN || scaled > INT32_MAX) return false;
      sound->samples[at++] = sample;
    }
  }
  return true;
}

static bool rom_disk_write_samples(rom_disk_stream* stream, const pcm_sound* sound,
                                   rom_disk_workspace* workspace) {
  uint8_t* samples = (uint8_t*)workspace->samples;
  for (unsigned at = 0; at < sound->length;) {
    unsigned n = sound->length - at;
    if (n > sizeof workspace->samples / 2) n = sizeof workspace->samples / 2;
    for (unsigned i = 0; i < n; ++i) rom_put16(samples + 2 * i, (uint16_t)sound->samples[at++]);
    if (!rom_disk_write(stream, samples, n * 2)) return false;
  }
  return true;
}

static void rom_pack_controls(uint8_t* data, const sj_controls* controls) {
  data[0] = controls->volume;
  data[1] = controls->speed;
  data[2] = controls->pitch;
  data[3] = controls->bend;
  data[4] = controls->repeat;
  data[5] = controls->fast | controls->slow << 1 |
            controls->stress << 2 | controls->relax << 3;
  rom_put16(data + 6, (uint16_t)controls->pending_code);
}

static bool rom_unpack_controls(sj_controls* controls, const uint8_t* data) {
  if (data[0] > 127 || data[1] > 127 || data[3] > 15 || data[5] > 15) return false;
  controls->volume = data[0];
  controls->speed = data[1];
  controls->pitch = data[2];
  controls->bend = data[3];
  controls->repeat = data[4];
  controls->fast = (data[5] & 1) != 0;
  controls->slow = (data[5] & 2) != 0;
  controls->stress = (data[5] & 4) != 0;
  controls->relax = (data[5] & 8) != 0;
  controls->pending_code = (int16_t)rom_get16(data + 6);
  return controls->pending_code >= -1 && controls->pending_code <= 255;
}

static bool rom_disk_word_valid(const rom_word* word, unsigned index, unsigned words) {
  if (word->length > ROM_BYTES || word->count > ROM_BYTES || word->sound.shift > 17 ||
      word->sound.length > CHIP_RATE * 4 ||
      (word->next_variant && (word->next_variant <= index || word->next_variant >= words)) ||
      (!word->needed && (word->count || word->sound.length))) return false;
  uint32_t boundaries = 0;
  unsigned at = 0;
  while (at < word->length) {
    boundaries |= 1u << at;
    at += sj_command_size(word->commands[at]);
  }
  if (at != word->length) return false;
  uint32_t end = 0;
  unsigned previous = 0;
  for (unsigned i = 0; i < word->count; ++i) {
    const rom_segment* segment = &word->segments[i];
    if (segment->position >= word->length || !(boundaries & (1u << segment->position)) ||
        (i && segment->position <= previous) ||
        segment->start != end || !segment->length ||
        segment->length > word->sound.length - end) return false;
    uint8_t code = word->commands[segment->position];
    if (!(code <= 6 || code == 30 || (code >= 128 && code <= 254))) return false;
    previous = segment->position;
    end += segment->length;
  }
  return end == word->sound.length;
}

static sjfp_rom_bank* rom_load_bank(FILE* file, const char* md5,
                                   enum sjfp_rom_result* result,
                                   sjfp_cache_progress progress, void* context,
                                   rom_disk_workspace* workspace) {
  uint8_t* header = workspace->header;
  *result = SJFP_ROM_INVALID_CACHE;
  if (!md5 || strlen(md5) != 32) return NULL;
  if (fread(header, 1, ROM_DISK_HEADER, file) != ROM_DISK_HEADER) {
    if (ferror(file)) *result = SJFP_ROM_IO;
    return NULL;
  }
  unsigned count = rom_get16(header + 48), capacity = rom_get16(header + 50);
  unsigned flags = rom_get32(header + 52);
  uint32_t payload = rom_get32(header + 56);
  if (memcmp(header, rom_disk_magic, 8) || rom_get32(header + 8) != ROM_DISK_VERSION ||
      rom_get32(header + 12) != CHIP_RATE || memcmp(header + 16, md5, 32) ||
      flags > 1 || !count || count > capacity ||
      capacity != (flags ? ROM_VARIANTS : ROM_WORDS) ||
      payload < count * ROM_DISK_WORD || payload > (flags ? 6u : 2u) * 1024 * 1024) return NULL;
  *result = SJFP_ROM_NOMEM;
  sjfp_rom_bank* bank = calloc(1, sizeof *bank);
  if (!bank) return NULL;
  if (!rom_allocate(bank, capacity, result)) { sjfp_free_rom_bank(bank); return NULL; }
  bank->count = count;
  bank->stream_words = flags != 0;
  bank->bytes = sizeof *bank + capacity * sizeof *bank->words;
  rom_disk_stream stream = {file, rom_disk_hash(2166136261u, header, 60), payload};
  if (progress) progress(context, 0, count);
  for (unsigned w = 0; w < count; ++w) {
    rom_word* word = &bank->words[w];
    uint8_t* data = workspace->word;
    uint8_t* segment = workspace->segment;
    if (!rom_disk_read(&stream, data, ROM_DISK_WORD) || data[3] > 1) goto invalid;
    word->length = data[0];
    word->count = data[1];
    word->sound.shift = data[2];
    word->needed = data[3] != 0;
    word->sound.length = rom_get32(data + 4);
    word->next_variant = rom_get16(data + 8);
    if (!rom_unpack_controls(&word->initial, data + 10) ||
        !rom_unpack_controls(&word->controls, data + 18) || word->count > ROM_BYTES) goto invalid;
    memcpy(word->commands, data + 26, ROM_BYTES);
    for (unsigned s = 0; s < word->count; ++s) {
      if (!rom_disk_read(&stream, segment, sizeof workspace->segment)) goto invalid;
      word->segments[s].start = rom_get32(segment);
      word->segments[s].length = rom_get32(segment + 4);
      word->segments[s].position = segment[8];
    }
    if (!rom_disk_word_valid(word, w, count)) goto invalid;
    size_t bytes = word->sound.length * sizeof *word->sound.samples;
    if (bytes > stream.remaining ||
        bank->bytes + bytes > (flags ? 6u : 2u) * 1024 * 1024) goto invalid;
    if (bytes) {
      word->sound.samples = malloc(bytes);
      if (!word->sound.samples) goto no_memory;
      bank->bytes += bytes;
      if (!rom_disk_read_samples(&stream, &word->sound, workspace)) goto invalid;
    }
    if (progress && w + 1 < count) progress(context, w + 1, count);
  }
  if (stream.remaining || stream.hash != rom_get32(header + 60) ||
      fgetc(file) != EOF || ferror(file)) goto invalid;
  *result = SJFP_ROM_OK;
  if (progress) progress(context, count, count);
  return bank;
invalid:
  *result = ferror(file) ? SJFP_ROM_IO : SJFP_ROM_INVALID_CACHE;
no_memory:
  sjfp_free_rom_bank(bank);
  return NULL;
}

static bool rom_save_bank(FILE* file, const sjfp_rom_bank* bank, const char* md5,
                          sjfp_cache_progress progress, void* context,
                          rom_disk_workspace* workspace) {
  if (!md5 || strlen(md5) != 32 || !bank || !bank->count) { errno = EINVAL; return false; }
  uint32_t payload = 0;
  for (unsigned w = 0; w < bank->count; ++w) {
    const rom_word* word = &bank->words[w];
    if (!rom_disk_word_valid(word, w, bank->count)) { errno = EINVAL; return false; }
    payload += ROM_DISK_WORD + 9 * word->count + 2 * word->sound.length;
  }
  uint8_t* header = workspace->header;
  memset(header, 0, ROM_DISK_HEADER);
  memcpy(header, rom_disk_magic, 8);
  rom_put32(header + 8, ROM_DISK_VERSION);
  rom_put32(header + 12, CHIP_RATE);
  memcpy(header + 16, md5, 32);
  rom_put16(header + 48, bank->count);
  rom_put16(header + 50, bank->capacity);
  rom_put32(header + 52, bank->stream_words);
  rom_put32(header + 56, payload);
  if (fwrite(header, 1, ROM_DISK_HEADER, file) != ROM_DISK_HEADER) goto io_error;
  rom_disk_stream stream = {file, rom_disk_hash(2166136261u, header, 60), payload};
  if (progress) progress(context, 0, bank->count);
  for (unsigned w = 0; w < bank->count; ++w) {
    const rom_word* word = &bank->words[w];
    uint8_t* data = workspace->word;
    uint8_t* segment = workspace->segment;
    data[0] = word->length;
    data[1] = word->count;
    data[2] = word->sound.shift;
    data[3] = word->needed;
    rom_put32(data + 4, word->sound.length);
    rom_put16(data + 8, word->next_variant);
    rom_pack_controls(data + 10, &word->initial);
    rom_pack_controls(data + 18, &word->controls);
    memcpy(data + 26, word->commands, ROM_BYTES);
    if (!rom_disk_write(&stream, data, ROM_DISK_WORD)) goto io_error;
    for (unsigned s = 0; s < word->count; ++s) {
      rom_put32(segment, word->segments[s].start);
      rom_put32(segment + 4, word->segments[s].length);
      segment[8] = word->segments[s].position;
      if (!rom_disk_write(&stream, segment, sizeof workspace->segment)) goto io_error;
    }
    if (!rom_disk_write_samples(&stream, &word->sound, workspace)) goto io_error;
    if (progress && w + 1 < bank->count) progress(context, w + 1, bank->count);
  }
  if (stream.remaining) { errno = EINVAL; return false; }
  rom_put32(header, stream.hash);
  if (fseek(file, 60, SEEK_SET) || fwrite(header, 1, 4, file) != 4 ||
      fseek(file, 0, SEEK_END) || fflush(file)) goto io_error;
  if (progress) progress(context, bank->count, bank->count);
  return true;
io_error:
  if (!errno) errno = EIO;
  return false;
}

sjfp_rom_bank* sjfp_load_rom_bank(FILE* file, const char* md5,
                                enum sjfp_rom_result* result,
                                sjfp_cache_progress progress, void* context) {
  rom_disk_workspace* workspace = malloc(sizeof *workspace);
  if (!workspace) { *result = SJFP_ROM_NOMEM; return NULL; }
  sjfp_rom_bank* bank = rom_load_bank(file, md5, result, progress, context, workspace);
  free(workspace);
  return bank;
}

bool sjfp_save_rom_bank(FILE* file, const sjfp_rom_bank* bank, const char* md5,
                       sjfp_cache_progress progress, void* context) {
  rom_disk_workspace* workspace = malloc(sizeof *workspace);
  if (!workspace) { errno = ENOMEM; return false; }
  bool saved = rom_save_bank(file, bank, md5, progress, context, workspace);
  free(workspace);
  return saved;
}

void sjfp_free_rom_bank(sjfp_rom_bank* bank) {
  if (!bank) return;
  if (bank->words)
    for (unsigned i = 0; i < bank->count; ++i) free(bank->words[i].sound.samples);
  free(bank->words);
  free(bank);
}

size_t sjfp_rom_bank_bytes(const sjfp_rom_bank* bank) { return bank ? bank->bytes : 0; }
void sjfp_set_rom_bank(sj_chip* sj, const sjfp_rom_bank* bank) { sj->rom_bank = bank; }
bool sjfp_rom_mismatch(const sj_chip* sj) { return sj->rom_mismatch; }

#if ATARIVOX_PROFILE
sjfp_rom_stats sjfp_take_rom_stats(sj_chip* sj) {
  sjfp_rom_stats result = sj->rom_stats;
  result.attached = sj->rom_bank != NULL;
  memset(&sj->rom_stats, 0, sizeof sj->rom_stats);
  return result;
}
#endif

void sj_set_output(sj_chip *sj, int mode) {
  sj->output = mode == SJ_OUTPUT_ATARIVOX ? SJ_OUTPUT_ATARIVOX : SJ_OUTPUT_CLEAN;
}

int sj_get_output(const sj_chip *sj) { return sj->output; }

bool sjfp_set_sample_rate(sj_chip *sj, uint32_t rate) {
  int32_t a, b, c;
  /* Preserve the original filter poles: a'=a^(48000/rate), b'=b^(48000/rate),
   * c'=c*(a'-b')/(a-b), rounded to Q15. The output blend stays unchanged. */
  switch (rate) {
  case 11025: a = 17753; b = 8311; c = 17066; break;
  case 16000: a = 21480; b = 12732; c = 15811; break;
  case 22050: a = 24119; b = 16502; c = 13767; break;
  case 44100: a = 28113; b = 23254; c = 8782; break;
  case 48000: a = 28465; b = 23911; c = 8231; break;
  default: return false;
  }
  if (sj->output_rate != rate) {
    sj->outpos = sj->outfrac = 0;
    sj->idle_settled = false;
    sj->output_rate = rate;
    sj->output_a = a;
    sj->output_b = b;
    sj->output_c = c;
  }
  return true;
}

void sjfp_set_speaking(sj_chip *sj, bool speaking) { sj->speaking = speaking; }

static int32_t chip_tick(sj_chip *sj) {
  int32_t v = synth_tick(sj);
  int64_t x = (int64_t)v * Q;
  sj->hpout += rounded_div((x - sj->hpout) * 1010, Q);
  return sat32(rounded_div(x - sj->hpout, Q));
}

static int32_t output_filter(sj_chip *sj, int32_t sample) {
  int64_t x = (int64_t)sample * Q;
  int64_t u1 = sj->z[0] - x;
  sj->z[0] = x + rounded_div(u1 * sj->output_a, Q);
  sj->z[1] = x + rounded_div((sj->z[1] - x) * sj->output_b, Q) +
             rounded_div(u1 * sj->output_c, Q);
  return sat32(rounded_div(sj->z[1] +
               rounded_div((sj->z[0] - sj->z[1]) * 5634, Q), Q));
}

static bool filters_settled(const sj_chip *sj) {
  if (rounded_div(-sj->hpout * 1010, Q))
    return false;
  if (rounded_div(sj->z[0] * sj->output_a, Q) != sj->z[0])
    return false;
  if (rounded_div(sj->z[1] * sj->output_b, Q) +
      rounded_div(sj->z[0] * sj->output_c, Q) != sj->z[1])
    return false;
  return rounded_div(sj->z[1] +
      rounded_div((sj->z[0] - sj->z[1]) * 5634, Q), Q) == 0;
}

bool sj_render_q15(sj_chip *sj, int32_t *buf, size_t n) {
  const uint32_t rate = sj->output_rate;
  bool sounding = sj->sounding || sj->count > 0 || scp_audible(sj);
  if (sj->output == SJ_OUTPUT_ATARIVOX && !sounding && !sj->held &&
      (sj->idle_settled || filters_settled(sj))) {
    /* Skip only a fixed point of the silent filters, preserving chip timing. */
    uint32_t phase = sj->outpos + (uint32_t)(n % rate) * CHIP_RATE;
    if (n >= rate || phase >= rate) {
      sj->ptick = 0;
      sj->vstarted = false;
      sj->vcount = 0;
    }
    sj->outpos = phase % rate;
    if (n) memset(buf, 0, n * sizeof *buf);
    sj->idle_settled = true;
    sj->speaking = false;
    return false;
  }
  sj->idle_settled = false;
  for (size_t i = 0; i < n; i++) {
    int32_t x;
    if (sj->output == SJ_OUTPUT_CLEAN) {
      while (sj->ringw <= sj->outbase + 24) {
        sj->ring[(unsigned)sj->ringw & 63] = chip_tick(sj);
        if (sj->sounding || sj->count > 0 || scp_audible(sj))
          sj->lastsnd = sj->ringw;
        sj->ringw++;
      }
      if (sj->outbase <= sj->lastsnd)
        sounding = true;
      uint32_t p = sj->outfrac * 16;
      unsigned phase = p / rate;
      int32_t fraction = ratio(p % rate, rate);
      int64_t sum = 0;
      for (int k = 0; k < 48; k++) {
        int64_t j = sj->outbase - 23 + k;
        if (j >= 0) {
          int32_t c = mix(rs_table[phase][k], rs_table[phase + 1][k], fraction);
          sum += (int64_t)sj->ring[(unsigned)j & 63] * c;
        }
      }
      x = sat32(rounded_div(sum, Q));
      sj->outfrac += CHIP_RATE;
      if (sj->outfrac >= rate) {
        sj->outfrac -= rate;
        sj->outbase++;
      }
    } else {
      sj->outpos += CHIP_RATE;
      if (sj->outpos >= rate) {
        sj->outpos -= rate;
        sj->held = chip_tick(sj);
        sounding = sounding || sj->sounding || sj->count > 0 || scp_audible(sj);
      }
      x = sj->held;
    }
    buf[i] = output_filter(sj, x);
  }
  sj->speaking = sounding;
  return sounding;
}
