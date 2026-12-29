# 3DO MiSTer core: accuracy roadmap and feature ideas

A working list of what is still inaccurate or fragile in the core, and the
extra features worth adding. It is a starting point for ordering work, not a
contract. Each item names the evidence behind it and, where known, the module
it lands in.

Sources used throughout:

- The P2i Lab fork's measurement report (`p2ilab/report` branch, `REPORT.md`,
  `fz10-measurements/`): about 2500 cel-engine times, matrix math, ARM, memory
  and video timing, the CD drive, the control port and the light gun, measured
  on a real Panasonic FZ-10 with the P2i Lab bench discs 2.3 to 3.6.
- The current branch `improve/vram-sdram` (the SDRAM-VRAM core, test builds
  vsd43 to vsd57).
- Opera (libretro) at `~/dev/opera-libretro` and 3DOpera at `~/dev/3DOpera`, as
  the reference for the "extra features" section.

Accuracy is measured against the FZ-10 numbers, not against Opera. Opera is a
render-correctness reference only; it is never a timing reference.

---

## 1. Cel-engine (MADAM) draw timing

This is the largest remaining accuracy gap. Of 1690 draw times measured on the
FZ-10, the current core has 78 % within 10 %; on the SDRAM core vsd48, 80 % of
898 times are within 10 % with a mean gap of 6.8 %. The rest is wrong in one
direction or the other.

### 1.1 Sheared cels (grid C, "CELS SHEARED") — the open problem

Measured this session, not yet fixed. The core pins every sheared case at a
format-independent ceiling of about 8300-8368 us, while the FZ-10 stays
format-dependent and lower:

| Format | FZ-10 (flat, up to 1 px shear) | FZ-10 (2-3 px shear) | MiSTer (all shear >= ~1.5 px) |
|---|---|---|---|
| 16-bit | ~7500 us | 8112 / 8832 | ~8300 us |
| 8-bit coded | ~5880 us | 7296 / 8752 / 8736 | ~8352 us |
| 6-bit coded | ~5420 us | 7088 / 8656 | ~8368 us |

So the core adds roughly +2900 us on coded sheared cels and loses the
format dependence entirely. The 16-bit path is close (~1.03); the coded paths
are not (1.18 to 1.28).

What is known so far:

- The `PACE_PIX` shear branch in `rtl/3DO/MADAM_SE.sv` (the `fix_rot16` logic,
  `GEO_EXT15` / `GEO_AREA125` / `GEO_T90` / `GEO_HALF`) is 16-bit (BPP 6) only.
  Coded formats fall through to `SCOB_PRE0.BPP >= 3'd3 ? 8'd1 : 8'd0` and get no
  shear penalty at all, yet they still overshoot. So the extra time is not the
  pace model; it is elsewhere.
- Leading hypothesis: per-row source restart. Each new screen row sets
  `SPRDATA_A_FIRST`, so the ARB re-runs `SPR_OFFS0-3` (source offset fetch) per
  row. For a sheared cel each row starts at a shifted source X, which breaks
  the 4-word source burst pipeline and makes the engine wait in
  `MS_SPRDATA_NEXT` for the source FIFO to refill. Straight cels keep the FIFO
  full across rows; sheared cels do not.
- The `TSK_*` transparent-skip pace constants were tested and disproven for
  grid C (grid C cels have no transparent pixels).

Instrumentation is in the tree (uncommitted, backed up at
`tmp/gridc-instrument-backup/`): per-phase CE_R counters in `MADAM_SE.sv`
(SRC / INIT / CALC / WAIT / TOTAL), latched once per `DrawCels` and shown on the
debug overlay. They will attribute the ~2900 us to a phase. The plan is to read
them on the MiSTer, then patch the source-read/walk logic (not the `TSK_*`
constants).

Status: blocked on the HDMI capture card (`/dev/video5` kernel-stuck, needs a
root USB reset) and on Quartus (see section 5). The instrumentation builds and
is deployed; the measurement itself has not landed.

### 1.2 Turned cels (grid R, "CELS ROTATIONS")

`vsd55` added two rules from the disc 3.6/3.7 measurements: a turned, unpacked
16-bit cel with ACE pays a second memory access when the two drawing engines
write the same line (more often as the angle nears 90 degrees), and a turned cel
with ACE, or under 16 bpp, whose source pixel covers 1 to 2 screen lines costs a
little more as it grows. This moved 17 to 14 of the 1112 disc-3.6 cases out of
the "more than 10 % too fast" band. Still not exact; the rotations page is the
second-worst group after shear.

