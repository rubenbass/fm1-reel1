/* SPDX-License-Identifier: MPL-2.0 */
/* REEL-1's sound, shared by the UI (app.c, in the unity build) and the DSP (dsp/engine.c, its own unit at -O2).
 * The UI writes the settings and the requests below; the audio interrupt (eng_render) reads them and writes the
 * state the screen shows. One writer for each field. */
#pragma once
#include <stdint.h>

#ifndef REEL_N                           /* (phone mode's WebAssembly build: its own, minutes long) */
#define REEL_N 120000u                   /* the reel's samples: 2.7 s at 44.1 kHz, 5.4 s at 22.05, 10.9 s at 11.025 */
#endif
#define NSPLICE 32u
#define NSTEP 16u
#define E_FS 44100.0f

enum { RATE_44, RATE_22, RATE_11, NRATE };                    /* a splice's sample rate: 44.1 / 22.05 / 11.025 kHz */
enum { LFO_SINE, LFO_TRI, LFO_SAW, LFO_RAMP, LFO_SQUARE, LFO_SH, NLFO_SHAPE };
/* what the LFOs and the mod envelopes move (each two routes: a target, a depth -100 .. 100) */
enum { TGT_OFF, TGT_SPEED, TGT_PITCH, TGT_SIZE, TGT_SLIDE, TGT_MORPH, TGT_LEVEL, TGT_PAN, TGT_DELAY, TGT_REPEATS,
       TGT_DMIX, TGT_HALO, TGT_COLOR, TGT_RSIZE, TGT_RMIX, TGT_AGATE, TGT_LFO1, TGT_LFO2, TGT_LFO3, TGT_LFO4,
       TGT_EQLO, TGT_EQHI,               /* (EQ LOW, HIGH: the four low bands, the four high, +-12 dB) */
       TGT_LEN1, TGT_LEN2, TGT_LEN3, TGT_LEN4,   /* each track's LENGTH: up to +-8 steps */
       TGT_STEP,                         /* track t's step s: TGT_STEP + t x NSTEP + s, its splice moved over the reel's */
       TGT_FINE = TGT_STEP + 4 * 16,     /* GLOBAL's FINE: a full depth's +-100 cents (after the steps: saved routes keep
                                          * their targets) */
       NTGT };
#define NLFO 4u
#define NMENV 2u
#define NMACRO 4u
#define NSYNC 10u                        /* an LFO synced: its RATE a length, 8 bars .. 1/32 */
typedef struct {
    uint8_t rate, shape, sync, retrig;   /* RATE 0 .. 100 (synced: NSYNC lengths); LFO_*; at the BPM; again at a note */
    uint8_t tgt[2];                      /* TGT_* */
    int8_t dep[2];                       /* -100 .. 100 */
} lfo_t;
typedef struct {
    uint8_t att, dec, rsv[2];            /* a note's (or a step's) attack, then decay, 0 .. 100 (as the envelope's) */
    uint8_t tgt[2];
    int8_t dep[2];
} menv_t;
typedef struct {
    uint8_t page, k, rt, on;             /* a MACRO knob: the page's K (and its route), on */
} macro_t;

enum { ARP_UP, ARP_DOWN, ARP_UPDN, ARP_RAND, ARP_ORDER, ARP_REC, NARP };   /* ARP_REC: the notes recorded (G.arp_seq) */
enum { SC_CHROM, SC_MAJOR, SC_MINOR, SC_DORIAN, SC_PHRYG, SC_LYDIAN, SC_MIXO, SC_HMINOR, SC_PMAJ, SC_PMIN, SC_BLUES,
       NSCALE };                         /* the arpeggiator's notes quantized to a scale (SC_CHROM: as played) */
#define NARPSEQ 16u
enum { LK_ATT, LK_DEC, LK_SUS, LK_REL, LK_SPEED, LK_SIZE, LK_PITCH, NLOCK = 8 };
/* a lock's value: ATT .. REL and SIZE 0 .. 100 as the splice's; SPEED the speed + 100 (0 .. 200); PITCH semitones + 24
 * (0 .. 48) */
