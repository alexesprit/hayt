# Apple 10 tile policy storage and scheduler attribution

This phase follows the [Redstone gameplay analysis](apple10-tile-scheduler-gameplay.md). Upstream main at `172cff1` and the open pull requests had no equivalent tuner storage or telemetry. PR 122 changes native prewarm path resolution and PR 118 changes Rust completion ordering. Their touched files do not overlap this implementation. Scheduler lane weights, one probe per submission, the 2 ms cooldown, 24 leases, cache layout, workload keys and estimator are the previous research settings.

## Policy storage

The default for a hayt-local managed Metal archive is `Hayt-data/tile-tuning/`. Native installs with other archive layouts default to `~/Library/Application Support/Hayt/TileTuning/`. `HAYT_METAL_TILE_STORE` optionally selects an absolute policy root. Hayt hashes the canonical Metal archive **base** to choose the namespace subdirectory, so the default archive and each named archive get independent policies even if they share a policy root. The base resolves to the same namespace after shader cleanup. The archive **leaf** still participates in compatibility. Managed storage inside the cache tree and storage inside a Hayt source tree are refused.

Each namespace has a `policy.json`, `writer.lock` and at most one `migration.backup.json` and `.publish` staging file. Every data file is limited to 4 MiB and each policy to 4,096 rows. Saves use the lock and a same-directory atomic rename. `use` reads a complete file without creating directories, taking a writer lock or querying GPU timestamps. The schema-2 row format remains exportable by the existing tools. The header includes Apple family, GPU and model, OS/driver build, compiler/archive category, classifier epoch and tuning policy epoch. An incompatible or unreadable policy is preserved and the session falls back to read-only operation. A deliberate reset can start a new policy for the selected compatibility.

With no dedicated policy, the bridge checks the archive's compact file and then the earlier filename if the compact file is absent. The first versioned policy accepts the preceding exact compatibility header. `use` can consume compatible legacy evidence in memory. A `learn` writer or offline `migrate` first writes an exclusive byte-for-byte backup and then exclusively publishes the new policy with the same serialized rows and a versioned header. The source files stay in place. When both legacy filenames exist, compact remains authoritative. A conflicting backup or destination blocks the import and is preserved. Rows rejected by the validator are counted; the raw migration backup retains them. The import keeps the full file even when the running cache retains fewer rows due to its configured capacity or associativity.

Look for `hayt_metal: tile tune storage` in startup logs. `missing`, `unreadable`, `incompatible`, `empty`, `migrated` and `loaded` are separate outcomes. The line includes source, valid and rejected rows, retained entries, migration failure and write permission. Reset writes an empty compatible policy under the writer lock. This prevents the old archive files from repopulating it and leaves the migration backup intact. Back up a dedicated policy separately before invoking reset if you want to keep its post-migration learning.

## Telemetry

Enable `HAYT_METAL_TILE_TELEMETRY=1`. The existing session and approximately 30-second window JSON retains previous fields and adds `scheduler.attribution`.

- Opportunities count each key-valid learn-mode visit, including misses. `reached_scheduler` counts visits surviving the pre-scheduler lookup and cadence gates. Reservation and issue counters distinguish new rounds from continuing ones. A reservation can fail before a timestamp is written.
- Opportunity, denial and issue lane refer to the current submission. Accepted rounds and expirations are credited to the lane that opened the round, including a round completed in a different lane. Evicted partial or outstanding rounds count as expirations, and the legacy reason counters remain available.
- Current-lane applied gains sum the same paired estimates used by the exposure export. `selected_choice_gain_us` and `selected_choice_applications` credit the originating lane of the round that last selected that preferred tile in this session. Seeded choices stay under `preloaded_*`. This attribution describes the selection event and combines evidence that may have arrived through several lanes.
- Denial exposure counts every legal arm in the denied key's candidate mask. A visit can expose several arms. It also splits open-round visits, potential admissions and nonresident visits, and records the sum and count of already-known baseline means. The observed baseline subset is indicated by its count.
- Lease occupancy samples the live lease count immediately before a new-round attempt. The histogram includes capped attempts and the peak includes newly claimed leases. The cap also records distinct submissions that hit it and submissions that hit it and finished without writing any probe timestamp.
- The inter-sample histogram uses the existing CPU submit-start timestamps for issued samples in the same round. It uses the existing duration bin edges. Fixed counters, per-slot traces and aggregated windows need no extra GPU timing calls or per-pass log lines.

The [analyzer](../../tools/bench/tile_tune_report.py) produces `telemetry-lanes.csv`, `telemetry-denial-exposure.csv`, `telemetry-round-leases.csv` and `telemetry-scheduler-summary.json`. The existing `telemetry-scheduler-histograms.csv` includes the interval histogram. Earlier logs still export their existing fields. Applied estimates measure encoder work and do not determine whole-frame GPU time.

## Build and launch

From the assigned worktree, build and inspect offline.

