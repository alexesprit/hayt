# Apple 10 render tile autotuning

The [cache policy follow-up](apple10-tile-cache-policy.md) documents the current capacity, admission, retention, cache path, and runtime controls. Measurements on this page used the original 256-entry, four-way cache.

Hayt can learn which tile dimensions suit recurring Metal 4 render passes as they occur in gameplay. Each occurrence encodes one render pass. The experiment is disabled by default and is currently admitted on Apple 10 GPUs with Metal 4. The standalone measurements use one 20-core M5 Pro on macOS 27.3.1.

Upstream main was fetched before implementation and remained at `1a88970`. The recent commits, open and merged PRs, and issue searches showed the fixed Apple 9 table and rotating forced-size survey, with no equivalent tuner or learned cache. The earlier Apple 10 work supplied the pass scanner, manual encoder A/B path, and comparative Metal 4 workloads. [Fetched upstream main](https://github.com/dartersfloss/hayt/commit/1a88970856b26f302bbaf29617f97246f209a0a6863) · [Earlier Apple 10 study](apple10-tile-selection.md)

## Modes and admission

| `HAYT_METAL_TILE_TUNE` | Behavior |
| --- | --- |
| `off` | Ordinary Hayt tile selection. This is the default. |
| `learn` | Load compatible evidence, sample eligible recurring classes, apply choices with comparative support, and write research statistics. |
| `use` | Load compatible evidence and apply choices supported by it. The tuner allocates no counter heap, writes no GPU timestamps, and opens the cache read-only in this mode. |

The baseline is the existing Hayt table decision for that pass, or driver selection on a miss. Each admitted class compares driver selection and the three explicit dimensions, 32×32, 16×16 and 32×16. A class whose baseline is already an explicit size still compares driver selection separately. The manual Apple 10 experiment, the broad tile survey, and GPU timing levels that split encoders take precedence over the autotuner. Ordinary level-one GPU timing can run independently, although the clean autotuning setup keeps it off.

The class key records exact target dimensions, native formats in all color slots and the depth/stencil slots, effective load/store actions, sample count, baseline and candidate mask. It also records bit-length buckets for draw count, known instances, submitted vertex/index work, and the maximum indirect record count. Pipeline sequence identity uses the existing Metal 4 render PSO deduplication keys plus depth/stencil state, raster state and draw-kind flags. Shader and blend changes that affect those identities create different classes. Handles and object pointers stay in the current metadata walk. They are absent from the cache. Indirect draw counts and fragment coverage remain estimates. Using buckets for dynamic work preserves more samples per class than exact per-draw counts.

This first experiment accepts 2D single-sample attachments in the measured color and depth/stencil format set, with a nominal attachment budget of at most 48 bytes per sample. It supports common 1× MRT, postprocessing and depth-only passes. The byte calculation is a conservative compatibility filter and does not model physical tile memory. MSAA, layered or memoryless attachments, custom tile storage, raster-rate maps, unknown pipeline identities, unusual viewport layouts, split or merged passes, pass barriers and queries keep baseline sizing. Eligible indirect render work contributes its known record bound, and indirect compute keeps baseline. [Descriptor and format gate](../../bridge/metal/tile-tune-metal.h) · [Render stream classifier](../../bridge/metal/tile-tune-pass.h) · [Apple Metal feature tables](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf#page=9)

## Learning and measurement

After 12 visits to a class, learning can sample one naturally occurring arm at a time. Each comparison round uses a newly shuffled order and must finish within three seconds. There is at most one tuning probe per submission and at least two milliseconds between probe admissions in the process. A busy counter pool, incomplete round, or stale completion cannot advance the comparison. Recent or established classes get retention priority in a fixed 256-entry, four-way cache. A class with a baseline faster than 8 µs is probed only at long intervals. Settled classes start auditing after 32 visits, with successive audit intervals rising to 256 visits.

The tuner writes two timestamps around a sampled encoder using the existing Metal 4 counter-heap infrastructure. A submission with zero tuning probes and ordinary profiling disabled never needs a heap for tuning. A sample needs successful submission feedback, a valid monotonic interval, a recognized encoder-reported tile size and a duration consistent with its command buffer envelope. If the driver reports the same dimensions as an explicit arm, that explicit arm is a control. The tuner discards the round when that control and baseline differ by more than 25%, and otherwise uses their geometric mean as the reference. The same-dimension arm cannot be promoted. When the reported dimensions differ, implicit and explicit sizing are compared separately. Large outlier ratios and very short baseline intervals are excluded from decision-making. [Metal 4 timestamp command semantics](https://developer.apple.com/documentation/metal/mtl4commandbuffer/writetimestamp%28counterheap%3Aindex%3A%29)

Selection requires eight accepted rounds, a mean absolute gain exceeding 2 µs, and an upper confidence margin on the paired log ratio below a 5% improvement threshold. The margin uses 2.5 standard errors as a conservative heuristic for dependent gameplay samples. Effective history is aged after 32 rounds. Three consecutive accepted rounds with the preferred arm more than 8% slower trigger baseline fallback and restart the comparison. A change in the driver-reported baseline dimensions resets evidence. A failed Metal 4 submission suspends tuning and returns future passes to baseline for the rest of that process. In a learning session, evidence for active choices and pending samples is cleared before persistence.

Boundary timestamps can reduce overlap with adjacent work. Matching the workload and sampling close together reduces bias from scheduling and clocks, while the control catches some residual variation. GPU timestamps still measure the instrumented encoder interval. The first gameplay validation needs separate whole-frame sessions with tuning probes disabled. The standalone sweep's coarse same-arm comparison against nearby unprofiled submissions saw median additional command-buffer intervals of 20–50 µs across five representative cases. This includes scheduling and timing overhead, and is unsuitable as a fixed subtraction. Periodic logs separately estimate CPU time spent in completion accounting.

## Persistence and observability

The original bridge stored `render-tile-tuning.json` in the resolved, external Metal pipeline cache directory. The current bridge keeps that file as a read-only seed and saves compatible evidence in `render-tile-tuning-compact.json`. A typical namespace stores it beneath `Hayt-data/cache/experiments/<namespace>/shared/metal/hayt/cache/metal-cache-m4-*/`. The cache location is printed when the tuner starts. For a supported learning session, a sibling `render-tile-tuning.lock` gives one process exclusive write access. Contended writers use read-only mode. A disabled Metal cache also disables the autotuner.

The cache is bounded to 256 entries and 1 MiB. Updates use atomic replacement on a serial utility queue, at most every 30 seconds and on orderly exit. A stopped process can lose recent observations while leaving the previous complete file readable. Incompatible headers, malformed rows and unfinished rounds are ignored. Compatibility covers the cache schema and policy, GPU family and device name, Mac model, macOS build, and the Metal compiler/archive variant. Workload identity is per row. Route, save snapshot, frame cap and other unrelated profile settings are absent from the compatibility string.

The JSON file is also the detailed export. Its column headers describe the arrays.

| Field | Meaning |
| --- | --- |
| `compatibility`, `schema`, `sides` | Cache compatibility, schema version, and the mapping from numeric arm IDs to sizes. |
| `classes[].key` | The exact class key described by `key_columns`. Formats are native `MTLPixelFormat` numbers, with eight color slots followed by depth and stencil. The action word has three bits per slot, two for Metal's load enum and one for store. Work buckets encode bit lengths, with zero for no work. |
| `classes[].arms` | Candidate statistics in side order. `valid`, `rejected` and `sum_us` describe raw intervals. `paired_log_ratio`, `paired_m2` and `mean_gain_us` summarize accepted rounds. Convert log ratios with `100 * (exp(ratio) - 1)`. |
| `preferred`, `settled`, `baseline_observed`, `control` | The last live decision, confidence state, encoder-reported baseline side, and applicable same-dimension control. Control value 4 means absent. Loading derives a reusable choice from the saved confidence evidence. A recently favored trial can return to baseline if the latest evidence is inconclusive. |
| `rounds`, `evidence`, `discarded_rounds`, `cheap_rounds`, `regressions` | Accepted rounds, effective aged sample count, rejected whole rounds, low-cost baseline rounds, and fallback count. A valid raw interval can still belong to a discarded comparison. |

The `hayt_metal: tile tune` log lines report cache load and mode at startup, bounded decisions with the supporting evidence, and 30-second totals for discovered/settled classes, progress, cache hits/misses, probes, rejects, expired rounds, fallbacks and saves. The cache rows hold the per-arm detail. The logs avoid one line per pass.

## Offline results

The [standalone harness](../../tools/metal/tile-study/main.m) measured a separate shuffled four-arm reference sweep with 81 rounds per case. Learning began in a fresh cache with 80 occurrences each, then a new process resumed with 3,200 more each. The 38 cases included dense small passes, larger MRT and depth/stencil passes, shadow and postprocessing controls, MSAA and unsupported attachment combinations. Five shapes were gated out, including all MSAA cases and the six-HDR-target 720p case. The API Validation run compared stored or resolved colors byte for byte across supported descriptor arms in 36 cases.

The second learner loaded 33 classes and increased accepted comparison rounds from 25 to 887. It took 9,182 probes across 121,600 occurrences in that session, including unsettled classes. Across the two learning sessions, 1,469 complete comparison rounds were discarded by the control or gross-ratio checks. Four 32×16 choices held sufficient evidence across the restart into `use`. Six classes had a non-baseline preference at the end of learning. Two of those had lost enough confidence by export to return to baseline on reload. Two other classes switched to an alternative during learning and then returned to baseline. Both `use` and `off` completed 6,080 occurrences with zero probes. `off` used the driver for every case.

| Workload | Independent 16×16 / 32×16 change vs driver | Last `learn` preference | Applied by `use` |
| --- | ---: | --- | --- |
| Dense 240×136 | −28.9% / −32.0% | Driver, inconclusive | Driver |
| Dense 256×136 | −24.0% / −33.6% | 16×16 | Driver |
| Dense 256×160 | −20.8% / −31.5% | 32×16 | 32×16 |
| Small four-quads proxy | −17.7% / −21.6% | 32×16 | 32×16 |
| Small fragment-heavy proxy | −34.1% / −33.9% | 32×16 | 32×16 |
| Small wide-quads proxy | −32.9% / −35.4% | 32×16 | 32×16 |
| 720p six MRT plus depth/stencil | +23.1% / +11.3% | Driver | Driver |
| 768×768 shadow proxy | +62.2% / +30.4% | Driver | Driver |

The final JSON, first-session JSON, independent and learning samples, reuse checks, and example CSV export are in `Hayt-data/research/tile-autotune`. The export labels the four reapplied choices separately from the learner's last preference. The standalone pipeline IDs and cache compatibility mark these policies as synthetic. Deterministic tests additionally cover noise, changed workloads, regression fallback, incomplete and incompatible caches, and bounded eviction. Actual gameplay convergence and frame-time impact require separately authorized validation.

A separate synthetic Metal 4 bridge smoke test used a test-tagged pipeline and the ordinary submission, completion and persistence paths. Learning recorded 40 valid intervals, selected 32×16, and wrote one class. A new read-only process loaded it, got 240 cache hits, and allocated zero counter heaps. Its cache file stayed byte-identical. The harness and both logs are in the research directory. The offline daily Mast/FSR 4 build, strict configs and dry-run plans for all three modes, 90 core tests, bridge ABI parity, sanitizer tests and live stock Metal bridge regressions also passed.

To repeat the standalone research in the assigned worktree, use a new directory for each measurement set.

```sh
mkdir -p target/tile-tune
xcrun clang -fobjc-arc -O2 -Wall -Wextra -Werror -framework Foundation -framework Metal \
  tools/metal/tile-study/main.m -o target/tile-tune/tile-study
MTL_DEBUG_LAYER=1 target/tile-tune/tile-study 1 163 '' verify
MTL_DEBUG_LAYER=0 target/tile-tune/tile-study 81 163
MTL_DEBUG_LAYER=0 target/tile-tune/tile-study 80 163 '' learn target/tile-tune/example.json
MTL_DEBUG_LAYER=0 target/tile-tune/tile-study 3200 9173 '' learn target/tile-tune/example.json
MTL_DEBUG_LAYER=0 target/tile-tune/tile-study 160 63 '' use target/tile-tune/example.json
MTL_DEBUG_LAYER=0 target/tile-tune/tile-study 160 63 '' off
```

## Authorized gameplay sessions

The following commands are for a separately authorized gameplay session. Use a fresh working snapshot seeded from the archived baseline and a named cache so the daily profile and saves remain untouched. The known research configuration is Mast, FSR 4 Full, Series S, rays on, 1280×720 input, 2560×1440 output, FG off and a 60 FPS cap. Match the title's input and output sizes in the prepared save. For performance comparisons, keep the route and cache warmth fixed and disable prewarming.

```sh
hayt="$HOME/.config/hayt/hayt-local"
tree="$PWD"
ns=apple10-tile-autotune
trial=apple10-tune-trial-01

"$hayt" build daily --worktree "$tree" --runtime mast --bridge fsr4
"$hayt" snapshot "$trial" --from "$HOME/Hayt-data/bench/ovp-base/saves"
set -- daily --worktree "$tree" --runtime mast --bridge fsr4 \
  --cache-namespace "$ns" --save-namespace "$trial" \
  --log-dir "$HOME/Hayt-data/research/tile-autotune-gameplay" \
  --set HAYT_CONSOLE=series-s --set HAYT_RAYS=1 --set HAYT_FSR4=1 --set HAYT_FSR4_MODE=full \
  --set HAYT_FRAME_RATE=60 --set HAYT_METALFX_FG=0 --set HAYT_PREWARM=0 \
  --set HAYT_METAL_GPU_TIMES=0 --set HAYT_METAL_TILE_KINDS=1 \
  --set HAYT_METAL_TILE_SURVEY=0 --set HAYT_METAL_TILE_APPLE10=0

"$hayt" config "$@" --set HAYT_METAL_TILE_TUNE=learn
"$hayt" plan "$@" --set HAYT_METAL_TILE_TUNE=learn
"$hayt" run "$@" --set HAYT_METAL_TILE_TUNE=learn
```

To resume, repeat the learning command with the same namespace, driver, and bridge. Seed a new working save for a comparable route. To apply the cache without measuring, select `HAYT_METAL_TILE_TUNE=use`. For an interleaved performance baseline, select `off` on the same build and hold the other settings fixed. Compare encoder diagnostics in separate learning sessions and compare whole-frame GPU time, producer time, display p95/p99, skipped work, and visual checkpoints in probe-free use/off pairs.

To inspect and export, take the exact cache path from the startup log. Copy it after the learning session exits, or use the last atomically written snapshot while it runs.

```sh
find "$HOME/Hayt-data/cache/experiments/$ns/shared/metal/hayt/cache" \
  -name 'render-tile-tuning*.json' -type f
policy=/path/from/the/tile-tune-startup-log/render-tile-tuning-compact.json
python3 -m json.tool "$policy"
cp -n "$policy" "$HOME/Hayt-data/research/tile-autotune-gameplay/learned-apple10.json"
```

Start with the archived night drive and Port routes. Check whether the overnight 240×136 pass has a tagged pipeline and reaches a sufficiently recurring class with compatible formats and actions. Then inspect the 720p MRT classes, which may be subdivided by shader, depth state or indirect bounds. The first validation must establish class coverage and warm-sample quality in real scene transitions. Later runs should validate other Apple 10 GPU configurations, frame time, cache stability across sessions, and both color correctness and pacing on the actual workload. The initial implementation covers Apple 10 Metal 4 PSOs, with 1× attachments and no split/merged paths.