#define LOCK_SPEED0 100
#define LOCK_PITCH0 24
uint8_t lock_hi(uint32_t idx);           /* a lock's greatest value */
#define LOCK_NONE 0xFFu
/* the tracks: four playheads at once. Track 1 is the sequence (and the keys, the ARP, the loop); tracks 2..4 each a
 * sequence of their own, or one splice held (HOLD); each with a drift against the BPM (Reich's phasing) */
#define NTRACK 4u
#define NEQ 8u                           /* the graphic EQ: 63 Hz .. 8 kHz, an octave apart */
#define EQ_MAX 24                        /* +-12 dB, 0.5 dB a step */
enum { TM_HOLD, TM_SEQ, NTMODE };        /* (track 1: G.seq_on) */
enum { PM_TAPE, PM_GRAIN, NPMODE };      /* a track's pitch: TAPE (its speed too, as a tape), GRAIN (its speed its own:
                                          * the time kept, the pitch by grains) */
enum { PA_TRACKS, PA_TAPE, PA_GRAIN, NPALL };   /* the pitch, globally: each track's own, all TAPE, all GRAIN */
#define DRIFT_MAX 500                    /* -5.00 .. 5.00 % (0.01 %) */
typedef struct {
    uint8_t mode, on, level, pmode;      /* TM_*; playing; 0 .. 100; PM_*: its pitch as tape, or grains */
    int8_t pan, tune;                    /* -100 .. 100; TUNE: its pitch moved, -24 .. 24 semitones */
    int16_t drift;                       /* -DRIFT_MAX .. DRIFT_MAX: SEQ its clock, HOLD its speed (0.01 %) */
} thead_t;
typedef struct {                         /* tracks 2..4's sequences (track 1's: G.seq, G.seq_len, G.seq_adv, G.lock) */
    uint8_t len, adv, rsv[2];
    int8_t seq[NSTEP];
    uint8_t lock[NSTEP][NLOCK];
} track_t;
#define OCT_MIN (-4)
#define OCT_MAX 4
enum { DIV_4, DIV_8, DIV_8T, DIV_16, DIV_16T, DIV_32, NDIV };
enum { ADV_END, ADV_16, ADV_8, ADV_4, ADV_2, ADV_BAR, ADV_2BAR, NADV };   /* a step's length: the splice once, or the clock */
enum { CH_OFF, CH_MAJ, CH_MIN, CH_7, CH_MAJ7, CH_MIN7, CH_SUS2, CH_SUS4, CH_5, CH_DIM, CH_ADD9, NCHORD };   /* a key's chord */
enum { RM_NEW, RM_SOS, RM_SOSEND, NRMODE };   /* REC: a new splice; sound on sound from the cursor, round and
                                              * round, or to the splice's end and stop */
enum { FRZ_OFF, FRZ_ON, FRZ_ONLY, NFRZ };    /* FRZ_ON: the reverb held under the live sound; FRZ_ONLY: alone */
enum { SRC_IN, SRC_REVERB, SRC_OUT, NSRC };  /* REC: the USB input, the reverb (frozen, say), the whole output */         /* REC: a new splice at the reel's end, or sound on sound into the current one */
enum { REC_OFF, REC_NEW, REC_SOS };      /* recording: what it is doing */

typedef struct {                         /* a splice's own settings */
    int8_t speed;                        /* -100 .. 100: speed x 50 (50 = as recorded; negative: backwards) */
    uint8_t size, slide, morph;          /* 0 .. 100 */
    uint8_t att, dec, sus, rel;          /* the envelope: 0 .. 100 */
} sp_par_t;

typedef struct {
    uint32_t start;                      /* in the reel */
    uint8_t rate;                        /* RATE_*: as it was recorded */
    uint8_t rsv[3];
    sp_par_t p;
} splice_t;

