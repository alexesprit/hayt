# Apple 10 tile cache admission, retention, and capacity

The 12:27–12:37 Redstone gameplay session recorded at least **83,322 replacements** in the 256-entry, four-way cache. It ended with 43 confidence-qualified choices. Its logs recorded admissions and residents, with no cache access sequence or reliable distinct-key count. The copied end-of-session evidence is unchanged. [Gameplay reconstruction](apple10-tile-gameplay-followup.md)

The experimental default is **1,024 entries, eight ways, second-touch admission, and value-aware retention** when the tuner is explicitly enabled on Apple 10. The tuner itself still defaults to `off`. The synthetic comparisons support testing this configuration against the original policy and a 2,048-entry arm. The best gameplay capacity remains open. Upstream main at `751bd7a` had the fixed tile table and survey mode. The ten open PRs, 45 recent merges, and tile issue search showed no overlapping cache policy. [Upstream main reviewed](https://github.com/dartersfloss/hayt/commit/751bd7a) · [Open pull requests](https://github.com/dartersfloss/hayt/pulls)

## Runtime controls and cache format

| Setting | Default | Values |
| --- | --- | --- |
| `HAYT_METAL_TILE_TUNE` | `off` | `off`, `learn`, `use`. Use loads choices and never requests GPU timestamps or writes tuning evidence. |
| `HAYT_METAL_TILE_CAPACITY` | `1024` | `256`, `512`, `1024`, `2048`, `4096`. |
| `HAYT_METAL_TILE_WAYS` | `8` | `4`, `8`. |
| `HAYT_METAL_TILE_ADMISSION` | `1` | `0` first-touch, `1` second-touch. Learn only. |
| `HAYT_METAL_TILE_RETENTION` | `1` | `0` original settled-first, then recency, `1` value-aware replacement. Learn only. |
| `HAYT_METAL_TILE_TELEMETRY` | `0` | `1` for bounded research exports and sampled CPU timing in learn or use. |

The full table has 392 bytes per slot on this Mac. It is allocated once, only when the Apple 10 tuner can load a cache. Set indexing keeps the old set assignment for 256 entries and four ways. Larger layouts add set bits from the existing hash. Each GPU ticket uses a 12-bit slot plus a process-wide 52-bit sequence. Completion validates the slot against the configured capacity and compares the entire ticket before updating. Outstanding tickets protect ways until they complete or expire under value retention. No new lock or allocation is needed on lookup. The original policy remains available with `256/4/0/0`.

Admission records a full 64-bit hash in a bounded two-way history on the first miss. A repeat in the same 65,536-access window earns a resident entry. The history has an 80 KiB total budget, with a separate 512-bucket bank and a 262,144-access window for large work buckets, high instance counts, or large multi-draw targets. This gives sparse expensive classes more time to recur using metadata already available at a miss. It cannot infer shader cost or guarantee recognition across long gaps. In a full history bucket a different key can displace the older fingerprint, causing a false negative. An erroneous admission from two distinct keys requires a full hash collision. Resident lookup still checks the complete workload key, and any admitted pass must earn measured evidence.

Value retention prefers empty ways. When a set is full it ranks eligible victims by decayed frequency, sampled gain, evidence and settled state, with recency breaking ties. Frequency counts visits with a half-life of roughly 1,024 eligible accesses. Large gains can protect a costly pass with lower frequency. Confidence also protects a measured baseline that avoids repeat probing. The confidence and gain contribution halves every 4,096 idle accesses and expires after 32,768. Active tickets confer temporary protection. A full set can still evict a class before global capacity is reached. The policy does not relocate live classes or transfer evidence among keys.

The bridge reads and writes compact JSON at `render-tile-tuning-compact.json` in the selected Metal cache leaf. It opens the old `render-tile-tuning.json` as a read-only seed when the compact file is absent. The schema remains 2 with optional `capacity`, `ways`, and `prior_visits` fields. GPU, OS build, archive/compiler variant, the workload key and baseline define compatibility. Capacity and policy controls do not enter compatibility or shader cache identity. Reopening at a different size rehashes compatible keys and ranks contenders by gain, visit history and confidence. Expansion with the same or larger associativity preserves all rows that fit. At smaller capacities or conflicting placements, some evidence cannot fit. Save a separate copy of the compact policy before testing a shrink if you want to resume its complete working set later. The legacy file is never replaced. The lock file name is unchanged so old and new learners cannot write concurrently. Read-only sessions leave both files alone.

The reader caps input at 4 MiB and 4,096 rows, validates the compatibility header and each row, and derives the preferred arm from saved confidence. An incomplete comparison has no saved ticket or partial timing block. Writer snapshots are bounded by configured capacity, built on the existing utility queue, and atomically written on the existing 30-second cadence or exit after new evidence. The next run can use the last complete snapshot after an interrupted write.

## Offline results

The native replay runs the bridge's actual cache code over 120,000 accesses per scenario, at all five capacities, both associativities and all four admission/retention permutations. Historical survivor visit counts only weight the survivor keys. Marginal gains for those keys come from their last reusable cache rows. All access ordering, the transient tail, scene changes and the other gains are synthetic. The model gives each resident an accepted observation every fourth local visit starting at visit 12 and a choice after eight observations. It omits GPU measurement budgets, noise, dependencies and live estimator bias. Value capture is the fraction of a replay's positive per-access GPU encoder gain applied after that synthetic discovery delay. Percentages do not translate to gameplay frame time or predict MetalFX results.

| Scenario | Original 256/4 | Admission only 256/4 | Retention only 256/4 | Both 256/4 | Capacity only 1024/4 | Both 1024/8 | Both 2048/8 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Historical survivors | 78.7% | 78.2% | 78.7% | 78.2% | 78.7% | 78.2% | 78.2% |
| 30% one-off tail | 11.1% | 69.9% | 42.1% | 69.9% | 40.2% | 69.9% | 69.9% |
| One-off and short bursts | 11.0% | 31.2% | 41.4% | 65.5% | 55.9% | 69.0% | 69.0% |
| 900 recurring classes | 0.0% | 0.0% | 4.6% | 4.3% | 5.5% | 47.7% | 63.3% |
| Two alternating scenes | 0.0% | 0.6% | 2.8% | 3.1% | 15.3% | 33.0% | 47.4% |
| Deliberate same-set conflict | 0.0% | 0.0% | 50.0% | 50.0% | 0.0% | 99.7% | 99.7% |
| Sparse expensive class and one-offs | 1.7% | 68.9% | 6.0% | 68.9% | 2.9% | 68.9% | 68.9% |

At 256/4, the burst-tail scenario dropped from **24,112 to 8,920 replacements** with both changes and lost **10 versus 326** previously accepted rounds. Some second-touch keys in that scenario recur just long enough to be admitted and then go cold. In the rare case the pass appeared every 769 accesses and represented 1,800 µs per modeled occurrence. The combined policy captured **73.9%** of that class's potential after cold learning. The model does not validate enough probe opportunities for an equally sparse live class.

At 1,024/8, admission alone captured **40.7%** in the alternating scenes versus **33.0%** with value retention added. The combined configuration reduced replacements from **8,703 to 7,384** but lost **34 versus 1** established choices in this replay and captured less valuable work after transitions. Those choices took time to form and some were later evicted. Faster retention aging barely improved that scenario and reduced capture on the large recurring working set from 47.7% to 42.4%. Keep the independently selectable retention flag. Compare it both ways on a route with reproducible transitions.

The large recurring scenario at 1,024/4 saw **15,060 conflicts while free slots remained**, versus **10,912** at 1,024/8, with value capture increasing from 40.4% to 47.7%. At 2,048/8 those conflicts fell to 746. The deliberately colliding keys always share a set at each capacity. Raising capacity alone leaves that conflict; eight ways gave more high-value keys room. With 4,096/8 the large replay captured 64.6% and the scene replay 49.5%, only 1.3 and 2.1 points above 2,048/8. The historical survivor distribution gained very little from capacity on its own. Use live free-slot conflict counts, recurring unique estimates, and gains lost to eviction to choose whether 2,048 is worth its higher memory and startup cost.

| Entries | Table | Compact JSON | Encode + atomic write | Read + validate + rehash |
| ---: | ---: | ---: | ---: | ---: |
| 256 | 98 KiB | 148 KiB | 3.4 ms | 3.5 ms |
| 512 | 196 KiB | 299 KiB | 5.8 ms | 6.5 ms |
| 1024 | 392 KiB | 600 KiB | 10.5 ms | 12.5 ms |
| 2048 | 784 KiB | 1.16 MiB | 20.1 ms | 24.8 ms |
| 4096 | 1.53 MiB | 2.36 MiB | 39.9 ms | 49.7 ms |

The storage measurements use full tables filled with copies of validated historical row shapes and fresh keys. Each measured restart restored all reusable choices at the same layout. A save takes a transient copy of the table. The admission history adds 80 KiB only in learn when enabled. The prehashed second-touch microbenchmark cost about **2–4 ns per check** in a mix of repeated and fresh keys. A warm use lookup including full key hashing averaged about **20 ns** on a single resident. These tight loops exclude descriptor inspection, lock contention and varying cacheline locality. The real bridge samples eligible descriptor/key CPU work and locked cache work separately. Both quantities exclude the shared metadata walk and lock acquisition time.

## Next session and telemetry

`HAYT_METAL_TILE_TELEMETRY=1` emits the normal-statistics window plus one structured JSON line every 30 seconds and once on orderly exit. The new fields include the layout and policy flags, the occupancy histogram indexed by ways used, an approximate unique-key count, the admission hits and rejections, admissions blocked by outstanding tickets, and per-set replacements. Victim counters cover settled baselines, unsettled classes, in-progress rounds, reusable choices and accepted rounds lost. The lost-value counters sum learned per-occurrence gains and their recent-frequency-weighted proxy. Neither is a frame-time measurement. A bounded fingerprint history tracks reacquisition, repeated rounds and restored settlement for recognized victims. Collisions, long gaps and later replacements make these relearning counts lower bounds.

The detailed export prioritizes up to 256 resident rows based on projected applied savings and exposure, plus up to 128 attributed evictions. Omitted visits, applied choices, probes and projected savings stay in the totals. It uses the same title-present request denominator as the previous research, excluding generated presents. A large capacity does not increase the number of logged class rows. The analyzer exports interval and cumulative CSVs, per-set and per-class CSVs, a ranked exposure report, and two charts. The reported CPU samples are sparse and include instrumented cache work; turn telemetry off for paired performance runs.

Use the commands below for a future owner-operated session. The first `plan` is safe offline. Start each arm from the same save and the same policy seed. In a namespace with the historical file, you can use that as the shared seed and archive each run's compact output before the next arm. Keep the warm shader namespace. These policy and save operations need no daily profile changes.

```sh
hayt="$HOME/.config/hayt/hayt-local"
tree="$HOME/orca/workspaces/hayt/tile-size-selection"
ns=apple10-tile-autotune
logs="$HOME/Hayt-data/research/tile-autotune-cache-policy/gameplay"
trial=tile-cache-1024-8-01
"$hayt" build daily --worktree "$tree" --runtime mast --bridge fsr4
"$hayt" snapshot "$trial" --from "$HOME/Hayt-data/bench/ovp-base/saves"

trial_hayt() {
  action="$1"; shift
  "$hayt" "$action" daily --worktree "$tree" --runtime mast --bridge fsr4 \
    --cache-namespace "$ns" --save-namespace "$trial" --log-dir "$logs" \
    --set HAYT_CONSOLE=series-s --set HAYT_RAYS=1 --set HAYT_FSR4=1 --set HAYT_FSR4_MODE=full \
    --set HAYT_RENDER_SIZE=1280x720 --set HAYT_METAL_DRAWABLE=2560x1440 \
    --set HAYT_METALFX_FG=1 --set HAYT_PREWARM=0 --set HAYT_METAL_GPU_TIMES=0 \
    --set HAYT_METAL_TILE_KINDS=1 --set HAYT_METAL_TILE_SURVEY=0 --set HAYT_METAL_TILE_APPLE10=0 "$@"
}
learn_arm() {
  action="$1"; shift
  trial_hayt "$action" --set HAYT_METAL_TILE_TUNE=learn --set HAYT_METAL_TILE_TELEMETRY=1 \
    --set "HAYT_METAL_TILE_CAPACITY=$1" --set "HAYT_METAL_TILE_WAYS=$2" \
    --set "HAYT_METAL_TILE_ADMISSION=$3" --set "HAYT_METAL_TILE_RETENTION=$4"
}
learn_arm plan 1024 8 1 1
learn_arm run 1024 8 1 1
```

For each selected arm below, set a new `trial`, create its snapshot with the command above, and run the arm with `plan` before its authorized `run`. The order puts capacity, associativity, admission and retention comparisons on separate switches.

```sh
learn_arm run 256 4 0 0     # original control
learn_arm run 1024 4 0 0    # capacity only
learn_arm run 256 4 1 0     # admission only
learn_arm run 256 4 0 1     # retention only
learn_arm run 1024 4 1 1    # combined, four ways
learn_arm run 1024 8 1 0    # combined with original retention for the transition test
learn_arm run 2048 8 1 1    # capacity follow-up
```

After a run, set `run_log` to the completed log using the launcher banner. This reads the exact compact path, exports the interval results, and archives the compact file to re-enable the legacy seed for the next independent arm. Skip the move to resume exploration from the current policy. If MetalFX selected a fresh cache leaf, all arms with those settings start from the same cold tuning state after the move, while shaders continue to reuse their cache. Leave the historical Redstone archive where it is.

```sh
cd "$tree"
run_provenance="${run_log%.log}.json"
policy=$(sed -nE 's/^.*tile tune (learn|use) loaded=[-0-9]+ cache=(.*) capacity=[0-9]+ ways=.*/\2/p' "$run_log" | head -1)
out="$logs/$trial"
python3 tools/bench/tile_tune_report.py "$run_log" "$run_provenance" - "$out"
"$hayt" maintenance cache --cache-namespace "$ns" -- /bin/mv -n "$policy" "$out/learned.json"
```

To time a learned cache, leave it installed and compare reversed `use`/`off` pairs without telemetry, each on a fresh snapshot from the same baseline. Reuse the learned arm's capacity and associativity in `use`. Check the bridge log for the actual backend and compare real-frame GPU timing and visual checkpoints. Individual encoder durations can overlap outside the frame critical path.

```sh
trial_hayt run --set HAYT_METAL_TILE_TUNE=use --set HAYT_METAL_TILE_TELEMETRY=0 \
  --set HAYT_METAL_TILE_CAPACITY=1024 --set HAYT_METAL_TILE_WAYS=8
trial_hayt run --set HAYT_METAL_TILE_TUNE=off --set HAYT_METAL_TILE_TELEMETRY=0
```

## Reproduce offline

The complete replay CSV and chart previews are stored under `Hayt-data/research/tile-autotune-cache-policy`. The source for each is in this worktree.

```sh
mkdir -p target/tile-cache-study
xcrun clang -O3 -fobjc-arc -Wall -Wextra -Werror -framework Foundation \
  tools/metal/tile-study/cache-policy.m -o target/tile-cache-study/cache-policy
target/tile-cache-study/cache-policy \
  "$HOME/Hayt-data/research/tile-autotune-followup/end-of-session-tuning.json" \
  target/tile-cache-study/roundtrip.json > target/tile-cache-study/cache-policy.csv
python3 tools/bench/tile_cache_charts.py target/tile-cache-study/cache-policy.csv target/tile-cache-study
```

The tuner and tile classifier tests, 90 `hayt-core` tests, and AddressSanitizer and UndefinedBehaviorSanitizer checks passed. Metal API Validation covered all 38 standalone workload shapes, with bit-exact stored or resolved color output on 36. The native bridge smoke used a separate 256×160 synthetic case with 1,280 title-present requests per arm. Learn at 4,096/8 registered one first-touch rejection and one second-touch hit, used 64 valid probes in 14 accepted and two discarded rounds, and saved a 32×16 choice. At 256/4, use reloaded the choice and applied it to all 1,280 passes with zero probes, zero timing heaps, and no submission errors. A separate migration smoke loaded a copy of the original standalone seed in use, kept that run write-free, then created a compact file in learn. Byte comparison confirmed the legacy seed was preserved. The structured exporter reproduced the prior historical charts and rankings byte for byte.

The offline daily Mast/FSR 4 build passed. Effective configuration and launch plans passed for the default off and learn modes, the original controls, capacity-only, admission-only and retention-only, a larger combined policy, and probe-free use. All used command-line overrides. No gameplay or game-assisted prewarming was performed.
