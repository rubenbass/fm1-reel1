# Phone mode (branch `phone-mode`, from 4.1)

The idea: a phone connected and its companion app running, REEL-1's sound runs on the phone with a reel of minutes;
the FM-1 stays the instrument (its keys, knobs, screen). Standalone, REEL-1 is as it is. The plan, from the handoff
(2026-11-30): 1. the engine in a browser (this folder, done as a test), 2. the protocol as a doc, 3. the firmware side,
4. the companion app.

## Step 1: the engine as WebAssembly

`app/dsp/engine.c` builds unchanged for the browser. The only change outside this folder: `app/engine.h` lets a
build set `REEL_N` (the FM-1's stays 120000).

```
docker build --platform linux/amd64 -t reel1-wasm phone   # once: clang + wasm-ld (Debian's), ~200 MB
phone/build.sh [minutes]                                  # phone/poc/engine.wasm (42 KB; the reel: 3 min default)
node phone/poc/bench.mjs                                  # its speed outside a browser
phone/bundle.sh                                           # phone/poc/build/phone.html: the page as one file (to publish)
```

- `phone/wasm/eng_wasm.c`: the glue. Settings as app.c's defaults, the reel and its splices from the page, a few
  values (`set`), keys, a block of 128 frames (`render`). No C library: engine.c uses none.
- `phone/poc/index.html` + `worklet.js`: a test page. The engine in an AudioWorklet at 44.1 kHz, a 3-minute sample
  reel (or a file loaded), PLAY, keys, SPEED / SIZE / SLIDE / MORPH, 4 tracks drifting, GRAIN, reverb, delay, and a
  CPU measurement (10 s of the heaviest setting rendered as fast as it goes).
- The published page is `phone/bundle.sh`'s single file (the engine as base64, the worklet from a Blob): on a phone
  the artifact host refused the page's own `engine.wasm` (403). Its file picker takes any file (`accept="audio/*"`
  greyed out WAV files on the phone).
- iPhone: up to page 6, the engine ran (genes, CPU) with no sound, the silent switch off. Page 7 sounds (2026-11-30):
  `navigator.audioSession.type = 'playback'` and a silent looped `<audio>` element started on the same tap as the
  AudioContext, a resume on PLAY. The companion app needs the same. Status on the page: audio state, output peak, Beep.
  A WAV is read by the page from the file in slices (the header, then only the 3 minutes the reel takes; PCM 8..32 bit,
  float, any rate, to 44.1 kHz): decoded whole, a long file made Safari reload the tab (out of memory). Other files
  the browser decodes whole.

Measured on the Mac (Node, 2026-11-30): 3.7 ms per second of sound with one track, 7.6-8.2 ms with 4 tracks in
GRAIN with reverb and delay: under 1 % of one core. On the author's phone (the published page, 2026-11-30): running,
44.1 kHz out, 3 ms latency, 7 genes; Measure CPU 17.7 ms per second of sound (4 tracks, GRAIN, reverb, delay) = 1.8 %
of one core, about 2.3x the Mac.

## The handoff's questions, answered from the code (2026-11-30)