typedef struct {                         /* the global settings (SAVE keeps them) */
    uint32_t magic;
    int8_t pitch, fine;                  /* semitones -24 .. 24, cents -100 .. 100 */
    uint8_t rate;                        /* RATE_*: the next recording's */
    uint8_t bpm;                         /* 40 .. 240 */
    uint8_t mon;                         /* the input to the output, 0 .. 100 */
    int8_t octave;                       /* the keys: OCT_MIN .. OCT_MAX */
    uint8_t level;                       /* the output, 0 .. 100 */
    uint8_t rmode;                       /* RM_*: what REC does */
    /* FX: the delay (after Make Noise's Mimeophone: zones of time, a rate within, skew between the sides,
     * repeats, colour and halo in the feedback, hold), then a reverb */
    uint8_t zone, drate, skew, repeats, color, halo, dmix, hold;
    uint8_t rsize, rdamp, rmix;
    int8_t gmorph;                       /* MORPH for every splice: added to each one's own, -100 .. 100 */
    /* the LFO */
    uint8_t tail;                        /* a new note: the sound before fades over 5 ms (0) .. rings out (100) */
    uint8_t loop_to;                     /* the note loop's tracks: bit t = track t + 1 (1 .. 15; 0, saved before: 1) */
    uint8_t pitch_all;                   /* PA_*: the tracks' pitch modes, or one for all */
    uint8_t grain;                       /* GRAIN's grains: 1 .. 100 (20 .. 320 ms, 80 at 50; 0, saved before: 50) */
    /* the arpeggiator */
    uint8_t arp_on, arp_div, arp_pat, arp_oct, arp_gate;
    uint8_t chord, inv, spread;          /* the keys' chord (CH_*), its inversion 0 .. 3, open voicing 0 / 1 */
    /* the sequencer (organize): a splice per step, -1 a rest */
    uint8_t seq_on, seq_len, seq_adv;
    uint8_t sos;                         /* sound on sound: the input's share, 0 (the reel kept) .. 100 (replaced) */
    int8_t seq[NSTEP];
    /* the arpeggiator's scale, and the notes recorded for its REC pattern (semitones from C4, as played) */
    uint8_t scale, root, arp_n, keys_to;   /* ..; KEYS TO: the tracks the keys' pitch moves (bit t: track t + 1;
                                            * 0, saved before: track 1) */
    int8_t arp_seq[NARPSEQ];
    uint8_t rfreeze;                     /* FRZ_*: the reverb held as it is, nothing more in */
    uint8_t loop_send;                   /* the note loop: LSEND_NOTES plays its notes, LSEND_PITCH the sequence's pitch */
    uint8_t loop_sync;                   /* the note loop in whole patterns of the running sequence */
    uint8_t rec_src;                     /* SRC_*: what REC records (a new splice, or sound on sound) */
    /* the sequence's steps' own values over their splice's (LOCK_NONE: the splice's): LK_ATT .. LK_REL now; room for
     * SPEED, SIZE, the pitch */
    uint8_t lock[NSTEP][NLOCK];
    lfo_t lfo[NLFO];
    menv_t menv[NMENV];
    macro_t macro[NMACRO];
    uint8_t fkey[NMACRO][2];             /* MACRO's top four keys: a function each (its page, FN_*; 0 none) */
    thead_t th[NTRACK];                  /* the tracks' heads (track 1's mode: seq_on) */
    track_t trk[NTRACK - 1u];            /* tracks 2..4 */
    int8_t eq[NEQ];                      /* the graphic EQ's bands: -24 .. 24 (0.5 dB), 0 flat */
    macro_t macro2[NMACRO];              /* MACRO 2's knobs (PRESET on MACRO) */
    uint8_t mod_off;                     /* each modulator off (its settings kept): bit i LFO i + 1, bit 4 + i MOD ENV i + 1 */
    uint8_t mod_all_off;                 /* GLO's MOD: every modulation off */
    int8_t mod_amt;                      /* GLO's MOD DEPTH: every route's depth x (100 + mod_amt) %, -100 .. 100 */
    uint8_t rsv6;
    int8_t lfo_off[NLFO];                /* each LFO's OFFSET -100 .. 100: its wave moved, still -1 .. 1 ((wave + o) / (1 + |o|):
                                          * 100 runs 0 .. 1, never through 0; 0 as it was) */
    /* GLOBAL's MIDI page (0 everywhere: off, as before it; saved before it: 0). USB and the TRS jack (in only); no
     * Bluetooth in REEL-1 (ble = false: the reel has the pool) */
    uint8_t mi_usb, mi_trs;              /* CLOCK IN: from each port, on / off */
    int8_t mi_div;                       /* CLOCK IN: its tempo x 1/4, 1/2, 1, 2, 4 (-2 .. 2) */
    uint8_t mi_trk;                      /* FOLLOW: the tracks that follow the clock (0 all, else bit t: track t + 1) */
    uint8_t mi_noss, mi_norst;           /* FOLLOW: Start / Stop run PLAY; Start sends them to step 1 (0: on) */
    uint8_t mo_usb;                      /* CLOCK OUT: to USB, on / off */
    int8_t mo_div;                       /* CLOCK OUT: its tempo x 1/4 .. 4 (-2 .. 2) */
    uint8_t mo_noss;                     /* CLOCK OUT: Start / Stop sent (0: on) */
    uint8_t ni_usb, ni_trs;              /* NOTES IN: from each port, on / off */
    uint8_t ni_ch;                       /* NOTES IN: 0 any channel, else 1 .. 16 */
    uint8_t no_usb;                      /* NOTES OUT: to USB, on / off */
    uint8_t no_ch;                       /* NOTES OUT: channel 1 .. 16 (0 .. 15) */
    uint8_t no_what;                     /* NOTES OUT: NO_BOTH the keys and track 1's sequence, NO_KEYS, NO_SEQ */
    uint8_t rsv7;
} glob_t;
enum { NO_BOTH, NO_KEYS, NO_SEQ, NNO };

