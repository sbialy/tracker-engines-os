# tracker-engines-os

The public synth engine plugins of tracker-ff (the custom firmware for the Polyend Tracker): CHIP (Polyend's open Chiptune voice), OXIDE
(the tracker-ce OXIDE voice through the psyn2plg shim, firmware 2.1.0 and later) and the ten OpenTracker 3.x module engines
JU6, FM4, B-Type, D-Type, CS-Type, A-Type, T-Type, 8-Type, Hand-Type and Arc-Type, each built into a device file (`<id>.plg` plus the
card logo `<id>.plgi`) and, for the ten, a browser file for the browser editor (`<id>.wasm` plus the manifest `<id>.json`). CHIP and
OXIDE have no browser twin: their voices need the PolySynth or CE SDK headers, which the wasm build does not carry (`"wasm": false` in
`engines.json`).

tracker-ff 1.2.0 is split into five repositories:

| Repository | Holds |
|---|---|
| tracker-ff | the firmware: plugin host, plugin SDK, the built-in engines ACD FAT VAP WTFM PERC, `.ptfx` effects |
| tracker-engines-os (this one) | the public synth engine plugins (open source) |
| tracker-engines | the private synth engine plugins (PHZ, PLK, freeware binaries only) |
| tracker-effects-os | the public master insert plugins Dirt, Tape, Lo-Fi, BBD, Phaser (open source) |
| tracker-effects | the private master insert plugins Console, Tube (freeware binaries only) |

The firmware pins a release of every module repository in its `engines/external.lock.json` and checks the published files against
the engine numbers it keeps in `engines/engines.json`.

## JU6 paraphony (1.1.0)

JU6 has four parameters appended after Chorus: Chord Mode (Poly, Para), Chord (the 77 entries of the stock MIDI Chord FX of firmware 2.0.0, interval digits, 1.1.1 added the nine entries 68 to 76: madd9, add9, 9, m9, maj9, 6/9, 7#9, 7b9, 7b5),
Voicing (Close, Drop 2, Open, Spread) and Strum. Poly is the engine as it was, the other three are ignored, older patches play unchanged and bit identical.
Para sounds the Chord from one note as up to four DCOs through the one HPF, VCF, ADSR, VCA and LFO, takes one pool voice and one note-on,
and costs about two thirds of four polyphonic voices. The chord is read at every note-on, so a host that writes the step's chord into the Chord
parameter needs nothing else. The plugin answers PLUG_EXT_CHORD (ABI 1.2), so the paraphony host routes MIDI Chord steps on a Para patch to it. Strum (-63 to 63, 2 ms a unit, + up with the played note first, - down with the top note first, 0 off) starts the notes of a Para chord one after another, each in the block its time falls in (2.9 ms steps), and a Strum FX of the step sets it for that note-on only (`strum_param` of the chord query, id 6). A note that has not started yet is silent, a late DCO starts at saw phase 0.5. Strum 0 renders bit for bit as before. `tools/ju6_para_check.py OLD.plg NEW.plg --base BASE.plg` is the render diff, the chord checks, the Strum 0 identity and the strum timing.

## Velocity (JU6 1.2.0, CS-Type 1.1.0)

On firmware 2.1.0 and later (host query PLUG_EXT_NOTE) the JU6 Velocity parameter and the CS-Type Init->Level parameter follow the real note velocity, from MIDI and from the Volume column of a pattern step. CS-Type has a new last parameter, Vel Bril (default 0, 68 parameters now): velocity scales the brightness. At the defaults and on older firmware the sound is bit identical to the previous versions, saved patches are unchanged.

## Layout

| Path | What |
|---|---|
| `src/synth-open/` | the engine sources at their tracker-ff paths: `engine_<id>.cpp` (parameter table), `ot-synths/<module>/` (the OpenTracker DSP), `plug/synth/<id>_plug.cpp` (the plugin wrapper) |
| `sdk/files/` | the plugin SDK, a pinned copy of tracker-ff files (headers, `build_plug.py`, `plug_rt.c`, `plug.ld`, emulators, logo tools, `plug_wasm.h`, `plug_rt_wasm.c`). `sdk/SOURCE` names the tracker-ff commit |
| `sdk/headers.txt`, `sources.txt`, `tools.txt`, `VERSION` | what a build may see (the engine compiles in a scratch tree that holds only these files) |
| `engines.json` | the table: numbers (stored, patch and type id, they must match tracker-ff), flags per flavour, version, logo, licence |
| `build_set.py`, `Makefile` | the `.plg` set build and its checks, the set also gets NOTICE.md and the licence texts |
| `wasm/` | the `.wasm` twins and their manifests (`build_modules.py`, emcc pinned in `wasm.json`) |
| `tools/sdk_sync.py` | compares or refreshes `sdk/files/` against a tracker-ff checkout |
| `licenses/`, `LICENSE`, `NOTICE.md` | the licence texts and notices that ship with the files |

## Build

Needs the Arm GNU toolchain 12.3.rel1 (the release bytes were made with it), Python 3, and for the render checks a Python with
`unicorn`. The `.wasm` build needs emsdk 6.0.13 (`EMSDK=...` or `--emsdk`) and clang for the arm64 descriptor dump.

```bash
export TOOLCHAIN=/path/to/arm-gnu-toolchain-12.3.rel1/bin/arm-none-eabi-
make PY=/path/to/python-with-unicorn     # build/engines-autof: 11 .plg + 11 .plgi, SET.json, SHA256SUMS, previews/
make verify
make wasm                                # build/wasm: 10 .wasm + .json, NOTICE.md, licences, MODULES.json, SHA256SUMS
make package                             # build/tracker-ff-engines-1.0.0-autof.zip, unzip at the card root
```

`FLAVOUR=autof` (default) is the tracker-ff 1.2.0 release flavour: `-O2 -ffp-contract=off` on every engine, FM4 and B-Type at `-O3`.
`FLAVOUR=fused` keeps the compiler's fused multiply add (an unpublished fallback). The build is byte reproducible: the same
toolchain gives the same files, no dates or paths are written. The 1.2.0 set built here is byte identical to the `.plg` and `.plgi`
files of the tracker-ff 1.2.0 release.

## The SDK copy

A clone of this repository builds on its own: nothing outside it is read. The SDK it compiles against is the copy in `sdk/files/`,
taken from tracker-ff at the commit in `sdk/SOURCE`. With a tracker-ff checkout next to it:

```bash
make sdk-check FW=../tracker-ff          # every file of sdk/files equals the checkout
make sdk-sync FW=../tracker-ff           # take the checkout's files (then rebuild, compare, bump versions if bytes changed)
```

The checks that need the firmware itself (the firmware's own `checkSynth` in an emulator, the card logo device tests) run in
tracker-ff: `TOOLCHAIN=... PY=... engines/crosscheck.sh build/engines-autof` from the tracker-ff checkout.

## Adding or changing an engine

A new engine needs its numbers from tracker-ff first (a row in tracker-ff `engines/engines.json`, plus `synth-open/engine_list.h` only for an
engine that can also be built into the firmware),
then its sources under `src/synth-open/`, a row in `engines.json` here, its files in `sdk/sources.txt`, and the headers it includes in
`sdk/headers.txt` (copied into `sdk/files/` with `make sdk-sync`). Bump `version` of an engine whose `.plg` bytes change on purpose.
A release is a tag `vX.Y.Z` with the files of `build/engines-autof` and `build/wasm` as release assets. tracker-ff pins the tag, its
commit and the sha256 of every file.

## Port a CE engine (psyn2plg)

`src/synth-open/psyn2plg/` builds a Polyend Tracker Community Edition C++ voice (a `CustomSynthVoice` subclass, the `.psyn` source of
tracker-ce `synth-plugin-sdk/engines/`) into a normal `.plg` engine for the plugin host (ABI 1.6, no firmware change). The voice source
stays as upstream wrote it: the shim gives it the CE SDK surface it includes (`include/PolySynth/sdk/SynthVoiceSDK.h`,
`include/psyn/psyn_cpp_bridge.h`) and maps the host calls onto it.

* note_on: the voice record gets a voice object, changed parameters go in as `onParamChange`, then a MIDI note on (velocity byte from
  `SynthNote.velocity`, `volume_param` is -1 so the host passes the real velocity). A fresh voice (not reused) is reset first.
* note_off: `clearPreviousNotes` and a MIDI note off for the voice's note.
* render: changed parameters (per voice, by the bits of `params.end`), the bend (semitones) into `pitchBendSemitones`, `renderVoiceAudio`
  into two block buffers, added into L and R with the host gain ramp. A voice that is not active returns 0 (no idle `tickIdle`).
* memory: 8 voice objects (`PSYN2PLG_VOICES`) live in the host work memory (`work_bytes`, SDRAM), the voice that renders is copied into
  one SRAM slot and back when another voice renders. No heap, no static constructors. The host plays up to `max_voices` 4.
* metadata: `gen_meta.py` compiles the voice on the build machine (`-DPSYN2PLG_GEN`, the real `createMetadata` with std::string and
  std::function), runs it and writes `<engine>_meta.h`: the parameter table, the sections of the flat editor layout and the macros as
  static const tables (at most 84 parameters, 10 sections, 6 macros, 2 targets per macro). What the plugin tables cannot carry
  (a custom formatter, a third macro target, a sample slot after the first) is a comment in the header and a line on stderr.
* libm: `fastSine` / `fastPow2` round and floor with exact inline helpers (`roundf` / `floorf` are libm calls on the Cortex-M4 FPv4),
  `psyn2plg_libc.cpp` gives the same exact `roundf`, `floorf`, `lroundf` to the rest of the voice.

Recipe (OXIDE is the worked example: `psyn/oxide/`, `engine_oxide.cpp`, `plug/synth/oxide_plug.cpp`):

1. Copy the upstream `.cpp` to `src/synth-open/psyn/<engine>/<engine>.cpp`, keep its licence header, list every change in a comment at
   the top and mark the lines `psyn2plg:`. Sample slot 0 becomes a wave file parameter that loads a card WAV
   through the host's PLUG_EXT_SAMPLE (firmware 2.1.0), later slots read nothing and a host without the service answers none, so a
   voice that needs a sample must have its own fallback. Put a debug only graph or display buffer under `#ifndef PSYN2PLG_NO_GRAPH`.
2. `python3 src/synth-open/psyn2plg/gen_meta.py src/synth-open/psyn/<engine>/<engine>.cpp --count <params> --prefix k<Engine>
   --out src/synth-open/psyn/<engine>/<engine>_meta.h` (`--check` instead of `--out` tells whether the header is current).
3. `engine_<engine>.cpp`: the `EngineDef` from the generated tables (`volumeParam` -1, `maxVoices` 4, render `&psyn2plg::engine`).
4. `plug/synth/<engine>_plug.cpp`: `PLUG_SYNTH_PLUGIN_WORK(NAME, def, stored, patch, psyn2plg::workBytes(), psyn2plg::setWork)`,
   and ABI 1.5 `cpu_rules` for the expensive options.
5. A row in `engines.json` (`inc` `["psyn2plg"]`, `defs` `-iquote psyn2plg/include -DPSYN2PLG_PARAM_COUNT=<n> -DPSYN2PLG_NO_GRAPH`,
   `support` `["psyn2plg/psyn2plg_libc.cpp"]`, licence and notice of the source), the files in `sdk/sources.txt`, the numbers in
   tracker-ff `engines/engines.json`.
6. Prove it: render the upstream voice with the upstream CE headers and the ported one with the same toolchain and flags and compare the
   output (OXIDE: bit identical), then `make` and `make verify`.

## Licence

MIT for the tracker-ff parts (`LICENSE`), MIT (Marcin Spoczynski) for the OpenTracker module engines, Apache 2.0 for the OpenTracker
3.x headers. Details and the texts: `NOTICE.md` and `licenses/`.
