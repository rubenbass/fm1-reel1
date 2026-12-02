/* SPDX-License-Identifier: MPL-2.0 */
/* REEL-1's sound (engine.h): its own unit at -O2 (fm1.toml o2). Everything here runs in the audio interrupt, but for
 * eng_init (boot) and the definitions of the shared state.
 *
 * The chain, per output frame: the input (from USB) recorded into the reel, at the splice's rate (half-band filters
 * before each 2:1 step) | the genes of the current splice (4-point Hermite reads, the splice's rate lifted back to
 * 44.1 kHz) x the envelope, low-passed below the splice's Nyquist | the input monitored | the delay (22.05 kHz,
 * after the Mimeophone: zone, rate with glide, skew, repeats, colour and halo in the feedback, hold) | a small
 * reverb (four lines, a Hadamard matrix) | the level, a soft limit. */
#include <stdint.h>
#include "fastmath.h"
#include "../engine.h"

#ifdef PLAT_HOST
#define POOL
#else
#define POOL __attribute__((section(".pool")))   /* big zeroed buffers: the pool (plat.h PLAT_POOL) */
#endif

/* ------------------------------------------------------------ shared state --- */
volatile glob_t G;
volatile splice_t splice[NSPLICE];
volatile uint32_t nsplice = 1, cur;
volatile uint32_t held;
volatile uint8_t held_order[32], held_n;
volatile int32_t note;
volatile uint32_t note_seq;
volatile uint8_t latched, recording, key_splices;
volatile uint8_t fade_to = 1;
volatile uint8_t loop_cmd, loop_run = 1, loop_st;
volatile uint32_t loop_len, loop_pos, loop_nev;
volatile int32_t loop_note, play_note;
volatile uint8_t loop_wait;
volatile uint32_t loop_cycles;
volatile uint8_t arp_recording, scrub_on, scrub_rate;
volatile uint32_t scrub_at;
volatile float out_fade = 1.0f;
int16_t reel[REEL_N] POOL;
volatile uint32_t reel_len, playhead, in_peak, out_peak, renders, in_blocks;
volatile int32_t seq_step = -1;
volatile uint8_t sounding;
volatile float lfo_out;
volatile float lfo_phase[NLFO], menv_now[NMENV], env_now, mod_now[NTGT];
volatile uint8_t env_stage, menv_stage[NMENV];

#define NGENE 16u                        /* (a chord's tones share one note's) */
#define GENE_MIN 220.0f                  /* the smallest gene: 220 samples of the reel */
#define FADE_MAX 441.0f
#define DLY_N 28000u                     /* the delay: 1.27 s at 22.05 kHz */
static int16_t dly[DLY_N] POOL;

uint8_t lock_hi(uint32_t idx) { return idx == LK_SPEED ? 200u : idx == LK_PITCH ? 48u : 100u; }

float rate_hz(uint32_t r) { return (float)(44100u >> (r < NRATE ? r : 0u)); }

float gene_len(uint32_t L, uint32_t size)    /* SIZE 0: the whole splice; 100: GENE_MIN */
{
    float l = (float)L;
    if (l <= GENE_MIN)
        return l;
    return l * fm_exp2f((float)size * 0.01f * fm_log2f(GENE_MIN / l));
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static int16_t sat16(float v) { return (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int32_t)v); }

static uint32_t rnd = 0x2545F491u;
static float frand(void)                 /* 0 .. 1 */
{
    rnd = rnd * 1664525u + 1013904223u;
    return (float)(rnd >> 8) * (1.0f / 16777216.0f);
}

/* ------------------------------------------------- half-band decimation --- */
#define HB_N 31u
static float hb[HB_N];
typedef struct {
    float x[2u * HB_N];
    uint32_t w, ph;
} dec_t;

static void hb_init(void)                /* a windowed sinc at a quarter of the input rate (Blackman), unity gain */
{
    uint32_t n;
    float sum = 0.0f;
    for (n = 0; n < HB_N; n++) {
        float t = (float)n - (float)(HB_N / 2u), w;
        w = 0.42f - 0.5f * fm_cosf(FM_TWO_PI * (float)n / (float)(HB_N - 1u)) +
            0.08f * fm_cosf(2.0f * FM_TWO_PI * (float)n / (float)(HB_N - 1u));
        hb[n] = (t == 0.0f ? 0.5f : fm_sinf(FM_PI * 0.5f * t) / (FM_PI * t)) * w;
        sum += hb[n];
    }
    for (n = 0; n < HB_N; n++)
        hb[n] /= sum;
}

static int dec_push(dec_t *d, float in, float *out)   /* 1: an output (every second input) */
{
    const float *p;
    float s = 0.0f;
    uint32_t k;
    d->x[d->w] = in;
    d->x[d->w + HB_N] = in;
    d->w = d->w + 1u == HB_N ? 0u : d->w + 1u;
    d->ph ^= 1u;
    if (d->ph)
        return 0;
    p = &d->x[d->w];                     /* the last HB_N inputs, oldest first */
    s = hb[HB_N / 2u] * p[HB_N / 2u];
    for (k = 1; k < HB_N / 2u; k += 2u)  /* (a half-band: every other tap is zero) */
        s += hb[HB_N / 2u + k] * (p[HB_N / 2u + k] + p[HB_N / 2u - k]);
    *out = s;
    return 1;
}

static void dec_reset(dec_t *d)
{
    uint32_t i;
    for (i = 0; i < 2u * HB_N; i++)
        d->x[i] = 0.0f;
    d->w = d->ph = 0;
}

/* ------------------------------------------------------------- biquads --- */
typedef struct { float b0, b1, b2, a1, a2, z1[2], z2[2]; } bq_t;
static void bq_lp(bq_t *f, float fc)     /* Butterworth low-pass */
{
    float w = FM_TWO_PI * fc / E_FS, c = fm_cosf(w), al = fm_sinf(w) * 0.70710678f, a0 = 1.0f + al;
    f->b0 = f->b2 = (1.0f - c) * 0.5f / a0;
    f->b1 = (1.0f - c) / a0;
    f->a1 = -2.0f * c / a0;
    f->a2 = (1.0f - al) / a0;
}
static inline float bq_run(bq_t *f, int ch, float x)   /* transposed direct form II */
{
    float y = f->b0 * x + f->z1[ch];
    f->z1[ch] = f->b1 * x - f->a1 * y + f->z2[ch];
    f->z2[ch] = f->b2 * x - f->a2 * y;
    return y;
}

/* --------------------------------------------------------------- the reel --- */
static void splice_bounds(uint32_t i, uint32_t *s0, uint32_t *s1)
{
    uint32_t n = nsplice, len = reel_len;
    if (i >= n)
        i = 0;
    *s0 = splice[i].start;
    *s1 = i + 1u < n ? splice[i + 1u].start : len;
    if (*s1 > len)
        *s1 = len;
    if (*s1 < *s0)
        *s1 = *s0;
}

static inline float reel_at(uint32_t s0, uint32_t L, float x)   /* 4-point Hermite, wrapped in the splice */
{
    uint32_t k = (uint32_t)x, km = k ? k - 1u : L - 1u, k1 = k + 1u < L ? k + 1u : k + 1u - L,
             k2 = k1 + 1u < L ? k1 + 1u : k1 + 1u - L;
    float f = x - (float)k, y0 = reel[s0 + km], y1 = reel[s0 + k], y2 = reel[s0 + k1], y3 = reel[s0 + k2];
    float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}

/* recording: the input, mono, at the splice's rate; new at the reel's end, or sound on sound into a splice */
static dec_t rec_dec[2];
static uint8_t rec_on, rec_rate;
static uint32_t od_s0, od_L, od_pos;     /* sound on sound: the splice, the place in it */
static float od_in = 0.5f;               /* the input's share */
static float od_env;
static uint8_t od_once;                  /* (SOS>END: the splice's end, the recording's) */
volatile uint32_t rec_cursor;                     /* (SOS from the reverb, the output: their level, held)*/
static void rec_put(float x)
{
    uint32_t w = reel_len;
    if (rec_on == REC_SOS) {             /* the input mixed into what is there, round the splice */
        uint32_t at = od_s0 + od_pos;
        if (od_s0 + od_L > w) {
            recording = 0;
            return;
        }
        if (G.rec_src != SRC_IN) {       /* the reverb, the output: the reel itself in them, round again: kept
                                          * from building up (its peaks held near -6 dB), then a soft knee */
            float ax = x < 0.0f ? -x : x, y;
            od_env = ax > od_env ? od_env + (ax - od_env) * 0.01f : od_env * 0.99997f;
            if (od_env > 16000.0f)
                x *= 16000.0f / od_env;
            y = (float)reel[at] + (x - (float)reel[at]) * od_in;
            ax = y < 0.0f ? -y : y;
            if (ax > 24000.0f)           /* (above -3 dB: a quarter as steep, never the ceiling's flat top) */
                y = (y < 0.0f ? -1.0f : 1.0f) * (24000.0f + (ax - 24000.0f) * 0.25f);
            reel[at] = sat16(y);
        } else {
            reel[at] = sat16((float)reel[at] + (x - (float)reel[at]) * od_in);
        }
        if (od_pos + 1u >= od_L) {       /* the splice's end: round again, or (SOS>END) done */
            od_pos = 0;
            if (od_once)
                recording = 0;
        } else {
            od_pos++;
        }
        return;
    }
    if (w >= REEL_N) {
        recording = 0;                   /* the reel is full */
        return;
    }
    reel[w] = sat16(x);
    reel_len = w + 1u;
}
static void rec_frame(float m)
{
    float y, z;
    if (rec_rate == RATE_44)
        rec_put(m);
    else if (dec_push(&rec_dec[0], m, &y)) {
        if (rec_rate == RATE_22)
            rec_put(y);
        else if (dec_push(&rec_dec[1], y, &z))
            rec_put(z);
    }
}

/* ----------------------------------------------------------------- genes --- */
typedef struct {
    float pos, len, base, spd, rf;       /* reel samples into the gene, its length, its start in the splice; its
                                          * splice's |speed| and rate (x 1/44.1 kHz) */
    float gl, gr;                        /* its pan */
    float pr;                            /* its pitch over the note's (a chord's tone) */
    float fo, fo0;                       /* fading out (a retrigger, a splice changed): frames left (0 none), of */
    uint32_t s0, L;
    int8_t dir;
    uint8_t on;
    uint8_t voice;                       /* its track (0: track 1) */
} gene_t;
static gene_t gene[NGENE];
static uint32_t newest;
static float strum_d[4];                 /* (a chord's tones struck early: by how much, until their next) */
static float spawn_t[4], spawn_period;   /* (a timer for each of a chord's tones: the higher ones more often) */

static float overlap_of(float m)         /* MORPH: 0.25 (gaps) .. 1 (seamless at 30) .. 4 */
{
    return m < 30.0f ? 0.25f + 0.75f * m / 30.0f : 1.0f + 3.0f * (m - 30.0f) / 70.0f;
}

void eng_genes_off(void)
{
    uint32_t i;
    for (i = 0; i < NGENE; i++)
        gene[i].on = 0;
    spawn_t[0] = spawn_t[1] = spawn_t[2] = spawn_t[3] = 0.0f;
    strum_d[0] = strum_d[1] = strum_d[2] = strum_d[3] = 0.0f;
}

