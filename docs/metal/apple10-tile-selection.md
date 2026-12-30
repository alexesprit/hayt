# Apple 10 render tile selection

The separate [opt-in autotuner](apple10-tile-autotune.md) builds on this work with a persistent cache and sparse gameplay sampling.

Measured on one 20-core Apple GPU in an M5 Pro with 48 GiB of unified memory and macOS 27.3.1. Smaller tiles helped several dense low-resolution passes. The largest consistent improvement came from a narrow range of target sizes and high draw work per pixel. The 720p and depth-only proxies favored the driver. The new policy and metadata scan are opt-in on Apple 10.

## Upstream and existing behavior

Fetched upstream `main` on 30 December 2026 at the assigned branch's starting commit, `1a88970`. A review of recent history, open and merged PRs, and relevant issue threads found no equivalent to research patches `192cc16`, `5a172e2`, or `d2c9533`. GitHub Discussions was disabled. [Fetched main](https://github.com/dartersfloss/hayt/commit/1a88970856b26f302bbaf29617f97246f209a0a6863)

The initial table was added in `bca1e9d`. Related upstream work covers hardware-adaptive configuration and prewarming, Apple 11 compute admission, and render-target heap aliasing and visual artifacts. [Table introduction](https://github.com/dartersfloss/hayt/commit/bca1e9d) · [PR #102](https://github.com/dartersfloss/hayt/pull/102) · [PR #83](https://github.com/dartersfloss/hayt/pull/83) · [PR #105](https://github.com/dartersfloss/hayt/pull/105) · [Issue #21 discussion](https://github.com/dartersfloss/hayt/issues/21)

[`tile-kinds.h`](../../bridge/metal/tile-kinds.h) describes measurements for Apple family 9. The 126 ordered rows match exact width and height, color target count, a depth bit, and coarse draw and instance buckets. Draws use half the bit length, rounded down, and instances use thresholds at 4 and 1024. The classifier counts direct and indexed instances and counts mesh, geometry and indirect commands as draws without deriving their instance counts. Stencil, sample count, attachment formats, render actions and shader work are absent from the key. A match forces 16×16 or 32×16. A miss leaves both descriptor fields at zero. The config registry defaults the table on, and current Metal 4 submission applies it across GPU families. The older three-arm survey overrides it, rotating between **forced** 32×32, 16×16 and 32×16 each second, with no unmodified descriptor arm. Tile selection applies at the initial render encoder. Split reopens have their own descriptor setup. [Registry and host matrix](../../crates/hayt-core/src/run_config.rs) · [Metal 4 submission](../../bridge/metal/mtl4-cmd-submit.h)

Relevant table rows include 216×136 and 288×180 three-color passes at other render scales. There are no exact 240×136 or 1280×720 rows for the overnight classes. Retain the historical table as the baseline for comparisons. Its original survey and key provide too little information to replace it across devices or extrapolate its rows to all resolutions.

## Overnight evidence

The original artifacts are under `Hayt-data/research/overnight-performance`. `measurement-notes.md` explains trials 59 and 62 (forced sizes rotated by second), 65 and 66 (per-encoder randomized baseline, 16×16 and 32×16), 67–71 (whole-session pairs and visuals) and 113–116 (metadata scan). `65-survey.csv` and `66-survey.csv` keep the raw class moments and counts. `65-byclass.csv` and `66-byclass.csv` reweight the arms to a common class distribution, requiring 20 samples per arm.

| Workload | First night block baseline / 16×16 / 32×16 | Second night block baseline / 16×16 / 32×16 | Measured appearances |
| --- | ---: | ---: | --- |
| 240×136, three color, no depth | 1050 / 712 / 983 µs | 838 / 557 / 755 µs | 920 and 863. Predominantly one draw with 8,192–16,383 instances, with 4,096–8,191 also in block two. |
| 1280×720, six color + depth | 202 / 183 / 185 µs | 217 / 197 / 202 µs | 11,854 and 10,034 across retained classes. Heavy draw buckets account for much of the gain. |
| 1280×720, three color + depth | 196 / 175 / 176 µs | 164 / 150 / 154 µs | 2,767 and 2,539 across retained classes. Several light or differently instanced buckets favored baseline or 32×16. |

In trial 66, the small pass went from 68 to 53 µs in the first coastal block and 722 to 451 µs in the fourth block. Trial 65 had zero misses or skips. Trial 66 had five misses and 32 skips. The reported windows include possible warmup or transitions and omit the final incomplete block. The randomized arms compare encoder times, which can overlap other GPU work. Some low-cost buckets had mixed signs.

The reversed warm 70–71 pair had zero skips and yielded 32.64 vs 33.42 ms of mean night GPU time and 26.25 vs 26.40 ms at Port. Both the small and 720p candidates were enabled on the experimental side. The first-order pair had cold work and is weaker evidence. Median night tick-to-display was 27.85 vs 28.06 ms and display p95 stayed at 41.67 ms. The warm result does not isolate the contribution of one class. Trial 69 passed all five calibrated image checks with zero misses or skips, and the report gives the image differences and thresholds. These checkpoints cover representative views and are distinct from bitwise standalone validation.

The earlier first-pass experiment (`5a172e2`) combined split precursors, pass boundaries, query detection, clamp jobs and rectangle work. Trial 61 projected 0.138 ms/frame lower CPU recording cost, mostly in passes of 2,048 or more command words. The secondary tile experiment (`d2c9533`) reported 0.092 ms/night frame and 0.089 ms/Port frame additional CPU recording savings in trial 114, with no skips or misses. Its checker compared every table row and 100,000 generated streams. Trials 113 and 116 supplied further runtime differential and visual coverage. Those figures describe the overnight implementations. The narrower scanner here has no gameplay CPU timing.

## Standalone Metal 4 experiment

[`tools/metal/tile-study/main.m`](../../tools/metal/tile-study/main.m) reuses the attachment and instanced-draw approach from the existing tile correctness test. It generates its own geometry and fragment shaders, and measures a Metal 4 GPU timestamp pair around one encoder per command buffer. The program also records the command buffer GPU duration, pass dimensions reported by the encoder and submission order. Within each case every round visits all valid arms in a seeded shuffled order. Each case discards six warmup rounds after its descriptor and pipeline checks. Two sweeps used 81 measured rounds per case with seeds 163 and 9173, with validation disabled. A separate Metal API Validation sweep compared every stored or resolved color attachment against the driver arm byte for byte, including initialized load tests. It covered all 38 cases, with pixel comparisons in 36, across 150 case-and-arm combinations. The discard and depth-only cases had no color readback.

Apple documents zero as driver-selected, and lists 16×16, 32×16 and 32×32 as valid explicit sizes. The Apple 10 table caps 4× MSAA at 32×16. The encoder reported 32×32 for the unmodified 1× and 2× workloads and 32×16 for both unmodified 4× workloads. The corresponding explicit arms remained separate throughout. Other dimensions were outside the documented set. [Metal 4 descriptor tile width](https://developer.apple.com/documentation/metal/mtl4renderpassdescriptor/tilewidth) · [Valid tile sizes](https://developer.apple.com/documentation/metal/mtlrenderpassdescriptor/tileheight) · [Metal feature set tables](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf#page=9)

The table gives the median driver GPU interval per seed in µs. Each remaining cell gives the two medians of **within-round percentage change** relative to that round's driver arm. Negative numbers are faster. Raw CSVs `seed-163.csv`, `seed-9173.csv`, and `validation.csv` are in `Hayt-data/research/tile-size-selection`. The paired comparisons matter because clocks and load shifted between cases and sweeps. The measurements cover synthetic geometry and shaders in isolated command buffers on one device.

| Case | Driver µs, seeds 163 / 9173 | 16×16 Δ% | 32×16 Δ% | 32×32 Δ% |
| --- | ---: | ---: | ---: | ---: |
| `small` | 115.2 / 70.2 | -25.5 / -30.2 | -23.4 / -32.2 | +0.0 / +0.3 |
| `small-216` | 94.9 / 84.1 | -34.8 / -34.8 | -25.8 / -32.7 | -0.1 / -0.1 |
| `small-240x160` | 61.8 / 73.5 | -22.6 / -22.4 | -31.3 / -31.2 | +0.1 / +0.1 |
| `small-256x136` | 67.5 / 112.5 | -23.8 / -22.1 | -34.0 / -32.4 | +0.0 / -0.0 |
| `small-256x160` | 59.2 / 155.9 | -21.2 / -18.5 | -31.4 / -27.3 | +0.0 / +0.4 |
| `small-272x144` | 48.4 / 123.5 | +0.6 / +0.7 | -13.1 / -10.7 | +0.0 / +1.0 |
| `small-288x180` | 48.8 / 124.1 | +1.4 / +0.9 | -11.2 / -9.5 | +0.3 / -0.5 |
| `small-320` | 46.1 / 90.5 | +4.7 / +3.8 | +4.0 / +3.3 | +0.1 / +0.1 |
| `small-480` | 41.1 / 48.6 | +28.6 / +27.8 | -4.6 / -3.2 | -0.1 / +0.3 |
| `small-1280` | 50.5 / 50.7 | +65.4 / +64.4 | +23.4 / +22.4 | +0.1 / +0.3 |
| `small-4k-inst` | 39.4 / 39.5 | -16.4 / -16.8 | -30.8 / -31.0 | -0.5 / -0.1 |
| `small-16k-inst` | 135.5 / 135.7 | -22.0 / -21.3 | -33.3 / -33.4 | +0.0 / -0.1 |
| `small-128-inst` | 2.0 / 2.0 | +0.0 / +0.0 | +0.0 / +0.0 | +0.0 / +0.0 |
| `small-32-draws` | 70.3 / 70.6 | -31.7 / -31.4 | -31.7 / -31.2 | -0.2 / +0.1 |
| `small-4-quads` | 65.8 / 65.8 | -27.8 / -27.6 | -33.7 / -33.6 | -0.1 / -0.1 |
| `small-sparse` | 33.1 / 34.2 | -38.2 / -38.6 | -40.4 / -41.0 | -0.1 / -0.8 |
| `small-wide-quads` | 286.8 / 356.4 | -37.4 / -37.1 | -39.8 / -39.4 | +0.0 / -0.2 |
| `small-fragment` | 166.5 / 239.9 | -35.8 / -39.4 | -36.0 / -39.7 | +0.3 / +0.2 |
| `small-opaque` | 28.5 / 80.9 | -8.7 / -7.2 | -20.7 / -15.8 | +0.6 / -0.8 |
| `small-rgba8` | 65.8 / 130.9 | -28.2 / -23.8 | -30.9 / -27.2 | +0.1 / -0.1 |
| `small-rgba32f` | 71.0 / 89.7 | -34.1 / -27.8 | -35.2 / -28.3 | +0.2 / -0.2 |
| `small-one-mrt` | 51.0 / 51.0 | -25.3 / -25.3 | -30.8 / -30.5 | -0.2 / -0.2 |
| `small-six-mrt` | 105.5 / 123.0 | -30.5 / -34.3 | -34.7 / -34.6 | +0.1 / -0.8 |
| `small-depth` | 28.3 / 28.7 | -8.3 / -8.2 | -21.6 / -22.3 | +0.6 / -0.6 |
| `small-stencil` | 28.4 / 28.5 | -8.3 / -9.1 | -22.4 / -21.7 | +0.7 / -0.3 |
| `small-2x` | 87.2 / 87.2 | -27.4 / -27.6 | -31.4 / -31.4 | +0.0 / -0.1 |
| `small-2x-rgba8` | 95.3 / 94.3 | -27.0 / -27.0 | -30.7 / -30.9 | -0.1 / -0.1 |
| `small-4x` | 137.9 / 119.3 | +7.1 / +7.3 | +1.0 / +0.1 | — |
| `small-4x-hdr` | 109.4 / 109.5 | +7.4 / +6.6 | +0.5 / -0.4 | — |
| `small-load` | 87.5 / 69.1 | -23.4 / -29.8 | -31.0 / -31.7 | +0.2 / +0.1 |
| `small-discard` | 67.8 / 68.0 | -29.9 / -29.7 | -32.5 / -32.2 | +0.1 / -0.2 |
| `720p-three` | 68.9 / 69.7 | +64.5 / +50.2 | +23.2 / +18.1 | -0.3 / +0.6 |
| `720p-six` | 93.0 / 92.9 | +26.7 / +28.2 | +12.8 / +12.7 | -0.3 / -0.2 |
| `720p-six-hdr` | 88.1 / 104.2 | +22.9 / +21.0 | +8.2 / +8.1 | -0.5 / +0.7 |
| `720p-six-frag` | 92.0 / 92.9 | +35.2 / +28.9 | +14.9 / +12.6 | +0.2 / +0.9 |
| `720p-six-low` | 44.0 / 44.5 | +7.9 / +6.3 | +4.9 / +3.6 | +0.4 / -0.4 |
| `720p-post` | 19.5 / 19.3 | +13.1 / +14.3 | +1.9 / +2.2 | -0.2 / -0.4 |
| `shadow` | 28.2 / 27.9 | +134.9 / +136.3 | +70.1 / +72.4 | -0.2 / +0.0 |

The small base case draws 8,192 procedurally distributed 12-pixel quads with alpha blending, three RGBA16Float attachments, single sampling, clear/store and no depth or stencil. Splitting the same work into 32 draws still gave substantial gains. The low-instance control was near the timing floor. Increasing quad span or fragment arithmetic increased the benefit. Reducing span to two pixels still helped, and removing blending reduced the benefit. These controls implicate both geometry distribution and shaded work per tile. Heavier formats and more color targets were neither necessary nor sufficient for gains.

At 240×136 the same target has 40, 72, or 135 tiles for 32×32, 32×16, or 16×16. Smaller tiles can spread much of the densely binned fragment work over more tiles and reduce per-tile working sets. For three RGBA16Float targets the nominal uncompressed color footprint per tile is 24, 12, or 6 KiB at 1×. This calculation excludes driver packing, depth and stencil storage, architecture-specific overhead and compression. The width sweep shows a discontinuity when a ninth 32-pixel column is needed. The cost of additional tiles and primitive bin references can dominate as target size rises or depth rejection reduces shading. These results support a scheduling and working-set hypothesis. The timestamps do not identify hardware occupancy, bin-list traffic, a tile memory spill, or a physical scheduling threshold. [Apple's TBDR pipeline description](https://developer.apple.com/documentation/metal/tailor-your-apps-for-apple-gpus-and-tile-based-deferred-rendering)

Depth and a passing stencil test reduced or preserved existing savings in the small proxy, respectively. Larger 720p depth/stencil proxies regressed even with six targets or expensive fragments. Clear/store, load/store, and clear/discard all favored smaller tiles in the dense small proxy, so external store traffic does not explain the result by itself. At 4× the unmodified driver already reported 32×16 and 16×16 regressed 6.6–7.4% in the two HDR sweeps. The synthetic 720p matrix used direct geometry, whereas the overnight draw buckets often had no counted direct instances and may include indirect or mesh work. That difference and the unknown real formats, coverage, blending, and depth/stencil state limit the comparison.

To repeat in the assigned worktree, build the standalone harness into `target` and retain raw results in the canonical research directory. The commands require Metal 4 and access to the physical GPU.

```sh
mkdir -p target/tile-study
xcrun clang -fobjc-arc -O2 -Wall -Wextra -Werror -framework Foundation -framework Metal \
  tools/metal/tile-study/main.m -o target/tile-study/tile-study
MTL_DEBUG_LAYER=1 target/tile-study/tile-study 1 163 '' verify
MTL_DEBUG_LAYER=0 target/tile-study/tile-study 81 163
MTL_DEBUG_LAYER=0 target/tile-study/tile-study 81 9173
```

## Policy and scan

The [Apple 10 selector](../../bridge/metal/tile-apple10.h) admits a small 216–256×136–160 target envelope with three contiguous color attachments of the same measured format (RGBA8Unorm, RGBA16Float or RGBA32Float), single sampling and no depth, stencil, or layered rendering. It requires 1–32 direct triangle or triangle-strip draws with 3–24 indices or vertices each and 4,096–16,384 instances total. It checks the actual 2D texture views and requires clear/load with store/discard. It allows neither unresolved draw work nor a merged, split, query-bearing, malformed, or unterminated pass. These gates bound the experiment to a tested workload envelope. Instance count and inexpensive geometry are available proxies for density. The bridge has no direct measure of coverage or fragment work before encoding.

`HAYT_METAL_TILE_APPLE10=inspect` logs bounded metadata about shaped candidates while preserving baseline. `ab` uses GPU timestamps and randomizes eligible encoders between baseline, 16×16, and 32×16. The first column in those survey rows is the existing Hayt decision, which can itself come from the legacy table. `16x16` and `32x16` force the corresponding arm only on eligible encoders. `0` is baseline. The broad survey, if enabled, takes precedence. There are no new table rows. A 32×16 extension at 272–288 pixels has synthetic support but needs its own gameplay evidence.

`HAYT_METAL_TILE_SCAN=1` independently collects tile draw counts, query presence, and a barrier bit during the existing first-pass boundary walk. The existing full split check still runs for any pass containing barriers or malformed command lengths. The optimization reuses the same class buckets, leaves earlier clamp and rectangle handling intact, and caches hits and misses by exact class under the existing submission lock. This avoids copying the full overnight scan or hot-path randomized CPU instrumentation. The scanner is independently testable with the tile experiment off. Particular GPU timings measured here do not imply gameplay frame-time gains.

## Subsequent gameplay validation

Use the same Mac, Mast, the daily FSR 4 Full bridge/profile, Series S, rays on, 1280×720 render input, 2560×1440 output, 60 FPS cap and FG off. Use the existing overnight `drive-night.toml`, `atlantic-45.toml` and `night-port.toml` routes with the same time of day and camera paths. Seed each trial from an identical save snapshot and keep the same warm, named cache and archive coverage. Carry forward `HAYT_PREWARM=0` and keep all other tuning switches fixed across arms. The input/output dimensions are title settings in the pinned snapshot. Verify them in the GPU/pass logs. Plan offline with the assigned worktree and the prepared trial snapshot.

```sh
"$HOME/.config/hayt/hayt-local" plan daily --worktree "$PWD" --runtime mast --bridge fsr4 \
  --cache-namespace apple10-tile-study --save-namespace apple10-tile-trial-01 \
  --set HAYT_CONSOLE=series-s --set HAYT_RAYS=1 --set HAYT_FSR4=1 --set HAYT_FSR4_MODE=full \
  --set HAYT_FRAME_RATE=60 --set HAYT_METALFX_FG=0 --set HAYT_PREWARM=0 \
  --set HAYT_METAL_TILE_KINDS=1 --set HAYT_METAL_TILE_SURVEY=0 --set HAYT_METAL_TILE_SCAN=0 \
  --set HAYT_METAL_TILE_APPLE10=inspect --set HAYT_METAL_GPU_TIMES=0
```

| Priority and class | Exact comparison and metric |
| --- | --- |
| 1. Dense 240×136, three color; repeat across night and coastal lighting | Use the plan's `inspect` configuration for one diagnostic route and confirm the pass and its native formats, samples, effective actions and eligibility. Then set `HAYT_METAL_TILE_APPLE10=ab`, `HAYT_METAL_GPU_TIMES=1`, `HAYT_METAL_GPU_TIMES_ROWS=160`. Compare per-size and per-instance bucket means with the same weights across arms. If eligibility is zero, use the logged format and work fields to specify the missing standalone case before changing the guard. |
| 2. Whole frame, 240×136 alone | Set GPU times to `0`, use `HAYT_METAL_TILE_APPLE10=0` versus `16x16` and separately versus `32x16`. Use reversed night→Port pairs, with five calibrated checkpoints in separate visual runs. Compare mean GPU/frame, producer time, display p95/p99 and recoveries. Require matched warm coverage and zero skipped work. |
| 3. Adjacent small resolutions | Replicate priority 1 at 216×136 and near the 256-pixel width boundary when the snapshot's render scale yields those targets. Preserve `HAYT_METAL_TILE_KINDS=1` for the daily baseline. An extra pair with `HAYT_METAL_TILE_KINDS=0` on both sides can isolate driver selection from overlapping legacy rows. |
| 4. 1280×720 six color plus depth, then three color plus depth | On a future diagnostic revision, use `HAYT_METAL_TILE_TRIAL=ab` from `192cc16` with `HAYT_METAL_GPU_TIMES=1` and isolate each 720p class from the small pass. Prioritize six-color draw-bit-length 9–10 and three-color draw-bit-length 8–9, plus low-draw controls. Use separate bounded descriptor logging for native formats, samples and actions before changing the rule. |
| 5. CPU recording and controls | Pair `HAYT_METAL_TILE_SCAN=0` and `1` with `HAYT_METAL_TILE_APPLE10=0`, `HAYT_METAL_TILE_KINDS=1`, and GPU times off. Compare CPU recording and frame pacing first. Check depth-only 768×768, 720p post, 4× MSAA and other GPU families as negative controls. |

Verification included the standalone Metal 4 validation sweep, the live legacy tile pixel comparison, 10,000 generated metadata cases plus every legacy table row under address and undefined-behavior sanitizers, the bridge ABI test, 90 core tests, and an ARM64 syntax check of the full bridge translation unit. Gameplay and game-assisted prewarming were excluded.
