/* SPDX-License-Identifier: MPL-2.0 */
/* REEL-1 phone mode, step 1 (a proof of concept): the engine (app/dsp/engine.c, unchanged) as WebAssembly, driven by
 * a web page (phone/poc). No C library: engine.c needs none; the few the compiler may call are here. The page writes
 * the reel and its splices, sets a few values, presses keys, and asks for blocks of sound. */
#include <stdint.h>
#include "../../app/engine.h"
#include "../../app/phstate.h"

#define EXPORT(n) __attribute__((export_name(#n)))
#define BLK 128u                         /* an AudioWorklet's quantum */

void *memset(void *d, int c, unsigned long n)
{
    uint8_t *p = d;
    while (n--)
        *p++ = (uint8_t)c;
    return d;
}
void *memcpy(void *d, const void *s, unsigned long n)
{
    uint8_t *p = d;
    const uint8_t *q = s;
    while (n--)
        *p++ = *q++;
    return d;
}
void *memmove(void *d, const void *s, unsigned long n)
{
    uint8_t *p = d;
    const uint8_t *q = s;
    if (p < q)
        while (n--)
            *p++ = *q++;
    else
        while (n--)
            p[n] = q[n];
    return d;
}

static int32_t lr[2u * BLK];
static float out[2u * BLK];              /* the block, -1 .. 1, L R L R .. */

EXPORT(reel_ptr) int16_t *reel_ptr(void) { return reel; }
EXPORT(reel_cap) uint32_t reel_cap(void) { return REEL_N; }
EXPORT(out_ptr) float *out_ptr(void) { return out; }
EXPORT(blk) uint32_t blk(void) { return BLK; }

static void sp_defaults(volatile sp_par_t *p)   /* (as app.c's) */
{
    p->speed = 50, p->size = 0, p->slide = 0, p->morph = 30;
    p->att = 0, p->dec = 50, p->sus = 100, p->rel = 10;
}

EXPORT(init) void init(void)             /* the settings as app.c's glob_defaults has them (those the engine reads) */
{
    uint32_t i, t, k;
    G.magic = 0x364C4552u;               /* app.c's SET_MAGIC ("REL6"): a preset from here restores on an FM-1 */
    G.pitch = G.fine = 0;
    G.rate = RATE_44;
    G.bpm = 120;
    G.mon = 0;
    G.level = 80;
    G.tail = 0;
    for (t = 0; t < NTRACK; t++) {
        G.th[t].mode = TM_SEQ, G.th[t].on = t == 0u, G.th[t].level = 100;
        G.th[t].pan = 0, G.th[t].drift = 0, G.th[t].pmode = PM_TAPE, G.th[t].tune = 0;
    }
    for (t = 0; t < NTRACK - 1u; t++) {
        G.trk[t].len = 4, G.trk[t].adv = ADV_8;
        for (k = 0; k < NSTEP; k++) {
            G.trk[t].seq[k] = (int8_t)(k < 4u ? k : 0u);
            for (i = 0; i < NLOCK; i++)
                G.trk[t].lock[k][i] = LOCK_NONE;
        }
    }
    G.rmode = RM_NEW, G.sos = 50, G.gmorph = 0, G.chord = CH_OFF, G.scale = SC_CHROM;
    for (i = 0; i < NSTEP * NLOCK; i++)
        (&G.lock[0][0])[i] = LOCK_NONE;
    G.zone = 2, G.drate = 50, G.skew = 50, G.repeats = 40, G.color = 50, G.halo = 0, G.dmix = 0, G.hold = 0;
    G.rsize = 60, G.rdamp = 40, G.rmix = 0;
    for (i = 0; i < NLFO; i++) {
        G.lfo[i].rate = (uint8_t)(30u + 10u * i), G.lfo[i].shape = LFO_SINE;
        G.lfo[i].tgt[0] = G.lfo[i].tgt[1] = TGT_OFF;
    }
    for (i = 0; i < NMENV; i++)
        G.menv[i].dec = 40, G.menv[i].tgt[0] = G.menv[i].tgt[1] = TGT_OFF;
    G.loop_to = 1, G.pitch_all = PA_TRACKS, G.keys_to = 1, G.grain = 50;
    G.arp_div = DIV_16, G.arp_pat = ARP_UP, G.arp_oct = 1, G.arp_gate = 50;
    G.seq_on = 0, G.seq_len = 4, G.seq_adv = ADV_END;
    for (i = 0; i < NSTEP; i++)
        G.seq[i] = (int8_t)(i < 4u ? i : 0u);
    for (i = 0; i < NSPLICE; i++)
        sp_defaults(&splice[i].p);
    loop_run = 1;
    fade_to = 1;
    eng_init();
}

