# simd-lens

Shows in VS Code which loops the compiler vectorized, and which hot loops it did not.
Combines Clang / `icpx` optimization records (`*.opt.yaml`) with Intel VTune hotspots.
See [docs/SPECIFICATION.md](docs/SPECIFICATION.md).

## Quick start (Milestone 1)

```bash
# CLI, unit tests and the sample (the sample's POST_BUILD writes build/simd-lens.json)
cmake --preset clang
cmake --build --preset clang
ctest --preset clang

# Extension
cd extension
npm install
npm test
```

Then open this repository in VS Code and press F5 (**Run SIMD Lens extension**). The Extension
Development Host opens the `samples/` folder by itself, because VS Code cannot open the same folder in
two windows. Open `vector_bench.cpp` there. `samples/.vscode/settings.json` points the extension at
`build/simd-lens.json`.

To try the VTune view without a profile, configure with
`-DSIMD_LENS_SAMPLE_VTUNE_CSV=samples/hotspots.synthetic.csv`. That CSV contains made-up numbers.

## Using it on your project

1. Compile with `-O3 -march=native -gline-tables-only -fsave-optimization-record=yaml`.
2. Run `simd-lens-cli --workspace <repo> --build-dir <repo>/build --clean-yaml`
   (or add it as a `POST_BUILD` command).
3. Optional: add a profile so that hot loops which did not vectorize are shown in red. Hot means at least
   `simdLens.hotspotThresholdPercent` of the CPU time. Use one of:
   - VTune: `vtune -collect hotspots -r <result> -- <app>`, then
     `vtune -report hotspots -r <result> -group-by=source-line -format=csv -csv-delimiter=comma -report-output hotspots.csv`,
     then `--vtune-csv hotspots.csv`. On Windows, also link with `-g` so that a PDB is written.
   - perf: `perf record -e cpu-clock -F 999 -o perf.data ./app`, then
     `perf report -i perf.data --stdio --no-children --sort srcline -F overhead,sample,srcline --percent-limit 0 --addr2line-style=addr2line > perf.txt`,
     then `--perf-report perf.txt`
4. The extension picks up `${workspaceFolder}/build/simd-lens.json`. You can change this with `simdLens.jsonPath`.