### 1.3 Remaining pace gaps by group

From the core-1114 comparison (whole disc 3.6, 1690 cases, mean |err| 0.071),
the groups still furthest from 1.0, all biased slow (the core draws too slowly):

| Group | Mean \|err\| | Slow >10 % | Slow >25 % | Notes |
|---|---|---|---|---|
| C (shear) | 0.200 | 52 | 26 | section 1.1 |
| P | 0.114 | 31 | 10 | |
| R (rotations) | 0.099 | 22 | 2 | section 1.2 |
| Q | 0.099 | 24 | 3 | |
| S | 0.092 | 16 | 3 | |
| J | 0.085 | 12 | 8 | |
| Y | 0.079 | 17 | 0 | |

The fast-biased groups (the core draws too fast) are mostly gone after vsd47 to
vsd55; the residual error is now dominated by cases the core draws too slowly,
which points at the source-read / memory-wait path rather than the pixel-pace
constants.

### 1.4 What a fix needs

- Read the phase counters on hardware (section 1.1) to confirm whether the
  overhead is source-wait (`WAIT`), source-fetch (`SRC`), corner re-init
  (`INIT`) or pixel-calc (`CALC`).
- Likely fix location: the per-row source restart in `MADAM_SE.sv`
  (`MS_SPRDATA_NEXT` -> `MS_LINE_A_WAIT` -> `MS_SPRDATA_A_REQ`) and the ARB
  `SPR_OFFS` re-fetch, so a sheared cel can keep the source pipeline warm across
  rows the way the FZ-10 does.
- Keep 16-bit (~1.03) and perspective (~1.14) from regressing when the coded
  paths are tuned.

---

## 2. ARM6 CPU

