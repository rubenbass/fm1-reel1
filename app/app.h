/* SPDX-License-Identifier: MPL-2.0 */
/* REEL-1: a tape-reel sampler for the M-VAVE FM-1 on fm1-base. Audio from a phone or computer over USB (the FM-1 as
 * its USB audio output, APP_USB_IN) is recorded into a reel, cut into splices and played back as genes; each splice
 * keeps its own settings; an envelope, an LFO, a delay after the Mimeophone, a reverb, an arpeggiator and a sequence
 * of splices (organize). This header is the app's half of the contract with the platform (base/device/unity.c,
 * base/host/plat_host.c); the sound is engine.h's. */
#pragma once
#include <stdint.h>
#include "plat.h"
#include "engine.h"

#define APP_NAME "REEL-1"
#define APP_SPLASH_RGB RGB(232, 72, 64)
#define APP_BLOCK 256u                   /* frames per audio block: 5.8 ms at 44.1 kHz */
#define APP_CANVAS_PX (240u * 72u)       /* the screen drawn in bands of 72 rows: the pool is for the reel */
#define APP_USB_IN                       /* the computer's audio comes to the app (app_usb_in), not the speaker */
#define APP_SYSEX                        /* the full backup to the computer and back (app.c BACKUP; tools/reel_backup.py) */

/* the store: the settings and the panel calibration (the platform's), and their flash offsets. The reel (SAVE held)
 * has the data area below the panel's: 0x97000 its header, 0x98000.. its samples (app.c REEL_FL) */
enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_LOOP, OBJ_NOBJ };
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u}   /* (each a pair of sectors; the loop's: 0xDE000, 0xDF000) */

/* the contract: the platform calls these */
void app_init(void);                     /* boot: the saved settings (or defaults) */
void app_usb_in(const int32_t *lr, uint32_t n);   /* audio interrupt, before app_render: the computer's audio, or 0 */
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);   /* audio interrupt: n stereo frames, 24-bit */
void app_panic(void);                    /* silence now (before an update rewrites the flash) */
void app_ui_init(void);                  /* the first screen, after the splash */
void app_frame(void);                    /* the UI: input and a redraw, about 60 times a second */
void app_input_only(void);               /* between frames: input only */
void app_say(const char *a, const char *b);   /* a short message on the screen and to a screen reader */
int app_sysex(const uint8_t *p, uint32_t n);  /* a SysEx frame from the computer (between F0 and F7): 1 = the app's */

/* the host simulator's checks (host/plat_host.c "expect") */
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
#define APP_HOST_REBOOT                  /* a simulated reboot: the reel forgotten, as RAM is (then app_init loads it) */
void app_host_reboot(void);