volatile uint8_t gene_cap = NGENE;
volatile float clk_ratio;                /* (MIDI clock in: the app sets it, 0 none) */
volatile uint8_t clk_trk;
volatile float clk_beats;
static inline float clk_k(uint32_t t)    /* track t's tempo over the BPM's: the clock's when it follows, else 1 */
{
    return clk_ratio > 0.0f && (clk_trk >> t & 1u) ? clk_ratio : 1.0f;
}
volatile float trk_gain[NTRACK] = {1.0f, 1.0f, 1.0f, 1.0f};
static float trk_gs[NTRACK] = {1.0f, 1.0f, 1.0f, 1.0f};   /* (each track's gain, smoothed: no clicks) */
static uint32_t genes_peak;
uint32_t eng_genes_peak(void)
{
    uint32_t p = genes_peak;
    genes_peak = 0;
    return p;
}
static uint32_t gene_spawn_at(uint32_t s0, uint32_t L, float rf, int speed, float len, float base, float ov, float pan,
                              float pr, uint32_t voice)   /* a gene: len reel samples from base (NGENE: none, the cap) */
{
    uint32_t i, k = 0, n_on = 0, n_live = 0, old = NGENE;
    float best = -1.0f, oldest = -1.0f, spread;
    gene_t *g;
    for (i = 0; i < NGENE; i++) {        /* a free one, or the one nearest its end */
        float done = gene[i].on ? gene[i].pos / gene[i].len : 2.0f;
        n_on += gene[i].on;
        if (gene[i].on && gene[i].fo <= 0.0f) {
            n_live++;
            if (gene[i].voice == voice && done > oldest)   /* (this track's oldest still going) */
                oldest = done, old = i;
        }
        if (done > best) {
            best = done;
            k = i;
        }
    }
    if (n_on + 1u > genes_peak)
        genes_peak = n_on + 1u;
    if (n_live >= gene_cap && old < NGENE) {   /* the CPU high: this one starts on time all the same (the track
                                                * keeps its time), its track's oldest goes, over 5 ms: less overlap */
        gene[old].fo0 = 220.0f;
        gene[old].fo = 220.0f;
    }
    g = &gene[k];
    g->s0 = s0;
    g->L = L;
    g->len = len > 4.0f ? len : 4.0f;
    g->base = base;
    g->spd = (float)(speed < 0 ? -speed : speed) * (1.0f / 50.0f);
    g->rf = rf;
    g->pr = pr;
    g->dir = speed < 0 ? -1 : 1;
    g->pos = 0.0f;
    spread = ov > 2.0f ? (ov - 2.0f) * 0.5f : 0.0f;
    {
        float p = clampf(0.5f + (frand() - 0.5f) * spread + pan * 0.5f, 0.0f, 1.0f);
        g->gl = fm_sqrtf(1.0f - p);
        g->gr = fm_sqrtf(p);
    }
    g->fo = 0.0f;
    g->voice = (uint8_t)voice;
    g->on = 1;
    return k;
}
static uint32_t gene_spawn(uint32_t s0, uint32_t L, float rf, int speed, float size, float slide, float ov, float pan, float pr,
                           uint32_t voice)   /* TAPE: SIZE long from SLIDE */
{
    return gene_spawn_at(s0, L, rf, speed, gene_len(L, (uint32_t)size), slide * 0.01f * (float)L, ov, pan, pr, voice);
}
/* GRAIN: a track's place moves through SLIDE .. SIZE at its speed alone; grains from there, read at speed x pitch */
static float g_spd_unit = 1.0f;          /* the speed's own factor now (its LFO), no pitch in it */
static int grain_on(uint32_t t)
{
    return G.pitch_all == PA_TAPE ? 0 : G.pitch_all == PA_GRAIN ? 1 : G.th[t % NTRACK].pmode == PM_GRAIN;
}
static float grain_frames(void) { return 0.08f * fm_exp2f(((float)(G.grain ? G.grain : 50u) - 50.0f) * 0.04f) * E_FS; }
static float grain_period(float gt, float inc, float ov)   /* (grains this long, read this fast: one every ..) */
{
    float ft = fm_minf(gt * 0.25f, FADE_MAX / (inc > 0.001f ? inc : 0.001f));
    return fm_maxf((gt - ft) / (ov > 0.05f ? ov : 0.05f), 32.0f);
}
static void scan_move(float *sc, float inc, int dir, float ws, float w)   /* (a frame on, round its window) */
{
    *sc += dir < 0 ? -inc : inc;
    if (w < 1.0f)
        return;
    while (*sc >= ws + w)
        *sc -= w;
    while (*sc < ws)
        *sc += w;
}

/* -------------------------------------------------------------- envelope --- */
enum { ENV_IDLE, ENV_ATT, ENV_DEC, ENV_REL };
static float env;
static uint8_t env_st, gate_was;
static float env_ms(uint32_t x) { return 1.0f + 3999.0f * (float)x * (float)x * 1e-4f; }   /* 1 ms .. 4 s */

/* ------------------------------------------------- clock, arp, sequence --- */
static float beat_frames(void) { return 60.0f / (float)(G.bpm < 40u ? 40u : G.bpm) * E_FS; }
static const float DIV_BEATS[NDIV] = {1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f};
static const float ADV_BEATS[NADV] = {0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f};
static float arp_left, arp_gate_left;
static float agate_mod;                  /* the ARP's GATE moved (percent: the LFOs', mod_block) */
static int32_t arp_note, arp_i, arp_dir = 1;
static uint8_t arp_gate;
static float step_left;
static uint8_t pat_start;                /* the sequence started its pattern again (the note loop's SYNC reads it) */
static int32_t lp_pitch;                 /* SEND PITCH: the loop's last note, the sequence's (and the ARP's) pitch */
static uint8_t lp_pitch_on;
static int32_t lp_tr;                    /* the loop's pitch now, for tracks 2..4 sent to (LOOP's TO) */
static uint8_t lp_tr_on;
static float step_rel;
static uint32_t c_last;                  /* the splice the genes were of */
static uint8_t splice_moved;             /* it changed: the new one's genes at once, the old ones fading */                   /* a sequence step's release: its gate closes this long before its end */
static uint8_t step_rest, latched_was;
static uint32_t note_seen;
static uint8_t retrig;                   /* this frame: the envelope again, a gene now */
static uint8_t pend_retrig;              /* PLAY pressed: a retrigger at the block's first frame */

static int32_t key_semis(uint32_t k) { return (int32_t)k - 7 + 12 * G.octave; }

/* the scales, a bit for each semitone over the root */
static const uint16_t SCALE_M[NSCALE] = {0xFFF, 0xAB5, 0x5AD, 0x6AD, 0x5AB, 0xAD5, 0x6B5, 0x9AD, 0x295, 0x4A9, 0x4E9};
int32_t scale_q(int32_t s)
{
    uint32_t m = SCALE_M[G.scale < NSCALE ? G.scale : SC_CHROM], d;
    int32_t r = (int32_t)(G.root % 12u);
    for (d = 0; d < 7u; d++) {           /* the nearest degree: down first, then up */
        int32_t lo = s - (int32_t)d, hi = s + (int32_t)d;
        if (m >> (uint32_t)(((lo - r) % 12 + 12) % 12) & 1u)
            return lo;
        if (m >> (uint32_t)(((hi - r) % 12 + 12) % 12) & 1u)
            return hi;
    }
    return s;
}

/* the chord: its tones over the root, in semitones (the inversion lifts the lowest an octave, SPREAD opens it) */
static const int8_t CHORD_T[NCHORD][4] = {{0}, {0, 4, 7}, {0, 3, 7}, {0, 4, 7, 10}, {0, 4, 7, 11}, {0, 3, 7, 10},
                                          {0, 2, 7}, {0, 5, 7}, {0, 7, 12}, {0, 3, 6}, {0, 4, 7, 14}};
static const uint8_t CHORD_N[NCHORD] = {1, 3, 3, 4, 4, 4, 3, 3, 3, 3, 4};
volatile int32_t arp_at = -1;
volatile int32_t keys_pitch;
static uint32_t chord_tones(int32_t *t);
uint32_t eng_chord(int32_t *t) { return chord_tones(t); }
static uint32_t chord_tones(int32_t *t)  /* 1 .. 4 tones, lowest first */
{
    uint32_t c = G.chord < NCHORD ? G.chord : CH_OFF, n = CHORD_N[c], i, j, inv = G.inv;
    for (i = 0; i < n; i++)
        t[i] = CHORD_T[c][i];
    for (; inv && n > 1u; inv--) {       /* the lowest up an octave */
        int32_t lo = t[0] + 12;
        for (i = 0; i + 1u < n; i++)
            t[i] = t[i + 1u];
        t[n - 1u] = lo;
    }
    if (G.spread && n > 2u)              /* open: the middle tone up an octave */
        t[1] += 12;
    for (i = 1; i < n; i++)              /* lowest first */
        for (j = i; j > 0u && t[j - 1u] > t[j]; j--) {
            int32_t x = t[j];
            t[j] = t[j - 1u];
            t[j - 1u] = x;
        }
    return n;
}

static void arp_tick(void)               /* the next note: the held keys' chords (or, playing, the last key's) */
{
    uint32_t keys[32], nk = 0, n = 0, k, c, nc, o, oct = G.arp_oct < 1u ? 1u : G.arp_oct > 4u ? 4u : G.arp_oct, total;
    uint32_t pat = G.arp_pat;
    int32_t tones[4], notes[4u * 32u];
    if (key_splices) {                   /* (the keys are splices: the chord of the root alone) */
    } else if (pat == ARP_ORDER) {
        uint32_t m = held_n;
        for (k = 0; k < m && k < 32u; k++)
            if (held >> held_order[k] & 1u)
                keys[nk++] = held_order[k];
    }
    if (!nk && !key_splices)             /* ascending: the held keys by pitch */
        for (k = 0; k < 27u; k++)
            if (held >> k & 1u)
                keys[nk++] = k;
    nc = chord_tones(tones);
    if (pat == ARP_REC && G.arp_n) {     /* the notes recorded, in order: moved by the key held (C4: as played) */
        int32_t tr = key_splices ? note - 12 * G.octave : nk ? key_semis(keys[0]) - 12 * G.octave
                                                       : lp_pitch_on ? lp_pitch - 12 * G.octave : 0;
        for (k = 0; k < G.arp_n && k < NARPSEQ; k++)
            notes[n++] = G.arp_seq[k] + tr + 12 * G.octave;
    } else if (nk) {
        for (k = 0; k < nk; k++)
            for (c = 0; c < nc; c++)
                notes[n++] = key_semis(keys[k]) + tones[c];
    } else {
        for (c = 0; c < nc; c++)
            notes[n++] = (lp_pitch_on ? lp_pitch : note) + tones[c];   /* (the loop's pitch, SEND PITCH) */
    }
    for (k = 0; k < n; k++)              /* to the scale */
        notes[k] = scale_q(notes[k]);
    if (pat != ARP_ORDER && pat != ARP_REC)   /* by pitch */
        for (k = 1; k < n; k++)
            for (c = k; c > 0u && notes[c - 1u] > notes[c]; c--) {
                int32_t x = notes[c];
                notes[c] = notes[c - 1u];
                notes[c - 1u] = x;
            }
    total = n * oct;
    if (pat == ARP_RAND) {
        arp_i = (int32_t)(frand() * (float)total);
    } else if (pat == ARP_DOWN) {
        arp_i = arp_i - 1;
        if (arp_i < 0 || arp_i >= (int32_t)total)
            arp_i = (int32_t)total - 1;
    } else if (pat == ARP_UPDN && total > 1u) {
        arp_i += arp_dir;
        if (arp_i >= (int32_t)total) {
            arp_i = (int32_t)total - 2;
            arp_dir = -1;
        } else if (arp_i < 0) {
            arp_i = 1;
            arp_dir = 1;
        }
    } else {
        arp_i = arp_i + 1;
        if (arp_i < 0 || arp_i >= (int32_t)total)
            arp_i = 0;
    }
    if (arp_i >= (int32_t)total)
        arp_i = 0;
    o = (uint32_t)arp_i / n;
    arp_note = notes[(uint32_t)arp_i % n] + 12 * (int32_t)o;
    arp_at = arp_i;
    arp_gate = 1;
    arp_gate_left = arp_left * clampf((float)G.arp_gate + agate_mod, 5.0f, 100.0f) * 0.01f;
    retrig = 1;
}

