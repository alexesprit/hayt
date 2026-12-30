# Apple 10 tile learning after the 12:27 gameplay session

The [cache policy follow-up](apple10-tile-cache-policy.md) tests configurable capacity, admission, and retention offline. The historical reconstruction below still describes the original cache.

The second learning run on 30 December 2026 lasted 578.9 s, from 12:27:42 to 12:37:21 local time. It ran on the M5 Pro with Mast, 1280×720 input, 2560×1440 output, and Redstone frame generation. The last guest frame summary recorded frame 16,971. The tuner loaded 256 records from the previous run and wrote a complete 256-record cache on exit. This analysis reused the existing log and final tuning JSON. Its comparison with MetalFX requires a separate session.

The reproducible exports are in `Hayt-data/research/tile-autotune-followup`. `convergence.svg` and `cache-pressure.svg` are the original vector charts, with PNG previews. `historical-windows.csv`, `historical-events.csv`, `observed-frames.csv`, `classes-ranked.csv`, `dimensions-ranked.csv`, and `capacity.csv` contain the plotted values and calculations. `end-of-session-tuning.json` is the 304 KB tuning file only. Earlier sessions and large runtime caches are referenced in place. [Tuner design](apple10-tile-autotune.md) · [Analysis tool](../../tools/bench/tile_tune_report.py)

## Cache pressure and class identity

The last periodic report recorded **83,322 admissions and 83,322 evictions**. All 19 reports showed 256 residents. The report at approximately 34 s already counted 777 replacements. Across the remainder, adjacent reports show 37–275 replacements per second, with a median of 165/s. Overall the last report saw 1,050,215 hits and a 7.35% miss rate among 1,133,537 eligible lookups. These are measured counts through the last report, about four seconds before exit. The final file confirms occupancy at exit.

The old `discovered` field counts admissions, which include repeat admissions after eviction. The historical artifacts support a **lower bound of 232** distinct encountered keys from touched survivors and logged selection signatures absent from them. The last periodic report gives an **upper bound of 83,578** from 83,322 misses plus the 256 loaded keys. The bounds have slightly different endpoints because the final cache was saved after the last report. The 50 selected-event lines cover 24 distinct size/pipeline signatures. The 240×136 signature appears ten times and a 512×512 signature five times. Each signature can represent several exact keys with different draw, instance, geometry, or attachment fields. Repeated signatures prove repeated discovery at that granularity. They cannot identify an evicted exact key or distinguish its re-admission from a different workload bucket. One 720p signature had a logged regression fallback.

Once the table reached full occupancy, every admission displaced a resident. At full occupancy a four-way placement can still displace a valuable class in its set while another set holds a cheaper one. The historical reports lack set occupancy, victim rank, and full-key access order. They cannot quantify early conflicts while other sets had slots, loss of established decisions, or starvation of less frequent expensive passes. The final 256 rows are the survivors, which biases analysis toward recent or well-established classes.

### Offline capacity experiments

The native benchmark measures single lookup cost with prehashed keys, estimates in-memory class storage from the C representation, and times serialization and parsing plus row validation on the M5 Pro. JSON timings exclude storage latency and Metal work. Larger JSON documents were constructed in memory from copies of the small final cache. The benchmark does not alter cache capacity or use the game. [Capacity benchmark](../../tools/metal/tile-study/capacity.m)

| Capacity | Class storage | Projected pretty JSON | JSON encode | JSON parse and row validation | Four-way lookup, long-tail replay |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 256 | 96 KiB | 297 KiB | 3.4 ms | 2.7 ms | about 9 ns |
| 512 | 192 KiB | 593 KiB | 6.4 ms | 5.2 ms | about 8 ns |
| 1024 | 384 KiB | 1.16 MiB | 12.9 ms | 10.3 ms | about 5 ns |
| 2048 | 768 KiB | 2.32 MiB | 25.6 ms | 20.3 ms | about 4 ns |
| 4096 | 1.50 MiB | 4.63 MiB | 51.4 ms | 41.0 ms | about 4 ns |

