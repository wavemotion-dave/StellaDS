# AtariVox implementation notes

For controller selection and sound settings, see the [README](README.md).

## Controller and audio

The right-port AtariVox controller extends SaveKey. Pin 1 (SWCHA bit 0) carries 19,200-baud
8-N-1 serial data, sampled from CPU-cycle timestamps; pin 2 (SWCHA bit 1) reports READY high
when the SpeakJet FIFO can accept data, low when the speech buffer is more than half full. 
Sound must be enabled to hear speech. Pins 3 and 4 remain connected to the SaveKey EEPROM implementation.

SpeakJetfp synthesizes on ARM9 at an internal rate of 8,026 Hz. Its output is
filtered, resampled, and mixed with TIA audio for both normal and WAVE DIRECT
sound. Serial power-on and save-state restore reset speech playback, but retain
the attached ROM cache. EEPROM contents are not part of the save state.

## ROM speech caching

Although it is unlikely that a more generic speech caching feature can be developed beyond coding for specific speech driver patterns in supported roms, these details are captured here for future analysis.

Cache support depends on recognizing a game's speech driver and validating its
referenced data. It does **not** identify games by filename or ROM checksum.
Drivers and layouts can vary between revisions, so recognition of one release
does not guarantee recognition of another. Unsupported ROMs use real-time
synthesis.

For a recognized ROM, the emulator generates native-rate PCM for the extracted
words or stream segments, including the control-state variants needed by the
driver. Cached words retain their pitch, speed, and bend commands and
within-word blending. At runtime the matcher consumes only commands actually
received in the FIFO, one sounding command at a time; it does not invent or
play future commands before receipt.

An ambiguous prefix can use the current phoneme from a compatible cached word
until later bytes refine the context, with a short crossfade. A context that has
already ended does not replace the currently playing tail. The neighboring
phoneme's blending or release may be approximate until the context is resolved.
Unexpected speech is logged and falls back to real-time synthesis. Word
boundaries and transitions to or from real-time synthesis are approximations,
not bit-identical reproductions of the live oscillator and noise state.
Filtering, gain, resampling, mixing, READY, and SaveKey are shared with
real-time synthesis.

The following measurements describe the tested ROMs, not every possible
revision. Entry counts include generated control-state variants where applicable;
memory use is approximate.

| Game | Driver and extraction | Tested cache |
| --- | --- | --- |
| Gorf Arcade | CDFJ+ speech bank with a phrase directory and word tables. Table locations are derived from the 6502 driver. | NTSC demo: 115 entries, about 1 MiB |
| Wizard of Wor Arcade | 6502 phrase and word tables; control states can carry across words. Direct pause tokens and ambiguous word boundaries are supported. | Demo: 189 words and 71 phrases; about 4.48 MiB including variants |
| rubyQ | ARM-side queue combines up to two FF-terminated streams. Extraction follows Thumb calls and their ROM pointers. | Full CGP NTSC: 11 streams, 63 entries, about 1.16 MiB |
| Stratovox | DPC+ 6502 driver sends FF-terminated phrases, preceded by an SCP FIFO reset. Extraction follows serial and pointer-loading patterns across banks and splits control-reset boundaries. | Full CGP NTSC: 13 entries, about 516 KiB |
| Frantic | ARM-side table-driven dispatcher. Detection follows initialization and dispatch code to relocated tables. | September 17 and October 2, 2023 ROMs: 37 words, 24 phrases and 44 entries, about 603 KiB |
| StratO Gems Deluxe | Bank-switched 6502 driver uses indexed and direct pointers. Long streams are split at command boundaries. | Tested ROM: 29 streams, 59 entries, about 1 MiB |

Gorf and Wizard demo and full ROMs have been tested on hardware with cache
recognition, creation, saving, and reload, with good speech quality and
full-speed gameplay in those tests. One Wizard demo test took roughly 75 seconds
to build its initial cache and showed 4-5% speech CPU during play. Other cached games show speech processing CPU utilization as low as 2%. These are
observations, not guarantees: speed and quality vary with the device and ROM.
rubyQ, Frantic and StratO Gems have also been tested on hardware; rubyQ can
still experience slight frame drops during speech.