EXPORT(set_reel) void set_reel(uint32_t len, uint32_t n)   /* the reel: len samples written at reel_ptr(), in n equal
                                                             * splices */
{
    uint32_t i;
    if (len > REEL_N)
        len = REEL_N;
    if (n < 1u)
        n = 1u;
    if (n > NSPLICE)
        n = NSPLICE;
    for (i = 0; i < n; i++) {
        splice[i].start = (uint32_t)((uint64_t)len * i / n);
        splice[i].rate = RATE_44;
    }
    reel_len = len;
    nsplice = n;
    cur = 0;
}

/* a value: 0 SPEED (-100 .. 100), 1 SIZE, 2 SLIDE, 3 MORPH (every splice's, 0 .. 100), 4 splice, 5 PLAY (0/1),
 * 6 LEVEL, 7 reverb MIX, 8 delay MIX, 9 BPM, 10 SEQ on, 11 tracks on (bits), 12 track 2..4 drift (0.01 %), 13 GRAIN
 * pitch (0/1), 14 PITCH (semitones) */
static uint32_t one_sp;                  /* linked: SPEED .. MORPH the current splice's only (as the FM-1's knobs) */
EXPORT(set_one) void set_one(uint32_t on) { one_sp = on; }
EXPORT(set) void set(uint32_t what, int32_t v)
{
    uint32_t c, t;
    for (c = one_sp ? (cur < NSPLICE ? cur : 0u) : 0u; what < 4u && c < NSPLICE; c = one_sp ? NSPLICE : c + 1u)
        switch (what) {
        case 0: splice[c].p.speed = (int8_t)v; break;
        case 1: splice[c].p.size = (uint8_t)v; break;
        case 2: splice[c].p.slide = (uint8_t)v; break;
        default: splice[c].p.morph = (uint8_t)v; break;
        }
    switch (what) {
    case 4: cur = (uint32_t)v < nsplice ? (uint32_t)v : 0u; break;
    case 5: latched = (uint8_t)(v != 0); break;
    case 6: G.level = (uint8_t)v; break;
    case 7: G.rmix = (uint8_t)v; break;
    case 8: G.dmix = (uint8_t)v; break;
    case 9: G.bpm = (uint8_t)v; break;
    case 10: G.seq_on = (uint8_t)(v != 0); break;
    case 11:
        for (t = 0; t < NTRACK; t++)
            G.th[t].on = (uint8_t)(v >> t & 1);
        break;
    case 12:
        for (t = 1; t < NTRACK; t++)
            G.th[t].drift = (int16_t)(v * (int32_t)t);
        break;
    case 13: G.pitch_all = v ? PA_GRAIN : PA_TAPE; break;
    case 14: G.pitch = (int8_t)v; break;
    default: break;
    }
}

EXPORT(key) void key(uint32_t k, uint32_t on)   /* a key (0 .. 15, its semitone from C) down or up, as app.c's */
{
    uint32_t i, j;
    k &= 15u;
    if (on) {
        held |= 1u << k;
        if (held_n < 32u)
            held_order[held_n++] = (uint8_t)k;
        note = (int32_t)k;
        note_seq++;
    } else {
        held &= ~(1u << k);
        for (i = j = 0; i < held_n; i++)
            if (held_order[i] != k)
                held_order[j++] = held_order[i];
        held_n = (uint8_t)j;
    }
}

static int32_t inb[2u * BLK];            /* the input (the phone's mic), as the FM-1's USB input: L R, 16 bits << 8 */
static uint32_t in_on;
EXPORT(in_ptr) int32_t *in_ptr(void) { return inb; }
EXPORT(set_in) void set_in(uint32_t on) { in_on = on; }
EXPORT(render) void render(void)         /* a block into out_ptr(); the input at in_ptr() when set_in(1) */
{
    uint32_t i;
    eng_usb_in(in_on ? inb : 0);
    eng_render(lr, BLK, 4096u);
    for (i = 0; i < 2u * BLK; i++)
        out[i] = (float)lr[i] * (1.0f / 8388608.0f);   /* (1 << 23: the FM-1's 16-bit full scale, << 8) */
}

EXPORT(genes) uint32_t genes(void) { return eng_genes_peak(); }
EXPORT(playpos) uint32_t playpos(void) { return playhead; }

/* ---- presets: the backup's own format (app.c, tools/reel_backup.py), written and read by the page. The page reads
 * and writes the settings, the splice table and the note loop here, the samples at reel_ptr(). */