Class storage is 384 bytes per slot. The production writer also makes a full copy for each save. The lookup timings are for an in-memory replay with a changing miss mix and exclude key construction, synchronization and Objective-C descriptor inspection. A lower lookup time at higher capacity in this replay reflects fewer miss replacements. The production miss path can scan the set twice.

The replay draws stable keys from the 256 survivors in proportion to their final visit counts. In a second scenario, 8% of accesses come from a synthetic pool of 4,096 transient keys. The replay preserves neither historical ordering nor the true transient population. It assigns the survivors their final knowledge immediately on admission. The survivors fit the historical four-way layout by construction, so the near-zero miss rate of the resident-only replay cannot evaluate earlier churn.

| Long-tail scenario | Miss rate | Hot misses in 150k accesses | Replacements | Replacements with free slots elsewhere |
| --- | ---: | ---: | ---: | ---: |
| 256, four-way | 8.48% | 920 | 12,725 | 0 |
| 256, eight-way | 8.43% | 855 | 12,638 | 0 |
| 256, four-way, second-touch admission plus preferred-choice retention | 8.15% | 448 | 2,806 | 0 |
| 512, four-way | 7.61% | 387 | 11,410 | 0 |
| 1024, four-way | 6.47% | 175 | 9,709 | 124 |
| 2048, four-way | 4.50% | 102 | 6,585 | 6,585 |
| 4096, four-way | 2.22% | 52 | 2,446 | 2,446 |
| 4096, eight-way | 1.79% | 40 | 1,687 | 1,687 |

This model isolates placement pressure through replacements with globally free slots. Higher associativity helped somewhat in the large case and cost more per lookup. In the 256-entry model a bounded second-touch filter with stronger protection for a preferred choice cut replacements about **78%** and hot misses about **51%**. The model shows why reducing speculative admissions deserves a test before buying capacity. It recorded zero preferred-choice evictions in these scenarios. Production also prefers settled residents, although it currently treats a settled baseline and a learned alternative alike and admits on the first miss.

**Recommendation.** Keep 256 slots and four ways for the next measurement. Use exact victim counts and the distinct-key sketch to decide whether the pressure is mostly short-lived keys or a recurring working set. If the next trace shows substantial loss of recurring evidence, compare a bounded second-touch admission filter and stronger preferred-choice protection at 256 with a 512-slot candidate. If many replacements occur while free slots remain, compare eight ways or better placement at the same capacity before scaling again. A 512-entry candidate costs about 96 KiB more per table or save copy and remains below the current 1 MiB JSON ceiling at the measured row size. At 1024 and above, the current pretty JSON budget would need redesign. The old lookup uses only eight hash bits for sets and the completion ticket packs an eight-bit slot. Any increase needs explicit set-index and ticket changes, plus replay and startup validation. No capacity, retention, or exploration behavior changed in this work.

## Convergence

The first logged new accepted preference in the run was a 1280×720 encoder at **49.6–54.6 s** after launch, with eight effective paired rounds and an estimated 19.67 µs gain at the time. This is a selection in a warm session, so it does not give the initial cold time-to-learn. Native tuner lines lack wall timestamps. Bounds use the adjacent timestamped guest frame summaries in the merged output. The first substantial GPU window appears around 34.5 s after launch.

| Milestone | Bracket for printed selection change |
| ---: | ---: |
| 1 | 49.6–54.6 s |
| 10 | 104.7–109.7 s |
| 20 | 220.2–225.2 s |
| 30 | 315.5–320.5 s |
| 40 | 405.8–410.8 s |
| 50 | 566.4–571.4 s |

These are **selection changes**, including switches within a class. They are not time-to-10/20/30/40 simultaneous reusable decisions. Only the final cache can be re-evaluated with the reuse confidence rule. At exit it had **43 reusable choices** out of **52 live non-baseline preferences**. The settled inventory, which includes confidently retained baselines, rose from 93 to 153. At least one fallback occurred. Recovery of the individual confidence histories of the 43 rows would require intermediate exports.