- **What the FM-1 sends the computer (`usb_audio_in`)**: what the app renders, taken before the computer's own
  playback is mixed in (`base/include/plat.h`, `plat_usb_play_gain`: "recording the FM-1 never records the computer's
  own playback"). So the app chooses: in a record pass it can render the USB input alone (from `app_usb_in`) and the
  phone gets the other app's sound without its own. Extra channels (`usb_audio_channels`, 3..10) could carry the
  input beside the output.
- **FM-1 specific code in engine.c**: none but the `POOL` section attribute (off with `PLAT_HOST`) and `fastmath.h`
  (plain C). No `plat_*` calls, no intrinsics; the block size is the caller's (`eng_render(lr, n, ..)`).
- **A long reel's precision**: a gene's place is a float counted from its splice's start, so it is the splice's
  length that matters, not the reel's. Splices over about 2 M samples (45 s) would lose the interpolation's
  fraction (float's 24 bits). For phone mode: positions as double, or an integer part and a fraction.
- **The engine.h boundary**: `G` (glob_t), `splice[32]`, `nsplice`, `cur` are state (send the bytes that changed).
  Events, not state: `note_seq` (bumped), `loop_cmd`, `trk_sync`, `trk_nudge` (the engine clears them), `held` with
  `held_order` (the order matters for ARP ORDER), `latched`, `recording`, `scrub_*`.
- **What the screen reads from `reel[]` directly** (app.c): the waveform views and the screensaver (peaks per
  column, ~3710, ~4260), the reel's checks (~5173). In phone mode: an overview (a peak per column) from the phone.
  Also the reel's own edits in app.c: delete a splice (~1341 moves the reel), save / load / restore (~1157, ~1200),
  clear (~4963). These have to become requests to the phone in phone mode.
- **SysEx**: the backup streams while the FM-1 draws, `plat_sysex_room() >= 360` a chunk (app.c ~1898). The
  throughput both ways is still to measure.

## Next

The page runs and sounds on an iPhone (the sample reel and a WAV loaded) with room to spare.

## The output (page 9, 2026-11-30)

- Bluetooth crackled, the phone's speaker not: the page forced 44.1 kHz and left the conversion to the browser
  (Bluetooth runs 48 kHz, 16 kHz with a mic open). Now the AudioContext runs at the device's rate and the worklet
  converts the engine's 44.1 kHz itself (4-point Hermite; in Node against an ideal sine at 48 / 44.1 / 16 kHz: error
  under 0.0001). Not yet heard on a Bluetooth speaker.
- An Output section: the buffer (low latency, or Bluetooth: `latencyHint` "playback"; a change restarts the sound with
  its state kept, as a preset), and the output device where the browser can choose one (`setSinkId`: Chrome on a
  computer or Android; the FM-1 is "REEL-1 FM-1"). Safari on iPhone can't: iOS chooses (the FM-1 on USB takes the
  output, heard at its MON; Bluetooth from Control Center). The companion app: AVRoutePickerView.

## Presets (2026-11-30, the author: "for the final version as well")

A preset is everything: the settings (`glob_t`), the splice table, the note loop and the reel's samples, in the full
backup's own format (`RLBK`, version 1, a CRC-32 at the end: `tools/reel_backup.py`). So one file type for the test
page, the final app, and the FM-1's backups:
- the page saves a preset as `NAME-YYYYMMDD-HHMM.zip` holding `NAME-….reel` (the artifact's downloads take no `.reel`;
  stored, not compressed), and loads a `.zip` or a `.reel` with the same control as a WAV.
- an FM-1 backup loads on the page (tested: `backups/2026-11-29_0352-before-v15.reel`, 6 splices, its values on the
  knobs; saved again, settings, splices and samples byte for byte the same). `tools/reel_backup.py info` reads a
  page-made one.
- a page-made preset carries `SET_MAGIC`; restoring one on an FM-1 is not tried yet, and one longer than the FM-1's
  reel (2.7 s) it refuses.
- the page's SPEED / SIZE / SLIDE / MORPH knobs set every splice at once (as before): after a preset they show the
  current splice's, and moved they overwrite every splice's.
- the glue (`phone/wasm/eng_wasm.c`): `g_ptr`, `sp_ptr`, `loop_out`, `load_done`, `get`; the worklet's `save` / `load`.
- 3 minutes: 15.9 MB, saved in 57 ms on the Mac.

## To test later (the author, 2026-11-30)