```sh
tree="$PWD"
hayt="$HOME/.config/hayt/hayt-local"
"$hayt" build daily --worktree "$tree" --runtime mast --bridge fsr4

tile_daily() {
  "$hayt" "$1" daily --worktree "$tree" --runtime mast --bridge fsr4 \
    --set HAYT_PREWARM=0 \
    --set HAYT_METAL_TILE_TUNE="$2" \
    --set HAYT_METAL_TILE_CAPACITY=4096 --set HAYT_METAL_TILE_WAYS=8 \
    --set HAYT_METAL_TILE_ADMISSION=1 --set HAYT_METAL_TILE_RETENTION=1 \
    --set HAYT_METAL_TILE_SCHEDULER=1 --set HAYT_METAL_TILE_TELEMETRY="$3"
}
tile_daily plan learn 1
tile_daily plan use 0
```

When authorized, use `tile_daily run learn 1` to continue learning with telemetry, or `tile_daily run use 0` to apply the policy without probes. The commands use the configured daily FG backend. For an experiment append the same `--cache-namespace NAME` to the corresponding plan and run, or use a separate `HAYT_METAL_TILE_STORE` override to A/B seed the same warmed shader namespace. Keep save state, scene, FG backend and probe budget matched across arms. For policy-only comparisons, inspect each destination before seeding and copy the same compatible snapshot to both absent destinations while idle.

The offline policy utility uses the same reader and checks the current Apple 10 GPU and driver. Pass the absolute Metal archive leaf printed on the `shader cache` line, even if shader files have since been removed. The utility needs a live Metal device to identify compatibility and never creates a GPU command queue.

```sh
mkdir -p target/tile-policy-research
xcrun clang -fobjc-arc -Wall -Wextra -Werror -framework Foundation -framework Metal \
  tools/metal/tile-study/policy.m -o target/tile-policy-research/tile-policy

tool="$tree/target/tile-policy-research/tile-policy"
store="$HOME/Hayt-data/tile-tuning"
archive="$HOME/Hayt-data/cache/shared/metal/hayt/cache/metal-cache-m4-v2-f1010-c484149525f414953-hd-flx1"
"$tool" inspect "$store" "$archive"
"$hayt" maintenance cache -- "$tool" migrate "$store" "$archive"
# Deliberate reset only
# "$hayt" maintenance cache -- "$tool" reset "$store" "$archive"
```

For a named namespace, the archive base is `$HOME/Hayt-data/cache/experiments/NAME/shared/metal/hayt/cache`, and the maintenance command takes `--cache-namespace NAME`. Use the active archive leaf if it differs from the example. Capture exports without a policy copy using the matching log and provenance JSON.

```sh
python3 tools/bench/tile_tune_report.py "$log" "$provenance" - "$out"
```

## Offline checks

The copied gameplay policy migrated with all 3,524 rows and no rejects. The earlier legacy-format policy migrated with its one row and no rejects. Both dedicated files retained every serialized field except the deliberately versioned header, and both migration backups matched the source byte for byte. Storage tests cover read-only legacy access, separate daily and named namespaces, a competing writer, incompatibility, a conflicting import backup, exclusive publication, a staged but interrupted import or update, shader-tree cleanup, reset and invalid JSON. The source gameplay policy remains readable by the previous build.

The scheduler tests reconcile reservations, issues, probe decisions, attribution, denials, round origins and interval buckets. A deliberately full pool confirms that multiple cap denials can belong to one unprobed submission. Three deterministic seeds across five workloads and both scheduler arms produced identical non-timing counters in optimized and AddressSanitizer/UndefinedBehaviorSanitizer builds at a cap of 6,000 issued probes. No changes were made to gameplay settings or the probe budget.

On one M5 Pro with Metal API Validation, the two-pass native bridge workload issued 378 probes, all valid, and accepted 17 rounds. The fixed, discovery and value lanes issued 229, 55 and 94 probes respectively, and lease occupancy peaked at two. This short cold workload qualified no alternate tile. A separate `use` run loaded two favorable choices from a migrated standalone fixture, applied them to 2,560 passes and created zero probe heaps. Its policy file was byte-identical after the run. `off` issued no probes and emitted no tuning snapshots. The single-pass 240×160 three-target Metal workload also reconciled 106 issues and 11 accepted rounds with its three lane totals. The new CSV and JSON reports reconciled against the bridge log, and the older Redstone log still exported successfully.

The optimized one-million-visit CPU loop alternated telemetry-off and telemetry-on runs with identical probe counts. During concurrent machine activity, the medians were 95 and 139 ns per visit for fixed order and 116 and 148 ns for reserved scheduling. This measures all opt-in CPU bookkeeping in a hot-key replay, including the earlier telemetry. Live telemetry state grew by 65.5 KiB, mainly the fixed per-slot trace array. There are also two small scheduler aggregates in the report buffer. Gameplay overhead and sampling variance on a quiet host remain to be measured.

The daily Mast FSR 4 build and the `learn` and `use` dry-run plans passed. All 31 configuration tests and bridge ABI parity passed. The active CrossArch session held the default cache lock during validation, so the current 3,524-class policy stayed in place and a byte-identical backup was saved separately. The first subsequent `learn` launch with the new build can import the active file once the lock is available.