The CPU is close but not exact. Differential fuzzing against Unicorn found 214
of 1500 random programs differing on the upstream base (down from 396 with the
fork's ARM fixes); 211 of those differ on `MSR SPSR_flg` (an upstream issue
fixed by MiSTer-devel/3DO_MiSTer#18) and 3 on a logical shift by a register
(#17).

On this branch (`improve/vram-sdram`) all four are landed and the `sim/arm6`
suite passes 13/13: `MSR` immediate and register forms (upstream #18, commit
f7ead97), unaligned `LDR`/`SWP` rotated by 8 x A[1:0] (`SHFT_BROT`), immediate
`LSR/ASR #32` and shift-by-register >= 64, and the shifter carry-out. The
differential fuzzer (`sim/arm6/fuzz.py`) still reports MUL/MLA `CPSR`
mismatches, but those are Unicorn, not the core: Unicorn models ARMv5, where
`MULS` flags are undefined, while the target is the ARMv3 ARM60. Checked
against the FZ-10 `MULS` carry measurements (disc 3.3, bench CRC `003C0168`),
the core's `MULS`/`MLAS` carry is exact on directed and random cases; the
residual is the single ambiguous `Rs = 1, C = 1` bit the FZ-10 report itself
flags. Do not "fix" the core toward Unicorn here.

These are correctness, not timing: a game that hits one of them misbehaves, but
they are rare in shipped titles. They matter for homebrew and for exact
replay.

---

## 3. CLIO / DSP / CD / memory

Most of these are fixed in the fork and proposed or merged upstream; they are
listed so the roadmap does not lose them.

- CLIO RandSample / RandSeed (0x3C / 0x38): merged upstream (#24). The BIOS
  audio CD player no longer hangs.
- DSP input FIFO reads return the head (`pr/dsp-fifo-read`, upstream #25): the
  CD player plays left and right in place. Open upstream.
- CD drive error status (`fix/cd-error-status`): a failed spin-up no longer
  leaves the drive in error (black screen without a disc). Open.
- Disc changes while running (`pr/cd-disc-change`, issue #9) and the watchdog
  reset on a swap (`pr/disc-swap-reboot`): multi-disc games restart as a real
  3DO does. Open.
- Audio CD playback (`pr/cd-audio`, upstream #27, with Main patches): plays,
  left and right in place, at the speed of the disc. Open upstream.
- Blank NVRAM for a save with no volume label (`pr/nvram-format`, Main
  MiSTer-devel/Main_MiSTer#1415): merged. Fixes "NVRAM Full" on Need for Speed.

Remaining CLIO/DSP/memory concerns:

- The DSP keeps running during system pauses while its FIFOs are not refilled;
  `NEED_DSP_PAUSE` covers this per game, and the SDRAM core pauses the DSP with
  the console in every game (vsd49). Long pauses can still be heard. The pause
  meter (`pr/pause-meter`) shows how long the console waits for the DDR3.
- CD step timing is about 6 ms per request regardless of the jump, with no
  rotation model (measured on the real MiSTer, disc 3.0). The fork models real
  head-move time from the FZ-10; the official core does not. Loading times
  follow: Mad Dog McCree goes logo-to-first-scene in 22.5 s on the fork vs
  22.35 s on a real FZ-10, and about 10 s before the change.
- Sound rate: the fork runs 43960.4 words/s (the FZ-10 value, 0.317 % below
  44100 against video and the system timer). The official core runs 44100. This
  is a known, deliberate difference, not a bug, but it is worth keeping in sync.

---

## 4. Video / display

- The core outputs 640x480 by pixel-doubling the native 320x240 through `VE`
  (`DCLK_DIV`), not by rendering at 2x. This is output scaling, not extra
  detail. See section 6.1 for true 2x.
- FZ-10 field structure: 262/263 alternating lines (59.94 Hz), modelled in
  `VE` (`LINE_263`). PAL is present in the fork (`pr/31`: the FZ-10 (E) BIOS
  selects PAL) but not in the official core.
- Light guns: the fork models the 3DO light gun (control-port device 0x4D) from
  measurements of two real guns on the FZ-10, with GunCon-on-SNAC, USB gun,
  mouse, joystick and Saturn-gun support. Checked on a MiSTer with a GunCon on
  a CRT. Real 3DO guns through a SNAC adapter are a later step.

---

## 5. Build and tooling (the practical blocker)

- The RBF is built with Quartus Prime Lite 17.0.2 (Cyclone V, DE10-Nano). The
  build must run detached (a double-fork daemon), because plain backgrounding
  is killed mid-fit. A `workflow_dispatch` CI workflow was added (`18d8db7`) but
  the token lacked workflow scope, so it does not run. A PUSH-triggered workflow
  that commits the built RBF back to the branch was proven to run on a fork
  (Actions is enabled on forks; the push trigger needs no API token) - it is the
  viable CI path once Quartus is available.
- Quartus Lite 17 is NOT downloadable from any reachable egress: Altera's
  Akamai CDN (`download.altera.com/akdlm`) returns 403 to the local sandbox, the
  tailnet hosts, AND GitHub-hosted runners (verified by a committed probe). Only
  an interactive browser session with an Intel/Altera login works. The owner must
  provide Quartus (local install, seed the Actions cache
  `quartus-lite-17.0.2-c5-v1`, or build the RBF) before any RBF rebuild.
- Timing closure is tight: the worst setup path is a pre-existing
  `pll_hdmi` artefact at about -0.4 ns; `clk_sys` and `clk_vid` meet timing.
  Any change that adds arithmetic to the cel-engine or debug path must be
  checked against this. A `/25` divider in the debug overlay was once a -38 ns
  path; it was removed in favour of raw counter display.
- The Verilator system sim (`sim/system`, fork `feat/system-sim`) is a
  "virtual MiSTer" that runs the whole core with the real Main_MiSTer 3DO code
  and writes PNG/WAV. It found most of the fixes above. It is not for releases.
  Note: a bare `sim_top` wires no CD control signals, so it cannot serve
  boot-disc sectors on its own.

---

## 6. Extra features (Opera / 3DOpera ideas)

Opera has a set of options the MiSTer core lacks. The ones worth porting, in
roughly increasing order of effort:

### 6.1 True 2x (HiRes) cel rendering

Opera's "HiRes CEL Rendering" renders cels at 2x into a 2x framebuffer
(`opera_high_resolution`): the cel engine scales quad coordinates by 2
(`xA_ >>= (16 - hires_)`), and the VDL display has separate `_hires` line
renderers per pixel format. The VRAM stays 1 MB (640x480x2 = 614 KB fits). Opera
notes a significant performance cost.

This is different from the core's current 640x480 output, which pixel-doubles
the 320 render. True 2x would give finer cel edges and finer 3D-model silhouettes
at the cost of 4x the pixel work. On the FPGA this means a 640-wide render path
through the cel engine and a 640-wide VRAM framebuffer; the DE10-Nano has the
block RAM for the current 448 KB VRAM split, so a full 640-wide render buffer
needs care (the SDRAM-VRAM approach in this branch is the natural place to put
it). Worth a feasibility spike before committing.

### 6.2 CPU overclock

Opera's "CPU Overclock" scales the emulated ARM60 from 0.5x (6.25 MHz) to 4.0x
(50 MHz) around the stock 12.5 MHz, and derives the timer and scanline cycle
counts from the new frequency (`opera_clock.c`). It "dramatically improves frame
rates in many games" but can glitch some titles.

On the MiSTer core the CPU runs off `CLK_DIV` (a divide of `clk_sys`), so an
overclock means either raising `clk_sys` (limited by the FPGA and the timing
closure) or running the ARM at a higher clock-enable ratio. The cel engine pace
(`CE_R`) and the timers would need to stay at the real rates or scale
deliberately; Opera scales timers with the CPU but keeps the MADAM pace on its
own cycle base. A faithful port would scale the CPU and timers together and
leave the cel engine at hardware rate, then test per game.

### 6.3 Increased memory (DRAM / VRAM capacity)

The core already has an experimental DRAM-size option (`status[21:20]`,
commit `3ec27de`): 2 MB+1 MB, 4 MB+1 MB, 8 MB+1 MB, and a 14 MB+2 MB case
marked `//??`. Opera's "Memory Capacity" goes further: 2/4/8/15 MB DRAM crossed
with 1/2 MB VRAM, explicitly "intended for compatible homebrew; non-stock
capacities require compatible BIOS and software", and marked experimental.

Porting a fuller capacity option (especially 2 MB VRAM, and the larger DRAM
sizes) would help homebrew and a few titles that probe for more memory. The
SDRAM-VRAM branch already moves all 1 MB of VRAM into the SDRAM module, so a
2 MB VRAM option has a natural home there. Needs a compatible BIOS or a
memory-detect patch in the games.

### 6.4 CD speed

Opera's "CD Speed" runs the emulated drive from unbounded down to 1x, up to 32x
(4800 KB/s), stock 2x, warning that above 16x it "can expose timing issues".
The fork already models real 2x drive speed and head-move time for accuracy.
An optional faster-than-real speed is a quality-of-life feature for loading,
but it trades accuracy away and can break titles that wait on the drive. Worth
an off-by-default OSD option, not a default.

### 6.5 Other Opera options worth considering

- MADAM matrix engine "Software" mode: Opera lets some games run the matrix
  engine on the ARM instead of the hardware MADAM, because a few titles run
  faster that way. An OSD toggle for the same would be cheap to add.
- Fixed RNG seed (`opera_random_seed`): repeatable behaviour for testing and
  tool-assisted runs. The core has RandSeed/RandSample now; exposing a fixed
  seed in the OSD would help debugging.
- Debug/kprint output (`opera_kprint`): the 3DO debug port printed to a
  terminal, useful for homebrew. The core has a UART_TXD pin currently tied to
  0; routing the debug port out would be a small change.
- Region/mode select (NTSC / PAL1 / PAL2): the fork has PAL via the FZ-10 (E)
  BIOS; an explicit region option would round it out.
- VDLP pixel format (0RGB1555 / RGB565 / XRGB8888) and "bypass CLUT": the core
  outputs through the MiSTer scaler; a bypass-CLUT fast path is an Opera-ism
  that may not map cleanly, but the pixel-format choice could matter for
  capture setups.

---

## 7. Suggested order of work

1. Finish the grid C shear measurement (section 1.1): get the capture card
   working, read the phase counters, attribute the ~2900 us, patch
   `MADAM_SE.sv`. This is the single biggest accuracy win left.
2. Close the remaining ARM6 correctness gaps (section 2), starting with the
   unaligned LDR/SWP rotation, which is the one upstream lacks.
3. Land the open CLIO/DSP/CD fixes upstream (section 3) if not already merged.
4. Feasibility spike for true 2x cel rendering (section 6.1), then decide.
5. Memory capacity and overclock options (sections 6.2, 6.3) as OSD features,
   off by default, tested per game.
6. Quality-of-life: CD speed option, kprint output, fixed RNG seed
   (section 6.4, 6.5).

Accuracy first (items 1-3), features second (items 4-6). The feature work is
much cheaper on an FPGA than in a CPU emulator, but it is only worth doing once
the accurate path is solid, so that the fast path is a known deviation rather
than a mystery.