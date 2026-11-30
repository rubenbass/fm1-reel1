# REEL-1

A tape-reel sampler for the M-VAVE FM-1, after the idea of a microsound reel: audio from a phone or computer,
played into the FM-1 over USB, is recorded into a reel, cut into splices and played back as overlapping genes.
Built on [fm1-base](https://github.com/charlesvestal/fm1-base) (`base/`, a git submodule, with felucca-bsp inside).

![REEL-1](docs/card.png)

**Status: 4.1** (4.0 the first public release): four tracks that drift apart (TAPE or GRAIN pitch), a sequencer and a
note loop, COPY between tracks, ARP and chords, delay, reverb with freeze, a graphic EQ, LFOs and mod envelopes (each
on/off, a global DEPTH; also on sequence lengths and steps), macros, undo, and a full backup to the computer.
Unofficial firmware, free and without warranty: install it at your own risk (your FM-1 can always go back, see
Install).

## Install

1. Download `reel-4.1.fwsc` from this repository's
   [Releases](https://github.com/rubenbass/fm1-reel1/releases).
2. Install it as any FM-1 firmware package: with the updater you use for FM-1 firmwares (a web installer or
   M-Flasher), or from a computer with Python 3 and `mido` + `python-rtmidi`:
   `python3 base/tools/fm1_install.py reel-4.1.fwsc` (the FM-1 on USB). The update loader is inside the package; an
   install cut off finishes the next time.
3. To go back: install M-VAVE's own firmware (V15) or any other FM-1 firmware the same way.

Your reel and settings live in the FM-1's flash: another firmware may overwrite them, so take a backup first
(`tools/reel_backup.py`, below). Works on both flash chips the FM-1 has shipped with.

## Versions

Each kept as a tag and a package in `releases/` (install one with `base/tools/fm1_install.py releases/NAME.fwsc`):

| Version | Tag | Package | What it is |
|---|---|---|---|
| v1 | `v1` | `reel-1-v1.fwsc` | the first: record from USB, splices, genes |
| v2 | `v2-final` | `reel-1-v2.fwsc` | effects, envelopes, ARP, sequence, loop, the reel saved, the old panel |
| v3 | `v3` | `reel-1-v3.fwsc` | the panel made over, LFOs, mod envelopes, MACRO, the save log, the SAVE scene |
| 4.0 | `v4.0` | `reel-4.0.fwsc` (a GitHub release) | the first public release: four tracks, drift, TAPE / GRAIN, the full backup, and everything since v3 |
| 4.1 | `v4.1` | `reel-4.1.fwsc` (a GitHub release) | COPY (a track's steps, locks, settings to another or all, now or fading over 3 s); the TRACKS page as double helices; LFOs and mod envelopes on/off, the MOD page (DEPTH 0 .. 200 %, ALL MOD); new targets: each track's LENGTH, each step's splice |

## The full backup to the computer

`tools/reel_backup.py backup FILE.reel --wav DIR` takes everything from the FM-1 over USB-MIDI while it plays on: the
reel's audio, its splices, every setting, the four tracks' sequences, the note loop (a CRC-32 over it all), and writes
a WAV for each splice (at its own rate) and one of the whole reel. `tools/reel_backup.py restore FILE.reel` puts it
back: the FM-1 asks on its screen (EDIT yes, HOME no), takes it frame by frame, checks it whole, and only then puts it
in place and keeps it (as SAVE held); a cut or damaged transfer leaves the reel it had kept. `tools/test_backup.sh`
runs a backup and its restore, refusal and damage in the simulator.

## The source

This repository (`rubenbass/fm1-reel1`, MPL-2.0), its `base/` (`rubenbass/fm1-base`, branch `reel-usb-in`: fm1-base
with the APP_USB_IN hook) and that one's `bsp/` (`rubenbass/felucca-bsp`, branch `reel-sinc`: felucca-bsp with the
USB input's sinc resampler). The bsp change is also kept here as `patches/felucca-bsp-uac-sinc.patch` (one commit on
hugelton/felucca-bsp's main: `git am` it there). A fresh copy:
`git clone --recurse-submodules https://github.com/rubenbass/fm1-reel1`.

## Credits

Built on [fm1-base](https://github.com/charlesvestal/fm1-base) by Charles Vestal and felucca-bsp, from Felucca by Leo
Kuroshita (Hügelton Instruments). The wrestler in the SAVE scene is the 19-Zoll Stammtisch's mascot, used with their
permission. Made by Ruben Bass, with Claude (Anthropic) writing much of the code.

## Input

Connect an iPhone or a computer to the FM-1's USB-C port; the FM-1 shows up as an audio output (`REEL-1 FM-1`).
Whatever plays there comes into REEL-1 (`usb_audio_out = true`, `APP_USB_IN`), monitored at MON and recorded with
REC. Lightning iPhones need Apple's Lightning to USB 3 Camera Adapter; USB-C iPhones a USB-C data cable.

## The panel (v3)

One rule for each control:

- **The section buttons** (HOME, ENV, LFO, FX, GLO, ARP, SEQ, SEL) open their section at the page last used there;
  pressed again, they go back to HOME's page last used (HOME again: REEL).
- **PRESET** turns the pages within the section (the header shows which: 2/3).
- **SELECT** moves within the page: the splice (HOME's pages, ENVELOPE), the sequence's step (SEQUENCE, STEP,
  STEP ENV: past a track's last step on into the next track's first, track 1 .. 4, the header saying which), the route (an LFO's, a mod envelope's: K3 and K4), or, on MACRO, every value there is.
- **K1..K4** are the page's values.
- **ALGO** goes through the page's functions (shown on the screen); **EDIT** does the one shown. A delete, a revert,
  a reset or a clear asks first: EDIT again within 5 s. A page with one function: ALGO turned does it (once a turn;
  one that asks: ALGO turned again).
- **EDIT held + OCT- / OCT+**: undo / redo (six changes back: values, splices, steps, switches; a change is what moved
  until the controls rest; a recording, a delete, a clear, a revert or a restore starts the history again, the audio
  not being in it). EDIT alone does its function when let go. The values glide back (about half a second), as they
  do for EQ's FLAT and MACRO's REVERT; a choice (a shape, a target) changes at once.
- **The CPU**: at 75 % or more, shown in red at the screen's bottom for 2 s (its highest), on any page.
- **PLAY** plays / stops; **REC** records (RECORD's MODE and SOURCE); **SAVE** keeps the settings and the note loop
  (held a second: the reel too); **OCT- / OCT+** the keys' octave (-4 .. +4); **SEL** the MACRO section.

| Section | Page (PRESET) | K1 | K2 | K3 | K4 | SELECT | ALGO's functions (EDIT) |
|---|---|---|---|---|---|---|---|
| HOME | REEL | SPEED (-2x .. 2x, backwards below 0) | SIZE | SLIDE | MORPH | splice | KEYS (splices / pitch), CUT (at the play position), JOIN (to the splice before) |
| | SPLICE (zoomed on the splice; another chosen: out to the reel, back in) | START (64 samples a slow detent, heard from as it turns) | END | | CURSOR (where SOS starts; green) | splice | CUT, JOIN, DELETE (asks; the reel closes up, the time freed) |
| | RECORD (zoomed as SPLICE; the play position dim, the CURSOR green) | MODE (NEW splice; SOS: into the splice from the CURSOR, round and round; SOS>END: from the CURSOR to its end, then stop) | SOURCE (input, reverb, output) | SOS (the new sound's share; 100 %: replaces) | CURSOR (as SPLICE's) | splice | REVERT (asks; crossfades into the reel saved), CLEAR REEL (asks) |
| ENV | ENVELOPE (the splice's) | ATTACK | DECAY | SUSTAIN | RELEASE | splice | RESET (asks) |
| | STEP ENV (the sequence step's own) | ATTACK | DECAY | SUSTAIN | RELEASE | step | CLEAR STEP (asks) |
| | MOD ENV 1, 2 (AD, from each note or step) | ATTACK | DECAY | TARGET | DEPTH (-100 .. 100) | route 1 / 2 | ON/OFF (ALGO turned; its settings kept) |
| LFO | LFO 1 .. 4 | RATE (Hz, or synced a length: 8 bars .. 1/32) | SHAPE | TARGET | DEPTH (-100 .. 100) | route 1 / 2 | SYNC (free / BPM), RETRIG (from each note), ON/OFF (its settings kept) |
| FX | REVERB (the room drawn: deeper with SIZE, duller with DAMP, more echoes with MIX, grains in the air with MORPH, icy when frozen) | SIZE | DAMP | MIX | MORPH (added to every splice's own) | | FREEZE (the live sound over it), FREEZE ONLY |
| | DELAY (after the Mimeophone; the wrestler and Claude pulling the tape loop: as fast as the time is short, white when held) | ZONE / SKEW | RATE / COLOR | REPEATS / HALO | MIX / HOLD | the knobs: TIME or TONE (the row orange) | HOLD |
| | EQ (graphic, at the end of the chain; its curve drawn) | 63 / 1K / LOW | 125 / 2K / HIGH | 250 / 4K | 500 / 8K (each +-12 dB, 0.5 dB a step) | the bank: 63 .. 500, 1K .. 8K, or LOW + HIGH (each four bands moved together: for MACRO) | FLAT (asks; glides to 0) |
| GLO | GLOBAL (each modulation route: its target, its depth, its movement; the room left, the CPU, the battery) | PITCH (glides) | FINE | LEVEL | MON (the input heard) | | ALGO turned: TAIL (a new note: the sound before fades over 5 ms .. 5 s, or RING: it rings out, layered) |
| | MIXER (a fader each; turned fast, further) | TRACK 1 level | TRACK 2 | TRACK 3 | TRACK 4 | | |
| | PITCH (each track's: a reel or grains) | MODE (TRACKS: each its own; ALL TAPE; ALL GRAIN) | GRAIN (20 .. 320 ms) | REC RATE (the next recording's: 44.1, 22, 11 kHz) | KEYS TO (the tracks the keys' pitch moves: 1 .. 4, any of them) | | |
| | MOD (every modulation; its routes moving) | DEPTH (every route's depth x 0 .. 200 %, 100 % as set) | | | | | ALL MOD on/off (ALGO turned) |
| ARP | ARP | DIV | PATTERN (up, down, up-down, random, order, REC) | OCTAVES | GATE | | ARP on/off, REC NOTES (from the keys), CLEAR NOTES |
| | CHORD | CHORD | INVERT | SPREAD | | | |
| | SCALE (the ARP's notes) | SCALE | ROOT | | | | |
| SEQ | TRACKS (four playheads, each a double helix, reaching below the graph: a SEQ track a twist a step (its lobes count its steps; breathing in place), its base pairs in each lobe, the one playing lit, a rest empty; a HOLD track flowing, its base pairs its splice's waveform, PAN the side filled; the track chosen orange; at the right its drift, a symbol for its pitch's way (two tape reels: TAPE; a few grains: GRAIN) and its pitch) | MODE (SEQ: its sequence; HOLD: its first step's splice on and on, its own pitch) | DRIFT (-5.00 .. 5.00 %: SEQ its clock, HOLD its speed) | PITCH (TAPE: the speed with it; GRAIN: the time kept), or TUNE (-24 .. 24 semitones: ALGO's K3) | PAN | track 1 .. 4 (the one the SEQ pages edit) | TRACK on/off, SYNC ALL, NUDGE (a step on), K3: PITCH MODE / TUNE |
| | SEQUENCE (the track chosen's; in the reel's place a column a step: its splice, SPEED, PITCH, SIZE, envelope, its own bright) | SPLICE (of the step, or REST) | LENGTH | ADVANCE (END: the splice once; 1/16 .. 2 bars) | BPM | step | MODE (SEQ / HOLD), CLEAR STEP (asks), CLEAR TRACK (asks) |
| | STEP (the track's step's own, over its splice's) | SPEED | SIZE | PITCH | | step | CLEAR STEP (asks) |
| | LOOP (its notes drawn as recorded, a bar each; where it is) | SEND (notes, or the sequence's pitch) | SYNC (whole patterns) | TO (the tracks it plays on: 1 .. 4, any of them) | LOOP on/off | | REC LOOP (rec, end, dub), CLEAR LOOP (asks) |
| | COPY (FROM's track as a double helix, an arrow down, TO's below (ALL: the others named); FROM green, TO pink, what goes bright) | FROM (track 1 .. 4: at first the one the SEQ pages edit) | TO (track 1 .. 4, or ALL the others) | WHAT (STEPS: splices, LENGTH, ADVANCE; LOCKS: the steps' own ENV, SPEED, SIZE, PITCH; SETTINGS: MODE, DRIFT, PITCH, TUNE, LEVEL, PAN; or any of them together) | MODE (NOW; FADE 3S: the target out over 1.5 s, copied, in over 1.5 s) | | COPY (asks: ALGO again; undo takes it back) |

The loop on track 1 while its sequence plays (SEND NOTES or PITCH): the sequence's pitch, its splices its own. On tracks 2..4: their pitch. The LFOs' and the mod envelopes' targets now include EQ LOW and EQ HIGH (the four low bands, the four high, +-12 dB); PAN moves every track's. A value modulated shows where it is now in pink (moving) and where it was set in green (its figure, a marker under it).
| SEL | MACRO (one page: eight knobs in two rows, PRESET the row the knobs are on, orange) | the value put on K1 | on K2 | on K3 | on K4 | find one (values, then functions): a knob takes a value, one of the top four keys a function | CLEAR MACROS (asks; the row's), REVERT TO SAVED (every macro's value as last saved, gliding back: a splice's as the reel kept) |

MACRO's top four keys: a function put there (FREEZE, HOLD, ARP, REC LOOP...) is done from any page by its key, which
blinks slowly (lit while the function is on) and no longer plays.

The LFOs' and the mod envelopes' targets: SPEED, PITCH, SIZE, SLIDE, MORPH, LEVEL, PAN, the delay's TIME, REPEATS and
MIX, HALO, COLOR, the reverb's SIZE and MIX, the ARP's GATE, and the LFOs' own rates. On the LFO and envelope pages
the reel's place shows the wave (a dot where it is) or the envelope (a dot on the curve where it is now). Also each track's LENGTH (T1 LEN .. T4 LEN: up to +-8 steps from its own; the SEQUENCE page and the helices show the length as modulated, the steps past its own LENGTH with their splice in grey) and each step's splice (T1S1 .. T4S16: moved over the reel's splices, full depth all of them; a rest stays a rest), taken at the step's start. TARGET offers only the steps a track plays (within its LENGTH; a HOLD track: its first; track 1 held: none).

Phasing, after Reich: two tracks on the same steps, one with a little DRIFT (+0.50 % say), start together and slide
apart a step at a time (at +5.00 %, a step every 20; tests/tracks.txt measures it); two tracks HOLDing the same splice
at slightly different speeds phase as two tape machines do. PLAY starts every track that is on; the keys, the ARP and
the loop stay with track 1. MACRO can hold any track's MODE, DRIFT, LEVEL or PAN.

PITCH, TAPE or GRAIN: as a tape, a note up plays faster and shorter (a HOLD or END track's loop shortens and slides away
from the others); in GRAIN a track goes through its splice (SLIDE .. SIZE) at its speed alone and plays grains from where
it is at the pitch, so tracks at different pitches stay together (tests/grain.txt). A little grainier; about twice the
genes. Above 95 % CPU fewer genes play at once (the sound thins rather than crackles), back below 85 %: a track's new
gene still starts on time and its oldest fades out instead, so the tracks keep their time (tests/genecap.txt). RECORD's SOS
from the REVERB or the OUTPUT (the reel itself in them) is held near -6 dB peaks, so it no longer builds up to full
scale. HOME's SPLICE shows its splice zoomed (an eighth either side); ARP, CHORD and SCALE draw their notes.

Track 1 keeps the pitch of the key played last (a key, the ARP, the loop): every page's header shows it in pink
(+7 next to SPLICE), and track 1's TRACKS lane too. In TAPE that pitch is its speed as well, so a transposed track 1
runs away from tracks 2..4 (its key at its own pitch, C4 lit, brings it back; or GRAIN keeps it in time).

The keys: on HOME's pages the splices (up to 12 from C4 at their own pitch, lit; an octave up and down pitched,
glowing; the chosen one blinking; more than 12: a key each), or with KEYS the current splice's pitch; on SEQUENCE
the step's splice (then the next step); with REC NOTES the ARP's notes; with REC LOOP the loop's; elsewhere the
pitch (C4 as recorded, its key lit). A sequence's steps play as notes (each one's envelope, released before its
end). A minute untouched: the screensaver (a globe, a cloud a splice).

The reel: 120,000 samples: 2.7 s at 44.1 kHz, 5.4 s at 22 kHz, 10.9 s at 11 kHz (each splice keeps its rate, with
half-band filters on the way in and out).

SAVE held a second keeps the reel, its splices, each splice's settings and the global settings in flash (the data
area, 0x97000..0xD2xxx, below the panel's calibration; an update leaves it alone), and the FM-1 loads them at power
on. The sound fades out over a second, stops while it saves (a few seconds for a full reel; the
screen counts up), then fades back in over a second; PLAY keeps running, a recording stops. The header goes in last:
a save cut short by the power leaves no reel to load rather than half of one. A short SAVE keeps the settings and the note loop (LOOP page) alone, with no gap in the sound: they go into a log in
the data area (0xD3000..0xDAFFF), written one record after another (page programs, a fraction of a millisecond each);
the log is erased (the sound stops ~50 ms a sector) only when it is full, else at a start with it half full; the loop
comes back at power on, still (LOOP on plays it). A sequence's steps play as notes: each one's envelope from its
start, released before its end.

After SAVE, a little scene in the reel's place for 1.8 s (`docs/img/save-scene.png`): the 19-Zoll Stammtisch's
wrestler cranks the FM-1's big knob while Claude, an orange spark, brings it a floppy; the screen fills, SAVED.

A minute untouched, the screensaver: a globe turning, a cloud for each splice (its latitude by its place on the
reel and SLIDE, its drift by its SPEED, backwards the other way; its puffs by its length, SIZE and MORPH, their shapes
by its waveform; the splice playing white, swelling with the output). A button or a knob wakes the screen and does
nothing else; the keys wake it and play.

## The platform change

`base/` carries one addition to fm1-base: the `APP_USB_IN` hook (`include/plat.h`, `device/main_fm1.c`,
`device/uac_mix.h`): an app that defines it gets the computer's audio in `app_usb_in()` just before each render,
and the platform mixes none of it in. And in felucca-bsp (`base/bsp`): `uac_play` reads the USB audio ring through a
16-tap windowed sinc (`chip/uac_out_fir.h`, `tools/gen_uac_out_fir.py`) instead of linear interpolation, which, at the
FM-1's 44,117.6 Hz I2S clock, left errors of -27 dB at 5 kHz and -15 dB at 10 kHz (now -91 and -88 dB). The host simulator plays a WAV file or a tone into it (`usbplay FILE.wav`,
`usbplay tone HZ`, `usbplay stop`). These changes live in the submodule's working tree: commit them to your own
fork of fm1-base (and point `.gitmodules` at it) to keep them.

## Build

For the FM-1, everything runs in one linux/amd64 container (`tools/Dockerfile`: the JieLi toolchain natively,
Pillow with libraqm for the fonts). The Mac needs a container runtime (OrbStack or Docker Desktop), plus, once:

```
base/tools/get_toolchain.sh                    # the JieLi Linux toolchain, in ~/.jieli
git clone --depth 1 --branch AC79NN_SDK_V1.2.1_2023-12-13 \
    https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git ~/fw-AC79_AIoT_SDK
```

```
tools/docker-build.sh # app/build/reel.fwsc, for the FM-1 (a dev build: identity FM-1_71900)
tools/docker-build.sh --release 4.1   # a release: app/build/reel-4.1.fwsc, identity FM-1_719040100
./build.sh --host     # the simulator (Python 3 with Pillow): app/build/host/reel_host
app/build/host/reel_host app/tests/basic.txt app/build/host
app/build/host/reel_host app/tests/file.txt app/build/host
app/build/host/reel_host app/tests/quality.txt app/build/host
```

## Later

- **48 kHz from the phone.** The FM-1's USB input takes 44.1 kHz only: set the app to 44.1 kHz (an app sending
  48 kHz sounded metallic). To offer 48 kHz too, for apps that cannot change their rate: a second rate in the output
  stream's format descriptor (`base/bsp/chip/usb.c`, `D_ASO`), SET_CUR for endpoint 0x04, `uac_play` stepping at
  48000 / 44117.6 through a second, lower-cut sinc table (`tools/gen_uac_out_fir.py`). The CPU per output frame
  stays as now.