static float step_frames_a(uint32_t adv, int32_t sp, float inc_abs)   /* a step's length, at an ADVANCE */
{
    adv = adv < NADV ? adv : ADV_END;
    if (adv == ADV_END) {
        uint32_t s0, s1;
        if (sp < 0)
            return beat_frames();
        splice_bounds((uint32_t)sp, &s0, &s1);
        return clampf((float)(s1 - s0) / (inc_abs > 0.01f ? inc_abs : 0.01f), 0.05f * E_FS, 30.0f * E_FS);
    }
    return ADV_BEATS[adv] * beat_frames();
}
static float step_frames(int32_t sp, float inc_abs) { return step_frames_a(G.seq_adv, sp, inc_abs); }   /* track 1's */

static float m_prev[NTGT];               /* (the modulation as the last block had it: mod_block) */
static uint32_t len_mod(uint32_t t, uint32_t len)   /* a track's LENGTH as modulated (TGT_LEN*: up to +-8 steps) */
{
    float v = m_prev[TGT_LEN1 + (t & 3u)] * 8.0f;
    int32_t l = (int32_t)len + (int32_t)(v + (v < 0.0f ? -0.5f : 0.5f));
    return (uint32_t)(l < 1 ? 1 : l > (int32_t)NSTEP ? (int32_t)NSTEP : l);
}
static int32_t step_sp_mod(uint32_t t, uint32_t s, int32_t sp)   /* a step's splice as modulated (over the reel's; a rest
                                                                   * stays one) */
{
    float v = m_prev[TGT_STEP + (t & 3u) * NSTEP + (s % NSTEP)];
    int32_t n = (int32_t)nsplice, o;
    if (sp < 0 || n < 2 || v == 0.0f)
        return sp;
    v *= (float)(n - 1);
    o = (int32_t)(v + (v < 0.0f ? -0.5f : 0.5f));
    return ((sp + o) % n + n) % n;
}
uint32_t eng_len_now(uint32_t t)
{
    uint32_t l = *trk_len(t & 3u);
    return len_mod(t, l < 1u ? 1u : l > NSTEP ? NSTEP : l);
}
static void seq_next(float inc_unit)     /* the next step: its splice, or a rest */
{
    uint32_t len = len_mod(0, G.seq_len < 1u ? 1u : G.seq_len > NSTEP ? NSTEP : G.seq_len);
    int32_t s = seq_step + 1, sp;
    if (s < 0 || s >= (int32_t)len)
        s = 0;
    seq_step = s;
    if (s == 0)
        pat_start = 1;                   /* (the pattern from its start: the loop's SYNC) */
    sp = step_sp_mod(0, (uint32_t)s, G.seq[s]);
    if (sp >= 0 && (uint32_t)sp < nsplice) {
        int32_t spd = G.lock[s][LK_SPEED] <= 200u ? (int32_t)G.lock[s][LK_SPEED] - LOCK_SPEED0 : splice[sp].p.speed;
        uint32_t er = G.lock[s][LK_REL] <= 100u ? G.lock[s][LK_REL] : splice[sp].p.rel;
        float before = step_left > 0.0f ? step_left : 0.0f;
        cur = (uint32_t)sp;
        step_rest = 0;
        retrig = 1;
        step_left += step_frames(sp, (float)(spd < 0 ? -spd : spd) * (1.0f / 50.0f) * inc_unit *
                                     rate_hz(splice[sp].rate) * (1.0f / E_FS));
        /* a step is a note: its gate closes its release before its end (at most half of it) */
        step_rel = fm_minf(env_ms(er) * 0.0014f * E_FS, (step_left - before) * 0.5f);
    } else {
        step_rest = 1;
        step_left += step_frames(-1, 0.0f);
    }
}

/* ------------------------------------------------------------- the scrub --- */
/* REEL's PRESET moves a cursor through the reel: heard as two grains, 40 ms each, half apart, read on from it (at
 * the rate of the splice it is in), gliding after it */
#define SC_GL 1764.0f
static float sc_g, sc_pos, sc_ph[2] = {0.0f, SC_GL * 0.5f}, sc_st[2];
static float scrub_frame(void)
{
    uint32_t len = reel_len, g;
    float tgt = (float)scrub_at, rf = rate_hz(scrub_rate) * (1.0f / E_FS), v = 0.0f;
    sc_g = clampf(sc_g + (scrub_on ? 1.0f : -1.0f) * (1.0f / 441.0f), 0.0f, 1.0f);
    if (sc_g <= 0.0f || len < 64u)
        return 0.0f;
    if (fm_fabsf(tgt - sc_pos) > 22050.0f)
        sc_pos = tgt;                    /* (far: there at once) */
    sc_pos += (tgt - sc_pos) * 0.002f;
    for (g = 0; g < 2u; g++) {
        float ph = sc_ph[g], w, x;
        if (ph == 0.0f)
            sc_st[g] = sc_pos;
        w = fm_sinf(FM_PI * ph / SC_GL);
        x = sc_st[g] + ph * rf;
        if (x >= 0.0f && x < (float)(len - 2u))
            v += reel_at(0, len, x) * w * w;
        sc_ph[g] = ph + 1.0f >= SC_GL ? 0.0f : ph + 1.0f;
    }
    return v * sc_g;
}

/* -------------------------------------------------------------- the loop --- */
/* the keys' notes as they were played (the frame, the note, the splice), kept in time order */
#define NLEV 256u
typedef struct {
    uint32_t t;
    int8_t note;
    uint8_t on, sp, rsv;
} lev_t;
static lev_t lev[NLEV];
static uint32_t lev_n;
int eng_loop_ev(uint32_t i, uint32_t *t, int32_t *note, uint32_t *on)
{
    if (i >= lev_n)
        return 0;
    *t = lev[i].t, *note = lev[i].note, *on = lev[i].on;
    return 1;
}
static uint32_t lev_ix, lp_pos, lp_len, lp_seen;
static uint8_t lp_gate, lp_held_was, lp_wait;
static uint32_t lp_cyc, lp_cyc_n;
static int32_t lp_note;
static void lev_put(int8_t nt, uint8_t on, uint8_t sp)   /* recording, dubbing: at the place now */
{
    uint32_t i;
    if (lev_n >= NLEV)
        return;
    for (i = lev_n; i > lev_ix; i--)     /* (dubbed: before the next to play; not heard again this time round) */
        lev[i] = lev[i - 1u];
    lev[lev_ix].t = lp_pos;
    lev[lev_ix].note = nt;
    lev[lev_ix].on = on;
    lev[lev_ix].sp = sp;
    lev_n++;
    lev_ix++;
}

#define LOOP_MAGIC 0x504F4F4Cu          /* "LOOP": magic, length, notes, then cycles (SYNC's patterns), the notes */
uint32_t eng_loop_export(void *dst, uint32_t max)
{
    uint32_t *w = (uint32_t *)dst, n = lev_n, bytes = 16u + n * (uint32_t)sizeof(lev_t), i;
    if (!lp_len || !n || bytes > max)
        return 0;
    w[0] = LOOP_MAGIC;
    w[1] = lp_len;
    w[2] = n;
    w[3] = lp_cyc_n;
    for (i = 0; i < n; i++)
        ((lev_t *)(w + 4))[i] = lev[i];
    return bytes;
}
void eng_loop_splice_gone(uint32_t d)   /* (the main loop, the sound faded) splice d deleted: the loop's after it down */
{
    uint32_t i;
    for (i = 0; i < lev_n; i++)
        if (lev[i].sp > d)
            lev[i].sp--;
        else if (lev[i].sp == d)
            lev[i].sp = d ? (uint8_t)(d - 1u) : 0u;
}

void eng_loop_empty(void)                /* the loop cleared (LC_CLEAR's; phone mode: the main loop, the engine idle) */
{
    lev_n = lev_ix = lp_pos = lp_len = 0;
    lp_gate = lp_wait = lp_pitch_on = lp_tr_on = 0;
    lp_cyc = lp_cyc_n = 0;
    loop_st = LS_EMPTY;
}

int eng_loop_import(const void *src, uint32_t bytes)
{
    const uint32_t *w = (const uint32_t *)src;
    uint32_t n, i;
    if (bytes < 16u || w[0] != LOOP_MAGIC || !w[1] || (n = w[2]) == 0u || n > NLEV || w[3] > 64u ||
        bytes != 16u + n * (uint32_t)sizeof(lev_t))
        return -1;
    for (i = 0; i < n; i++) {
        lev[i] = ((const lev_t *)(w + 4))[i];
        if (lev[i].t >= w[1] || (i && lev[i].t < lev[i - 1u].t))
            return -1;
    }
    lev_n = n;
    lp_len = w[1];
    lp_cyc_n = w[3];
    lp_cyc = 0;
    lp_pos = lev_ix = 0;
    lp_gate = 0;
    loop_run = 0;                        /* (kept still: LOOP on plays it) */
    loop_st = LS_PLAY;
    loop_len = lp_len;
    loop_nev = n;
    return 0;
}

/* ------------------------------------------------- the LFOs, the mod envelopes --- */
/* once a block: four LFOs and two AD envelopes (started by a note or a step), each into two targets; the sum a
 * target gets, -2 .. 2 (1: a full depth's), the next block's LFO rates too */