static uint8_t lbuf[3840];               /* (the note loop's bytes: PLAT_STORE_MAX, as app.c's lbuf) */
EXPORT(g_ptr) volatile glob_t *g_ptr(void) { return &G; }
EXPORT(g_size) uint32_t g_size(void) { return sizeof(glob_t); }
EXPORT(sp_ptr) volatile splice_t *sp_ptr(void) { return splice; }
EXPORT(sp_size) uint32_t sp_size(void) { return sizeof(splice_t) * NSPLICE; }
EXPORT(n_splice) uint32_t n_splice(void) { return nsplice; }
EXPORT(cur_splice) uint32_t cur_splice(void) { return cur; }
EXPORT(reel_n) uint32_t reel_n(void) { return reel_len; }
EXPORT(loop_ptr) uint8_t *loop_ptr(void) { return lbuf; }
EXPORT(loop_cap) uint32_t loop_cap(void) { return sizeof lbuf; }
EXPORT(loop_out) uint32_t loop_out(void)   /* the note loop into loop_ptr(): its bytes (empty or busy: 4 of none) */
{
    uint32_t n = loop_st == LS_PLAY || loop_st == LS_EMPTY ? eng_loop_export(lbuf, sizeof lbuf) : 0u;
    if (!n) {
        lbuf[0] = lbuf[1] = lbuf[2] = lbuf[3] = 0;
        n = 4u;
    }
    return n;
}
/* a preset in place: the settings and the splices already written at g_ptr(), sp_ptr() (gsize of the settings: what
 * an older one lacks, zero), the samples at reel_ptr(); the loop's bytes at loop_ptr() */
EXPORT(load_done) void load_done(uint32_t len, uint32_t n, uint32_t c, uint32_t loop_n)
{
    eng_genes_off();
    if (!G.loop_to)                      /* (as app.c's restore: what older settings hold as 0) */
        G.loop_to = 1;
    if (!G.grain)
        G.grain = 50;
    if (!G.keys_to)
        G.keys_to = 1;
    reel_len = len < REEL_N ? len : REEL_N;
    nsplice = n < 1u ? 1u : n > NSPLICE ? NSPLICE : n;
    cur = c < nsplice ? c : 0u;
    if (loop_n >= 16u && loop_n <= sizeof lbuf)
        eng_loop_import(lbuf, loop_n);
    else
        loop_cmd = LC_CLEAR;
}
/* a value back, as set() takes it (the page's knobs after a preset): 0..3 the current splice's, 4 cur, 6.. G's */
EXPORT(get) int32_t get(uint32_t what)
{
    volatile sp_par_t *p = &splice[cur < NSPLICE ? cur : 0u].p;
    switch (what) {
    case 0: return p->speed;
    case 1: return p->size;
    case 2: return p->slide;
    case 3: return p->morph;
    case 4: return (int32_t)cur;
    case 5: return latched;
    case 6: return G.level;
    case 7: return G.rmix;
    case 8: return G.dmix;
    case 9: return G.bpm;
    case 10: return G.seq_on;
    case 11: return G.th[0].on | G.th[1].on << 1 | G.th[2].on << 2 | G.th[3].on << 3;
    case 12: return G.th[1].drift;
    case 13: return G.pitch_all == PA_GRAIN;
    case 14: return G.pitch;
    default: return 0;
    }
}

/* phone mode's STATE (app/phstate.h): this engine's state for the FM-1's screen, about 30 a second; cpu: the load, % */
static ph_state_t st;
EXPORT(state) ph_state_t *state(uint32_t cpu)
{
    ph_state_fill(&st, cpu);
    return &st;
}
EXPORT(state_size) uint32_t state_size(void) { return sizeof st; }

/* phone mode, step 3e: the reel's side of the link (phone/PROTOCOL.md). The FM-1 keeps the splice table (SET); the
 * samples and their length are here. VIEW's peaks; an ASK's edits of the samples. */
#define VIEW_W 232u                      /* (app.c's WAVE_W: the columns on the FM-1's screen) */
static uint8_t pk[VIEW_W];
/* cols columns over n samples from first, each its loudest (0 .. 127, a few samples looked at, however far it spans).
 * The overview (VIEW 0): a column each reel_cap() / 232 samples (the FM-1's REEL page), as far as recorded: cols =
 * reel_len / that, rounded up; first 0, n = cols x that */