| Elapsed, approximate | Admissions and evictions | Settled inventory | Selection changes | Probe requests | Refused | Fallbacks |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 34 s | 777 | 93 | 0 | 669 | 23 | 0 |
| 214 s | 21,275 | 126 | 19 | 12,747 | 140 | 0 |
| 395 s | 51,860 | 135 | 38 | 24,535 | 236 | 1 |
| 575 s | 83,322 | 153 | 50 | 37,832 | 348 | 1 |

The ending cache stores 3,543 accepted rounds, 108 discarded comparison rounds, and 137 rounds with cheap baselines across surviving rows from both sessions. The cumulative session log's 348 refusals mix invalid samples with rejected controls or outlier rounds. Its 429 expirations count timed-out rounds. Neither count supplies the missing session-wide accepted/discarded split. The 15,631 valid and 5 rejected intervals at the end of the log are resident inventory, which can decrease when a class is evicted.

Settlement increased more slowly later, while admissions and new selections continued. Six selection changes appeared in the final minute of reported data. This shows continued exploration and useful discovery rather than a confirmed plateau. The busiest costly small-pass signatures repeatedly reached the 16×16 threshold. Some raised the largest final gains after 10–17 effective rounds. A high-frequency 320×180 winner retained 56 accepted rounds for a roughly 2.56 µs effect. These observations describe survivors and event timing for coarse signatures. The data cannot establish time-to-convergence as a function of exact visit count or GPU cost.

The current learner already reduces active sampling to auditing as individual classes settle, spacing audits up to 256 visits and delaying very cheap classes. A future persistent adaptive mode could preserve this behavior across launches with a bounded probe budget tied to real-frame cadence. It should seed from a confident cache, return quickly to baseline on degradation, and reserve occasional trials for newly recurring or expensive classes. Measure retention, audit overhead and confidence survival first. Keep explicit learning and probe-free use for controlled experiments.

## Exposure-weighted GPU savings

For each final reusable class, the ranking multiplies its saved `visits` by the saved mean paired gain in µs. Loads zero the visit counter and replacements reset it. Thus the visits are exposures observed in this run **since the last admission of each retained key**. They omit earlier residencies and keys lost by exit. Applying the final decision and gain to all retained exposures is a retrospective **counterfactual encoder-work estimate**. It is not a recording of the savings actually realized while learning. Dividing by the last reported 16,971 real guest frames yields **0.0642 ms per frame**, or **1.09 GPU encoder-seconds** over the reported exposures. A paired-effect sensitivity calculation gives **0.050–0.077 ms per frame** on those same exposure counts. This range excludes missing exposures, changing workloads, and correlations between passes.

| Target and workload | Reusable classes | Retained visits | Estimated ms per real frame |
| --- | ---: | ---: | ---: |
| 240×136, one instanced draw, three RGBA16Float color attachments | 11 | 11,495 | 0.04999 |
| 1280×720, mixed direct/indirect render, MRT, and depth work | 26 | 14,621 | 0.00751 |
| 320×180, one direct low-work draw | 1 | 15,591 | 0.00235 |
| 2560×1440, bounded indirect class | 1 | 14,552 | 0.00210 |
| 2048×2048, one direct draw | 1 | 7,921 | 0.00144 |
| Other targets | 3 | 2,845 | 0.00085 |

The 240×136 family contributes about **78%** of the exposed total. The leading instance/work buckets and comparison show why absolute savings and frequency both matter. The bit-length buckets correspond to powers-of-two ranges.