/* the settings: the UI writes, the engine reads */
extern volatile glob_t G;
extern volatile splice_t splice[NSPLICE];
extern volatile uint32_t nsplice;        /* splices on the reel (at least 1) */
extern volatile uint32_t cur;            /* the splice selected (PRESET), or the step's while the sequence plays */
extern volatile uint32_t held;           /* keys held: bit k = key k */
extern volatile uint8_t held_order[32], held_n;   /* the held keys in the order pressed (ARP ORDER) */
extern volatile int32_t note;            /* the last key: semitones from C (with the octave) */
extern volatile uint32_t note_seq;       /* bumped at each key press: the engine retriggers */
extern volatile uint8_t latched;         /* PLAY: the reel plays on its own */
extern volatile uint8_t key_splices;     /* the keys choose splices (HOME): held gates, but no key is a pitch */
extern volatile uint8_t arp_recording;   /* the ARP's notes being recorded: the keys play plain meanwhile */
extern volatile uint32_t scrub_at;       /* REEL's PRESET: the cursor in the reel, heard while scrub_on */
extern volatile uint8_t scrub_on, scrub_rate;
extern volatile uint8_t fade_to;
/* the note loop (SEQ again): the keys played, recorded free in time, played round */
enum { LS_EMPTY, LS_REC, LS_PLAY, LS_DUB };
enum { LC_NONE, LC_REC, LC_CLEAR };
enum { LSEND_NOTES, LSEND_PITCH, NLSEND };
extern volatile uint8_t loop_cmd;        /* the UI: LC_REC (empty: record; recording: the loop's end; playing: dub
                                          * on / off), LC_CLEAR; the engine clears it */
extern volatile uint8_t loop_run;        /* the UI: the loop plays (1) or is still (0) */
extern volatile uint8_t loop_st;         /* the engine: LS_* */
extern volatile uint32_t loop_len, loop_pos, loop_nev;   /* frames; the place; the notes in it */
extern volatile int32_t loop_note;       /* the loop's note last played */
extern volatile uint8_t loop_wait;       /* SYNC: 1 the recording starts, 2 it ends, at the sequence's next start */
extern volatile uint32_t loop_cycles;    /* SYNC: the patterns the loop is long */
extern volatile int32_t play_note;       /* the note sounding (semitones), for the screen and the checks */
extern volatile int32_t trk_step[NTRACK];   /* each track's step playing (-1 none) */
extern volatile float trk_pos[NTRACK];   /* each track's place in its splice, 0 .. 1 (HOLD; the screen) */
extern volatile uint8_t trk_sync;        /* the UI: every track from its start (SYNC ALL); the engine clears it */
extern volatile uint8_t trk_nudge;
extern volatile uint8_t trk_reset;       /* the UI: these tracks (bit t: track t + 1) from their first step; the
                                          * engine clears it (MIDI's RESET) */       /* the UI: a track (1..4) a step on (NUDGE); the engine clears it */