static const float SYNC_BEATS[NSYNC] = {32.0f, 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 0.125f};
static float lfo_ph[NLFO], lfo_sh[NLFO], m_prev[NTGT], me_v[NMENV];
static uint8_t me_st[NMENV], trig_seen;
static void mod_block(uint32_t n, float *m)
{
    uint32_t i, r;
    for (i = 0; i < NTGT; i++)
        m[i] = 0.0f;
    for (i = 0; i < NLFO; i++) {
        volatile lfo_t *o = &G.lfo[i];
        float hz, v, p;
        if (o->sync) {                   /* a length at the BPM */
            uint32_t s = (uint32_t)o->rate * NSYNC / 101u;
            hz = (float)(G.bpm < 40u ? 40u : G.bpm) * (1.0f / 60.0f) / SYNC_BEATS[s < NSYNC ? s : NSYNC - 1u] *
                 clk_k(0);               /* (track 1 following a MIDI clock: at its tempo) */
        } else {
            hz = 0.02f * fm_exp2f((float)o->rate * 0.1f);
        }
        hz *= fm_exp2f(2.0f * clampf(m_prev[TGT_LFO1 + i], -2.0f, 2.0f));   /* (another's: up to 4 octaves) */
        if (o->retrig && trig_seen)
            lfo_ph[i] = 0.0f;
        lfo_ph[i] += hz * (float)n / E_FS;
        if (lfo_ph[i] >= 1.0f) {
            lfo_ph[i] -= fm_floorf(lfo_ph[i]);
            lfo_sh[i] = frand() * 2.0f - 1.0f;
        }
        p = lfo_ph[i];
        switch (o->shape) {
        case LFO_TRI: v = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; break;
        case LFO_SAW: v = 2.0f * p - 1.0f; break;
        case LFO_RAMP: v = 1.0f - 2.0f * p; break;
        case LFO_SQUARE: v = p < 0.5f ? 1.0f : -1.0f; break;
        case LFO_SH: v = lfo_sh[i]; break;
        default: v = fm_sinf(FM_TWO_PI * p); break;
        }
        if (G.lfo_off[i]) {              /* OFFSET: the wave moved up or down, kept within -1 .. 1 */
            float of = (float)G.lfo_off[i] * 0.01f;
            v = (v + of) / (1.0f + fm_fabsf(of));
        }
        if (i == 0u)
            lfo_out = v;
        lfo_phase[i] = p;
        for (r = 0; r < 2u && !(G.mod_off >> i & 1u); r++)   /* (off: its phase going on, nothing moved) */
            if (o->tgt[r] && o->tgt[r] < NTGT)
                m[o->tgt[r]] += v * (float)o->dep[r] * 0.01f;
    }
    for (i = 0; i < NMENV; i++) {        /* AD: up over the attack, down over the decay, from each note */
        volatile menv_t *e = &G.menv[i];
        if (trig_seen)
            me_st[i] = 1;
        if (me_st[i] == 1u) {
            me_v[i] += (float)n / (env_ms(e->att) * 0.001f * E_FS);
            if (me_v[i] >= 1.0f) {
                me_v[i] = 1.0f;
                me_st[i] = 2;
            }
        } else if (me_st[i] == 2u) {
            me_v[i] *= fm_expf(-(float)n / (env_ms(e->dec) * 0.0003f * E_FS));
            if (me_v[i] < 0.0005f)
                me_v[i] = 0.0f, me_st[i] = 0;
        }
        menv_now[i] = me_v[i];
        menv_stage[i] = me_st[i];
        for (r = 0; r < 2u && !(G.mod_off >> (4u + i) & 1u); r++)
            if (e->tgt[r] && e->tgt[r] < NTGT)
                m[e->tgt[r]] += me_v[i] * (float)e->dep[r] * 0.01f;
    }
    trig_seen = 0;
    {   /* GLO's MOD: every route's depth scaled (DEPTH), or nothing moved (off) */
        float k = G.mod_all_off ? 0.0f : (float)(100 + G.mod_amt) * 0.01f;
        for (i = 0; i < NTGT; i++)
            m[i] *= k;
    }
    for (i = 0; i < NTGT; i++) {
        m[i] = clampf(m[i], -2.0f, 2.0f);
        m_prev[i] = m[i];
        mod_now[i] = m[i];
    }
    agate_mod = m[TGT_AGATE] * 50.0f;
}

/* ------------------------------------------------------------ the delay --- */
static dec_t dly_dec;
static uint32_t dly_w;
static float dly_t = 0.3f;               /* the time now (s): glides to the knobs' */
static float col_lp, hp_x;
#define NAP 4u
static const uint16_t AP_LEN[NAP] = {225, 341, 441, 556};
static float ap_buf[225 + 341 + 441 + 556];
static uint32_t ap_pos[NAP];
static float allpass(uint32_t i, float x, float *base)
{
    uint32_t p = ap_pos[i];
    float d = base[p], y = d - 0.6f * x;
    base[p] = x + 0.6f * y;
    ap_pos[i] = p + 1u == AP_LEN[i] ? 0u : p + 1u;
    return y;
}
static float halo(float x)
{
    float *b = ap_buf;
    uint32_t i;
    for (i = 0; i < NAP; i++) {
        x = allpass(i, x, b);
        b += AP_LEN[i];
    }
    return x;
}
static inline float dly_at(float back)   /* back: 22.05 kHz samples behind the newest written */
{
    float x = (float)dly_w - 1.0f - back;
    uint32_t k, km, k1, k2;
    float f, y0, y1, y2, y3, c1, c2, c3;
    while (x < 0.0f)
        x += (float)DLY_N;
    k = (uint32_t)x;
    if (k >= DLY_N)
        k -= DLY_N;
    f = x - fm_floorf(x);
    km = k ? k - 1u : DLY_N - 1u;
    k1 = k + 1u < DLY_N ? k + 1u : 0u;
    k2 = k1 + 1u < DLY_N ? k1 + 1u : 0u;
    y0 = dly[km], y1 = dly[k], y2 = dly[k1], y3 = dly[k2];
    c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}
static const float ZONE_LO[4] = {0.005f, 0.05f, 0.25f, 0.8f}, ZONE_HI[4] = {0.05f, 0.25f, 0.8f, 1.25f};

/* ----------------------------------------------------------- the reverb --- */
static const uint16_t RV_LEN[4] = {1559, 1801, 2053, 2251};
static float rv_buf[1559 + 1801 + 2053 + 2251];
static uint32_t rv_pos[4];
static float rv_lp[4];
static const uint16_t RA_LEN[2] = {142, 379};
static float ra_buf[142 + 379];
static uint32_t ra_pos[2];
static float rv_allpass(uint32_t i, float x)
{
    float *b = ra_buf + (i ? RA_LEN[0] : 0u);
    uint32_t p = ra_pos[i];
    float d = b[p], y = d - 0.7f * x;
    b[p] = x + 0.7f * y;
    ra_pos[i] = p + 1u == RA_LEN[i] ? 0u : p + 1u;
    return y;
}

/* ----------------------------------------------------------------- audio --- */
static const int32_t *in_lr;
static bq_t lp_out;
static float lp_rate = -1.0f;
static uint8_t lp_on;
static float out_g = 1.0f;               /* the output's fade (fade_to) */

void eng_usb_in(const int32_t *lr) { in_lr = lr; }

void eng_init(void)
{
    hb_init();
    dec_reset(&rec_dec[0]);
    dec_reset(&rec_dec[1]);
    dec_reset(&dly_dec);
}

void eng_panic(void)
{
    latched = 0;
    recording = 0;
    env = 0.0f;
    env_st = ENV_IDLE;
    eng_genes_off();
}

/* -------------------------------------------------------- the graphic EQ --- */
/* eight peaking filters an octave apart (Q 1.41) at the end of the chain; a band at 0 dB is skipped */
static const float EQ_HZ[NEQ] = {63.0f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f};
static bq_t eqf[NEQ];
static int8_t eq_set[NEQ] = {99, 99, 99, 99, 99, 99, 99, 99};
static void eq_block(const float *m)     /* (once a block) a band moved (or EQ LOW, HIGH modulated): its coefficients again */
{
    uint32_t k;
    for (k = 0; k < NEQ; k++) {
        float mg = m[k < 4u ? TGT_EQLO : TGT_EQHI] * (float)EQ_MAX;
        int32_t gi = (int32_t)G.eq[k] + (int32_t)(mg + (mg < 0.0f ? -0.5f : 0.5f));
        int8_t g = (int8_t)(gi < -EQ_MAX ? -EQ_MAX : gi > EQ_MAX ? EQ_MAX : gi);
        if (g != eq_set[k]) {
            float A = fm_powf(10.0f, (float)g * 0.5f / 40.0f), w = FM_TWO_PI * EQ_HZ[k] / E_FS, c = fm_cosf(w);
            float al = fm_sinf(w) / (2.0f * 1.41f), a0 = 1.0f + al / A;
            eqf[k].b0 = (1.0f + al * A) / a0;
            eqf[k].b1 = -2.0f * c / a0;
            eqf[k].b2 = (1.0f - al * A) / a0;
            eqf[k].a1 = -2.0f * c / a0;
            eqf[k].a2 = (1.0f - al / A) / a0;
            if (eq_set[k] == 0 || eq_set[k] == 99)   /* (from flat: its memory clean) */
                eqf[k].z1[0] = eqf[k].z1[1] = eqf[k].z2[0] = eqf[k].z2[1] = 0.0f;
            eq_set[k] = g;
        }
    }
}

/* ------------------------------------------------------------ the tracks --- */
/* tracks 2..4: a voice each (track 1's is eng_render's own): a sequence of splices at the BPM, its clock off by its
 * drift, or one splice held, its speed off by it; an envelope each (the splice's, or the step's own), their genes from
 * the same 16, their sound summed before the effects */
volatile int32_t trk_step[NTRACK] = {-1, -1, -1, -1};
volatile float trk_pos[NTRACK];
volatile uint8_t trk_sync, trk_nudge, trk_reset;
volatile int8_t *trk_seq(uint32_t t) { return t ? G.trk[(t - 1u) % (NTRACK - 1u)].seq : G.seq; }
volatile uint8_t (*trk_lock(uint32_t t))[NLOCK] { return t ? G.trk[(t - 1u) % (NTRACK - 1u)].lock : G.lock; }
volatile uint8_t *trk_len(uint32_t t) { return t ? &G.trk[(t - 1u) % (NTRACK - 1u)].len : &G.seq_len; }
volatile uint8_t *trk_adv(uint32_t t) { return t ? &G.trk[(t - 1u) % (NTRACK - 1u)].adv : &G.seq_adv; }

typedef struct {
    float env, step_left, spawn_t, spawn_period, a_inc, d_coef, r_coef, sus, rel_fr, og, size, slide, ov, rf, pm;
    float lp_rate;
    float scan, sinc, ws, w, gt;         /* GRAIN: its place, a frame's move, its window, its grains' length */
    uint8_t grain;
    int32_t step;
    uint32_t c, s0, L;
    int speed;
    uint8_t env_st, gate_was, rest, lp_on, has;
    bq_t lp;
} voice_t;
static voice_t vx[NTRACK];               /* (1..3: tracks 2..4) */
static float vpm[NTRACK];
static float g1_scan, g1_sinc, g1_ws, g1_w, g1_gt;   /* track 1 in GRAIN: its place, its move, its window, its grains */
static uint8_t g1_on;                /* each voice's pitch now (its genes' steps): track 1's pm, the others' */

