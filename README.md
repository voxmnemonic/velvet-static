# Velvet Static

Industrial FM drum firmware for the M-VAVE FM-1, built on M-VAVE's official
open SDK (fm1_open V14). Eight overdriven FM drum tracks, a polymetric step
sequencer, chorus / ping-pong delay / gated reverb, and an original
velvet-and-static screen look drawn from scratch: no stock firmware
graphics, fonts or layouts are reused.

## Status: read before flashing

| Part | State |
|---|---|
| Engine, sequencer, FX | Done. Host-tested: renders clean, no NaNs or clipping, ASan/UBSan clean |
| Screen UI and panel logic | Done. Host-tested; every page rendered and inspected |
| Browser preview | Done. Same C sources compiled to WebAssembly (`tools/build_web.sh`) |
| Flash save/load | Done. A/B slots with CRC and commit-last; power-cut and corruption tests pass. Saves from before the BASS page still load (bass flat) |
| FM-1 device glue | Written against fm1_open V14 and type-checked against the SDK headers. **Not yet compiled with JieLi's toolchain or run on hardware.** |

Not built for the device yet: the FM-1 compiler (JieLi 2.5.3) wasn't available
where this was written. Expect a round of fixes the first time it meets the
real compiler and hardware.

Keep a way back before flashing anything. Download M-VAVE's stock firmware
(V16 from m-vave.com/download; V15 is on the Internet Archive). The M-VAVE
workbench (open.m-vave.com/fm1-workbench) can restore original V15.

## Sound

Eight tracks, one voice each, all FM: a carrier, one modulator with
self-feedback, a pitch sweep, a filtered noise layer and a click transient,
then per-track dirt.

| Track | Default sound | Default length |
|---|---|---|
| KICK | 46 Hz swept body, soft-clipped hard | 16 |
| SNAR | 1.41-ratio FM + bright noise, fuzz, gated reverb | 16 |
| BASS | FM bass: 1:1 FM with feedback and a sub, resonant low-pass, ducked under the kick; plays step notes | 16 |
| HATC / HATO | 11.3-ratio metal + noise, rasp; choke group 1 | 16 |
| TOM | swept tom, hard-clipped, into delay | 34 |
| PLCK | glass pluck: 3:1 FM with a fast index decay, chorus, delay and reverb; plays step notes | 12 |
| STMP | noise stomp, rectified, crushed, big reverb | 32 |

Pattern 1 is an EBM drive (four-on-the-floor booming kick, noise-layered snare, offbeat hats, a rolling F-minor bass between the kicks, a 12-step pluck arp drifting against the bar), pattern 2 a tribal blowout (syncopated kick against pounding tom rolls), pattern 3 a half-time boom. Tempo 124.

Per-track pages (ENV button cycles them, or the PAGE encoder):

- BODY: TUNE (in semitones, E0–E7, shown as a note), DECAY, P.AMT (pitch sweep, octaves), P.DEC
- SHAPE: HOLD (full level for up to 2 s before the decay, for long sustained kicks), SUB (sine an octave down), SNAP (sharper pitch drop), RES (resonance on the TONE filter)
- FM: RATIO (16 ratios incl. inharmonic), INDEX, FM.DEC, FDBK
- NOISE: NOISE, NZ.TYPE (WHITE, METAL six-square bank, RING-modulated), NZ.DEC, NZ.TONE (dark ↔ bright)
- HIT: CLICK (noise tick), PUNCH (post-dirt transient lift), ACCENT, VARY (per-hit pitch and level wobble)
- DIRT: DRIVE, TYPE, SHAPE, BIAS (asymmetry, with the DC offset cancelled). The screen draws the live transfer curve.
- GRIT: BITS (16 → 2), RATE (sample-rate reduction), TONE, MIX (wet/dry for the whole dirt stage)
- SEND: CHORUS, DELAY, REVERB, DUCK (sidechain from the kick). A track only reaches the FX when it is routed (LFO tap, SENDS page; by default SNAR, TOM, PLCK and STMP are). These are send levels into the three shared effects on the FX pages, linear: half way sends half the signal (-6 dB). The FX pages set each effect's character and its RETURN level.
- OUT: LEVEL, PAN, CHOKE (groups 1–3), GATE (hard cut after 10–610 ms)

What SHAPE does for each distortion type:

| TYPE | SHAPE moves from → to |
|---|---|
| SOFT | rounded saturation → brick-wall knee |
| HARD | plain clip → crossover dead zone (gated, sputtering) |
| FOLD | one fold → four times the folds |
| RECT | half-wave → full-wave rectifier (octave-up grit) |
| FUZZ | asymmetric fuzz → velcro sputter gate |
| RASP | square-root expander → fourth root (harsher) |

FX pages (FX button):