- **High priority (the author, 2026-12-02): the iPhone's own mic together with the FM-1 as the output.** In MIDIWeb
  Browser the mic works now (play-and-record, after the app asked for the microphone), but with the iPhone mic chosen
  iOS sends the sound to the iPhone's speaker, not the FM-1 (with the mic off, the FM-1 again; the FM-1 as the input:
  the FM-1 as the output, no mic). Likely iOS pairing input and output of one route: the FM-1 offers both, so the
  iPhone mic means the iPhone's route (an Apple developer forum report says the same; not proven). The idea: the FM-1
  as a USB audio *output only* (as plain USB headphones), so iOS keeps its own mic and the FM-1 as the output. Not a
  setting: felucca-bsp's USB code (`base/bsp/chip/usb.c`) builds the output only with the input (`usb_audio_in =
  false` drops both: branch `test-no-usb-in`, not installed). Needs the descriptors changed there (repository
  felucca-bsp, branch reel-sinc), then tried on the Mac and the iPhone; the Mac can't record the FM-1 over USB then
  (maybe a setting, applied at a restart).

- page 9 on a Bluetooth speaker: the crackle gone? Which buffer setting it needs.
- the output through the FM-1 (plugged in over USB, MON up), and the presets' save and load on the iPhone.

## Step 2: the protocol

A draft in `PROTOCOL.md`: the backup's SysEx framing, HELLO / WELCOME and a PING every 500 ms (2 s silent: standalone),
the settings by 32-byte blocks whose sums changed, events in order, the engine's state ~30 a second, the reel's
layout and a 240-peak overview from the phone. The sound comes out through the FM-1 (the phone plays into its USB
audio; the author's choice). REC records the phone's mic (IN), or the engine's reverb or output. Open: whether settings changed while linked are
kept. Then step 3, the firmware side.

## Step 3: the firmware (done 2026-11-30) and the page linked (page 10)

The FM-1's side, 3a to 3f (`PROTOCOL.md`, "In the firmware"), installed and measured: it takes the phone's frames
without loss up to ~37 KB/s.

Page 10 links to the FM-1 itself over Web MIDI (Chrome or Edge on a computer or Android; not Safari, so not an
iPhone): FM-1 link, Link to FM-1. It says HELLO, takes the FM-1's settings and events into the engine, answers its
ASKs (the close view, DELETE, CLEAR, SAVE kept in the page's memory, REVERT), and sends STATE and MOD ~30 a second,
LAYOUT and VIEW as the reel changes, the note loop as it changes. Choose the FM-1 as the Output device to hear the
sound through it.

To run it on the Mac (Web MIDI needs a page of its own, not inside claude.ai):

    python3 phone/serve.py          # then http://localhost:8765 in Chrome (it says no-store: a reload is the page now)

Checked on the FM-1 (2026-11-30), the page's own code with its MIDI port relayed to the FM-1 through a test bridge
(the browser pane here has no Web MIDI): linked (WELCOME, the phone's table taken: LAYOUT TAKEN), the settings in (326
SETs), the events, the FM-1's PINGs steady; SPLICE opened from `fm1_remote.py`: its ASK for the close view answered;
unlinked: the FM-1's own reel back. Not yet heard: the sound through the FM-1 (the output device), the reel's edits
from the FM-1's buttons, REC from the mic.

Page 11: Show the devices' names (Chrome lists the outputs only once the page may use the microphone); linked, the
output goes to the FM-1 by itself when it's listed. Page 12: the phone's engine zeroes its peaks after each STATE (the
FM-1's OUT meter stayed at the loudest moment ever). Page 13: Input, the mic (or another input) as the engine's input,
as the FM-1's USB input is to it (16 bits << 8, at 44.1 kHz: the worklet converts from the device's rate): REC with
SOURCE IN records it, MON plays it, the FM-1's IN meter shows it. No echo cancelling, noise suppression or gain
riding. Page 14: both rate converters (the engine's 44.1 kHz to the device's rate, the mic's back) a windowed sinc
(32 taps, Kaiser 9, 512 phases), measured in node through the worklet itself: the mic's linear steps left mirror
tones at -20 dB for a 12 kHz tone (the author heard the recording as aliased), the output's Hermite at -22 dB; now
below -95 dB (an 11 kHz tone through 48 kHz), at 44.1 kHz the samples pass as they are; the mic waits for a 256-frame
lead (it had one 4-sample gap). Page 15 (the author: both sides' controls should work, and stay in step): one set of
settings, both sides turning it; linking asks whose to start from; the page's sliders follow the FM-1's knobs and the
FM-1 takes the page's (`PROTOCOL.md`, SETTINGS); PLAY on the page is the FM-1's PLAY (`59`, firmware after 3f); the
splice chosen on the page is the FM-1's (SETTINGS region 2, the same firmware). A preset saved while linked holds the
whole setup (settings, splices, loop, reel), and loaded while linked it goes to the FM-1 as well.

Page 18 (2026-12-01): the waveform is the engine's reel as it is (the worklet sends its peaks, length, splices and
the current splice 4 a second), so what a linked FM-1 records, cuts, deletes or clears shows on the page too; a preset
saved on the page takes the engine's samples (it took the page's own copy: a recording made from the FM-1 was missing).
Test reel: the generated sample reel again, any time (linked, the FM-1 takes its 8 splices).

Page 19: "This page's (to the FM-1)" seemed not to work (the author): it did send the page's settings, but the
confirmation was overwritten within 100 ms, and a link dropped and made again asked again. Now the answer holds for
the page's session (linked again: the same, said in the status line), and the status line keeps saying which side's
settings were taken. (Tested with a stand-in FM-1 in the page: with and without its PINGs.)

Page 20 (2026-12-01): the author saw the page's MORPH jump between 22 and 27 while turning it on the FM-1, and
values follow only once PLAY was on. Recorded on the FM-1 (the Mac as a phone): it sends each step of a knob at once,
in order, PLAY or not. Recorded through the page (its own code, its MIDI bridged): with PLAY on, the page's cur flipped
between splice 6 and 2 (and the MORPH shown with it), and the page sent cur back each time. cur is a setting the engine
moves too (a sequence's step, the loop's notes); the FM-1 sent the page's cur back as SET a moment late, the page put
it into the engine again, and the two fought. Now a cur from the FM-1 that the page sent in the last 1.5 s is noted,
not put back into the engine; a splice chosen on the FM-1 still goes in. Checked on the FM-1: 6 s of PLAY, cur steady,
nothing sent back but the link's first.

Page 21: the page's splice sliders show and edit the splice the FM-1 shows (its SELECT scrolls whose settings the
knobs edit, never what plays), and the page's Splice slider scrolls it, as SELECT (the FM-1's firmware sends the
splice shown with cur and nsplice, and takes it from the page).

Page 22: the FM-1 stayed linked after Unlink in Chrome (and the installer got no answer) until the tab was closed:
Web MIDI has no flow control, so frames the page made faster than Chrome sent them waited in Chrome and kept going
after Unlink (the page's own code sends nothing then: checked). The page sends fewer: MOD only when it changes, a
PING only when nothing else went for 400 ms (63 frames a second to 32); and it times PLAY's answer from the FM-1 (the
status line: the link's delay). `phone/serve.py` serves the page with no-store (the plain server let the browser show
page 21 after page 22 was written).

Page 23: the FM-1 stuck linked after Unlink, found by measuring in Chrome itself (Claude in Chrome, a tab of its
own): the link's answers came in 2 to 57 ms over a minute (no queue in Chrome, so page 22's guess was wrong), but a
WELCOME arriving after Unlink (an answer to a HELLO still on its way) linked the page again, unseen: the status said
Not linked while the page sent STATE and MOD 30 a second and the FM-1 stayed linked. Now a WELCOME is taken only while
the page wants the link; one after Unlink gets a BYE, and nothing linked is sent or taken after Unlink. Checked in
Chrome: linked, Unlink with a HELLO on its way, then no frame from the page.

Page 27 and the firmware (2026-12-02, the author: a link broken suddenly shouldn't clip hard; the page didn't find
the FM-1 again after it was switched off): the FM-1 fades the phone's sound in and out over 10 ms (out from its last
sample, held) when its stream stops or the link ends, over its own engine coming back (`tools/test_phone.sh`: the
largest jump between two samples in `phone_fade.txt`'s recording, at most a quarter of the peak; 9 % measured, a 440 Hz
sine's own). The page follows the FM-1's MIDI ports: gone, it says so and waits; back, HELLO on the new ones.

## Step 4: on the iPhone, first through a Web MIDI browser (2026-11-30)

The author: accessibility, convenience and cross-platform reach come first. So the page is the product's first form
(Chrome or Edge on a computer or Android), and on the iPhone the first try is a browser app that adds Web MIDI, before
any companion app of our own: **MIDIWeb Browser** by 5of12 (App Store id 6757226617; iOS 17.6+, free). Its release
notes name "Improved SysEx reliability with synth editors such as the M-VAVE FM-1", audio input for Web Audio, and pages
that keep playing in the background (2.5.0). (The older Web MIDI Browser by Takashi Mizuhiki is Safari with 2015 Web
MIDI shims, last updated 2021: not it.)

To find out on the phone: does the published page (an https page inside claude.ai's frame) get Web MIDI there, or does
it need an https address of its own; the mic; the sound to the FM-1 over USB; latency. A native app only for what this
can't do.

On the iPhone (2026-12-01, MIDIWeb Browser, the published page inside claude.ai's frame): Web MIDI reaches the page,
it links (the FM-1 shows PHONE), the settings sync once "whose settings?" is answered (page 24 scrolls to it). The
microphone doesn't: iOS refuses capture ("AudioSession category is not compatible with audio capture"), and the page
can't change the audio session there (navigator.audioSession reads "auto" before and after: MIDIWeb Browser holds the
session itself, in a playback category). A mic on the iPhone needs MIDIWeb Browser to allow it, or our own app.

The page, public (2026-12-01, the author: for apps that open a page without a claude.ai login): `phone/pages.sh` puts
the bundled page on the public repository's `gh-pages` branch (only the page; main and the releases untouched), served
at https://rubenbass.github.io/fm1-reel1/ once GitHub's Settings > Pages has `gh-pages` as its source. Run it after
`phone/bundle.sh` for each new page. (Takashi Mizuhiki's Web MIDI Browser and an app called Party Discovery both crashed
on the iPhone before the page could be tried.)
