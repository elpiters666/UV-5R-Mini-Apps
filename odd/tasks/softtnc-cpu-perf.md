# Soft TNC CPU optimizations in our fork

Objective: replicate Soft TNC 0.93 from upstream/main into our fork and apply behavior-preserving CPU optimizations to the demodulation and tick paths.
Branch: feat/softtnc-cpu-perf. Delivery strategy: ask-on-risk. Test runner: firmware 1.0.28 WebAssembly app builder/emulator plus a host demod equivalence check.

## Specs

- S1 (replicate app): Bring the complete `softtnc` app from `upstream/main` (`softtnc/softtnc.c`, `softtnc/softtnc_ble.c`, `softtnc/softtnc_ble.h`, `softtnc/manifest.json`, `softtnc/softtnc.png`) into our fork verbatim so work is independent of the original repo. "sino, replicalo y trabajemos independientemente del repo original, para luego llevarlo alli si hay alguna sugerencia valida y probada."
- S2 (CPU optimizations): Apply CPU optimizations to `softtnc/softtnc.c` without changing observable behavior, protocol, UI, stored record or memory footprint: remove the duplicate energy recomputation in the dual-demodulator slice decisions, reduce repeated tick-rate lookups and 64-bit divisions in `drain()`/`tick()`, and avoid a duplicate division/modulo in the DAC tap ISR. "En este fork en nuestro repo, aplica las optimizaciones de CPU"
- S3 (verification evidence): Build the app against firmware 1.0.28 with the local Node/WebAssembly app builder, run a host equivalence check showing the optimized demodulator produces the same decisions/frames as the baseline, and open/exit the app in the emulator. Record evidence; do not push or open a PR yet.

## Tasks

- T1 [S1] replicate baseline `softtnc/` from `upstream/main` verbatim: inline, done (commit e2012dd; all five blobs match upstream/main hashes)
- T2 [S2] CPU optimizations in `softtnc/softtnc.c` (cached energies, fewer 64-bit divides/lookups, single DAC divmod): inline, done (commit c611db8)
- T3 [S3] verify build, demod equivalence and emulator open/exit; record evidence: inline, partially done (build + host equivalence pass; emulator blocked by missing pi32v2 llvm-nm toolchain on this host)

## Log

- L1 (user, 2026-12-31): "lo tenemos en nuestro fork de aplicaciones este codigo? sino, replicalo y trabajemos independientemente del repo original, para luego llevarlo alli si hay alguna sugerencia valida y probada. En este fork en nuestro repo, aplica las optimizaciones de CPU"
- L2 (analysis): upstream/main has softtnc 0.93; origin had none. Flash writes are settings-only (8 B, TW02, 5 s storage gap). CPU hot path is `tw_dual_sample` (2 AFSK demods + 4 tone slices); `tw_slices` recomputes the energies `AFSK_Sample` already evaluated (about one third of the multiplies per paired sample). `drain()`/`tick()` do repeated 64-bit divisions and `SYSTEM_TicksPerSec()` calls; `dac_tap()` divides and takes modulo by the same runtime divisor.
- L3 (T1): imported softtnc 0.93 verbatim from upstream/main into `softtnc/` on `feat/softtnc-cpu-perf`; `git hash-object` matches upstream blobs for all five files; commit e2012dd. origin had no softtnc on any branch.
- L4 (T2): added `tw_afsk_sample` (radio/afsk.c AFSK_Sample logic with the two energies returned), passed them to `tw_slices` so the slice decisions no longer recompute `energy()`; changed `drain()` to compute the 10000-unit time once and one 64-bit quotient/remainder from `SYSTEM_TicksPerSec()` instead of repeated lookups/divisions; changed `dac_tap()` to one division with subtraction remainder. No behavior, protocol, UI, storage or RAM layout change. Commit c611db8.
- L5 (T3): host equivalence (`/tmp/opencode/softtnc-test/equiv_host.c`, gcc -O2 -Wall -Wextra -Werror against firmware 1.0.28 radio sources) passed: `tw_afsk_sample` matches AFSK_Sample state and energies bit-for-bit for 30000 samples at fs=24000 and fs=12000 (3 and 6 frames decoded), and the drain ms/remainder rewrite matches the old expressions over 200000 random cases; `node tests/oldapps_emu.mjs --only softtnc` built the app against 1.0.28 (17444 bytes vs baseline 17496 bytes, 52 bytes smaller); emulator launch blocked on this host by missing pi32v2 `llvm-nm` (PI32V2_TOOLS/E:/toolchains). No push or PR.