- CHORUS: RATE, DEPTH, WIDTH, RETURN
- DELAY: TIME (tempo-synced 1/32 to 1/2, dotted and triplet), FDBK (can run away into its saturator), TONE, DIRT
- REVERB: SIZE, DAMP, GATE (off by default; turn it up for a 20–420 ms gated reverb), RETURN
- M.DIRT: DRIVE, TYPE, SHAPE, BIAS (the same six shapers on the master bus, curve drawn live)
- OUTPUT: BITS, TONE, MIX, OUT

## Screens

- Boot: the curtains part, the title catches and burns away, and embers settle. Any key skips it.
- HOME: the Magic Maker's room, full screen and audio-reactive (he stays silent in here). Floor flames rise with the kick, the Magic Maker's eyes flare and the picture shakes on big hits. Blue birds cross the room, flapping harder with the hats. While the pattern plays, every 22 seconds a man hauls himself out of the well, recites the next verse of his song (seven verses, in turn), and sinks back down; stop and he sinks out of sight; kicks jolt him upward. HOME or SEQ goes back to the grid.
- BASS (tap SCL): a low-end boost per track, flat to about +12 dB below 120 Hz. K1–K4 move four tracks at a time, the bank of the selected track (pick the other four with a track key). Tap SCL again for the grid.
- MIXER (tap ARP): a level fader and live meter per track, K1–K4 as on BASS.
- Sequencer (SEQ): the grid on top. Below it sits the Magic Maker, an original hooded figure who weeps blue light and whose eyes flare with the kick and who types out cryptic one-liners while the pattern runs.
- Easter eggs (spoilers):
  - Hold all three performance keys to find the seam.
  - Pattern 13 is not the one; the Magic Maker turns away.
  - Set the tempo to 66 and the room changes.
  - Leave it stopped for two minutes and the Magic Maker sleeps.
  - A moth crosses the panel now and then.
  - SAVE gets a reply.

## Song mode

GLO, then GLO again, opens SONG: a list of up to 64 entries, each a pattern and how many 16-step bars it plays (1–64).

- K1 picks the entry, K2 its pattern, K3 its bars, K4 whether the song loops or stops at the end.
- White keys: 1 ADD (a copy of the entry, after it; on an empty song, the current pattern), 2 DELETE, 3 SONG MODE on/off, 4 START HERE (PLAY starts the song from this entry).
- With song mode on, PLAY starts the song and it moves to the next entry on the bar line. The grid shows SONG entry.bar beside the pattern number. The page shows the total bars and running time at the current tempo.
- The song is saved with the project (v8; older saves load with an empty song). New projects start with a four-entry demo song, switched off.

## Sequencer

- 16 patterns × 8 tracks × up to 64 steps. Each track has its own length (1–64), so tracks drift against each other.
- Step flags: on, accent, ratchet 1–4, and a note (any track plays it; BASS and PLCK are built for it). A notch in the grid cell shows the note's height.
- Swing 50–75 %. Tempo 40–250 BPM.
- Pattern changes queue to the next bar while running.
- Live record: REC turns black keys into drum pads that record, quantized to the nearest step.

## Panel map

White keys are the 16 steps of the current page; OCT-/OCT+ page through 1–64.

| Control | Action |
|---|---|
| Black keys 1–8 | Select track (in LIVE mode: play and record) |
| Black keys 9–11 (hold) | FILL (ratchet all hits) · STUTTER (loop the step) · BLAST (slam all drive) |
| PLAY | Start / stop (stop fades everything out in ~0.1 s, effect tails included; stop again = panic) |
| REC | LIVE mode on/off |
| SEQ / ENV / FX / GLO | Grid / sound pages / FX pages / global |
| LFO tap | SENDS page: FX routing. Keys 1–8 switch each track's sends on or off; K1–K3 set the selected track's chorus, delay and reverb sends; K4 picks the track. Turning a send up on an unrouted track routes it |
| LFO (hold alone) | POSSESSION: a 1/16 beat repeat of the last step with hits, with slight glitches (dropouts, 1/32 rolls, semitone slips). The pattern keeps time underneath, so letting go drops back in on the beat |
| LFO + step | Accent |
| Hold a step + K4 (grid) | Set that step's note: 16 degrees of a minor scale above the track's TUNE. A step released without an edit turns off as before |
| Hold a step + K1–K3 (grid) | Parameter locks: DRIVE, TYPE, DECAY for that one step |
| Hold a step + K1–K4 (sound page) | Parameter locks: that page's four values for that one step. Steps with locks get a blue mark; 16 locks per pattern; ratchets keep the step's locks |
| EDIT + step | Clear that step's locks |
| ARP + step | Cycle ratchet 1→4 |
| SCL + step | Set track length to that step |
| SCL tap / ARP tap | BASS page / MIXER page (a tap is a press under half a second with no step key) |
| HOME + step | Select pattern 1–16 |
| EDIT + black key | Mute track |
| EDIT + OCT- / OCT+ | Clear track / copy pattern to next slot |
| SAVE | Save kit + all patterns to Flash |
| Encoder 0 / 1 / 6 | Track / tempo / page |
| Encoders 2–5 | The four values on screen (on SEQ: drive, type, decay, tune of the selected track) |
| Volume knob | Master OUT |
| MIDI in | Notes 36–43 on any channel play tracks 1–8; Start/Stop/MMC drive the transport |