static void vx_params(uint32_t t, const float *m, float inc_g)   /* a voice's splice, its settings, its pitch */
{
    voice_t *v = &vx[t];
    volatile const uint8_t *lk;
    volatile sp_par_t *sp;
    uint32_t s1, ea, ed, es, er, st;
    int32_t lp = 0;
    float rate, gl, fade, morph, inc;
    const int hold = G.th[t].mode == TM_HOLD;
    st = hold ? 0u : (uint32_t)(v->step < 0 ? 0 : v->step) % NSTEP;
    lk = trk_lock(t)[st];
    sp = &splice[v->c].p;
    splice_bounds(v->c, &v->s0, &s1);
    v->L = s1 - v->s0;
    v->speed = lk[LK_SPEED] <= 200u ? (int)lk[LK_SPEED] - LOCK_SPEED0 : sp->speed;
    v->size = clampf((lk[LK_SIZE] <= 100u ? (float)lk[LK_SIZE] : (float)sp->size) + m[TGT_SIZE] * 50.0f, 0.0f, 100.0f);
    v->slide = clampf((float)sp->slide + m[TGT_SLIDE] * 50.0f, 0.0f, 100.0f);
    morph = clampf((float)sp->morph + (float)G.gmorph + m[TGT_MORPH] * 50.0f, 0.0f, 100.0f);
    if (lk[LK_PITCH] <= 48u)
        lp = (int32_t)lk[LK_PITCH] - LOCK_PITCH0;
    v->ov = overlap_of(morph);
    v->og = 1.41421356f / fm_sqrtf(v->ov > 1.0f ? v->ov : 1.0f);
    ea = lk[LK_ATT] <= 100u ? lk[LK_ATT] : sp->att;
    ed = lk[LK_DEC] <= 100u ? lk[LK_DEC] : sp->dec;
    es = lk[LK_SUS] <= 100u ? lk[LK_SUS] : sp->sus;
    er = lk[LK_REL] <= 100u ? lk[LK_REL] : sp->rel;
    v->a_inc = 1.0f / (env_ms(ea) * 0.001f * E_FS);
    v->d_coef = fm_expf(-1.0f / (env_ms(ed) * 0.0003f * E_FS));
    v->r_coef = fm_expf(-1.0f / (env_ms(er) * 0.0003f * E_FS));
    v->sus = (float)es * 0.01f;
    rate = rate_hz(splice[v->c].rate);
    v->rf = rate * (1.0f / E_FS);
    if (rate != v->lp_rate) {
        v->lp_rate = rate;
        v->lp_on = rate < 44000.0f;
        bq_lp(&v->lp, rate * 0.45f);
    }
    /* its own pitch (the keys' not): the global, the step's own; held, its drift too */
    if (lp_tr_on && ((G.loop_to ? G.loop_to : 1u) >> t & 1u))   /* (LOOP sent here: its pitch on top) */
        lp += lp_tr;
    if ((G.keys_to ? G.keys_to : 1u) >> t & 1u)   /* (KEYS TO here: the keys' pitch on top) */
        lp += keys_pitch;
    lp += G.th[t].tune;                  /* (its TUNE) */
    v->pm = inc_g * fm_exp2f((float)lp * (1.0f / 12.0f)) * (hold ? 1.0f + (float)G.th[t].drift * 1e-4f : 1.0f);
    vpm[t] = v->pm;
    inc = (float)(v->speed < 0 ? -v->speed : v->speed) * (1.0f / 50.0f) * v->pm * v->rf;
    gl = gene_len(v->L, (uint32_t)v->size);
    fade = fm_minf(gl * 0.25f, FADE_MAX);
    v->spawn_period = v->L >= 16u && inc > 0.0005f ? fm_maxf((gl - fade) / inc / v->ov, 32.0f) : 0.0f;
    v->grain = (uint8_t)grain_on(t);
    if (v->grain) {                      /* GRAIN: the window SLIDE .. SIZE, gone through at its speed alone */
        float s = (float)(v->speed < 0 ? -v->speed : v->speed) * (1.0f / 50.0f) * g_spd_unit *
                  (hold ? 1.0f + (float)G.th[t].drift * 1e-4f : 1.0f);
        v->gt = grain_frames();
        v->ws = v->slide * 0.01f * (float)v->L;
        v->w = gl;
        v->sinc = s * v->rf;
        v->spawn_period = v->L >= 16u && inc > 0.0005f ? grain_period(v->gt, inc, v->ov) : 0.0f;
    }
    v->rel_fr = env_ms(er) * 0.0014f * E_FS;
}

static void vx_trigger(uint32_t t)       /* a voice's note: its envelope from the start, its genes now, the old ones out */
{
    voice_t *v = &vx[t];
    uint32_t j;
    v->env_st = ENV_ATT;
    v->scan = v->speed < 0 ? v->ws + v->w - 1.0f : v->ws;   /* (GRAIN: from its window's start) */
    v->spawn_t = 1e9f;
    for (j = 0; j < NGENE; j++)
        if (gene[j].on && gene[j].voice == t && gene[j].fo <= 0.0f && G.tail < 100u) {
            gene[j].fo0 = 220.0f * fm_exp2f((float)G.tail * 0.1f);
            gene[j].fo = gene[j].fo0;
        }
}

static void vx_frame(uint32_t t, int run, const float *m, float inc_g, int first)   /* a voice, a frame: its clock,
                                                                                   * its envelope, its genes */
{
    voice_t *v = &vx[t];
    volatile thead_t *h = &G.th[t];
    uint8_t gate = 0, trig = 0;
    if (run && h->mode == TM_SEQ) {      /* its sequence: the clock off by its drift */
        uint32_t len = len_mod(t, *trk_len(t) < 1u ? 1u : *trk_len(t) > NSTEP ? NSTEP : *trk_len(t));
        v->step_left -= (1.0f + (float)h->drift * 1e-4f) * clk_k(t);   /* (following a MIDI clock: its tempo) */
        if (v->step_left <= 0.0f || v->step < 0) {
            int32_t s = v->step + 1, sp;
            float before = v->step_left > 0.0f ? v->step_left : 0.0f;
            if (s < 0 || s >= (int32_t)len)
                s = 0;
            v->step = s;
            sp = step_sp_mod(t, (uint32_t)s, trk_seq(t)[s]);
            if (sp >= 0 && (uint32_t)sp < nsplice) {
                volatile const uint8_t *lk = trk_lock(t)[s];
                int32_t spd = lk[LK_SPEED] <= 200u ? (int32_t)lk[LK_SPEED] - LOCK_SPEED0 : splice[sp].p.speed;
                v->c = (uint32_t)sp;
                v->rest = 0;
                v->has = 1;
                vx_params(t, m, inc_g);
                v->step_left += step_frames_a(*trk_adv(t), sp, (float)(spd < 0 ? -spd : spd) * (1.0f / 50.0f) *
                                                                    (v->grain ? g_spd_unit : v->pm) * v->rf);   /* (GRAIN:
                                                                    * the pitch not in its time) */
                v->rel_fr = fm_minf(v->rel_fr, (v->step_left - before) * 0.5f);
                trig = 1;
            } else {
                v->rest = 1;
                v->step_left += step_frames_a(*trk_adv(t), -1, 0.0f);
            }
        }
        gate = (uint8_t)(!v->rest && v->has && v->step_left >= v->rel_fr);
    } else if (run) {                    /* HOLD: its first step's splice, on and on */
        int32_t sp = step_sp_mod(t, 0u, trk_seq(t)[0]);
        v->step = -1;
        if (sp >= 0 && (uint32_t)sp < nsplice) {
            if (!v->has || v->c != (uint32_t)sp) {
                v->c = (uint32_t)sp;
                v->has = 1;
                vx_params(t, m, inc_g);
                trig = 1;
            }
            gate = 1;
        }
    } else {
        v->step = -1;
        v->step_left = 0.0f;
    }
    if (first && v->has && !trig)        /* (once a block: the settings, the modulation, as they are now) */
        vx_params(t, m, inc_g);
    if (trig || (gate && !v->gate_was))
        vx_trigger(t);
    else if (!gate && v->gate_was && v->env_st != ENV_IDLE)
        v->env_st = ENV_REL;
    v->gate_was = gate;
    switch (v->env_st) {
    case ENV_ATT:
        v->env += v->a_inc;
        if (v->env >= 1.0f) {
            v->env = 1.0f;
            v->env_st = ENV_DEC;
        }
        break;
    case ENV_DEC: v->env = v->sus + (v->env - v->sus) * v->d_coef; break;
    case ENV_REL:
        v->env *= v->r_coef;
        if (v->env < 0.0001f) {
            v->env = 0.0f;
            v->env_st = ENV_IDLE;
        }
        break;
    default: break;
    }
    if (v->env_st != ENV_IDLE && v->spawn_period > 0.0f && v->has) {
        if (v->spawn_t >= v->spawn_period) {
            v->spawn_t -= v->spawn_period;
            if (v->spawn_t > v->spawn_period)
                v->spawn_t = 0.0f;
            float pn = clampf((float)h->pan * 0.01f + m[TGT_PAN], -1.0f, 1.0f);   /* (its PAN, the LFOs') */
            if (v->grain) {              /* a grain from its place, read at its speed x pitch */
                float len = v->gt * (float)(v->speed < 0 ? -v->speed : v->speed) * (1.0f / 50.0f) * v->pm * v->rf;
                gene_spawn_at(v->s0, v->L, v->rf, v->speed, len, v->speed < 0 ? v->scan - len : v->scan, v->ov, pn, 1.0f, t);
            } else {
                gene_spawn(v->s0, v->L, v->rf, v->speed, v->size, v->slide, v->ov, pn, 1.0f, t);
            }
        }
        v->spawn_t += 1.0f;
        if (v->grain) {
            scan_move(&v->scan, v->sinc, v->speed, v->ws, v->w);
            trk_pos[t] = v->L ? v->scan / (float)v->L : 0.0f;
        }
    }
    trk_step[t] = v->step;
}

