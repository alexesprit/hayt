# Apple 10 experimental tile probe scheduler

`HAYT_METAL_TILE_SCHEDULER=1` enables streaming probe reservations in `HAYT_METAL_TILE_TUNE=learn`. Fixed encoder order remains the default, explicitly selectable with `HAYT_METAL_TILE_SCHEDULER=0`. Both keep one tuning probe per submission, two GPU timestamps per probe, and the existing 2 ms global cooldown. Ticket ownership, expiry, the workload key, schema, capacity, admission, retention and confidence estimator are unchanged. Scheduler state is session-local and use mode stays probe-free. [Learning efficiency investigation](apple10-tile-learning-efficiency.md)

Upstream `main` through `172cff1` had the fixed tile table and survey, with no tuner scheduler or matching telemetry. The recent frame-generation changes and open completion-order and prewarm changes were reviewed for scope. The experiment remains on the existing research branch. [Upstream main](https://github.com/dartersfloss/hayt/commit/172cff1) · [Completion ordering](https://github.com/dartersfloss/hayt/pull/118) · [Prewarm paths](https://github.com/dartersfloss/hayt/pull/122)

## Streaming decisions

A hash of the submission sequence selects a lane independently of arm randomization. A pass uses its existing stream offset and class metadata to make the decision before encoder creation.

| Lane | Expected share | Selection after the ordinary learner gates |
| --- | ---: | --- |
| Fixed | 25% | First ready class, subject to the experimental in-flight round cap. |
| Discovery | 25% | Reserve until 75% or 87.5% of command words. Favor classes below eight effective rounds with 24 visits since their last scheduled probe. An unknown baseline cost is allowed. |
| Value | 50% | Reserve until a randomly chosen eighth boundary. Prefer a measured mean baseline cost of at least 24 µs or 128 visits since the last scheduled probe. Classes with three to seven effective rounds and as many accepted as rejected rounds may start earlier. Aging partial blocks can also continue before the cutoff. |

Cheap, noisy and settled classes generally need 512 unprobed visits in discretionary lanes. Partial blocks can finish once a lane reaches them. In the final eighth, any ready class can use the slot. If the metadata scan proves no further render-pass header fits, the current pass gets the same fallback, including a single-pass submission at offset zero. Word offset approximates encoder position. Some reserved submissions end without an eligible candidate.

A pool of 24 three-second leases limits concurrently opened experimental blocks. It can reclaim scheduler credit for a class that goes away without scanning the cache. Normal learner validation still governs that class's outstanding ticket. Completion, rejection, eviction and GPU fault return the lease. The scheduler can leave measurement capacity unused while waiting for an unfinished block to recur. Fixed mode bypasses the lease pool.

There is no new stream traversal. At most 24 lease entries are inspected to open a block. The scheduler uses **16,768 bytes** at 4,096 classes and a 24-byte per-submit plan. The class remains 392 bytes, with its lease index in existing padding. Fixed mode does not allocate the scheduler table. [Scheduler](../../bridge/metal/tile-tune-scheduler.h) · [Encoder call site](../../bridge/metal/mtl4-cmd-submit.h)

## Scheduling telemetry

`HAYT_METAL_TILE_TELEMETRY=1` adds a `scheduler` object to the existing `tile research` records. It contains session totals and 30-second deltas, with a final snapshot on orderly native exit when available. A delayed writer can combine intervals. The optional state is 226,232 bytes including prior cache telemetry. Counters and histograms are bounded, and telemetry makes no additional GPU timing calls.

- `total_passes` counts visited Metal 4 render-pass records during tuning, including coalesced records. `eligible_passes` passed all classification gates, `excluded_passes` is its complement, `optimized_passes` counts applied non-baseline choices outside actual probes, and `measured_passes` counts valid encoder samples. Issued timestamps have their own counter.
- Classification separates malformed or unfinished passes, layers or samples, unsupported commands or missing pipeline state, split and coalesced passes, queries, empty passes, attachment or descriptor constraints, invalid keys, suspension and special paths before classification. Metal 3 and untuned submit paths are outside the denominator.
- Learn occurrences report the first applicable denial, in order of no resident, outstanding ticket, visit/backoff, consumed slot or full counter index, global cooldown, then scheduler lane or lease cap. Heap acquisition failure is distinguished after reservation. Other counters cover reservations, actual issues, GPU callbacks, matched or stale completions, invalid samples, completed blocks, and expiration, eviction, reset and fault causes. A sample rejected after a successful issue is not counted as measured.
- Histograms cover probe ordinal, command-stream eighth, submit-start to feedback latency and round duration. Duration bucket edges are 0.25, 1, 4, 16, 64, 256 and 1,024 ms. These CPU elapsed times do not feed the GPU estimator.
- Up to 16 resident keys with fewer than eight effective rounds and at least 12 window visits are ranked by exposure. Rows include visits, reservations, evidence and recorded accepted, cheap and discarded rounds. `live_alternates`, `reload_qualified`, and `live_reload_disagreements` describe the snapshot. The latter splits evidence, control-arm exclusion, absolute gain, relative effect, uncertainty and a different qualifying arm. Qualification losses compare snapshot inventories with the starting loaded policy and separately count evictions. A reversal inside one interval can go unseen.

The analyzer exports `telemetry-scheduler.csv`, `telemetry-scheduler-histograms.csv` and `telemetry-undermeasured.csv`. [Telemetry state](../../bridge/metal/tile-tune-telemetry.h) · [Snapshot writer](../../bridge/metal/tile-tune-report.h) · [Analyzer](../../tools/bench/tile_tune_report.py)

## Standalone evidence

The native replay gives both schedulers the same ordered stream and deterministic noise per seed. It uses a 24-second horizon, four arms, the same time and per-submit caps, and counter feedback four modeled submissions after issue. A second replay additionally limits each arm to **exactly 6,000 issued probes** and applies learned choices for the rest of the trace. Captured work is the synthetic saving on non-probe occurrences, divided by the number of issued probes. These are medians over three seeds.

| Scenario | Recurring keys with zero probes, fixed → reserved | Winners learned, fixed → reserved | First winner, reserved | Captured work per probe, reserved | Share captured |
| --- | ---: | ---: | ---: | ---: | ---: |
| Frequent late winners | 28 → 6 of 36 | 0 → 4 of 4 | 395 ms | 2,249 µs | 93.7% |
| Sparse late winners | 28 → 4 of 36 | 0 → 1 of 4 | 5,594 ms | 35 µs | 19.0% |
| Cheap high-work lookalikes | 28 → 4 of 36 | No winners exist | — | 0 µs | 0% |
| 768 recurring classes | 383 → 168 of 768 | 0 → 9 of 154 | 9,643 ms | 108 µs | 2.5% |
| Alternating scenes | 55 → 12 of 72 | 0 → 8 of 8 | 395 ms | 2,116 µs | 88.2% |

The fixed arm captured zero modeled positive work in these deliberately unfavorable orderings. This establishes a starvation failure mode and tests the reservation policy under it. It does not estimate fixed-scheduler gameplay performance. At matched probe count, the large trace had **1,374 → 1,470 accepted rounds** and **146 → 23 expirations**. Scene transitions had **12 → 50 expirations** while discovering more winners. The cheap-lookalike trace cost the reserved arm 96 median cheap rounds versus zero for fixed; a work-cost prior cannot establish profitability. The sparse trace still learned only one of its four targets within 6,000 probes.

Without the extra count cutoff, the same guards permitted different realized counts. In the large trace the reserved scheduler used a median **7,669 probes versus 11,886**, learned 21 rather than zero target choices and captured 2.78% of the trace's ideal gain. In the sparse trace it learned a median three of four. This trade-off is the reason to check the density of lease denials and unused slots in gameplay before adopting a default. The result supports maintaining the experiment as opt-in.

On the M5 Pro, the tight hot-key loop measured **24.1 ns fixed and 24.4 ns reserved** per iteration. The matched-count replay measured **31–35 ns/pass fixed and 37–42 ns/pass reserved**, including synthetic dispatch, hashing, telemetry and feedback. Neither benchmark isolates Metal encoder or lock overhead. Native regression checks cover the submission, cooldown, ticket, counter-index and round-cap gates, reclaiming expired leases, stale callbacks and schema-2 persistence with disabled and use modes. AddressSanitizer and UndefinedBehaviorSanitizer produced the same deterministic counters as the optimized benchmark.

Under Metal API Validation, a two-pass synthetic bridge test ran 1,280 submissions for each scheduler. Fixed issued 132 probes and reserved issued 144; all were valid, both saved two qualified choices, and the reserved arm logged 150 scheduler-lane denials. The unequal counts in that smoke test are expected under the same limits. A fresh use process applied both saved choices in 2,560 passes with zero probe heaps. Off emitted no tuner telemetry and allocated no tuner cache. Neither read-only test changed the saved policy. This validates the Metal integration and does not establish gameplay performance.

```sh
mkdir -p target/tile-scheduler
xcrun clang -std=c11 -D_DARWIN_C_SOURCE -O3 -Wall -Wextra -Werror \
  tools/metal/tile-study/probe-scheduler.c -o target/tile-scheduler/probe-scheduler
target/tile-scheduler/probe-scheduler > target/tile-scheduler/synthetic.csv
target/tile-scheduler/probe-scheduler 6000 > target/tile-scheduler/equal-count.csv
sh tools/tests/tile-tune.sh
```

## Next gameplay comparison

For builds with the dedicated policy store, use the [current launch and policy commands](apple10-tile-policy-storage.md#build-and-launch). The commands below describe the earlier archive-local policy layout.

Use a shader namespace already warmed for the route. Fresh saves should come from the same baseline, with the same route, pacing, Redstone backend, CPU/GPU settings and telemetry on in both arms. Keep shader and translation caches warm across arms. Only the compact tuning policy is reset from an identical seed. Compare both orders and match exposure and issued probe count when interpreting the results. Keep actual GPU frame-time comparisons separate from estimated encoder work.

```sh
hayt="$HOME/.config/hayt/hayt-local"
tree="$PWD"
ns=apple10-tile-scheduler
logs="$HOME/Hayt-data/research/tile-probe-scheduler/gameplay"
seed="$HOME/Hayt-data/research/tile-learning-efficiency/redstone-final-policy.json"
leaf=$(/opt/homebrew/bin/python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["compatibility"].rsplit(" | ", 1)[1])' "$seed")
policy_dir="$HOME/Hayt-data/cache/experiments/$ns/shared/metal/hayt/cache/$leaf"

"$hayt" build daily --worktree "$tree" --runtime mast --bridge fsr4
"$hayt" snapshot tile-scheduler-fixed-01 --from "$HOME/Hayt-data/bench/ovp-base/saves"
"$hayt" snapshot tile-scheduler-reserved-01 --from "$HOME/Hayt-data/bench/ovp-base/saves"

trial_hayt() {
  "$hayt" "$1" daily --worktree "$tree" --runtime mast --bridge fsr4 \
    --cache-namespace "$ns" --save-namespace "$2" --log-dir "$logs" \
    --set HAYT_METALFX_FG=redstone --set HAYT_PREWARM=0 --set HAYT_METAL_GPU_TIMES=0 \
    --set HAYT_METAL_TILE_TUNE=learn --set HAYT_METAL_TILE_TELEMETRY=1 \
    --set HAYT_METAL_TILE_CAPACITY=4096 --set HAYT_METAL_TILE_WAYS=8 \
    --set HAYT_METAL_TILE_ADMISSION=1 --set HAYT_METAL_TILE_RETENTION=1 \
    --set "HAYT_METAL_TILE_SCHEDULER=$3"
}
seed_trial() {
  "$hayt" maintenance cache --cache-namespace "$ns" -- /bin/sh -c '
    set -eu
    mkdir -p "$1"
    test ! -e "$1/render-tile-tuning-compact.json"
    cp "$2" "$1/.scheduler-seed.tmp"
    mv "$1/.scheduler-seed.tmp" "$1/render-tile-tuning-compact.json"
  ' seed-trial "$policy_dir" "$seed"
}
archive_trial() {
  "$hayt" maintenance cache --cache-namespace "$ns" -- /bin/mv -n \
    "$policy_dir/render-tile-tuning-compact.json" "$logs/$1-policy.json"
}

trial_hayt plan tile-scheduler-fixed-01 0
trial_hayt plan tile-scheduler-reserved-01 1
```

For separately authorized gameplay, archive any existing compact policy in that experiment namespace before seeding. Confirm both startup banners load the same number of classes and name the expected scheduler. Reverse the second pair's order with new working saves from the same baseline.

```sh
seed_trial
trial_hayt run tile-scheduler-fixed-01 0
archive_trial tile-scheduler-fixed-01

seed_trial
trial_hayt run tile-scheduler-reserved-01 1
archive_trial tile-scheduler-reserved-01

# Point run_log and report_dir at the completed launch and its report destination.
cd "$tree"
python3 tools/bench/tile_tune_report.py "$run_log" "${run_log%.log}.json" - "$report_dir"
```

The offline daily Mast/FSR 4 build passed. `config` and `plan` passed for the default, explicit fixed and experimental schedulers with Redstone, prewarm disabled and the same planned trial namespace. The tuner regression suite and all 90 `hayt-core` tests passed. Replay and smoke exports are under `Hayt-data/research/tile-probe-scheduler`.

The controlled gameplay comparison remains pending. The active cache and daily profile were left intact. No game launch or game-assisted prewarming was used for validation.
