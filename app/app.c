/* SPDX-License-Identifier: MPL-2.0 */
/* REEL-1's panel and screen. Part of the unity build (base/device/unity.c, base/host/plat_host.c), after the
 * platform: gfx.c and announce.c are in scope. The sound is dsp/engine.c (engine.h).
 *
 * v3's panel, one rule for each control:
 *   the section buttons (HOME ENV LFO FX GLO ARP SEQ) a section each: at the page last used there; again: REEL
 *   PRESET   the pages within the section
 *   SELECT   within the page: the splice (HOME's pages, ENVELOPE) or the step (SEQUENCE, STEP, STEP ENV)
 *   K1..K4   the page's values
 *   ALGO     the page's functions, one after another; EDIT does the one shown (a delete or a clear: EDIT again);
 *            a page with one function: ALGO turned does it (a reset or a clear: turned again)
 *   PLAY play / stop; REC record (RECORD's MODE and SOURCE); SAVE the settings and the loop (held: the reel too);
 *   OCT- / OCT+ the keys' octave
 * The sections and their pages:
 *   HOME  REEL     SPEED SIZE SLIDE MORPH         | KEYS, CUT, JOIN
 *         SPLICE   START END                      | CUT, JOIN, DELETE
 *         RECORD   MODE SOURCE SOS RATE           | REVERT, CLEAR REEL
 *   ENV   ENVELOPE ATTACK DECAY SUSTAIN RELEASE   | RESET          (the splice's)
 *         STEP ENV ATTACK DECAY SUSTAIN RELEASE   | CLEAR STEP     (the sequence step's own: SELECT the step)
 *   LFO   LFO      RATE DEPTH SHAPE TARGET
 *   FX    REVERB   SIZE DAMP MIX MORPH            | FREEZE, FREEZE ONLY
 *         DELAY    ZONE RATE REPEATS MIX          | HOLD
 *         TONE     SKEW COLOR HALO
 *   GLO   GLOBAL   PITCH FINE LEVEL MON           (and the room left, the CPU, the battery; PITCH glides)
 *         VOICE    TAIL                           (a new note: the sound before fades over it, or rings out)
 *   ARP   ARP      DIV PATTERN OCTAVES GATE       | ARP, REC NOTES, CLEAR NOTES
 *         CHORD    CHORD INVERT SPREAD
 *         SCALE    SCALE ROOT
 *   SEQ   SEQUENCE SPLICE LENGTH ADVANCE BPM      | SEQ, CLEAR STEP
 *         STEP     SPEED SIZE PITCH               | CLEAR STEP     (the step's own, over its splice's)
 *         LOOP     SEND SYNC                      | REC LOOP, LOOP, CLEAR LOOP
 * The keys: on HOME's pages the splices (KEYS: or the pitch); on SEQUENCE the step's splice; elsewhere the pitch. */
#include "fastmath.h"
#include "phstate.h"
#include <stddef.h>

#define WAVE_W 232u                      /* the reel on the screen: columns */
#define SET_MAGIC 0x364C4552u            /* "REL6" */
/* the reel in flash (SAVE held): a header sector, then the samples; the header written last, so a save cut short
 * (the power gone) leaves none, and the boot finds no reel rather than half of one */
#define REEL_FL 0x97000u
#define REEL_FL_DATA 0x98000u
#define REEL_FL_END 0xDC000u             /* (the panel's store object) */
#define REEL_MAGIC 0x4C454552u           /* "REEL" */
_Static_assert(REEL_FL_DATA + 2u * REEL_N <= REEL_FL_END, "the reel fits below the panel's store");
_Static_assert(REEL_FL >= PLAT_DATA_LO && REEL_FL_END <= PLAT_DATA_HI, "the reel is in the data area");
typedef struct {
    uint32_t magic, len, nsplice, cur;
    splice_t sp[NSPLICE];
    uint32_t sum, crc;                   /* the samples' sum, the header's CRC (up to crc) */
} reel_hdr_t;

/* ---------------------------------------------------------------- pages --- */
enum { PG_REEL, PG_SPLICE, PG_REC, PG_ENV, PG_STEPENV, PG_MENV1, PG_MENV2, PG_LFO1, PG_LFO2, PG_LFO3, PG_LFO4,
       PG_REVERB, PG_DELAY, PG_TONE, PG_EQ, PG_GLO, PG_VOICE, PG_ARP, PG_CHORD, PG_SCALE, PG_TRACKS, PG_SEQ, PG_STEP, PG_LOOP,
       PG_MACRO, PG_MIXER, PG_EQB, PG_MACRO2, PG_PITCH, PG_TUNE, PG_MOD, PG_COPY, PG_MIDI, NPAGE };   /* (TONE, VOICE, EQB: no page of their own any more: DELAY's
                                                    * second knobs, GLOBAL's ALGO, the EQ's third; kept for MACRO) */
enum { F_NUM, F_PCT, F_SPEED, F_SEMI, F_CENT, F_ENUM, F_TIME, F_HZ, F_ONOFF, F_STEP, F_SPLICE, F_SKEW, F_DTIME, F_TONE,
       F_POS, F_LRATE, F_TAIL, F_DRIFT, F_DB, F_GRAIN, F_MODAMT, F_TGT, F_ENUMO };   /* (ENUMO: names[v - lo]) */
enum { W_G, W_SP, W_UI };                /* where a value lives: the globals, the current splice, the screen's own */
enum { SEL_NONE, SEL_SPLICE, SEL_STEP, SEL_ROUTE, SEL_BROWSE, SEL_TRACK, SEL_MODSRC };   /* what SELECT moves through on a page (the
                                                                 * route: K3, K4's; BROWSE: every value, MACRO's) */
/* the functions ALGO shows and EDIT does */
enum { FN_NONE, FN_KEYS, FN_CUT, FN_JOIN, FN_DELETE, FN_REVERT, FN_CLEARREEL, FN_ENVRESET, FN_HOLD, FN_FREEZE,
       FN_FRZONLY, FN_ARP, FN_ARPREC, FN_ARPCLR, FN_SEQ, FN_STEPCLR, FN_LOOPREC, FN_LOOPRUN, FN_LOOPCLR, FN_LSYNC,
       FN_LRETRIG, FN_MCLEAR, FN_TRKON, FN_SYNC, FN_NUDGE, FN_TRKCLR, FN_EQFLAT, FN_MREVERT, FN_K3, FN_MODON, FN_MODALL, FN_COPY, FN_MODSRC, FN_MRESET, NFN };
#define NPFN 4u                          /* functions a page has at most */

typedef struct {
    const char *name;
    uint8_t where;
    uint16_t off;
    int16_t lo, hi;
    uint8_t fmt;
    const char *const *names;
    uint8_t rt;                          /* routed: off + the page's route x rt (SELECT: an LFO's, a mod envelope's
                                          * route; the EQ's bank of four) */
    uint8_t tk;                          /* a track's (W_UI): the track TRACKS chose (or a MACRO knob's) */
} prm_t;
typedef struct {
    const char *name;
    uint8_t sec;                         /* its section (SECTIONS) */
    uint8_t sel;                         /* SEL_*: what SELECT moves through */
    prm_t k[4];
    uint8_t fn[NPFN];                    /* FN_*: what ALGO goes through (FN_NONE: no more) */
} page_t;
typedef struct {
    uint8_t button, n, pg[5];            /* B_*; its pages, in PRESET's order */
} section_t;
enum { SEC_HOME, SEC_ENV, SEC_LFO, SEC_FX, SEC_GLO, SEC_ARP, SEC_SEQ, SEC_MACRO, NSEC };
static const section_t SECTIONS[NSEC] = {
    {B_HOME, 3, {PG_REEL, PG_SPLICE, PG_REC}}, {B_ENV, 4, {PG_ENV, PG_STEPENV, PG_MENV1, PG_MENV2}},
    {B_LFO, 4, {PG_LFO1, PG_LFO2, PG_LFO3, PG_LFO4}}, {B_FX, 3, {PG_REVERB, PG_DELAY, PG_EQ}},
    {B_GLO, 3, {PG_GLO, PG_MOD, PG_MIDI}}, {B_ARP, 3, {PG_ARP, PG_CHORD, PG_SCALE}},
    {B_SEQ, 5, {PG_TRACKS, PG_SEQ, PG_STEP, PG_LOOP, PG_COPY}}, {B_SEL, 2, {PG_MACRO, PG_MACRO2}}};

static const char *const SHAPE[NLFO_SHAPE] = {"SINE", "TRI", "SAW", "RAMP", "SQUARE", "S&H"};
static const char *const TARGET[TGT_LEN1] = {   /* (and after them: tgt_text) */"OFF", "SPEED", "PITCH", "SIZE", "SLIDE", "MORPH", "LEVEL", "PAN",
                                         "DLY TIME", "REPEATS", "DLY MIX", "HALO", "COLOR", "REV SIZE", "REV MIX",
                                         "ARP GATE", "LFO1 RATE", "LFO2 RATE", "LFO3 RATE", "LFO4 RATE", "EQ LOW",
                                         "EQ HIGH"};
static const char *const LTO[16] = {"1", "1", "2", "1 2", "3", "1 3", "2 3", "1 2 3", "4", "1 4", "2 4", "1 2 4",
                                    "3 4", "1 3 4", "2 3 4", "ALL"};   /* LOOP's TO: its tracks (bit t: track t + 1) */
static const char *const SYNCN[NSYNC] = {"8 BAR", "4 BAR", "2 BAR", "1 BAR", "1/2", "1/4", "1/8", "1/8T", "1/16",
                                         "1/32"};
static const char *const ZONE[4] = {"MICRO", "SHORT", "MEDIUM", "LONG"};
static const char *const RATE[NRATE] = {"44.1K", "22K", "11K"};
static const char *const DIV[NDIV] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
static const char *const PATTERN[NARP] = {"UP", "DOWN", "UP-DN", "RAND", "ORDER", "REC"};
static const char *const SCALE[NSCALE] = {"CHROM", "MAJOR", "MINOR", "DORIAN", "PHRYG", "LYDIAN", "MIXO", "HARM",
                                          "PENT", "PENT M", "BLUES"};
static const char *const NOTE[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const ADV[NADV] = {"END", "1/16", "1/8", "1/4", "1/2", "BAR", "2 BAR"};
static const char *const CHORD[NCHORD] = {"OFF", "MAJ", "MIN", "7", "MAJ7", "MIN7", "SUS2", "SUS4", "5", "DIM", "ADD9"};
static const char *const RMODE[NRMODE] = {"NEW", "SOS", "SOS>END"};
static const char *const LSEND[NLSEND] = {"NOTES", "PITCH"};
static const char *const TMODE[NTMODE] = {"HOLD", "SEQ"};
static const char *const EQN[NEQ] = {"63", "125", "250", "500", "1K", "2K", "4K", "8K"};   /* the EQ's bands (Hz) */
static const char *const SOURCE[NSRC] = {"INPUT", "REVERB", "OUTPUT"};
static const char *const PMODE[NPMODE] = {"TAPE", "GRAIN"};
static const char *const CPTRK[5] = {"TRACK 1", "TRACK 2", "TRACK 3", "TRACK 4", "ALL"};   /* COPY's FROM, TO */
enum { CP_STEPS = 1, CP_LOCKS = 2, CP_SET = 4 };   /* COPY's WHAT: a set of these (1 .. 7) */
static const char *const CPMODE[2] = {"NOW", "FADE 3S"};   /* COPY's MODE: at once, or the target out, copied, in */
static const char *const CPWHAT[8] = {"-", "STEPS", "LOCKS", "STEPS+LOCKS", "SETTINGS", "STEPS+SET", "LOCKS+SET", "ALL"};
static const char *const CPWHAT_K[8] = {"-", "STEPS", "LOCKS", "ST+LK", "SET", "ST+SET", "LK+SET", "ALL"};   /* (on its
                                                                                       * knob: short; by the arrow: in full) */
static const char *const PALL[NPALL] = {"TRACKS", "ALL TAPE", "ALL GRAIN"};
/* MIDI: a clock's tempo x (-2 .. 2), the tracks that follow it (0: all), on as 0, the channels, what goes out */
static const char *const MDIV[5] = {"1/4", "1/2", "1X", "2X", "4X"};
static const char *const MTRK[15] = {"ALL", "1", "2", "1 2", "3", "1 3", "2 3", "1 2 3", "4", "1 4", "2 4", "1 2 4",
                                     "3 4", "1 3 4", "2 3 4"};
static const char *const ONINV[2] = {"ON", "OFF"};
static const char *const MCH[17] = {"ALL", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14",
                                    "15", "16"};
static const char *const NOWHAT[NNO] = {"BOTH", "KEYS", "SEQ"};

#define GP(f) W_G, (uint16_t)offsetof(glob_t, f)
#define SP(f) W_SP, (uint16_t)offsetof(sp_par_t, f)
#define GL(i, f) W_G, (uint16_t)(offsetof(glob_t, lfo) + (i) * sizeof(lfo_t) + offsetof(lfo_t, f))
#define GM(i, f) W_G, (uint16_t)(offsetof(glob_t, menv) + (i) * sizeof(menv_t) + offsetof(menv_t, f))
#define LFO_PAGE(nm, i)                                                                                        \
    {nm, SEC_LFO, SEL_ROUTE,                                                                                   \
     {{"RATE", GL(i, rate), 0, 100, F_LRATE, 0}, {"SHAPE", GL(i, shape), 0, NLFO_SHAPE - 1, F_ENUM, SHAPE},     \
      {"TARGET", GL(i, tgt), 0, NTGT - 1, F_TGT, 0, 1}, {"DEPTH", GL(i, dep), -100, 100, F_SEMI, 0, 1}}, \
     {FN_LSYNC, FN_LRETRIG, FN_MODON}}
#define MENV_PAGE(nm, i)                                                                                       \
    {nm, SEC_ENV, SEL_ROUTE,                                                                                   \
     {{"ATTACK", GM(i, att), 0, 100, F_TIME, 0}, {"DECAY", GM(i, dec), 0, 100, F_TIME, 0},                     \
      {"TARGET", GM(i, tgt), 0, NTGT - 1, F_TGT, 0, 1}, {"DEPTH", GM(i, dep), -100, 100, F_SEMI, 0, 1}}, \
     {FN_MODON, FN_NONE, FN_NONE}}
#define NONE {0, 0, 0, 0, 0, 0, 0}
#define UI_SEQSP 1u                      /* (W_UI: the step's splice) */
#define UI_START 10u                     /* (W_UI: the splice's start, its end: SPLICE's own handling) */
#define UI_END 11u
#define UI_LOCK 12u                      /* (W_UI: a step's own value: lock_idx) */
#define UI_TMODE 13u                     /* (W_UI: the track's MODE, DRIFT, LEVEL, PAN, LENGTH, ADVANCE) */
#define UI_TDRIFT 14u
#define UI_TLEVEL 15u
#define UI_TPAN 16u
#define UI_TLEN 17u
#define UI_TADV 18u
#define UI_EQLO 19u                      /* (W_UI: the EQ's four low bands, the four high, together) */
#define UI_EQHI 20u
#define UI_LOOPRUN 21u
#define UI_TPMODE 22u
#define UI_CURSOR 23u
#define UI_TTUNE 24u                     /* (W_UI: the track's TUNE, semitones) */
#define UI_CPFROM 25u                    /* (W_UI: COPY's FROM, TO, WHAT: the screen's own) */
#define UI_CPTO 26u
#define UI_CPWHAT 27u
#define UI_CPMODE 28u
#define UI_MDEP 29u                      /* (W_UI: MOD's route chosen: its DEPTH; its LFO's OFFSET; its source on/off) */
#define UI_MOFF 30u
#define UI_MON 31u                    /* (W_UI: RECORD's, SPLICE's CURSOR: rec_cursor) */                    /* (W_UI: the track's PITCH, TAPE or GRAIN) */                   /* (W_UI: the note loop playing, LOOP's K4) */
static const page_t PAGES[NPAGE] = {
    {"REEL", SEC_HOME, SEL_SPLICE,
     {{"SPEED", SP(speed), -100, 100, F_SPEED, 0}, {"SIZE", SP(size), 0, 100, F_NUM, 0},
      {"SLIDE", SP(slide), 0, 100, F_NUM, 0}, {"MORPH", SP(morph), 0, 100, F_NUM, 0}},
     {FN_KEYS, FN_CUT, FN_JOIN}},
    {"SPLICE", SEC_HOME, SEL_SPLICE,
     {{"START", W_UI, UI_START, 0, 0, F_POS, 0}, {"END", W_UI, UI_END, 0, 0, F_POS, 0}, NONE,
      {"CURSOR", W_UI, UI_CURSOR, 0, 0, F_POS, 0}},
     {FN_CUT, FN_JOIN, FN_DELETE}},
    {"RECORD", SEC_HOME, SEL_SPLICE,
     {{"MODE", GP(rmode), 0, NRMODE - 1, F_ENUM, RMODE}, {"SOURCE", GP(rec_src), 0, NSRC - 1, F_ENUM, SOURCE},
      {"SOS", GP(sos), 0, 100, F_PCT, 0}, {"CURSOR", W_UI, UI_CURSOR, 0, 0, F_POS, 0}},
     {FN_REVERT, FN_CLEARREEL, FN_NONE}},
    {"ENVELOPE", SEC_ENV, SEL_SPLICE,
     {{"ATTACK", SP(att), 0, 100, F_TIME, 0}, {"DECAY", SP(dec), 0, 100, F_TIME, 0},
      {"SUSTAIN", SP(sus), 0, 100, F_PCT, 0}, {"RELEASE", SP(rel), 0, 100, F_TIME, 0}},
     {FN_ENVRESET, FN_NONE, FN_NONE}},
    {"STEP ENV", SEC_ENV, SEL_STEP,
     {{"ATTACK", W_UI, UI_LOCK, 0, 0, F_TIME, 0}, {"DECAY", W_UI, UI_LOCK, 0, 0, F_TIME, 0},
      {"SUSTAIN", W_UI, UI_LOCK, 0, 0, F_PCT, 0}, {"RELEASE", W_UI, UI_LOCK, 0, 0, F_TIME, 0}},
     {FN_STEPCLR, FN_NONE, FN_NONE}},
    MENV_PAGE("MOD ENV 1", 0),
    MENV_PAGE("MOD ENV 2", 1),
    LFO_PAGE("LFO 1", 0),
    LFO_PAGE("LFO 2", 1),
    LFO_PAGE("LFO 3", 2),
    LFO_PAGE("LFO 4", 3),
    {"REVERB", SEC_FX, SEL_NONE,
     {{"SIZE", GP(rsize), 0, 100, F_PCT, 0}, {"DAMP", GP(rdamp), 0, 100, F_PCT, 0},
      {"MIX", GP(rmix), 0, 100, F_PCT, 0}, {"MORPH", GP(gmorph), -100, 100, F_SEMI, 0}},
     {FN_FREEZE, FN_FRZONLY, FN_NONE}},
    {"DELAY", SEC_FX, SEL_ROUTE,         /* (SELECT: the knobs on the time, or on the tone: TONE's) */
     {{"ZONE", GP(zone), 0, 3, F_ENUM, ZONE}, {"RATE", GP(drate), 0, 100, F_DTIME, 0},
      {"REPEATS", GP(repeats), 0, 100, F_PCT, 0}, {"MIX", GP(dmix), 0, 100, F_PCT, 0}},
     {FN_HOLD, FN_NONE, FN_NONE}},
    {"DELAY", SEC_FX, SEL_NONE,          /* (DELAY's second knobs: SKEW, COLOR, HALO) */
     {{"SKEW", GP(skew), 0, 100, F_SKEW, 0}, {"COLOR", GP(color), 0, 100, F_TONE, 0},
      {"HALO", GP(halo), 0, 100, F_PCT, 0}, {"HOLD", GP(hold), 0, 1, F_ONOFF, 0}},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"EQ", SEC_FX, SEL_ROUTE,            /* the graphic EQ at the end: four bands at a time (SELECT: the other four) */
     {{"63", GP(eq[0]), -EQ_MAX, EQ_MAX, F_DB, 0, 4}, {"125", GP(eq[1]), -EQ_MAX, EQ_MAX, F_DB, 0, 4},
      {"250", GP(eq[2]), -EQ_MAX, EQ_MAX, F_DB, 0, 4}, {"500", GP(eq[3]), -EQ_MAX, EQ_MAX, F_DB, 0, 4}},
     {FN_EQFLAT, FN_NONE, FN_NONE}},
    {"GLOBAL", SEC_GLO, SEL_ROUTE,       /* (MIXER, GLOBAL, PITCH in one: SELECT's rows; its own the second) */
     {{"PITCH", GP(pitch), -24, 24, F_SEMI, 0}, {"FINE", GP(fine), -100, 100, F_CENT, 0},
      {"LEVEL", GP(level), 0, 100, F_PCT, 0}, {"MON", GP(mon), 0, 100, F_PCT, 0}},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"GLOBAL", SEC_GLO, SEL_NONE,        /* (GLOBAL's ALGO: how a new note meets the one before) */
     {{"TAIL", GP(tail), 0, 100, F_TAIL, 0}, NONE, NONE, NONE},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"ARP", SEC_ARP, SEL_NONE,
     {{"DIV", GP(arp_div), 0, NDIV - 1, F_ENUM, DIV}, {"PATTERN", GP(arp_pat), 0, NARP - 1, F_ENUM, PATTERN},
      {"OCTAVES", GP(arp_oct), 1, 4, F_NUM, 0}, {"GATE", GP(arp_gate), 5, 100, F_PCT, 0}},
     {FN_ARP, FN_ARPREC, FN_ARPCLR}},
    {"CHORD", SEC_ARP, SEL_NONE,
     {{"CHORD", GP(chord), 0, NCHORD - 1, F_ENUM, CHORD}, {"INVERT", GP(inv), 0, 3, F_NUM, 0},
      {"SPREAD", GP(spread), 0, 1, F_ONOFF, 0}, NONE},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"SCALE", SEC_ARP, SEL_NONE,
     {{"SCALE", GP(scale), 0, NSCALE - 1, F_ENUM, SCALE}, {"ROOT", GP(root), 0, 11, F_ENUM, NOTE}, NONE, NONE},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"TRACKS", SEC_SEQ, SEL_TRACK,        /* four playheads: SELECT the track the SEQ pages edit */
     {{"MODE", W_UI, UI_TMODE, 0, NTMODE - 1, F_ENUM, TMODE, 0, 1},
      {"DRIFT", W_UI, UI_TDRIFT, -DRIFT_MAX, DRIFT_MAX, F_DRIFT, 0, 0, 1},
      {"PITCH", W_UI, UI_TPMODE, 0, NPMODE - 1, F_ENUM, PMODE, 0, 1}, {"PAN", W_UI, UI_TPAN, -100, 100, F_SEMI, 0, 0, 1}},
     {FN_TRKON, FN_SYNC, FN_NUDGE, FN_K3}},
    {"SEQUENCE", SEC_SEQ, SEL_STEP,
     {{"SPLICE", W_UI, UI_SEQSP, -1, NSPLICE - 1, F_SPLICE, 0}, {"LENGTH", W_UI, UI_TLEN, 1, NSTEP, F_NUM, 0},
      {"ADVANCE", W_UI, UI_TADV, 0, NADV - 1, F_ENUM, ADV}, {"BPM", GP(bpm), 40, 240, F_NUM, 0}},
     {FN_SEQ, FN_STEPCLR, FN_TRKCLR}},
    {"STEP", SEC_SEQ, SEL_STEP,
     {{"SPEED", W_UI, UI_LOCK, 0, 0, F_SPEED, 0}, {"SIZE", W_UI, UI_LOCK, 0, 0, F_NUM, 0},
      {"PITCH", W_UI, UI_LOCK, 0, 0, F_SEMI, 0}, NONE},
     {FN_STEPCLR, FN_NONE, FN_NONE}},
    {"LOOP", SEC_SEQ, SEL_NONE,
     {{"SEND", GP(loop_send), 0, NLSEND - 1, F_ENUM, LSEND}, {"SYNC", GP(loop_sync), 0, 1, F_ONOFF, 0},
      {"TO", GP(loop_to), 1, 15, F_ENUM, LTO}, {"LOOP", W_UI, UI_LOOPRUN, 0, 1, F_ONOFF, 0}},
     {FN_LOOPREC, FN_LOOPCLR, FN_NONE}},
    {"MACRO", SEC_MACRO, SEL_BROWSE,     /* (its knobs: the values put on them: SELECT finds one, a knob takes it) */
     {NONE, NONE, NONE, NONE},
     {FN_MCLEAR, FN_MREVERT, FN_NONE}},
    {"MIXER", SEC_GLO, SEL_NONE,         /* the four tracks' levels */
     {{"TRACK 1", GP(th[0].level), 0, 100, F_PCT, 0}, {"TRACK 2", GP(th[1].level), 0, 100, F_PCT, 0},
      {"TRACK 3", GP(th[2].level), 0, 100, F_PCT, 0}, {"TRACK 4", GP(th[3].level), 0, 100, F_PCT, 0}},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"EQ", SEC_FX, SEL_NONE,             /* (the EQ's third: its low four, its high four, each moved together) */
     {{"LOW", W_UI, UI_EQLO, -EQ_MAX, EQ_MAX, F_DB, 0}, {"HIGH", W_UI, UI_EQHI, -EQ_MAX, EQ_MAX, F_DB, 0}, NONE, NONE},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"MACRO 2", SEC_MACRO, SEL_BROWSE,   /* four more knobs */
     {NONE, NONE, NONE, NONE},
     {FN_MCLEAR, FN_MREVERT, FN_NONE}},
    {"PITCH", SEC_GLO, SEL_NONE,         /* the tracks' pitch: as a tape (the speed with it), or by grains (the time kept) */
     {{"MODE", GP(pitch_all), 0, NPALL - 1, F_ENUM, PALL}, {"GRAIN", GP(grain), 1, 100, F_GRAIN, 0},
      {"REC RATE", GP(rate), 0, NRATE - 1, F_ENUM, RATE}, {"KEYS TO", GP(keys_to), 1, 15, F_ENUM, LTO}},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"TRACKS", SEC_SEQ, SEL_TRACK,       /* (TRACKS' K3 when ALGO's K3 says TUNE; kept for MACRO) */
     {{"TUNE", W_UI, UI_TTUNE, -24, 24, F_SEMI, 0, 0, 1}, NONE, NONE, NONE},
     {FN_NONE, FN_NONE, FN_NONE}},
    {"MOD", SEC_GLO, SEL_MODSRC,         /* every modulation: SELECT a route; its DEPTH, its LFO's OFFSET, its source on or
                                          * off (as its own page's); every route's depth scaled; ALGO: all off */
     {{"DEPTH", W_UI, UI_MDEP, -100, 100, F_SEMI, 0}, {"OFFSET", W_UI, UI_MOFF, -100, 100, F_SEMI, 0},
      {"ON/OFF", W_UI, UI_MON, 0, 1, F_ONOFF, 0}, {"ALL", GP(mod_amt), -100, 100, F_MODAMT, 0}},
     {FN_MODALL, FN_NONE, FN_NONE}},
    {"COPY", SEC_SEQ, SEL_NONE,          /* a track's steps, their own values, its settings onto another (or all others) */
     {{"FROM", W_UI, UI_CPFROM, 0, 3, F_ENUM, CPTRK}, {"TO", W_UI, UI_CPTO, 0, 4, F_ENUM, CPTRK},
      {"WHAT", W_UI, UI_CPWHAT, 1, 7, F_ENUM, CPWHAT_K}, {"MODE", W_UI, UI_CPMODE, 0, 1, F_ENUM, CPMODE}},
     {FN_COPY, FN_NONE, FN_NONE}},
    {"MIDI", SEC_GLO, SEL_ROUTE,         /* where MIDI comes from and goes: SELECT's five parts (MIDI_K), RESET */
     {{"USB", GP(mi_usb), 0, 1, F_ONOFF, 0}, {"TRS", GP(mi_trs), 0, 1, F_ONOFF, 0},
      {"DIV", GP(mi_div), -2, 2, F_ENUMO, MDIV}, NONE},
     {FN_MRESET, FN_NONE, FN_NONE}},
};
#define NMIDI 5u                         /* MIDI's parts: CLOCK IN, FOLLOW, CLOCK OUT, NOTES IN, NOTES OUT */
static const prm_t MIDI_K[NMIDI][4] = {
    {{"USB", GP(mi_usb), 0, 1, F_ONOFF, 0}, {"TRS", GP(mi_trs), 0, 1, F_ONOFF, 0},
     {"DIV", GP(mi_div), -2, 2, F_ENUMO, MDIV}, NONE},
    {{"TRACKS", GP(mi_trk), 0, 14, F_ENUM, MTRK}, {"START", GP(mi_noss), 0, 1, F_ENUM, ONINV},
     {"RESET", GP(mi_norst), 0, 1, F_ENUM, ONINV}, NONE},
    {{"USB", GP(mo_usb), 0, 1, F_ONOFF, 0}, {"DIV", GP(mo_div), -2, 2, F_ENUMO, MDIV},
     {"START", GP(mo_noss), 0, 1, F_ENUM, ONINV}, NONE},
    {{"USB", GP(ni_usb), 0, 1, F_ONOFF, 0}, {"TRS", GP(ni_trs), 0, 1, F_ONOFF, 0},
     {"CHANNEL", GP(ni_ch), 0, 16, F_ENUM, MCH}, NONE},
    {{"USB", GP(no_usb), 0, 1, F_ONOFF, 0}, {"CHANNEL", GP(no_ch), 0, 15, F_ENUM, MCH + 1},
     {"SEND", GP(no_what), 0, NNO - 1, F_ENUM, NOWHAT}, NONE}};
static const char *const MPART[NMIDI][2] = {{"CLOCK", "IN"}, {"FOLLOW", ""}, {"CLOCK", "OUT"}, {"NOTES", "IN"},
                                            {"NOTES", "OUT"}};
#define PAGES_SEC(pg) (PAGES[pg].sec)
static uint32_t sec_pos(uint32_t pg)     /* a page's place in its section (PRESET) */
{
    const section_t *sc = &SECTIONS[PAGES_SEC(pg)];
    uint32_t i;
    for (i = 0; i < sc->n; i++)
        if (sc->pg[i] == pg)
            return i;
    return 0;
}

static int fn_asks(uint32_t f)
{
    return f == FN_DELETE || f == FN_REVERT || f == FN_CLEARREEL || f == FN_LOOPCLR || f == FN_ENVRESET ||
           f == FN_STEPCLR || f == FN_MCLEAR || f == FN_TRKCLR || f == FN_EQFLAT || f == FN_COPY;
}

/* ------------------------------------------------------------------- UI --- */
static struct {
    uint8_t page;
    uint8_t step;                        /* the sequence's step being edited */
    char msg[2][24];
    uint32_t msg_until;
    uint32_t keys, btn;
    int32_t shown;                       /* the splice shown on HOME's pages and ENVELOPE: whose settings the knobs show and
                                          * edit. SELECT moves it, a splice chosen to play (a key, the phone, a new one,
                                          * CUT, JOIN, DELETE) sets it; the sequence and the loop never move it */
    uint32_t save_t;                     /* SAVE went down (0: not held, or its hold already acted) */
    uint32_t saving;                     /* the reel to save (or load) once the sound has faded out: since (ms) */
    uint8_t save_job;                    /* (1: the reel saved) */
    uint32_t rv_t;                       /* REVERT: the crossfade's start (ms), 0 none */
    uint8_t del_sp;                      /* the splice to delete, once the sound has faded */
    uint8_t ask_fn;                      /* a function asked about (EDIT again does it): FN_*, 0 none */
    uint32_t ask_t;                      /* when (ms) */
    uint8_t ask_sp;                      /* the splice it was asked about */
    uint8_t sec_last[NSEC];              /* each section's page last up */
    uint32_t algo_t;                     /* ALGO last turned (ms): a one-function page acts once a turn */
    uint32_t anim_t;                     /* SAVE's little scene: since (ms), 0 none */
    uint8_t edit_used;                   /* EDIT held went with OCT (undo, redo): its function not done */
    uint8_t track;                       /* TRACKS: the track the SEQ pages edit (0: track 1) */
    int8_t tk_force;                     /* (a MACRO knob's track, -1 none) */
    uint8_t route[NPAGE];                /* each page's route (SELECT: an LFO's, a mod envelope's K3, K4) */
    int8_t rt_force;                     /* (a MACRO knob's route, -1 none) */
    uint8_t mb_on;                       /* MACRO: SELECT finding a value for a knob */
    uint16_t mb_idx;                     /* the one found (mb_get) */
    uint32_t mb_t;                       /* SELECT last turned (ms): 10 s, the finding over */
    uint8_t fn_sel[NPAGE];               /* each page's function shown (ALGO) */
    float rv_a;                          /* how far it has gone, 0 .. 1 */
    uint32_t last_in;                    /* the last key, button or knob (ms): a minute later, the screensaver */
    uint8_t saver;                       /* the screensaver is up */
    int32_t key_oct;                     /* REEL: the octave of the splice's key played last */
    uint32_t scrub_t;                    /* the last turn (ms): heard 300 ms after it */
    uint32_t enc_t;                      /* the turn before (ms): fast turns go further */
    uint32_t mix_t;                      /* GLOBAL's MIXER row: a track's level last turned (ms): the faders large meanwhile */
    uint8_t keys_pitch;                  /* HOME's pages: the keys play the splice's pitch (KEYS), not the splices */
    uint8_t k3_tune;                     /* TRACKS' K3: TUNE (semitones), else PITCH (TAPE / GRAIN) */
    uint8_t msrc, mr;                    /* GLO's MOD: the route SELECT chose: its source (0 .. 3 LFO 1 .. 4, 4 .. 5 MOD ENV
                                          * 1 .. 2), its route (0, 1) */
    uint8_t cp_from, cp_to, cp_what;     /* COPY: from track (0..3), to track (0..3; 4 every other), CP_* */
    uint8_t cp_fade, cp_done;            /* COPY's MODE: FADE 3S; (a fade's copy made) */
    uint32_t cp_t;                       /* a fading copy: since (ms), 0 none */
    uint8_t dummy;
    int32_t key;                         /* the key played last (-1 none) */
    uint8_t peak[WAVE_W];
    uint32_t peaks_to;
    uint32_t meter_in, meter_out, frame_in, frame_out;
    uint8_t set_dirty, redraw;
    uint32_t cpu_until, cpu_v, cpu_w;    /* the CPU at 90 % or more: shown (red, at the bottom) until; its highest in
                                          * the window since cpu_w (2 s each) */
    uint32_t lit_keys, mid_keys;         /* the keys' LEDs, as last set */
} ui = {.key = -1, .cp_to = 1, .cp_what = CP_STEPS | CP_LOCKS};

static uint32_t prm_page(const prm_t *p)   /* the page a value is on (they all live in PAGES) */
{
    uint32_t pg = (uint32_t)(((const char *)p - (const char *)PAGES) / (long)sizeof(page_t));
    return pg < NPAGE ? pg : 0u;
}
static uint32_t shown_sp(void);
static volatile uint8_t *prm_ptr(const prm_t *p)
{
    uint32_t off = p->off;
    if (p->rt)                           /* routed: the page's route (or a MACRO knob's) */
        off += (ui.rt_force >= 0 ? (uint32_t)ui.rt_force : ui.route[prm_page(p)] & 1u) * p->rt;
    if (p->where == W_SP)                /* (the splice shown: SELECT's, else the playing) */
        return (volatile uint8_t *)&splice[shown_sp()].p + off;
    if (p->where == W_UI) {
        uint32_t t = (p->tk && ui.tk_force >= 0 ? (uint32_t)ui.tk_force : ui.track) % NTRACK;
        switch (p->off) {
        case UI_SEQSP: return (volatile uint8_t *)&trk_seq(t)[ui.step < NSTEP ? ui.step : 0u];
        case UI_TMODE: return t ? &G.th[t].mode : &G.seq_on;   /* (track 1's: SEQ on or off) */
        case UI_TLEVEL: return &G.th[t].level;
        case UI_TPMODE: return &G.th[t].pmode;
        case UI_TTUNE: return (volatile uint8_t *)&G.th[t].tune;
        case UI_CPFROM: return &ui.cp_from;
        case UI_CPTO: return &ui.cp_to;
        case UI_CPWHAT: return &ui.cp_what;
        case UI_CPMODE: return &ui.cp_fade;
        case UI_TPAN: return (volatile uint8_t *)&G.th[t].pan;
        case UI_TLEN: return trk_len(t);
        case UI_TADV: return trk_adv(t);
        case UI_MDEP:                    /* (MOD: the route chosen's depth) */
            if (ui.msrc < NLFO)
                return (volatile uint8_t *)&G.lfo[ui.msrc].dep[ui.mr & 1u];
            return (volatile uint8_t *)&G.menv[(ui.msrc - NLFO) % NMENV].dep[ui.mr & 1u];
        case UI_MOFF: return ui.msrc < NLFO ? (volatile uint8_t *)&G.lfo_off[ui.msrc] : &ui.dummy;
        default: return &ui.dummy;
        }
    }
    return (volatile uint8_t *)&G + off;
}
static int32_t prm_get(const prm_t *p)
{
    if (p->where == W_UI && p->off == UI_MON)   /* (MOD: the route chosen's source on) */
        return !(G.mod_off >> ui.msrc & 1u);
    if (p->where == W_UI && p->off == UI_LOOPRUN)
        return loop_run;
    if (p->where == W_UI && (p->off == UI_EQLO || p->off == UI_EQHI)) {   /* (four bands: their mean) */
        uint32_t b = p->off == UI_EQLO ? 0u : 4u, q;
        int32_t m = 0;
        for (q = 0; q < 4u; q++)
            m += G.eq[b + q];
        return m >= 0 ? (m + 2) / 4 : -((2 - m) / 4);
    }
    if (p->where == W_UI && p->off == UI_TDRIFT)   /* (a track's DRIFT: two bytes) */
        return G.th[(p->tk && ui.tk_force >= 0 ? (uint32_t)ui.tk_force : ui.track) % NTRACK].drift;
    uint8_t v = *prm_ptr(p);
    return p->lo < 0 ? (int32_t)(int8_t)v : (int32_t)v;
}
static void prm_set(const prm_t *p, int32_t v)
{
    if (p->where == W_UI && p->off == UI_MON) {
        G.mod_off = (uint8_t)(v > 0 ? G.mod_off & ~(1u << ui.msrc) : G.mod_off | 1u << ui.msrc);
        return;
    }
    if (p->where == W_UI && p->off == UI_LOOPRUN) {
        loop_run = (uint8_t)(v > 0);
        return;
    }
    if (p->where == W_UI && (p->off == UI_EQLO || p->off == UI_EQHI)) {   /* (four bands: all moved as much) */
        uint32_t b = p->off == UI_EQLO ? 0u : 4u, q;
        int32_t d = clamp(v, -EQ_MAX, EQ_MAX) - prm_get(p);
        for (q = 0; q < 4u; q++)
            G.eq[b + q] = (int8_t)clamp(G.eq[b + q] + d, -EQ_MAX, EQ_MAX);
        return;
    }
    if (p->where == W_UI && p->off == UI_TDRIFT) {
        G.th[(p->tk && ui.tk_force >= 0 ? (uint32_t)ui.tk_force : ui.track) % NTRACK].drift =
            (int16_t)clamp(v, -DRIFT_MAX, DRIFT_MAX);
        return;
    }
    int32_t hi = p->hi;
    if (p->fmt == F_SPLICE)              /* a step's splice: one on the reel, or a rest */
        hi = (int32_t)nsplice - 1;
    *prm_ptr(p) = (uint8_t)clamp(v, p->lo, hi);
}

/* ----------------------------------------------------------------- text --- */
static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}
static void int_text(int32_t v, char *b)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}
static void signed_text(int32_t v, char *b)   /* +3, -3, 0 */
{
    b[0] = 0;
    if (v > 0)
        text_cat(b, "+");
    int_text(v, b + (v > 0));
}
static void fixed_text(uint32_t hundredths, char *b)   /* 1.25 */
{
    char d[4];
    int_text((int32_t)(hundredths / 100u), b);
    d[0] = '.';
    d[1] = (char)('0' + hundredths % 100u / 10u);
    d[2] = (char)('0' + hundredths % 10u);
    d[3] = 0;
    text_cat(b, d);
}
static void ms_text(float ms, char *b)  /* 12ms, 1.25s */
{
    if (ms < 1000.0f) {
        int_text((int32_t)(ms + 0.5f), b);
        text_cat(b, "ms");
    } else {
        fixed_text((uint32_t)(ms * 0.1f + 0.5f), b);
        text_cat(b, "s");
    }
}
static void secs_text(uint32_t samples, float hz, char *b)   /* 1.2s */
{
    uint32_t ds = (uint32_t)((float)samples * 10.0f / hz + 0.5f);
    char d[4];
    int_text((int32_t)(ds / 10u), b);
    d[0] = '.';
    d[1] = (char)('0' + ds % 10u);
    d[2] = 's';
    d[3] = 0;
    text_cat(b, d);
}

static void pos_text(uint32_t at, uint32_t rate, char *b)   /* a place in the reel, as time from its start (each
                                                             * splice's samples at its own rate) */
{
    float ms = 0.0f;
    uint32_t i, n = nsplice;
    (void)rate;
    for (i = 0; i < n; i++) {
        uint32_t a = splice[i].start, z = i + 1u < n ? splice[i + 1u].start : reel_len;
        float hz = rate_hz(splice[i].rate);
        if (i == 0u && a > 0u)           /* (before the first: its rate) */
            ms += (float)(at < a ? at : a) * 1000.0f / hz;
        if (at <= a)
            break;
        ms += (float)((at < z ? at : z) - a) * 1000.0f / hz;
        if (at <= z)
            break;
    }
    ms_text(ms, b);
}

static void int_text(int32_t v, char *b);
static void text_cat(char *d, const char *s);
static void tgt_text(uint32_t v, char *b)   /* a modulation target's name: "PITCH", "T2 LEN" (its LENGTH), "T2S5" (its
                                             * step 5's splice): short, a knob's column wide */
{
    char n[8];
    b[0] = 0;
    if (v < TGT_LEN1) {
        text_cat(b, TARGET[v]);
    } else if (v < TGT_STEP) {
        n[0] = 'T', n[1] = (char)('1' + v - TGT_LEN1), n[2] = 0;
        text_cat(b, n);
        text_cat(b, " LEN");
    } else if (v == TGT_FINE) {
        text_cat(b, "FINE");
    } else if (v < TGT_FINE) {
        n[0] = 'T', n[1] = (char)('1' + (v - TGT_STEP) / NSTEP), n[2] = 'S', n[3] = 0;
        text_cat(b, n);
        int_text((int32_t)((v - TGT_STEP) % NSTEP) + 1, n);
        text_cat(b, n);
    }
}
/* the targets as TARGET offers them: FINE right after PITCH (it is numbered after the steps, so the routes saved
 * before it keep theirs) */
static uint32_t tgt_pos(uint32_t v) { return v <= TGT_PITCH ? v : v == TGT_FINE ? TGT_PITCH + 1u : v + 1u; }
static uint32_t tgt_at(uint32_t q) { return q <= TGT_PITCH ? q : q == TGT_PITCH + 1u ? TGT_FINE : q - 1u; }
static int tgt_ok(uint32_t v)            /* a target to offer: every one but the steps a track does not play (past its
                                          * LENGTH; a HOLD track: but its first; track 1 held: none) */
{
    uint32_t t, st;
    if (v < TGT_STEP || v == TGT_FINE)
        return 1;
    if (v >= NTGT)
        return 0;
    t = (v - TGT_STEP) / NSTEP, st = (v - TGT_STEP) % NSTEP;
    if (t ? G.th[t].mode == TM_SEQ : G.seq_on)
        return st < *trk_len(t);
    return t && st == 0u;
}
static void val_text(const prm_t *p, int32_t v, char *b);
static uint32_t shown_sp(void)           /* the splice whose settings are shown and edited (none yet, or gone: cur's) */
{
    if (ui.shown < 0 || (uint32_t)ui.shown >= nsplice)
        ui.shown = (int32_t)(cur < nsplice ? cur : 0u);
    return (uint32_t)ui.shown;
}
static void shown_touch(uint32_t now)    /* (SELECT, a knob there: the splice shown, as it is) */
{
    (void)now;
    (void)shown_sp();
}
static void prm_text(const prm_t *p, char *b)
{
    if (p->fmt == F_POS) {               /* SPLICE's START or END */
        uint32_t c = shown_sp(), s0 = splice[c].start,
                 s1 = c + 1u < nsplice ? splice[c + 1u].start : reel_len;
        pos_text(p->off == UI_START ? s0 : p->off == UI_CURSOR ? s0 + (rec_cursor < s1 - s0 ? rec_cursor : 0u) : s1,
                 splice[c].rate, b);
        return;
    }
    val_text(p, prm_get(p), b);
}
static void val_text(const prm_t *p, int32_t v, char *b)   /* a value as its page shows it */
{
    b[0] = 0;
    switch (p->fmt) {
    case F_PCT:
        int_text(v, b);
        text_cat(b, "%");
        break;
    case F_SPEED: {                      /* x1.00, -x0.50 */
        int32_t a = v < 0 ? -v * 2 : v * 2;
        if (v < 0)
            text_cat(b, "-");
        text_cat(b, "x");
        fixed_text((uint32_t)a, b + (v < 0) + 1);
        break;
    }
    case F_SEMI: signed_text(v, b); break;
    case F_CENT:
        signed_text(v, b);
        text_cat(b, "c");
        break;
    case F_ENUM: text_cat(b, p->names[v]); break;
    case F_ENUMO: text_cat(b, p->names[v - p->lo]); break;
    case F_TIME: ms_text(1.0f + 3999.0f * (float)v * (float)v * 1e-4f, b); break;
    case F_HZ: fixed_text((uint32_t)(2.0f * fm_exp2f((float)v * 0.1f) + 0.5f), b); text_cat(b, "Hz"); break;
    case F_LRATE: {                      /* an LFO's: Hz, or synced a length */
        uint32_t i = (p->off - (uint32_t)offsetof(glob_t, lfo)) / (uint32_t)sizeof(lfo_t);
        if (i < NLFO && G.lfo[i].sync) {
            uint32_t q = (uint32_t)v * NSYNC / 101u;
            text_cat(b, SYNCN[q < NSYNC ? q : NSYNC - 1u]);
        } else {
            fixed_text((uint32_t)(2.0f * fm_exp2f((float)v * 0.1f) + 0.5f), b);
            text_cat(b, "Hz");
        }
        break;
    }
    case F_ONOFF: text_cat(b, v ? "ON" : "OFF"); break;
    case F_DB: {                         /* +3.5dB (0.5 dB a step) */
        uint32_t a = (uint32_t)(v < 0 ? -v : v);
        if (v)
            text_cat(b, v < 0 ? "-" : "+");
        int_text((int32_t)(a / 2u), b + (v != 0));
        if (a & 1u)
            text_cat(b, ".5");
        text_cat(b, "dB");
        break;
    }
    case F_DRIFT: {                      /* +0.35% */
        uint32_t a = (uint32_t)(v < 0 ? -v : v);
        text_cat(b, v < 0 ? "-" : "+");
        fixed_text(a, b + 1);
        text_cat(b, "%");
        break;
    }
    case F_TGT: tgt_text((uint32_t)v, b); break;
    case F_MODAMT:                       /* GLO's MOD DEPTH: 0 .. 200 % */
        int_text(100 + v, b);
        text_cat(b, "%");
        break;
    case F_GRAIN:                        /* GRAIN's grains: 20 .. 320 ms */
        ms_text(80.0f * fm_exp2f(((float)v - 50.0f) * 0.04f), b);
        break;
    case F_TAIL:                         /* the sound before a new note: fading over, or ringing out */
        if (v >= 100)
            text_cat(b, "RING");
        else
            ms_text(5.0f * fm_exp2f((float)v * 0.1f), b);
        break;
    case F_STEP: int_text(v + 1, b); break;
    case F_SPLICE:
        if (v < 0)
            text_cat(b, "REST");
        else
            int_text(v + 1, b);
        break;
    case F_SKEW: signed_text(v - 50, b); break;
    case F_TONE:                         /* the colour: dark below the middle, thin above */
        if (v == 50)
            text_cat(b, "FLAT");
        else {
            text_cat(b, v < 50 ? "DARK " : "THIN ");
            int_text(v < 50 ? 50 - v : v - 50, b + 5);
        }
        break;
    case F_DTIME: {                      /* the delay's time, in its zone */
        static const float LO[4] = {5.0f, 50.0f, 250.0f, 800.0f}, HI[4] = {50.0f, 250.0f, 800.0f, 1250.0f};
        uint32_t z = G.zone < 4u ? G.zone : 3u;
        ms_text(LO[z] * fm_powf(HI[z] / LO[z], (float)v * 0.01f), b);
        break;
    }
    default: int_text(v, b); break;
    }
}

static void lock_text(uint32_t idx, uint8_t v, char *b)   /* a step's own value (LK_*), as its page shows it */
{
    b[0] = 0;
    if (idx == LK_ATT || idx == LK_DEC || idx == LK_REL) {
        ms_text(1.0f + 3999.0f * (float)v * (float)v * 1e-4f, b);
    } else if (idx == LK_SPEED) {        /* x1.00, -x0.50 */
        int32_t sv = (int32_t)v - LOCK_SPEED0, a = sv < 0 ? -sv * 2 : sv * 2;
        if (sv < 0)
            text_cat(b, "-");
        text_cat(b, "x");
        fixed_text((uint32_t)a, b + (sv < 0) + 1);
    } else if (idx == LK_PITCH) {
        signed_text((int32_t)v - LOCK_PITCH0, b);
    } else {
        int_text(v, b);
        if (idx == LK_SUS)
            text_cat(b, "%");
    }
}
static int32_t lock_idx(uint32_t page, uint32_t k)   /* the lock a page's K1..K4 edits, -1 none */
{
    if (page == PG_STEPENV)
        return (int32_t)(LK_ATT + k);
    if (page == PG_STEP && k < 3u)
        return (int32_t)(LK_SPEED + k);
    return -1;
}
static int32_t lock_base(uint32_t st, uint32_t idx)   /* the value a lock starts from: its splice's */
{
    volatile int8_t *sq = trk_seq(ui.track);
    int32_t sp = sq[st] >= 0 && (uint32_t)sq[st] < nsplice ? sq[st] : (int32_t)cur;
    volatile sp_par_t *p = &splice[sp].p;
    switch (idx) {
    case LK_ATT: return p->att;
    case LK_DEC: return p->dec;
    case LK_SUS: return p->sus;
    case LK_REL: return p->rel;
    case LK_SPEED: return p->speed + LOCK_SPEED0;
    case LK_SIZE: return p->size;
    default: return LOCK_PITCH0;
    }
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.redraw = 1;
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, " ");
            text_cat(t, ui.msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

static void say_splice(void)
{
    char t[16], n[8];
    int_text((int32_t)shown_sp() + 1, t);
    text_cat(t, "/");
    int_text((int32_t)nsplice, n);
    text_cat(t, n);
    app_say("SPLICE", t);
}

/* ------------------------------------------------------------ settings --- */
static void sp_defaults(volatile sp_par_t *p)
{
    p->speed = 50;
    p->size = 0;
    p->slide = 0;
    p->morph = 30;
    p->att = 0;
    p->dec = 50;
    p->sus = 100;
    p->rel = 10;
}

static void track_defaults(int heads, int seqs)   /* the tracks: 1 playing at full, 2..4 off, each a sequence of 1..4 */
{
    uint32_t t, k;
    for (t = 0; t < NTRACK && heads; t++) {
        G.th[t].mode = TM_SEQ;
        G.th[t].on = t == 0u;
        G.th[t].level = 100;
        G.th[t].pan = 0;
        G.th[t].drift = 0;
        G.th[t].pmode = PM_TAPE, G.th[t].tune = 0;
    }
    for (t = 0; t < NTRACK - 1u && seqs; t++) {
        G.trk[t].len = 4;
        G.trk[t].adv = ADV_8;
        for (k = 0; k < NSTEP; k++) {
            G.trk[t].seq[k] = (int8_t)(k < 4u ? k : 0u);
            for (uint32_t q = 0; q < NLOCK; q++)
                G.trk[t].lock[k][q] = LOCK_NONE;
        }
    }
}

static void glob_defaults(void)
{
    uint32_t i;
    G.magic = SET_MAGIC;
    G.pitch = 0;
    G.fine = 0;
    G.rate = RATE_44;
    G.bpm = 120;
    G.mon = 70;
    G.octave = 0;
    G.level = 80;
    G.tail = 0;
    track_defaults(1, 1);
    G.rmode = RM_NEW;
    G.sos = 50;
    G.gmorph = 0;
    G.chord = CH_OFF;
    G.inv = 0;
    G.spread = 0;
    G.scale = SC_CHROM;
    G.root = 0;
    G.arp_n = 0;
    for (i = 0; i < NARPSEQ; i++)
        G.arp_seq[i] = 0;
    for (i = 0; i < NSTEP * NLOCK; i++)
        (&G.lock[0][0])[i] = LOCK_NONE;
    G.zone = 2;
    G.drate = 50;
    G.skew = 50;
    G.repeats = 40;
    G.color = 50;
    G.halo = 0;
    G.dmix = 0;
    G.hold = 0;
    G.rsize = 60;
    G.rdamp = 40;
    G.rmix = 0;
    for (i = 0; i < NLFO; i++) {         /* the LFOs: still until routed */
        G.lfo[i].rate = (uint8_t)(30u + 10u * i);
        G.lfo[i].shape = LFO_SINE;
        G.lfo[i].sync = G.lfo[i].retrig = 0;
        G.lfo[i].tgt[0] = G.lfo[i].tgt[1] = TGT_OFF;
        G.lfo[i].dep[0] = G.lfo[i].dep[1] = 0;
    }
    for (i = 0; i < NMENV; i++) {
        G.menv[i].att = 0;
        G.menv[i].dec = 40;
        G.menv[i].rsv[0] = G.menv[i].rsv[1] = 0;
        G.menv[i].tgt[0] = G.menv[i].tgt[1] = TGT_OFF;
        G.menv[i].dep[0] = G.menv[i].dep[1] = 0;
    }
    {   /* MACRO: the reel's SPEED and SIZE, the reverb's and the delay's MIX */
        static const uint8_t MP[NMACRO][2] = {{PG_REEL, 0}, {PG_REEL, 1}, {PG_REVERB, 2}, {PG_DELAY, 3}};
        for (i = 0; i < NMACRO; i++) {
            G.fkey[i][0] = G.fkey[i][1] = 0;
            G.macro[i].page = MP[i][0];
            G.macro[i].k = MP[i][1];
            G.macro[i].rt = 0;
            G.macro[i].on = 1;
            G.macro2[i].page = G.macro2[i].k = G.macro2[i].rt = G.macro2[i].on = 0;
        }
    }
    G.loop_to = 1;
    G.pitch_all = PA_TRACKS;
    G.keys_to = 1;
    G.grain = 50;
    G.arp_on = 0;
    G.arp_div = DIV_16;
    G.arp_pat = ARP_UP;
    G.arp_oct = 1;
    G.arp_gate = 50;
    G.seq_on = 0;
    G.seq_len = 4;
    G.seq_adv = ADV_END;
    for (i = 0; i < NSTEP; i++)
        G.seq[i] = (int8_t)(i < 4u ? i : 0u);
}

static int mb_ok(uint32_t pg, uint32_t k);
static int macro_ok(const volatile macro_t *m)   /* a MACRO knob: none, or a value there is */
{
    return m->on <= 1u && (!m->on || (m->page < NPAGE && m->k < 4u && m->rt < NTRACK && mb_ok(m->page, m->k)));
}
static void macro_fix(void)              /* (a load) a macro on a knob that is not there any more: off, the rest kept */
{
    uint32_t k;
    for (k = 0; k < NMACRO; k++) {
        if (G.macro[k].on > 1u || !macro_ok(&G.macro[k]))
            G.macro[k].on = 0;
        if (G.macro2[k].on > 1u || !macro_ok(&G.macro2[k]))
            G.macro2[k].on = 0;
    }
}
static int glob_valid(void)              /* every value in its range (a load) */
{
    uint32_t p, k;
    for (k = 0; k < NTRACK; k++)         /* the tracks */
        if (G.th[k].mode >= NTMODE || G.th[k].on > 1u || G.th[k].pmode >= NPMODE || G.th[k].tune < -24 ||
            G.th[k].tune > 24 || G.th[k].level > 100u || G.th[k].pan < -100 ||
            G.th[k].pan > 100 || G.th[k].drift < -DRIFT_MAX || G.th[k].drift > DRIFT_MAX)
            return 0;
    for (k = 0; k < NTRACK - 1u; k++) {
        uint32_t q;
        if (G.trk[k].len < 1u || G.trk[k].len > NSTEP || G.trk[k].adv >= NADV)
            return 0;
        for (q = 0; q < NSTEP; q++)
            if (G.trk[k].seq[q] < -1 || G.trk[k].seq[q] >= (int8_t)NSPLICE)
                return 0;
        for (q = 0; q < NSTEP * NLOCK; q++)
            if ((&G.trk[k].lock[0][0])[q] != LOCK_NONE && (&G.trk[k].lock[0][0])[q] > lock_hi(q % NLOCK))
                return 0;
    }
    for (p = 0; p < NPAGE; p++)
        for (k = 0; k < 4u; k++) {
            const prm_t *q = &PAGES[p].k[k];
            int32_t v;
            if (!q->name || q->where != W_G)
                continue;
            v = prm_get(q);
            if (v < q->lo || v > q->hi)
                return 0;
        }
    for (k = 0; k < NSTEP; k++)
        if (G.seq[k] < -1 || G.seq[k] >= (int8_t)NSPLICE)
            return 0;
    if (G.seq_on > 1u || G.arp_on > 1u || G.hold > 1u || G.rfreeze >= NFRZ || G.mod_all_off > 1u)   /* (the
                                                                                         * functions' switches) */
        return 0;
    for (k = 0; k < NLFO; k++)           /* the LFOs, the mod envelopes, the macros */
        if (G.lfo[k].rate > 100u || G.lfo[k].shape >= NLFO_SHAPE || G.lfo[k].sync > 1u || G.lfo[k].retrig > 1u ||
            G.lfo[k].tgt[0] >= NTGT || G.lfo[k].tgt[1] >= NTGT || G.lfo[k].dep[0] < -100 || G.lfo[k].dep[1] < -100 ||
            G.lfo[k].dep[0] > 100 || G.lfo[k].dep[1] > 100)
            return 0;
    for (k = 0; k < NMENV; k++)
        if (G.menv[k].att > 100u || G.menv[k].dec > 100u || G.menv[k].tgt[0] >= NTGT || G.menv[k].tgt[1] >= NTGT ||
            G.menv[k].dep[0] < -100 || G.menv[k].dep[1] < -100 || G.menv[k].dep[0] > 100 || G.menv[k].dep[1] > 100)
            return 0;
    for (k = 0; k < NMACRO; k++)
        if (G.fkey[k][1] && (G.fkey[k][0] >= NPAGE || G.fkey[k][1] >= NFN))
            return 0;
    for (k = 0; k < NMACRO; k++)
        if (!macro_ok(&G.macro[k]) || !macro_ok(&G.macro2[k]))
            return 0;
    for (k = 0; k < NARPSEQ; k++)
        if (G.arp_seq[k] < -48 || G.arp_seq[k] > 48)
            return 0;
    for (k = 0; k < NSTEP * NLOCK; k++)
        if ((&G.lock[0][0])[k] != LOCK_NONE && (&G.lock[0][0])[k] > lock_hi(k % NLOCK))
            return 0;
    return G.octave >= OCT_MIN && G.octave <= OCT_MAX && G.arp_n <= NARPSEQ;
}

static int reel_load(void);
static int log_load(uint32_t type, void *dst, uint32_t max);
#define LOG_TAIL (sizeof(glob_t) - offsetof(glob_t, trk))   /* the settings' second record: the tracks' sequences on */
static void log_tidy(void);
static uint32_t lbuf[PLAT_STORE_MAX / 4u];   /* (the loop's bytes: kept, loaded) */
static void settings_reload(glob_t *sp)   /* the settings as saved (the boot; phone mode's end): sp, a buffer */
{
#define s (*sp)
    uint32_t i;
    int n;
    for (i = 0; i < sizeof s; i++)       /* (nothing left over: what a record does not hold reads as none) */
        ((uint8_t *)&s)[i] = 0;
    n = log_load(1u, &s, sizeof s);      /* the settings: the log's newest (or, once, the old store) */
    if (n < 0)
        n = plat_store_load(OBJ_SETTINGS, &s, sizeof s);
    if (n >= (int)offsetof(glob_t, fkey) && n <= (int)sizeof s && s.magic == SET_MAGIC) {   /* (a shorter one: the
                                                                                     * same, what came after none) */
        for (i = 0; i < sizeof s; i++)
            ((volatile uint8_t *)&G)[i] = i < (uint32_t)n ? ((const uint8_t *)&s)[i] : 0u;
        if (n < (int)(offsetof(glob_t, th) + sizeof G.th))   /* (saved before the tracks: theirs as at first) */
            track_defaults(1, 0);
        {   /* the tracks' sequences and what follows (the EQ): a record of their own (else as at first) */
            int m = log_load(3u, (void *)((uint8_t *)&s + offsetof(glob_t, trk)), LOG_TAIL);
            if (m >= (int)sizeof G.trk)
                for (i = offsetof(glob_t, trk); i < sizeof s; i++)
                    ((volatile uint8_t *)&G)[i] = ((const uint8_t *)&s)[i];
            else if (n < (int)sizeof s)
                track_defaults(0, 1);
        }
        if (!G.loop_to)                  /* (saved before LOOP's TO: track 1) */
            G.loop_to = 1;
        if (!G.grain)                    /* (saved before GRAIN: 80 ms) */
            G.grain = 50;
        if (!G.keys_to)                  /* (saved before KEYS TO: track 1) */
            G.keys_to = 1;
        macro_fix();
        if (!glob_valid())
            glob_defaults();
    } else {
        glob_defaults();
    }
#undef s
}
void app_init(void)
{
    glob_t s;
    uint32_t i;
    settings_reload(&s);
    for (i = 0; i < NSPLICE; i++)
        sp_defaults(&splice[i].p);
    splice[0].start = 0;
    splice[0].rate = G.rate;
    nsplice = 1;
    reel_load();                         /* the reel saved with SAVE held, if there is one */
    eng_init();
    {   /* the note loop kept with SAVE: there, still */
        int n = log_load(2u, lbuf, sizeof lbuf);
        if (n < 0)
            n = plat_store_load(OBJ_LOOP, lbuf, sizeof lbuf);
        if (n > 0)
            eng_loop_import(lbuf, (uint32_t)n);
    }
    log_tidy();                          /* (the log more than half full: erased now, while nothing plays yet) */
    for (i = 0; i < NSEC; i++)           /* each section at its first page */
        ui.sec_last[i] = SECTIONS[i].pg[0];
    ui.rt_force = -1;
    ui.tk_force = -1;
    ui.shown = (int32_t)cur;             /* (the splice shown: the one playing at the start) */
}

static int settings_save(void);

/* ------------------------------------------------------ the reel in flash --- */
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu, k;
    while (n--) {
        c ^= *p++;
        for (k = 0; k < 8u; k++)
            c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}
/* ------------------------------------------------------- the settings' log --- */
/* the settings and the note loop, saved without a gap in the sound: records written one after another into erased
 * flash (page programs: a fraction of a millisecond each, the sound plays on), the newest of each kind the one; an
 * erase (the sound stops ~50 ms a sector) only when the log is full, else at a start with it half full */
#define LOG_LO 0xD3000u
#define LOG_N 8u                         /* sectors */
#define LOG_HI (LOG_LO + LOG_N * 0x1000u)
#define LOG_MAGIC 0x31474C52u            /* "RLG1" */
_Static_assert(LOG_LO >= REEL_FL_DATA + 2u * REEL_N && LOG_HI <= REEL_FL_END, "the log: past the reel, before the panel");
typedef struct {
    uint32_t magic;
    uint16_t type, len;                  /* 1 the settings, 2 the loop; the bytes after the header */
    uint32_t seq, crc;                   /* (crc: the header's first 12 bytes, then the bytes) */
} lrec_t;
static uint32_t log_w, log_seq, log_at[4], log_crc_loop;
static uint8_t log_scanned, log_torn;
static uint32_t log_erases;              /* (the log erased since the start: the checks) */
static uint32_t log_crc(const lrec_t *h, const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu, k, i;
    for (i = 0; i < 12u + n; i++) {
        c ^= i < 12u ? ((const uint8_t *)h)[i] : p[i - 12u];
        for (k = 0; k < 8u; k++)
            c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}
static void log_scan(void)               /* where the log ends, its newest of each kind */
{
    uint32_t w = LOG_LO, best[4] = {0, 0, 0, 0};
    log_scanned = 1;
    log_at[1] = log_at[2] = log_at[3] = 0;
    while (w + sizeof(lrec_t) <= LOG_HI) {
        const uint8_t *q = plat_data(w);
        lrec_t h;
        uint32_t i;
        if (!q)
            break;
        for (i = 0; i < sizeof h; i++)
            ((uint8_t *)&h)[i] = q[i];
        if (h.magic == 0xFFFFFFFFu)      /* erased: the end */
            break;
        if (h.magic != LOG_MAGIC || h.type < 1u || h.type > 3u || w + sizeof h + h.len > LOG_HI ||
            h.crc != log_crc(&h, q + sizeof h, h.len)) {
            log_torn = 1;                /* (a save cut short: the log from here not used) */
            break;
        }
        if (h.seq >= best[h.type])
            best[h.type] = h.seq, log_at[h.type] = w;
        if (h.seq >= log_seq)
            log_seq = h.seq + 1u;
        w += (uint32_t)sizeof h + ((h.len + 15u) & ~15u);
    }
    log_w = w;
}
static int log_load(uint32_t type, void *dst, uint32_t max)   /* the newest: its bytes, -1 none */
{
    const uint8_t *q;
    lrec_t h;
    uint32_t i;
    if (!log_scanned)
        log_scan();
    if (!log_at[type] || !(q = plat_data(log_at[type])))
        return -1;
    for (i = 0; i < sizeof h; i++)
        ((uint8_t *)&h)[i] = q[i];
    if (h.len > max)
        return -1;
    for (i = 0; i < h.len; i++)
        ((uint8_t *)dst)[i] = q[sizeof h + i];
    if (type == 2u)
        log_crc_loop = h.crc;
    return (int)h.len;
}
static int log_append(uint32_t type, const void *src, uint32_t len)   /* 0 = written; -1 no room */
{
    static uint32_t rb[(PLAT_STORE_MAX + sizeof(lrec_t)) / 4u + 1u];
    lrec_t *h = (lrec_t *)rb;
    uint32_t i, need = (uint32_t)sizeof *h + ((len + 15u) & ~15u);
    if (!log_scanned)
        log_scan();
    if (log_torn || log_w + need > LOG_HI || len > PLAT_STORE_MAX)
        return -1;
    h->magic = LOG_MAGIC;
    h->type = (uint16_t)type;
    h->len = (uint16_t)len;
    h->seq = log_seq++;
    for (i = 0; i < len; i++)
        ((uint8_t *)(h + 1))[i] = ((const uint8_t *)src)[i];
    for (; i < ((len + 15u) & ~15u); i++)
        ((uint8_t *)(h + 1))[i] = 0xFFu;
    h->crc = log_crc(h, (const uint8_t *)(h + 1), len);
    if (plat_data_write(log_w, rb, need))
        return -1;
    log_at[type] = log_w;
    if (type == 2u)
        log_crc_loop = h->crc;
    log_w += need;
    return 0;
}
static uint32_t ph_own_loop(uint32_t *dst, uint32_t max);   /* (phone mode, linked: the FM-1's own loop, aside) */
static uint32_t loop_bytes(void)         /* the loop as kept (empty: 4 bytes of none); linked, the FM-1's own (the
                                          * engine holds the phone's: 3f) */
{
    uint32_t n = ph_own_loop(lbuf, sizeof lbuf);
    if (n == 0xFFFFFFFFu)
        n = loop_st == LS_PLAY || loop_st == LS_EMPTY ? eng_loop_export(lbuf, sizeof lbuf) : 0u;
    if (!n) {
        lbuf[0] = 0;
        n = 4u;
    }
    return n;
}
static int log_rewrite(void)             /* the log erased, the settings and the loop written again (the gap) */
{
    uint32_t i, n;
    log_erases++;
    for (i = 0; i < LOG_N; i++)
        if (plat_data_erase(LOG_LO + i * 0x1000u))
            return -1;
    log_w = LOG_LO;
    log_torn = 0;
    n = loop_bytes();
    if (log_append(1u, (const void *)&G, offsetof(glob_t, trk)) || log_append(2u, lbuf, n) ||
        log_append(3u, (const void *)&G.trk, LOG_TAIL))
        return -1;
    return 0;
}
static void log_tidy(void)               /* (the start) half full, or a save cut short: erased and written again */
{
    if (!log_scanned)
        log_scan();
    if (log_torn || log_w > LOG_LO + LOG_N * 0x800u)
        log_rewrite();
}
static int settings_save(void)           /* the settings, and the loop when it changed: no gap (but a full log's) */
{
    static glob_t s;
    uint32_t i, n;
    for (i = 0; i < sizeof s; i++)
        ((uint8_t *)&s)[i] = ((volatile const uint8_t *)&G)[i];
    if (log_append(1u, &s, offsetof(glob_t, trk)))   /* (the settings but the tracks' sequences) */
        return log_rewrite();
    {   /* the tracks' sequences and the EQ, when they changed */
        static uint32_t last_trk;
        lrec_t h;
        uint32_t c;
        h.magic = LOG_MAGIC, h.type = 3u, h.len = (uint16_t)LOG_TAIL, h.seq = 0, h.crc = 0;
        c = log_crc(&h, (const uint8_t *)&s + offsetof(glob_t, trk), LOG_TAIL);
        if (c != last_trk || !log_at[3]) {
            if (log_append(3u, (const uint8_t *)&s + offsetof(glob_t, trk), LOG_TAIL))
                return log_rewrite();
            last_trk = c;
        }
    }
    if (loop_st == LS_PLAY || loop_st == LS_EMPTY) {   /* (not mid-recording) */
        lrec_t h;
        n = loop_bytes();
        h.magic = LOG_MAGIC, h.type = 2u, h.len = (uint16_t)n, h.seq = 0, h.crc = 0;
        {   /* the same as kept: not again (the crc without the seq) */
            static uint32_t last;
            uint32_t c = log_crc(&h, (const uint8_t *)lbuf, n);
            if (c == last && log_at[2])
                return 0;
            if (log_append(2u, lbuf, n))
                return log_rewrite();
            last = c;
        }
    }
    return 0;
}

static uint32_t reel_sum(const int16_t *x, uint32_t n)
{
    uint32_t s = 0x9E3779B9u, i;
    for (i = 0; i < n; i++)
        s = (s << 5 | s >> 27) ^ (uint16_t)x[i];
    return s;
}

static int reel_load(void)               /* the boot: the reel saved, if whole; 0 = loaded */
{
    reel_hdr_t h;
    const uint8_t *p = plat_data(REEL_FL);
    const int16_t *d = (const int16_t *)plat_data(REEL_FL_DATA);
    uint32_t i;
    if (!p || !d)
        return -1;
    for (i = 0; i < sizeof h; i++)
        ((uint8_t *)&h)[i] = p[i];
    if (h.magic != REEL_MAGIC || h.crc != crc32((const uint8_t *)&h, offsetof(reel_hdr_t, crc)) || !h.len ||
        h.len > REEL_N || h.nsplice < 1u || h.nsplice > NSPLICE || h.cur >= h.nsplice || reel_sum(d, h.len) != h.sum)
        return -1;
    for (i = 0; i < h.nsplice; i++)      /* the splices in order, inside the reel, at a rate that exists */
        if (h.sp[i].start >= h.len || (i && h.sp[i].start <= h.sp[i - 1u].start) || h.sp[i].rate >= NRATE)
            return -1;
    for (i = 0; i < h.len; i++)
        reel[i] = d[i];
    for (i = 0; i < NSPLICE; i++)
        splice[i] = h.sp[i];
    nsplice = h.nsplice;
    cur = h.cur;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    reel_len = h.len;
    return 0;
}

static int reel_saved(void)              /* a whole reel in flash (SAVE held) */
{
    const reel_hdr_t *h = (const reel_hdr_t *)plat_data(REEL_FL);
    reel_hdr_t c;
    uint32_t i;
    if (!h)
        return 0;
    for (i = 0; i < sizeof c; i++)
        ((uint8_t *)&c)[i] = ((const uint8_t *)h)[i];
    return c.magic == REEL_MAGIC && c.crc == crc32((const uint8_t *)&c, offsetof(reel_hdr_t, crc));
}

/* REVERT: the reel crossfaded in place into the one saved, over 1.5 s while it plays, at equal power (each pass:
 * the saved one's share up to sin, what was there down to cos, of a quarter turn), then the saved splices too */
static void revert_step(uint32_t now)
{
    const int16_t *d = (const int16_t *)plat_data(REEL_FL_DATA);
    const reel_hdr_t *hp = (const reel_hdr_t *)plat_data(REEL_FL);
    uint32_t i, len = reel_len, slen;
    float a = (float)(now - ui.rv_t) * (1.0f / 1500.0f), k;
    if (!d || !hp) {
        ui.rv_t = 0;
        return;
    }
    if (a > 1.0f)
        a = 1.0f;
    if (a <= ui.rv_a)
        return;
    slen = hp->len <= REEL_N ? hp->len : 0u;
    {
        float wo = fm_sinf(a * FM_PI * 0.5f), wop = fm_sinf(ui.rv_a * FM_PI * 0.5f);
        float wx = fm_cosf(a * FM_PI * 0.5f), wxp = fm_cosf(ui.rv_a * FM_PI * 0.5f);
        k = a >= 1.0f || wxp <= 0.0f ? 0.0f : wx / wxp;   /* (what was there: from its share before to its share now) */
        for (i = 0; i < len; i++) {
            float o = i < slen ? (float)d[i] : 0.0f, v = o * wo + ((float)reel[i] - o * wop) * k;
            reel[i] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int32_t)(v + (v < 0.0f ? -0.5f : 0.5f)));
        }
    }
    ui.rv_a = a;
    ui.peaks_to = 0;                     /* (the columns again) */
    if (a >= 1.0f) {
        int rc = reel_load();            /* exactly the saved, with its splices */
        ui.rv_t = 0;
        app_say(rc == 0 ? "REVERTED" : "REVERT", rc == 0 ? "" : "FAILED");
    }
}

static void draw(void);
static int reel_save(void)               /* SAVE held: the reel, its splices, the settings (the sound stops a while:
                                          * app_frame fades it out first, and in after) */
{
    static reel_hdr_t h;
    uint32_t len = reel_len, bytes = 2u * len, off, i;
    char t[8];
    recording = REC_OFF;
    for (i = 0; i < sizeof h; i++)
        ((uint8_t *)&h)[i] = 0;
    h.magic = REEL_MAGIC;
    h.len = len;
    h.nsplice = nsplice;
    h.cur = cur < nsplice ? cur : 0u;
    for (i = 0; i < NSPLICE; i++)
        h.sp[i] = splice[i];
    h.sum = reel_sum(reel, len);
    h.crc = crc32((const uint8_t *)&h, offsetof(reel_hdr_t, crc));
    if (plat_data_erase(REEL_FL))        /* the old header gone first: from here no reel loads until this one is whole */
        return -1;
    for (off = 0; off < bytes; off += 0x1000u) {
        uint32_t n = bytes - off < 0x1000u ? bytes - off : 0x1000u;
        if (plat_data_erase(REEL_FL_DATA + off) || plat_data_write(REEL_FL_DATA + off, (const uint8_t *)reel + off, n))
            return -1;
        if ((off >> 12) % 6u == 0u) {    /* how far, on the screen */
            int_text((int32_t)((off + n) * 100u / (bytes ? bytes : 1u)), t);
            text_cat(t, "%");
            app_say("SAVING", t);
            draw();
        }
        plat_yield();
    }
    if (len && plat_data_write(REEL_FL, &h, sizeof h))
        return -1;
    return settings_save();
}

/* ---------------------------------------------------------- the engine --- */
/* phone mode's one-shot events (3c: the engine clears these requests itself, so they go out where they are made) */
enum { PE_KEYS = 1, PE_TRANSPORT, PE_LOOP, PE_SYNC, PE_NUDGE, PE_PANIC, PE_GENES_OFF, PE_LAYOUT };
static void ph_ev(uint32_t type, uint32_t a);
/* 3e: linked, the reel (its samples, its length) is the phone's; the splice table stays the FM-1's (SET) */
enum { PA_VIEW = 1, PA_DELETE, PA_CLEAR, PA_SAVE, PA_REVERT };
static int ph_reel(void);                /* linked: the reel's samples are the phone's */
static uint32_t reel_cap(void);          /* the reel's room, in samples (the phone's, linked) */
static uint32_t ph_ask(uint32_t what, uint32_t a, uint32_t b, uint32_t c);   /* an ASK to the phone: its id */
static int ph_touched(void);             /* linked, and the phone's layout taken or its reel edited */

/* phone mode, linked (3d): the FM-1's own engine idle, the phone's sound (its USB audio into the FM-1) to the output,
 * at the level the engine gives its own (the phone has applied LEVEL); its peaks and the rest from the phone's STATE */
static volatile uint8_t ph_live;         /* (the main loop writes it, the audio reads it) */
/* ---------------------------------------------------------------- MIDI --- */
/* GLOBAL's MIDI page: a clock in (USB, the TRS jack) the tracks chosen follow (its tempo x DIV, kept on its beats),
 * Start / Stop running PLAY (Start: those tracks from step 1); a clock out (USB) at track 1's tempo x DIV, Start /
 * Stop with PLAY; notes in as the keys (a channel, or any); notes out: the keys, track 1's sequence (USB). What isn't
 * asked for is read and let go: a full queue holds the computer's USB-MIDI back (SysEx too: the phone link, the
 * backup, the installer) until the FM-1 is switched off */
static struct {
    uint32_t last_t, seen_ms, ticks;     /* the last tick's landing (ticks24), when (ms); ticks since the count began */
    float per;                           /* a tick's length (us, smoothed); 0: none yet */
    uint8_t run, beats0;                 /* a clock coming in; the count to begin again (RESET, Start) */
    uint8_t lat_was;                     /* PLAY as last seen (Start / Stop out) */
    volatile uint8_t out_rst;            /* the clock out from a tick, now (a Start sent) */
    uint32_t mk_in, kout;                /* the keys MIDI notes hold; the keys sent out as notes */
    float out_acc;                       /* (the render) the clock out's ticks owed */
    int32_t sq_was, sq_note;             /* (the render) track 1's step last seen, its note sent (-1 none) */
    uint32_t n_in, n_clk_out;            /* messages read; clock ticks sent (the checks) */
} mclk = {0, 0, 0, 0.0f, 0, 0, 0, 0, 0, 0, 0.0f, -2, -1, 0, 0};

static void midi_send3(uint32_t st, uint32_t d1, uint32_t d2)   /* to USB (cable 0) */
{
    plat_midi_send((st >> 4) | st << 8 | (d1 & 0x7Fu) << 16 | (d2 & 0x7Fu) << 24, TO_USB);
}
static float mdiv_k(int8_t d)            /* DIV: x 1/4 .. 4 */
{
    return d <= -2 ? 0.25f : d == -1 ? 0.5f : d == 1 ? 2.0f : d >= 2 ? 4.0f : 1.0f;
}
static int32_t key_note(uint32_t k)      /* a key's MIDI note (F3 53 .. G5 79, with OCT) */
{
    int32_t n = 53 + (int32_t)k + 12 * (int32_t)G.octave;
    return n < 0 ? 0 : n > 127 ? 127 : n;
}
static void midi_play(int on, int from_start)   /* MIDI's Start / Continue / Stop: PLAY */
{
    if (on && !latched && reel_len) {
        if (from_start && !G.mi_norst)
            trk_reset = (uint8_t)(G.mi_trk ? G.mi_trk : 15u);
        latched = 1;
        app_say("MIDI", G.seq_on ? "SEQUENCE" : "PLAY");
    } else if (on && from_start && !G.mi_norst) {   /* (playing: from step 1 all the same) */
        trk_reset = (uint8_t)(G.mi_trk ? G.mi_trk : 15u);
    } else if (!on && latched) {
        latched = 0;
        app_say("MIDI", "STOP");
    }
}
static void midi_in(uint32_t now)        /* (each frame) everything that came in, read; the clock's tempo */
{
    uint32_t pkt;
    int port = 0;
    while (plat_midi_in(&pkt, &port)) {
        uint32_t st = pkt >> 8 & 0xFFu, d1 = pkt >> 16 & 0x7Fu, d2 = pkt >> 24 & 0x7Fu;
        int ck = port == PORT_USB ? G.mi_usb : port == PORT_TRS ? G.mi_trs : 0;
        int nt = port == PORT_USB ? G.ni_usb : port == PORT_TRS ? G.ni_trs : 0;
        mclk.n_in++;
        if (st == 0xF8u && ck) {         /* a tick: 24 a beat */
#ifdef PLAT_HOST
            uint32_t t = plat_ms() * 1000u * PLAT_TICKS_PER_US;   /* (the simulator: its own time; its stamps are the
                                                                   * computer's, running faster) */
#else
            uint32_t t = plat_midi_in_t24();   /* (where it landed: fm1.toml midi_stamp) */
#endif
            if (mclk.run) {
                float dt = (float)(t - mclk.last_t) * (1.0f / (float)PLAT_TICKS_PER_US);
                if (dt > 1000.0f && dt < 150000.0f)   /* (10 .. 2500 BPM: else a gap, not a tick) */
                    mclk.per = mclk.per > 0.0f ? mclk.per + (dt - mclk.per) * 0.08f : dt;
            }
            if (!mclk.run) {             /* (a clock from here: its count, the followers' beats, from 0) */
                ui.redraw = 1;
                mclk.beats0 = 1;
            }
            mclk.run = 1;
            mclk.last_t = t;
            mclk.seen_ms = now;
            mclk.ticks++;
        } else if ((st == 0xFAu || st == 0xFBu) && ck) {   /* Start (from the top), Continue */
            if (st == 0xFAu)
                mclk.beats0 = 1;
            if (!G.mi_noss)
                midi_play(1, st == 0xFAu);
        } else if (st == 0xFCu && ck) {
            if (!G.mi_noss)
                midi_play(0, 0);
        } else if ((st & 0xE0u) == 0x80u && nt && (!G.ni_ch || (st & 15u) + 1u == G.ni_ch)) {   /* a note: a key */
            int32_t k = (int32_t)d1 - 53 - 12 * (int32_t)G.octave;
            while (k < 0)
                k += 12;
            while (k >= (int32_t)NKEYS)
                k -= 12;
            if ((st & 0xF0u) == 0x90u && d2)
                mclk.mk_in |= 1u << k;
            else
                mclk.mk_in &= ~(1u << k);
        }
    }
    if (!G.ni_usb && !G.ni_trs)
        mclk.mk_in = 0;
    if (mclk.run && (now - mclk.seen_ms > 600u || (!G.mi_usb && !G.mi_trs))) {   /* the clock gone: the BPM again */
        mclk.run = 0;
        mclk.per = 0.0f;
        ui.redraw = 1;
    }
    if (mclk.beats0) {                   /* (the count from here: a clock appearing, Start, RESET) */
        mclk.beats0 = 0;
        mclk.ticks = mclk.run ? 1u : 0u;   /* (the tick just in: the first) */
        clk_beats = 0.0f;
    }
    if (mclk.run && mclk.per > 0.0f) {   /* the followers at its tempo, nudged onto its beats (5 % at most) */
        float dk = mdiv_k(G.mi_div), tempo = 60e6f / (mclk.per * 24.0f) * dk;
        float err = (float)(mclk.ticks ? mclk.ticks - 1u : 0u) * (1.0f / 24.0f) * dk - clk_beats, c;   /* (the
                                          * first tick at 0) */
        if (err > 0.5f || err < -0.5f) {  /* (half a beat off or more, a pause, another DIV: its count from here,
                                          * not chased) */
            clk_beats += err;
            err = 0.0f;
        }
        c = err * 0.5f;
        c = c > 0.05f ? 0.05f : c < -0.05f ? -0.05f : c;
        clk_trk = (uint8_t)(G.mi_trk ? G.mi_trk : 15u);
        clk_ratio = tempo / (float)(G.bpm < 40u ? 40u : G.bpm) * (1.0f + c);
    } else {
        clk_ratio = 0.0f;
    }
    if (latched != mclk.lat_was) {       /* CLOCK OUT: Start / Stop with PLAY */
        mclk.lat_was = latched;
        if (G.mo_usb && !G.mo_noss) {
            plat_midi_send(0x0Fu | (latched ? 0xFAu : 0xFCu) << 8, TO_USB);
            if (latched)
                mclk.out_rst = 1;
        }
    }
}
static void midi_keys_out(uint32_t keys)   /* NOTES OUT: the keys pressed and let go (not the ones MIDI holds) */
{
    uint32_t d = keys ^ mclk.kout, k;
    if (!G.no_usb || G.no_what == NO_SEQ) {
        d = mclk.kout;                   /* (off: the ones still on, let go) */
        keys = 0;
    }
    for (k = 0; d && k < (uint32_t)NKEYS; k++)
        if (d >> k & 1u) {
            midi_send3((keys >> k & 1u ? 0x90u : 0x80u) | G.no_ch, (uint32_t)key_note(k), keys >> k & 1u ? 100u : 0u);
            d &= ~(1u << k);
        }
    mclk.kout = keys;
}
static void midi_render_out(uint32_t n)   /* (the render) the clock out; track 1's sequence's notes out */
{
    if (G.mo_usb) {
        float k0 = clk_ratio > 0.0f && (clk_trk & 1u) ? clk_ratio : 1.0f, c = 0.0f;
        float tpf = (float)(G.bpm < 40u ? 40u : G.bpm) * k0 * mdiv_k(G.mo_div) * (24.0f / 60.0f / E_FS);
        if (mclk.out_rst) {
            mclk.out_rst = 0;
            mclk.out_acc = 1.0f;         /* (a tick at once: the beat's start) */
        }
        mclk.out_acc += (float)n * tpf;
        while (mclk.out_acc >= 1.0f && c < 8.0f) {
            plat_midi_send(0x0Fu | 0xF8u << 8, TO_USB);
            mclk.n_clk_out++;
            mclk.out_acc -= 1.0f;
            c += 1.0f;
        }
    }
    {
        int32_t st = G.no_usb && G.no_what != NO_KEYS && latched && G.seq_on ? trk_step[0] : -1;
        if (st != mclk.sq_was) {
            mclk.sq_was = st;
            if (mclk.sq_note >= 0)
                midi_send3(0x80u | G.no_ch, (uint32_t)mclk.sq_note, 0);
            mclk.sq_note = -1;
            if (st >= 0 && G.seq[(uint32_t)st % NSTEP] >= 0) {
                int32_t nn = 60 + play_note;
                nn = nn < 0 ? 0 : nn > 127 ? 127 : nn;
                midi_send3(0x90u | G.no_ch, (uint32_t)nn, 100);
                mclk.sq_note = nn;
            }
        }
    }
}

static uint32_t ph_kin;                  /* the keys held on the phone's page (KEY, 5A): the FM-1's keys' bits, as its own */
static uint32_t all_keys(void) { return plat_keys() | ph_kin | mclk.mk_in; }   /* (the panel's, the phone's, MIDI's) */
static const int32_t *ph_in;
void app_usb_in(const int32_t *lr, uint32_t n)
{
    (void)n;
    if (ph_live)
        ph_in = lr;
    else
        eng_usb_in(lr);
}
/* the phone's sound faded, never cut: 10 ms in when it comes, 10 ms out from its last sample when it stops (the cable
 * pulled, the app gone, the link lost), over the FM-1's own engine coming back from silence */
#define PH_RAMP 74                       /* (32768 / 441: 10 ms at 44.1 kHz) */
static int32_t ph_g, ph_hold[2];         /* (its gain, 0 .. 32768; its last sample, held while it fades) */
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, c;
    int live = ph_live;
    const int32_t *in = live ? ph_in : (const int32_t *)0;
    if (!live) {
        eng_render(lr, n, master_q12);
        midi_render_out(n);
        if (!ph_g)
            return;
    }
    for (i = 0; i < n; i++) {
        int32_t t = in ? 32768 : 0;
        ph_g = ph_g < t ? (ph_g + PH_RAMP > t ? t : ph_g + PH_RAMP) : ph_g > t ? (ph_g - PH_RAMP < t ? t : ph_g - PH_RAMP) : ph_g;
        for (c = 0; c < 2u; c++) {
            int32_t v = in ? (int32_t)(((int64_t)in[2u * i + c] * (int64_t)master_q12) >> 13) : ph_hold[c];
            int32_t o = (int32_t)(((int64_t)v * ph_g) >> 15);
            if (in)
                ph_hold[c] = v;
            lr[2u * i + c] = live ? o : lr[2u * i + c] + o;   /* (the engine's way: in / 256 x 128 x MASTER) */
        }
    }
    ph_in = 0;
}
void app_panic(void) { eng_panic(); ph_ev(PE_PANIC, 0); }

/* ------------------------------------------------------------- the reel --- */
static void splice_bounds(uint32_t i, uint32_t *s0, uint32_t *s1)
{
    *s0 = splice[i].start;
    *s1 = i + 1u < nsplice ? splice[i + 1u].start : reel_len;
    if (*s1 < *s0)
        *s1 = *s0;
}

static void sp_copy(uint32_t to, uint32_t from)
{
    splice[to].p = splice[from].p;
    splice[to].rate = splice[from].rate;
}

static void reel_clear(void)
{
    latched = 0;
    recording = 0;
    eng_genes_off();
    ph_ev(PE_GENES_OFF, 0);
    nsplice = 1;
    cur = 0;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    splice[0].start = 0;
    splice[0].rate = G.rate;
    reel_len = 0;
    if (ph_reel())                       /* (linked: the phone's reel cleared, the FM-1's own kept) */
        ph_ask(PA_CLEAR, 0, 0, 0);
}

static int rec_start(void)               /* a new splice at the reel's end, at GLOBAL's rate: 0 = no room */
{
    uint32_t len = reel_len, from = cur < nsplice ? cur : 0u;
    if (len >= reel_cap() - 2205u)
        return 0;
    if (len > 0u) {
        if (nsplice >= NSPLICE)
            return 0;
        splice[nsplice].start = len;
        sp_copy(nsplice, from);          /* the new one starts with the current one's settings */
        nsplice = nsplice + 1u;
    }
    cur = nsplice - 1u;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    splice[cur].rate = G.rate;
    recording = REC_NEW;
    return 1;
}

static int splice_cut(uint32_t at)       /* a new splice starts there (the play position, or REEL's cursor) */
{
    uint32_t i, s0 = 0, s1 = 0, k;
    if (nsplice >= NSPLICE || !reel_len || recording == REC_SOS)
        return 0;
    for (i = 0; i < nsplice; i++) {
        splice_bounds(i, &s0, &s1);
        if (at >= s0 && at < s1)
            break;
    }
    if (i == nsplice || at - s0 < 220u || s1 - at < 220u)   /* (none shorter than 220 samples) */
        return 0;
    for (k = nsplice; k > i + 1u; k--) {
        splice[k].start = splice[k - 1u].start;
        sp_copy(k, k - 1u);
    }
    splice[i + 1u].start = at;
    sp_copy(i + 1u, i);
    nsplice = nsplice + 1u;
    cur = i + 1u;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    return 1;
}

static uint32_t splice_delete(uint32_t d)   /* (the sound faded) splice d gone, the reel after it moved up: the
                                              * samples freed; the sequence's steps and the loop's notes follow */
{
    uint32_t s0, s1, n, i, len = reel_len;
    if (d >= nsplice || !len)
        return 0;
    eng_genes_off();
    ph_ev(PE_GENES_OFF, 0);
    splice_bounds(d, &s0, &s1);
    n = s1 - s0;
    if (nsplice == 1u) {
        reel_clear();
        return len;
    }
    if (ph_reel())                       /* (linked: the phone moves its samples and its loop's notes) */
        ph_ask(PA_DELETE, d, s0, s1);
    else
        for (i = s1; i < len; i++)
            reel[i - n] = reel[i];
    reel_len = len - n;
    for (i = d; i + 1u < nsplice; i++) {
        splice[i].start = splice[i + 1u].start - n;
        sp_copy(i, i + 1u);
    }
    if (d == 0u)                         /* (the first: where it began, the next begins) */
        splice[0].start = s0;
    nsplice = nsplice - 1u;
    if (cur > d || cur >= nsplice)
        cur = cur ? cur - 1u : 0u;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    for (i = 0; i < NSTEP * NTRACK; i++) {   /* the sequences: their steps on it a rest, after it one down */
        volatile int8_t *q = &trk_seq(i / NSTEP)[i % NSTEP];
        if (*q == (int8_t)d)
            *q = -1;
        else if (*q > (int8_t)d)
            (*q)--;
    }
    if (!ph_reel())
        eng_loop_splice_gone(d);
    ui.set_dirty = 1;
    ui.peaks_to = 0;
    return n;
}

static int splice_join(void)             /* the current splice joins the one before (at the same rate) */
{
    uint32_t i, c = shown_sp();
    if (c == 0u || c >= nsplice || recording || splice[c].rate != splice[c - 1u].rate)
        return 0;
    for (i = c; i + 1u < nsplice; i++) {
        splice[i].start = splice[i + 1u].start;
        sp_copy(i, i + 1u);
    }
    nsplice = nsplice - 1u;
    cur = c - 1u;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    return 1;
}

static void peaks_update(void)           /* the reel's columns, as far as it is recorded */
{
    uint32_t len = reel_len, c, per = REEL_N / WAVE_W;
    if (ph_reel())                       /* (linked: the phone's overview, VIEW 0) */
        return;
    if (len < ui.peaks_to * per) {
        for (c = 0; c < WAVE_W; c++)
            ui.peak[c] = 0;
        ui.peaks_to = 0;
        ui.redraw = 1;
    }
    for (c = ui.peaks_to; c < WAVE_W && (c + 1u) * per <= len; c++) {
        uint32_t i, m = 0;
        for (i = c * per; i < (c + 1u) * per; i += 4u) {
            int32_t v = reel[i];
            uint32_t a = (uint32_t)(v < 0 ? -v : v);
            if (a > m)
                m = a;
        }
        ui.peak[c] = (uint8_t)(m * 34u / 32768u);
        ui.peaks_to = c + 1u;
        ui.redraw = 1;
    }
}

/* ----------------------------------------------------------------- input --- */
static void page_to(uint32_t pg)        /* (a question asked goes with its page) */
{
    if (pg == PG_COPY && ui.page != PG_COPY) {   /* COPY: from the track the SEQ pages edit */
        ui.cp_from = (uint8_t)(ui.track % NTRACK);
        if (ui.cp_to == ui.cp_from)
            ui.cp_to = (uint8_t)((ui.cp_from + 1u) % NTRACK);
    }
    ui.page = (uint8_t)pg;
    ui.sec_last[PAGES[pg].sec] = (uint8_t)pg;
    ui.ask_fn = 0;
    ui.mb_on = 0;
    ui.redraw = 1;
    app_say(PAGES[pg].name, "");
}
static uint32_t mod_route_tgt(uint32_t q)   /* route q (its source q / 2, its route q % 2): its target (0 none) */
{
    uint32_t i = q / 2u, r = q % 2u, tg = i < NLFO ? G.lfo[i].tgt[r] : G.menv[(i - NLFO) % NMENV].tgt[r];
    return tg < NTGT ? tg : 0u;
}
static void tgt_text(uint32_t v, char *b);
static void mod_route_name(uint32_t q, char *t)   /* "L1 SIZE", "E2 PITCH" */
{
    uint32_t i = q / 2u;
    char m[4] = {i < NLFO ? 'L' : 'E', (char)('1' + (i < NLFO ? i : i - NLFO)), ' ', 0}, tn[20];
    t[0] = 0;
    text_cat(t, m);
    tgt_text(mod_route_tgt(q), tn);
    text_cat(t, tn);
}
static const prm_t LFO_OFF[NLFO] = {     /* an LFO's OFFSET (SELECT's third on its page: K3) */
    {"OFFSET", GP(lfo_off[0]), -100, 100, F_SEMI, 0}, {"OFFSET", GP(lfo_off[1]), -100, 100, F_SEMI, 0},
    {"OFFSET", GP(lfo_off[2]), -100, 100, F_SEMI, 0}, {"OFFSET", GP(lfo_off[3]), -100, 100, F_SEMI, 0}};
static const prm_t K_NONE = NONE;
static const prm_t *page_k(uint32_t pg, uint32_t i)   /* the page's K(i + 1) as SELECT has it (DELAY: its tone's;
                                                       * the EQ: its low and high together; an LFO: its OFFSET) */
{
    if (pg >= PG_LFO1 && pg <= PG_LFO4 && ui.route[pg] == 2u && (i & 3u) >= 2u)
        return (i & 3u) == 2u ? &LFO_OFF[pg - PG_LFO1] : &K_NONE;
    if (pg == PG_MOD && (i & 3u) == 1u && ui.msrc >= NLFO)   /* (MOD: a MOD ENV has no OFFSET) */
        return &K_NONE;
    if (pg == PG_MIDI)                   /* MIDI: SELECT's part's knobs */
        return &MIDI_K[ui.route[PG_MIDI] % NMIDI][i & 3u];
    if (pg == PG_GLO)                    /* GLOBAL: its rows, SELECT's: MIXER, GLOBAL, PITCH */
        return &PAGES[ui.route[PG_GLO] == 0u ? PG_MIXER : ui.route[PG_GLO] == 2u ? PG_PITCH : PG_GLO].k[i & 3u];
    if (pg == PG_DELAY && ui.route[PG_DELAY] & 1u)
        return &PAGES[PG_TONE].k[i & 3u];
    if (pg == PG_EQ && ui.route[PG_EQ] == 2u)
        return &PAGES[PG_EQB].k[i & 3u];
    if (pg == PG_TRACKS && (i & 3u) == 2u && ui.k3_tune)   /* (TRACKS' K3: TUNE, ALGO's K3 says) */
        return &PAGES[PG_TUNE].k[0];
    return &PAGES[pg].k[i & 3u];
}
static int home_page(void) { return PAGES[ui.page].sec == SEC_HOME; }   /* HOME's pages (the keys: splices) */

static uint32_t splice_keys(void)        /* SEQUENCE: a key each splice, from the lowest */
{
    uint32_t n = reel_len ? nsplice : 0u;
    return n >= NKEYS ? (1u << NKEYS) - 1u : (1u << n) - 1u;
}

/* REEL's keys: up to 12 splices from C4 (key 7) at their own pitch, the same an octave down and up on the keys
 * around (pitched); more than 12, a key each from the lowest. -1: no splice there */
#define KEY_C4 7
static int32_t key_splice(uint32_t k, int32_t *oct)
{
    uint32_t n = reel_len ? nsplice : 0u;
    int32_t rel = (int32_t)k - KEY_C4, o, i;
    *oct = 0;
    if (n > 12u)
        return k < n ? (int32_t)k : -1;
    o = rel < 0 ? -1 : rel / 12;
    i = rel - 12 * o;
    *oct = o;
    return (uint32_t)i < n ? i : -1;
}
static int reel_split(void) { return home_page() && !ui.keys_pitch; }   /* HOME's keys: the splices */
static void reel_keys(uint32_t *orig, uint32_t *pitched)   /* the keys at a splice's own pitch, and the others */
{
    uint32_t k;
    int32_t o;
    *orig = *pitched = 0;
    for (k = 0; k < NKEYS; k++)
        if (key_splice(k, &o) >= 0)
            *(o ? pitched : orig) |= 1u << k;
}

/* ---------------------------------------------------------------- MACRO --- */
static int32_t mod_bit(uint32_t pg)      /* a modulator's page: its bit in G.mod_off (-1: not one) */
{
    return pg >= PG_LFO1 && pg <= PG_LFO4 ? (int32_t)(pg - PG_LFO1)
         : pg == PG_MENV1 || pg == PG_MENV2 ? 4 + (int32_t)(pg - PG_MENV1) : -1;
}
static int is_mpage(uint32_t pg) { return pg == PG_MACRO || pg == PG_MACRO2; }
static volatile macro_t *mc_at(uint32_t i)   /* MACRO's knob i (0..3), MACRO 2's (4..7) */
{
    return i < NMACRO ? &G.macro[i] : &G.macro2[(i - NMACRO) % NMACRO];
}
static uint32_t mbase(void) { return ui.page == PG_MACRO2 ? NMACRO : 0u; }   /* (the MACRO page's first knob) */
/* every value a knob could hold: the pages' (but MACRO's and the screen's own), a routed one once a route */
static int mb_ok(uint32_t pg, uint32_t k)
{
    const prm_t *q = &PAGES[pg].k[k];
    return pg != PG_MACRO && pg != PG_MACRO2 && q->name &&
           (q->where != W_UI || q->tk || q->off == UI_EQLO || q->off == UI_EQHI || q->off == UI_LOOPRUN);   /* (a track's: each track's) */
}
static uint32_t mb_fan(const prm_t *q) { return q->tk ? NTRACK : q->rt ? 2u : 1u; }   /* (a value's routes, tracks) */
static uint32_t mb_values(void)          /* the values (then the functions: mb_fn) */
{
    uint32_t pg, k, n = 0;
    for (pg = 0; pg < NPAGE; pg++)
        for (k = 0; k < 4u; k++)
            if (mb_ok(pg, k))
                n += mb_fan(&PAGES[pg].k[k]);
    return n;
}
static uint32_t mb_count(void)
{
    uint32_t pg, q, n = mb_values();
    for (pg = 0; pg < NPAGE; pg++)
        for (q = 0; q < NPFN; q++)
            if (!is_mpage(pg) && PAGES[pg].fn[q] != FN_NONE)
                n++;
    return n;
}
static int mb_fn(uint32_t idx, uint8_t *pg, uint8_t *f)   /* the idx-th is a function (past the values): 0 = there */
{
    uint32_t p, q, nv = mb_values();
    if (idx < nv)
        return -1;
    idx -= nv;
    for (p = 0; p < NPAGE; p++)
        for (q = 0; q < NPFN; q++)
            if (!is_mpage(p) && PAGES[p].fn[q] != FN_NONE && idx-- == 0u) {
                *pg = (uint8_t)p, *f = PAGES[p].fn[q];
                return 0;
            }
    return -1;
}
static int mb_get(uint32_t idx, uint8_t *pg, uint8_t *k, uint8_t *rt)   /* the idx-th: 0 = there */
{
    uint32_t p, q, r;
    for (p = 0; p < NPAGE; p++)
        for (q = 0; q < 4u; q++)
            if (mb_ok(p, q))
                for (r = 0; r < mb_fan(&PAGES[p].k[q]); r++)
                    if (idx-- == 0u) {
                        *pg = (uint8_t)p, *k = (uint8_t)q, *rt = (uint8_t)r;
                        return 0;
                    }
    return -1;
}
static void mb_name(uint32_t pg, uint32_t k, uint32_t rt, char *b, int with_page)   /* "REVERB MIX", "LFO 1 DEPTH 2" */
{
    b[0] = 0;
    if (with_page) {
        text_cat(b, PAGES[pg].name);
        text_cat(b, " ");
    }
    if (pg == PG_EQ) {                   /* (the EQ's band, by its bank) */
        text_cat(b, EQN[(rt & 1u) * 4u + (k & 3u)]);
        return;
    }
    if (pg == PG_EQB && !with_page)      /* ("EQ LOW") */
        text_cat(b, "EQ ");
    text_cat(b, PAGES[pg].k[k].name);
    if (PAGES[pg].k[k].rt)
        text_cat(b, rt ? " 2" : " 1");
    if (PAGES[pg].k[k].tk) {             /* (a track's: which) */
        char n[4] = {' ', (char)('1' + (rt & 3u)), 0, 0};
        text_cat(b, n);
    }
}

/* ---------------------------------------------------------------- glides --- */
/* values going where they are sent over about half a second (undo, redo, EQ's FLAT, MACRO's REVERT), not jumping:
 * every value a knob turns that is an amount (a choice jumps), a track's level and pan, the splices' own */
#define GLIDE_MS 30u                     /* a step each; each a fifth of the way left (at least one) */
static uint8_t gl_mask[(sizeof(glob_t) + 7u) / 8u], gl_sgn[(sizeof(glob_t) + 7u) / 8u], gl_made;
static struct {
    uint8_t on;
    uint32_t t;
    const glob_t *g;                     /* where to: the settings, the splices */
    const splice_t *sp;
} gl;
static void gl_mark(uint32_t off, int sgn)
{
    if (off < sizeof(glob_t)) {
        gl_mask[off >> 3] |= (uint8_t)(1u << (off & 7u));
        if (sgn)
            gl_sgn[off >> 3] |= (uint8_t)(1u << (off & 7u));
    }
}
static int gl_is(uint32_t i) { return gl_mask[i >> 3] >> (i & 7u) & 1u; }
static void gl_make(void)                /* (once) which bytes of the settings glide */
{
    uint32_t pg, k, r;
    if (gl_made)
        return;
    gl_made = 1;
    for (pg = 0; pg < NPAGE; pg++)
        for (k = 0; k < 4u; k++) {
            const prm_t *q = &PAGES[pg].k[k];
            if (!q->name || q->where != W_G || q->fmt == F_ENUM || q->fmt == F_ENUMO || q->fmt == F_ONOFF ||
                q->fmt == F_STEP ||
                q->fmt == F_TGT)
                continue;
            for (r = 0; r < (q->rt ? 2u : 1u); r++)
                gl_mark(q->off + r * q->rt, q->lo < 0);
        }
    for (k = 0; k < NTRACK; k++) {
        gl_mark(offsetof(glob_t, th) + k * sizeof(thead_t) + offsetof(thead_t, level), 0);
        gl_mark(offsetof(glob_t, th) + k * sizeof(thead_t) + offsetof(thead_t, pan), 1);
    }
}
static uint8_t gl_to(uint8_t v, uint8_t to, int sgn, int all)   /* a step on (all: there) */
{
    int32_t a = sgn ? (int32_t)(int8_t)v : (int32_t)v, z = sgn ? (int32_t)(int8_t)to : (int32_t)to, d = z - a, q = d / 5;
    if (all)
        return to;
    if (!q)
        q = d > 0 ? 1 : d < 0 ? -1 : 0;
    return (uint8_t)(a + q);
}
static int glide_go(int all)             /* a step (all: the whole way); 1 = more to go */
{
    uint32_t i, b;
    int more = 0;
    for (i = 0; i < sizeof(glob_t); i++)
        if (gl_is(i)) {
            uint8_t v = ((volatile uint8_t *)&G)[i], to = ((const uint8_t *)gl.g)[i];
            if (v != to) {
                v = gl_to(v, to, gl_sgn[i >> 3] >> (i & 7u) & 1u, all);
                ((volatile uint8_t *)&G)[i] = v;
                more |= v != to;
            }
        }
    for (i = 0; i < NSPLICE; i++)
        if (gl.sp[i].start == splice[i].start)   /* (the same splice still) */
            for (b = 0; b < sizeof(sp_par_t); b++) {
                uint8_t v = ((volatile uint8_t *)&splice[i].p)[b], to = ((const uint8_t *)&gl.sp[i].p)[b];
                if (v != to) {
                    v = gl_to(v, to, b == offsetof(sp_par_t, speed), all);
                    ((volatile uint8_t *)&splice[i].p)[b] = v;
                    more |= v != to;
                }
            }
    ui.redraw = 1;
    return more;
}
static void glide_begin(const glob_t *g, const splice_t *sp, uint32_t now)
{
    gl_make();
    gl.g = g, gl.sp = sp;
    gl.t = now;
    gl.on = 1;
}
static void glide_snap(void)             /* (a knob turned meanwhile, another glide, a backup) there now */
{
    if (gl.on)
        glide_go(1);
    gl.on = 0;
}
static void glide_tick(uint32_t now)
{
    if (gl.on && now - gl.t >= GLIDE_MS) {
        gl.t = now;
        gl.on = (uint8_t)glide_go(0);
    }
}

/* -------------------------------------------------------------- undo, redo --- */
/* EDIT held + OCT- / OCT+: the settings and the splices as they were a change ago (a change: what moved until the
 * controls rest 0.7 s). The audio is not in it: a recording, a delete, a clear, a revert or a restore starts the
 * history again (its splices would not fit the reel any more). The octave is the keys', not a change */
#define NUNDO 7u                         /* states kept: six changes back */
typedef struct {
    glob_t g;
    splice_t sp[NSPLICE];
    uint32_t nsplice;
} ustate_t;
static ustate_t uh[NUNDO];               /* the history, a ring: uh[upos] the state now (as last taken) */
static uint32_t upos, ulen, uredo, ureel = 0xFFFFFFFFu;   /* where; how many back; forward; the reel's length then */
static void us_take(ustate_t *u)
{
    uint32_t i;
    for (i = 0; i < sizeof u->g; i++)
        ((uint8_t *)&u->g)[i] = ((volatile const uint8_t *)&G)[i];
    for (i = 0; i < NSPLICE; i++)
        u->sp[i] = splice[i];
    u->nsplice = nsplice;
}
static int us_same(const ustate_t *u)    /* the state now as u (but the octave) */
{
    uint32_t i;
    for (i = 0; i < sizeof u->g; i++)
        if (i != offsetof(glob_t, octave) && ((const uint8_t *)&u->g)[i] != ((volatile const uint8_t *)&G)[i])
            return 0;
    if (u->nsplice != nsplice)
        return 0;
    for (i = 0; i < NSPLICE * sizeof(splice_t); i++)
        if (((const uint8_t *)u->sp)[i] != ((volatile const uint8_t *)&splice[0])[i])
            return 0;
    return 1;
}
static void us_put(const ustate_t *u, uint32_t now)   /* u (the octave as it is): the amounts gliding there, the rest now */
{
    uint32_t i;
    int8_t oct = G.octave;
    gl_make();
    for (i = 0; i < sizeof u->g; i++)
        if (!gl_is(i))
            ((volatile uint8_t *)&G)[i] = ((const uint8_t *)&u->g)[i];
    G.octave = oct;
    for (i = 0; i < NSPLICE; i++)
        if (splice[i].start == u->sp[i].start) {   /* (the same splice: its values glide) */
            splice[i].rate = u->sp[i].rate;
        } else {
            splice[i] = u->sp[i];
        }
    glide_begin(&u->g, u->sp, now);
    nsplice = u->nsplice ? u->nsplice : 1u;
    if (cur >= nsplice)
        cur = nsplice - 1u;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    ui.set_dirty = 1;
    ui.redraw = 1;
}
static void undo_reset(void)             /* (the start, an audio change) the history: now, nothing back */
{
    upos = 0, ulen = 0, uredo = 0;
    us_take(&uh[0]);
    ureel = reel_len;
}
static void undo_tick(uint32_t now, int force)   /* a change come to rest (or asked now): taken as a step */
{
    if (reel_len != ureel || recording) {   /* (the audio changed: the steps back no longer fit it) */
        if (!recording)
            undo_reset();
        return;
    }
    if (gl.on || us_same(&uh[upos]) || (!force && now - ui.last_in < 700u))   /* (gliding: not come to rest) */
        return;
    upos = (upos + 1u) % NUNDO;
    us_take(&uh[upos]);
    if (ulen < NUNDO - 1u)
        ulen++;
    uredo = 0;                           /* (a new change: nothing forward any more) */
}
static void undo_step(int back, uint32_t now)   /* EDIT + OCT- (back) / OCT+ */
{
    glide_snap();                        /* (an undo still gliding: there first) */
    undo_tick(now, 1);
    if (back ? !ulen : !uredo) {
        app_say(back ? "UNDO" : "REDO", "NOTHING");
        return;
    }
    upos = (upos + (back ? NUNDO - 1u : 1u)) % NUNDO;
    if (back)
        ulen--, uredo++;
    else
        uredo--, ulen++;
    us_put(&uh[upos], now);
    app_say(back ? "UNDO" : "REDO", "");
}

/* ------------------------------------------------------------- the backup --- */
/* everything to the computer and back over USB-MIDI (tools/reel_backup.py): a header, the settings, the splices, the
 * note loop, the reel's samples, one after another, 280 bytes a frame (7-bit), a CRC-32 at the end. The FM-1 sends a
 * backup while it plays on; a restore it asks about on its screen first (EDIT yes, HOME no), then takes the frames
 * one at a time (each answered), checks the whole, and only then puts it in place and keeps it (SAVE held's save).
 * A restore cut short or damaged: the reel as last kept again.
 *   computer: F0 7D 52 4C  01 F7 backup | 21 total crc restore | 22 offset data | 23 the end | 2F cancel
 *   FM-1:     F0 7D 52 4C  12 offset data | 13 total crc (the end) | 31 asking | 32 go | 33 no | 34 offset (taken) |
 *             35 done | 36 code (failed) | 37 busy    (numbers: 5 x 7 bits, low first; data: 8 bytes for each 7) */
#define BK_CHUNK 280u                    /* raw bytes a frame */
#define BK_VERSION 1u
typedef struct {
    uint32_t magic, version, gsize, nsplice, cur, len, loop_n, spsize, rsv[2];
} bk_hdr_t;
enum { BK_IDLE, BK_DUMP, BK_ASK, BK_RECV };
static struct {
    uint8_t state;
    uint32_t off, total, crc, want_crc, t;
    bk_hdr_t h;
} bk;
static glob_t bk_g;                      /* (a backup: the settings as they were; a restore: as they come) */
static splice_t bk_sp[NSPLICE];
static void undo_reset(void);
static uint32_t crc_upd(uint32_t c, const uint8_t *p, uint32_t n)   /* (a CRC-32 as it goes: start 0xFFFFFFFF, ~ at the end) */
{
    uint32_t k;
    while (n--) {
        c ^= *p++;
        for (k = 0; k < 8u; k++)
            c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return c;
}
static void bk_put32(uint8_t *d, uint32_t v)
{
    uint32_t i;
    for (i = 0; i < 5u; i++, v >>= 7)
        d[i] = (uint8_t)(v & 0x7Fu);
}
static uint32_t bk_get32(const uint8_t *d)
{
    uint32_t i, v = 0;
    for (i = 5u; i-- > 0u;)
        v = v << 7 | (d[i] & 0x7Fu);
    return v;
}
static uint32_t bk_enc(const uint8_t *src, uint32_t n, uint8_t *d)   /* 7 bytes as 8: their high bits first */
{
    uint32_t i, o = 0;
    for (i = 0; i < n; i += 7u) {
        uint32_t k, m = n - i < 7u ? n - i : 7u, hb = o++;
        d[hb] = 0;
        for (k = 0; k < m; k++) {
            d[hb] |= (uint8_t)((src[i + k] >> 7) << k);
            d[o++] = src[i + k] & 0x7Fu;
        }
    }
    return o;
}
static uint32_t bk_dec(const uint8_t *src, uint32_t n, uint8_t *d)
{
    uint32_t i = 0, o = 0;
    while (i < n) {
        uint32_t k, hb = src[i++];
        for (k = 0; k < 7u && i < n; k++)
            d[o++] = (uint8_t)(src[i++] | ((hb >> k & 1u) << 7));
    }
    return o;
}
static void bk_send(uint8_t cmd, const uint8_t *body, uint32_t n)
{
    static uint8_t f[400];
    uint32_t i;
    f[0] = 0xF0, f[1] = 0x7D, f[2] = 0x52, f[3] = 0x4C, f[4] = cmd;
    for (i = 0; i < n && i < sizeof f - 6u; i++)
        f[5 + i] = body[i];
    f[5 + i] = 0xF7;
    plat_sysex_send(f, 6u + i);
}
static void bk_send32(uint8_t cmd, uint32_t a, uint32_t b)
{
    uint8_t d[10];
    bk_put32(d, a);
    bk_put32(d + 5, b);
    bk_send(cmd, d, 10);
}
/* the backup's bytes [off, off + n): the header, the settings, the splices, the loop, the samples */
static uint32_t bk_seg(uint32_t i, const uint8_t **p)   /* segment i's bytes (and its length) */
{
    switch (i) {
    case 0: *p = (const uint8_t *)&bk.h; return sizeof bk.h;
    case 1: *p = (const uint8_t *)&bk_g; return bk.h.gsize;
    case 2: *p = (const uint8_t *)bk_sp; return bk.h.spsize;
    case 3: *p = (const uint8_t *)lbuf; return bk.h.loop_n;
    default: *p = (const uint8_t *)reel; return 2u * bk.h.len;
    }
}
static void bk_copy(uint32_t off, uint8_t *d, uint32_t n, int to_blob)   /* out of (or into) the backup's place */
{
    uint32_t i = 0, base = 0;
    while (n && i < 5u) {
        const uint8_t *p;
        uint32_t l = bk_seg(i, &p);
        if (off < base + l) {
            uint32_t a = off - base, m = l - a < n ? l - a : n, k;
            for (k = 0; k < m; k++)
                if (to_blob)
                    ((uint8_t *)p)[a + k] = d[k];
                else
                    d[k] = p[a + k];
            d += m, off += m, n -= m;
        }
        base += l;
        i++;
    }
}
static void bk_dump_start(void)          /* a backup: the settings, the splices, the loop as they are now */
{
    uint32_t i;
    if (recording || bk.state != BK_IDLE || ph_touched()) {   /* (linked, the phone's reel in: not the FM-1's) */
        bk_send32(0x37, 0, 0);
        return;
    }
    glide_snap();                        /* (bk_g may be a glide's way: there first) */
    for (i = 0; i < sizeof bk_g; i++)
        ((uint8_t *)&bk_g)[i] = ((volatile const uint8_t *)&G)[i];
    for (i = 0; i < NSPLICE; i++)
        bk_sp[i] = splice[i];
    bk.h.magic = 0x4B424C52u;            /* "RLBK" */
    bk.h.version = BK_VERSION;
    bk.h.gsize = sizeof(glob_t);
    bk.h.nsplice = nsplice;
    bk.h.cur = cur < nsplice ? cur : 0u;
    bk.h.len = reel_len;
    bk.h.loop_n = loop_bytes();
    bk.h.spsize = sizeof bk_sp;
    bk.h.rsv[0] = bk.h.rsv[1] = 0;
    bk.total = sizeof bk.h + bk.h.gsize + bk.h.spsize + bk.h.loop_n + 2u * bk.h.len;
    bk.off = 0;
    bk.crc = 0xFFFFFFFFu;
    bk.state = BK_DUMP;
    app_say("BACKUP", "TO USB");
}
static void bk_fail(uint32_t code)       /* a restore not done: the reel as last kept, the sound in again */
{
    bk_send32(0x36, code, 0);
    if (bk.state == BK_RECV) {
        if (reel_load() != 0)
            reel_clear();
        undo_reset();
    }
    bk.state = BK_IDLE;
    fade_to = 1;
    app_say("RESTORE", "FAILED");
}
static void bk_tick(uint32_t now)        /* (each frame) a backup going out; a restore stalled */
{
    if (bk.state == BK_DUMP) {
        static uint8_t raw[BK_CHUNK], f[5 + 330];
        while (bk.off < bk.total && plat_sysex_room() >= 360u) {
            uint32_t n = bk.total - bk.off < BK_CHUNK ? bk.total - bk.off : BK_CHUNK;
            bk_copy(bk.off, raw, n, 0);
            bk.crc = crc_upd(bk.crc, raw, n);
            bk_put32(f, bk.off);
            bk_send(0x12, f, 5u + bk_enc(raw, n, f + 5));
            bk.off += n;
        }
        if (bk.off >= bk.total) {
            bk_send32(0x13, bk.total, ~bk.crc);
            bk.state = BK_IDLE;
            app_say("BACKUP", "SENT");
        }
    } else if ((bk.state == BK_RECV || bk.state == BK_ASK) && now - bk.t > (bk.state == BK_ASK ? 30000u : 4000u)) {
        bk_fail(bk.state == BK_ASK ? 1u : 2u);   /* (not answered; or the frames stopped coming) */
    }
}
static int bk_answer(int yes, uint32_t now)   /* (EDIT, HOME while the restore asks) */
{
    uint32_t i;
    if (bk.state != BK_ASK)
        return 0;
    if (!yes) {
        bk.state = BK_IDLE;
        bk_send32(0x33, 0, 0);
        app_say("RESTORE", "NO");
        return 1;
    }
    glide_snap();                        /* (bk_g may be a glide's way: there first; then the restore's) */
    for (i = 0; i < sizeof bk_g; i++)    /* (what an older backup does not hold: none) */
        ((uint8_t *)&bk_g)[i] = 0;
    latched = 0;                         /* (the sound out, the reel the restore's from here) */
    recording = REC_OFF;
    fade_to = 0;
    eng_genes_off();
    ph_ev(PE_GENES_OFF, 0);
    bk.state = BK_RECV;
    bk.off = 0;
    bk.crc = 0xFFFFFFFFu;
    bk.t = now;
    bk_send32(0x32, 0, 0);
    app_say("RESTORING", "");
    return 1;
}
/* ------------------------------------------------------------- phone mode: the link (phone/PROTOCOL.md) --- */
/* step 3a: the companion app says HELLO (50: protocol version, engine build, reel capacity, output rate), the FM-1
 * answers WELCOME (40: its protocol version, sizeof glob_t, sizeof splice_t, NSPLICE); then each side PINGs every
 * 500 ms (51 / 41: a counter), and 2 s without a frame from the phone (or its BYE, 5F) is standalone again. Linked,
 * nothing else changes yet: the sound is still the FM-1's (the settings, the events, the state: next steps). */
#define PH_VERSION 1u
#define PH_PING_MS 500u
#define PH_LOST_MS 2000u
/* 3b, the settings (SET, 42): G, the splice table and cur in 32-byte blocks, each with a 16-bit hash of what went
 * across. 8 blocks are hashed a frame (all 42 in about 6 frames); a block whose hash changed goes across whole. One
 * block every 100 ms goes across anyway, round the 42 (4 s), so a change a hash missed is mended. Linking: all. The
 * phone takes a splice's own values (.p) from the table, never its start or rate (the reel's layout is the phone's). */
#define PH_BLK 32u
#define PH_NG ((sizeof(glob_t) + PH_BLK - 1u) / PH_BLK)
#define PH_NS ((sizeof(splice_t) * NSPLICE + PH_BLK - 1u) / PH_BLK)
#define PH_NB (PH_NG + PH_NS + 1u)
#define PH_LOOP_MAX (16u + 256u * 8u)    /* 3f: a note loop's bytes at most (eng_loop_export: 256 notes) */
static struct {
    uint8_t on;                          /* linked */
    uint32_t heard, sent, pings, links;  /* the last frame from the phone; the last PING out; PINGs sent; links made */
    uint64_t due;                        /* blocks to send (bit i: block i) */
    uint16_t sum[PH_NB];                 /* each block's hash as last sent */
    uint8_t scan, rr;                    /* the next block to hash; the next to send anyway */
    uint32_t rr_t, sets;                 /* the last such send; SET frames sent */
    uint8_t qt[8], qn;                   /* 3c: one-shot events waiting (type; its argument below) */
    uint32_t qa[8];
    uint16_t hk, ht;                     /* the KEYS and TRANSPORT snapshots' hashes as last sent */
    uint32_t snap_t, evs;                /* their last resend; EVENT frames sent */
    uint8_t len_now[NTRACK];             /* 3d: each track's LENGTH as the phone's engine plays it (STATE) */
    uint32_t states;                     /* STATE frames taken */
    uint32_t cap;                        /* 3e: the phone's reel, its room in samples (HELLO) */
    uint8_t lay, touched, aqn, ev8;      /* its table taken (LAYOUT); its reel edited; ASKs waiting; EVENT 8 to send */
    uint32_t ask_id, asks, layouts, views, dones;   /* the last ASK's id; ASKs sent; LAYOUT, VIEW, DONE taken */
    uint32_t view_id, view_t, view_a, view_n;   /* the close view asked: its ASK, when, its first sample, samples */
    uint32_t save_id, load_id, done_rc;  /* SAVE's, REVERT's ASK waiting for its DONE; the last DONE's result */
    uint32_t mods, loops;                /* 3f: MOD frames taken; note loops taken whole */
    uint32_t sid, busy;                  /* the linked phone's session (HELLO); HELLOs of another refused (BUSY) */
} ph;
#ifdef PLAT_HOST
#define APOOL
#else
#define APOOL __attribute__((section(".pool")))   /* (big buffers in the pool, as the engine's: not .bss) */
#endif
static struct {
    splice_t own[NSPLICE];               /* the FM-1's own reel's table while linked (back on the way out) */
    uint32_t own_n, own_cur, own_len;
    uint32_t aq[4][5];                   /* ASKs waiting: id, what, 3 arguments */
    uint32_t cv_first, cv_n, cv_cols;    /* the close view: its first sample, samples, columns (VIEW, an id) */
    uint8_t cv[WAVE_W];                  /* (each column's loudest, 0 .. 127) */
    uint32_t own_loop[PH_LOOP_MAX / 4u], own_loop_n;   /* 3f: the FM-1's own note loop while linked (0: none) */
    uint32_t lp_total, lp_got;           /* the phone's, as its LOOP frames come (into lbuf: a save meanwhile drops it) */
    uint8_t mb[PH_MOD_MAX + 8u];         /* (a MOD frame's bytes) */
    glob_t gtmp;                         /* (the saved settings read back, on the way out) */
} phx APOOL;
static uint32_t ph_own_loop(uint32_t *dst, uint32_t max)   /* linked: the FM-1's own loop's bytes into dst, else ~0 */
{
    uint32_t i;
    if (!ph.on)
        return 0xFFFFFFFFu;
    phx.lp_total = 0;                    /* (lbuf is the phone's loop's way in too: one coming is dropped) */
    if (phx.own_loop_n > max)
        return 0;
    for (i = 0; i < phx.own_loop_n / 4u; i++)
        dst[i] = phx.own_loop[i];
    return phx.own_loop_n;
}
#define PH_TBL (((1ull << PH_NB) - 1u) & ~((1ull << PH_NG) - 1u))   /* the blocks of the splice table and cur */
static int ph_reel(void) { return ph.on; }
static int ph_touched(void) { return ph.on && (ph.lay || ph.touched); }
static uint32_t reel_cap(void) { return ph.on && ph.cap ? ph.cap : REEL_N; }
static uint32_t ph_ask(uint32_t what, uint32_t a, uint32_t b, uint32_t c)   /* queued: it goes after the table's
                                                           * blocks (so the phone has the table it's about first) */
{
    uint32_t *q;
    if (!ph.on || ph.aqn >= 4u)
        return 0;
    if (what != PA_VIEW) {               /* (an edit: the table and cur across again, ahead of it) */
        ph.due |= PH_TBL;
        ph.touched = 1;
    }
    ph.ask_id = (ph.ask_id + 1u) & 0x0FFFFFFFu;
    if (!ph.ask_id)
        ph.ask_id = 1;
    q = phx.aq[ph.aqn++];
    q[0] = ph.ask_id, q[1] = what, q[2] = a, q[3] = b, q[4] = c;
    return ph.ask_id;
}
static void ph_view_want(uint32_t a, uint32_t b, uint32_t now)   /* (linked) the samples a .. b close, asked for */
{
    if (!ph.on || b <= a)
        return;
    if (ph.view_a == a && ph.view_n == b - a && (phx.cv_first == a && phx.cv_n == b - a ? 1 : now - ph.view_t < 1000u))
        return;                          /* (here, or asked a moment ago: again after a second without it) */
    if (ph.view_t && now - ph.view_t < 100u)
        return;                          /* (a drag: 10 a second at most) */
    ph.view_a = a, ph.view_n = b - a, ph.view_t = now ? now : 1u;
    ph.view_id = ph_ask(PA_VIEW, a, b - a, WAVE_W);
}
/* the loudest sample (0 .. 32767) in a .. b, every st-th: the FM-1's reel, or linked the phone's views of its own
 * (the close view where it holds a .. b, else the overview's columns) */
static uint32_t wv_peak(uint32_t a, uint32_t b, uint32_t st)
{
    uint32_t m = 0, i, c0, c1;
    if (!ph.on) {
        for (i = a; i < b && i < reel_len; i += st) {
            uint32_t v = (uint32_t)(reel[i] < 0 ? -reel[i] : reel[i]);
            m = v > m ? v : m;
        }
        return m;
    }
    if (phx.cv_cols && phx.cv_n && a >= phx.cv_first && b <= phx.cv_first + phx.cv_n) {
        float k = (float)phx.cv_cols / (float)phx.cv_n;   /* (columns a sample: no 64-bit division on the FM-1) */
        c0 = (uint32_t)((float)(a - phx.cv_first) * k);
        c1 = (uint32_t)((float)(b - phx.cv_first) * k + 0.999f);
        for (i = c0; i < c1 && i < phx.cv_cols; i++)
            m = phx.cv[i] > m ? phx.cv[i] : m;
        return m * 258u;
    }
    st = reel_cap() / WAVE_W;
    c0 = a / st, c1 = (b + st - 1u) / st;
    for (i = c0; i < c1 && i < ui.peaks_to; i++)
        m = ui.peak[i] > m ? ui.peak[i] : m;
    return m * 32767u / 34u;
}
static uint32_t ph_len_now(uint32_t t)   /* a track's LENGTH as it plays: the phone's while linked */
{
    return ph.on && ph.states ? ph.len_now[t % NTRACK] : eng_len_now(t);
}
static void ph_ev(uint32_t type, uint32_t a)   /* a one-shot event, queued for the next frame (linked only) */
{
    if (!ph.on || ph.qn >= 8u)
        return;
    ph.qt[ph.qn] = (uint8_t)type;
    ph.qa[ph.qn++] = a;
}
/* the keys as the engine reads them: held, note (+128), note_seq, held_n, held_order (EVENT type 1) */
static uint32_t ph_keys(uint8_t *f)
{
    uint32_t i, n = held_n < 32u ? held_n : 32u;
    f[0] = PE_KEYS;
    bk_put32(f + 1, held);
    bk_put32(f + 6, (uint32_t)(note + 128) & 0x0FFFFFFFu);
    bk_put32(f + 11, note_seq & 0x0FFFFFFFu);
    f[16] = (uint8_t)n;
    for (i = 0; i < n; i++)
        f[17 + i] = held_order[i] & 0x7Fu;
    return 17u + n;
}
/* PLAY, the loop running, scrub, the output's fade, REC and its cursor, the keys' modes (EVENT type 2) */
static uint32_t ph_transport(uint8_t *f)
{
    uint32_t v[10] = {latched, loop_run, scrub_on, scrub_at, scrub_rate, fade_to, recording, rec_cursor, key_splices,
                      arp_recording};
    uint32_t i;
    f[0] = PE_TRANSPORT;
    for (i = 0; i < 10u; i++)
        bk_put32(f + 1 + 5u * i, v[i]);
    return 51u;
}
static uint32_t ph_block(uint32_t i, uint8_t *d, uint8_t *region, uint32_t *off)   /* block i's bytes now, into d */
{
    const volatile uint8_t *p;
    uint32_t n, k;
    if (i < PH_NG) {
        *region = 0, *off = i * PH_BLK, p = (const volatile uint8_t *)&G + *off;
        n = sizeof(glob_t) - *off;
    } else if (i < PH_NG + PH_NS) {
        *region = 1, *off = (i - PH_NG) * PH_BLK, p = (const volatile uint8_t *)&splice[0] + *off;
        n = sizeof(splice_t) * NSPLICE - *off;
    } else {                             /* (region 2: cur, nsplice, the splice shown: SELECT's on HOME, ENVELOPE) */
        uint32_t v[3] = {cur, nsplice, shown_sp()};
        *region = 2, *off = 0;
        for (k = 0; k < 12u; k++)
            d[k] = (uint8_t)(v[k / 4u] >> (8u * (k % 4u)));
        return 12u;
    }
    if (n > PH_BLK)
        n = PH_BLK;
    for (k = 0; k < n; k++)
        d[k] = p[k];
    return n;
}
static uint16_t ph_hash(const uint8_t *d, uint32_t n) { return (uint16_t)crc_upd(0xFFFFFFFFu, d, n); }
static void ph_send(uint8_t cmd, const uint32_t *v, uint32_t nv)   /* a phone-mode frame of numbers (5 x 7 bits) */
{
    uint8_t d[5u * 5u];
    uint32_t i;
    for (i = 0; i < nv && i < 5u; i++)
        bk_put32(d + 5u * i, v[i]);
    bk_send(cmd, d, 5u * i);
}
static void ph_drop(const char *why)     /* standalone again */
{
    uint32_t i;
    if (!ph.on)
        return;
    ph.on = 0;
    ph_kin = 0;                          /* (the phone's keys up) */
    settings_reload(&phx.gtmp);          /* (its saved settings: a linked setup is kept on the phone, as a preset) */
    for (i = 0; i < NSPLICE; i++)        /* (3e: its own reel's table, as it was: its samples were never touched) */
        splice[i] = phx.own[i];
    nsplice = phx.own_n;
    cur = phx.own_cur;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    reel_len = phx.own_len;
    ui.peaks_to = 0;                     /* (its own columns again) */
    {   /* (3f: its own note loop, as it was; LOOP on or off as now) */
        uint32_t lr = loop_run;
        if (!phx.own_loop_n || eng_loop_import(phx.own_loop, phx.own_loop_n) != 0)
            eng_loop_empty();
        loop_run = lr;
        for (i = 0; i < NTGT; i++)
            mod_now[i] = 0.0f;
    }
    ph_live = 0;                         /* (the FM-1's engine on again, from silence) */
    eng_genes_off();
    ui.redraw = 1;
    app_say("PHONE", why);
}
static void ph_tick(uint32_t now)        /* (each frame) the PINGs out; the phone gone quiet */
{
    if (!ph.on)
        return;
    if (now - ph.heard > PH_LOST_MS) {
        ph_drop("LOST");
        return;
    }
    if (now - ph.sent >= PH_PING_MS && plat_sysex_room() >= 16u) {
        uint32_t c = ++ph.pings & 0x0FFFFFFFu;
        ph_send(0x41, &c, 1);
        ph.sent = now;
    }
    {
        uint8_t d[PH_BLK], f[6u + PH_BLK + PH_BLK / 7u + 2u], region;
        uint32_t k, i, n, off;
        for (k = 0; k < 8u; k++) {       /* (the settings: 8 blocks hashed a frame) */
            i = ph.scan;
            ph.scan = (uint8_t)((ph.scan + 1u) % PH_NB);
            n = ph_block(i, d, &region, &off);
            if (ph_hash(d, n) != ph.sum[i])
                ph.due |= 1ull << i;
        }
        if (now - ph.rr_t >= 100u) {     /* (one anyway, round them all) */
            ph.due |= 1ull << ph.rr;
            ph.rr = (uint8_t)((ph.rr + 1u) % PH_NB);
            ph.rr_t = now;
        }
        if (ph.ev8 && plat_sysex_room() >= 16u) {   /* 3e: LAYOUT TAKEN, before the table it's about */
            uint8_t e8[6] = {PE_LAYOUT, 0, 0, 0, 0, 0};
            bk_send(0x43, e8, 6);
            ph.evs++;
            ph.ev8 = 0;
        }
        while (!ph.ev8 && ph.due && plat_sysex_room() >= 64u) {
            for (i = 0; !(ph.due >> i & 1u); i++)
                ;
            ph.due &= ~(1ull << i);
            n = ph_block(i, d, &region, &off);
            ph.sum[i] = ph_hash(d, n);
            f[0] = region;
            bk_put32(f + 1, off);
            bk_send(0x42, f, 6u + bk_enc(d, n, f + 6));
            ph.sets++;
        }
        while (ph.aqn && !(ph.due & PH_TBL) && plat_sysex_room() >= 64u) {   /* 3e: the ASKs (the table first) */
            for (k = 0; k < 5u; k++)
                bk_put32(f + 5u * k, phx.aq[0][k]);
            bk_send(0x44, f, 25u);
            ph.asks++;
            for (k = 1; k < ph.aqn; k++)
                for (i = 0; i < 5u; i++)
                    phx.aq[k - 1u][i] = phx.aq[k][i];
            ph.aqn--;
        }
    }
    {   /* 3c, the events: the one-shots queued, then the keys' and the transport's state when it changed (and each
         * second anyway, mending a lost one) */
        uint8_t f[64];
        uint32_t i, n;
        uint16_t h;
        int again = now - ph.snap_t >= 1000u;
        while (ph.qn && plat_sysex_room() >= 16u) {
            f[0] = ph.qt[0];
            bk_put32(f + 1, ph.qa[0]);
            bk_send(0x43, f, 6);
            ph.evs++;
            for (i = 1; i < ph.qn; i++)
                ph.qt[i - 1] = ph.qt[i], ph.qa[i - 1] = ph.qa[i];
            ph.qn--;
        }
        n = ph_keys(f);
        h = ph_hash(f, n);
        if ((h != ph.hk || again) && plat_sysex_room() >= 64u) {
            bk_send(0x43, f, n);
            ph.hk = h;
            ph.evs++;
        }
        n = ph_transport(f);
        h = ph_hash(f, n);
        if ((h != ph.ht || again) && plat_sysex_room() >= 64u) {
            bk_send(0x43, f, n);
            ph.ht = h;
            ph.evs++;
        }
        if (again)
            ph.snap_t = now;
    }
}
/* LAYOUT (53): flags, nsplice, reel_len; with flag 1 (a preset loaded, the link made) each splice's start and rate
 * after them (5 + 1 bytes). Without: the reel's length only (recording, an ASK done) */
static void ph_layout(const uint8_t *b, uint32_t n)
{
    uint32_t fl, ns, len, i;
    if (n < 15u)
        return;
    fl = bk_get32(b), ns = bk_get32(b + 5), len = bk_get32(b + 10);
    if (len > reel_cap())
        return;
    if (fl & 1u) {
        if (ns < 1u || ns > NSPLICE || n < 15u + 6u * ns)
            return;
        for (i = 0; i < ns; i++) {       /* (in order, inside the reel, at a rate there is) */
            uint32_t st = bk_get32(b + 15u + 6u * i);
            if ((len ? st >= len : st) || (i && st <= bk_get32(b + 15u + 6u * (i - 1u))) || b[19u + 6u * i] >= NRATE)
                return;
        }
        for (i = 0; i < ns; i++) {
            splice[i].start = bk_get32(b + 15u + 6u * i);
            splice[i].rate = b[19u + 6u * i];
        }
        nsplice = ns;
        if (cur >= ns)
            cur = ns - 1u;
        ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
        ph.lay = 1;
        ph.ev8 = 1;                      /* (EVENT 8 out first, then the table: the phone takes the table's starts, rates
                                          * and nsplice from the SETs after it; ph_tick, when there's room) */
        ph.due |= PH_TBL;
    }
    reel_len = len;
    if ((fl & 2u) && recording) {        /* (the phone's REC stopped by itself: its reel full, SOS>END at the end) */
        recording = REC_OFF;
        app_say("RECORDED", len >= reel_cap() - 2205u ? "REEL FULL" : "");
    }
    ph.layouts++;
    ui.redraw = 1;
}
/* SETTINGS (56): region, offset, the bytes packed, as SET: a preset the phone loaded (REVERT, or its own screen), a
 * control turned on the phone's page; region 2: cur (the splice chosen there; nsplice stays the FM-1's) */
static void ph_settings(const uint8_t *b, uint32_t n)
{
    static uint8_t d[PH_BLK + 8u];
    uint32_t region = b[0], off = bk_get32(b + 1), k, m;
    volatile uint8_t *to;
    if (n < 7u || n - 6u > PH_BLK + (PH_BLK + 6u) / 7u)
        return;
    m = bk_dec(b + 6, n - 6u, d);
    if (m > PH_BLK || region > 2u)
        return;
    if (region == 2u) {
        uint32_t c = (uint32_t)(d[0] | d[1] << 8 | d[2] << 16 | (uint32_t)d[3] << 24);
        if (off == 8u && m >= 4u && c < nsplice) {   /* (the splice shown, scrolled on the phone's page: as SELECT) */
            shown_touch(plat_ms());
            ui.shown = (int32_t)c;
            ui.redraw = 1;
            return;
        }
        if (off == 0u && m >= 4u && c < nsplice) {
            cur = c;
            ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
            ui.redraw = 1;
        }
        return;
    }
    if (region == 0u) {
        if (off + m > sizeof(glob_t) || (off == 0u && (m < 4u || (uint32_t)(d[0] | d[1] << 8 | d[2] << 16 |
                                                                              (uint32_t)d[3] << 24) != SET_MAGIC)))
            return;                      /* (settings of another build: not taken) */
        to = (volatile uint8_t *)&G + off;
    } else {
        if (off + m > sizeof(splice_t) * NSPLICE)
            return;
        to = (volatile uint8_t *)&splice[0] + off;
    }
    for (k = 0; k < m; k++)
        to[k] = d[k];
    ph.touched = 1;
    ui.redraw = 1;
}
/* LOOP (58): the phone's note loop as eng_loop_export gives it (total 4: none), when it changes: its total bytes, this
 * chunk's offset, the chunk (packed, 256 bytes at most). Whole, it goes into the FM-1's engine (idle: the loop's page
 * reads it there); the FM-1's own is aside (back on the way out) */
static void ph_loop(const uint8_t *b, uint32_t n)
{
    uint32_t total, off, m;
    if (n < 11u || n - 10u > 256u + 37u)
        return;
    total = bk_get32(b), off = bk_get32(b + 5);
    if (total > PH_LOOP_MAX || total > sizeof lbuf || total < 4u)
        return;
    if (off == 0u)
        phx.lp_total = total, phx.lp_got = 0;
    if (total != phx.lp_total || off != phx.lp_got)
        return;                          /* (a chunk missed: wait for the next whole one) */
    if (off + (n - 10u) * 7u / 8u > PH_LOOP_MAX)
        return;
    m = bk_dec(b + 10, n - 10u, (uint8_t *)lbuf + off);
    if (off + m > total)
        return;
    phx.lp_got = off + m;
    if (phx.lp_got == total) {
        uint32_t lr = loop_run;          /* (LOOP on or off is the FM-1's own: kept) */
        if (total == 4u || eng_loop_import(lbuf, total) != 0)
            eng_loop_empty();
        loop_run = lr;
        phx.lp_total = 0;
        ph.loops++;
        ph.touched = 1;                  /* (the engine's loop now the phone's: no backup till standalone) */
        ui.redraw = 1;
    }
}
static void ph_sysex(const uint8_t *p, uint32_t n, uint32_t now)   /* a frame from the phone (50 .. 5F) */
{
    if (p[3] == 0x50u) {                 /* HELLO: version, build, capacity, rate, its session (a number of its own) */
        uint32_t sid = n >= 29u ? bk_get32(p + 24) : 0u;
        uint32_t v[5] = {PH_VERSION, sizeof(glob_t), sizeof(splice_t), NSPLICE, sid};
        if (ph.on && sid != ph.sid) {    /* (another phone while one is linked: BUSY, its session; nothing else) */
            if (plat_sysex_room() >= 32u)
                ph_send(0x45, &sid, 1);
            ph.busy++;
            return;
        }
        if (plat_sysex_room() >= 32u)    /* (answered either way: the app reads the FM-1's version; WELCOME carries the
                                          * session, so only that phone links. Not while the computer reads nothing: a
                                          * send would wait; the phone says HELLO again) */
            ph_send(0x40, v, 5);
        if (n < 9u || bk_get32(p + 4) != PH_VERSION) {
            app_say("PHONE", n >= 9u && bk_get32(p + 4) > PH_VERSION ? "UPDATE FM-1" : "UPDATE APP");
            return;
        }
        ph.heard = ph.sent = now;
        if (!ph.on) {
            uint32_t i;
            for (i = 0; i < NSPLICE; i++)    /* (3e: the FM-1's own reel's table aside; its samples stay) */
                phx.own[i] = splice[i];
            phx.own_n = nsplice, phx.own_cur = cur, phx.own_len = reel_len;
            phx.own_loop_n = loop_st == LS_PLAY ? eng_loop_export(phx.own_loop, sizeof phx.own_loop) : 0u;
            phx.lp_total = phx.lp_got = 0;
            ph.cap = n >= 19u ? bk_get32(p + 14) : 0u;
            ph.sid = sid;
            ph.lay = ph.touched = 0, ph.aqn = 0, ph.ev8 = 0;
            ph.view_id = ph.view_n = ph.view_t = 0;
            ph.save_id = ph.load_id = 0;
            phx.cv_cols = phx.cv_n = 0;
            ui.peaks_to = 0;                 /* (the phone's overview: VIEW 0) */
            ph.on = 1;
            ph.links++;
            ph.due = (1ull << PH_NB) - 1u;   /* (linked: every block across) */
            ph.hk = ph.ht = 0;               /* (and the keys' and transport's state) */
            ph.qn = 0;
            ph.snap_t = now - 1000u;
            ph.states = 0;
            ph_live = 1;                     /* (the FM-1's engine idle: the phone's sound through) */
            ph.rr_t = now;
            ui.redraw = 1;
            app_say("PHONE", "LINKED");
        } else {                         /* (a HELLO while linked: the phone started again, its copy empty: everything
                                          * across again, now, not over the next 4 s; the FM-1's own reel stays aside) */
            ph.due = (1ull << PH_NB) - 1u;
            ph.hk = ph.ht = 0;
            ph.snap_t = now - 1000u;
            ph.lay = 0;
        }
        return;
    }
    if (!ph.on)
        return;
    ph.heard = now;                      /* (any frame: still there) */
    if (p[3] == 0x52u) {                 /* STATE: the phone's engine's, into the screen's variables */
        static ph_state_t st;            /* (a frame of exactly its packed size only: 8 bytes for each 7) */
        uint32_t k;
        if (n - 4u != sizeof st + (sizeof st + 6u) / 7u || bk_dec(p + 4, n - 4u, (uint8_t *)&st) != sizeof st ||
            st.version != PH_STATE_VERSION)
            return;
        ph_state_apply(&st);
        for (k = 0; k < NTRACK; k++)
            ph.len_now[k] = st.len_now[k];
        renders = renders + 1u;          /* (the meters: they read the peaks once a block; the engine is idle) */
        ph.states++;
    } else if (p[3] == 0x53u)            /* LAYOUT: the phone's reel changed */
        ph_layout(p + 4, n - 4u);
    else if (p[3] == 0x54u && n >= 24u) {   /* VIEW: id, first, samples, columns, then each column's loudest */
        uint32_t id = bk_get32(p + 4), first = bk_get32(p + 9), ns = bk_get32(p + 14), cols = bk_get32(p + 19), c;
        const uint8_t *pk = p + 24;
        if (cols > WAVE_W || n - 24u < cols)
            return;
        if (id == 0u) {                  /* the overview: as far as recorded, a column each reel_cap() / WAVE_W */
            for (c = 0; c < cols; c++)
                ui.peak[c] = (uint8_t)(pk[c] * 34u / 127u);
            ui.peaks_to = cols;
        } else if (id == ph.view_id && ns) {
            for (c = 0; c < cols; c++)
                phx.cv[c] = pk[c];
            phx.cv_first = first, phx.cv_n = ns, phx.cv_cols = cols;
        }
        ui.redraw = 1;
        ph.views++;
    } else if (p[3] == 0x55u && n >= 14u) {   /* DONE: an ASK's id, its result (0 ok) */
        uint32_t id = bk_get32(p + 4);
        ph.done_rc = bk_get32(p + 9);
        ph.dones++;
        if (id && id == ph.save_id) {
            ph.save_id = 0;
            if (!ph.done_rc)
                ui.set_dirty = 0, ui.anim_t = now ? now : 1u;
            app_say(ph.done_rc ? "REEL SAVE" : "REEL SAVED", ph.done_rc ? "FAILED" : "ON PHONE");
        } else if (id && id == ph.load_id) {
            ph.load_id = 0;
            app_say(ph.done_rc ? "REVERT" : "REVERTED", ph.done_rc ? "FAILED" : "");
        }
    } else if (p[3] == 0x56u && n >= 10u)   /* SETTINGS: a preset loaded on the phone, a block as SET's */
        ph_settings(p + 4, n - 4u);
    else if (p[3] == 0x57u) {            /* 3f, MOD: the targets modulated now (app/phstate.h) */
        uint32_t m = n - 4u;
        if (m <= PH_MOD_MAX + (PH_MOD_MAX + 6u) / 7u && ph_mod_apply(phx.mb, bk_dec(p + 4, m, phx.mb)) == 0)
            ph.mods++;
    } else if (p[3] == 0x58u)            /* LOOP: the phone's note loop, a chunk */
        ph_loop(p + 4, n - 4u);
    else if (p[3] == 0x5Au && n >= 9u)   /* KEY: the phone's page's keys held (the FM-1's keys' bits), as its own */
        ph_kin = bk_get32(p + 4) & 0x07FFFFFFu;
    else if (p[3] == 0x59u && n >= 9u) {   /* PLAY: pressed on the phone's page (on 1, off 0), as the FM-1's button */
        uint32_t on = bk_get32(p + 4);
        if (!on && latched) {
            latched = 0;
            app_say("STOP", "");
        } else if (on && !latched && reel_len) {
            latched = 1;
            app_say(G.seq_on ? "SEQUENCE" : "PLAY", "");
        }
    }
    else if (p[3] == 0x5Fu)              /* BYE */
        ph_drop("BYE");
}

static uint32_t cpu_hi;                     /* the CPU's highest since the last 0x60 asked (app_frame) */
int app_sysex(const uint8_t *p, uint32_t n)
{
    static uint8_t raw[BK_CHUNK + 8u];
    uint32_t now = plat_ms();
    if (n < 4u || p[0] != 0x7Du || p[1] != 0x52u || p[2] != 0x4Cu)
        return 0;
    if (p[3] >= 0x50u && p[3] <= 0x5Fu) {   /* phone mode */
        ph_sysex(p, n, now);
        return 1;
    }
    switch (p[3]) {
    case 0x60: {                         /* the load, for a test from the computer: CPU now, its highest since the last
                                          * ask, the page, xruns since the start (F0 7D 52 4C 60 c h p x0..x4 F7) */
        uint8_t b[8];
        uint32_t c = plat_cpu_pct(), x = plat_xruns();
        b[0] = (uint8_t)(c > 127u ? 127u : c), b[1] = (uint8_t)(cpu_hi > 127u ? 127u : cpu_hi), b[2] = (uint8_t)ui.page;
        b[3] = (uint8_t)(x & 127u), b[4] = (uint8_t)(x >> 7 & 127u), b[5] = (uint8_t)(x >> 14 & 127u);
        cpu_hi = 0;
        bk_send(0x60, b, 6u);
        break;
    }
    case 0x01:                           /* a backup */
        bk_dump_start();
        break;
    case 0x21:                           /* a restore: asked first */
        if (n < 14u || recording || ui.saving || bk.state != BK_IDLE || ph_reel()) {
            bk_send32(0x37, 0, 0);
            break;
        }
        bk.total = bk_get32(p + 4);
        bk.want_crc = bk_get32(p + 9);
        if (bk.total < sizeof(bk_hdr_t) || bk.total > sizeof(bk_hdr_t) + sizeof(glob_t) + sizeof bk_sp + PLAT_STORE_MAX +
                                                          2u * REEL_N) {
            bk_send32(0x36, 3, 0);
            break;
        }
        bk.state = BK_ASK;
        bk.t = now;
        ui.redraw = 1;
        bk_send32(0x31, 0, 0);
        app_say("RESTORE FROM USB?", "EDIT YES");
        ui.msg_until = now + 30000u;
        break;
    case 0x22: {                         /* a restore's frame: in order */
        uint32_t off, m;
        if (bk.state != BK_RECV || n < 9u)
            break;
        off = bk_get32(p + 4);
        if (off != bk.off) {
            bk_fail(4);
            break;
        }
        m = bk_dec(p + 9, n - 9u, raw);
        if (m > BK_CHUNK || off + m > bk.total) {
            bk_fail(5);
            break;
        }
        bk.crc = crc_upd(bk.crc, raw, m);
        if (off < sizeof(bk_hdr_t)) {    /* (the header first: where the rest goes) */
            uint32_t k;
            for (k = 0; k < m && off + k < sizeof(bk_hdr_t); k++)
                ((uint8_t *)&bk.h)[off + k] = raw[k];
            if (off + m >= sizeof(bk_hdr_t) &&
                (bk.h.magic != 0x4B424C52u || bk.h.version != BK_VERSION || bk.h.gsize > sizeof(glob_t) ||
                 bk.h.spsize != sizeof bk_sp || bk.h.len > REEL_N || bk.h.loop_n > sizeof lbuf ||
                 bk.h.nsplice < 1u || bk.h.nsplice > NSPLICE ||
                 sizeof(bk_hdr_t) + bk.h.gsize + bk.h.spsize + bk.h.loop_n + 2u * bk.h.len != bk.total)) {
                bk_fail(6);
                break;
            }
            for (k = 0; k < sizeof bk_g; k++)   /* (what the backup's settings do not hold: none) */
                ((uint8_t *)&bk_g)[k] = 0;
        }
        if (off + m > sizeof(bk_hdr_t)) {
            uint32_t a = off < sizeof(bk_hdr_t) ? sizeof(bk_hdr_t) - off : 0u;
            bk_copy(off + a, raw + a, m - a, 1);
        }
        bk.off = off + m;
        bk.t = now;
        bk_send32(0x34, off, 0);
        break;
    }
    case 0x23: {                         /* the end: all there, the CRC right: in place, kept */
        uint32_t i;
        int ok;
        if (bk.state != BK_RECV)
            break;
        if (bk.off != bk.total || ~bk.crc != bk.want_crc) {
            bk_fail(7);
            break;
        }
        for (i = 0; i < sizeof bk_g; i++)
            ((volatile uint8_t *)&G)[i] = ((const uint8_t *)&bk_g)[i];
        if (bk.h.gsize < sizeof(glob_t))
            track_defaults(bk.h.gsize < offsetof(glob_t, th) + sizeof G.th, bk.h.gsize < offsetof(glob_t, trk) + sizeof G.trk);
        if (!G.loop_to)                  /* (a backup from before LOOP's TO: track 1) */
            G.loop_to = 1;
        if (!G.grain)
            G.grain = 50;
        if (!G.keys_to)
            G.keys_to = 1;
        macro_fix();
        ok = glob_valid() && G.magic == SET_MAGIC;
        if (!ok) {
            bk_fail(8);
            break;
        }
        for (i = 0; i < NSPLICE; i++)
            splice[i] = bk_sp[i];
        nsplice = bk.h.nsplice;
        cur = bk.h.cur < nsplice ? bk.h.cur : 0u;
        ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
        reel_len = bk.h.len;
        if (bk.h.loop_n >= 16u)
            eng_loop_import(lbuf, bk.h.loop_n);
        else
            loop_cmd = LC_CLEAR;
        ph_ev(PE_LOOP, LC_CLEAR);        /* (a restore's loop: the phone's from its own copy, step 3e) */
        ui.peaks_to = 0;
        bk.state = BK_IDLE;
        undo_reset();
        ui.saving = now ? now : 1u;      /* (kept: SAVE held's save, the sound in after it) */
        ui.save_job = 1;
        bk_send32(0x35, bk.total, 0);
        app_say("RESTORED", "SAVING");
        break;
    }
    case 0x2F:                           /* the computer gave up */
        if (bk.state == BK_RECV || bk.state == BK_ASK)
            bk_fail(9);
        else
            bk.state = BK_IDLE;
        break;
    default: break;
    }
    return 1;
}

/* ------------------------------------------------------------ functions --- */
static uint32_t page_fn(void)            /* the function ALGO shows on this page (FN_NONE: none) */
{
    uint32_t i = ui.fn_sel[ui.page];
    return i < NPFN ? PAGES[ui.page].fn[i] : FN_NONE;
}
static void fn_text(uint32_t f, char *b)   /* its name, with its state */
{
    static const char *const LREC[4] = {"REC LOOP", "END LOOP", "DUB", "END DUB"};
    b[0] = 0;
    switch (f) {
    case FN_KEYS: text_cat(b, ui.keys_pitch ? "KEYS: PITCH" : "KEYS: SPLICES"); break;
    case FN_CUT: text_cat(b, "CUT AT PLAY"); break;
    case FN_JOIN: text_cat(b, "JOIN TO PREV"); break;
    case FN_DELETE: text_cat(b, "DELETE SPLICE"); break;
    case FN_REVERT: text_cat(b, "REVERT REEL"); break;
    case FN_CLEARREEL: text_cat(b, "CLEAR REEL"); break;
    case FN_ENVRESET: text_cat(b, "RESET ENV"); break;
    case FN_HOLD: text_cat(b, G.hold ? "HOLD: ON" : "HOLD: OFF"); break;
    case FN_FREEZE: text_cat(b, G.rfreeze == FRZ_ON ? "FREEZE: ON" : "FREEZE: OFF"); break;
    case FN_FRZONLY: text_cat(b, G.rfreeze == FRZ_ONLY ? "FREEZE ONLY: ON" : "FREEZE ONLY: OFF"); break;
    case FN_ARP: text_cat(b, G.arp_on ? "ARP: ON" : "ARP: OFF"); break;
    case FN_ARPREC: text_cat(b, arp_recording ? "END NOTES" : "REC NOTES"); break;
    case FN_ARPCLR: text_cat(b, "CLEAR NOTES"); break;
    case FN_SEQ: text_cat(b, (ui.track ? G.th[ui.track].mode == TM_SEQ : G.seq_on) ? "MODE: SEQ" : "MODE: HOLD"); break;
    case FN_TRKON: text_cat(b, G.th[ui.track % NTRACK].on ? "TRACK: ON" : "TRACK: OFF"); break;
    case FN_SYNC: text_cat(b, "SYNC ALL"); break;
    case FN_MRESET: text_cat(b, "RESET"); break;
    case FN_NUDGE: text_cat(b, "NUDGE A STEP"); break;
    case FN_TRKCLR: text_cat(b, "CLEAR TRACK"); break;
    case FN_STEPCLR: text_cat(b, "CLEAR STEP"); break;
    case FN_LOOPREC:
        text_cat(b, loop_wait == 1u ? "ARMED" : loop_wait == 2u ? "ENDING" : LREC[loop_st & 3u]);
        break;
    case FN_LOOPRUN: text_cat(b, loop_run ? "LOOP: ON" : "LOOP: OFF"); break;
    case FN_LOOPCLR: text_cat(b, "CLEAR LOOP"); break;
    case FN_LSYNC: text_cat(b, ui.page >= PG_LFO1 && ui.page <= PG_LFO4 && G.lfo[ui.page - PG_LFO1].sync
                                   ? "SYNC: BPM" : "SYNC: FREE"); break;
    case FN_LRETRIG: text_cat(b, ui.page >= PG_LFO1 && ui.page <= PG_LFO4 && G.lfo[ui.page - PG_LFO1].retrig
                                     ? "RETRIG: ON" : "RETRIG: OFF"); break;
    case FN_MCLEAR: text_cat(b, "CLEAR MACROS"); break;
    case FN_EQFLAT: text_cat(b, "FLAT"); break;
    case FN_MREVERT: text_cat(b, "REVERT TO SAVED"); break;
    case FN_K3: text_cat(b, ui.k3_tune ? "K3: TUNE" : "K3: PITCH MODE"); break;
    case FN_COPY: {                      /* "COPY 1 > 3", "COPY 2 > ALL" */
        char n[4] = {(char)('1' + ui.cp_from % NTRACK), 0, 0, 0};
        text_cat(b, "COPY ");
        text_cat(b, n);
        text_cat(b, " > ");
        n[0] = ui.cp_to >= NTRACK ? 0 : (char)('1' + ui.cp_to);
        text_cat(b, ui.cp_to >= NTRACK ? "ALL" : n);
        break;
    }
    case FN_MODON:
        text_cat(b, mod_bit(ui.page) >= 4 ? "MOD ENV: " : "LFO: ");
        text_cat(b, mod_bit(ui.page) >= 0 && G.mod_off >> mod_bit(ui.page) & 1u ? "OFF" : "ON");
        break;
    case FN_MODALL: text_cat(b, G.mod_all_off ? "ALL MOD: OFF" : "ALL MOD: ON"); break;
    case FN_MODSRC: {
        char n[8] = {ui.msrc < NLFO ? 'L' : 'E', (char)('1' + (ui.msrc < NLFO ? ui.msrc : ui.msrc - NLFO)), ':', ' ', 0};
        text_cat(b, n);
        text_cat(b, G.mod_off >> ui.msrc & 1u ? "OFF" : "ON");
        break;
    }
    default: break;
    }
}

static void track_copy(uint32_t f, uint32_t t, uint32_t what)   /* COPY: track f's onto track t (CP_*) */
{
    uint32_t i, k;
    if (what & CP_STEPS) {               /* its steps' splices (and rests), LENGTH, ADVANCE */
        for (i = 0; i < NSTEP; i++)
            trk_seq(t)[i] = trk_seq(f)[i];
        *trk_len(t) = *trk_len(f);
        *trk_adv(t) = *trk_adv(f);
    }
    if (what & CP_LOCKS)                 /* the steps' own values (ENV, SPEED, SIZE, PITCH) */
        for (i = 0; i < NSTEP; i++)
            for (k = 0; k < NLOCK; k++)
                trk_lock(t)[i][k] = trk_lock(f)[i][k];
    if (what & CP_SET) {                 /* MODE, DRIFT, PITCH (TAPE / GRAIN), TUNE, LEVEL, PAN (not on / off) */
        uint8_t mode = f ? G.th[f].mode : (G.seq_on ? TM_SEQ : TM_HOLD);
        if (t)
            G.th[t].mode = mode;
        else
            G.seq_on = (uint8_t)(mode == TM_SEQ);
        G.th[t].drift = G.th[f].drift;
        G.th[t].pmode = G.th[f].pmode;
        G.th[t].tune = G.th[f].tune;
        G.th[t].level = G.th[f].level;
        G.th[t].pan = G.th[f].pan;
    }
}
static void copy_do(void)                /* COPY: FROM onto TO, or every other track */
{
    uint32_t t;
    for (t = 0; t < NTRACK; t++)
        if (t != ui.cp_from % NTRACK && (ui.cp_to >= NTRACK || t == ui.cp_to))
            track_copy(ui.cp_from % NTRACK, t, ui.cp_what);
    ui.set_dirty = 1;
}
static void copy_fade(uint32_t now)      /* (each frame) a fading copy: the target out, copied halfway, in again */
{
    uint32_t e = now - ui.cp_t, t;
    float g = e < 1500u ? 1.0f - (float)e / 1500.0f : e < 3000u ? (float)(e - 1500u) / 1500.0f : 1.0f;
    if (e >= 1500u && !ui.cp_done) {
        copy_do();
        ui.cp_done = 1;
    }
    for (t = 0; t < NTRACK; t++)
        trk_gain[t] = t != ui.cp_from % NTRACK && (ui.cp_to >= NTRACK || t == ui.cp_to) ? g : 1.0f;
    if (e >= 3000u) {
        ui.cp_t = 0;
        app_say("COPIED", CPWHAT[ui.cp_what & 7u]);
    }
    ui.redraw = 1;
}
static void gl_copy_now(void)            /* bk_g, bk_sp: the settings, the splices as they are now (a glide's way) */
{
    uint32_t i;
    for (i = 0; i < sizeof bk_g; i++)
        ((uint8_t *)&bk_g)[i] = ((volatile const uint8_t *)&G)[i];
    for (i = 0; i < NSPLICE; i++)
        bk_sp[i] = splice[i];
}
/* MACRO's REVERT: every macro knob's value (both pages') as last saved: the settings' from the log, a splice's from
 * the reel kept (the same splice there); the amounts gliding back, a choice at once */
static void macro_revert(uint32_t now)
{
    struct {
        uint32_t off;                    /* in the settings, or (SP_AT +) in the splices */
        uint8_t v;
    } ch[4u * 2u * NMACRO];
    const uint32_t SP_AT = 65536u;   /* (past the settings: a splice's byte) */
    const uint8_t *rh = plat_data(REEL_FL);
    uint32_t nch = 0, i, q, n_on = 0, tail = 0;
    int n, m, reel_ok = 0;
    if (bk.state != BK_IDLE) {
        app_say("REVERT", "BUSY");
        return;
    }
    glide_snap();
    for (i = 0; i < sizeof bk_g; i++)
        ((uint8_t *)&bk_g)[i] = 0;
    n = log_load(1u, &bk_g, sizeof bk_g);
    if (n < (int)offsetof(glob_t, fkey) || bk_g.magic != SET_MAGIC) {
        app_say("REVERT", "NOTHING SAVED");
        return;
    }
    m = log_load(3u, (uint8_t *)&bk_g + offsetof(glob_t, trk), LOG_TAIL);
    if (m > 0)
        tail = offsetof(glob_t, trk) + (uint32_t)m;   /* (the settings saved: up to n, and trk .. tail) */
    if (rh) {                            /* the reel kept: its splices' values */
        uint32_t c;
        for (i = 0, c = 0; i < 4u; i++)
            c |= (uint32_t)rh[offsetof(reel_hdr_t, crc) + i] << (8u * i);
        reel_ok = rh[0] == (REEL_MAGIC & 0xFFu) && rh[1] == (REEL_MAGIC >> 8 & 0xFFu) &&
                  rh[2] == (REEL_MAGIC >> 16 & 0xFFu) && rh[3] == (REEL_MAGIC >> 24) &&
                  crc32(rh, offsetof(reel_hdr_t, crc)) == c;
    }
    for (q = 0; q < 2u * NMACRO; q++) {
        volatile macro_t *mc = mc_at(q);
        const prm_t *mq;
        uintptr_t a, g0 = (uintptr_t)&G, s0 = (uintptr_t)&splice[0];
        uint32_t k, w;
        if (!mc->on || mc->page >= NPAGE)
            continue;
        n_on++;
        mq = &PAGES[mc->page].k[mc->k & 3u];
        ui.rt_force = mq->rt ? (int8_t)mc->rt : -1;
        ui.tk_force = mq->tk ? (int8_t)mc->rt : -1;
        if (mq->where == W_UI && (mq->off == UI_EQLO || mq->off == UI_EQHI))
            a = (uintptr_t)&G.eq[mq->off == UI_EQLO ? 0 : 4], w = 4u;   /* (four bands) */
        else if (mq->where == W_UI && mq->off == UI_TDRIFT)
            a = (uintptr_t)&G.th[(uint32_t)(ui.tk_force >= 0 ? ui.tk_force : 0) % NTRACK].drift, w = 2u;
        else
            a = (uintptr_t)prm_ptr(mq), w = 1u;
        ui.rt_force = -1;
        ui.tk_force = -1;
        for (k = 0; k < w && nch < sizeof ch / sizeof ch[0]; k++) {
            if (a + k >= g0 && a + k < g0 + sizeof(glob_t)) {   /* the settings' */
                uint32_t o = (uint32_t)(a + k - g0);
                if (o < (uint32_t)n || (o >= offsetof(glob_t, trk) && o < tail))
                    ch[nch].off = o, ch[nch].v = ((const uint8_t *)&bk_g)[o], nch++;
            } else if (a + k >= s0 && a + k < s0 + sizeof(splice_t) * NSPLICE && reel_ok) {   /* a splice's */
                uint32_t o = (uint32_t)(a + k - s0), si = o / sizeof(splice_t);
                const uint8_t *hs = rh + offsetof(reel_hdr_t, sp) + si * sizeof(splice_t);
                uint32_t st = (uint32_t)hs[0] | (uint32_t)hs[1] << 8 | (uint32_t)hs[2] << 16 | (uint32_t)hs[3] << 24;
                if (st == splice[si].start)
                    ch[nch].off = SP_AT + o, ch[nch].v = hs[o % sizeof(splice_t)], nch++;
            }
        }
    }
    if (!n_on) {
        app_say("REVERT", "NO MACROS");
        return;
    }
    gl_copy_now();                       /* (the way: now, but the macros' values as saved) */
    gl_make();
    for (i = 0; i < nch; i++) {
        if (ch[i].off >= SP_AT)
            ((uint8_t *)bk_sp)[ch[i].off - SP_AT] = ch[i].v;
        else if (gl_is(ch[i].off))
            ((uint8_t *)&bk_g)[ch[i].off] = ch[i].v;
        else
            ((volatile uint8_t *)&G)[ch[i].off] = ch[i].v;   /* (a choice: at once) */
    }
    glide_begin(&bk_g, bk_sp, now);
    ui.set_dirty = 1;
    app_say("MACROS", "REVERTED");
}
static void fn_run(uint32_t f, uint32_t now, uint32_t gap)   /* EDIT (or ALGO, one function): the function shown (a
                                                             * delete, a revert, a clear: asked first; the answer
                                                             * at least gap ms after) */
{
    char t[24];
    if (fn_asks(f) && !(ui.ask_fn == f && now - ui.ask_t < 5000u && now - ui.ask_t >= gap)) {   /* asked: again */
        if (ui.ask_fn == f && now - ui.ask_t < gap)
            return;                      /* (the same turn still going) */
        if (f == FN_DELETE && !reel_len) {
            app_say("DELETE", "REEL EMPTY");
            return;
        }
        if (f == FN_REVERT && !ph_reel() && !reel_saved()) {
            app_say("REVERT", "NO SAVED REEL");
            return;
        }
        ui.ask_fn = (uint8_t)f;
        ui.ask_t = now ? now : 1u;
        ui.ask_sp = (uint8_t)shown_sp();
        fn_text(f, t);
        app_say(t, gap ? "ALGO AGAIN" : "EDIT AGAIN");
        ui.msg_until = now + 5000u;
        return;
    }
    ui.ask_fn = 0;
    switch (f) {
    case FN_KEYS:
        ui.keys_pitch ^= 1u;
        ui.key = -1;
        app_say("KEYS", ui.keys_pitch ? "PITCH" : "SPLICES");
        break;
    case FN_CUT:
        if (splice_cut(playhead))
            say_splice();
        else
            app_say("NO CUT", "");
        break;
    case FN_JOIN:
        if (splice_join())
            say_splice();
        else
            app_say("NO JOIN", "");
        break;
    case FN_DELETE:                      /* (out, deleted, in: app_frame) */
        if (recording || ui.saving) {
            app_say("DELETE", "NOT NOW");
            break;
        }
        ui.del_sp = ui.ask_sp;
        fade_to = 0;
        ui.saving = now ? now : 1u;
        ui.save_job = 3;
        app_say("DELETING", "");
        break;
    case FN_REVERT:                      /* (a crossfade into the saved one: app_frame) */
        if (ph_reel()) {                 /* (linked: the phone loads its saved one, SETTINGS and LAYOUT, then DONE) */
            recording = REC_OFF;
            ph.load_id = ph_ask(PA_REVERT, 0, 0, 0);
            app_say("REVERT", "ON PHONE");
        } else if (!ui.saving && !ui.rv_t) {
            recording = REC_OFF;
            ui.rv_t = now ? now : 1u;
            ui.rv_a = 0.0f;
            app_say("REVERT", "");
        }
        break;
    case FN_CLEARREEL:
        reel_clear();
        app_say("REEL", "CLEARED");
        break;
    case FN_ENVRESET: {
        volatile sp_par_t *p = &splice[shown_sp()].p;
        p->att = 0;
        p->dec = 50;
        p->sus = 100;
        p->rel = 10;
        app_say("ENVELOPE", "RESET");
        break;
    }
    case FN_HOLD:
        G.hold = (uint8_t)!G.hold;
        ui.set_dirty = 1;
        app_say("HOLD", G.hold ? "ON" : "OFF");
        break;
    case FN_FREEZE:
    case FN_FRZONLY: {
        uint8_t m = f == FN_FREEZE ? FRZ_ON : FRZ_ONLY;
        G.rfreeze = G.rfreeze == m ? FRZ_OFF : m;
        ui.set_dirty = 1;
        app_say("FREEZE", G.rfreeze == FRZ_ON ? "ON" : G.rfreeze == FRZ_ONLY ? "ONLY" : "OFF");
        break;
    }
    case FN_ARP:
        G.arp_on = (uint8_t)!G.arp_on;
        ui.set_dirty = 1;
        app_say("ARP", G.arp_on ? "ON" : "OFF");
        break;
    case FN_ARPREC:
        if (arp_recording) {             /* done: PATTERN REC plays them */
            arp_recording = 0;
            if (G.arp_n)
                G.arp_pat = ARP_REC;
            int_text(G.arp_n, t);
            text_cat(t, " NOTES");
            app_say("ARP REC", t);
        } else {                         /* the keys' notes from here */
            G.arp_n = 0;
            arp_recording = 1;
            app_say("ARP REC", "KEYS");
        }
        ui.set_dirty = 1;
        break;
    case FN_ARPCLR:
        arp_recording = 0;
        G.arp_n = 0;
        if (G.arp_pat == ARP_REC)
            G.arp_pat = ARP_UP;
        ui.set_dirty = 1;
        app_say("NOTES", "CLEARED");
        break;
    case FN_SEQ:                         /* the track's MODE: its sequence, or its splice held */
        if (ui.track)
            G.th[ui.track].mode = G.th[ui.track].mode == TM_SEQ ? TM_HOLD : TM_SEQ;
        else
            G.seq_on = (uint8_t)!G.seq_on;
        ui.set_dirty = 1;
        app_say("MODE", (ui.track ? G.th[ui.track].mode == TM_SEQ : G.seq_on) ? "SEQ" : "HOLD");
        break;
    case FN_TRKON:
        G.th[ui.track % NTRACK].on = (uint8_t)!G.th[ui.track % NTRACK].on;
        ui.set_dirty = 1;
        int_text((int32_t)ui.track + 1, t);
        app_say(G.th[ui.track % NTRACK].on ? "ON: TRACK" : "OFF: TRACK", t);
        break;
    case FN_MRESET:                      /* MIDI: the tracks that follow the clock from their first step, now */
        trk_reset = (uint8_t)(G.mi_trk ? G.mi_trk : 15u);
        mclk.beats0 = 1;                 /* (the clock's count from here) */
        app_say("RESET", "STEP 1");
        break;
    case FN_SYNC:                        /* every track from its start, now */
        trk_sync = 1;
        ph_ev(PE_SYNC, 0);
        app_say("SYNC", "ALL");
        break;
    case FN_NUDGE:                       /* the track a step on, against the others */
        trk_nudge = (uint8_t)(ui.track + 1u);
        ph_ev(PE_NUDGE, ui.track + 1u);
        int_text((int32_t)ui.track + 1, t);
        app_say("NUDGE", t);
        break;
    case FN_TRKCLR: {                    /* its steps and their own values: as at first */
        uint32_t q, k2;
        for (k2 = 0; k2 < NSTEP; k2++) {
            trk_seq(ui.track)[k2] = (int8_t)(k2 < 4u ? k2 : 0u);
            for (q = 0; q < NLOCK; q++)
                trk_lock(ui.track)[k2][q] = LOCK_NONE;
        }
        *trk_len(ui.track) = 4;
        ui.set_dirty = 1;
        app_say("TRACK", "CLEARED");
        break;
    }
    case FN_STEPCLR: {
        uint32_t q, st = ui.step < NSTEP ? ui.step : 0u;
        for (q = 0; q < NLOCK; q++)
            trk_lock(ui.track)[st][q] = LOCK_NONE;
        ui.set_dirty = 1;
        int_text((int32_t)st + 1, t);
        app_say("STEP CLEARED", t);
        break;
    }
    case FN_LOOPREC: {
        static const char *const SAY[4] = {"REC", "ROUND", "DUB", "ROUND"};
        int sync = G.loop_sync && latched && G.seq_on;
        loop_cmd = LC_REC;
        ph_ev(PE_LOOP, LC_REC);
        app_say("LOOP", sync && loop_st == LS_EMPTY ? (loop_wait == 1u ? "DISARMED" : "ARMED")
                        : sync && loop_st == LS_REC ? (loop_wait == 2u ? "ROUND" : "ENDS AT START")
                                                    : SAY[loop_st & 3u]);
        break;
    }
    case FN_LOOPRUN:
        loop_run = (uint8_t)!loop_run;
        app_say("LOOP", loop_run ? "ON" : "OFF");
        break;
    case FN_LOOPCLR:
        loop_cmd = LC_CLEAR;
        ph_ev(PE_LOOP, LC_CLEAR);
        app_say("LOOP", "CLEARED");
        break;
    case FN_LSYNC:
    case FN_LRETRIG:
        if (ui.page >= PG_LFO1 && ui.page <= PG_LFO4) {
            volatile lfo_t *o = &G.lfo[ui.page - PG_LFO1];
            if (f == FN_LSYNC)
                o->sync = (uint8_t)!o->sync;
            else
                o->retrig = (uint8_t)!o->retrig;
            ui.set_dirty = 1;
            fn_text(f, t);
            app_say(t, "");
        }
        break;
    case FN_EQFLAT: {                    /* (the bands glide to 0) */
        uint32_t q;
        if (bk.state == BK_IDLE) {
            glide_snap();
            gl_copy_now();
            for (q = 0; q < NEQ; q++)
                bk_g.eq[q] = 0;
            glide_begin(&bk_g, bk_sp, now);
        } else {
            for (q = 0; q < NEQ; q++)
                G.eq[q] = 0;
        }
        ui.set_dirty = 1;
        app_say("EQ", "FLAT");
        break;
    }
    case FN_MCLEAR: {                    /* (this page's knobs; MACRO's: the top keys too) */
        uint32_t q;
        for (q = 0; q < NMACRO; q++) {
            mc_at(mbase() + q)->on = 0;
            if (ui.page != PG_MACRO2)
                G.fkey[q][1] = FN_NONE;
        }
        ui.set_dirty = 1;
        app_say("MACROS", "CLEARED");
        break;
    }
    case FN_MREVERT:
        macro_revert(now);
        break;
    case FN_MODON: {                     /* this LFO, this MOD ENV: on or off (its settings kept) */
        int32_t bit = mod_bit(ui.page);
        if (bit >= 0) {
            G.mod_off ^= (uint8_t)(1u << bit);
            ui.set_dirty = 1;
            app_say(bit >= 4 ? "MOD ENV" : "LFO", G.mod_off >> bit & 1u ? "OFF" : "ON");
        }
        break;
    }
    case FN_MODSRC:                      /* MOD: the source SELECT chose, on or off (its page's ON/OFF) */
        G.mod_off ^= (uint8_t)(1u << ui.msrc);
        ui.set_dirty = 1;
        app_say(ui.msrc < NLFO ? "LFO" : "MOD ENV", G.mod_off >> ui.msrc & 1u ? "OFF" : "ON");
        break;
    case FN_MODALL:                      /* every modulation on or off */
        G.mod_all_off ^= 1u;
        ui.set_dirty = 1;
        app_say("ALL MOD", G.mod_all_off ? "OFF" : "ON");
        break;
    case FN_COPY:                        /* COPY's FROM onto TO (every other track: ALL), WHAT says what; NOW, or
                                          * FADE 3S: the target out over 1.5 s, copied, in again over 1.5 s */
        if (ui.cp_from % NTRACK == ui.cp_to) {
            app_say("COPY", "FROM IS TO");
        } else if (ui.cp_fade) {
            ui.cp_t = now ? now : 1u;
            ui.cp_done = 0;
            app_say("COPY", "FADING");
        } else {
            copy_do();
            app_say("COPIED", CPWHAT[ui.cp_what & 7u]);
        }
        break;
    case FN_K3:                          /* TRACKS' K3: the track's TUNE, or its PITCH (TAPE / GRAIN) */
        ui.k3_tune ^= 1u;
        app_say("K3", ui.k3_tune ? "TUNE" : "PITCH MODE");
        break;
    default:
        app_say("NO FUNCTION", "");
        break;
    }
    ui.redraw = 1;
}

/* MACRO's top four keys: a function each, done from any page (as on its own page: an LFO's SYNC that LFO's) */
#define FKEY0 (NKEYS - NMACRO)           /* the first of them */
static uint32_t fkey_mask(void)
{
    uint32_t q, m = 0;
    for (q = 0; q < NMACRO; q++)
        if (G.fkey[q][1] != FN_NONE)
            m |= 1u << (FKEY0 + q);
    return m;
}
static int fn_on(uint32_t f, uint32_t pg)   /* a switch's state (the key's LED: lit while on) */
{
    switch (f) {
    case FN_KEYS: return ui.keys_pitch;
    case FN_K3: return ui.k3_tune;
    case FN_MODON: return mod_bit(pg) >= 0 && !(G.mod_off >> mod_bit(pg) & 1u);
    case FN_MODALL: return !G.mod_all_off;
    case FN_MODSRC: return !(G.mod_off >> ui.msrc & 1u);
    case FN_HOLD: return G.hold;
    case FN_FREEZE: return G.rfreeze == FRZ_ON;
    case FN_FRZONLY: return G.rfreeze == FRZ_ONLY;
    case FN_ARP: return G.arp_on;
    case FN_ARPREC: return arp_recording;
    case FN_SEQ: return G.seq_on;
    case FN_TRKON: return G.th[ui.track % NTRACK].on;
    case FN_LOOPREC: return loop_st == LS_REC || loop_st == LS_DUB || loop_wait;
    case FN_LOOPRUN: return loop_run;
    case FN_LSYNC: return pg >= PG_LFO1 && pg <= PG_LFO4 && G.lfo[pg - PG_LFO1].sync;
    case FN_LRETRIG: return pg >= PG_LFO1 && pg <= PG_LFO4 && G.lfo[pg - PG_LFO1].retrig;
    default: return 0;
    }
}
static void fn_name(uint32_t pg, uint32_t f, char *b)   /* "REVERB FREEZE: ON" */
{
    uint8_t keep = ui.page;
    char t[24];
    ui.page = (uint8_t)pg;               /* (its state as on its page) */
    fn_text(f, t);
    ui.page = keep;
    b[0] = 0;
    text_cat(b, PAGES[pg].name);
    text_cat(b, " ");
    text_cat(b, t);
}
static void fkey_run(uint32_t q, uint32_t now)   /* the key's function, as on its page */
{
    uint8_t keep = ui.page;
    ui.page = G.fkey[q][0] < NPAGE ? G.fkey[q][0] : keep;
    fn_run(G.fkey[q][1], now, 0);
    ui.page = keep;
    ui.redraw = 1;
}

static void key_down(uint32_t k)
{
    if (k >= FKEY0 && k < FKEY0 + NMACRO) {   /* MACRO's keys: finding a function, it goes there; else theirs */
        uint8_t mp, mf;
        uint32_t q = k - FKEY0;
        if (is_mpage(ui.page) && ui.mb_on && mb_fn(ui.mb_idx, &mp, &mf) == 0) {
            char t[32];
            G.fkey[q][0] = mp;
            G.fkey[q][1] = mf;
            ui.mb_on = 0;
            ui.set_dirty = 1;
            fn_name(mp, mf, t);
            app_say("KEY", t);
            return;
        }
        if (G.fkey[q][1] != FN_NONE) {
            fkey_run(q, plat_ms());
            return;
        }
    }
    uint32_t i, n = held_n;
    if (ui.page == PG_SEQ) {             /* SEQUENCE: the key is the step's splice, and the next step */
        uint32_t len = *trk_len(ui.track) < 1u ? 1u : *trk_len(ui.track);
        char t[16];
        if (k >= nsplice) {
            app_say("NO SPLICE", "");
            return;
        }
        trk_seq(ui.track)[ui.step] = (int8_t)k;
        int_text((int32_t)ui.step + 1, t);
        text_cat(t, ": ");
        {
            char s[8];
            int_text((int32_t)k + 1, s);
            text_cat(t, s);
        }
        app_say("STEP", t);
        ui.step = (uint8_t)((ui.step + 1u) % len);
        ui.set_dirty = 1;
        return;
    }
    if (reel_split()) {                  /* REEL: the key is a splice, at its own pitch or an octave off (and OCT's) */
        int32_t o, sp = key_splice(k, &o);
        if (sp < 0) {
            app_say("NO SPLICE", "");
            return;
        }
        cur = (uint32_t)sp;
        ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
        ui.key_oct = o;
        say_splice();
    }
    if (arp_recording && ui.page != PG_SEQ) {   /* the ARP's notes: this one, as played (the scale applies after) */
        char t[8];
        if (G.arp_n < NARPSEQ) {
            int32_t v = reel_split() ? 12 * ui.key_oct : (int32_t)k - KEY_C4;
            G.arp_seq[G.arp_n] = (int8_t)v;
            G.arp_n = (uint8_t)(G.arp_n + 1u);
            ui.set_dirty = 1;
            v = scale_q(v + 12 * G.octave);
            t[0] = 0;
            text_cat(t, NOTE[(v % 12 + 12) % 12]);
            app_say("NOTE", t);
            ui.redraw = 1;
        }
        if (G.arp_n >= NARPSEQ) {
            arp_recording = 0;
            G.arp_pat = ARP_REC;
            app_say("ARP REC", "FULL");
        }
    }
    ui.key = (int32_t)k;
    for (i = 0; i < n && i < 32u; i++)  /* the order the keys went down in (ARP ORDER) */
        if (held_order[i] == k)
            break;
    if (i == n && n < 32u) {
        held_order[n] = (uint8_t)k;
        held_n = (uint8_t)(n + 1u);
    }
    note = (reel_split() ? 12 * ui.key_oct : (int32_t)k - KEY_C4) + 12 * G.octave;
    if (arp_recording)                   /* (heard on the scale, as it will play) */
        note = scale_q(note);
    note_seq = note_seq + 1u;
}

static void key_up(uint32_t k)
{
    uint32_t i, j = 0, n = held_n;
    for (i = 0; i < n && i < 32u; i++)
        if (held_order[i] != k)
            held_order[j++] = held_order[i];
    held_n = (uint8_t)j;
    if (reel_split() && ui.key == (int32_t)k) {   /* REEL: back to the splice of the key still held last */
        for (i = j; i-- > 0u;) {
            int32_t o, sp = key_splice(held_order[i], &o);
            if (sp >= 0 && all_keys() >> held_order[i] & 1u) {
                cur = (uint32_t)sp;
                ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
                ui.key = (int32_t)held_order[i];
                ui.key_oct = o;
                note = 12 * (o + G.octave);
                note_seq = note_seq + 1u;
                break;
            }
        }
    }
}

static void input(void)
{
    uint32_t keys = all_keys(), btn = plat_buttons(), k, now = plat_ms();
    midi_keys_out(plat_keys() | ph_kin);   /* (NOTES OUT: the keys played here, not MIDI's own) */
    int32_t e;
    {   /* the screensaver: anything touched wakes the screen; a button or a knob only that (the keys still play) */
        int moved = (btn & ~ui.btn) != 0;
        if (ui.saver)
            for (k = 0; k < NE; k++)
                moved |= plat_enc((int)k) != 0;   /* (the turn spent on waking) */
        if (moved || keys != ui.keys || btn != ui.btn || !ui.last_in)
            ui.last_in = now ? now : 1u;
        if (ui.saver && ui.last_in == (now ? now : 1u)) {
            ui.saver = 0;
            lcd_fill(0, 0, 240, 240, C_BLACK);
            ui.redraw = 1;
            if (moved)
                ui.btn = btn;            /* (no press seen: the wake took it) */
        }
    }
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        if ((keys & bit) && !(ui.keys & bit))
            key_down(k);
        else if (!(keys & bit) && (ui.keys & bit))
            key_up(k);
    }
    key_splices = (uint8_t)reel_split();
    {
        uint32_t ko, kp;
        reel_keys(&ko, &kp);
        held = (ui.page == PG_SEQ || !reel_len ? 0u : key_splices ? keys & (ko | kp) : keys) & ~fkey_mask();
    }   /* (SEQUENCE: the keys
                                                                                              * program, they do not play) */
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        switch (k) {
        case B_PLAY:
            if (latched) {
                latched = 0;
                app_say("STOP", "");
            } else if (reel_len) {
                latched = 1;
                app_say(G.seq_on ? "SEQUENCE" : "PLAY", "");
            } else {
                app_say("REEL", "EMPTY");
            }
            break;
        case B_REC:                      /* (RECORD's MODE: a new splice, or sound on sound; its SOURCE) */
            if (recording) {
                recording = REC_OFF;
                app_say("RECORDED", "");
            } else if (G.rmode != RM_NEW) {   /* sound on sound: into the current splice from its CURSOR, round and
                                               * round (SOS) or to its end (SOS>END) */
                uint32_t b0, b1;
                cur = shown_sp();        /* (into the splice shown: chosen to record into, it plays now) */
                splice_bounds(cur, &b0, &b1);
                if (b1 - b0 >= 220u) {
                    recording = REC_SOS;
                    app_say(G.rmode == RM_SOSEND ? "SOS>END" : "SOS", "");
                } else {
                    app_say("SOS", "NO SPLICE");
                }
            } else if (rec_start()) {
                say_splice();
            } else {
                app_say("REEL FULL", "SOS OR DELETE");
            }
            break;
        case B_EDIT:                     /* the function ALGO shows: when let go (held with OCT: undo, redo) */
            ui.edit_used = (uint8_t)bk_answer(1, now);   /* (a restore asking: yes) */
            break;
        case B_HOME:
            if (bk_answer(0, now))       /* (a restore asking: no) */
                break;
            /* fall through */
        case B_ENV:
        case B_LFO:
        case B_FX:
        case B_GLO:
        case B_ARP:
        case B_SEQ:
        case B_SEL: {                    /* a section: at its page last up; in it already: REEL (SEL: MACRO) */
            uint32_t sc;
            for (sc = 0; sc < NSEC && SECTIONS[sc].button != k; sc++)
                ;
            if (sc < NSEC)
                page_to(PAGES[ui.page].sec == sc ? (sc == SEC_HOME ? PG_REEL : ui.sec_last[SEC_HOME])
                                                 : ui.sec_last[sc]);   /* (again: HOME's page last up; HOME
                                                                        * again: REEL) */
            break;
        }
        case B_OCTDN:
        case B_OCTUP: {
            int32_t o = clamp(G.octave + (k == B_OCTUP ? 1 : -1), OCT_MIN, OCT_MAX);
            char t[8];
            if (btn >> B_EDIT & 1u) {    /* EDIT held: undo (OCT-), redo (OCT+); EDIT's own not done then */
                ui.edit_used = 1;
                undo_step(k == B_OCTDN, now);
                break;
            }
            if (o != G.octave) {
                G.octave = (int8_t)o;
                ui.set_dirty = 1;
                if (ui.key >= 0)
                    note = (reel_split() ? 12 * ui.key_oct : ui.key - KEY_C4) + 12 * o;
                signed_text(o, t);
                app_say("OCTAVE", t);
            }
            break;
        }
        case B_SAVE:                     /* let go: the settings; held a second: the reel too (below) */
            ui.save_t = now ? now : 1u;
            break;
        default: break;
        }
    }
    if ((ui.btn >> B_EDIT & 1u) && !(btn >> B_EDIT & 1u)) {   /* EDIT let go: its function (not after an undo) */
        if (!ui.edit_used)
            fn_run(page_fn(), now, 0);
        ui.edit_used = 0;
    }
    if (ui.save_t) {                     /* SAVE: a press the settings, held a second the reel with them */
        if (!(btn >> B_SAVE & 1u)) {
            ui.save_t = 0;
            if (settings_save() == 0) {
                ui.set_dirty = 0;
                ui.anim_t = now ? now : 1u;      /* (the scene: app_frame) */
                app_say("SAVED", "");
            } else {
                app_say("SAVE", "FAILED");
            }
        } else if (now - ui.save_t >= 1000u) {
            ui.save_t = 0;
            if (!reel_len) {
                app_say("REEL", "EMPTY");
            } else if (ph_reel()) {      /* (linked: the phone keeps it, a preset; DONE says how it went) */
                recording = REC_OFF;
                ph.save_id = ph_ask(PA_SAVE, 0, 0, 0);
                app_say("SAVING", "ON PHONE");
            } else if (!ui.saving) {     /* the sound fades out first (app_frame saves, then fades it in) */
                recording = REC_OFF;     /* (the reel stays as it is now) */
                fade_to = 0;
                ui.saving = now ? now : 1u;
                ui.save_job = 1;
                app_say("SAVING", "");
            }
        }
    }
    for (k = 0; k < NE; k++) {
        const prm_t *p = 0;
        char t[24];
        if ((e = plat_enc((int)k)) == 0)
            continue;
        ui.redraw = 1;
        ui.last_in = now ? now : 1u;     /* (a knob is a touch: the screensaver waits) */
        if (k != EN_SELECT && k != EN_PRESET)
            glide_snap();                /* (a value turned while gliding: where it was going, then the turn) */
        if (k == EN_SELECT) {            /* within the page: the splice, or the step */
            ui.ask_fn = 0;               /* (another one: a question asked goes) */
            if (PAGES[ui.page].sel == SEL_SPLICE) {
                shown_touch(now);        /* (the settings shown: what plays stays) */
                ui.shown = clamp(ui.shown + e, 0, (int32_t)nsplice - 1);
                say_splice();
            } else if (PAGES[ui.page].sel == SEL_TRACK) {   /* the track the SEQ pages edit */
                char t[8];
                uint8_t was = ui.track;
                ui.track = (uint8_t)clamp((int32_t)ui.track + e, 0, (int32_t)NTRACK - 1);
                if (ui.track != was)     /* (another track: its steps from the first) */
                    ui.step = 0;
                int_text((int32_t)ui.track + 1, t);
                app_say("TRACK", t);
            } else if (PAGES[ui.page].sel == SEL_ROUTE) {   /* K3, K4: route 1 or 2 (EQ: the bands; DELAY: the knobs) */
                uint32_t nr = ui.page == PG_MIDI ? NMIDI : ui.page == PG_EQ || ui.page == PG_GLO || (ui.page >= PG_LFO1 && ui.page <= PG_LFO4) ? 3u : 2u, r;
                r = (uint32_t)clamp((int32_t)ui.route[ui.page] + (e > 0 ? 1 : -1), 0, (int32_t)nr - 1);
                ui.route[ui.page] = (uint8_t)r;
                if (ui.page == PG_EQ)
                    app_say("BANDS", r == 0u ? "63 .. 500" : r == 1u ? "1K .. 8K" : "LOW + HIGH");
                else if (ui.page == PG_GLO)
                    app_say("KNOBS", r == 0u ? "MIXER" : r == 1u ? "GLOBAL" : "PITCH");
                else if (ui.page == PG_MIDI) {
                    char t[16];
                    t[0] = 0;
                    text_cat(t, MPART[r][0]);
                    if (MPART[r][1][0]) {
                        text_cat(t, " ");
                        text_cat(t, MPART[r][1]);
                    }
                    app_say("MIDI", t);
                }
                else if (ui.page == PG_DELAY)
                    app_say("KNOBS", r ? "SKEW COLOR HALO" : "ZONE RATE REPEATS MIX");
                else if (r == 2u)        /* (an LFO's third: K3 its OFFSET) */
                    app_say("K3", "OFFSET");
                else
                    app_say("ROUTE", r ? "2" : "1");
            } else if (PAGES[ui.page].sel == SEL_MODSRC) {   /* MOD: a route with a target (LFO 1 .. 4, MOD ENV 1
                                                              * .. 2, two each), the next or the one before */
                int32_t at = (int32_t)(ui.msrc * 2u + (ui.mr & 1u)), q = at, d = e > 0 ? 1 : -1;
                char t[24];
                do
                    q += d;
                while (q >= 0 && q < (int32_t)(2u * (NLFO + NMENV)) && !mod_route_tgt((uint32_t)q));
                if (q >= 0 && q < (int32_t)(2u * (NLFO + NMENV))) {
                    ui.msrc = (uint8_t)(q / 2), ui.mr = (uint8_t)(q % 2);
                    mod_route_name((uint32_t)q, t);
                    app_say(t, G.mod_off >> ui.msrc & 1u ? "OFF" : "ON");
                }
            } else if (PAGES[ui.page].sel == SEL_BROWSE) {   /* MACRO: a value found, a knob turned takes it */
                uint32_t n = mb_count();
                uint8_t mp, mk, mr;
                char t[32];
                ui.mb_idx = (uint16_t)(ui.mb_on ? clamp((int32_t)ui.mb_idx + e, 0, (int32_t)n - 1) : ui.mb_idx);
                ui.mb_on = 1;
                ui.mb_t = now ? now : 1u;
                if (mb_get(ui.mb_idx, &mp, &mk, &mr) == 0) {
                    mb_name(mp, mk, mr, t, 1);
                    app_say(t, "");
                } else if (mb_fn(ui.mb_idx, &mp, &mk) == 0) {
                    fn_name(mp, mk, t);
                    app_say(t, "");
                }
            } else if (PAGES[ui.page].sel == SEL_STEP) {   /* the steps, on into the next track's (track 1's first
                                                              * .. track 4's last) */
#define TLEN(t) (*trk_len(t) < 1u ? 1u : *trk_len(t) > NSTEP ? NSTEP : *trk_len(t))
                int32_t st = (int32_t)ui.step + (e > 0 ? 1 : -1);
                uint8_t was = ui.track;
                char t[24], n[8];
                if (st >= (int32_t)TLEN(ui.track)) {
                    if (ui.track + 1u < NTRACK)
                        ui.track++, st = 0;
                    else
                        st = (int32_t)TLEN(ui.track) - 1;
                } else if (st < 0) {
                    if (ui.track)
                        ui.track--, st = (int32_t)TLEN(ui.track) - 1;
                    else
                        st = 0;
                }
#undef TLEN
                ui.step = (uint8_t)st;
                t[0] = 0;
                if (ui.track != was) {   /* (another track: which) */
                    text_cat(t, "TRACK ");
                    int_text((int32_t)ui.track + 1, n);
                    text_cat(t, n);
                    text_cat(t, " STEP");
                } else {
                    text_cat(t, "STEP");
                }
                int_text((int32_t)ui.step + 1, n);
                app_say(t, n);
            }
            continue;
        }
        if (k == EN_PRESET) {            /* the pages of the section */
            const section_t *sc = &SECTIONS[PAGES[ui.page].sec];
            int32_t at = clamp((int32_t)sec_pos(ui.page) + e, 0, (int32_t)sc->n - 1);   /* (no wrap: far left is
                                                                                          * the first) */
            if (sc->pg[at] != ui.page)
                page_to(sc->pg[at]);
            continue;
        }
        if (k == EN_ALGO) {              /* the page's functions: EDIT does the one shown */
            uint32_t n = 0;
            char t[24];
            while (n < NPFN && PAGES[ui.page].fn[n] != FN_NONE)
                n++;
            if (ui.page == PG_GLO) {     /* GLOBAL: ALGO is TAIL (how a new note meets the one before) */
                const prm_t *q = &PAGES[PG_VOICE].k[0];
                prm_set(q, prm_get(q) + e);
                ui.set_dirty = 1;
                prm_text(q, t);
                app_say("TAIL", t);
                continue;
            }
            if (!n) {
                app_say("NO FUNCTION", "");
                continue;
            }
            if (n == 1u) {               /* one function: the turn does it (once a turn; a reset or a clear: asks) */
                if (now - ui.algo_t >= 400u || (ui.ask_fn == PAGES[ui.page].fn[0] && now - ui.ask_t >= 400u))
                    fn_run(PAGES[ui.page].fn[0], now, 400u);
                ui.algo_t = now;
                continue;
            }
            ui.ask_fn = 0;
            ui.fn_sel[ui.page] = (uint8_t)clamp((int32_t)ui.fn_sel[ui.page] + e, 0, (int32_t)n - 1);   /* (no wrap) */
            fn_text(page_fn(), t);
            app_say(t, "EDIT: DO");
            continue;
        }
        if (k >= EN_K1 && k <= EN_K4 && is_mpage(ui.page)) {   /* MACRO: the knob's value; finding: it takes it */
            uint32_t q = k - EN_K1;
            volatile macro_t *mc = mc_at(mbase() + q);
            char t[32], v[16];
            if (ui.mb_on) {
                uint8_t mp, mk, mr;
                if (mb_fn(ui.mb_idx, &mp, &mk) == 0) {   /* (a function: a top key takes it) */
                    app_say("A FUNCTION", "TO A TOP KEY");
                    continue;
                }
                if (mb_get(ui.mb_idx, &mp, &mk, &mr) == 0) {
                    mc->page = mp, mc->k = mk, mc->rt = mr, mc->on = 1;
                    ui.set_dirty = 1;
                    mb_name(mp, mk, mr, t, 1);
                    app_say(q == 0u ? "K1:" : q == 1u ? "K2:" : q == 2u ? "K3:" : "K4:", t);
                }
                ui.mb_on = 0;
                continue;
            }
            if (!mc->on) {
                app_say("EMPTY", "SELECT: FIND ONE");
                continue;
            }
            {
                const prm_t *mq = &PAGES[mc->page].k[mc->k];
                ui.rt_force = mq->rt ? (int8_t)mc->rt : -1;
                ui.tk_force = mq->tk ? (int8_t)mc->rt : -1;
                prm_set(mq, prm_get(mq) + (mq->fmt == F_ENUM || mq->fmt == F_ENUMO || mq->fmt == F_ONOFF ? (e > 0 ? 1 : -1) : e));
                prm_text(mq, v);
                ui.rt_force = -1;
                ui.tk_force = -1;
                if (mq->tk)
                    ui.set_dirty = 1;
                if (mq->where == W_G)
                    ui.set_dirty = 1;
                mb_name(mc->page, mc->k, mc->rt, t, 0);
                app_say(t, v);
            }
            continue;
        }
        if (k == EN_K4 && (ui.page == PG_SPLICE || ui.page == PG_REC) && reel_len) {   /* the CURSOR: where SOS
                                                                                       * starts, heard as it turns */
            uint32_t a = (uint32_t)(e < 0 ? -e : e), step = 64u, c = shown_sp(), s0, s1, L, at;
            char t[24];
            step *= a >= 3u ? 64u : a == 2u ? 8u : now - ui.enc_t < 60u ? 4u : 1u;   /* faster turns: further */
            ui.enc_t = now;
            splice_bounds(c, &s0, &s1);
            L = s1 - s0;
            at = rec_cursor < L ? rec_cursor : 0u;
            at = (uint32_t)clamp((int32_t)at + (e > 0 ? 1 : -1) * (int32_t)step, 0, (int32_t)(L > 1u ? L - 1u : 0u));
            rec_cursor = at;
            scrub_at = s0 + at;
            scrub_rate = splice[c].rate;
            scrub_on = 1;
            ui.scrub_t = now ? now : 1u;
            pos_text(s0 + at, splice[c].rate, t);
            app_say("CURSOR", t);
            continue;
        }
        if ((k == EN_K1 || k == EN_K2) && ui.page == PG_SPLICE && reel_len) {   /* the splice's start, or its end */
            uint32_t a = (uint32_t)(e < 0 ? -e : e), step = 64u, c = shown_sp(), s0, s1, lo, hi, b, at;
            char t[24];
            step *= a >= 3u ? 64u : a == 2u ? 8u : now - ui.enc_t < 60u ? 4u : 1u;   /* faster turns: further */
            ui.enc_t = now;
            splice_bounds(c, &s0, &s1);
            if (recording) {
                app_say(k == EN_K1 ? "START" : "END", "RECORDING");
                continue;
            }
            if (k == EN_K1) {            /* START: the edge with the one before (at its rate) */
                if (c && splice[c - 1u].rate != splice[c].rate) {
                    app_say("START", "RATE EDGE");
                    continue;
                }
                b = s0;
                lo = c ? splice[c - 1u].start + 220u : 0u;   /* (none shorter than 220 samples) */
                hi = s1 > s0 + 220u ? s1 - 220u : s0;
            } else {                     /* END: the edge with the one after (at its rate), or the reel's end */
                if (c + 1u >= nsplice) {
                    app_say("END", "THE REEL'S END");
                    continue;
                }
                if (splice[c + 1u].rate != splice[c].rate) {
                    app_say("END", "RATE EDGE");
                    continue;
                }
                b = s1;
                lo = s0 + 220u;
                hi = c + 2u < nsplice ? splice[c + 2u].start - 220u : reel_len - 220u;
            }
            at = (uint32_t)clamp((int32_t)b + (e > 0 ? 1 : -1) * (int32_t)step, (int32_t)lo,
                                 (int32_t)(hi > lo ? hi : lo));
            splice[k == EN_K1 ? c : c + 1u].start = at;
            scrub_at = k == EN_K1 ? at : (at > 13230u ? at - 13230u : 0u);   /* (heard from there; the end: up to it) */
            scrub_rate = splice[c].rate;
            scrub_on = 1;
            ui.scrub_t = now ? now : 1u;
            splice_bounds(c, &s0, &s1);
            pos_text(k == EN_K1 ? s0 : s1, splice[c].rate, t);
            app_say(k == EN_K1 ? "START" : "END", t);
            continue;
        }
        if (k >= EN_K1 && k <= EN_K4 && lock_idx(ui.page, k - EN_K1) >= 0) {   /* a step's own value */
            uint32_t idx = (uint32_t)lock_idx(ui.page, k - EN_K1), st = ui.step < NSTEP ? ui.step : 0u;
            volatile uint8_t *lk = &trk_lock(ui.track)[st][idx];
            const prm_t *q = &PAGES[ui.page].k[k - EN_K1];
            int32_t base = *lk != LOCK_NONE ? *lk : lock_base(st, idx);
            char t[16];
            ui.set_dirty = 1;
            if (*lk != LOCK_NONE && *lk == 0u && e < 0) {   /* below its least: the splice's again */
                *lk = LOCK_NONE;
                app_say(q->name, "SPLICE");
            } else {
                *lk = (uint8_t)clamp(base + e, 0, lock_hi(idx));
                lock_text(idx, *lk, t);
                app_say(q->name, t);
            }
            continue;
        }
        if (k >= EN_K1 && k <= EN_K4)
            p = page_k(ui.page, k - EN_K1);
        if (!p || !p->name)
            continue;
        if (p->fmt == F_DRIFT) {         /* DRIFT: 0.01 % a slow detent, further when fast (-5 .. 5 % in reach) */
            uint32_t a = (uint32_t)(e < 0 ? -e : e);
            e *= a >= 3u ? 25 : a == 2u ? 8 : now - ui.enc_t < 60u ? 3 : 1;
            ui.enc_t = now;
        } else if (ui.page == PG_MIXER || (ui.page == PG_GLO && ui.route[PG_GLO] == 0u)) {   /* MIXER: a slow detent 1 %,
                                                                                               * fast further */
            uint32_t a = (uint32_t)(e < 0 ? -e : e);
            ui.mix_t = now ? now : 1u;   /* (GLOBAL: the faders large while the levels turn) */
            e *= a >= 3u ? 4 : a == 2u ? 3 : now - ui.enc_t < 50u ? 2 : 1;
            ui.enc_t = now;
        }
        if (p->fmt == F_TGT) {           /* a target: the next one offered (steps not played skipped; FINE after PITCH) */
            int32_t q = (int32_t)tgt_pos((uint32_t)prm_get(p)), d = e > 0 ? 1 : -1;
            do
                q += d;
            while (q >= 0 && q < (int32_t)NTGT && !tgt_ok(tgt_at((uint32_t)q)));
            if (q >= 0 && q < (int32_t)NTGT)
                prm_set(p, (int32_t)tgt_at((uint32_t)q));
        } else {
            prm_set(p, prm_get(p) + (p->fmt == F_ENUM || p->fmt == F_ENUMO || p->fmt == F_ONOFF || p->fmt == F_STEP ? (e > 0 ? 1 : -1) : e));
        }
        if (ui.step >= *trk_len(ui.track))   /* the step edited stays within the track's sequence */
            ui.step = (uint8_t)(*trk_len(ui.track) ? *trk_len(ui.track) - 1u : 0u);
        if (p->where == W_G)
            ui.set_dirty = 1;
        prm_text(p, t);
        app_say(ui.page == PG_EQ && ui.route[PG_EQ] < 2u ? EQN[(ui.route[PG_EQ] & 1u) * 4u + (k - EN_K1)]
                : page_k(ui.page, k - EN_K1) == &PAGES[PG_EQB].k[k - EN_K1] ? (k == EN_K1 ? "EQ LOW" : "EQ HIGH")
                                                                            : p->name, t);   /* (the EQ: its band) */
    }
    if (ui.scrub_t && (now - ui.scrub_t >= 300u || (ui.page != PG_SPLICE && ui.page != PG_REC))) {   /* the scrub heard a moment after a turn */
        scrub_on = 0;
        ui.scrub_t = 0;
    }
    if (keys != ui.keys || btn != ui.btn)
        ui.redraw = 1;
    ui.keys = keys;
    ui.btn = btn;
    plat_glow(1);
    {   /* the keys: on REEL and SEQUENCE the splices (mid), the one playing or the step's (lit); else the last key */
        uint32_t lit = 0, mid = 0, sk = splice_keys();
        if (reel_split()) {              /* HOME: their own pitch lit, pitched glowing, the one chosen blinking */
            uint32_t ko, kp, c = cur < nsplice ? cur : 0u, sel;
            int32_t o;
            reel_keys(&ko, &kp);
            sel = ui.key >= 0 && key_splice((uint32_t)ui.key, &o) == (int32_t)c ? (uint32_t)ui.key
                  : nsplice > 12u ? c : (uint32_t)KEY_C4 + c;
            lit = ko | (held & kp);
            mid = kp;
            if (sel < NKEYS && (ko | kp) >> sel & 1u) {
                if (now >> 8 & 1u)       /* (about twice a second) */
                    lit |= 1u << sel;
                else
                    lit &= ~(1u << sel), mid &= ~(1u << sel);
            }
        } else if (ui.page == PG_SEQ) {  /* SEQUENCE: a key a splice; the step's (or the one playing) lit */
            uint32_t c = cur < nsplice ? cur : 0u;
            int32_t st = trk_seq(ui.track)[ui.step < NSTEP ? ui.step : 0u];
            int32_t ps = ui.track ? trk_step[ui.track] : seq_step;
            mid = sk;
            if (ui.track && ps >= 0)     /* (another track: the splice of its step playing) */
                c = (uint32_t)(trk_seq(ui.track)[ps] >= 0 ? trk_seq(ui.track)[ps] : 0);
            lit = latched && ps >= 0 && (ui.track || G.seq_on) ? 1u << c : st >= 0 ? (1u << (uint32_t)st) : 0u;
            lit &= sk;
        } else {                         /* the keys as pitch: the one at the splice's own pitch lit (OCT moves it,
                                          * or off the keys), the keys held too */
            int32_t ko = KEY_C4 - 12 * G.octave;
            lit = keys;
            if (ko >= 0 && ko < (int32_t)NKEYS)
                lit |= 1u << ko;
        }
        {   /* MACRO's keys: blinking slowly; a switch on: lit */
            uint32_t q, fm = fkey_mask();
            lit &= ~fm;
            mid &= ~fm;
            for (q = 0; q < NMACRO; q++)
                if (fm >> (FKEY0 + q) & 1u && (fn_on(G.fkey[q][1], G.fkey[q][0]) || (now >> 9 & 1u)))
                    lit |= 1u << (FKEY0 + q);
        }
        ui.lit_keys = lit;
        ui.mid_keys = mid;
        plat_leds((latched ? 1u << B_PLAY : 0u) |
                      (recording || arp_recording || loop_st == LS_REC || loop_st == LS_DUB ? 1u << B_REC : 0u) | (ui.set_dirty ? 1u << B_SAVE : 0u) |
                      (1u << SECTIONS[PAGES[ui.page].sec].button) | btn,
                  lit);
        plat_lights_mid(0, mid & ~lit);
    }
}

void app_input_only(void) { input(); }

/* ------------------------------------------------------------------ draw --- */
static void meter(int32_t x, int32_t y, int32_t w, const char *label, uint32_t v, int live)
{
    int32_t f = (int32_t)((float)w * fm_sqrtf((float)(v > 32767u ? 32767u : v) * (1.0f / 32767.0f)));
    cv_text(x, y, &FONT_XS, label, live ? C_GRAY : C_DIM);
    cv_rect(x + 24, y + 3, w, 6, C_LINE);
    if (f > 0)
        cv_rect(x + 24, y + 3, f, 6, v > 30000u ? C_WHITE : C_HI);
}

/* ------------------------------------------------------- the save's little scene --- */
/* after SAVE, 1.8 s in the reel's place: the 19-Zoll Stammtisch's wrestler cranks the FM-1's big knob while Claude (an
 * orange spark) brings it a floppy; the screen fills, SAVED, a fist up, the spark spinning */
#define ANIM_MS 1800u
static const char *const WR_TURN[18] = {      /* the wrestler, reaching for the knob (12 x 18, drawn 3 x) */
    "....GG......", "...GGGG.....", "...PPPP.....", "..PEPPEP....", "..PPPPPP....", "...PKKP.....",
    ".PPPPPPPPPPP", "PPPPPPPPPPWP", "PP.PPPPP....", "PP.PPPPP....", "W..PPPPP....", "P..KKKKK....",
    "...KKKKK....", "...PP.PP....", "...PP.PP....", "...PP.PP....", "...RR.RR....", "..RRR.RRR..."};
static const char *const WR_TURN2[18] = {     /* (the arm a little lower: turning) */
    "....GG......", "...GGGG.....", "...PPPP.....", "..PEPPEP....", "..PPPPPP....", "...PKKP.....",
    ".PPPPPPPP...", "PPPPPPPPPPP.", "PP.PPPPPPPWP", "PP.PPPPP....", "W..PPPPP....", "P..KKKKK....",
    "...KKKKK....", "...PP.PP....", "...PP.PP....", "...PP.PP....", "...RR.RR....", "..RRR.RRR..."};
static const char *const WR_CHEER[18] = {     /* (the fist up) */
    "....GG...PP.", "...GGGG..PP.", "...PPPP..W..", "..PEPPEP.P..", "..PPPPPP.P..", "...PKKP..P..",
    ".PPPPPPPPP..", "PPPPPPPP....", "PP.PPPPP....", "PP.PPPPP....", "W..PPPPP....", "P..KKKKK....",
    "...KKKKK....", "...PP.PP....", "...PP.PP....", "...PP.PP....", "...RR.RR....", "..RRR.RRR..."};
static void sprite(int32_t x, int32_t y, const char *const *rows, uint32_t n, int32_t sc)
{
    uint32_t r;
    for (r = 0; r < n; r++) {
        const char *c = rows[r];
        int32_t i;
        for (i = 0; c[i]; i++) {
            uint16_t col;
            switch (c[i]) {
            case 'G': col = RGB(60, 210, 120); break;   /* the mohawk */
            case 'P': col = RGB(240, 170, 150); break;  /* the skin */
            case 'E': col = RGB(30, 20, 20); break;     /* the eyes */
            case 'K': col = RGB(25, 25, 30); break;     /* the trunks, the mouth */
            case 'R': col = RGB(200, 40, 40); break;    /* the boots */
            case 'W': col = RGB(200, 200, 210); break;  /* the wristbands */
            default: continue;
            }
            cv_rect(x + i * sc, y + (int32_t)r * sc, sc, sc, col);
        }
    }
}
static void spark(int32_t cx, int32_t cy, float rot, int32_t len)   /* Claude: an orange spark, two eyes */
{
    uint32_t k;
    const uint16_t o = RGB(217, 119, 87);
    for (k = 0; k < 8u; k++) {
        float a = rot + (float)k * (FM_TWO_PI / 8.0f), l = (float)(k & 1u ? len * 2 / 3 : len);
        cv_line(cx, cy, cx + (int32_t)(fm_cosf(a) * l), cy + (int32_t)(fm_sinf(a) * l), o);
        cv_line(cx + 1, cy, cx + 1 + (int32_t)(fm_cosf(a) * l), cy + (int32_t)(fm_sinf(a) * l), o);
    }
    cv_rect(cx - 4, cy - 4, 9, 9, o);
    cv_rect(cx - 2, cy - 2, 2, 2, RGB(40, 20, 15));
    cv_rect(cx + 2, cy - 2, 2, 2, RGB(40, 20, 15));
}
static void anim_draw(uint32_t t)        /* t: ms since SAVE */
{
    const int32_t mx = 88, my = 28, mw = 72, mh = 40, kx = mx + 12, ky = my + 13;   /* the machine, its big knob */
    const uint16_t body = RGB(55, 55, 62), dark = RGB(25, 25, 28);
    float turn = t < 1100u ? (float)t * 0.012f : 13.2f;
    int32_t i;
    cv_begin(240, 72, C_BLACK);
    cv_rect(0, 70, 240, 1, C_LINE);                      /* the table (the title above it all) */
    cv_rect(mx, my, mw, mh, body);                       /* the FM-1 */
    cv_rect(mx, my + mh - 8, mw, 8, RGB(230, 230, 230)); /* its keys */
    for (i = 0; i < 8; i++)
        cv_rect(mx + 5 + i * 9, my + mh - 8, 4, 5, dark);
    cv_rect(mx + 30, my + 6, 34, 14, dark);              /* its screen: the save going in */
    if (t > 700u) {
        int32_t f = (int32_t)((t < 1100u ? t - 700u : 400u) * 30u / 400u);
        cv_rect(mx + 32, my + 11, f, 4, C_HI);
    }
    for (i = 0; i < 360; i += 15) {                      /* the big knob, its pointer turning */
        float a = (float)i * (FM_TWO_PI / 360.0f);
        cv_rect(kx + (int32_t)(fm_cosf(a) * 8.0f), ky + (int32_t)(fm_sinf(a) * 8.0f), 1, 1, RGB(150, 150, 160));
    }
    cv_rect(kx - 6, ky - 6, 13, 13, dark);
    cv_line(kx, ky, kx + (int32_t)(fm_cosf(turn) * 6.0f), ky + (int32_t)(fm_sinf(turn) * 6.0f), C_WHITE);
    cv_rect(mx + mw - 4, my + 22, 3, 8, dark);           /* the slot the floppy goes in */
    /* the wrestler, at the knob: cranking, then the fist up */
    sprite(mx - 30, 70 - 54, t >= 1150u ? WR_CHEER : (t / 140u) & 1u ? WR_TURN2 : WR_TURN, 18, 3);
    /* Claude: in from the right with a floppy, into the slot; then spinning, a hop */
    {
        int32_t sx = t < 650u ? 230 - (int32_t)(t * 52u / 650u) : 178, sy = 46;
        float rot = (float)t * (t < 1100u ? 0.004f : 0.012f);
        if (t < 650u)
            sy -= (int32_t)(fm_fabsf(fm_sinf((float)t * 0.0145f)) * 10.0f);   /* (hopping in) */
        else if (t >= 1150u)
            sy -= (int32_t)(fm_fabsf(fm_sinf((float)(t - 1150u) * 0.012f)) * 8.0f);
        spark(sx, sy, rot, 13);
        if (t < 800u) {                  /* the floppy, carried, then in */
            int32_t fx = t < 650u ? sx - 20 : mx + mw - 2 - (int32_t)((800u - t) * 14u / 150u);
            cv_rect(fx, sy - 2, 10, 10, RGB(50, 90, 200));
            cv_rect(fx + 2, sy - 2, 6, 4, RGB(220, 220, 230));
        }
    }
    cv_text(4, 2, &FONT_XS, "19-ZOLL STAMMTISCH", RGB(230, 70, 50));   /* (as on its posters) */
    if (t >= 1100u) {                    /* SAVED */
        int32_t w = text_w(&FONT_B, "SAVED");
        cv_text(236 - w, 0, &FONT_B, "SAVED", C_WHITE);
    }
}

/* ------------------------------------------------------- the modulation shown --- */
/* a value an LFO or a mod envelope moves: where it is now (pink, moving), where it was set (green) */
#define C_MOD RGB(255, 95, 185)
#define C_SET RGB(80, 220, 120)
static int tgt_on(uint32_t tg)           /* a route on it (a depth; its modulator on; MOD on, its DEPTH above 0) */
{
    uint32_t i, r;
    if (G.mod_all_off || G.mod_amt <= -100)
        return 0;
    for (i = 0; i < NLFO; i++)
        for (r = 0; r < 2u; r++)
            if (G.lfo[i].tgt[r] == tg && G.lfo[i].dep[r] && !(G.mod_off >> i & 1u))
                return 1;
    for (i = 0; i < NMENV; i++)
        for (r = 0; r < 2u; r++)
            if (G.menv[i].tgt[r] == tg && G.menv[i].dep[r] && !(G.mod_off >> (4u + i) & 1u))
                return 1;
    return 0;
}
static int prm_mod(const prm_t *p, int32_t *mv)   /* 1: modulated, *mv where it is now (as the engine moves it) */
{
    uint32_t tg = NTGT;
    float m, k = 50.0f, v = (float)prm_get(p);
    if (p->where == W_SP) {
        tg = p->off == offsetof(sp_par_t, speed) ? TGT_SPEED : p->off == offsetof(sp_par_t, size) ? TGT_SIZE
           : p->off == offsetof(sp_par_t, slide) ? TGT_SLIDE : p->off == offsetof(sp_par_t, morph) ? TGT_MORPH : NTGT;
    } else if (p->where == W_UI) {
        tg = p->off == UI_TPAN ? TGT_PAN : p->off == UI_EQLO ? TGT_EQLO : p->off == UI_EQHI ? TGT_EQHI : NTGT;
        if (tg == TGT_PAN)
            k = 100.0f;
        if (tg == TGT_EQLO || tg == TGT_EQHI)
            k = (float)EQ_MAX;
    } else if (p->where == W_G) {
        uint32_t o = p->off;
        if (p->rt && o >= offsetof(glob_t, eq) && o < offsetof(glob_t, eq) + NEQ)   /* (an EQ band, by its bank) */
            o += (ui.rt_force >= 0 ? (uint32_t)ui.rt_force : ui.route[prm_page(p)] & 1u) * p->rt;
        tg = o == offsetof(glob_t, gmorph) ? TGT_MORPH : o == offsetof(glob_t, pitch) ? TGT_PITCH
           : o == offsetof(glob_t, fine) ? TGT_FINE
           : o == offsetof(glob_t, level) ? TGT_LEVEL : o == offsetof(glob_t, drate) ? TGT_DELAY
           : o == offsetof(glob_t, repeats) ? TGT_REPEATS : o == offsetof(glob_t, dmix) ? TGT_DMIX
           : o == offsetof(glob_t, halo) ? TGT_HALO : o == offsetof(glob_t, color) ? TGT_COLOR
           : o == offsetof(glob_t, rsize) ? TGT_RSIZE : o == offsetof(glob_t, rmix) ? TGT_RMIX
           : o == offsetof(glob_t, arp_gate) ? TGT_AGATE
           : o >= offsetof(glob_t, eq) && o < offsetof(glob_t, eq) + NEQ
               ? (o - offsetof(glob_t, eq) < 4u ? TGT_EQLO : TGT_EQHI) : NTGT;
        if (tg == TGT_PITCH)
            k = 12.0f;
        else if (tg == TGT_FINE)
            k = 100.0f;                  /* (cents: a full depth's 100) */
        else if (tg == TGT_REPEATS)
            k = 0.5f / 0.011f;
        else if (tg == TGT_EQLO || tg == TGT_EQHI)
            k = (float)EQ_MAX;
        else if (tg == TGT_DELAY) {      /* (the time x 2^(m/2): in RATE's steps, its zone's) */
            static const float OCT[4] = {3.3219f, 2.3219f, 1.6781f, 0.6439f};   /* log2(HI / LO) of each zone */
            k = 50.0f / OCT[G.zone < 4u ? G.zone : 3u];
        }
    }
    if (tg >= NTGT || !tgt_on(tg))
        return 0;
    m = mod_now[tg];
    if (tg == TGT_SPEED)
        v *= fm_exp2f(m);
    else if (tg == TGT_LEVEL)
        v *= 1.0f + m;
    else
        v += m * k;
    v += v < 0.0f ? -0.5f : 0.5f;
    *mv = clamp((int32_t)v, p->lo, p->hi);
    return 1;
}
static int32_t mod_val(const prm_t *p)   /* a value as it is now (modulated, or as set) */
{
    int32_t mv;
    return prm_mod(p, &mv) ? mv : prm_get(p);
}
static int page_mods(void)               /* (any of the page's values modulated: drawn often) */
{
    uint32_t i;
    int32_t mv;
    for (i = 0; i < 4u; i++)
        if (page_k(ui.page, i)->name && prm_mod(page_k(ui.page, i), &mv))
            return 1;
    return 0;
}

/* ------------------------------------------------------------- the graphs --- */
/* the LFO pages: the LFO's wave, where it is now; the envelope pages: the envelope's shape, its level now (in place
 * of the reel) */
static int graph_page(void)
{
    return ui.page == PG_ENV || ui.page == PG_STEPENV || ui.page == PG_MENV1 || ui.page == PG_MENV2 ||
           (ui.page >= PG_LFO1 && ui.page <= PG_LFO4) || ui.page == PG_TRACKS || ui.page == PG_EQ ||
           ui.page == PG_SEQ || ui.page == PG_STEP || ui.page == PG_DELAY || ui.page == PG_REVERB ||
           ui.page == PG_GLO || ui.page == PG_MIXER || is_mpage(ui.page) || ui.page == PG_ARP ||
           ui.page == PG_CHORD || ui.page == PG_SCALE || ui.page == PG_PITCH || ui.page == PG_LOOP ||
           ui.page == PG_MOD || ui.page == PG_COPY || ui.page == PG_MIDI;
}
static int graph_moves(void)             /* (still ones: drawn when something changes) */
{
    return (ui.page != PG_REVERB && ui.page != PG_MIXER && ui.page != PG_EQ && !is_mpage(ui.page) &&
            ui.page != PG_CHORD && ui.page != PG_SCALE && ui.page != PG_PITCH && ui.page != PG_MIDI) || page_mods();
}
static float lfo_shape(uint32_t shape, float p)   /* the wave at p, -1 .. 1 (S&H: steps, as drawn) */
{
    switch (shape) {
    case LFO_TRI: return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
    case LFO_SAW: return 2.0f * p - 1.0f;
    case LFO_RAMP: return 1.0f - 2.0f * p;
    case LFO_SQUARE: return p < 0.5f ? 1.0f : -1.0f;
    case LFO_SH: {
        static const int8_t SH[8] = {40, -70, 90, -20, 10, -90, 60, -40};
        return (float)SH[(uint32_t)(p * 8.0f) & 7u] * 0.01f;
    }
    default: return fm_sinf(FM_TWO_PI * p);
    }
}
static float lfo_wave(uint32_t i, float p)   /* LFO i at p, its OFFSET with it (the engine's: (w + o) / (1 + |o|)) */
{
    float w = lfo_shape(G.lfo[i].shape, p), of = (float)G.lfo_off[i] * 0.01f;
    return (w + of) / (1.0f + fm_fabsf(of));
}
static void route_text(const uint8_t *tgt, const int8_t *dep, uint32_t r, char *b)   /* "1 PITCH +40" */
{
    char n[8];
    b[0] = 0;
    text_cat(b, r ? "2 " : "1 ");
    {
        char tn[20];
        tgt_text(tgt[r] < NTGT ? tgt[r] : 0u, tn);
        text_cat(b, tn);
    }
    if (tgt[r]) {
        text_cat(b, " ");
        signed_text(dep[r], n);
        text_cat(b, n);
    }
}
static int32_t seg_w(uint32_t v) { return 6 + (int32_t)(70.0f * fm_sqrtf((1.0f + 3999.0f * (float)v * (float)v * 1e-4f) / 4000.0f)); }
static void env_graph(uint32_t a, uint32_t d, uint32_t su, uint32_t rl, int adsr, float now_lvl, uint32_t stage)
{
    const int32_t bot = 66, top = 8, h = bot - top;
    int32_t x = 4, wa = seg_w(a), wd = seg_w(d), ws = adsr ? 40 : 0, wr = adsr ? seg_w(rl) : 0, px = 4, py = bot, q;
    float sus = adsr ? (float)su * 0.01f : 0.0f;
    cv_rect(4, bot, 232, 1, C_LINE);
    cv_line(px, py, x + wa, top, C_HI);  /* the attack */
    px = x + wa, py = top;
    for (q = 1; q <= 16; q++) {          /* the decay, to the sustain (AD: to nothing) */
        float t = (float)q / 16.0f, v = sus + (1.0f - sus) * fm_expf(-3.3f * t);
        int32_t nx = x + wa + wd * q / 16, ny = bot - (int32_t)(v * (float)h);
        cv_line(px, py, nx, ny, C_HI);
        px = nx, py = ny;
    }
    if (adsr) {                          /* held, then the release */
        cv_line(px, py, px + ws, py, C_HI);
        px += ws;
        for (q = 1; q <= 16; q++) {
            float t = (float)q / 16.0f, v = sus * fm_expf(-3.3f * t);
            int32_t nx = px + wr / 16, ny = bot - (int32_t)(v * (float)h);
            cv_line(px, py, nx, ny, C_HI);
            px = nx, py = ny;
        }
    }
    if (stage && now_lvl > 0.0005f) {    /* where it is now: a dot on the curve (from its stage and its level) */
        float t, l = now_lvl;
        int32_t dx;
        if (stage == 1u) {               /* the attack: its level, the way along */
            dx = x + (int32_t)(l * (float)wa);
        } else if (stage == 2u) {        /* the decay: how far down to the sustain (held there: the hold's start) */
            t = l > sus + 0.0005f ? -fm_logf((l - sus) / (1.0f - sus + 1e-6f)) / 3.3f : 1.0f;
            dx = x + wa + (int32_t)((t > 1.0f ? 1.0f : t) * (float)wd);
            if (adsr && t >= 1.0f)
                dx += ws / 2;
        } else {                         /* the release: how far down from the sustain */
            t = sus > 0.001f ? -fm_logf(l / sus) / 3.3f : 1.0f;
            dx = x + wa + wd + ws + (int32_t)((t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t) * (float)wr);
        }
        cv_rect(dx, top, 1, h, C_DIM);
        cv_rect(dx - 2, bot - (int32_t)(l * (float)h) - 2, 5, 5, C_WHITE);
    }
}
static void eq_draw(void)                /* the EQ: its curve, 20 Hz .. 20 kHz across, +-12 dB; its bands, the four on the
                                          * knobs bright */
{
    static const float HZ[NEQ] = {63.0f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f};
    const float span = fm_log2f(1000.0f);   /* (20 Hz .. 20 kHz: ten octaves) */
    uint32_t x, k, bank = ui.route[PG_EQ];   /* (2: both, LOW + HIGH) */
    int32_t px = 0, py = 36, eqv[NEQ];
    for (k = 0; k < NEQ; k++) {          /* (as modulated now: EQ LOW, HIGH) */
        uint32_t tg = k < 4u ? TGT_EQLO : TGT_EQHI;
        eqv[k] = clamp((int32_t)G.eq[k] + (tgt_on(tg) ? (int32_t)(mod_now[tg] * (float)EQ_MAX) : 0), -EQ_MAX, EQ_MAX);
    }
    cv_rect(4, 36, 232, 1, C_LINE);
    cv_rect(4, 36 - 30, 232, 1, C_BLACK);
    for (k = 0; k < NEQ; k++) {          /* the bands: where, how much */
        int32_t bx = 4 + (int32_t)(fm_log2f(HZ[k] / 20.0f) / span * 231.0f), by = 36 - (int32_t)((float)eqv[k] * 1.25f);
        int on = bank == 2u || k / 4u == bank;
        uint16_t c = on ? C_GRAY : C_DIM;
        cv_rect(bx, 6, 1, 60, C_LINE);
        cv_rect(bx - 2, by - 2, 5, 5, on ? C_WHITE : C_DIM);
        cv_text(bx - 6, 60, &FONT_XS, EQN[k], c);
    }
    for (x = 0; x <= 231u; x += 2u) {    /* the curve: each band a bell an octave wide (in dB) */
        float f = fm_log2f(20.0f) + (float)x / 231.0f * span, db = 0.0f;
        int32_t ny;
        for (k = 0; k < NEQ; k++) {
            float d = f - fm_log2f(HZ[k]);
            db += (float)eqv[k] * 0.5f * fm_expf(-d * d * 2.4f);
        }
        ny = 36 - (int32_t)(db * 2.5f);
        if (x)
            cv_line(px, py, 4 + (int32_t)x, ny, C_HI);
        px = 4 + (int32_t)x, py = ny;
    }
}

/* a step's values: its own (locked) or its splice's; *own set when its own */
static int32_t step_val(uint32_t st, uint32_t idx, int *own)
{
    uint8_t v = trk_lock(ui.track)[st][idx];
    *own = v != LOCK_NONE;
    if (*own)
        return idx == LK_SPEED ? (int32_t)v - LOCK_SPEED0 : idx == LK_PITCH ? (int32_t)v - LOCK_PITCH0 : (int32_t)v;
    v = 0;
    {
        int32_t b = lock_base(st, idx);
        return idx == LK_SPEED ? b - LOCK_SPEED0 : idx == LK_PITCH ? b - LOCK_PITCH0 : b;
    }
}
static void steps_draw(void)             /* SEQUENCE, STEP: a column a step: its splice, SPEED, PITCH, SIZE, envelope (its
                                          * own bright, its splice's grey); the one playing lit, the one edited framed */
{
    uint32_t len = ph_len_now(ui.track), i;   /* (as modulated: what plays) */
    int32_t w = (int32_t)(232u / len), ps = ui.track ? trk_step[ui.track] : seq_step;
    char t[8];
    if (w > 28)
        w = 28;
    for (i = 0; i < len; i++) {
        int32_t x = 4 + (int32_t)i * w, sp = trk_seq(ui.track)[i], own, v, q, eo = 0;
        uint32_t ev[4];
        if ((int32_t)i == ps)
            cv_rect(x, 0, w - 1, 72, RGB(60, 50, 20));
        if (i == ui.step) {
            cv_rect(x, 0, w - 1, 1, C_WHITE);
            cv_rect(x, 71, w - 1, 1, C_WHITE);
        }
        if (sp < 0) {                    /* a rest */
            cv_text(x + (w - 1 - text_w(&FONT_XS, "-")) / 2, 1, &FONT_XS, "-", C_DIM);
            continue;
        }
        int_text(sp + 1, t);             /* (past its LENGTH, the modulation's: grey) */
        cv_text(x + (w - 1 - text_w(&FONT_XS, t)) / 2, 1, &FONT_XS, t, i < *trk_len(ui.track) ? C_WHITE : C_GRAY);
        v = step_val(i, LK_SPEED, &own); /* SPEED: a bar (backwards: from the right) */
        q = (w - 3) * (v < 0 ? -v : v) / 100;
        cv_rect(x + 1, 19, w - 3, 3, C_LINE);
        cv_rect(v < 0 ? x + 1 + (w - 3) - q : x + 1, 19, q, 3, own ? C_HI : C_GRAY);
        v = step_val(i, LK_PITCH, &own); /* PITCH: semitones */
        signed_text(v, t);
        cv_text(x + (w - 1 - text_w(&FONT_XS, t)) / 2, 24, &FONT_XS, t, own ? C_HI : v ? C_GRAY : C_DIM);
        v = step_val(i, LK_SIZE, &own);  /* SIZE: a bar */
        cv_rect(x + 1, 42, w - 3, 3, C_LINE);
        cv_rect(x + 1, 42, (w - 3) * v / 100, 3, own ? C_HI : C_GRAY);
        for (q = 0; q < 4; q++) {        /* the envelope: a little shape */
            ev[q] = (uint32_t)step_val(i, LK_ATT + (uint32_t)q, &own);
            eo |= own;
        }
        {
            int32_t ex = x + 1, ew = w - 3, a = ew * (int32_t)ev[0] / 300 + 1, d = ew * (int32_t)ev[1] / 300 + 1;
            int32_t su = 68 - (int32_t)ev[2] * 16 / 100, r = ew - a - d - ew / 4;
            uint16_t c = eo ? C_HI : C_GRAY;
            if (r < 1)
                r = 1;
            cv_line(ex, 68, ex + a, 52, c);
            cv_line(ex + a, 52, ex + a + d, su, c);
            cv_line(ex + a + d, su, ex + ew - r, su, c);
            cv_line(ex + ew - r, su, ex + ew, 68, c);
        }
    }
}

#define SEL_BG RGB(150, 80, 10)          /* (a panel's row the knobs are on: orange) */
static void macro_draw(void)             /* MACRO: its eight knobs, two rows (PRESET: the row the knobs are on) */
{
    uint32_t r, i, sel = ui.page == PG_MACRO2;
    char t[32];
    for (r = 0; r < 2u; r++) {
        int32_t y = (int32_t)r * 36;
        if (r == sel)
            cv_rect(0, y, 240, 35, SEL_BG);
        for (i = 0; i < NMACRO; i++) {
            volatile macro_t *mc = mc_at(r * NMACRO + i);
            int32_t x = 4 + (int32_t)i * 59;
            if (!mc->on || mc->page >= NPAGE) {
                cv_text(x, y + 14, &FONT_B, "-", r == sel ? C_WHITE : C_DIM);
                continue;
            }
            {   /* its page short ("REV", "LFO1"), then its name, as much as a column holds */
                const char *pn = PAGES[mc->page].name;
                char ab[8], nm[24];
                uint32_t a = 0, j, len = 0;
                while (pn[len])
                    len++;
                for (j = 0; j < len && a < 4u; j++)
                    if (pn[j] != ' ' && (len <= 4u || a < 3u))
                        ab[a++] = pn[j];
                if (len > 4u && pn[len - 1u] >= '0' && pn[len - 1u] <= '9')
                    ab[a++] = pn[len - 1u];
                ab[a] = 0;
                mb_name(mc->page, mc->k, mc->rt, nm, 0);
                t[0] = 0;
                if (mc->page != PG_EQB) {   /* ("EQ LOW" is its own) */
                    text_cat(t, ab);
                    text_cat(t, " ");
                }
                text_cat(t, nm);
                for (j = 0; t[j]; j++)
                    ;
                while (j > 1u && text_w(&FONT_XS, t) > 56)
                    t[--j] = 0;
            }
            cv_text(x, y + 2, &FONT_XS, t, r == sel ? C_WHITE : C_DIM);
            ui.rt_force = PAGES[mc->page].k[mc->k].rt ? (int8_t)mc->rt : -1;
            ui.tk_force = PAGES[mc->page].k[mc->k].tk ? (int8_t)mc->rt : -1;
            prm_text(&PAGES[mc->page].k[mc->k], t);
            ui.rt_force = -1;
            ui.tk_force = -1;
            cv_text(x, y + 14, &FONT_B, t, r == sel ? C_WHITE : C_GRAY);
        }
    }
}
static void kb_draw(int32_t x0, int32_t y0, int32_t ww, int32_t h, uint32_t noct, uint32_t lit, uint32_t mid, int32_t root)
{   /* a keyboard: lit keys orange, mid grey, the root marked (bit k: k semitones from its first C) */
    static const int8_t WK[7] = {0, 2, 4, 5, 7, 9, 11}, BK[5] = {1, 3, 6, 8, 10}, BX[5] = {1, 2, 4, 5, 6};
    uint32_t o, k;
    for (o = 0; o < noct; o++)
        for (k = 0; k < 7u; k++) {
            uint32_t n = o * 12u + (uint32_t)WK[k];
            int32_t x = x0 + (int32_t)(o * 7u + k) * ww;
            uint16_t c = lit >> n & 1u ? C_HI : mid >> n & 1u ? C_GRAY : RGB(70, 70, 76);
            cv_rect(x, y0, ww - 1, h, c);
            if ((int32_t)n == root)
                cv_rect(x + ww / 2 - 2, y0 + h - 7, 4, 4, C_WHITE);
        }
    for (o = 0; o < noct; o++)
        for (k = 0; k < 5u; k++) {
            uint32_t n = o * 12u + (uint32_t)BK[k];
            int32_t x = x0 + (int32_t)(o * 7u + BX[k]) * ww - ww / 3;
            uint16_t c = lit >> n & 1u ? C_HI : mid >> n & 1u ? RGB(120, 120, 128) : C_BLACK;
            cv_rect(x - 1, y0, ww * 2 / 3 + 2, h * 6 / 10 + 1, C_BLACK);
            cv_rect(x, y0, ww * 2 / 3, h * 6 / 10, c);
            if ((int32_t)n == root)
                cv_rect(x + ww / 3 - 2, y0 + h * 6 / 10 - 7, 4, 4, C_WHITE);
        }
}
static void keys_draw(void)              /* CHORD: its tones on two octaves (the root C); SCALE: its notes on one, its
                                          * root marked */
{
    char t[24];
    if (ui.page == PG_CHORD) {
        int32_t tn[4];
        uint32_t n = eng_chord(tn), i, lit = 0;
        for (i = 0; i < n; i++)
            if (tn[i] >= 0 && tn[i] < 24)
                lit |= 1u << tn[i];
        kb_draw(8, 14, 16, 56, 2u, lit, 0u, 0);
        t[0] = 0;
        text_cat(t, G.chord < NCHORD ? CHORD[G.chord] : "?");
        if (G.chord == CH_OFF)
            text_cat(t, ": ONE NOTE");
        cv_text(8, 0, &FONT_XS, t, C_GRAY);
    } else {
        uint32_t pc, in = 0;
        int32_t r = G.root < 12u ? (int32_t)G.root : 0;
        for (pc = 0; pc < 12u; pc++)     /* (the notes the scale keeps: those it leaves where they are) */
            if (scale_q((int32_t)pc) == (int32_t)pc)
                in |= 1u << pc;
        kb_draw(8, 14, 32, 56, 1u, 1u << r, in, r);
        t[0] = 0;
        text_cat(t, SCALE[G.scale < NSCALE ? G.scale : 0]);
        text_cat(t, " ON ");
        text_cat(t, NOTE[r]);
        cv_text(8, 0, &FONT_XS, t, C_GRAY);
    }
}
static void trk_tag(uint32_t t, char *n)   /* a track's settings, short: "1 SEQ T+4" */
{
    char m[6];
    n[0] = (char)('1' + t), n[1] = ' ', n[2] = 0;
    text_cat(n, (t ? G.th[t].mode == TM_SEQ : G.seq_on) ? "SEQ " : "HOLD ");
    text_cat(n, G.th[t].pmode == PM_GRAIN ? "G" : "T");
    if (G.th[t].tune) {
        signed_text(G.th[t].tune, m);
        text_cat(n, m);
    }
}
#define COPY_H 104                       /* (TRACKS', COPY's picture: the graph's 72 rows and the 32 below them) */
/* a track as a double helix, turning: a SEQ track's base pairs its steps (a bead a step's own values, the step playing
 * lit), a HOLD track's its held splice's waveform; PAN the side it is filled on. ca, cb: the strand in front, behind;
 * pair, bead: their colours (0: none) */
static void helix_lane(uint32_t t, int32_t cy, uint16_t ca, uint16_t cb, uint16_t pair, uint16_t bead)
{
    const int32_t x0 = 14, x1 = 178, amp = 9;
    const float k = 2.0f * FM_TWO_PI / (float)(x1 - x0);   /* (two turns across) */
    float tp = (float)(plat_ms() % 6283u) * 0.001f + (float)t * 0.8f;   /* (each its own turn) */
    float pn = (float)G.th[t].pan * 0.01f;   /* PAN: the side the helix is filled on (centre: all of it) */
    int32_t x, pya = 0, pyb = 0;
    if (cy < -20 || cy > 72 + 20)
        return;                          /* (not on this canvas) */
#define PANFILL(xx) fm_minf(1.0f, fm_maxf(0.0f, 1.0f + pn * (2.0f * (float)((xx) - x0) / (float)(x1 - x0) - 1.0f)))
    if (t ? G.th[t].mode == TM_SEQ : G.seq_on) {   /* SEQ: a twist a step (its lobes count them), breathing in place;
                                                     * its base pairs in its lobe (a rest: none), the one playing lit */
        uint32_t len = ph_len_now(t), i;   /* (as modulated: what plays) */
        float seg = (float)(x1 - x0) / (float)len, kk = FM_TWO_PI * 0.5f / seg;
        float br = 0.78f + 0.22f * fm_cosf(tp);   /* (breathing) */
        int32_t ps = t ? trk_step[t] : (latched && G.seq_on ? seq_step : -1);
        for (x = x0 + 1; pair && x < x1; x += 3) {
            int32_t st = (int32_t)((float)(x - x0) / seg);
            int32_t h = (int32_t)(fm_sinf((float)(x - x0) * kk) * (float)amp * br * PANFILL(x));
            if (st >= (int32_t)len || trk_seq(t)[st] < 0 || !h)
                continue;
            cv_line(x, cy - h, x, cy + h, st == ps ? C_WHITE : pair);
        }
        for (i = 0; i < len && bead; i++) {   /* a step's own values: a bead mid-lobe */
            int32_t xs = x0 + (int32_t)(((float)i + 0.5f) * seg), o, own = 0;
            for (o = 0; o < (int32_t)NLOCK; o++)
                own |= trk_lock(t)[i][o] != LOCK_NONE;
            if (own)
                cv_rect(xs - 1, cy - (int32_t)((float)amp * br * (i & 1u ? -1.0f : 1.0f)) - 1, 3, 3, bead);
        }
        for (x = x0; x <= x1; x += 2) {  /* the strands: crossing at each step's edge, the one in front by turns */
            float sn = fm_sinf((float)(x - x0) * kk) * br;
            int32_t ya = cy - (int32_t)(sn * (float)amp), yb = cy + (int32_t)(sn * (float)amp);
            int odd = (int32_t)((float)(x - x0) / seg) & 1;
            if (x > x0) {
                cv_line(x - 2, pya, x, ya, odd ? cb : ca);
                cv_line(x - 2, pyb, x, yb, odd ? ca : cb);
            }
            pya = ya, pyb = yb;
        }
        return;
    }
    if (pair) {                          /* HOLD: the held splice's waveform, the base pairs as long as it is loud */
        int32_t sp = t ? trk_seq(t)[0] : (int32_t)(cur < nsplice ? cur : 0u);
        uint32_t s0, s1;
        if (sp >= 0 && (uint32_t)sp < nsplice && reel_len) {
            splice_bounds((uint32_t)sp, &s0, &s1);
            for (x = x0 + 1; x < x1 && s1 > s0; x += 2) {
                uint32_t a = s0 + (uint32_t)((uint64_t)(x - x0) * (s1 - s0) / (uint32_t)(x1 - x0));
                uint32_t b = s0 + (uint32_t)((uint64_t)(x - x0 + 2) * (s1 - s0) / (uint32_t)(x1 - x0)), mx;
                uint32_t st = (b > a ? b - a : 1u) / 16u + 1u;
                float lv;
                int32_t h;
                mx = wv_peak(a, b, st);
                lv = (float)mx * (1.6f / 32768.0f);
                h = (int32_t)(fm_sinf(tp + (float)(x - x0) * k) * (float)amp * (lv > 1.0f ? 1.0f : lv) * PANFILL(x));
                if (h)
                    cv_line(x, cy - h, x, cy + h, pair);
            }
        }
    }
#undef PANFILL
    for (x = x0; x <= x1; x += 2) {      /* the strands over them: the one in front bright */
        float sn = fm_sinf(tp + (float)(x - x0) * k), cs = fm_cosf(tp + (float)(x - x0) * k);
        int32_t ya = cy - (int32_t)(sn * (float)amp), yb = cy + (int32_t)(sn * (float)amp);
        if (x > x0) {
            cv_line(x - 2, pya, x, ya, cs > 0.0f ? ca : cb);
            cv_line(x - 2, pyb, x, yb, cs > 0.0f ? cb : ca);
        }
        pya = ya, pyb = yb;
    }
}
static void tracks4_draw(int32_t yo)     /* TRACKS: the four tracks as helices, a lane each; the track chosen orange,
                                          * one off dim; its drift, its pitch at the right (yo: rows above, see COPY_H) */
{
    uint32_t t;
    char n[12];
    for (t = 0; t < NTRACK; t++) {
        int32_t cy = (int32_t)t * (COPY_H / 4) + 13 - yo, d = G.th[t].drift, pn;
        int sel = t == ui.track, on = G.th[t].on || !t;
        uint16_t ca = sel ? C_HI : on ? RGB(150, 150, 158) : C_DIM, cb = sel ? RGB(110, 70, 15) : on ? C_DIM : C_LINE;
        helix_lane(t, cy, ca, cb, on ? (sel ? RGB(200, 150, 60) : RGB(105, 105, 113)) : C_LINE, sel ? RGB(255, 150, 40) : 0);
        n[0] = (char)('1' + t), n[1] = 0;
        cv_text(2, cy - 7, &FONT_XS, n, sel ? C_WHITE : on ? C_GRAY : C_DIM);
        n[0] = 0;                        /* its drift */
        text_cat(n, d < 0 ? "-" : "+");
        fixed_text((uint32_t)(d < 0 ? -d : d), n + 1);
        cv_text(184, cy - 12, &FONT_XS, n, d ? (on ? C_HI : C_DIM) : C_DIM);
        {   /* its pitch's way, as it plays (GLOBAL's PITCH page can set all): TAPE two reels, GRAIN a few grains */
            int gr = G.pitch_all == PA_GRAIN || (G.pitch_all == PA_TRACKS && G.th[t].pmode == PM_GRAIN);
            uint16_t c = sel ? C_HI : on ? C_GRAY : C_DIM;
            int32_t ix = 221, iy = cy - 9;
            if (gr) {                    /* grains: a scatter of dots */
                static const int8_t GX[6] = {0, 5, 10, 2, 8, 4}, GY[6] = {1, 0, 2, 5, 6, 3};
                uint32_t q;
                for (q = 0; q < 6u; q++)
                    cv_rect(ix + GX[q], iy + GY[q], 2, 2, c);
            } else {                     /* tape: two reels, the tape between them */
                uint32_t r;
                for (r = 0; r < 2u; r++) {
                    int32_t rx = ix + 2 + (int32_t)r * 9, ry = iy + 3;
                    cv_rect(rx - 1, ry - 3, 3, 1, c);
                    cv_rect(rx - 1, ry + 3, 3, 1, c);
                    cv_rect(rx - 3, ry - 1, 1, 3, c);
                    cv_rect(rx + 3, ry - 1, 1, 3, c);
                    cv_rect(rx - 2, ry - 2, 1, 1, c);
                    cv_rect(rx + 2, ry - 2, 1, 1, c);
                    cv_rect(rx - 2, ry + 2, 1, 1, c);
                    cv_rect(rx + 2, ry + 2, 1, 1, c);
                    cv_rect(rx, ry, 1, 1, c);
                }
                cv_rect(ix + 2, iy + 7, 10, 1, c);   /* (the tape, under them) */
            }
        }
        pn = t ? G.th[t].tune + ((G.keys_to ? G.keys_to : 1u) >> t & 1u ? keys_pitch : 0) : play_note;
        if (pn) {                        /* its pitch off its splice's: pink */
            signed_text(pn, n);
            cv_text(184, cy + 1, &FONT_XS, n, C_MOD);
        }
    }
}
static void copy_draw(int32_t yo)        /* COPY: FROM's helix above, an arrow down, TO's below (ALL: the first of
                                          * them, the rest named); FROM green, TO pink; what goes bright (yo: see COPY_H) */
{
    const uint16_t CF = RGB(60, 220, 120), CT = RGB(255, 60, 170);
    uint32_t f = ui.cp_from % NTRACK, w = ui.cp_what, tt = ui.cp_to >= NTRACK ? (f + 1u) % NTRACK : ui.cp_to;
    int32_t ya = 14 - yo, yb = 88 - yo, ax = 96;
    char n[20], m[8];
    helix_lane(f, ya, CF, RGB(25, 90, 50), w & CP_STEPS ? C_HI : C_DIM, w & CP_LOCKS ? RGB(255, 150, 40) : C_DIM);
    trk_tag(f, n);
    cv_text(184, ya - 7, &FONT_XS, n, w & CP_SET ? CF : RGB(25, 90, 50));
    cv_rect(ax, ya + 14, 2, yb - ya - 30, CT);   /* the arrow, down to TO */
    cv_line(ax - 6, yb - 22, ax, yb - 15, CT);
    cv_line(ax + 7, yb - 22, ax + 1, yb - 15, CT);
    cv_line(ax - 5, yb - 22, ax + 1, yb - 16, CT);
    cv_line(ax + 6, yb - 22, ax, yb - 16, CT);
    cv_text(ax + 10, ya + 20, &FONT_XS, CPWHAT[w & 7u], C_HI);
    cv_text(ax + 10, ya + 34, &FONT_XS, ui.cp_fade ? "FADE 3S" : "NOW", C_GRAY);
    if (ui.cp_from % NTRACK == ui.cp_to) {
        cv_text(56, yb - 7, &FONT_XS, "FROM IS TO: NOTHING", RGB(235, 90, 70));
        return;
    }
    helix_lane(tt, yb, CT, RGB(105, 25, 70), RGB(120, 80, 105), RGB(150, 100, 40));
    if (ui.cp_to >= NTRACK) {            /* ALL: the others, named */
        uint32_t t;
        n[0] = 0;
        text_cat(n, "ALL:");
        for (t = 0; t < NTRACK; t++)
            if (t != f) {
                m[0] = ' ', m[1] = (char)('1' + t), m[2] = 0;
                text_cat(n, m);
            }
    } else {
        trk_tag(tt, n);
    }
    cv_text(184 - (ui.cp_to >= NTRACK ? 20 : 0), yb - 7, &FONT_XS, n, CT);
}
static void loop_draw(void)              /* LOOP: its notes as recorded, a bar each (from its key down to up), along the
                                          * loop; where it is now, the notes sounding lit */
{
    uint32_t len = loop_len ? loop_len : loop_pos, pos = loop_pos, i, t, on, n = 0;
    int32_t note, lo = 1000, hi = -1000;
    for (i = 0; eng_loop_ev(i, &t, &note, &on); i++, n++)
        if (on) {
            lo = note < lo ? note : lo;
            hi = note > hi ? note : hi;
        }
    if (!n || !len) {
        cv_text(56, 26, &FONT_XS, loop_st == LS_REC ? "RECORDING..." : "NO NOTES YET", C_DIM);
        cv_text(56, 42, &FONT_XS, "ALGO: REC LOOP, KEYS", C_DIM);
        return;
    }
    if (hi - lo < 6) {                   /* (a few notes: not stretched over the whole height) */
        int32_t mid = (hi + lo) / 2;
        lo = mid - 3, hi = mid + 3;
    }
    if (loop_cycles > 1u)                /* SYNC: its patterns */
        for (i = 1; i < loop_cycles; i++)
            cv_rect(4 + (int32_t)(232u * i / loop_cycles), 0, 1, 72, C_LINE);
    for (i = 0; eng_loop_ev(i, &t, &note, &on); i++) {
        uint32_t j, t1 = len, t2, on2;
        int32_t n2, x0, x1, y;
        if (!on)
            continue;
        for (j = i + 1u; eng_loop_ev(j, &t2, &n2, &on2); j++)   /* (its end: the same note let go) */
            if (!on2 && n2 == note) {
                t1 = t2;
                break;
            }
        x0 = 4 + (int32_t)((uint64_t)t * 231u / len);
        x1 = 4 + (int32_t)((uint64_t)(t1 < len ? t1 : len) * 231u / len);
        y = 64 - (note - lo) * 58 / (hi - lo);
        cv_rect(x0, y - 2, x1 - x0 > 2 ? x1 - x0 : 2, 5, pos >= t && pos < t1 && loop_run ? C_WHITE : note % 12 == 0 ? C_HI : C_GRAY);
    }
    if (pos <= len)                      /* where it is */
        cv_rect(4 + (int32_t)((uint64_t)pos * 231u / len), 0, 1, 72, loop_st == LS_REC || loop_st == LS_DUB ? RGB(235, 50, 40) : C_WHITE);
}
static void arp_draw(void)               /* ARP: its notes in their order (the chord's tones over its octaves, or the
                                          * notes recorded), as a roll; the one playing lit, its GATE their width */
{
    int32_t nt[32], tn[4], lo = 1000, hi = -1000, i, cnt = 0;
    uint32_t n = eng_chord(tn), o, oc = G.arp_oct < 1u ? 1u : G.arp_oct > 4u ? 4u : G.arp_oct;
    char t[24];
    if (G.arp_pat == ARP_REC) {
        for (i = 0; i < (int32_t)G.arp_n && i < (int32_t)NARPSEQ; i++)
            nt[cnt++] = scale_q(G.arp_seq[i]);
    } else {
        int32_t a[16], k = 0;
        for (o = 0; o < oc; o++)
            for (i = 0; i < (int32_t)n && k < 16; i++)
                a[k++] = tn[i] + 12 * (int32_t)o;
        if (G.arp_pat == ARP_DOWN) {
            for (i = k - 1; i >= 0; i--)
                nt[cnt++] = a[i];
        } else if (G.arp_pat == ARP_UPDN) {
            for (i = 0; i < k; i++)
                nt[cnt++] = a[i];
            for (i = k - 2; i > 0; i--)
                nt[cnt++] = a[i];
        } else if (G.arp_pat == ARP_RAND) {   /* (an order, as one might come) */
            uint32_t st = 0x2545F491u;
            for (i = 0; i < k * 2 && cnt < 32; i++) {
                st = st * 1664525u + 1013904223u;
                nt[cnt++] = a[(st >> 8) % (uint32_t)k];
            }
        } else {
            for (i = 0; i < k; i++)
                nt[cnt++] = a[i];
        }
    }
    t[0] = 0;
    text_cat(t, PATTERN[G.arp_pat < NARP ? G.arp_pat : 0]);
    text_cat(t, G.arp_on ? "  ON" : "  OFF");
    cv_text(4, 0, &FONT_XS, t, G.arp_on ? C_HI : C_GRAY);
    if (!cnt) {
        cv_text(60, 34, &FONT_XS, "NO NOTES RECORDED", C_DIM);
        return;
    }
    for (i = 0; i < cnt; i++) {
        lo = nt[i] < lo ? nt[i] : lo;
        hi = nt[i] > hi ? nt[i] : hi;
    }
    {
        int32_t w = 232 / cnt, gw = w * (int32_t)G.arp_gate / 100, span = hi - lo, playing = G.arp_on && arp_at >= 0;
        gw = gw < 2 ? 2 : gw;
        for (i = 0; i < cnt; i++) {
            int32_t y = 64 - (span ? (nt[i] - lo) * 44 / span : 22);
            int on = playing && arp_at % cnt == i;
            cv_rect(4 + i * w, y, gw, 5, on ? C_WHITE : nt[i] % 12 == 0 ? C_HI : C_GRAY);
        }
    }
}
static void pitch_draw(void)             /* GLOBAL's PITCH: each track's, TAPE (a reel) or GRAIN (dots) */
{
    uint32_t t;
    for (t = 0; t < NTRACK; t++) {
        int32_t x = 4 + (int32_t)t * 59, gr = G.pitch_all == PA_GRAIN || (G.pitch_all == PA_TRACKS && G.th[t].pmode == PM_GRAIN), k;
        char n[4] = {'T', (char)('1' + t), 0, 0};
        cv_text(x, 0, &FONT_XS, n, C_GRAY);
        if (gr) {                        /* grains: dots */
            for (k = 0; k < 12; k++)
                cv_rect(x + 4 + (k % 4) * 11, 20 + (k / 4) * 12, 4, 4, C_HI);
        } else {                         /* a reel */
            for (k = 0; k < 8; k++) {
                float a = (float)k * (FM_TWO_PI / 8.0f);
                cv_line(x + 24, 36, x + 24 + (int32_t)(fm_cosf(a) * 16.0f), 36 + (int32_t)(fm_sinf(a) * 16.0f), C_GRAY);
            }
            cv_rect(x + 21, 33, 7, 7, C_HI);
        }
        cv_text(x, 58, &FONT_XS, gr ? "GRAIN" : "TAPE", gr ? C_HI : C_GRAY);
    }
}
static void tape_draw(void)              /* DELAY: the wrestler and Claude pulling a tape loop over the head, in lines;
                                          * the tape running as fast as the time is short, held: white */
{
    static const float LO[4] = {5.0f, 50.0f, 250.0f, 800.0f}, HI[4] = {50.0f, 250.0f, 800.0f, 1250.0f};
    uint32_t now = plat_ms(), z = G.zone < 4u ? G.zone : 3u, q;
    float ms = LO[z] * fm_powf(HI[z] / LO[z], (float)mod_val(&PAGES[PG_DELAY].k[1]) * 0.01f), sp = 6000.0f / ms;
    float sw = fm_sinf((float)(now % 1430u) * (FM_TWO_PI / 1430.0f));   /* (a pull, about 0.7 a second) */
    int32_t o = (int32_t)(sw * 2.0f), x0 = 52 + o, x1 = 186 + o / 2, ty = 21, by = 45, ph, x;
    const uint16_t ln = C_WHITE, tape = G.dmix ? C_GRAY : C_DIM, tick = G.hold ? C_WHITE : C_HI;
    sp = sp < 8.0f ? 8.0f : sp > 140.0f ? 140.0f : sp;
    /* the wrestler, leaning back: head (a mask's stripe), body, the belt, two arms on the tape, legs braced */
    {
        int32_t hx = 14 + o, hy = 13, k;
        for (k = 0; k < 8; k++) {        /* (the head: an octagon) */
            float a0 = (float)k * (FM_TWO_PI / 8.0f), a1 = (float)(k + 1) * (FM_TWO_PI / 8.0f);
            cv_line(hx + (int32_t)(fm_cosf(a0) * 6.0f), hy + (int32_t)(fm_sinf(a0) * 6.0f),
                    hx + (int32_t)(fm_cosf(a1) * 6.0f), hy + (int32_t)(fm_sinf(a1) * 6.0f), ln);
        }
        cv_line(hx - 5, hy - 1, hx + 5, hy - 1, RGB(230, 70, 50));   /* (the mask) */
        cv_line(hx + 1, hy + 6, 24 + o / 2, 44, ln);   /* the body */
        cv_line(hx + 3, hy + 6, 26 + o / 2, 44, ln);
        cv_line(hx + 2, 24, x0 - 2, ty, ln);   /* the arms */
        cv_line(hx + 3, 30, x0 - 2, by, ln);
        cv_rect(18 + o / 2, 39, 13, 4, RGB(230, 180, 40));   /* the belt */
        cv_line(24 + o / 2, 44, 14, 55, ln);  /* the legs */
        cv_line(14, 55, 8, 69, ln);
        cv_line(26 + o / 2, 44, 34, 56, ln);
        cv_line(34, 56, 40, 69, ln);
    }
    /* Claude, pulling the other end */
    spark(204 - o / 2, 33, (float)(now % 6000u) * (FM_TWO_PI / 6000.0f), 12);
    cv_line(198 - o / 2, 31, x1 + 2, ty, RGB(217, 119, 87));
    cv_line(198 - o / 2, 35, x1 + 2, by, RGB(217, 119, 87));
    /* the loop: two strands, pinched at each end; the head under the lower one */
    cv_line(x0, ty, x1, ty, tape);
    cv_line(x0, by, x1, by, tape);
    cv_line(x0, ty, x0, by, tape);
    cv_line(x1, ty, x1, by, tape);
    cv_rect(112, by + 2, 16, 1, C_GRAY);
    cv_rect(112, by + 2, 1, 7, C_GRAY);
    cv_rect(127, by + 2, 1, 7, C_GRAY);
    cv_rect(112, by + 8, 16, 1, C_GRAY);
    ph = (int32_t)((float)now * 0.001f * sp) % 12;
    for (x = x0 + 2 + ph; x < x1 - 2; x += 12) {   /* the tape's marks: along the top, back along the bottom */
        cv_rect(x, ty - 2, 2, 5, tick);
        cv_rect(x0 + x1 - x, by - 2, 2, 5, tick);
    }
    for (q = 0; q < (uint32_t)mod_val(&PAGES[PG_DELAY].k[2]) / 25u; q++)   /* REPEATS: echoes off the head, fading */
        cv_rect(119 - 3 * (int32_t)q, by - 8 - 6 * (int32_t)q, 3, 3, q ? C_DIM : C_GRAY);
}
static void room_draw(void)              /* REVERB: the room, in lines: deeper with SIZE, the walls duller with DAMP,
                                          * more echoes with MIX; frozen: icy */
{
    const int32_t L = 4, T = 2, Rx = 235, B = 70, cx = 120, cy = 34;
    const int32_t rsize = mod_val(&PAGES[PG_REVERB].k[0]), rmix = mod_val(&PAGES[PG_REVERB].k[2]),
                  gmorph = mod_val(&PAGES[PG_REVERB].k[3]);   /* (as modulated now) */
    float sz = (float)rsize * 0.01f, k = 0.62f - 0.45f * sz;   /* (the back wall: smaller, further) */
    int32_t bl = cx - (int32_t)((float)(cx - L) * k), br = cx + (int32_t)((float)(Rx - cx) * k);
    int32_t bt = cy - (int32_t)((float)(cy - T) * k), bb = cy + (int32_t)((float)(B - cy) * k);
    uint32_t q, nr = 1u + (uint32_t)rmix / 20u;
    uint16_t wall = G.rfreeze ? RGB(140, 200, 255) : G.rdamp > 60u ? C_GRAY : C_HI;
    uint16_t ray = G.rfreeze ? RGB(90, 140, 200) : G.rdamp > 60u ? C_DIM : C_GRAY;
    cv_line(L, T, bl, bt, wall);         /* the edges to the back wall */
    cv_line(Rx, T, br, bt, wall);
    cv_line(L, B, bl, bb, wall);
    cv_line(Rx, B, br, bb, wall);
    cv_line(bl, bt, br, bt, wall);       /* the back wall */
    cv_line(bl, bb, br, bb, wall);
    cv_line(bl, bt, bl, bb, wall);
    cv_line(br, bt, br, bb, wall);
    for (q = 1; q < 4u; q++) {           /* the floor's boards */
        int32_t fx = L + (Rx - L) * (int32_t)q / 4, bx = bl + (br - bl) * (int32_t)q / 4;
        cv_line(fx, B, bx, bb, C_LINE);
    }
    {   /* a sound from the left, its echoes off the walls to the listener on the right */
        int32_t sx = cx - 60, sy = B - 12, lx = cx + 60, ly = B - 12;
        for (q = 0; q < nr; q++) {
            int32_t wx = bl + (br - bl) * (int32_t)(q + 1u) / (int32_t)(nr + 1u), wy = bt + (bb - bt) / 3;
            if (q & 1u)                  /* (every other one off the ceiling) */
                wy = T + (bt - T) / 2, wx = L + (Rx - L) * (int32_t)(q + 1u) / (int32_t)(nr + 1u);
            cv_line(sx, sy, wx, wy, ray);
            cv_line(wx, wy, lx, ly, ray);
        }
        cv_rect(sx - 2, sy - 2, 5, 5, C_WHITE);
        cv_rect(lx - 1, ly - 3, 3, 7, C_HI);
    }
    {   /* MORPH (every splice's, added): grains in the air, more the further it is turned; below 0 hollow */
        uint32_t ng = (uint32_t)(gmorph < 0 ? -gmorph : gmorph) / 8u, st = 0x9E3779B9u;
        for (q = 0; q < ng; q++) {
            int32_t gx, gy;
            st = st * 1664525u + 1013904223u;
            gx = bl - 30 + (int32_t)((st >> 8) % (uint32_t)(br - bl + 60));
            st = st * 1664525u + 1013904223u;
            gy = T + 6 + (int32_t)((st >> 8) % (uint32_t)(B - T - 26));
            if (gmorph > 0) {
                cv_rect(gx - 2, gy - 2, 5, 5, C_GRAY);
            } else {
                cv_rect(gx - 3, gy - 3, 7, 1, C_GRAY);
                cv_rect(gx - 3, gy + 3, 7, 1, C_GRAY);
                cv_rect(gx - 3, gy - 3, 1, 7, C_GRAY);
                cv_rect(gx + 3, gy - 3, 1, 7, C_GRAY);
            }
        }
    }
    if (G.rfreeze)
        cv_text(cx - 20, T + 2, &FONT_XS, G.rfreeze == FRZ_ONLY ? "FROZEN ONLY" : "FROZEN", RGB(140, 200, 255));
}
static void mods_draw(void)              /* GLOBAL: what is modulated: each route on (an LFO's, a mod envelope's),
                                          * its target and how far it is moved now */
{
    static const uint8_t TP[TGT_LEN1][2] = {   /* each target's value: its page, its knob (NPAGE: none, an LFO's rate) */
        {NPAGE, 0}, {PG_REEL, 0}, {PG_GLO, 0}, {PG_REEL, 1}, {PG_REEL, 2}, {PG_REEL, 3}, {PG_GLO, 2},
        {PG_TRACKS, 3}, {PG_DELAY, 1}, {PG_DELAY, 2}, {PG_DELAY, 3}, {PG_TONE, 2}, {PG_TONE, 1}, {PG_REVERB, 0},
        {PG_REVERB, 2}, {PG_ARP, 3}, {NPAGE, 0}, {NPAGE, 0}, {NPAGE, 0}, {NPAGE, 0}, {PG_EQB, 0}, {PG_EQB, 1}};
    uint32_t i, r, n = 0;
    char t[24];
    for (i = 0; i < NLFO + NMENV && n < 8u; i++)
        for (r = 0; r < 2u && n < 8u; r++) {
            uint32_t tg = i < NLFO ? G.lfo[i].tgt[r] : G.menv[i - NLFO].tgt[r];
            int32_t dp = i < NLFO ? G.lfo[i].dep[r] : G.menv[i - NLFO].dep[r];
            int32_t x = 4 + (int32_t)(n & 1u) * 118, y = (int32_t)(n >> 1) * 18, w = 110, c, bw;
            float v;
            char m2[8];
            uint32_t src = i < NLFO ? i : 4u + i - NLFO;
            int off = (int)(G.mod_off >> src & 1u), sel = PAGES[ui.page].sel == SEL_MODSRC && i == ui.msrc && r == ui.mr;
            if (tg == TGT_OFF || tg >= NTGT || !dp)
                continue;            /* (a modulator off: shown dim, OFF: SELECT + SOURCE turn it on again) */
            t[0] = 0;
            if (i < NLFO) {
                char m[4] = {'L', (char)('1' + i), ' ', 0};
                text_cat(t, m);
            } else {
                char m[4] = {'E', (char)('1' + i - NLFO), ' ', 0};
                text_cat(t, m);
            }
            {
                char tn[20];
                tgt_text(tg, tn);
                text_cat(t, tn);
            }
            cv_text(x, y, &FONT_XS, t, sel ? C_WHITE : off ? C_DIM : C_GRAY);
            if (sel)                     /* (the source SELECT chose: marked) */
                cv_rect(x - 4, y + 1, 2, 10, C_WHITE);
            if (off) {
                cv_text(x + w - text_w(&FONT_XS, "OFF"), y, &FONT_XS, "OFF", RGB(235, 90, 70));
                cv_rect(x, y + 15, w, 1, C_LINE);
                n++;
                continue;
            }
            if ((tg < TGT_LEN1 && TP[tg][0] < NPAGE) || tg == TGT_FINE) {   /* a value of a page: now (pink), as set
                                                                             * (green, its place) */
                const prm_t *q = tg == TGT_FINE ? &PAGES[PG_GLO].k[1] : &PAGES[TP[tg][0]].k[TP[tg][1]];
                int32_t mv, set, sp, b0, b1;
                ui.tk_force = q->tk ? 0 : -1;   /* (PAN: track 1's) */
                set = prm_get(q);
                if (!prm_mod(q, &mv))
                    mv = set;
                val_text(q, mv, m2);
                ui.tk_force = -1;
                cv_text(x + w - text_w(&FONT_XS, m2), y, &FONT_XS, m2, C_MOD);
                sp = q->hi - q->lo;
                b0 = sp ? (set - q->lo) * (w - 1) / sp : 0;
                b1 = sp ? (mv - q->lo) * (w - 1) / sp : 0;
                cv_rect(x, y + 15, w, 1, C_LINE);
                cv_rect(x + (b1 < b0 ? b1 : b0), y + 14, (b1 < b0 ? b0 - b1 : b1 - b0) + 1, 3, C_MOD);
                cv_rect(x + b0, y + 12, 2, 6, C_SET);
                n++;
                continue;
            }
            signed_text(dp, m2);
            cv_text(x + w - text_w(&FONT_XS, m2), y, &FONT_XS, m2, C_HI);
            v = i < NLFO ? lfo_wave(i, lfo_phase[i]) : menv_now[i - NLFO];   /* (its source, the whole
                                                                                         * way: the depth in figures) */
            v = (v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v) * (dp < 0 ? -1.0f : 1.0f);
            c = x + w / 2;
            bw = (int32_t)(v * (float)(w / 2));
            cv_rect(x, y + 14, w, 3, C_LINE);
            cv_rect(c, y + 12, 1, 6, C_GRAY);
            if (bw > 0)
                cv_rect(c, y + 14, bw, 3, C_HI);
            else if (bw < 0)
                cv_rect(c + bw, y + 14, -bw, 3, C_HI);
            n++;
        }
    if (G.mod_all_off) {
        cv_rect(0, 0, 240, 72, C_BLACK);
        cv_text(66, 28, &FONT_B, "ALL MOD OFF", C_DIM);
        return;
    }
    if (!n) {
        cv_text(60, 22, &FONT_XS, "NOTHING MODULATED", C_DIM);
        cv_text(40, 38, &FONT_XS, "LFO, MOD ENV: TARGET + DEPTH", C_DIM);
    }
}
/* GLOBAL (MIXER, GLOBAL, PITCH in one page): each track a column: its level a fader, and with the PITCH part chosen
 * (SELECT) its pitch beside it (TAPE: a reel, GRAIN: dots), its TUNE; else the fader the column wide. Its MIXER part
 * chosen and a level turned: the faders alone, the whole place (1.5 s after the last turn: as before) */
static void glo_draw(void)
{
    uint32_t t;
    int big = ui.route[PG_GLO] == 0u && ui.mix_t && plat_ms() - ui.mix_t < 1500u, pitch = ui.route[PG_GLO] == 2u;
    char n[12];
    for (t = 0; t < NTRACK; t++) {
        int32_t x = 4 + (int32_t)t * 59, lv = G.th[t].level, k, h;
        int on = t ? G.th[t].on && G.th[t].mode < NTMODE : 1;
        int gr = G.pitch_all == PA_GRAIN || (G.pitch_all == PA_TRACKS && G.th[t].pmode == PM_GRAIN);
        uint16_t fc = on ? (ui.route[PG_GLO] == 0u ? C_HI : C_GRAY) : C_DIM;
        n[0] = 'T', n[1] = (char)('1' + t), n[2] = 0;
        cv_text(x, 0, &FONT_XS, n, on ? C_GRAY : C_DIM);
        int_text(lv, n);
        text_cat(n, "%");
        if (big) {                       /* the faders alone: the column wide, the place high */
            h = lv * 52 / 100;
            cv_text(x + 52 - text_w(&FONT_B, n), 0, &FONT_B, n, on ? C_WHITE : C_DIM);
            cv_rect(x + 26, 18, 1, 54, C_LINE);
            cv_rect(x + 4, 71 - h, 45, h, fc);
            cv_rect(x, 69 - h, 53, 4, C_WHITE);
            continue;
        }
        cv_text(x + 52 - text_w(&FONT_XS, n), 0, &FONT_XS, n, on ? C_GRAY : C_DIM);
        h = lv * 54 / 100;
        if (!pitch) {                    /* the fader, the column wide */
            cv_rect(x + 26, 16, 1, 56, C_LINE);
            cv_rect(x + 8, 71 - h, 37, h, fc);
            cv_rect(x + 2, 69 - h, 49, 3, C_WHITE);
            continue;
        }
        cv_rect(x + 9, 16, 1, 56, C_LINE);   /* the fader, narrow; the pitch beside it */
        cv_rect(x + 3, 71 - h, 13, h, fc);
        cv_rect(x, 69 - h, 19, 3, C_WHITE);
        {
            int32_t cx = x + 38, cy = 32;
            if (gr) {
                for (k = 0; k < 12; k++)
                    cv_rect(cx - 15 + (k % 4) * 9, cy - 12 + (k / 4) * 9, 4, 4, C_HI);
            } else {
                for (k = 0; k < 8; k++) {
                    float a = (float)k * (FM_TWO_PI / 8.0f);
                    cv_line(cx, cy, cx + (int32_t)(fm_cosf(a) * 13.0f), cy + (int32_t)(fm_sinf(a) * 13.0f), C_GRAY);
                }
                cv_rect(cx - 3, cy - 3, 7, 7, C_HI);
            }
            if (G.th[t].tune) {          /* (its TUNE, else its mode) */
                signed_text(G.th[t].tune, n);
                text_cat(n, " ST");
            } else {
                n[0] = 0;
                text_cat(n, gr ? "GRAIN" : "TAPE");
            }
            cv_text(x + 22, 52, &FONT_XS, n, C_HI);
        }
    }
}
static void midi_draw(void)              /* MIDI: each part's settings in a row (SELECT's bright), the clock in's tempo */
{
    uint32_t r, i;
    char t[24];
    for (r = 0; r < NMIDI; r++) {
        int32_t y = (int32_t)r * 14, x = 78;
        int sel = ui.route[PG_MIDI] % NMIDI == r;
        t[0] = 0;
        text_cat(t, MPART[r][0]);
        if (MPART[r][1][0]) {
            text_cat(t, " ");
            text_cat(t, MPART[r][1]);
        }
        cv_text(4, y, &FONT_XS, t, sel ? C_WHITE : C_GRAY);
        for (i = 0; i < 3u; i++) {       /* its values, the switches as their port's name, lit when on */
            const prm_t *q = &MIDI_K[r][i];
            int32_t v;
            uint16_t c;
            if (!q->name)
                continue;
            v = prm_get(q);
            if (q->fmt == F_ONOFF) {
                t[0] = 0;
                text_cat(t, q->name);
                c = v ? C_HI : C_DIM;
            } else {
                prm_text(q, t);
                c = sel ? C_WHITE : C_GRAY;
            }
            cv_text(x, y, &FONT_XS, t, c);
            x += text_w(&FONT_XS, t) + 10;
        }
    }
    t[0] = 0;                            /* the clock in: its tempo, or none */
    if (mclk.run && mclk.per > 0.0f) {
        int32_t b10 = (int32_t)(600e6f / (mclk.per * 24.0f) * mdiv_k(G.mi_div) + 0.5f);
        int_text(b10 / 10, t);
        text_cat(t, ".");
        {
            char d[4];
            int_text(b10 % 10, d);
            text_cat(t, d);
        }
        text_cat(t, " BPM");
    } else {
        text_cat(t, G.mi_usb || G.mi_trs ? "NO CLOCK" : "");
    }
    cv_text(236 - text_w(&FONT_XS, t), 0, &FONT_XS, t, mclk.run ? C_HI : C_DIM);
}
static void mixer_draw(void)             /* MIXER: the tracks' levels, a fader each (a track off: dim) */
{
    uint32_t i;
    for (i = 0; i < NTRACK; i++) {
        int32_t x = 4 + (int32_t)i * 59, h = (int32_t)G.th[i].level * 50 / 100;
        int on = i ? G.th[i].on && G.th[i].mode < NTMODE : 1;
        char n[4] = {'T', (char)('1' + i), 0, 0};
        cv_text(x, 0, &FONT_XS, n, on ? C_GRAY : C_DIM);
        cv_rect(x + 22, 12, 1, 58, C_LINE);
        cv_rect(x + 14, 70 - h, 17, h, on ? C_HI : C_DIM);
        cv_rect(x + 10, 68 - h, 25, 3, C_WHITE);
    }
}
static void graph_draw(void)
{
    char t[32];
    cv_begin(240, 72, C_BLACK);
    if (ui.page == PG_SEQ || ui.page == PG_STEP) {
        steps_draw();
    } else if (ui.page == PG_DELAY) {
        tape_draw();
    } else if (ui.page == PG_ARP) {
        arp_draw();
    } else if (ui.page == PG_LOOP) {
        loop_draw();
    } else if (ui.page == PG_COPY) {
        copy_draw(0);
    } else if (ui.page == PG_CHORD || ui.page == PG_SCALE) {
        keys_draw();
    } else if (ui.page == PG_PITCH) {
        pitch_draw();
    } else if (is_mpage(ui.page)) {
        macro_draw();
    } else if (ui.page == PG_REVERB) {
        room_draw();
    } else if (ui.page == PG_GLO) {
        glo_draw();
    } else if (ui.page == PG_MIDI) {
        midi_draw();
    } else if (ui.page == PG_MOD) {
        mods_draw();
    } else if (ui.page == PG_MIXER) {
        mixer_draw();
    } else if (ui.page == PG_EQ) {
        eq_draw();
    } else if (ui.page == PG_TRACKS) {
        tracks4_draw(0);
    } else if (ui.page >= PG_LFO1 && ui.page <= PG_LFO4) {   /* the wave, a dot where it is */
        uint32_t i = ui.page - PG_LFO1, x;
        volatile lfo_t *o = &G.lfo[i];
        uint8_t tg[2] = {o->tgt[0], o->tgt[1]};
        int8_t dp[2] = {o->dep[0], o->dep[1]};
        int32_t px = 4, py = 44;
        float ph = lfo_phase[i];
        cv_rect(4, 44, 232, 1, C_LINE);
        for (x = 0; x <= 231u; x += 3u) {
            int32_t ny = 44 - (int32_t)(lfo_wave(i, (float)x / 232.0f) * 24.0f);
            if (x)                       /* (off: dim) */
                cv_line(px, py, 4 + (int32_t)x, ny, G.mod_off >> i & 1u || G.mod_all_off ? C_DIM : C_HI);
            px = 4 + (int32_t)x, py = ny;
        }
        {
            int32_t dx = 4 + (int32_t)(ph * 231.0f), dy = 44 - (int32_t)(lfo_wave(i, ph) * 24.0f);
            cv_rect(dx, 18, 1, 52, C_DIM);
            cv_rect(dx - 2, dy - 2, 5, 5, C_WHITE);
        }
        route_text(tg, dp, 0, t);
        cv_text(4, 0, &FONT_XS, t, ui.route[ui.page] == 0u ? C_WHITE : C_GRAY);
        route_text(tg, dp, 1, t);
        cv_text(124, 0, &FONT_XS, t, ui.route[ui.page] == 1u ? C_WHITE : C_GRAY);
        if (G.mod_off >> i & 1u || G.mod_all_off)   /* (off: said) */
            cv_text(196, 58, &FONT_XS, G.mod_all_off ? "ALL OFF" : "OFF", RGB(235, 90, 70));
    } else if (ui.page == PG_MENV1 || ui.page == PG_MENV2) {   /* AD, and its level now */
        uint32_t i = ui.page - PG_MENV1;
        volatile menv_t *e = &G.menv[i];
        uint8_t tg[2] = {e->tgt[0], e->tgt[1]};
        int8_t dp[2] = {e->dep[0], e->dep[1]};
        env_graph(e->att, e->dec, 0, 0, 0, menv_now[i], menv_stage[i]);
        if (G.mod_off >> (4u + i) & 1u || G.mod_all_off)   /* (off: said) */
            cv_text(196, 58, &FONT_XS, G.mod_all_off ? "ALL OFF" : "OFF", RGB(235, 90, 70));
        route_text(tg, dp, 0, t);
        cv_text(124, 8, &FONT_XS, t, ui.route[ui.page] == 0u ? C_WHITE : C_GRAY);
        route_text(tg, dp, 1, t);
        cv_text(124, 24, &FONT_XS, t, ui.route[ui.page] == 1u ? C_WHITE : C_GRAY);
    } else {                             /* the splice's ADSR, or the step's own (else its splice's) */
        uint32_t v[4], q, st = ui.step < NSTEP ? ui.step : 0u;
        volatile sp_par_t *sp = &splice[shown_sp()].p;
        v[0] = sp->att, v[1] = sp->dec, v[2] = sp->sus, v[3] = sp->rel;
        if (ui.page == PG_STEPENV)
            for (q = 0; q < 4u; q++)
                v[q] = trk_lock(ui.track)[st][LK_ATT + q] != LOCK_NONE ? trk_lock(ui.track)[st][LK_ATT + q]
                                                                       : (uint32_t)lock_base(st, LK_ATT + q);
        env_graph(v[0], v[1], v[2], v[3], 1, env_now, env_stage);
    }
}

static uint32_t zoom_t;
static uint32_t xr_fake, cpu_fake;       /* (the checks: xruns as if late, hook xrun; the CPU as if, cpu98 / cpu77) */
static uint8_t cap_held;                 /* (the checks: the gene cap held where they set it) */                  /* (another splice chosen: the view out to the whole reel, then in: since) */
static int32_t zx_at(uint32_t pos, uint32_t v0, float span)   /* (splice_zoom) a place's column: either side of
                                                                * the view too, kept in reach (a long reel's far end) */
{
    float x = (pos >= v0 ? (float)(pos - v0) : -(float)(v0 - pos)) / span;
    return 4 + (int32_t)(x > 4000.0f ? 4000.0f : x < -4000.0f ? -4000.0f : x);
}
#define ZOOM_OUT 180u
#define ZOOM_MS 480u
static void splice_zoom(uint32_t s0, uint32_t s1, uint32_t sc, int red, uint32_t now)   /* SPLICE, RECORD: the splice
                                                           * across the middle three quarters, an eighth of what is
                                                           * either side of it; its CURSOR */
{
    static uint32_t last_sc = 0xFFFFFFFFu;
    static float fv0, fv1, cv0, cv1;     /* (the view the zoom left from; the view now) */
    uint32_t L = s1 - s0, m = L / 6u, tv0 = s0 > m ? s0 - m : 0u, tv1 = s1 + m < reel_len ? s1 + m : reel_len, c, i;
    uint32_t v0, v1;
    float span;
    if (sc != last_sc) {                 /* another splice: out from where it was, then in */
        if (last_sc != 0xFFFFFFFFu && cv1 > cv0) {
            fv0 = cv0, fv1 = cv1;
            zoom_t = now ? now : 1u;
        }
        last_sc = sc;
    }
    if (zoom_t && now - zoom_t < ZOOM_MS) {
        uint32_t t = now - zoom_t;
        float a, b0, b1, e;
        if (t < ZOOM_OUT) {              /* out: to the whole reel */
            e = (float)t / (float)ZOOM_OUT;
            e = e * (2.0f - e);
            a = fv0 + (0.0f - fv0) * e, b0 = fv1 + ((float)reel_len - fv1) * e;
        } else {                         /* in: to the splice */
            e = (float)(t - ZOOM_OUT) / (float)(ZOOM_MS - ZOOM_OUT);
            e = e * e * (3.0f - 2.0f * e);
            a = (float)tv0 * e, b0 = (float)reel_len + ((float)tv1 - (float)reel_len) * e;
        }
        b1 = b0;
        cv0 = a, cv1 = b1;
    } else {
        zoom_t = 0;
        cv0 = (float)tv0, cv1 = (float)tv1;
    }
    v0 = (uint32_t)(cv0 > 0.0f ? cv0 : 0.0f);
    v1 = (uint32_t)cv1;
    if (v1 > reel_len)
        v1 = reel_len;
    if (v1 <= v0 + 232u)
        v1 = v0 + 232u;
    ph_view_want(tv0, tv1 > tv0 + 232u ? tv1 : tv0 + 232u, now ? now : plat_ms());   /* (linked: the phone's, close) */
    span = (float)(v1 - v0) / 232.0f;
    cv_begin(240, 72, C_BLACK);
#define ZX(pos) zx_at((pos), v0, span)
    cv_rect(ZX(s0), 0, ZX(s1) - ZX(s0) + 1, 72, C_LINE);
    for (c = 0; c < 232u; c++) {         /* each column's loudest (a few samples looked at, however far it spans) */
        uint32_t a = v0 + (uint32_t)((float)c * span), b = v0 + (uint32_t)((float)(c + 1u) * span), st, mx = 0, h;
        if (b <= a)
            b = a + 1u;
        st = (b - a) / 24u + 1u;
        mx = wv_peak(a, b, st);
        h = mx * 34u / 32768u;
        cv_rect(4 + (int32_t)c, 36 - (int32_t)h, 1, 2 * (int32_t)h + 1,
                a >= s0 && a < s1 ? (red ? RGB(235, 50, 40) : C_HI) : C_GRAY);
    }
    for (i = 1; i < nsplice; i++)        /* the splices' edges in view */
        if (splice[i].start > v0 && splice[i].start < v1)
            cv_rect(ZX(splice[i].start), 0, 1, 72, C_AMB);
    for (c = 0; c < 2u; c++) {           /* its start and its end, dashed, a notch on top */
        int32_t cx = ZX(c ? s1 : s0) - (int32_t)c, yy;
        for (yy = 0; yy < 72; yy += 4)
            cv_rect(cx, yy, 1, 2, C_WHITE);
        cv_rect(cx - 2, 0, 5, 2, C_WHITE);
    }
    if (sounding && playhead >= v0 && playhead < v1)   /* (RECORD: the play position dim, the CURSOR the place) */
        cv_rect(ZX(playhead), 0, 1, 72, ui.page == PG_REC ? C_DIM : C_WHITE);
    {   /* the CURSOR: where sound on sound starts */
        uint32_t at = s0 + (rec_cursor < L ? rec_cursor : 0u);
        if (at >= v0 && at < v1) {
            int32_t cx = ZX(at);
            cv_rect(cx, 0, 2, 72, C_SET);
            cv_rect(cx - 3, 66, 8, 6, C_SET);
        }
    }
#undef ZX
}
static uint8_t band_used;                /* (the band below the graph, rows 108 .. 139: drawn in, to clear) */
static void draw(void)
{
    char t[48];                          /* (the longest: the question's bar) */
    const page_t *pg = &PAGES[ui.page];
    uint32_t i, now = plat_ms(), per = reel_cap() / WAVE_W, s0, s1, c, sc = shown_sp();
    const int stepview = ui.page == PG_STEP || ui.page == PG_STEPENV;   /* (a step's own values) */
    const int asked = ui.ask_fn && now - ui.ask_t < 5000u;
    const int red = ui.page == PG_SPLICE && (page_fn() == FN_DELETE || (asked && ui.ask_fn == FN_DELETE));
    if (asked && ui.ask_sp < nsplice)
        sc = ui.ask_sp;                  /* (a question asked: about that splice) */
    const uint32_t vst = ui.step < NSTEP ? ui.step : 0u;
    if (stepview && trk_seq(ui.track)[vst] >= 0 && (uint32_t)trk_seq(ui.track)[vst] < nsplice)
        sc = (uint32_t)trk_seq(ui.track)[vst];   /* (its splice shown) */
    int live;
    static uint32_t blocks_seen, live_until;
    if (in_blocks != blocks_seen) {
        blocks_seen = in_blocks;
        live_until = now + 300u;
    }
    live = now < live_until;
    /* the header: the page, the state and the splice, or a message for a moment */
    cv_begin(240, 32, C_BLACK);
    if (now < ui.msg_until) {
        int32_t x = cv_text(10, 6, &FONT_B, ui.msg[0], C_WHITE);
        cv_text(x + 8, 6, &FONT_B, ui.msg[1], C_HI);
    } else {
        char hn[16];
        int32_t x;
        hn[0] = 0;
        if (stepview) {                  /* (a step's own values: the step, its splice) */
            int32_t sp = trk_seq(ui.track)[vst];
            char n[8];
            if (ui.track) {              /* (another track's: which) */
                text_cat(hn, "T");
                int_text((int32_t)ui.track + 1, n);
                text_cat(hn, n);
                text_cat(hn, " ");
            }
            text_cat(hn, "STEP ");
            int_text((int32_t)vst + 1, n);
            text_cat(hn, n);
            if (sp >= 0 && (uint32_t)sp < nsplice) {
                text_cat(hn, " SPL ");
                int_text(sp + 1, n);
                text_cat(hn, n);
            } else {
                text_cat(hn, " REST");
            }
        } else if (ui.page == PG_TRACKS || ui.page == PG_SEQ) {   /* (the track) */
            char n[4] = {' ', (char)('1' + ui.track), 0, 0};
            text_cat(hn, ui.page == PG_SEQ ? "SEQ" : "TRACK");
            text_cat(hn, n);
        } else {
            text_cat(hn, ui.page == PG_REEL ? APP_NAME : is_mpage(ui.page) ? "MACRO" : pg->name);
        }
        x = cv_text(10, 6, &FONT_B, hn, C_WHITE);
        if (SECTIONS[pg->sec].n > 1u && pg->sec != SEC_MACRO) {   /* (the page of its section: PRESET turns them;
                                                                 * MACRO's: its rows, one page) */
            char n[8], m[4];
            int_text((int32_t)sec_pos(ui.page) + 1, n);
            text_cat(n, "/");
            int_text((int32_t)SECTIONS[pg->sec].n, m);
            text_cat(n, m);
            x = cv_text(x + 6, 10, &FONT_XS, n, C_GRAY);
        }
        x = cv_text(x + 8, 10, &FONT_XS, arp_recording ? "A-REC" : loop_st == LS_REC ? "L-REC" : loop_st == LS_DUB ? "DUB" : recording == REC_SOS ? "SOS" : recording ? "REC" : latched ? (G.seq_on ? "SEQ" : "PLAY") : sounding ? "KEY" : "STOP",
                recording ? C_WHITE : latched || sounding ? C_HI : C_DIM);
        if (ph.on)                       /* (phone mode: linked) */
            cv_text(x + 6, 10, &FONT_XS, x + 6 + text_w(&FONT_XS, "PHONE") < 150 ? "PHONE" : "PH", C_HI);
        t[0] = 0;
        int_text((int32_t)sc + 1, t);
        text_cat(t, "/");
        {
            char n[8];
            int_text((int32_t)nsplice, n);
            text_cat(t, n);
        }
        cv_text(230 - text_w(&FONT_B, t), 6, &FONT_B, t, C_HI);
        cv_text(230 - text_w(&FONT_B, t) - 46, 10, &FONT_XS, "SPLICE", C_GRAY);
        if (play_note) {                 /* track 1's pitch off its splice's (a key, the ARP, the loop): pink, so a
                                          * transposed track 1 is seen (it runs faster or slower in TAPE) */
            char pn[8];
            int32_t px;
            signed_text(play_note, pn);
            px = 230 - text_w(&FONT_B, t) - 50 - text_w(&FONT_XS, pn);
            if (px > x + 4)
                cv_text(px, 10, &FONT_XS, pn, C_MOD);
        }
    }
    cv_blit(0, 0);
    /* the reel: its columns, the splices (the current one bright), the gene's window and the play position (the LFO
     * and envelope pages: their graph) */
    splice_bounds(sc, &s0, &s1);
    if (ui.anim_t && now - ui.anim_t < ANIM_MS) {   /* SAVE's scene, in the reel's place */
        anim_draw(now - ui.anim_t);
        cv_blit(0, 36);
    } else if (graph_page()) {
        graph_draw();
        cv_blit(0, 36);
        if (ui.page == PG_COPY || ui.page == PG_TRACKS) {   /* (TRACKS, COPY reach further down: the band below) */
            cv_begin(240, 32, C_BLACK);
            if (ui.page == PG_COPY)
                copy_draw(72);
            else
                tracks4_draw(72);
            cv_blit(0, 108);
            band_used = 1;
        }
    } else if ((ui.page == PG_SPLICE || ui.page == PG_REC) && reel_len && s1 > s0) {
        splice_zoom(s0, s1, sc, red, now);
        cv_blit(0, 36);
    } else {
    cv_begin(240, 72, C_BLACK);
    cv_rect(4 + (int32_t)(s0 / per), 0, (int32_t)((s1 - s0) / per) + 1, 72, C_LINE);
    for (c = 0; c < WAVE_W && c < ui.peaks_to; c++) {
        uint32_t at = c * per, h = ui.peak[c];
        cv_rect(4 + (int32_t)c, 36 - (int32_t)h, 1, 2 * (int32_t)h + 1,
                at >= s0 && at < s1 ? (red ? RGB(235, 50, 40) : C_HI) : C_GRAY);   /* (RECORD: the
                                                                                        * splice chosen, red;
                                                                                        * asked: the one asked about) */
    }
    for (i = 1; i < nsplice; i++)
        cv_rect(4 + (int32_t)(splice[i].start / per), 0, 1, 72, C_AMB);
    if (s1 > s0) {                       /* the gene: SLIDE into the splice, SIZE long */
        uint32_t L = s1 - s0, g0 = s0 + (uint32_t)((float)splice[sc].p.slide * 0.01f * (float)L);
        uint32_t w = (uint32_t)gene_len(L, splice[sc].p.size) / per + 1u, x0 = g0 / per;
        cv_rect(4 + (int32_t)x0, 68, (int32_t)w, 3, C_WHITE);
        if (x0 + w > s1 / per)
            cv_rect(4 + (int32_t)(s0 / per), 68, (int32_t)(x0 + w - s1 / per), 3, C_WHITE);
    }
    if (sounding)
        cv_rect(4 + (int32_t)(playhead / per), 0, 1, 72, C_WHITE);
    if (recording)
        cv_rect(4 + (int32_t)(reel_len / per), 0, 2, 72, C_WHITE);
    if (ui.page == PG_SPLICE && reel_len) {   /* SPLICE: its start and its end, dashed, a notch on top */
        uint32_t q;
        for (q = 0; q < 2u; q++) {
            int32_t cx = 4 + (int32_t)((q ? s1 : s0) / per) - (int32_t)q, yy;
            for (yy = 0; yy < 72; yy += 4)
                cv_rect(cx, yy, 1, 2, C_WHITE);
            cv_rect(cx - 2, 0, 5, 2, C_WHITE);
        }
    }
    cv_blit(0, 36);
    }
    if (ui.page == PG_GLO) {             /* GLOBAL: its parts below the graph, SELECT's marked: the knobs' row below is its */
        static const char *const PN[3] = {"1 MIXER", "2 GLOBAL", "3 PITCH"};
        uint32_t r;
        cv_begin(240, 32, C_BLACK);
        for (r = 0; r < 3u; r++) {
            int32_t x = 2 + (int32_t)r * 79;
            int sel = ui.route[PG_GLO] == r;
            if (sel)
                cv_rect(x, 6, 76, 20, SEL_BG);
            cv_text(x + 38 - text_w(&FONT_B, PN[r]) / 2, 8, &FONT_B, PN[r], sel ? C_WHITE : C_DIM);
        }
        cv_blit(0, 108);
        band_used = 1;
    } else if (ui.page == PG_MIDI) {     /* MIDI: its five parts below the graph, SELECT's marked: the knobs' row is its */
        uint32_t r;
        cv_begin(240, 32, C_BLACK);
        for (r = 0; r < NMIDI; r++) {
            int32_t x = 1 + (int32_t)r * 48;
            int sel = ui.route[PG_MIDI] % NMIDI == r;
            if (sel)
                cv_rect(x, 2, 46, 28, SEL_BG);
            cv_text(x + 23 - text_w(&FONT_XS, MPART[r][0]) / 2, 5, &FONT_XS, MPART[r][0], sel ? C_WHITE : C_DIM);
            cv_text(x + 23 - text_w(&FONT_XS, MPART[r][1]) / 2, 17, &FONT_XS, MPART[r][1], sel ? C_WHITE : C_DIM);
        }
        cv_blit(0, 108);
        band_used = 1;
    } else if (ui.page == PG_DELAY) {    /* DELAY: the other knobs' row (SELECT's other), dim, below the graph */
        const prm_t *ok = &PAGES[ui.route[PG_DELAY] & 1u ? PG_DELAY : PG_TONE].k[0];
        cv_begin(240, 32, C_BLACK);
        for (i = 0; i < 4u; i++) {
            int32_t x = 4 + (int32_t)i * 59, mv;
            if (!ok[i].name)
                continue;
            cv_text(x, 2, &FONT_XS, ok[i].name, C_DIM);
            if (prm_mod(&ok[i], &mv))
                val_text(&ok[i], mv, t);
            else
                prm_text(&ok[i], t);
            cv_text(x, 15, &FONT_B, t, C_GRAY);
        }
        cv_blit(0, 108);
        band_used = 1;
    } else if (band_used && ui.page != PG_COPY && ui.page != PG_TRACKS) {   /* (the band: theirs, gone) */
        cv_begin(240, 32, C_BLACK);
        cv_blit(0, 108);
        band_used = 0;
    }
    /* the page: its four values, then ALGO's, then the sequence's steps or the meters */
    cv_begin(240, 72, C_BLACK);
    if (ui.page == PG_DELAY)             /* (DELAY: the knobs' row, on the time or the tone: SELECT) */
        cv_rect(0, 0, 240, 32, SEL_BG);
    for (i = 0; i < 4u; i++) {
        const prm_t *p = page_k(ui.page, i);
        int32_t x = 4 + (int32_t)i * 59;
        if (!p->name)
            continue;
        if (ui.page == PG_EQ && ui.route[PG_EQ] < 2u) {   /* (the EQ: the bank's band) */
            cv_text(x, 0, &FONT_XS, EQN[(ui.route[PG_EQ] & 1u) * 4u + i], C_GRAY);
        } else if (p->rt) {              /* routed: the route's number */
            t[0] = 0;
            text_cat(t, p->name);
            text_cat(t, ui.route[ui.page] ? " 2" : " 1");
            cv_text(x, 0, &FONT_XS, t, C_GRAY);
        } else {
            cv_text(x, 0, &FONT_XS, p->name, ui.page == PG_DELAY ? C_WHITE : C_GRAY);
        }
        if (lock_idx(ui.page, i) >= 0) {   /* a step's own, or the splice's (dim) */
            uint32_t idx = (uint32_t)lock_idx(ui.page, i);
            uint8_t v = trk_lock(ui.track)[ui.step < NSTEP ? ui.step : 0u][idx];
            if (v != LOCK_NONE)
                lock_text(idx, v, t);
            else
                t[0] = 0, text_cat(t, "SPLICE");
            cv_text(x, 13, &FONT_B, t, v != LOCK_NONE ? C_WHITE : C_DIM);
            continue;
        }
        {
            int32_t mv;
            if (lock_idx(ui.page, i) < 0 && prm_mod(p, &mv)) {   /* moved: now (pink), as set (green) */
                int32_t base = prm_get(p), w = 54, b0, b1, span = p->hi - p->lo;
                char sv[16];
                val_text(p, mv, t);
                cv_text(x, 13, &FONT_B, t, C_MOD);
                val_text(p, base, sv);
                if (text_w(&FONT_XS, p->name) + 4 + text_w(&FONT_XS, sv) <= 56)
                    cv_text(x + 56 - text_w(&FONT_XS, sv), 0, &FONT_XS, sv, C_SET);
                b0 = span ? (base - p->lo) * (w - 1) / span : 0;
                b1 = span ? (mv - p->lo) * (w - 1) / span : 0;
                cv_rect(x, 31, w, 1, C_LINE);
                cv_rect(x + (b1 < b0 ? b1 : b0), 31, (b1 < b0 ? b0 - b1 : b1 - b0) + 1, 2, C_MOD);
                cv_rect(x + b0, 30, 2, 4, C_SET);
                continue;
            }
        }
        prm_text(p, t);
        cv_text(x, 13, &FONT_B, t, ui.page == PG_DELAY ? C_WHITE : C_HI);
    }
    if (is_mpage(ui.page))               /* MACRO: each knob's value, its name, its page */
        for (i = 0; i < NMACRO; i++) {
            volatile macro_t *mc = mc_at(mbase() + i);
            int32_t x = 4 + (int32_t)i * 59;
            if (!mc->on || mc->page >= NPAGE) {
                cv_text(x, 13, &FONT_B, "-", C_DIM);
                continue;
            }
            mb_name(mc->page, mc->k, mc->rt, t, 0);
            cv_text(x, 0, &FONT_XS, t, C_GRAY);
            ui.rt_force = PAGES[mc->page].k[mc->k].rt ? (int8_t)mc->rt : -1;
            ui.tk_force = PAGES[mc->page].k[mc->k].tk ? (int8_t)mc->rt : -1;
            prm_text(&PAGES[mc->page].k[mc->k], t);
            ui.rt_force = -1;
            ui.tk_force = -1;
            cv_text(x, 13, &FONT_B, t, C_HI);
            cv_text(x, 56, &FONT_XS, PAGES[mc->page].name, C_DIM);   /* (its page: the meters' row) */
        }
    if (page_fn() != FN_NONE) {          /* ALGO's function: EDIT does it */
        int32_t x = cv_text(4, 36, &FONT_XS, "ALGO", C_GRAY);
        fn_text(page_fn(), t);
        cv_text(x + 6, 36, &FONT_XS, t, fn_asks(page_fn()) ? RGB(235, 90, 70) : C_HI);
    }
    if (ui.page == PG_GLO) {             /* what is left at the next recording's rate, the CPU, the battery */
        float hz = rate_hz(G.rate);
        int b = plat_battery();
        int32_t x = cv_text(4, 36, &FONT_XS, "ALGO TAIL", C_GRAY);   /* (ALGO: TAIL) */
        prm_text(&PAGES[PG_VOICE].k[0], t);
        cv_text(x + 4, 36, &FONT_XS, t, C_HI);
        cv_text(96, 36, &FONT_XS, "FREE", C_GRAY);
        secs_text(reel_cap() - reel_len, hz, t);
        cv_text(124, 36, &FONT_XS, t, C_HI);
        cv_text(150, 36, &FONT_XS, "CPU", C_GRAY);   /* the audio's load, of its time */
        int_text((int32_t)plat_cpu_pct(), t);
        text_cat(t, "%");
        cv_text(174, 36, &FONT_XS, t, plat_cpu_pct() > 85u ? C_WHITE : C_HI);
        if (b == 4) {                    /* a USB host powers it: no reading of the battery then */
            cv_text(208, 36, &FONT_XS, "USB", C_HI);
        } else if (b >= 0) {             /* the battery: three bars (empty: the outline white) */
            uint16_t o = b == 0 ? C_WHITE : C_GRAY;
            int32_t q;
            cv_rect(208, 38, 22, 1, o);
            cv_rect(208, 46, 22, 1, o);
            cv_rect(208, 38, 1, 9, o);
            cv_rect(229, 38, 1, 9, o);
            cv_rect(230, 40, 2, 5, o);
            for (q = 0; q < b; q++)
                cv_rect(210 + q * 6, 40, 5, 5, C_HI);
        }
    } else if (ui.page == PG_DELAY) {   /* (the knobs: TIME or TONE) */
        cv_text(150, 36, &FONT_XS, "TIME", ui.route[PG_DELAY] & 1u ? C_DIM : C_HI);
        cv_text(186, 36, &FONT_XS, "TONE", ui.route[PG_DELAY] & 1u ? C_HI : C_DIM);
    } else if (ui.page == PG_LOOP && loop_cycles) {   /* (SYNC: the loop's patterns, where OCT would be) */
        int_text((int32_t)loop_cycles, t);
        text_cat(t, " PAT");
        cv_text(150, 36, &FONT_XS, t, C_GRAY);
        cv_text(206, 36, &FONT_XS, RATE[splice[sc].rate < NRATE ? splice[sc].rate : 0], C_GRAY);
    } else {
        cv_text(150, 36, &FONT_XS, "OCT", C_GRAY);
        signed_text(G.octave, t);
        cv_text(176, 36, &FONT_XS, t, C_HI);
        cv_text(206, 36, &FONT_XS, RATE[splice[sc].rate < NRATE ? splice[sc].rate : 0], C_GRAY);
    }
    if (ui.page == PG_SEQ || ui.page == PG_STEP) {   /* the step edited, in words: its splice, speed, pitch, size */
        uint32_t st = ui.step < NSTEP ? ui.step : 0u;
        int32_t sp = trk_seq(ui.track)[st], own, v;
        char n[12];
        t[0] = 0;
        text_cat(t, "STEP ");
        int_text((int32_t)st + 1, n);
        text_cat(t, n);
        if (sp < 0) {
            text_cat(t, "  REST");
        } else {
            text_cat(t, "  SPL ");
            int_text(sp + 1, n);
            text_cat(t, n);
            v = step_val(st, LK_SPEED, &own);
            text_cat(t, v < 0 ? "  -x" : "  x");
            fixed_text((uint32_t)((v < 0 ? -v : v) * 2), n);
            text_cat(t, n);
            v = step_val(st, LK_PITCH, &own);
            text_cat(t, "  ");
            signed_text(v, n);
            text_cat(t, n);
            v = step_val(st, LK_SIZE, &own);
            text_cat(t, "  SIZE ");
            int_text(v, n);
            text_cat(t, n);
        }
        cv_text(4, 54, &FONT_XS, t, C_GRAY);
    } else if (is_mpage(ui.page) && ui.mb_on) {   /* finding a value: a knob takes it */
        uint8_t mp, mk, mr;
        t[0] = 0;
        int fnc = mb_fn(ui.mb_idx, &mp, &mk) == 0;
        if (fnc)
            fn_name(mp, mk, t);
        else if (mb_get(ui.mb_idx, &mp, &mk, &mr) == 0)
            mb_name(mp, mk, mr, t, 1);
        cv_rect(0, 52, 240, 20, RGB(20, 60, 120));
        cv_text(6, 54, &FONT_XS, t, C_WHITE);
        cv_text(200, 54, &FONT_XS, fnc ? "> KEY" : "> K1-4", C_HI);
    } else if (asked) {                  /* a question: EDIT again does it */
        char n[8];
        t[0] = 0;
        {   /* (one function: ALGO again; more: EDIT again) */
            uint32_t n = 0;
            while (n < NPFN && pg->fn[n] != FN_NONE)
                n++;
            text_cat(t, n == 1u ? "ALGO AGAIN: " : "EDIT AGAIN: ");
        }
        {
            char f[20];
            fn_text(ui.ask_fn, f);
            text_cat(t, f);
        }
        if (ui.ask_fn == FN_DELETE) {
            text_cat(t, " ");
            int_text((int32_t)ui.ask_sp + 1, n);
            text_cat(t, n);
        }
        cv_rect(0, 52, 240, 20, RGB(120, 20, 15));
        cv_text(6, 54, &FONT_XS, t, C_WHITE);
    } else if (ui.page == PG_LOOP) {     /* the note loop: its state, its length, where it is */
        static const char *const ST[4] = {"EMPTY", "REC", "ROUND", "DUB"};
        uint32_t len = loop_len, w;
        cv_text(4, 54, &FONT_XS, loop_wait == 1u ? "ARMED" : loop_wait == 2u ? "ENDING" : ST[loop_st & 3u],
                loop_st == LS_REC || loop_st == LS_DUB || loop_wait ? C_WHITE : C_HI);
        if (len) {                       /* (a row: its state, its length, where it is, its notes) */
            secs_text(len, E_FS, t);
            cv_text(52, 54, &FONT_XS, t, C_GRAY);
            cv_rect(92, 57, 90, 6, C_LINE);
            w = (uint32_t)((float)loop_pos * 90.0f / (float)len);
            cv_rect(92, 57, (int32_t)(w > 90u ? 90u : w), 6, loop_run ? C_HI : C_DIM);
        } else if (loop_st == LS_REC) {
            secs_text(loop_pos, E_FS, t);
            cv_text(52, 54, &FONT_XS, t, C_WHITE);
        }
        int_text((int32_t)loop_nev, t);
        text_cat(t, " NOTES");
        cv_text(236 - text_w(&FONT_XS, t), 54, &FONT_XS, t, C_GRAY);
    } else if (ui.page == PG_ARP && (G.arp_n || arp_recording)) {   /* the ARP's notes recorded (on the scale) */
        for (i = 0; i < NARPSEQ; i++) {
            int32_t x = 4 + (int32_t)i * 14, v;
            if (i >= G.arp_n) {
                cv_rect(x, 52, 13, 18, i == G.arp_n && arp_recording ? C_LINE : C_BLACK);
                continue;
            }
            v = scale_q(G.arp_seq[i] + 12 * G.octave);
            cv_rect(x, 52, 13, 18, C_LINE);
            t[0] = 0;
            text_cat(t, NOTE[(v % 12 + 12) % 12]);
            t[1] = 0;                    /* (the letter: a sharp shows as its line) */
            cv_text(x + (13 - text_w(&FONT_XS, t)) / 2, 55, &FONT_XS, t, C_WHITE);
            if (NOTE[(v % 12 + 12) % 12][1])
                cv_rect(x + 2, 52, 9, 1, C_HI);
        }
    } else if (!is_mpage(ui.page)) {    /* (MACRO: its knobs' pages there) */
        meter(4, 54, 88, "IN", ui.meter_in, live);
        meter(124, 54, 88, "OUT", ui.meter_out, 1);
    }
    cv_blit(0, 140);
    /* the bottom: the CPU, while it is high (any page) */
    cv_begin(240, 24, C_BLACK);
    if (ui.cpu_until && now < ui.cpu_until) {
        t[0] = 0;
        text_cat(t, "CPU ");
        {
            char n[8];
            int_text((int32_t)ui.cpu_v, n);
            text_cat(t, n);
        }
        text_cat(t, "%");
        cv_text(120 - text_w(&FONT_B, t) / 2, 2, &FONT_B, t, RGB(235, 50, 40));
    }
    cv_blit(0, 214);
}

/* ------------------------------------------------------------ the screensaver --- */
/* a globe turning, a cloud for each splice: its latitude by its place on the reel (and SLIDE), its drift by its
 * SPEED (backwards: the other way), its puffs by its length, SIZE and MORPH, their shapes by its waveform; the
 * splice playing white, swelling with the output */
#define SV_CX 120
#define SV_CY 124
#define SV_R 96.0f
static float sv_rot, sv_lon[NSPLICE];
static uint32_t sv_t;

static uint16_t rgbf(float r, float g, float b)
{
    r = r < 0.0f ? 0.0f : r > 255.0f ? 255.0f : r;
    g = g < 0.0f ? 0.0f : g > 255.0f ? 255.0f : g;
    b = b < 0.0f ? 0.0f : b > 255.0f ? 255.0f : b;
    return RGB((uint32_t)r, (uint32_t)g, (uint32_t)b);
}

static int sv_project(float lat, float lon, int32_t *x, int32_t *y, float *z)   /* 1: on the front */
{
    float cl = fm_cosf(lat), a = lon - sv_rot;
    *z = cl * fm_cosf(a);
    *x = SV_CX + (int32_t)(SV_R * cl * fm_sinf(a));
    *y = SV_CY - (int32_t)(SV_R * fm_sinf(lat));
    return *z > 0.0f;
}

static void sv_disc(int32_t y0, int32_t bh, int32_t cx, int32_t cy, float r, uint16_t core, uint16_t rim)   /* a puff */
{
    int32_t x, y, ri = (int32_t)r + 1;
    float r2 = r * r, c2 = r * r * 0.5f;
    for (y = cy - ri; y <= cy + ri; y++) {
        if (y < y0 || y >= y0 + bh)
            continue;
        for (x = cx - ri; x <= cx + ri; x++) {
            float d = (float)((x - cx) * (x - cx) + (y - cy) * (y - cy));
            if (d <= r2)
                cv_pset(x, y - y0, d <= c2 ? core : rim);
        }
    }
}

static void draw_saver(void)
{
    uint32_t now = plat_ms(), i, n = reel_len ? nsplice : 0u, b;
    float dt = sv_t ? (float)(now - sv_t) * 0.001f : 0.0f, lvl = fm_sqrtf((float)ui.meter_out * (1.0f / 32767.0f));
    sv_t = now;
    if (dt > 0.2f)
        dt = 0.2f;
    sv_rot += 0.12f * dt;                /* the globe: a turn in under a minute */
    for (i = 0; i < n; i++)              /* each cloud drifts at its splice's speed (x1: a turn in 25 s) */
        sv_lon[i] += 0.25f * (float)splice[i].p.speed * (1.0f / 50.0f) * dt;
    const float cr = fm_cosf(sv_rot), sr = fm_sinf(sv_rot);
    for (b = 0; b < 240u; b += 72u) {
        int32_t y0 = (int32_t)b, bh = b + 72u <= 240u ? 72 : (int32_t)(240u - b), y, x;
        uint32_t st = 0x2545F491u;
        cv_begin(240, (uint32_t)bh, C_BLACK);
        for (i = 0; i < 60u; i++) {      /* the stars: fixed, a few twinkling */
            int32_t sx, sy;
            st = st * 1664525u + 1013904223u;
            sx = (int32_t)(st >> 8) % 240;
            st = st * 1664525u + 1013904223u;
            sy = (int32_t)(st >> 8) % 240;
            if (sy >= y0 && sy < y0 + bh && (sx - SV_CX) * (sx - SV_CX) + (sy - SV_CY) * (sy - SV_CY) > 100 * 100)
                cv_pset(sx, sy - y0, (st >> 4 & 7u) == (now >> 9 & 7u) ? C_WHITE : C_GRAY);
        }
        for (y = y0; y < y0 + bh; y++) { /* the sphere: lit from the upper left, a rim of air */
            float ny = (float)(y - SV_CY) / SV_R, hw2 = 1.0f - ny * ny;
            int32_t hw;
            if (hw2 <= 0.0f)
                continue;
            hw = (int32_t)(SV_R * fm_sqrtf(hw2)) + 1;
            for (x = SV_CX - hw; x <= SV_CX + hw; x++) {
                float nx = (float)(x - SV_CX) / SV_R, z2 = hw2 - nx * nx, nz, l;
                if (z2 < 0.0f) {
                    if (z2 > -0.02f)     /* the air's glow, just outside */
                        cv_pset(x, y - y0, RGB(40, 70, 120));
                    continue;
                }
                nz = fm_sqrtf(z2);
                l = -0.45f * nx - 0.45f * ny + 0.77f * nz;
                l = l < 0.0f ? 0.0f : l;
                {   /* land: a few waves over the turned sphere, where they add up */
                    float wx = nx * cr + nz * sr, wz = nz * cr - nx * sr, rim = (1.0f - nz) * (1.0f - nz);
                    float f = fm_sinf(3.1f * wx + 1.7f * ny) + fm_sinf(2.3f * ny - 3.3f * wz + 1.0f) +
                              fm_sinf(2.7f * wz + 2.2f * wx + 2.0f);
                    if (f > 0.75f)
                        cv_pset(x, y - y0, rgbf(25.0f + 110.0f * l + 50.0f * rim, 50.0f + 130.0f * l + 40.0f * rim,
                                                20.0f + 50.0f * l + 80.0f * rim));
                    else
                        cv_pset(x, y - y0, rgbf(8.0f + 30.0f * l + 60.0f * rim, 22.0f + 70.0f * l,
                                                60.0f + 130.0f * l + 60.0f * rim));
                }
            }
        }
        for (i = 0; i < 12u; i++) {      /* the meridians and parallels: dots, turning with it */
            float lon = (float)i * (FM_TWO_PI / 12.0f), lat;
            for (lat = -1.4f; lat <= 1.4f; lat += 0.07f) {
                int32_t px, py;
                float z;
                if (sv_project(lat, lon, &px, &py, &z) && py >= y0 && py < y0 + bh)
                    cv_pset(px, py - y0, rgbf(30.0f + 60.0f * z, 60.0f + 80.0f * z, 110.0f + 90.0f * z));
            }
        }
        for (i = 0; i < 4u; i++) {
            float lat = -1.05f + 0.7f * (float)i, lon;
            for (lon = 0.0f; lon < FM_TWO_PI; lon += 0.06f) {
                int32_t px, py;
                float z;
                if (sv_project(lat, lon, &px, &py, &z) && py >= y0 && py < y0 + bh)
                    cv_pset(px, py - y0, rgbf(30.0f + 60.0f * z, 60.0f + 80.0f * z, 110.0f + 90.0f * z));
            }
        }
        for (i = 0; i < n; i++) {        /* the clouds */
            uint32_t s0, s1, k, puffs, per = reel_cap() / WAVE_W;
            volatile sp_par_t *p = &splice[i].p;
            float lat = (n > 1u ? -0.75f + 1.5f * (float)i / (float)(n - 1u) : 0.25f) + ((float)p->slide - 50.0f) * 0.003f;
            float spread = 0.09f + 0.002f * (float)p->morph, rbase = 6.0f + 0.08f * (100.0f - (float)p->size);
            int playing = i == (cur < nsplice ? cur : 0u) && sounding;
            splice_bounds(i, &s0, &s1);
            puffs = 3u + (s1 - s0) / (reel_cap() / 14u);
            puffs = puffs > 9u ? 9u : puffs;
            for (k = 0; k < puffs; k++) {
                uint32_t col = (s0 + (s1 - s0) * k / puffs) / per;
                float pk = col < ui.peaks_to ? (float)ui.peak[col] * (1.0f / 34.0f) : 0.5f, z, r;
                int32_t px, py;
                float lon = sv_lon[i] + (float)i * 2.399f + ((float)k - (float)(puffs - 1u) * 0.5f) * spread;
                float la = lat + ((k & 1u) ? 0.05f : -0.03f) * spread * 8.0f;
                if (!sv_project(la, lon, &px, &py, &z))
                    continue;
                r = rbase * (0.6f + 0.7f * pk) * (0.5f + 0.5f * z) * (playing ? 1.0f + 0.6f * lvl : 1.0f);
                sv_disc(y0, bh, px, py, r, playing ? C_WHITE : rgbf(150.0f + 60.0f * z, 155.0f + 60.0f * z, 165.0f + 60.0f * z),
                        playing ? rgbf(200, 210, 230) : rgbf(90.0f + 50.0f * z, 100.0f + 50.0f * z, 120.0f + 50.0f * z));
            }
        }
        cv_blit(0, b);
    }
}

void app_ui_init(void)
{
    lcd_fill(0, 0, 240, 240, C_BLACK);
    ui.redraw = 1;
}


void app_frame(void)
{
    static uint32_t last_draw, last_head, last_len, renders_seen;
    static int32_t last_step = -2;
    uint32_t now = plat_ms();
    input();
    midi_in(now);                        /* (MIDI in: all of it read, each frame: GLOBAL's MIDI page) */
    if (plat_cpu_pct() > cpu_hi)
        cpu_hi = plat_cpu_pct();
    if (ann_on() && ann_where()) {
        char t[64];
        t[0] = 0;
        text_cat(t, APP_NAME ". ");
        text_cat(t, PAGES[ui.page].name);
        text_cat(t, recording ? ". RECORDING" : latched ? ". PLAYING" : ". STOPPED");
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(now);
    glide_tick(now);                     /* (values gliding: undo, redo, FLAT, REVERT) */
    if (ui.cp_t)
        copy_fade(now);                  /* (COPY's FADE 3S going) */
    {   /* the CPU above 95 %, or the sound late (an xrun: a click): fewer genes at once (the oldest end as they
         * would, no new ones past the cap), so the sound thins instead of crackling; below 85 % and 3 s without a
         * late one they come back, one every half second, but not to where it was late (the ceiling: what the
         * cap was then, less 2) until 20 s without one: else each one given back clicks again, one every few
         * seconds. (The load comes in peaks a reading's average hides: a chord of 4 on every note, GRAIN, the
         * delay, at 88 .. 95 % with clicks, 2026-12-02) */
        static uint32_t cap_t, late_t, xr_seen;
        static uint8_t ceil_ = 16u;
        uint32_t c = plat_cpu_pct(), xr = plat_xruns() + xr_fake;
        int late = xr != xr_seen;
        xr_seen = xr;
        if (late) {
            late_t = now ? now : 1u;
            if (gene_cap > 4u && gene_cap - 2u < ceil_)
                ceil_ = (uint8_t)(gene_cap - 2u);
        }
        if (late_t && now - late_t >= 20000u)
            ceil_ = 16u;
        if (cap_held) {                  /* (the checks: a cap set, kept) */
        } else if ((c > 95u || late) && now - cap_t >= 100u) {
            cap_t = now;
            if (gene_cap > 4u)
                gene_cap = (uint8_t)(gene_cap - 2u);
        } else if (c < 85u && gene_cap < ceil_ && now - cap_t >= 500u && (!late_t || now - late_t >= 3000u)) {
            cap_t = now;
            gene_cap = (uint8_t)(gene_cap + 1u);
        }
    }
    {   /* the CPU at 90 % or more: shown 2 s at the bottom (its highest of the last 2 s), on any page: near where
         * the sound may click (at 75 %, a sequence's own 77 % showed it all the time, 2026-12-02). (The window
         * starts again every 2 s: once it was kept while the CPU stayed high, a peak of 98 % shown on
         * and on over a sequence at 77 %, 2026-12-02) */
        uint32_t c = cpu_fake ? cpu_fake : plat_cpu_pct();
        if (c >= 90u) {
            if (!ui.cpu_until || now >= ui.cpu_until || now - ui.cpu_w >= 2000u) {
                if (ui.cpu_v != c)
                    ui.redraw = 1;
                ui.cpu_v = 0, ui.cpu_w = now;
            }
            if (c > ui.cpu_v)
                ui.cpu_v = c, ui.redraw = 1;
            ui.cpu_until = now + 2000u;
        } else if (ui.cpu_until && now >= ui.cpu_until) {
            ui.cpu_until = 0;
            ui.redraw = 1;
        }
    }
    undo_tick(now, 0);                   /* (a change come to rest: a step back to have) */
    bk_tick(now);                        /* (a backup going out; a restore not coming) */
    ph_tick(now);                        /* (phone mode: the PINGs, the phone gone) */
    if (ui.rv_t)
        revert_step(now);
    if (ui.saving && (out_fade <= 0.0f || now - ui.saving >= 2000u)) {   /* faded out (or the sound not running) */
        int rc;
        if (ui.save_job == 3) {          /* RECORD's OCT-: the splice deleted, the reel closed up */
            uint32_t freed = splice_delete(ui.del_sp);
            char t[16];
            ui.saving = 0;
            fade_to = 1;
            secs_text(freed, rate_hz(G.rate), t);
            text_cat(t, " FREE");
            app_say("DELETED", freed ? t : "");
            return;
        }
        rc = reel_save();
        ui.saving = 0;
        fade_to = 1;                     /* and in again, over a second */
        if (rc == 0) {
            ui.set_dirty = 0;
            ui.anim_t = now ? now : 1u;
            app_say("REEL SAVED", "");
        } else {
            app_say("REEL SAVE", "FAILED");
        }
    }
    peaks_update();
    if (renders != renders_seen) {       /* the meters, once a block */
        uint32_t a = in_peak, b = out_peak;
        renders_seen = renders;
        in_peak = 0;
        out_peak = 0;
        ui.frame_in = a;
        ui.frame_out = b;
        ui.meter_in = a > ui.meter_in ? a : ui.meter_in * 7u / 8u;
        ui.meter_out = b > ui.meter_out ? b : ui.meter_out * 7u / 8u;
    }
    if (ui.mb_on && now - ui.mb_t >= 10000u) {   /* MACRO's finding: over, nothing taken */
        ui.mb_on = 0;
        ui.redraw = 1;
    }
    if (ui.ask_fn && now - ui.ask_t >= 5000u) {   /* a question gone unanswered */
        ui.ask_fn = 0;
        ui.redraw = 1;
    }
    if (ui.msg_until && now >= ui.msg_until) {
        ui.msg_until = 0;
        ui.redraw = 1;
    }
    if (seq_step + 17 * (trk_step[1] + 17 * (trk_step[2] + 17 * trk_step[3])) != last_step) {   /* (any track's step) */
        last_step = seq_step + 17 * (trk_step[1] + 17 * (trk_step[2] + 17 * trk_step[3]));
        ui.redraw = 1;
    }
    if (ui.page == PG_GLO && now - last_draw >= 500u)   /* GLOBAL: the CPU's load, twice a second */
        ui.redraw = 1;
    if (((graph_page() && graph_moves()) || page_mods()) && now - last_draw >= 50u)   /* the LFOs', the envelopes'
                                                                         * graphs, modulated values: moving */
        ui.redraw = 1;
    if (ui.anim_t) {                     /* SAVE's scene: about 30 frames a second, then gone */
        if (now - ui.anim_t >= ANIM_MS + 100u)
            ui.anim_t = 0, ui.redraw = 1;
        else if (now - last_draw >= 33u)
            ui.redraw = 1;
    }
    if (ui.page == PG_LOOP && (loop_len || loop_st == LS_REC || loop_wait) && now - last_draw >= 50u)   /* LOOP: where it is */
        ui.redraw = 1;
    if (zoom_t && now - zoom_t < ZOOM_MS + 50u && now - last_draw >= 25u)   /* (SPLICE's zoom, out and in) */
        ui.redraw = 1;
    if (recording == REC_SOS) {          /* sound on sound: the splice's columns again, five times a second */
        static uint32_t sos_t;
        if (now - sos_t >= 200u) {
            uint32_t col = splice[cur < nsplice ? cur : 0u].start / (reel_cap() / WAVE_W);
            sos_t = now;
            if (ui.peaks_to > col)
                ui.peaks_to = col;
        }
    }
    if (playhead != last_head || reel_len != last_len || ui.meter_in || ui.meter_out) {
        last_head = playhead;
        last_len = reel_len;
        if (now - last_draw >= 33u)
            ui.redraw = 1;
    }
    if (!ui.saver && ui.last_in && now - ui.last_in >= 60000u && !ui.saving) {   /* a minute untouched */
        ui.saver = 1;
        sv_t = 0;
    }
    if (ui.saver) {                      /* the globe, about 15 times a second */
        if (now - last_draw >= 66u) {
            last_draw = now;
            ui.redraw = 0;
            draw_saver();
        }
        return;
    }
    if (ui.redraw) {
        ui.redraw = 0;
        last_draw = now;
        draw();
    }
}

#ifdef PLAT_HOST
void app_host_reboot(void)               /* the RAM forgotten: the reel and its splices */
{
    uint32_t i;
    for (i = 0; i < REEL_N; i++)
        reel[i] = 0;
    reel_len = 0;
    nsplice = 1;
    cur = 0;
    ui.shown = (int32_t)cur;             /* (a splice chosen to play, or the table changed: shown, now) */
    latched = 0;
    recording = REC_OFF;
    ui.peaks_to = 0;
}

int app_expect(const char *what, int *got)
{
    uint32_t c = shown_sp();             /* (the splice shown: what SELECT chose, the knobs edit) */
    if (!strcmp(what, "samples"))        /* the reel's length, in samples */
        *got = (int)reel_len;
    else if (!strcmp(what, "len"))       /* the current splice's length, in ms */
    {
        uint32_t s0, s1;
        splice_bounds(c, &s0, &s1);
        *got = (int)((float)(s1 - s0) * 1000.0f / rate_hz(splice[c].rate));
    } else if (!strcmp(what, "splices"))
        *got = (int)nsplice;
    else if (!strcmp(what, "clk_bpm"))   /* MIDI: the clock in's tempo (x DIV), 0 none */
        *got = mclk.run && mclk.per > 0.0f ? (int)(60e6f / (mclk.per * 24.0f) * mdiv_k(G.mi_div) + 0.5f) : 0;
    else if (!strcmp(what, "clk_ratio"))   /* MIDI: the followers' tempo over the BPM's, % (0 none) */
        *got = (int)(clk_ratio * 100.0f + 0.5f);
    else if (!strcmp(what, "clk_locked")) {   /* MIDI: the followers on the clock's beats (within 0.1 beat) */
        float e = (float)(mclk.ticks ? mclk.ticks - 1u : 0u) * (1.0f / 24.0f) * mdiv_k(G.mi_div) - clk_beats;
        *got = mclk.run && clk_ratio > 0.0f && e < 0.1f && e > -0.1f;
    } else if (!strcmp(what, "clk_out0"))   /* MIDI: the clock ticks sent, counted from 0 again */
        *got = 0, mclk.n_clk_out = 0;
    else if (!strcmp(what, "mk_in"))     /* MIDI: the keys notes in hold (bits) */
        *got = (int)mclk.mk_in;
    else if (!strcmp(what, "clk_out"))   /* MIDI: clock ticks sent since the last ask */
        *got = (int)mclk.n_clk_out, mclk.n_clk_out = 0;
    else if (!strcmp(what, "midi_dropped"))  /* MIDI in read and let go (app_frame) */
        *got = (int)mclk.n_in;
    else if (!strcmp(what, "playing_cur"))   /* the splice playing (cur), whichever is shown */
        *got = (int)cur + 1;
    else if (!strcmp(what, "cur"))
        *got = (int)c + 1;
    else if (!strcmp(what, "playing"))
        *got = latched;
    else if (!strcmp(what, "sounding"))
        *got = sounding;
    else if (!strcmp(what, "recording"))
        *got = recording;
    else if (!strcmp(what, "page"))
        *got = ui.page;
    else if (!strcmp(what, "step"))      /* the step playing, 1.. (0 none) */
        *got = (int)seq_step + 1;
    else if (!strcmp(what, "rate"))      /* the current splice's rate (RATE_*) */
        *got = splice[c].rate;
    else if (!strcmp(what, "speed"))
        *got = splice[c].p.speed;
    else if (!strcmp(what, "size"))
        *got = splice[c].p.size;
    else if (!strcmp(what, "note"))
        *got = note;
    else if (!strcmp(what, "fade"))      /* the output's fade, in % */
        *got = (int)(out_fade * 100.0f + 0.5f);
    else if (!strcmp(what, "phone"))     /* phone mode: linked (1) */
        *got = ph.on;
    else if (!strcmp(what, "phone_links"))   /* links made since the start */
        *got = (int)ph.links;
    else if (!strcmp(what, "phone_pings"))   /* PINGs sent */
        *got = (int)ph.pings;
    else if (!strcmp(what, "phone_sets"))    /* SET frames sent */
        *got = (int)ph.sets;
    else if (!strcmp(what, "phone_states"))  /* STATE frames taken */
        *got = (int)ph.states;
    else if (!strcmp(what, "phone_layouts")) /* 3e: LAYOUT frames taken */
        *got = (int)ph.layouts;
    else if (!strcmp(what, "phone_lay"))     /* the phone's table taken */
        *got = (int)ph.lay;
    else if (!strcmp(what, "phone_views"))   /* VIEW frames taken */
        *got = (int)ph.views;
    else if (!strcmp(what, "phone_asks"))    /* ASK frames sent */
        *got = (int)ph.asks;
    else if (!strcmp(what, "phone_ask_id"))  /* the last ASK's id */
        *got = (int)ph.ask_id;
    else if (!strcmp(what, "phone_cv"))      /* the close view's columns */
        *got = (int)phx.cv_cols;
    else if (!strcmp(what, "phone_dones"))   /* DONE frames taken */
        *got = (int)ph.dones;
    else if (!strcmp(what, "phone_mods"))    /* 3f: MOD frames taken */
        *got = (int)ph.mods;
    else if (!strcmp(what, "phone_loops"))   /* note loops taken whole */
        *got = (int)ph.loops;
    else if (!strcmp(what, "phone_busy"))    /* another phone's HELLOs refused */
        *got = (int)ph.busy;
    else if (!strcmp(what, "peaks"))         /* the overview's columns (as far as recorded) */
        *got = (int)ui.peaks_to;
    else if (!strcmp(what, "phone_evs"))     /* EVENT frames sent */
        *got = (int)ph.evs;
    else if (!strcmp(what, "phone_due"))     /* blocks waiting to go */
        *got = ph.due != 0;
    else if (!strcmp(what, "saving"))
        *got = ui.saving != 0;
    else if (!strcmp(what, "saver"))
        *got = ui.saver;
    else if (!strcmp(what, "cursor"))    /* REEL's cursor in the reel (samples), -1 none */
        *got = (int)splice[c].start;
    else if (!strcmp(what, "cut_at_cursor"))   /* a splice starts at the cursor */
    {
        uint32_t i;
        *got = 0;
        for (i = 0; i < nsplice; i++)
            if (splice[i].start == splice[c].start && i != c)
                *got = 1;
    } else if (!strcmp(what, "arp_pat"))
        *got = G.arp_pat;
    else if (!strcmp(what, "arp_note1"))  /* the first note recorded, on the scale (semitones from C4) */
        *got = scale_q(G.arp_seq[0]);
    else if (!strcmp(what, "loop"))      /* the loop's state (LS_*) */
        *got = loop_st;
    else if (!strcmp(what, "lock_att"))  /* the step edited's own attack (-1: the splice's) */
        *got = trk_lock(ui.track)[ui.step < NSTEP ? ui.step : 0u][LK_ATT] <= 100u ? trk_lock(ui.track)[ui.step < NSTEP ? ui.step : 0u][LK_ATT] : -1;
    else if (!strcmp(what, "lock_speed"))   /* the step edited's own speed (x 50), -999: the splice's */
        *got = trk_lock(ui.track)[ui.step < NSTEP ? ui.step : 0u][LK_SPEED] != LOCK_NONE
                   ? (int)trk_lock(ui.track)[ui.step < NSTEP ? ui.step : 0u][LK_SPEED] - LOCK_SPEED0 : -999;
    else if (!strcmp(what, "lock_pitch"))   /* its own pitch, -999: the splice's */
        *got = trk_lock(ui.track)[ui.step < NSTEP ? ui.step : 0u][LK_PITCH] != LOCK_NONE
                   ? (int)trk_lock(ui.track)[ui.step < NSTEP ? ui.step : 0u][LK_PITCH] - LOCK_PITCH0 : -999;
    else if (!strcmp(what, "splice_samples"))   /* the current splice's length, in samples */
    {
        uint32_t s0, s1;
        splice_bounds(c, &s0, &s1);
        *got = (int)(s1 - s0);
    } else if (!strcmp(what, "mod_pitch"))   /* the modulation now, x100 (1: a full depth) */
        *got = (int)(mod_now[TGT_PITCH] * 100.0f);
    else if (!strcmp(what, "mod_size"))
        *got = (int)(mod_now[TGT_SIZE] * 100.0f);
    else if (!strcmp(what, "mod_fine"))      /* FINE's modulation now, x100 (cents at a full depth's 100) */
        *got = (int)(mod_now[TGT_FINE] * 100.0f);
    else if (!strcmp(what, "lfo1_off"))      /* LFO 1's OFFSET */
        *got = G.lfo_off[0];
    else if (!strcmp(what, "mod_level"))
        *got = (int)(mod_now[TGT_LEVEL] * 100.0f);
    else if (!strcmp(what, "macro1"))    /* MACRO's K1: its page x 10 + its knob (-1 none) */
        *got = G.macro[0].on ? G.macro[0].page * 10 + G.macro[0].k : -1;
    else if (!strcmp(what, "sos"))
        *got = G.sos;
    else if (!strcmp(what, "freeze"))
        *got = G.rfreeze;
    else if (!strcmp(what, "fkey1"))     /* MACRO's first top key: its function (FN_*), 0 none */
        *got = G.fkey[0][1];
    else if (!strcmp(what, "tail"))
        *got = G.tail;
    else if (!strcmp(what, "log_erases"))   /* the settings' log erased since the start (a gap each) */
        *got = (int)log_erases;
    else if (!strcmp(what, "rmix"))
        *got = G.rmix;
    else if (!strcmp(what, "morph"))     /* the current splice's MORPH */
        *got = splice[c].p.morph;
    else if (!strcmp(what, "undo_back")) /* the steps there are to undo */
        *got = (int)ulen;
    else if (!strcmp(what, "eq1k"))      /* the EQ's 1K band (0.5 dB) */
        *got = G.eq[4];
    else if (!strcmp(what, "edit_step"))   /* the step the SEQ pages edit (1 ..) */
        *got = (int)ui.step + 1;
    else if (!strcmp(what, "loop_to"))   /* LOOP's TO (bit t: track t + 1) */
        *got = G.loop_to;
    else if (!strcmp(what, "cpu98") || !strcmp(what, "cpu92") || !strcmp(what, "cpu77") || !strcmp(what, "cpu0")) {
        /* (the checks: the CPU's reading as if 98 / 92 / 77 %; cpu0: the real one again) */
        cpu_fake = what[4] ? (uint32_t)(what[3] - '0') * 10u + (uint32_t)(what[4] - '0') : 0u;
        cap_held = cpu_fake != 0u;       /* (the guard left alone meanwhile) */
        *got = (int)cpu_fake;
    } else if (!strcmp(what, "cpu_shown"))   /* the CPU at the bottom: its figure, 0 none */
        *got = ui.cpu_until && plat_ms() < ui.cpu_until ? (int)ui.cpu_v : 0;
    else if (!strcmp(what, "xrun")) {     /* (the checks: the sound late once, as an xrun on the device) */
        xr_fake++;
        *got = 1;
    } else if (!strcmp(what, "gene_cap"))
        *got = gene_cap;
    else if (!strcmp(what, "cap4")) {     /* (the checks: the genes capped at 4, as the CPU above 95 % would) */
        cap_held = 1;
        gene_cap = 4;
        *got = 4;
    } else if (!strcmp(what, "genes"))     /* genes playing now (most of all, since the last ask) */
        *got = (int)eng_genes_peak();
    else if (!strcmp(what, "tune2"))     /* track 2's TUNE */
        *got = G.th[1].tune;
    else if (!strcmp(what, "keys_to"))   /* KEYS TO (bit t: track t + 1) */
        *got = G.keys_to;
    else if (!strcmp(what, "rec_cursor"))   /* RECORD's CURSOR (samples into the splice) */
        *got = (int)rec_cursor;
    else if (!strcmp(what, "fkey1_lit"))   /* MACRO's first top key (23) lit (its switch on), the rest aside */
        *got = (int)(ui.lit_keys >> 23 & 1u);
    else if (!strcmp(what, "t3seq2"))    /* track 3's step 2: its splice (1..), 0 a rest */
        *got = trk_seq(2)[1] + 1;
    else if (!strcmp(what, "t3len"))     /* track 3's LENGTH */
        *got = *trk_len(2);
    else if (!strcmp(what, "t3lock_speed"))   /* track 3's step 1: its own SPEED (x 50), -999 its splice's */
        *got = trk_lock(2)[0][LK_SPEED] != LOCK_NONE ? (int)trk_lock(2)[0][LK_SPEED] - LOCK_SPEED0 : -999;
    else if (!strcmp(what, "tune4"))     /* track 4's TUNE */
        *got = G.th[3].tune;
    else if (!strcmp(what, "gain3"))     /* track 3's gain over its LEVEL (COPY's fade), % */
        *got = (int)(trk_gain[2] * 100.0f + 0.5f);
    else if (!strcmp(what, "mod_len1"))  /* the modulation on T1 LENGTH now (x 100) */
        *got = (int)(mod_now[TGT_LEN1] * 100.0f);
    else if (!strcmp(what, "t1len_now"))   /* track 1's LENGTH as modulated now */
        *got = (int)eng_len_now(0);
    else if (!strcmp(what, "lfo1_tgt"))  /* LFO 1's first route's target */
        *got = G.lfo[0].tgt[0];
    else if (!strcmp(what, "track"))     /* the track the SEQ pages edit (1 .. 4) */
        *got = (int)ui.track + 1;
    else if (!strcmp(what, "eq63"))      /* the EQ's 63 band */
        *got = G.eq[0];
    else if (!strcmp(what, "eq8k"))      /* the EQ's 8K band */
        *got = G.eq[7];
    else if (!strcmp(what, "level2"))    /* track 2's level (MIXER) */
        *got = G.th[1].level;
    else if (!strcmp(what, "macro5"))    /* MACRO 2's K1: its page x 10 + its knob (-1 none) */
        *got = G.macro2[0].on ? G.macro2[0].page * 10 + G.macro2[0].k : -1;
    else if (!strcmp(what, "repeats"))   /* the delay's REPEATS */
        *got = G.repeats;
    else if (!strcmp(what, "halo"))      /* the delay's HALO */
        *got = G.halo;
    else if (!strcmp(what, "gliding"))   /* values gliding (undo, FLAT, REVERT) */
        *got = gl.on;
    else if (!strcmp(what, "out_level"))   /* the output's peak in the last block read (0 .. 32767) */
        *got = (int)ui.frame_out;
    else if (!strcmp(what, "hold"))
        *got = G.hold;
    else if (!strcmp(what, "att"))       /* the current splice's attack */
        *got = splice[c].p.att;
    else if (!strcmp(what, "t1step"))    /* the tracks' steps playing, 1.. (0 none) */
        *got = (int)seq_step + 1;
    else if (!strcmp(what, "t2step"))
        *got = (int)trk_step[1] + 1;
    else if (!strcmp(what, "t2ahead"))   /* track 2's steps ahead of track 1's (round its length) */
        *got = (int)(((trk_step[1] - seq_step) % 4 + 4) % 4);
    else if (!strcmp(what, "t1pos")) {   /* track 1 held: its lane's dot (the newest gene), in % */
        uint32_t a = splice[cur < nsplice ? cur : 0u].start, b = cur + 1u < nsplice ? splice[cur + 1u].start : reel_len;
        *got = b > a && playhead >= a && playhead < b ? (int)((playhead - a) * 100u / (b - a)) : -1;
    } else if (!strcmp(what, "t2pos"))
        *got = (int)(trk_pos[1] * 100.0f);
    else if (!strcmp(what, "t2mode"))    /* track 2's MODE (0 HOLD, 1 SEQ) */
        *got = G.th[1].mode;
    else if (!strcmp(what, "t3pos"))     /* track 3 held: where in its splice, in % */
        *got = (int)(trk_pos[2] * 100.0f);
    else if (!strcmp(what, "t2seq3"))    /* track 2's first three steps' splices, 1.., as digits */
        *got = (G.trk[0].seq[0] + 1) * 100 + (G.trk[0].seq[1] + 1) * 10 + (G.trk[0].seq[2] + 1);
    else if (!strcmp(what, "t2drift"))
        *got = G.th[1].drift;
    else if (!strcmp(what, "seq_len"))
        *got = G.seq_len;
    else if (!strcmp(what, "seq3"))      /* the first three steps' splices, 1.., as digits (0: a rest) */
        *got = (G.seq[0] + 1) * 100 + (G.seq[1] + 1) * 10 + (G.seq[2] + 1);
    else if (!strcmp(what, "loop_run"))
        *got = loop_run;
    else if (!strcmp(what, "play_note")) /* the note sounding */
        *got = play_note;
    else if (!strcmp(what, "loop_wait"))
        *got = loop_wait;
    else if (!strcmp(what, "loop_cycles"))
        *got = (int)loop_cycles;
    else if (!strcmp(what, "loop_len"))  /* the loop's length in frames */
        *got = (int)loop_len;
    else if (!strcmp(what, "loop_note"))
        *got = loop_note;
    else if (!strcmp(what, "loop_notes"))
        *got = (int)loop_nev;
    else if (!strcmp(what, "keys_pitch"))
        *got = ui.keys_pitch;
    else if (!strcmp(what, "arp_n"))
        *got = G.arp_n;
    else if (!strcmp(what, "octave"))
        *got = G.octave;
    else if (!strcmp(what, "keys_lit"))  /* the keys lit (a bit a key, the lowest bit 0) */
        *got = (int)ui.lit_keys;
    else if (!strcmp(what, "keys_mid"))  /* the keys glowing: the splices */
        *got = (int)ui.mid_keys;
    else if (!strcmp(what, "level"))     /* the current splice's mean level (|sample|) */
    {
        uint32_t s0, s1, i;
        uint64_t m = 0;
        splice_bounds(c, &s0, &s1);
        for (i = s0; i < s1 && i < REEL_N; i++)
            m += (uint32_t)(reel[i] < 0 ? -reel[i] : reel[i]);
        *got = s1 > s0 ? (int)(m / (s1 - s0)) : 0;
    }
    else if (!strcmp(what, "peak"))      /* the reel's loudest sample in the current splice */
    {
        uint32_t s0, s1, i, m = 0;
        splice_bounds(c, &s0, &s1);
        m = wv_peak(s0, s1, 1u);         /* (linked: the phone's, from its views) */
        (void)i;
        *got = (int)m;
    }
    else if (!strcmp(what, "sound"))     /* the output in the last block read: 1 = louder than -40 dBFS */
        *got = ui.frame_out > 327u;
    else if (!strcmp(what, "heard"))
        *got = ui.frame_in > 327u;
    else
        return 0;
    return 1;
}
#endif