| Rank | Size and instance/work buckets | Choice | Recorded visits | Mean gain per occurrence | Estimated ms/frame |
| ---: | --- | --- | ---: | ---: | ---: |
| 1 | 240×136, 12/18 | 16×16 | 2,128 | 99.3 µs | 0.01245 |
| 2 | 240×136, 14/20 | 16×16 | 761 | 220.7 µs | 0.00990 |
| 3 | 240×136, 12/19 | 16×16 | 806 | 178.0 µs | 0.00845 |
| 4 | 240×136, 13/19 | 16×16 | 579 | 167.2 µs | 0.00570 |
| 5 | 240×136, 11/17 | 16×16 | 1,472 | 52.0 µs | 0.00451 |
| 6 | 240×136, 13/20 | 16×16 | 298 | 190.5 µs | 0.00335 |
| 7 | 320×180, 1/2 | 16×16 | 15,591 | 2.56 µs | 0.00235 |
| 8 | 2560×1440, 0/0, indirect bucket 1 | 32×16 | 14,552 | 2.45 µs | 0.00210 |

The trace supports a startup window through about 34 s with a 3.9 ms median reported GPU interval, a 34–214 s middle window at 27.2 ms, and a 214–579 s window at 30.1 ms. These are observed time slices rather than labeled route or lighting phases. There is no per-class visit count by slice, so savings cannot be attributed to any specific scene or phase. The chart's cumulative estimate allocates the terminal exposure-weighted result uniformly per reported real frame. The cumulative selection series and its terminal reuse point are separate.

The log accumulated **18.52 ms of CPU feedback-accounting time**, about **0.0011 ms per reported real frame**. This metric excludes descriptor classification, counter-heap work, timing resolution and effects on scheduling. The run requested about **2.23 probes per reported frame**. The earlier isolated standalone probes showed a 20–50 µs median command-buffer perturbation on representative cases. Multiplying that range by the gameplay request rate gives a **0.045–0.111 ms/frame scale comparison**, not a measured gameplay overhead. Requests can expire or fail to allocate a heap. Two timestamps can also affect encoder overlap in ways that neither bound nor add linearly to GPU frame time.

Probe-free use avoids the tuner timestamps and keeps the classification and lookup cost. The 0.0642 ms/frame scenario represents summed encoder durations, including work that can overlap or be outside the presentation critical path. The session has no controlled baseline for GPU frame time. Redstone used its own presentation path. These results neither predict MetalFX frame-time gains nor establish a speedup from enabling the tuner in daily play.

## Bounded telemetry for the next run

`HAYT_METAL_TILE_TELEMETRY=1` is independent and defaults to off. In learn/use it adds a fixed-size approximate distinct-key sketch, exact free-slot versus full-cache replacement totals and per-set counts, counts of settled and preferred victims, session-wide round outcomes, and per-window class exposure and gain statistics. A 30-second JSON record and a final record are emitted in the normal log. Each record has at most 256 resident rows and 128 attributed evicted rows. Additional churn is aggregated with explicit omitted visit, probe and gain totals. There is no per-pass allocation or logging. The utility queue writes each bounded snapshot. Use keeps the policy file read-only, and off leaves the tuner inactive. The frame denominator counts title present requests carrying a real texture before a possible drop, excluding generated presents. This is a real-frame workload counter rather than display-delivery telemetry. Evidence is attributed at encoding time, so the weighted gains remain estimates.

The reports separate cumulative counters and exact reusable inventory from interval exposures. A future run can show when each reusable inventory milestone was crossed to a 30-second interval, identify important evicted classes up to the bounded ledger, and compute phase-weighted encoder estimates when route markers are recorded. The distinct sketch is approximate, and the logs intentionally do not retain a complete cache-replay stream. Compare capacity policies with a separately controlled held-out run after seeing which classes the new telemetry shows losing evidence.

### Next authorized validation

Use repeatable save snapshots and the same scene, start time, camera path, settings, MetalFX backend, and warm shader cache for each arm. The historic Redstone run remains a separate comparison. A fresh, named working save protects the baseline snapshot. These commands prepare an offline launch plan. The subsequent `run` commands are for separately authorized gameplay.