void eng_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, j, s0, s1, L, pk_in = in_peak, pk_out = out_peak, c = cur < nsplice ? cur : 0u;
    const int32_t *in = in_lr;
    const float master = (float)master_q12 * (1.0f / 4096.0f);
    float m[NTGT];                       /* the LFOs' and the mod envelopes' (mod_block) */
    float vl[NTRACK], vr_[NTRACK];       /* each track's genes, summed (a frame) */
    const float mon = (float)G.mon * 0.01f;
    float lvl = (float)G.level * 0.0125f;
    float size, slide, morph, ov, og, pan = 0.0f, semis, inc_unit, inc_cur, rf, gl, fade, rate;
    float a_inc, d_coef, r_coef, sus, vr[4] = {1.0f, 1.0f, 1.0f, 1.0f}, vg = 1.0f;
    int speed;
    uint32_t nv = 1, v, k;
    const float k0 = clk_k(0);           /* track 1's tempo over the BPM's (a MIDI clock it follows) */
    int32_t lk_pitch = 0;                /* a sequence step's own pitch (semitones) */
    if (clk_ratio > 0.0f)                /* (the followers' beats: the app keeps them on the clock's) */
        clk_beats += (float)n * clk_ratio / beat_frames();
    const int arp_run = G.arp_on && !arp_recording && (held || latched);   /* the arpeggiator: keys held, or the
                                                                              * reel playing (not while its notes
                                                                              * are recorded) */
    /* the delay's and the reverb's settings, read once a block */
    const uint32_t zone = G.zone < 4u ? G.zone : 3u;
    float fb, dmix;
    float hmix = (float)G.halo * 0.01f, pm = 1.0f;
    const float sk = ((float)G.skew - 50.0f) * 0.01f;
    float rmix;
    const int frz = G.rfreeze != 0;      /* the reverb frozen: kept round as it is (no loss, no damping), nothing in */
    float rg;
    const float ra = frz ? 1.0f : 1.0f - (float)G.rdamp * 0.0085f;
    const int hold = G.hold != 0;
    float dt_target, col = (float)G.color, col_a, hp_a;
    volatile sp_par_t *sp;

    in_lr = 0;
    if (in)
        in_blocks = in_blocks + 1u;
    mod_block(n, m);                     /* (and the delay's and the reverb's, moved) */
    eq_block(m);
    fb = clampf((float)G.repeats * 0.011f + m[TGT_REPEATS] * 0.5f, 0.0f, 1.1f);
    dmix = clampf((float)G.dmix * 0.01f + m[TGT_DMIX] * 0.5f, 0.0f, 1.0f);
    rmix = clampf((float)G.rmix * 0.01f + m[TGT_RMIX] * 0.5f, 0.0f, 1.0f);
    rg = frz ? 1.0f : 0.6f + 0.38f * clampf((float)G.rsize * 0.01f + m[TGT_RSIZE] * 0.5f, 0.0f, 1.0f);
    col = clampf(col + m[TGT_COLOR] * 50.0f, 0.0f, 100.0f);

    /* recording: a new one starts its filters afresh, at the rate it began with; sound on sound at its splice's
     * rate, from the play position */
    if (recording && recording != rec_on) {
        rec_rate = G.rate < NRATE ? G.rate : RATE_44;
        if (recording == REC_SOS) {
            uint32_t b0, b1, h = playhead;
            splice_bounds(c, &b0, &b1);
            od_s0 = b0;
            od_L = b1 - b0;
            od_pos = rec_cursor < b1 - b0 ? rec_cursor : 0u;   /* (from the cursor: not where it plays) */
            od_once = G.rmode == RM_SOSEND;
            (void)h;
            rec_rate = splice[c].rate < NRATE ? splice[c].rate : RATE_44;
            if (od_L < 4u)
                recording = 0;
        }
        dec_reset(&rec_dec[0]);
        dec_reset(&rec_dec[1]);
    }
    rec_on = recording;
    od_in = (float)G.sos * 0.01f;

    /* the sequence: PLAY starts it (and the other tracks) from its first step; SYNC ALL too */
    if ((latched && !latched_was) || trk_sync) {
        uint32_t t;
        pend_retrig = 1;
        seq_step = -1;
        step_left = 0.0f;
        for (t = 1; t < NTRACK; t++) {
            vx[t].step = -1;
            vx[t].step_left = 0.0f;
            vx[t].has = 0;               /* (HOLD: from its start again) */
        }
        trk_sync = 0;
    }
    if (trk_reset) {                     /* RESET (MIDI's: the clock's Start): these tracks from their first step */
        uint32_t t;
        if (trk_reset & 1u) {
            pend_retrig = 1;
            seq_step = -1;
            step_left = 0.0f;
        }
        for (t = 1; t < NTRACK; t++)
            if (trk_reset >> t & 1u) {
                vx[t].step = -1;
                vx[t].step_left = 0.0f;
                vx[t].has = 0;
            }
        trk_reset = 0;
    }
    if (trk_nudge) {                     /* NUDGE: a track a step on, its clock as it is */
        uint32_t t = trk_nudge - 1u, len = *trk_len(t % NTRACK);
        len = len < 1u ? 1u : len > NSTEP ? NSTEP : len;
        if (t == 0u && seq_step >= 0)
            seq_step = (seq_step + 1) % (int32_t)len;
        else if (t < NTRACK && vx[t].step >= 0)
            vx[t].step = (vx[t].step + 1) % (int32_t)len;
        trk_nudge = 0;
    }
    if (!latched || !G.seq_on) {
        seq_step = -1;
        step_rest = 0;
    }
    latched_was = latched;
    c = cur < nsplice ? cur : 0u;

    /* the note loop: REC (empty: record; recording: the end, then round; round: dub on and off), CLEAR */
    if (loop_cmd == LC_CLEAR) {
        eng_loop_empty();
    } else if (loop_cmd == LC_REC) {
        const int sync = G.loop_sync && latched && G.seq_on;   /* (SYNC with the sequence running: at its starts) */
        switch (loop_st) {
        case LS_EMPTY:
            if (sync) {                  /* armed (again: not) */
                lp_wait = lp_wait == 1u ? 0u : 1u;
                break;
            }
            lev_n = lev_ix = lp_pos = 0;
            lp_seen = note_seq;
            lp_cyc = lp_cyc_n = 0;
            loop_st = LS_REC;
            loop_run = 1;                /* (a new loop plays: one loaded at power on waits for LOOP on) */
            if (held)                    /* (a key already down: its note from the start) */
                lev_put((int8_t)note, 1, (uint8_t)c);
            break;
        case LS_REC:
            if (sync) {                  /* the end at the next start (again: at once) */
                if (lp_wait != 2u) {
                    lp_wait = 2;
                    break;
                }
                lp_cyc++;
            }
            lp_wait = 0;
            if (held)                    /* (a key still down: let go at the end) */
                lev_put((int8_t)note, 0, (uint8_t)c);
            lp_len = lp_pos > 0u ? lp_pos : 1u;
            lp_cyc_n = sync && lp_cyc ? lp_cyc : 0u;
            lp_pos = lev_ix = 0;
            lp_cyc = 0;
            loop_st = LS_PLAY;
            break;
        case LS_PLAY: loop_st = LS_DUB; break;
        default: loop_st = LS_PLAY; break;
        }
    }
    loop_cmd = LC_NONE;

    /* the global pitch and the LFO's share of it */
    {   /* GLOBAL's PITCH and FINE: glided to (a quarter second), not jumped */
        static float gp = 1e9f;
        float to = (float)G.pitch + (float)G.fine * 0.01f;
        gp = gp > 1e8f ? to : gp + (to - gp) * (1.0f - fm_expf(-(float)n / (0.08f * E_FS)));
        if (fm_fabsf(to - gp) < 0.001f)
            gp = to;
        semis = gp;
    }
    semis += m[TGT_PITCH] * 12.0f + m[TGT_FINE];   /* (FINE: a full depth's a semitone, +-100 cents) */
    lvl *= clampf(1.0f + m[TGT_LEVEL], 0.0f, 2.0f);
    pan = clampf(m[TGT_PAN] + (float)G.th[0].pan * 0.01f, -1.0f, 1.0f);   /* (and track 1's PAN) */
    g_spd_unit = fm_exp2f(m[TGT_SPEED]);
    inc_unit = fm_exp2f(semis * (1.0f / 12.0f)) * g_spd_unit;
    size = slide = morph = ov = og = a_inc = d_coef = r_coef = sus = rate = rf = gl = fade = inc_cur = 0.0f;
    s0 = s1 = L = 0;
    speed = 0;
    sp = &splice[c].p;

    /* the delay's time: the zone, the rate within it, the LFO */
    dt_target = ZONE_LO[zone] * fm_powf(ZONE_HI[zone] / ZONE_LO[zone], (float)G.drate * 0.01f);
    dt_target *= fm_exp2f(m[TGT_DELAY] * 0.5f);
    hmix = clampf(hmix + m[TGT_HALO] * 0.5f, 0.0f, 1.0f);
    col_a = col < 50.0f ? 1.0f - fm_expf(-FM_TWO_PI * 20000.0f * fm_exp2f(-(50.0f - col) * 0.106f) / E_FS) : 1.0f;
    hp_a = col > 50.0f ? 1.0f - fm_expf(-FM_TWO_PI * 20.0f * fm_exp2f((col - 50.0f) * 0.132f) / E_FS) : 0.0f;

    for (i = 0; i < n; i++) {
        float l = 0.0f, r = 0.0f, dl, dr, gate_f, rin = 0.0f;
        int have = 0;                    /* (a sample for REC: from its source) */
        uint8_t gate;
        int32_t semi_note;

        /* the clock: the arpeggiator and the sequence, frame by frame */
        retrig = pend_retrig;
        pend_retrig = 0;
        if (arp_run) {
            arp_left -= k0;
            if (arp_left <= 0.0f) {
                arp_left += DIV_BEATS[G.arp_div < NDIV ? G.arp_div : DIV_16] * beat_frames();
                arp_tick();
            }
            if (arp_gate) {
                arp_gate_left -= 1.0f;
                if (arp_gate_left <= 0.0f)
                    arp_gate = 0;
            }
        } else {
            arp_left = 0.0f;             /* the next key held: a note at once */
            arp_gate = 0;
            arp_i = -1;
            arp_dir = 1;
        }
        if (note_seq != note_seen) {     /* a key */
            note_seen = note_seq;
            if (!arp_run)
                retrig = 1;
        }
        {   /* the note loop: its notes now, the keys recorded, round */
            uint8_t st = loop_st;
            const int sync = G.loop_sync && latched && G.seq_on, pitch = G.loop_send == LSEND_PITCH;
            const int t1 = (G.loop_to ? G.loop_to : 1u) & 1u, seq1 = latched && G.seq_on;   /* (track 1 sent to; its
                                                                                         * sequence playing) */
            if (pat_start) {             /* SYNC: the recording armed starts, or ends; the loop round again */
                if (lp_wait == 1u && st == LS_EMPTY) {
                    lev_n = lev_ix = lp_pos = 0;
                    lp_seen = note_seq;
                    lp_cyc = lp_cyc_n = 0;
                    lp_wait = 0;
                    st = loop_st = LS_REC;
                    loop_run = 1;
                    if (held)
                        lev_put((int8_t)note, 1, (uint8_t)(cur < nsplice ? cur : 0u));
                } else if (st == LS_REC && sync) {
                    lp_cyc++;
                    if (lp_wait == 2u) {     /* (the end asked for: now, a whole number of patterns) */
                        if (held)
                            lev_put((int8_t)note, 0, (uint8_t)(cur < nsplice ? cur : 0u));
                        lp_len = lp_pos > 0u ? lp_pos : 1u;
                        lp_cyc_n = lp_cyc;
                        lp_pos = lev_ix = 0;
                        lp_cyc = 0;
                        lp_wait = 0;
                        st = loop_st = LS_PLAY;
                    }
                } else if ((st == LS_PLAY || st == LS_DUB) && sync && lp_cyc_n && loop_run) {
                    if (++lp_cyc >= lp_cyc_n) {
                        lp_cyc = 0;
                        lp_pos = 0;
                        lev_ix = 0;
                    }
                }
                pat_start = 0;
            }
            if (!sync && lp_wait == 1u)  /* (armed, the sequence stopped: at once) */
                loop_cmd = LC_REC, lp_wait = 0;
            if ((st == LS_PLAY || st == LS_DUB) && lp_len) {
                if (loop_run) {
                    while (lev_ix < lev_n && lev[lev_ix].t <= lp_pos) {
                        const lev_t *ev = &lev[lev_ix++];
                        if (ev->on) {
                            lp_note = ev->note;
                            lp_tr = ev->note;   /* (tracks 2..4 sent to: their pitch) */
                            lp_tr_on = 1;
                            if (pitch || seq1) {   /* SEND PITCH, or track 1's sequence playing: its pitch from
                                                    * here, its splices its own (NOTES would take them over) */
                                lp_pitch = ev->note;
                                lp_pitch_on = (uint8_t)t1;
                            } else if (t1) {
                                lp_pitch_on = 0;
                                lp_gate = 1;
                                if (ev->sp < nsplice)
                                    cur = ev->sp;
                                retrig = 1;
                            }
                        } else if (lp_note == ev->note) {
                            lp_gate = 0;
                        }
                    }
                    if (pitch || seq1 || !t1)
                        lp_gate = 0;
                } else {
                    lp_gate = 0;
                    lp_pitch_on = 0;
                    lp_tr_on = 0;
                }
            } else {
                lp_pitch_on = 0;
                lp_tr_on = 0;
            }
            if (st == LS_REC || st == LS_DUB) {   /* the keys, as played */
                if (note_seq != lp_seen)
                    lev_put((int8_t)note, 1, (uint8_t)(cur < nsplice ? cur : 0u));
                else if (!held && lp_held_was)
                    lev_put((int8_t)note, 0, (uint8_t)(cur < nsplice ? cur : 0u));
            }
            lp_seen = note_seq;
            lp_held_was = held != 0u;
            if (st == LS_REC) {
                if (++lp_pos >= 120u * (uint32_t)E_FS || lev_n >= NLEV)
                    loop_cmd = LC_REC;   /* (two minutes, or full: the end) */
            } else if ((st == LS_PLAY || st == LS_DUB) && lp_len && loop_run && lp_pos < lp_len) {
                if (++lp_pos >= lp_len && !(sync && lp_cyc_n)) {   /* (SYNC: it waits for the sequence's start) */
                    lp_pos = 0;
                    lev_ix = 0;
                }
            }
        }
        if (latched && G.seq_on) {
            step_left -= (1.0f + (float)G.th[0].drift * 1e-4f) * k0;   /* (its drift: the clock off; a MIDI clock's
                                                                        * tempo when it follows one) */
            if (step_left <= 0.0f || seq_step < 0)
                seq_next(grain_on(0) ? g_spd_unit : inc_unit);   /* (GRAIN: the pitch not in its time) */
        }
        {
            const int k1 = (G.keys_to ? G.keys_to : 1u) & 1u;   /* (KEYS TO track 1: the keys' pitch its own) */
            keys_pitch = arp_run ? arp_note : note;
            if (arp_run) {               /* (playing, a sequence's rest silences it) */
                gate = held ? arp_gate : (uint8_t)(arp_gate && !step_rest);
                semi_note = k1 ? arp_note : 0;
            } else {
                gate = held ? 1u : lp_gate ? 1u
                     : latched ? (uint8_t)(!step_rest && !(G.seq_on && step_left < step_rel)) : 0u;   /* (the keys,
                                                * the loop's; a sequence's step a note: let go before its end) */
                semi_note = held ? (k1 ? note : 0) : lp_gate ? lp_note : lp_pitch_on ? lp_pitch : k1 ? note : 0;   /*
                                                * (SEND PITCH: the loop's, for the sequence) */
            }
            semi_note += G.th[0].tune;   /* (track 1's TUNE) */
        }
        if (i == 0u || retrig) {         /* the splice (the sequence may have moved it), its settings, the pitch */
            c = cur < nsplice ? cur : 0u;
            if (c != c_last) {           /* another splice (SELECT, a key, the sequence): its genes now */
                c_last = c;
                splice_moved = 1;
            }
            splice_bounds(c, &s0, &s1);
            L = s1 - s0;
            sp = &splice[c].p;
            speed = sp->speed;
            size = (float)sp->size;
            lk_pitch = 0;
            if (latched && G.seq_on && seq_step >= 0 && (uint32_t)seq_step < NSTEP) {   /* the step's own */
                volatile const uint8_t *lk = G.lock[seq_step];
                if (lk[LK_SPEED] <= 200u)
                    speed = (int)lk[LK_SPEED] - LOCK_SPEED0;
                if (lk[LK_SIZE] <= 100u)
                    size = (float)lk[LK_SIZE];
                if (lk[LK_PITCH] <= 48u)
                    lk_pitch = (int32_t)lk[LK_PITCH] - LOCK_PITCH0;
            }
            slide = (float)sp->slide;
            morph = clampf((float)sp->morph + (float)G.gmorph, 0.0f, 100.0f);   /* its own and REVERB's MORPH */
            size = clampf(size + m[TGT_SIZE] * 50.0f, 0.0f, 100.0f);
            slide = clampf(slide + m[TGT_SLIDE] * 50.0f, 0.0f, 100.0f);
            morph = clampf(morph + m[TGT_MORPH] * 50.0f, 0.0f, 100.0f);
            ov = overlap_of(morph);
            og = 1.41421356f / fm_sqrtf(ov > 1.0f ? ov : 1.0f);
            {   /* the envelope: the splice's, or the sequence step's own where it has them */
                uint32_t ea = sp->att, ed = sp->dec, es = sp->sus, er = sp->rel;
                if (latched && G.seq_on && seq_step >= 0 && (uint32_t)seq_step < NSTEP) {
                    volatile const uint8_t *lk = G.lock[seq_step];
                    ea = lk[LK_ATT] <= 100u ? lk[LK_ATT] : ea;
                    ed = lk[LK_DEC] <= 100u ? lk[LK_DEC] : ed;
                    es = lk[LK_SUS] <= 100u ? lk[LK_SUS] : es;
                    er = lk[LK_REL] <= 100u ? lk[LK_REL] : er;
                }
                a_inc = 1.0f / (env_ms(ea) * 0.001f * E_FS);
                d_coef = fm_expf(-1.0f / (env_ms(ed) * 0.0003f * E_FS));
                r_coef = fm_expf(-1.0f / (env_ms(er) * 0.0003f * E_FS));
                sus = (float)es * 0.01f;
            }
            rate = rate_hz(splice[c].rate);
            rf = rate * (1.0f / E_FS);
            if (rate != lp_rate) {       /* below 44.1 kHz: the images above its Nyquist taken out */
                lp_rate = rate;
                lp_on = rate < 44000.0f;
                bq_lp(&lp_out, rate * 0.45f);
            }
            pm = inc_unit * fm_exp2f((float)(semi_note + lk_pitch) * (1.0f / 12.0f));
            if (latched && !G.seq_on && !held)   /* (track 1 held: its drift, its speed off) */
                pm *= 1.0f + (float)G.th[0].drift * 1e-4f;
            play_note = semi_note + lk_pitch;
            nv = 1;                      /* the chord: a gene for each tone (the arpeggiator plays them one by one) */
            if (!arp_run && G.chord != CH_OFF) {
                int32_t t[4];
                nv = chord_tones(t);
                for (v = 0; v < nv; v++)
                    vr[v] = fm_exp2f((float)t[v] * (1.0f / 12.0f));
            } else {
                vr[0] = 1.0f;
            }
            vg = nv > 1u ? 1.0f / fm_sqrtf((float)nv) : 1.0f;
            if (nv > 1u) {               /* the chord at one note's cost: its tones share the note's genes (each one
                                          * nv times less often), so as many play at once as for one note; the
                                          * level as each tone's own overlap asks */
                float ot = ov / (float)nv;
                og = 1.41421356f / fm_sqrtf(ot > 1.0f ? ot : 1.0f);
            }
            inc_cur = (float)(speed < 0 ? -speed : speed) * (1.0f / 50.0f) * pm * rf;
            gl = gene_len(L, (uint32_t)size);
            fade = fm_minf(gl * 0.25f, FADE_MAX);
            spawn_period = L >= 16u && inc_cur > 0.0005f ? fm_maxf((gl - fade) / inc_cur / ov, 32.0f) : 0.0f;
            g1_on = (uint8_t)grain_on(0);
            if (g1_on) {                 /* GRAIN: the window SLIDE .. SIZE, gone through at the speed alone */
                g1_gt = grain_frames();
                g1_ws = slide * 0.01f * (float)L;
                g1_w = gl;
                g1_sinc = (float)(speed < 0 ? -speed : speed) * (1.0f / 50.0f) * g_spd_unit * rf *
                          (latched && !G.seq_on && !held ? 1.0f + (float)G.th[0].drift * 1e-4f : 1.0f);
                spawn_period = L >= 16u && inc_cur > 0.0005f ? grain_period(g1_gt, inc_cur, ov) : 0.0f;
            }
        }

        /* the envelope */
        if (retrig || (gate && !gate_was) || splice_moved) {
            if (!splice_moved || retrig || (gate && !gate_was)) {
                env_st = ENV_ATT;
                trig_seen = 1;           /* (the mod envelopes, the LFOs that start again: the next block) */
            }
            splice_moved = 0;            /* (another splice, no note: its genes at once, the envelope as it is) */
            for (v = 0; v < 4u; v++)
                spawn_t[v] = 1e9f;       /* a gene now, for each tone */
            g1_scan = speed < 0 ? g1_ws + g1_w - 1.0f : g1_ws;   /* (GRAIN: from its window's start) */
            for (j = 0; j < NGENE; j++)  /* the genes before: out over TAIL (5 ms .. ringing out: layered) */
                if (gene[j].on && gene[j].voice == 0u && gene[j].fo <= 0.0f && G.tail < 100u) {
                    gene[j].fo0 = 220.0f * fm_exp2f((float)G.tail * 0.1f);
                    gene[j].fo = gene[j].fo0;
                }
        } else if (!gate && gate_was && env_st != ENV_IDLE) {
            env_st = ENV_REL;
        }
        gate_was = gate;
        switch (env_st) {
        case ENV_ATT:
            env += a_inc;
            if (env >= 1.0f) {
                env = 1.0f;
                env_st = ENV_DEC;
            }
            break;
        case ENV_DEC: env = sus + (env - sus) * d_coef; break;
        case ENV_REL:
            env *= r_coef;
            if (env < 0.0001f) {
                env = 0.0f;
                env_st = ENV_IDLE;
            }
            break;
        default: break;
        }

        /* the genes */
        if (env_st != ENV_IDLE && spawn_period > 0.0f) {
            for (v = 0; v < nv; v++) {
                float per = (g1_on ? spawn_period : spawn_period / vr[v]) * (float)nv;   /* (GRAIN: each tone as
                                                * often; a chord: each nv times less often, one note's genes) */
                float slot = (float)v * per / (float)nv;   /* (each tone's turn within the chord's period) */
                if (v && spawn_t[v] > 1e8f) {   /* a chord struck: its tones one after another, at most 10 ms apart
                                                 * (a strum too short to hear as one), so they never start all at
                                                 * once: no peak on the CPU at each step (2026-12-02) */
                    strum_d[v] = fm_minf(slot, 0.010f * E_FS);
                    spawn_t[v] = per - strum_d[v];
                }
                if (spawn_t[v] >= per) {
                    spawn_t[v] -= per;
                    if (spawn_t[v] > per)    /* (the first: the root now; then each tone its turn, not together) */
                        spawn_t[v] = -slot;
                    else if (strum_d[v] > 0.0f) {   /* (a tone struck early: its next at its own turn, not sooner) */
                        spawn_t[v] = strum_d[v] - slot;
                        strum_d[v] = 0.0f;
                    }
                    if (g1_on) {
                        float len = g1_gt * (float)(speed < 0 ? -speed : speed) * (1.0f / 50.0f) * pm * vr[v] * rf;
                        k = gene_spawn_at(s0, L, rf, speed, len, speed < 0 ? g1_scan - len : g1_scan, ov, pan, vr[v], 0u);
                    } else {
                        k = gene_spawn(s0, L, rf, speed, size, slide, ov, pan, vr[v], 0u);
                    }
                    if (v == 0u && k < NGENE)
                        newest = k;      /* (the play position: the chord's first tone) */
                }
                spawn_t[v] += 1.0f;
            }
            if (g1_on) {
                scan_move(&g1_scan, g1_sinc, speed, g1_ws, g1_w);
                playhead = s0 + (uint32_t)(g1_scan > 0.0f ? g1_scan : 0.0f);   /* (the play position: its place) */
            }
        }
        {   /* the other tracks: their clocks, envelopes, genes */
            uint32_t t;
            for (t = 1; t < NTRACK; t++)
                vx_frame(t, latched && G.th[t].on && reel_len, m, inc_unit, i == 0u);
        }
        vpm[0] = pm;
        vl[0] = vl[1] = vl[2] = vl[3] = vr_[0] = vr_[1] = vr_[2] = vr_[3] = 0.0f;
        for (j = 0; j < NGENE; j++) {
            gene_t *g = &gene[j];
            float p, x, w, smp;
            if (!g->on)
                continue;
            if (g->s0 + g->L > reel_len || g->pos >= g->len || g->L < 4u) {
                g->on = 0;
                continue;
            }
            w = fm_minf(g->len * 0.25f, FADE_MAX);
            w = g->pos < w ? g->pos / w : g->len - g->pos < w ? (g->len - g->pos) / w : 1.0f;
            if (g->fo > 0.0f) {          /* (a retrigger's: going) */
                w *= g->fo / g->fo0;
                g->fo -= 1.0f;
                if (g->fo <= 0.0f)
                    g->on = 0;
            }
            p = g->base + (g->dir > 0 ? g->pos : g->len - g->pos);
            x = p - fm_floorf(p / (float)g->L) * (float)g->L;
            if (x >= (float)g->L)
                x = 0.0f;
            smp = reel_at(g->s0, g->L, x) * w;
            vl[g->voice & 3u] += smp * g->gl;
            vr_[g->voice & 3u] += smp * g->gr;
            g->pos += g->spd * vpm[g->voice & 3u] * g->pr * g->rf;
            if (g->voice == 0u && j == newest && !g1_on)
                playhead = g->s0 + (uint32_t)x;
            else if (g->voice && !vx[g->voice & 3u].grain)
                trk_pos[g->voice & 3u] = x / (float)g->L;   /* (GRAIN: its place, below) */
        }
        /* track 1: its envelope, LEVEL (muted when off and the reel plays on its own) */
        {
            uint32_t q;
            for (q = 0; q < NTRACK; q++)
                trk_gs[q] += (trk_gain[q] - trk_gs[q]) * 0.003f;
        }
        gate_f = env * og * vg * (float)G.th[0].level * 0.01f * trk_gs[0] *
                 (G.th[0].on || held || !latched ? 1.0f : 0.0f);
        l = vl[0] * gate_f;
        r = vr_[0] * gate_f;
        if (lp_on) {
            l = bq_run(&lp_out, 0, l);
            r = bq_run(&lp_out, 1, r);
        }
        {   /* tracks 2..4: each its envelope, its LEVEL */
            uint32_t t;
            for (t = 1; t < NTRACK; t++) {
                voice_t *v = &vx[t];
                float gv, ol, or_;
                if (v->env_st == ENV_IDLE && v->env <= 0.0f)
                    continue;
                gv = v->env * v->og * (float)G.th[t].level * 0.01f * trk_gs[t];
                ol = vl[t] * gv;
                or_ = vr_[t] * gv;
                if (v->lp_on) {
                    ol = bq_run(&v->lp, 0, ol);
                    or_ = bq_run(&v->lp, 1, or_);
                }
                l += ol;
                r += or_;
            }
        }

        {   /* the scrub, heard */
            float sv = scrub_frame();
            l += sv;
            r += sv;
        }

        /* the input: recorded, and monitored (into the effects too) */
        if (in) {
            float il = (float)in[2u * i] * (1.0f / 256.0f), ir = (float)in[2u * i + 1u] * (1.0f / 256.0f);
            uint32_t a = (uint32_t)fm_maxf(fm_fabsf(il), fm_fabsf(ir));
            if (a > pk_in)
                pk_in = a;
            if (G.rec_src == SRC_IN) {
                rin = (il + ir) * 0.5f;
                have = 1;
            }
            l += il * mon;
            r += ir * mon;
        }

        /* the delay (none while its mix is 0 and nothing is held) */
        dly_t += (dt_target - dly_t) * 0.00015f;   /* the time glides (a tape's pitch) */
        if (dmix <= 0.0f && !hold) {
            dl = l;
            dr = r;
        } else {
            float tl = dly_t * fm_exp2f(-sk), tr = dly_t * fm_exp2f(sk), yl, yr, fbs, y;
            tl = clampf(tl * 22050.0f, 4.0f, (float)(DLY_N - 8u));
            tr = clampf(tr * 22050.0f, 4.0f, (float)(DLY_N - 8u));
            yl = dly_at(tl - 0.5f * (float)dly_dec.ph);
            yr = dly_at(tr - 0.5f * (float)dly_dec.ph);
            fbs = (yl + yr) * 0.5f;
            if (hold) {
                y = fbs;                 /* held: the loop alone, as it is */
            } else {
                col_lp += (fbs - col_lp) * col_a;   /* colour: darker below the middle */
                fbs = col_lp;
                hp_x += (fbs - hp_x) * hp_a;        /* thinner above it */
                fbs -= hp_x;
                fbs = fbs + (halo(fbs) - fbs) * hmix;
                y = (l + r) * 0.5f + fbs * fb;
                y = 32767.0f * fm_tanhf(y * (1.0f / 32767.0f));
            }
            if (dec_push(&dly_dec, y, &y)) {
                dly[dly_w] = sat16(y);
                dly_w = dly_w + 1u == DLY_N ? 0u : dly_w + 1u;
            }
            dl = l * fm_sqrtf(1.0f - dmix) + yl * fm_sqrtf(dmix);
            dr = r * fm_sqrtf(1.0f - dmix) + yr * fm_sqrtf(dmix);
        }

        /* the reverb */
        if (rmix > 0.0f || frz || (recording && G.rec_src == SRC_REVERB)) {
            float x = rv_allpass(1, rv_allpass(0, frz ? 0.0f : (dl + dr) * 0.25f)), o[4], a, b, cc, d, m[4];
            float *base = rv_buf;
            for (j = 0; j < 4u; j++) {
                o[j] = base[rv_pos[j]];
                rv_lp[j] += (o[j] - rv_lp[j]) * ra;
                base += RV_LEN[j];
            }
            a = rv_lp[0] + rv_lp[1];
            b = rv_lp[0] - rv_lp[1];
            cc = rv_lp[2] + rv_lp[3];
            d = rv_lp[2] - rv_lp[3];
            m[0] = (a + cc) * 0.5f;
            m[1] = (b + d) * 0.5f;
            m[2] = (a - cc) * 0.5f;
            m[3] = (b - d) * 0.5f;
            base = rv_buf;
            for (j = 0; j < 4u; j++) {
                base[rv_pos[j]] = x + rg * m[j];
                rv_pos[j] = rv_pos[j] + 1u == RV_LEN[j] ? 0u : rv_pos[j] + 1u;
                base += RV_LEN[j];
            }
            {   /* the mix: FREEZE ON keeps the live sound whole under the held reverb, ONLY leaves the reverb alone */
                float dry = G.rfreeze == FRZ_ON ? 1.0f : G.rfreeze == FRZ_ONLY ? 0.0f : fm_sqrtf(1.0f - rmix);
                float wet = fm_sqrtf(rmix);
                if (G.rec_src == SRC_REVERB) {
                    rin = (o[0] + o[1] + o[2] + o[3]) * 0.5f;
                    have = 1;
                }
                dl = dl * dry + (o[0] + o[2]) * wet;
                dr = dr * dry + (o[1] + o[3]) * wet;
            }
        }
        if (G.rec_src == SRC_OUT) {      /* REC from the output: after the effects, before the level */
            rin = (dl + dr) * 0.5f;
            have = 1;
        }
        if (recording && have)
            rec_frame(rin);

        {   /* the graphic EQ (its bands at 0 dB: none) */
            uint32_t q;
            for (q = 0; q < NEQ; q++)
                if (eq_set[q]) {
                    dl = bq_run(&eqf[q], 0, dl);
                    dr = bq_run(&eqf[q], 1, dr);
                }
        }

        /* the level (and the fade, a second each way), a soft limit, MASTER */
        if (fade_to ? out_g < 1.0f : out_g > 0.0f)
            out_g = clampf(out_g + (fade_to ? 1.0f : -1.0f) * (1.0f / E_FS), 0.0f, 1.0f);
        dl *= lvl * out_g * out_g;       /* (squared: a smoother ear) */
        dr *= lvl * out_g * out_g;
        {
            float al = fm_fabsf(dl), ar = fm_fabsf(dr);
            if (al > 24000.0f)
                dl = (dl < 0.0f ? -1.0f : 1.0f) * (24000.0f + 8000.0f * fm_tanhf((al - 24000.0f) * (1.0f / 8000.0f)));
            if (ar > 24000.0f)
                dr = (dr < 0.0f ? -1.0f : 1.0f) * (24000.0f + 8000.0f * fm_tanhf((ar - 24000.0f) * (1.0f / 8000.0f)));
            al = fm_maxf(fm_fabsf(dl), fm_fabsf(dr));
            if ((uint32_t)al > pk_out)
                pk_out = (uint32_t)al;
        }
        lr[2u * i] = (int32_t)(dl * 128.0f * master);
        lr[2u * i + 1u] = (int32_t)(dr * 128.0f * master);
    }
    {   /* a voice quiet: its genes off (track 1's: spawn timers again) */
        uint32_t t;
        for (j = 0; j < NGENE; j++) {
            uint32_t t2 = gene[j].voice & 3u;
            if (gene[j].on && (t2 ? vx[t2].env_st == ENV_IDLE : env_st == ENV_IDLE))
                gene[j].on = 0;
        }
        if (env_st == ENV_IDLE)
            spawn_t[0] = spawn_t[1] = spawn_t[2] = spawn_t[3] = 0.0f;
        for (t = 1; t < NTRACK; t++)
            if (vx[t].env_st == ENV_IDLE)
                vx[t].env = 0.0f;
    }
    sounding = env_st != ENV_IDLE;
    in_peak = pk_in;
    out_peak = pk_out;
    out_fade = out_g;
    loop_len = lp_len;
    loop_pos = lp_pos;
    loop_nev = lev_n;
    loop_note = lp_note;
    env_now = env;
    env_stage = env_st;
    loop_wait = lp_wait;
    loop_cycles = lp_cyc_n;
    renders = renders + 1u;
}