Encoder numbering follows the stock firmware's (0 = main, 2–5 = the four
value encoders, 6 = the extra one). Confirm on hardware which physical knob
each is.

## Layout

```
engine/     vs_engine.[ch]   DSP, sequencer, FX, state (portable C, no libm)
ui/         vs_ui.[ch]       panel logic and screens
            vs_gfx.[ch]      240x240 palette framebuffer, font, CRT scanlines
firmware/   screen.c         FM-1 glue: replaces fm1_open app/screen.c
host/                        tests: demo render, per-drum analysis, screens, flash
web/                         WebAssembly bindings + preview page
tools/      assemble_firmware.sh  fm1_open (pinned) + these sources + patches
            run_tests.sh          all host checks
            build_web.sh          browser preview
```

`assemble_firmware.sh` clones fm1_open at commit `4c7496d` (V14) and then:

1. adds the engine/UI under `app/velvet/`
2. replaces `app/screen.c` (keeps the SDK's no-LTO entry-unit handling)
3. patches `app/board/audio.c` to call `vs_render()` instead of `fm1_engine_render()`
4. patches `app/midi_router.c` to route incoming MIDI to the drums
5. sets the version string to `V01` (Build.ps1 accepts only V01–V999)

The stock update protocol (`transfer.c`) stays, so the M-VAVE workbench and
community installers can still flash it back.

## Run it in the FM-1 emulator first

joakimeriksson.github.io/fm1-emu emulates the FM-1's own chip and boots real `.fwsc` packages. That makes it the best place to try Velvet Static before flashing, and the place to measure the CPU budget at a realistic clock (`mhz=`).

1. Push this folder to a GitHub repo. `.github/workflows/build.yml` builds `velvet-static.fwsc` on GitHub's Windows machines, using JieLi's compiler from JieLi's server.
2. Settings → Pages → Source: **GitHub Actions** (once).
3. Each push to `main` publishes the firmware and a landing page at `https://<you>.github.io/<repo>/`, with a ready-made link:

   `https://joakimeriksson.github.io/fm1-emu/?package=https://<you>.github.io/<repo>/velvet-static.fwsc&name=Velvet%20Static&mhz=100`

Every build also commits the firmware to this repo's `firmware` branch. That branch's README has a ready emulator link that works without Pages, using `raw.githubusercontent.com`.

Without either link: download the `velvet-static-<sha>` artifact from the Actions run, unzip it, and drag `velvet-static.fwsc` onto the emulator (or use its "Open .fwsc…" button).

Each run also uploads `sdk.map` and `ram-check.txt`, to confirm `vs_render` landed in `.volatile_ram_code`.

## Building the firmware

On Windows with JieLi toolchain 2.5.3 (see fm1_open's README for the
download and checksum):

```powershell
sh tools/assemble_firmware.sh build/fm1-velvet-static   # or run it in WSL / Git Bash
cd build/fm1-velvet-static
./sdk/Build.ps1 -FirmwareOnly -Toolchain 'C:\JL\pi32'
```

Alternatively build in CI on a Windows runner, the way other fm1_open-based
firmwares publish signed `.fwsc` packages. Before distributing builds, set
`FM1_SOURCE_URL` as fm1_open's README requires (GPL source offer).

## Risks to check on first hardware run

- **CPU.** The engine renders voices in runs of up to 16 samples between sequencer events. `build/bench <scenario>` (built by `tools/run_tests.sh`) prints an output checksum, and `python3 tools/bench_cpu.py` counts instructions per second of audio on a Cortex-M3 model; `tools/bench_reference.py` writes the pre-optimization engine for comparison. The checksum test in `tools/run_tests.sh` fails if any change alters the sound. Watch for the AUDIO OVERLOAD notice in the emulator.
- **Code that must stay in RAM.** `vs_render` and its inline helpers are placed in RAM with `FM1_AUDIO_CODE`, and the reverb tables with `FM1_AUDIO_DATA`. If the compiler emits library calls (float divide, int divide) from Flash-resident compiler-rt, audio could glitch during a SAVE. Check the map file for calls out of `.volatile_ram_code`.
- **Storage location.** Saves live in the first six sectors of the stock sample area. Uploading samples or projects through the M-VAVE workbench while Velvet Static is installed will overwrite them. The CRC then rejects the slot and the default kit loads.
- **Update identity.** The update identity is still fm1_open's `FM-1_8000014`. Pick a distinct one, as other community firmwares do, before publishing, so installers can tell it apart.
- **MIDI clock.** External MIDI clock sync isn't implemented yet. Start and Stop are.

## License

GPL-3.0-only WITH the FM1 SDK linking exception, matching fm1_open. M-VAVE's
binary SDK keeps its own terms. Retain fm1_open's THIRD_PARTY.md when
distributing builds.