```sh
hayt="$HOME/.config/hayt/hayt-local"
tree="$PWD"
ns=apple10-tile-autotune
trial=apple10-tile-followup-01
"$hayt" build daily --worktree "$tree" --runtime mast --bridge fsr4
"$hayt" snapshot "$trial" --from "$HOME/Hayt-data/bench/ovp-base/saves"
set -- daily --worktree "$tree" --runtime mast --bridge fsr4 \
  --cache-namespace "$ns" --save-namespace "$trial" \
  --log-dir "$HOME/Hayt-data/research/tile-autotune-followup/gameplay" \
  --set HAYT_CONSOLE=series-s --set HAYT_RAYS=1 --set HAYT_FSR4=1 --set HAYT_FSR4_MODE=full \
  --set HAYT_RENDER_SIZE=1280x720 --set HAYT_METAL_DRAWABLE=2560x1440 \
  --set HAYT_METALFX_FG=1 --set HAYT_PREWARM=0 --set HAYT_METAL_GPU_TIMES=0 \
  --set HAYT_METAL_TILE_KINDS=1 --set HAYT_METAL_TILE_SURVEY=0 --set HAYT_METAL_TILE_APPLE10=0

"$hayt" plan "$@" --set HAYT_METAL_TILE_TUNE=learn --set HAYT_METAL_TILE_TELEMETRY=1
"$hayt" run "$@" --set HAYT_METAL_TILE_TUNE=learn --set HAYT_METAL_TILE_TELEMETRY=1
```

Capture the learning log and atomically saved JSON path from the startup banner. For each independent arm, set a new `trial` and repeat the snapshot and `set --` commands above. Use the first command below to collect per-frame exposure and check which choices are applied under MetalFX. Use the second and third commands in both orders with fresh working saves for timing. Hold route timing and warmed shader coverage fixed. Record real-frame GPU time, presentation percentiles, skipped work, and visual checkpoints. Use a separate `learn` versus `use` session pair to quantify the cost of active measurement and exploration.

```sh
"$hayt" run "$@" --set HAYT_METAL_TILE_TUNE=use --set HAYT_METAL_TILE_TELEMETRY=1
"$hayt" run "$@" --set HAYT_METAL_TILE_TUNE=use --set HAYT_METAL_TILE_TELEMETRY=0
"$hayt" run "$@" --set HAYT_METAL_TILE_TUNE=off --set HAYT_METAL_TILE_TELEMETRY=0
```

Use the log, launcher provenance JSON, and matching cache exported at quit. For new logs, the analyzer writes `telemetry-windows.csv`, `telemetry-classes.csv`, `telemetry-sets.csv`, `telemetry-ranked.csv`, and the two `telemetry-*.svg` charts. Their estimates reflect exposure during that session and include evicted-class contributions where retained. Omitted-key gains remain in the total, outside the per-class ranking. For older logs, it writes the historical reconstruction shown in this report.

```sh
python3 tools/bench/tile_tune_report.py "$run_log" "$run_provenance" "$saved_policy" "$output_dir"
xcrun clang -O2 -fobjc-arc -Wall -Wextra -Werror -framework Foundation \
  tools/metal/tile-study/capacity.m -o target/tile-research/capacity
target/tile-research/capacity "$saved_policy"
```

The capacity replay expects a full 256-row cache. The tables above describe the replay and measured lookup/serialization costs. They do not predict the historical run's counterfactual hit rate.

## Offline verification

The daily Mast/FSR 4 build, effective configuration, and launch plans passed for `learn`, `use`, and `off`. The tuner and tile-classifier tests, 90 `hayt-core` tests, and AddressSanitizer and UndefinedBehaviorSanitizer checks on the tuner passed. A standalone 256×160 Metal 4 workload ran with API validation and synthetic present-request counts. Learn issued 52 probes and recorded 52 valid samples, 10 accepted rounds, three discarded rounds, and one reusable 32×16 choice. Use applied that cached choice in all 240 draws with zero probes and zero probe heaps. The analyzer was checked against both runs and the historical reconstruction. No gameplay or game-assisted prewarming was used.
