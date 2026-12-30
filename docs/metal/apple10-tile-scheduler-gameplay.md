# Apple 10 tile probe scheduler in Redstone gameplay

This analysis covers the 17:30:51–17:45:20 Redstone session on one M5 Pro, using MetalFX upscaling from 1280×720 to 2560×1440, Mast, the reserved scheduler and a `4096/8/1/1` tuning cache. The 28 complete telemetry windows cover 845.9 seconds after telemetry initialization and 25,399 real title-present requests. The log continues beyond the last aggregate, so all timing and scheduling totals below end at that aggregate. The exit save contains 3,524 classes and 39 reload-qualified choices.

## Cache persistence

| Redstone launch | Tile classes loaded | Metal shader shards read | Archive leaf |
| --- | ---: | ---: | --- |
| 16:39 fixed order | 1,845 | 429 | Same |
| 17:24 reserved, after cleanup | 0 | 0 | Same |
| 17:30 reserved | 595 | 109 | Same |

The 16:39 run saved 3,376 classes. Filesystem birth times put the recreation of the Metal archive parent at 17:24:19 and the leaf and tuning lock at 17:24:21, coincident with the first reserved run. The separate Direct-AIR shader-bytecode directory predates the cleanup. The evidence strongly indicates that removing the Metal shader archive also removed its tuning file. The exact cleanup command is unavailable. Clearing the separate bytecode directory alone would leave the tuning file in place.

