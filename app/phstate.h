/* SPDX-License-Identifier: MPL-2.0 */
/* Phone mode's STATE (phone/PROTOCOL.md, step 3d): the engine's state as the screen reads it, one record about 30
 * times a second from the phone to the FM-1 (EVENT's opposite). One definition for both ends: the phone's engine
 * (phone/wasm/eng_wasm.c) fills it from its variables, the FM-1 (app.c, linked) writes them back from it, so the
 * screen's code reads what it always did. Sent as its bytes (little-endian on both), packed 8 for 7. */
#pragma once
#include <stdint.h>
#include "engine.h"

#define PH_STATE_VERSION 1u
typedef struct {
    uint32_t playhead, loop_len, loop_pos, loop_nev, loop_cycles, out_peak, in_peak, genes;
    int32_t seq_step, loop_note, play_note, arp_at, keys_pitch, trk_step[NTRACK];
    int16_t trk_pos[NTRACK], env_now, lfo_phase[NLFO], lfo_out, menv_now[NMENV], out_fade;   /* (x 32767) */
    uint8_t sounding, env_stage, menv_stage[NMENV], loop_st, loop_wait, len_now[NTRACK], cpu, version;
} ph_state_t;

static inline int16_t ph_q15(float f) { return (int16_t)(f >= 1.0f ? 32767 : f <= -1.0f ? -32767 : (int)(f * 32767.0f)); }
static inline float ph_f(int16_t q) { return (float)q * (1.0f / 32767.0f); }

/* the phone: its engine's state into s (cpu: its load, %) */
static inline void ph_state_fill(ph_state_t *s, uint32_t cpu)
{
    uint32_t i;
    s->playhead = playhead, s->loop_len = loop_len, s->loop_pos = loop_pos, s->loop_nev = loop_nev;
    s->loop_cycles = loop_cycles, s->out_peak = out_peak, s->in_peak = in_peak, s->genes = eng_genes_peak();
    s->seq_step = seq_step, s->loop_note = loop_note, s->play_note = play_note, s->arp_at = arp_at;
    s->keys_pitch = keys_pitch;
    for (i = 0; i < NTRACK; i++) {
        uint32_t l = eng_len_now(i);
        s->trk_step[i] = trk_step[i];
        s->trk_pos[i] = ph_q15(trk_pos[i]);
        s->len_now[i] = (uint8_t)(l > 255u ? 255u : l);
    }
    for (i = 0; i < NLFO; i++)
        s->lfo_phase[i] = ph_q15(lfo_phase[i]);
    for (i = 0; i < NMENV; i++) {
        s->menv_now[i] = ph_q15(menv_now[i]);
        s->menv_stage[i] = menv_stage[i];
    }
    s->env_now = ph_q15(env_now), s->lfo_out = ph_q15(lfo_out), s->out_fade = ph_q15(out_fade);
    s->sounding = sounding, s->env_stage = env_stage, s->loop_st = loop_st, s->loop_wait = loop_wait;
    s->cpu = (uint8_t)(cpu > 255u ? 255u : cpu);
    s->version = PH_STATE_VERSION;
    out_peak = 0, in_peak = 0;           /* (the peaks since the last STATE: the FM-1's main loop zeroes them once a block
                                          * the same way; else the loudest moment ever stays on its meters) */
}

/* the FM-1, linked: the phone's engine's state into the variables the screen reads (its own engine idle). The
 * functions' values (eng_len_now, eng_genes_peak) stay in s for app.c to read */
static inline void ph_state_apply(const ph_state_t *s)
{
    uint32_t i;
    playhead = s->playhead, loop_len = s->loop_len, loop_pos = s->loop_pos, loop_nev = s->loop_nev;
    loop_cycles = s->loop_cycles, out_peak = s->out_peak, in_peak = s->in_peak;
    seq_step = s->seq_step, loop_note = s->loop_note, play_note = s->play_note, arp_at = s->arp_at;
    keys_pitch = s->keys_pitch;
    for (i = 0; i < NTRACK; i++) {
        trk_step[i] = s->trk_step[i];
        trk_pos[i] = ph_f(s->trk_pos[i]);
    }
    for (i = 0; i < NLFO; i++)
        lfo_phase[i] = ph_f(s->lfo_phase[i]);
    for (i = 0; i < NMENV; i++) {
        menv_now[i] = ph_f(s->menv_now[i]);
        menv_stage[i] = s->menv_stage[i];
    }
    env_now = ph_f(s->env_now), lfo_out = ph_f(s->lfo_out), out_fade = ph_f(s->out_fade);
    sounding = s->sounding, env_stage = s->env_stage, loop_st = s->loop_st, loop_wait = s->loop_wait;
}

/* MOD (57), sent with each STATE: the targets modulated now (mod_now not 0), a count, then each target (a byte) and
 * its value (x 16383: -2 .. 2, 16 bits little-endian). The FM-1 zeroes the rest. At most PH_MOD_MAX bytes */
#define PH_MOD_MAX (1u + 3u * NTGT)
static inline uint32_t ph_mod_fill(uint8_t *b)
{
    uint32_t i, n = 0;
    for (i = 0; i < NTGT; i++) {
        float f = mod_now[i] * 16383.0f;
        int32_t q = (int32_t)(f >= 32767.0f ? 32767.0f : f <= -32767.0f ? -32767.0f : f);
        if (!q)
            continue;
        b[1u + 3u * n] = (uint8_t)i;
        b[2u + 3u * n] = (uint8_t)(q & 0xFF);
        b[3u + 3u * n] = (uint8_t)((uint32_t)q >> 8 & 0xFFu);
        n++;
    }
    b[0] = (uint8_t)n;
    return 1u + 3u * n;
}
static inline int ph_mod_apply(const uint8_t *b, uint32_t m)   /* 0 = taken */
{
    uint32_t i, n;
    if (m < 1u || m != 1u + 3u * (n = b[0]) || n > NTGT)
        return -1;
    for (i = 0; i < n; i++)
        if (b[1u + 3u * i] >= NTGT)
            return -1;
    for (i = 0; i < NTGT; i++)
        mod_now[i] = 0.0f;
    for (i = 0; i < n; i++)
        mod_now[b[1u + 3u * i]] = (float)(int16_t)(b[2u + 3u * i] | b[3u + 3u * i] << 8) * (1.0f / 16383.0f);
    return 0;
}