EXPORT(peaks) uint8_t *peaks(uint32_t first, uint32_t n, uint32_t cols)
{
    uint32_t c, i;
    if (cols > VIEW_W)
        cols = VIEW_W;
    for (c = 0; c < cols; c++) {
        uint32_t a = first + (uint32_t)((uint64_t)n * c / cols), b = first + (uint32_t)((uint64_t)n * (c + 1u) / cols);
        uint32_t st, m = 0;
        if (b <= a)
            b = a + 1u;
        st = (b - a) / 64u + 1u;
        for (i = a; i < b && i < reel_len; i += st) {
            uint32_t v = (uint32_t)(reel[i] < 0 ? -reel[i] : reel[i]);
            m = v > m ? v : m;
        }
        pk[c] = (uint8_t)((m * 127u + 32766u) / 32767u);
    }
    return pk;
}
/* ASK DELETE (d, s0, s1): splice d's samples gone, the reel after them moved down; the note loop's notes follow (the
 * table: the FM-1's SETs, already in). Then LAYOUT (the length) and VIEW 0 */
EXPORT(reel_cut) uint32_t reel_cut(uint32_t d, uint32_t s0, uint32_t s1)
{
    uint32_t i, len = reel_len;
    if (s1 <= s0 || s1 > len)
        return 1;
    eng_genes_off();
    for (i = s1; i < len; i++)
        reel[i - (s1 - s0)] = reel[i];
    reel_len = len - (s1 - s0);
    eng_loop_splice_gone(d);
    return 0;
}
/* ASK CLEAR: the reel empty */
EXPORT(reel_clear) void reel_clear(void)
{
    eng_genes_off();
    reel_len = 0;
}

/* 3f: MOD (app/phstate.h), with each STATE: mod_frame() bytes at mod_ptr(). The note loop for the FM-1's loop page:
 * loop_out() (above), sent as LOOP frames when it changes */
static uint8_t mb[PH_MOD_MAX];
EXPORT(mod_ptr) uint8_t *mod_ptr(void) { return mb; }
EXPORT(mod_frame) uint32_t mod_frame(void) { return ph_mod_fill(mb); }

/* ---- the link (phone/PROTOCOL.md): what the FM-1 sends, into the engine's variables. The page writes SET's G and
 * splice blocks straight into g_ptr() / sp_ptr(); EVENT's arguments at ev_ptr() (KEYS: held_order; TRANSPORT: its 10
 * numbers, 32 bits each) */
static uint32_t evb[16];
EXPORT(ev_ptr) uint32_t *ev_ptr(void) { return evb; }
EXPORT(ev_keys) void ev_keys(uint32_t h, int32_t nt, uint32_t seq, uint32_t n)   /* KEYS: the order at ev_ptr() */
{
    uint32_t i;
    const uint8_t *o = (const uint8_t *)evb;
    n = n > 32u ? 32u : n;
    for (i = 0; i < n; i++)
        held_order[i] = o[i];
    held_n = (uint8_t)n;
    held = h;
    note = nt;
    note_seq = seq;
}
EXPORT(ev_transport) void ev_transport(void)   /* TRANSPORT: PLAY, LOOP on, scrub, its place and rate, the fade, REC,
                                                * its cursor, the keys' modes (app.c's ph_transport, in order) */
{
    latched = (uint8_t)evb[0], loop_run = (uint8_t)evb[1], scrub_on = (uint8_t)evb[2], scrub_at = evb[3];
    scrub_rate = (uint8_t)evb[4], fade_to = (uint8_t)evb[5], recording = (uint8_t)evb[6], rec_cursor = evb[7];
    key_splices = (uint8_t)evb[8], arp_recording = (uint8_t)evb[9];
}
EXPORT(ev_one) void ev_one(uint32_t type, uint32_t a)   /* the one-shots: 3 LOOP, 4 SYNC, 5 NUDGE, 6 PANIC, 7 GENES OFF */
{
    switch (type) {
    case 3: loop_cmd = (uint8_t)a; break;
    case 4: trk_sync = 1; break;
    case 5: trk_nudge = (uint8_t)a; break;
    case 6: eng_panic(); break;
    case 7: eng_genes_off(); break;
    default: break;
    }
}
EXPORT(set_cur) void set_cur(uint32_t c, uint32_t n)   /* SET region 2: cur; nsplice (0: not taken, before LAYOUT TAKEN) */
{
    if (n >= 1u && n <= NSPLICE)
        nsplice = n;
    cur = c < nsplice ? c : 0u;
}
EXPORT(sp_start) uint32_t sp_start(uint32_t i) { return i < NSPLICE ? splice[i].start : 0u; }
EXPORT(sp_rate) uint32_t sp_rate(uint32_t i) { return i < NSPLICE ? splice[i].rate : 0u; }
EXPORT(rec_now) uint32_t rec_now(void) { return recording; }
