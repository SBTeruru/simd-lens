# SIMD Lens

Shows in the editor which loops the compiler vectorized, and which hot loops it did not.

SIMD Lens reads `simd-lens.json`, written by `simd-lens-cli` from the compiler's optimization records
(Clang, Intel icx / icpx) and, optionally, a VTune or `perf` profile.

## What you see

- **Green**: the loop was vectorized.
- **Yellow**: the loop was not vectorized.
- **Blue, half-filled circle**: only some instances of the loop were vectorized (for example, one template
  instantiation vectorized and another did not).
- **Red**: a loop that was not (fully) vectorized and takes at least `simdLens.hotspotThresholdPercent` of
  the CPU time. A half-filled red circle marks a hot loop that was partially vectorized. This needs a
  profile.
- **Faded**: the source changed after the build, so the data may be out of date.

Hover over the loop keyword (`for`, `while`, `do`) to see the compiler's reason, the vector width and
the CPU time. The status bar shows the share of loops that vectorized, and of hot loops that did.
**SIMD Lens: Show Missed Vectorizations** lists the entries that were not vectorized, hottest first.

## Requirements

- **A compiler that writes optimization records**: Clang (tested with 18, 22 and 23), or Intel oneAPI
  `icx` on Windows / `icpx` on Linux (tested with 2026.2). GCC and MSVC are not supported.
- **Optionally, a profile** to find hot loops: Intel VTune Profiler or Linux `perf`.

`simd-lens-cli`, which turns the records into `simd-lens.json`, is bundled for Windows x64 and Linux x64
(including WSL and Remote - SSH). On other platforms, build it from the
[repository](https://github.com/SBTeruru/simd-lens) and set `simdLens.cliPath`.

## Setup

1. Configure your project with optimization records, without editing it, using
   [`cmake/simd-lens-records.cmake`](https://github.com/SBTeruru/simd-lens/blob/main/cmake/simd-lens-records.cmake):
   ```bash
   cmake -B build -DCMAKE_PROJECT_INCLUDE=<path>/simd-lens-records.cmake ...
   ```
   No `-g` is needed. On Windows the module also links a PDB, which VTune needs to find source lines.
2. Build. When the build writes records under `build/`, the extension runs `simd-lens-cli` and shows the
   result. Set `simdLens.buildDirectory` if your build directory is elsewhere, and run
   **SIMD Lens: Run simd-lens-cli** to update by hand.
3. Optional: to show hot loops, set `simdLens.vtuneCsv` (or `simdLens.perfReport`) to a profile. The
   [repository README](https://github.com/SBTeruru/simd-lens#using-it-on-your-project) has the
   profiler commands.

If your build already runs `simd-lens-cli` itself, set `simdLens.autoRun` to `false`.

## Settings

| Setting | Default | |
|---|---|---|
| `simdLens.autoRun` | `true` | Run `simd-lens-cli` when a build writes optimization records. |
| `simdLens.buildDirectory` | `${workspaceFolder}/build` | Where the records are. |
| `simdLens.jsonPath` | `${workspaceFolder}/build/simd-lens.json` | Where `simd-lens.json` is written and read. |
| `simdLens.cliPath` | (bundled) | `simd-lens-cli` to run, if not the bundled one. User settings only. |
| `simdLens.vtuneCsv`, `simdLens.vtuneLoops` | | VTune CSVs passed to `simd-lens-cli` (`--vtune-csv`, `--vtune-loops`). |
| `simdLens.perfReport`, `simdLens.perfScript` | | perf output passed to `simd-lens-cli` (`--perf-report`, `--perf-script`). |
| `simdLens.hotspotThresholdPercent` | `5` | CPU share at which a loop counts as hot (red). |
| `simdLens.hideColdWarnings` | `false` | With a profile, hide yellow markers of loops below the threshold. |
| `simdLens.showSlpMissed` | `false` | Show missed straight-line (SLP) vectorizations. Clang reports one for almost every line. |
| `simdLens.problemsSeverity` | `information` | How entries appear in the Problems panel: `information`, `warning` (hot loops only) or `off`. |
| `simdLens.problemsScope` | `hotAndOpenFiles` | Which entries appear in the Problems panel: hot loops of every file plus all entries of open files, `all`, or `hot`. |
| `simdLens.enabled` | `true` | Turn the markers on or off (**SIMD Lens: Toggle Markers**). |