Additional driver and test details:

* **Gorf Arcade:** The extractor derives the phrase and word-table locations
  from the CDFJ+ 6502 speech driver rather than a fixed ROM identity. The tested
  NTSC demo produces 115 entries and an approximately 1 MiB bank.
* **Wizard of Wor Arcade:** The demo contains 189 words and 71 phrases. Its
  driver does not reset controls between words, so matching includes inherited
  control state. Direct pause tokens, ambiguous word boundaries, and repeated
  phonemes are handled by the cache.
* **rubyQ:** The ARM queue concatenates up to two FF-terminated streams and
  sends one byte per frame through its 6502 serial routine. Detection resolves
  Thumb queue calls and PC-relative ROM pointers. Native tests exercise every
  stream pair, PCM fidelity, serial/mixing, and disk roundtrips.
* **Stratovox:** The extractor scans serial and pointer-loading patterns across
  DPC+ banks, validates the referenced FF-terminated streams, and splits at
  control-reset boundaries. Native tests cover 12 audible phrases, the silent
  command, interrupted speech, serial output, and cache reload.
* **Frantic:** The September 17 and October 2, 2023 ROMs use the same
  dispatcher with relocated tables. Their 24 phrases include alternate
  endings. Native tests cover both ROMs, phrase choices, PCM fidelity, serial
  playback, and cache reload.
* **StratO Gems Deluxe:** A bank-switched 6502 driver uses indexed and direct
  pointers; long streams are divided at command boundaries. Native tests cover
  all 29 streams, continuous playback, and cache reload. A separate host probe
  also exercised the ROM's 6502 serial routine. In the native stream tests,
  cached end times differed from real-time synthesis by at most about 44 ms.

Control discovery uses heap scratch space, scans controls without constructing
phonemes, searches each word's own variants, and rejects more than 32,768
word/token transitions. Generation has an approximately 90-second deadline;
both control discovery and synthesis poll it. The deadline temporarily uses
ARM9 Timer 3 and restores it before CPU profiling starts. A timeout discards
the partial bank, displays `CACHE TIMEOUT - USING FULL`, and uses real-time
synthesis. A completed cache is written to a temporary file
and renamed; storage errors are reported and a completed in-memory cache remains
usable. Unsupported ROMs start directly with real-time synthesis, without a
fallback message or cache-generation delay.

The CDFJ+ folded LDA/STA path and CDFJ++ rewritten opcode `0x62` preserve LDA's
N/Z flags. A CDFJ game with `gorf` in its normalized filename selects CDFJ++,
which rewrites LDA/STA pairs at load time. Gorf's pitch-command transmitter
depends on those flags; losing them can drop command bytes and prevent cache
matches. This filename-based cartridge optimization is separate from structural
speech-driver recognition.

## Cache files

Files are stored as `/data/atarivox/<rom_file_name>.avcache`, including the ROM
extension. A valid file is loaded without extracting or synthesizing the bank.
The ROM's 32-character MD5 binds a cache to its image; it is not used to detect
which speech driver the ROM uses. Output rate and gain do not affect the cache.

Missing, invalid, outdated, or mismatched files are rebuilt for supported ROMs.
The bank is written to a `.tmp` file, closed, and renamed into place. Storage
errors are logged and display `CACHE STORAGE ERROR`; a completed in-memory bank
can still be used. Deleting a cache file forces a rebuild on the next launch.

The versioned format is little-endian and does not serialize native structures:

| Header offset | Size | Contents |
| --- | --- | --- |
| 0 | 8 | Magic `SJAVCACH` |
| 8 | 4 | Format/synthesis version |
| 12 | 4 | Native sample rate |
| 16 | 32 | ROM MD5 as text |
| 48 | 2 | Entry count |
| 50 | 2 | Entry capacity |
| 52 | 4 | Stream-word flag |
| 56 | 4 | Payload size in bytes |
| 60 | 4 | FNV-1a checksum of header bytes 0-59 and the payload |

Each payload entry contains 58 bytes of command and control metadata, nine
bytes per sound segment, and signed 16-bit PCM samples. Loading validates the
header, sizes, controls, segment ranges, sample scaling, checksum, and exact
end of file. Changes to synthesis or matching semantics require a format-version
bump so incompatible files are rebuilt.

Disk transfer buffers use a small heap workspace in main RAM rather than the
limited ARM9 DTCM stack. Synchronous game loading uses a temporary 32 KiB
main-RAM stack and restores the original fast DTCM stack before gameplay. The
loader checks a 256-byte main-stack guard and the suspended DTCM stack space
before accepting the load.

Moving only the serializer buffers off-stack is not enough to cover nested
stdio/libfat calls. In one linked build, the FAT cache-publication path needed
at least 2,992 bytes including callers, exceeding the 2,624 bytes available
between DTCM data and the initial user stack. These figures are build-dependent,
but explain why the separate loading stack is needed.

Each game load reinitializes the ARM7 master sound and looping playback channel
after ROM/cache I/O. Tagged ARM7 queries check readable control/master
registers and acknowledge the new playback configuration; write-only
source/timer/length registers are represented by their last programmed values.

## AtariVox sound generation and mixing

AtariVox uses ARM9 fixed-point synthesis in main RAM and mixes speech into both
normal and WAVE DIRECT audio. The hardware-style output mode is retained across
SpeakJet reset commands, along with the selected rendering rate; the more
expensive clean-output filter is not used. The output filter coefficients track
the rendering rate, while the chip's internal 8,026 Hz synthesis clock is unchanged.
Speech PCM is resampled to StellaDS's Sound setting: approximately 10.47, 15.70,
20.93, or 31.40 kHz (15.78 kHz for WAVE DIRECT). The 22.05 kHz default is close to
the usual DSi 20.93 kHz output; 11.025 and 16 kHz offer lower-cost options. These rates are
independent of the TIA sound rate, so changing AtariVox SR does not change game pitch.
Speech defaults to a 2x (+6 dB) mixing boost. TIA audio is DC-filtered but retains
full game volume while AtariVox is selected; the final mix is clamped to 16-bit.
Use `AVOX GAIN` to rebalance speech if needed. A roughly 33 ms speech prebuffer and small adaptive
playback-rate corrections accommodate frame/timer jitter and clock drift.
ARM9 synthesis avoids wide oscillator/segment timing divisions and caches
unchanged noise-filter coefficients without changing the PCM output.
When the chip is idle and its filters have reached a silent fixed point, it
skips redundant filter processing while preserving sample-clock phase.
Speech adds CPU overhead; a lower Sound setting can reduce the output mixing
cost on slower hardware.

## Developer profiling

Runtime `stderr` diagnostics are routed to the no$gba debug output rather than
the boot text console. The UI reuses the boot console's VRAM, so continuing to
print there would overwrite screen graphics. FAT initialization errors still
use the visible boot console; runtime storage and timeout errors retain their
explicit UI notifications.

Normal builds disable AtariVox telemetry. To enable it, source the devkit
environment and run from the source root:

```sh
touch arm9/source/emucore/AtariVoxProfile.hxx arm9/source/emucore/AtariVox.hxx arm9/source/speakjet/speakjetfp.h
make -j2 ATARIVOX_PROFILE=1
```

With AtariVox selected, toggle the FPS display using the upper-left touch-screen
corner. `E`, `S`, and `P` show approximate elapsed-time percentages for
emulation, speech synthesis, and speech plumbing/mixing; `U` counts audio
underruns. These percentages exclude time outside those categories and include
instrumentation overhead.