The archived 3,376-class policy and the current compact policy have identical schema and compatibility headers. The compatibility string includes GPU, model, OS build and Metal archive leaf. The scheduler is selected after loading that file. A compatibility rejection returns `-1`, and `0` also covers a missing or inaccessible file or a document with no usable rows. Pipeline identity only affects matching individual classes during execution. It cannot explain the zero startup load. As a separate check, 12 exact keys qualified in both the archived and current policies, and 10 retained the same tile choice. [Cache initialization](../../bridge/metal/tile-tune-runtime.h#L65) · [Reader](../../bridge/metal/tile-tune-store.h#L159)

Separate tuning storage from shader cleanup. Store policies in a dedicated tuning directory scoped to the same experiment namespace, with atomic replacement, a writer lock and an explicit tuning reset. A warm shader archive is unnecessary for a valid policy to load. Keep conservative compatibility checks for GPU, driver, compiler and classifier or policy versions. Recompiled pipelines that produce different identities can miss naturally. Report separate startup statuses for missing files, unreadable files, incompatible headers and documents with no accepted entries.

## Exposure-weighted encoder-work estimate

Each window provides the number of non-probe visits that actually selected an alternate tile and the sum of their then-current paired gain estimates. Summing those intervals and dividing by the change in the cumulative real-present counter gives **1,066.386 ms of estimated encoder work saved across 25,399 requests, or 0.04199 ms per real present request**. The 130,311 applications average 8.18 µs estimated gain each. All applications and estimated savings reconcile to keyed rows. The export omitted 14,646 visits with no alternate applications or estimated gains. Final policy preferences were not used to value earlier visits. The denominator is a title present request with a texture before a possible drawable drop or generation of an extra frame. [Choice accounting](../../bridge/metal/tile-tune.h#L255) · [Present accounting](../../bridge/metal/bridge-present.h#L689)

| Gameplay capture | Reported seconds | Real present requests | Alternate applications | Estimated ms per real present |
| --- | ---: | ---: | ---: | ---: |
| 17:30 Redstone reserved, 595 seeds | 845.9 | 25,399 | 130,311 | **0.0420** |
| 17:24 Redstone reserved, cold start | 362.9 | 9,049 | 37,685 | 0.0210 |
| 13:59 MetalFX FG, prior cache-pressure run | 452.9 | 13,818 | 93,213 | 0.1062 |
| 16:20 MetalFX FG, one window | 31.7 | 1,490 | 915 | 0.0135 |

The 16:39 fixed-order Redstone run has no comparable record of which choices were applied on each visit. Final-cache projections from that run cannot fill that gap. The captures differ in starting evidence, scenes, recording duration and, for the MetalFX FG runs, backend. They do not establish a scheduler speedup or predict MetalFX results from Redstone.

The four consecutive seven-window phases averaged 0.0121, 0.0280, 0.0380 and 0.1100 ms per present. The 240×136 family contributed 0, 0.0085, 0.0123 and 0.0843 ms respectively. That spread includes exposure changes and choices learned during the drive. The logs provide no scene labels for those phases. They also lack the covariance and independent matched samples needed for a defensible confidence interval. The estimate can inherit noisy or stale paired gains. GPU scheduling and overlap, critical paths and the cost of probes are outside this calculation. The logged CPU feedback timer totals 31.4 ms across about 45,000 callbacks. It covers only the feedback handler. No matched measurement isolates scheduler or timestamp overhead on the GPU.

## Which workloads contributed

| Rank | Render target | Alternate applications | Mean estimated gain per application, µs | Estimated total, ms | Share | Estimated ms per real present |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 240×136 | 8,394 | 66.61 | 559.15 | 52.43% | 0.02201 |
| 2 | 1280×720 | 28,687 | 7.58 | 217.37 | 20.38% | 0.00856 |
| 3 | 640×360 | 21,193 | 2.88 | 61.12 | 5.73% | 0.00241 |
| 4 | 320×180 | 24,023 | 2.50 | 60.06 | 5.63% | 0.00236 |
| 5 | 512×512 | 18,309 | 3.21 | 58.86 | 5.52% | 0.00232 |
| 6 | 2560×1440 | 17,334 | 2.41 | 41.75 | 3.91% | 0.00164 |
| 7 | 1536×1536 | 723 | 47.11 | 34.06 | 3.19% | 0.00134 |
| 8 | 2048×2048 | 9,996 | 2.68 | 26.80 | 2.51% | 0.00106 |

The 240×136 family shares pipeline `64966217a98b9cfb`, three RGBA16Float color attachments with load and store, no depth or stencil, one sample and an instanced draw. It logged 17,661 visits across 25 exported keys, 878 probes and 8,394 alternate applications across nine keys. The earliest applications were in the 214–244 s window. The final policy qualifies nine keys at 16×16 versus driver selection. The fixed-order archive qualified five keys from the family. Only the `12/18` instance/work bucket pair qualified in both, which is another reason to control the scene and starting policy in the next comparison.

| Exact-key rank | Render target and discriminating key fields | Applications | Mean estimated gain, µs | Estimated total, ms |
| ---: | --- | ---: | ---: | ---: |
| 1 | 240×136, instance/work `14/20` | 696 | 250.68 | 174.47 |
| 2 | 240×136, `13/19` | 2,118 | 62.01 | 131.34 |
| 3 | 240×136, `11/17` | 2,897 | 33.39 | 96.73 |
| 4 | 240×136, `12/18` | 648 | 98.02 | 63.52 |
| 5 | 640×360, pipeline `f4f7b25a5750e11c` | 21,193 | 2.88 | 61.12 |
| 6 | 320×180, pipeline `6fab8ff7a7b3e018` | 24,023 | 2.50 | 60.06 |
| 7 | 240×136, `14/21` | 222 | 260.92 | 57.92 |

The largest 1280×720 pipeline group, `56d5a3899770e5b0`, contributed 65.41 ms across 13,457 applications. The 640×360 and 320×180 single-target classes illustrate why small wins matter at near-frame frequency. Within the 240×136 pipeline, the largest per-occurrence gain (`14/21`) contributed about one third of the total of `14/20` because it was applied fewer times. The spread is consistent with work and instance buckets affecting the payoff. It does not isolate the GPU mechanism or establish a single safe rule for all passes of this size.

## Scheduling and rounds

The scheduler inspected 3,395,253 passes. It classified 1,602,688 as eligible and excluded 1,792,565, chiefly empty passes (849,612), unsupported command or pipeline (673,190) and descriptor or attachment restrictions (265,882). Of the eligible passes, 44,996 probes issued (2.81%, 53.2/s) and 44,983 produced valid timing. The fixed-order Redstone run issued about 64.1/s on an unmatched route and seed. Coverage, progress to complete rounds and captured value are better comparison measures than raw probe count.

| First reported denial | Count | Of eligible passes |
| --- | ---: | ---: |
| Visit/backoff gate | 800,629 | 49.96% |
| Global 2 ms cooldown | 397,994 | 24.83% |
| Scheduler lane policy | 180,954 | 11.29% |
| Submission already probed | 162,530 | 10.14% |
| Outstanding ticket for this class | 7,082 | 0.44% |
| No resident class | 5,165 | 0.32% |
| Round lease cap | 3,338 | 0.21% |
| Counter index or heap | 0 | 0% |

These exclusive counters record the first denial in code order. They measure gate frequency. They cannot predict the extra useful samples after removing one gate. Backoff and global cadence dominate the recorded denials, and the lane is the largest scheduler-specific gate. The code assigns 25% of submissions to fixed order, 25% to late discovery, and 50% to value or continuation by construction. The export does not attribute actual issued probes, denials, completions or savings to individual lanes. The recorded positions show 4,353 probes at the first encoder (9.67%) and 23,798 at the eighth or later (52.89%). The first and last eighths of command-stream words received 23.89% and 17.75% respectively. Command-stream progress and encoder ordinal are separate measures. The fixed-order log has no comparable position histogram. [Lane selection](../../bridge/metal/tile-tune-scheduler.h#L46) · [Denial precedence](../../bridge/metal/tile-tune.h#L328)

Every one of the 145 exported keys with at least 1,000 recorded visits received a probe. Of those, 133 reached the eight-round evidence threshold in at least one snapshot, including any evidence loaded at startup, and 27 applied an alternate tile. Among 570 keys with at least 100 recorded visits, 553 received a probe and 347 reached eight rounds of evidence. These are counts for visible keys. The bounded export favors active or valuable keys, and reaching eight rounds alone does not qualify a change.

Out of 10,119 completed comparisons, 9,141 were accepted (90.34%), 534 classified as cheap and 444 discarded. Same-size driver controls account for 414 discards and timing-ratio outliers for 30. There were 1,982 revisit expirations, 1,981 with a partial round and no outstanding ticket and one with a ticket. Separately, 10 matched feedback events arrived after the round deadline and 50 partial rounds were evicted. The revisit expiration rate was 4.41 per 100 issued probes, compared with 3.20 in the fixed-order Redstone log on different workload exposure. Matched feedback latency had a median in the 16–64 ms bucket, and only two were in bins at or above 64 ms. The round-duration histogram includes completed and aborted rounds. Of 12,161 observations in that histogram, 4,198 were at or above 1.024 s. Individual timing results generally arrived well inside the 3 s deadline. The dominant expiration signature is an incomplete sequence of eligible visits before the deadline.

## The 24-round lease cap

The cap applies to new round starts. A class with a round in progress can continue without claiming another lease. Leases expire after 3 s and can be reclaimed even if the old key never returns. The cap denied 3,338 pass attempts in 26 of 28 windows, with a median of 79.5 per window. The busiest window, 184–214 s, denied 500 while issuing 1,947 probes. The final window denied 380 while issuing 1,535. The cap represents 0.21% of all eligible passes, 1.46% of passes reaching the scheduler stage, or 6.91% of pass attempts that either issued or were denied solely at lease acquisition. A single submission can produce several such denials and still probe a later class. None of these percentages estimates lost submissions, complete rounds or prospective savings. [Lease management](../../bridge/metal/tile-tune-scheduler.h#L23)

The cap is active enough for a separate experiment. There is no evidence yet that lifting it increases accepted evidence or saves GPU work. It may protect throughput by limiting rounds that would otherwise expire. The cache also had 639 replacements while free slots remained, with four reusable victims and 274 of 512 sets full at the final snapshot. That is placement pressure independent of round leases.

## Priorities for the next validation

1. Separate policy storage from shader cleanup and expose the load outcome. Until then, hold the initial policy and shader cache constant in scheduler comparisons.
2. Compare fixed order and reserved scheduling with identical starting tuning snapshots, save and route, shader-cache state, Redstone backend and probe budget. Report useful rounds and exposure-weighted work per probe, along with a separate whole-frame GPU comparison and a probe-free `use` control. Track the 240×136 family and common single-target passes even if their exact keys differ across phases.
3. Add bounded attribution by lane and round state, including admission versus continuation, lease occupancy, distinct submissions that hit the cap and ended without a probe, candidate exposure by denial reason, and the intervals between samples in a round. This would distinguish cadence, lane access and lack of recurrence. Preserve the current probe budget for that test.
4. Run an independent lease-cap comparison at 24 versus 32, with 16 as an optional reference, after collecting that attribution. Evaluate additional accepted rounds and work saved per probe alongside expirations. Keep 24 as the default pending matched evidence.