/* a track's sequence: its steps, length, advance, the steps' own values (track 0: G.seq ...) */
volatile int8_t *trk_seq(uint32_t t);
volatile uint8_t (*trk_lock(uint32_t t))[NLOCK];
volatile uint8_t *trk_len(uint32_t t);
volatile uint8_t *trk_adv(uint32_t t);         /* the output: 1 heard, 0 faded out (over a second, either way) */
extern volatile uint8_t recording;       /* REC: REC_* (REC_SOS: into the current splice, from the play position) */

/* the engine's state: the engine writes, the UI reads */
extern int16_t reel[REEL_N];
extern volatile uint32_t reel_len;
extern volatile uint32_t playhead;       /* the newest gene's place in the reel */
extern volatile uint32_t in_peak, out_peak, renders, in_blocks;
extern volatile int32_t seq_step;        /* the step playing, -1 none */
extern volatile uint8_t sounding;        /* the envelope is open */
extern volatile float lfo_out;           /* -1 .. 1, for the screen */
extern volatile float lfo_phase[NLFO];   /* the LFOs' phases, 0 .. 1; the envelopes' levels, 0 .. 1 (the screen) */
extern volatile float menv_now[NMENV], env_now;
extern volatile uint8_t env_stage, menv_stage[NMENV];   /* their stages (the screen: 0 idle, 1 attack, 2 decay, 3
                                                         * release; a mod envelope: 0 .. 2) */
extern volatile float mod_now[NTGT];     /* each target's modulation now, -2 .. 2 (the checks) */
extern volatile float out_fade;          /* the output's fade now, 0 .. 1 */

float rate_hz(uint32_t r);
uint32_t eng_chord(int32_t *t);
uint32_t eng_genes_peak(void);
uint32_t eng_len_now(uint32_t t);        /* track t's LENGTH as modulated now (the checks, the screen) */          /* the most genes at once since the last ask (the checks) */
int eng_loop_ev(uint32_t i, uint32_t *t, int32_t *note, uint32_t *on);   /* the note loop's event i (0: none): its
                                                                           * frame, its note, on or off */          /* the keys' chord now: its tones (semitones), lowest first, 1 .. 4 */
extern volatile int32_t arp_at;
extern volatile int32_t keys_pitch;      /* the keys' pitch now (a key, the ARP; with OCT): what KEYS TO sends */          /* the ARP's place in its notes (the screen) */
extern volatile uint8_t gene_cap;
extern volatile float clk_ratio;         /* MIDI clock in: the followers' tempo over the BPM's (0: none, the BPM) */
extern volatile uint8_t clk_trk;         /* the tracks that follow it (bit t: track t + 1) */
extern volatile float clk_beats;         /* beats the followers went since the clock's Start (the app's lock to it) */
extern volatile float trk_gain[NTRACK];  /* each track's gain over its LEVEL, 0 .. 1 (COPY's fade), smoothed in the engine */
extern volatile uint32_t rec_cursor;     /* RECORD's, SPLICE's CURSOR: where sound on sound starts (samples into the
                                          * splice) */        /* genes at most at once (the UI lowers it while the CPU is above 95 %) */
int32_t scale_q(int32_t semis);          /* a note to the nearest of G.scale's (from G.root), lower on a tie */
float gene_len(uint32_t L, uint32_t size);
void eng_init(void);
void eng_usb_in(const int32_t *lr);      /* before eng_render: this block's input, or 0 */
void eng_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void eng_panic(void);
void eng_genes_off(void);
uint32_t eng_loop_export(void *dst, uint32_t max);   /* the note loop, to keep: its bytes (0: none, or no room) */
void eng_loop_empty(void);               /* the loop cleared now (phone mode: the main loop, the engine idle) */
int eng_loop_import(const void *src, uint32_t n);
void eng_loop_splice_gone(uint32_t d);   /* splice d deleted: the loop's notes on the splices after it move down */    /* (the boot) 0 = taken: the loop there, still (loop_run 0) */                /* (the main loop, with the engine quiet: a cleared reel) */