When a ROM bank is attached, `B` indicates attachment, `C` and `F` show
cached and real-time shares of sounding ticks, `N` is the share rendered
real-time without an active word prefix, and `M` counts mismatches in the
display window. These are playback fractions, not CPU percentages. `IN` shows
the last eight serial bytes; `MISS` records the first failed prefix and available
lookahead.

The profiler uses Timer 3 without interrupts and measures approximate wall time.
Ignore the first reading after a long menu pause. To return to a normal build,
repeat the header-touch command and run `make -j2 ATARIVOX_PROFILE=0`; changing
compiler flags alone does not invalidate existing objects.

## Native regression commands and optional ROM fixtures.

AtariVox-related tests:
-----------------------
The boot-console regression checks that FAT initialization errors remain visible
and runtime diagnostics are redirected before the UI reuses console VRAM:

```sh
test_dir=$(mktemp -d)
sed -n '/^int main(/,$p' arm9/source/main.cpp > "$test_dir/main_console.inc"
g++ -O2 -Wall -Wextra -Werror -I"$test_dir" tests/main_console_test.cpp -o "$test_dir/main_console_test"
"$test_dir/main_console_test"
```

The focused CDFJ flag regression compiles the actual LDA/STA instruction cases
without building the DS emulator. Run from the source root:

```sh
test_dir=$(mktemp -d)
sed -n '/^case 0xa9:/,/^case 0xa5:/{ /^case 0xa5:/!p; }' arm9/source/emucore/M6502Low.ins > "$test_dir/cdfj_lda.inc"
sed -n '/^case 0x62:/,/^break;/p' arm9/source/emucore/M6502Low.ins > "$test_dir/cdfj_fast_sta.inc"
g++ -O2 -Wall -Wextra -Werror -I"$test_dir" tests/cdfj_flags_test.cpp -o "$test_dir/cdfj_flags_test"
"$test_dir/cdfj_flags_test"
```

The native speech regression accepts optional Gorf and Wizard demo fixtures,
followed by rubyQ, Stratovox, both Frantic ROMs and StratO Gems. It checks word PCM, inherited
controls, streamed phrases, malformed drivers, bounded aborts and disk roundtrips:

```sh
test_dir=$(mktemp -d)
gcc -O2 -Wall -Wextra -Werror -Wno-sign-compare -DATARIVOX_PROFILE=0 \
  tests/speakjetfp_test.c -o "$test_dir/speakjetfp_test"
"$test_dir/speakjetfp_test" /path/to/Gorf-demo.bin /path/to/Wizard-demo.bin /path/to/rubyQ-full.bin /path/to/Stratovox-full.bin /path/to/Frantic-20230917.bin /path/to/Frantic-20231002.bin /path/to/StratOGems.bin
```

The ARM7 audio regression extracts the actual production handlers and replaces
hardware registers/FIFO functions with test doubles:

```sh
test_dir=$(mktemp -d)
sed -n '/^static EmuSoundState/,$p' arm7/source/emusoundfifo.c > "$test_dir/emu_sound_handler.inc"
gcc -O2 -Wall -Wextra -Werror -Wno-pointer-to-int-cast -Wno-sign-compare -Wno-unused-parameter \
  -I"$test_dir" tests/emu_sound_test.c -o "$test_dir/emu_sound_test"
"$test_dir/emu_sound_test"
```

The loading-stack regression executes the actual ARM trampoline with a nested
8 KiB stack workload, checking arguments, return values, alignment and original
stack restoration. It requires an ARM Linux cross-compiler and QEMU:

```sh
test_dir=$(mktemp -d)
arm-linux-gnueabi-gcc -static -O2 -march=armv5te -mtune=arm946e-s \
  -Wall -Wextra -Werror tests/game_load_stack_test.c arm9/source/GameLoadStack.s \
  -o "$test_dir/game_load_stack_test"
qemu-arm -cpu arm946 "$test_dir/game_load_stack_test"
```

