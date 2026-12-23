# Performance

Measurements for SynthyBoy, from the desktop benchmark to the MPC Key 61 and XL. Every number on a topic page has its evidence next to it: a measurement with its device, date and method, a source that was opened, or a test in the repository.

## Where to look

| Page | What it covers |
| :--- | :--- |
| [Measurement table](https://github.com/Safian/SynthyBoy/blob/main/docs/measurements/README.md) | Every number as a linkable row (`m-001` …): device, condition, method, evidence |
| [Measurement rules](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/measurement.md) | A/B/A runs, drift, spread, what a number is worth |
| [Key 61 and XL platform](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/platform-key61.md) | CPU, memory and cores of the two devices; what is fast and slow on the Cortex-A17 |
| [FX cost budget](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/fx-budget.md) | Per-effect cost on the Key 61 and how the budget admits effects |
| [MPC display pipeline](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/mpc-display.md) | The host's display path, page-loading latency and the plugin's overlay |
| [Vector paths](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/vector-paths.md) | Each NEON path, its scalar reference and its bit-identity test |
| [Denormals](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/arm-denormals.md) | Flush-to-zero protection on ARM32 and AArch64 |

The desktop benchmark below measures a different workload and serves as a development check, not as a device result.

## Desktop benchmark

Use the [native development build](https://github.com/Safian/SynthyBoy/blob/main/CONTRIBUTING.md#build-and-test).

`bench/bench_engine.cpp` (`synthyboy_bench`, built with `SYNTHYBOY_BUILD_TESTS`): renders `--seconds` of audio (after one
second of warm-up) in blocks of `--block` frames through an engine, with `K` held notes (keys spread over five octaves,
velocities 0.6 .. 1.0) that are released and retriggered every second, and measures the time spent inside `IEngine::process()`
for every block (`std::chrono::steady_clock`). Real-time factor = audio seconds / seconds in `process()`. It prints the requested
configuration (K voices, everything else at full quality) and one run per [quality tier](QUALITY.md) for two patches. Nothing is asserted.

* **default patch**: the table's defaults: one saw oscillator, one voice, filter 1 (Digital, 12 kHz), master -12 dB, no effects.
* **heavy patch**: three oscillators (saw, square, saw-to-square with the Vocode morph) with 7 unison voices each, two filters in series
  (Ladder + Analog), three LFOs and one envelope routed through the modulation matrix (5 slots), all nine effects on. The low tier limits unison and applies the FX budget.

```sh
build-dev/bench/synthyboy_bench --seconds 10          # both patches (--patch default | heavy | both)
```

The desktop defaults are 44.1 kHz, 128 frames per block and flush-to-zero on supported architectures.

## Device measurement protocol (`synthyboy_tier_bench`, `synthyboy_pmu_probe`)

The options of `bench/tier_bench.cpp` are listed by `--help` and the CSV columns are written by `--csv` (41 columns: configuration and timings, run health, hardware counters, cache coldness); both are read from the source, not repeated here. What a run needs:

- **Read-only probe first**: kernel, online and isolated CPUs, governor, thermal zones, the RT throttle (`sched_rt_runtime_us` / `sched_rt_period_us`), `perf_event_paranoid`, `CONFIG_PERF_EVENTS` and `CONFIG_SCHEDSTATS`, and the scheduling of the host's audio threads. The measuring thread is pinned to an isolated core (`--core`), optionally under `SCHED_FIFO` (`--rt N --rt-require`), with `--rt-gap` (default 12 ms every 64 blocks) so the kernel RT throttle never stalls it. Never stop the host process on the XL while a project is open.
- **A run is valid or it is dropped** (`valid = 0`, never averaged in, gate exit code 3 `GATE-INVALID`): `stall` (a block over 12 budget blocks), `run-delay` (run queue wait over 0.2 % from schedstat), `freq` (clock dropped by more than 2 %), `majflt` (major page faults while timed), `temp` (over 80 C). An invalid run is repeated up to `--retry-invalid` times.
- **Noise floor**: an A/A run of two copies of one binary in ABBA order, 20 passes (10 pairs), accepted when the 97.9 % interval of the paired ratio lies inside [0.99, 1.01] for at least 11 of 12 loads; otherwise `min-gain` is raised to the measured half-width.
- **A/B comparison**: `A B B A ...`, every pass a fresh process, K = 10 pairs, the ratios' order-statistic interval [rho(2), rho(9)] covers 97.9 %. With min-gain g (0.01 or the noise floor): `GAIN` when rho(9) < 1 - g, `REGRESSION` when rho(2) > 1 + g, otherwise `NO-CHANGE-PROVEN`. A gain is claimed only when both the milliseconds and the PMU cycles show it. The rules for what a number is worth are in [Measurement rules](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/measurement.md).
- **Hardware counters** (`--pmu compute|cache`): valid when `pmu_scaling == 1.000` (no multiplexing); the read overhead (median block with and without `--pmu`) must stay within one point. If block time drifts between days but `cycles_mean` does not, the cause is the CPU clock; if both drift, memory layout or caching changed.
- **Regression gate**: a 3-pass run against a 5-pass baseline fails when p99 or median rise above `base * (1 + max(0.03, 2 * spread)) + 0.5` points, the max block above `base * (1 + max(0.10, 2 * spread)) + 2.0` points, blocks over 100 % above `base * 1.2 + 2`, `rss_kb` above `base * 1.05`, any major fault, or any new minor fault after warm-up.
- **Loads**: `worst` (3 oscillators x 16 unison, morph, warp, 9 effects), `heavy` (`bench/heavy_patch.h`), `basic` (the table default: one saw oscillator, one digital filter, 32 voices), `dist:<type>`, `warp:<type>:<amount>`, or a factory preset by name or path; `SET12` is the 12-load suite (synthetic extremes plus factory presets of pads, basses, leads and vocal sounds), `SET6` the quick one. `--modules` measures every module's cost as `median(case) - median(basic)`.
- **Cross build, A/B/A and test reports on a device**: `scripts/device-bench.py` (`--help`): `build ARCH OUT TARGET...` cross builds the bench and test targets (static libstdc++, dynamic glibc like the plugin), `run DEVICE OUT --bin NAME=FILE --abba LABEL BIN ROUNDS ARGS_A ARGS_B` takes the device lock, stages the binaries and `content/` under `/tmp/measure-round` of the device, runs A B A per round, writes one output file per run and removes the stage, `summary DIR LABEL...` gives the A and B ranges and whether every A lies on one side of every B. The savings that exist as switches (`core/include/synthyboy/measure_switch.h`) are switched off by `synthyboy_tier_bench --no-sw MASK`.
- **Key 61 note-on comparison**: the note-on burst runner (`run-noteon-burst.sh LABEL BASELINE_BINARY CANDIDATE_BINARY`, kept with the device evidence outside this repository) stages the content once, holds one device lock and runs baseline, candidate, baseline.

## Assembly and display optimisation evidence

The [MPC Plugin Optimize](https://github.com/anthonytheinventor/mpc-plugin-optimize) methodology uses instruction counts to locate candidates and physical device timings to verify them. Use its port-specific guidance with the existing SynthyBoy bench instead of replacing the engine harness. The sparse modulation-amount clear and reusable GPU frame scratch are described in [voice control](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/voice-control.md#sparse-modulation-amount-accumulators) and [display path](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/mpc-display.md#cached-gpu-frame-scratch). The host tests verify behaviour, not a device speedup.

`python3 scripts/dsp-assembly-audit.py --binary <arm-object-or-plugin> --objdump <target-objdump>` produces a JSON inventory of divides, square roots, libm calls and stack accesses by demangled function. It also accepts `--disassembly <file>` and `--filter <substring>`. The counts identify static candidates only; stack accesses are not necessarily spills, and the ranking does not measure frequency or execution time.


## Developer-only live diagnostics

Build the MPC shell with developer logging enabled (the normal development configuration in the [MPC build guide](https://github.com/Safian/SynthyBoy/blob/main/docs/MPC.md#build)). Create the `synthyboy-perf-debug` flag in the kit temporary directory (normally `/tmp`) to enable live diagnostics; remove it to stop. The existing `synthyboy-overlay-status.txt` report refreshes the flag and publishes each live instance's callback block count, last/peak deadline utilisation in permille, count of callbacks exceeding their own audio deadline, newest active voice count, and prepared content size estimate (not total instance memory). These are callback wall times, **not** host CPU percentages or confirmed audible dropouts. The counters are lifetime counters for each instance and the status file is a diagnostic snapshot, not a coherent trace across instances. No clock reads for this feature occur while the flag is absent; the public release omits the code.

A dedicated section-timing development build (`-DSYNTHYBOY_SECTION_TIMING=ON`) additionally publishes last-block exclusive microseconds for the existing oscillator-path, filter, modulation and FX section IDs. It also reports inclusive oscillator A–D render durations separately (do not sum these with exclusive section totals). Totals are render-thread local; snapshots leave the callback through lock-free atomics. This build includes timing overhead even when the live report is disabled. Use the existing `--modules`, `--sections` and PMU tools above for calibrated cost comparisons. Host RSS, system load, GPU frequency and load percentage (device node discovered by the same read-only lookup as the clock hint; load comes from the Rockchip devfreq `load` node, or -1 when unavailable) and overlay diagnostics remain in the same status report; they are system/process metrics, not per-plugin total RAM or GPU utilisation. No sound or quality settings are changed by the debugger. The host fixture `performance_debug_host` checks counter arithmetic and instance lifetime; device overhead is unmeasured.
