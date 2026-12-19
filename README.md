# simd-lens

Shows in VS Code which loops the compiler vectorized, and which hot loops it did not.
Combines Clang / Intel `icx`/`icpx` optimization records (`*.opt.yaml`, and `*.optrpt` for icx/icpx)
with VTune or perf hotspots.
See [docs/SPECIFICATION.md](docs/SPECIFICATION.md).
The extension is on the
[Visual Studio Marketplace](https://marketplace.visualstudio.com/items?itemName=sbteruru.simd-lens).

## Quick start

```bash
# CLI, unit tests and the sample (the simd-lens-json target writes build/simd-lens.json last)
cmake --preset clang
cmake --build --preset clang
ctest --preset clang

# Extension
cd extension
npm install
npm test
```

With Intel oneAPI on Windows, use the `icx` preset (CMake cannot drive `icpx` there). Run it from a
shell with the Visual Studio environment (`vcvars64.bat`) and with oneAPI's `compiler\latest\bin` on
`PATH` and `compiler\latest\lib` on `LIB`, or after oneAPI's `setvars.bat`. On Linux, use the `icpx`
preset after `source /opt/intel/oneapi/setvars.sh` (the `icx` driver there does not link the C++
standard library).

Then open this repository in VS Code and press F5 (**Run SIMD Lens extension**). The Extension
Development Host opens the `samples/` folder by itself, because VS Code cannot open the same folder in
two windows. Open `vector_bench.cpp` there. `samples/.vscode/settings.json` makes the extension read
the records in `build/` and write its own report, `build/simd-lens-ext.json`, with
`samples/hotspots.synthetic.csv` as the VTune profile, so that hot loops show up in red. That CSV
contains made-up numbers. The `simd-lens-json` target, which CI checks, still writes
`build/simd-lens.json` without a profile (add `-DSIMD_LENS_SAMPLE_VTUNE_CSV=<csv>` to give it one).

## Installing the extension

Install **SIMD Lens** from the
[Visual Studio Marketplace](https://marketplace.visualstudio.com/items?itemName=sbteruru.simd-lens):
search for `SIMD Lens` in the Extensions view, or run

```bash
code --install-extension sbteruru.simd-lens
```

The extension bundles `simd-lens-cli` for Windows x64 and Linux x64 and runs it after each build (see
[Using it on your project](#using-it-on-your-project)). On other platforms, build the CLI from this
repository (see [Quick start](#quick-start)) and set `simdLens.cliPath`.

To try a version that is not released yet, build the `.vsix` yourself:

```bash
cd extension
npm install
npm run package          # writes simd-lens-<version>.vsix
code --install-extension simd-lens-<version>.vsix
```

CI (GitHub Actions) also builds the `.vsix` on every push to `main` and every pull request: download it
from the run's **simd-lens-vsix** artifact. CI builds and tests the CLI with Clang on Ubuntu and Windows,
checks the sample's `simd-lens.json`, and runs the extension's tests.

## Using it on your project

1. Build your project optimized as usual (for example `-O3 -march=native`, or `/O3 /QxHost` for icx on
   Windows) and let `cmake/simd-lens-records.cmake` add the record options, without editing the project.
   In VS Code, run **SIMD Lens: Enable for This CMake Project**: with CMake Tools it sets
   `cmake.configureSettings` to include the module that the extension bundles, and configures. Otherwise
   pass the module yourself:
   ```bash
   cmake -B build -DCMAKE_PROJECT_INCLUDE=<simd-lens>/cmake/simd-lens-records.cmake ...
   ```
   It adds `-fsave-optimization-record=yaml` for Clang. For Intel icx/icpx it also adds
   `-qopt-report=3`, because their YAML record has no loop vectorization results and only the `.optrpt`
   report has them. icx on Windows writes both files to the working directory, and icpx names the report
   after the source; the module names them after each object instead, so that `--clean-yaml` can tell
   whether they are current.
   You do not need `-g`: Clang turns on line tables by itself when it writes a record. On Windows the
   module also adds `-gline-tables-only` and links with `/DEBUG`, because VTune reads source lines from
   the PDB (it leaves out `-gline-tables-only` in Debug and RelWithDebInfo, and when `CMAKE_<LANG>_FLAGS`
   already asks for debug info). Pass `-DSIMD_LENS_PDB=OFF` to turn that off.
2. Build. When the build writes records under `simdLens.buildDirectory` (default
   `${workspaceFolder}/build`), the extension runs its bundled `simd-lens-cli` and shows the result.
   Outside VS Code, run `simd-lens-cli --workspace <repo> --build-dir <repo>/build --clean-yaml` yourself,
   or add it as a custom command whose output is `simd-lens.json` and which depends on your targets
   ([docs/SPECIFICATION.md §7](docs/SPECIFICATION.md)); then set `simdLens.autoRun` to `false`.
3. Optional: add a profile so that hot loops which did not vectorize are shown in red. Hot means at least
   `simdLens.hotspotThresholdPercent` of the CPU time. Use one of:
   - VTune: `vtune -collect hotspots -r <result> -- <app>`, then
     `vtune -report hotspots -r <result> -group-by=source-line -format=csv -csv-delimiter=comma -report-output hotspots.csv`,
     then set `simdLens.vtuneCsv` to `hotspots.csv` (or pass `--vtune-csv hotspots.csv` to the CLI). On Windows this needs the PDB that the module above links; without
     the module, compile with `-gline-tables-only` and link with `/DEBUG`.
     The line-based CSV only has the time spent in each line itself, so a loop that calls a function
     which is not inlined misses that time. To include it, also export the loop tree and pass it with
     `simdLens.vtuneLoops` (`--vtune-loops`):
     `vtune -report top-down -r <result> -loop-mode=loop-and-function -show-as=values -format=csv -csv-delimiter=comma -report-output vtune-loops.csv`.
     The hover then shows `incl. callees` next to the percentage.
   - perf: `perf record -e cpu-clock -F 999 -o perf.data ./app`, then
     `perf report -i perf.data --stdio --no-children --sort srcline -F overhead,sample,srcline --percent-limit 0 --addr2line-style=addr2line > perf.txt`,
     then set `simdLens.perfReport` to `perf.txt` (`--perf-report perf.txt`).
     To include the time of the functions a loop calls, record call stacks and pass them with
     `simdLens.perfScript` (`--perf-script`) in place of `simdLens.perfReport` (this needs `kernel.perf_event_paranoid` at 1 or lower):
     ```bash
     perf record -e cpu-clock -F 999 --call-graph dwarf -o perf.data ./app
     printf '[addr2line]\n\tstyle = addr2line\n' > perf-addr2line.cfg
     PERF_CONFIG=perf-addr2line.cfg perf script -i perf.data -F ip,sym,srcline > perf-stacks.txt
     ```
4. The Problems panel lists hot loops of every file and, for files open in a tab, all missed loops.
   Set `simdLens.problemsScope` to `all` to list every missed loop of the project.
5. The extension writes and reads `${workspaceFolder}/build/simd-lens.json`. You can change this with
   `simdLens.jsonPath`.
