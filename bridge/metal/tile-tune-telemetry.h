// Optional research counters. Stores only a distinct-key sketch and one bounded window.
#ifndef HAYT_TILE_TUNE_TELEMETRY_H
#define HAYT_TILE_TUNE_TELEMETRY_H

enum { TT_SKETCH_BITS = 11, TT_SKETCH_SIZE = 1 << TT_SKETCH_BITS, TT_EVICTED_ROWS = 128,
    TT_MAX_SETS = TT_MAX_CAPACITY / 4, TT_RESEARCH_ROWS = 256 };

// Names are shared by the counter enum and the structured log.
#define TT_SCHED_COUNTERS(X) \
    X(TOTAL, total_passes) X(ELIGIBLE, eligible_passes) X(OPTIMIZED, optimized_passes) \
    X(EXCLUDED_MALFORMED, excluded_malformed) X(EXCLUDED_LAYER, excluded_layer_or_samples) \
    X(EXCLUDED_COMMAND, excluded_command_or_pipeline) X(EXCLUDED_SPLIT, excluded_split) \
    X(EXCLUDED_MERGED, excluded_merged) X(EXCLUDED_QUERY, excluded_query) \
    X(EXCLUDED_EMPTY, excluded_empty) X(EXCLUDED_ATTACHMENT, excluded_descriptor_or_attachment) \
    X(EXCLUDED_SPECIAL, excluded_other_path) X(INVALID_KEY, excluded_invalid_key) X(SUSPENDED, excluded_suspended) \
    X(DENY_SLOT, deny_submission_slot) X(DENY_COOLDOWN, deny_global_cooldown) \
    X(DENY_BACKOFF, deny_visit_backoff) X(DENY_TICKET, deny_outstanding_ticket) \
    X(DENY_COUNTER_FULL, deny_counter_index) X(DENY_HEAP, deny_counter_heap) \
    X(DENY_SCHEDULER, deny_scheduler_lane) X(DENY_ROUND_SLOTS, deny_scheduler_round_cap) \
    X(DENY_NO_RESIDENT, deny_no_resident) X(DENY_SERIAL, deny_serial_limit) \
    X(RESERVED, reserved_tickets) X(ISSUED, issued_measurements) X(GPU_CALLBACK, gpu_callbacks) \
    X(FEEDBACK, matched_completions) X(VALID, measured_passes) \
    X(STALE_COMPLETION, stale_completions) X(COMPLETE_ROUND, complete_blocks) \
    X(INVALID_TIMING, invalid_timing) X(INVALID_TILE, invalid_tile) X(CANCELLED_SUBMIT, cancelled_submit) \
    X(EXPIRE_PENDING, expire_outstanding_on_visit) X(EXPIRE_PARTIAL, expire_partial_on_visit) \
    X(EXPIRE_FEEDBACK, expire_on_feedback) X(EXPIRE_EVICTED_TICKET, expire_evicted_ticket) \
    X(EVICTED_PARTIAL, evicted_partial) X(FAULT_TICKET, fault_tickets) X(FAULT_PARTIAL, fault_partial_blocks) \
    X(RESET_CONTROL, reset_driver_control) X(RESET_REGRESSION, reset_slow_audits) \
    X(REJECT_CONTROL, reject_same_size_control) X(REJECT_RATIO, reject_outlier_ratio) \
    X(LOST_REUSABLE, window_lost_reusable) X(LOST_REUSABLE_EVICTED, window_lost_reusable_to_eviction)

#define TT_STAT_ENUM(symbol, name) TT_STAT_##symbol,
enum tt_stat { TT_SCHED_COUNTERS(TT_STAT_ENUM) TT_STAT_COUNT };
#undef TT_STAT_ENUM
enum tt_probe_block { TT_PROBE_AVAILABLE, TT_PROBE_SLOT_USED, TT_PROBE_COUNTER_FULL };
enum tt_histogram { TT_HIST_POSITION, TT_HIST_PROGRESS, TT_HIST_FEEDBACK_NS, TT_HIST_ROUND_NS, TT_HIST_INTERVAL_NS, TT_HIST_COUNT };
enum { TT_HIST_BINS = 8 };
enum { TT_DENIAL_COUNT = TT_STAT_DENY_SERIAL - TT_STAT_DENY_SLOT + 1 };

#define TT_LANE_COUNTERS(X) \
    X(OPPORTUNITIES, opportunities) X(READY, reached_scheduler) \
    X(NEW_RESERVED, admission_reservations) X(CONT_RESERVED, continuation_reservations) \
    X(NEW_ISSUED, admission_issues) X(CONT_ISSUED, continuation_issues) \
    X(ACCEPTED, accepted_rounds) X(EXPIRED, expired_rounds) X(APPLIED, optimized_passes) \
    X(CAP_SUBMISSIONS, cap_hit_submissions) X(CAP_IDLE, cap_hit_without_probe) X(CHOICE_APPLIED, selected_choice_applications)

#define TT_LANE_ENUM(symbol, name) TT_LANE_STAT_##symbol,
enum tt_lane_stat { TT_LANE_COUNTERS(TT_LANE_ENUM) TT_LANE_STAT_COUNT };
#undef TT_LANE_ENUM

struct tt_lane_stats {
    uint64_t stats[TT_LANE_STAT_COUNT], denied[TT_DENIAL_COUNT];
    double applied_gain_us, selected_choice_gain_us;
};

struct tt_denial_exposure {
    uint64_t arms[TT_ARMS], admissions, continuations, unresident, known_cost;
    double baseline_us;
};

struct tt_schedule_window {
    struct tt_lane_stats lane[TT_LANE_COUNT];
    struct tt_denial_exposure denied[TT_DENIAL_COUNT];
    uint64_t lease_occupancy[TT_SCHED_ROUND_CAP + 1];
    uint64_t preloaded_applications;
    double preloaded_gain_us;
    unsigned lease_peak;
};

struct tt_probe_trace {
    uint64_t last_issue_ns;
    // choice_lane_plus_one stays valid across subsequent comparison rounds.
    uint8_t origin_lane, reservation_lane, issued, choice_lane_plus_one;
};

static inline void tt_accumulate_schedule(struct tt_schedule_window *total, const struct tt_schedule_window *window)
{
    for (unsigned lane = 0; lane < TT_LANE_COUNT; lane++) {
        for (unsigned i = 0; i < TT_LANE_STAT_COUNT; i++) total->lane[lane].stats[i] += window->lane[lane].stats[i];
        for (unsigned i = 0; i < TT_DENIAL_COUNT; i++) total->lane[lane].denied[i] += window->lane[lane].denied[i];
        total->lane[lane].applied_gain_us += window->lane[lane].applied_gain_us;
        total->lane[lane].selected_choice_gain_us += window->lane[lane].selected_choice_gain_us;
    }
    for (unsigned i = 0; i < TT_DENIAL_COUNT; i++) {
        struct tt_denial_exposure *a = &total->denied[i];
        const struct tt_denial_exposure *b = &window->denied[i];
        for (unsigned arm = 0; arm < TT_ARMS; arm++) a->arms[arm] += b->arms[arm];
        a->admissions += b->admissions;
        a->continuations += b->continuations;
        a->unresident += b->unresident;
        a->known_cost += b->known_cost;
        a->baseline_us += b->baseline_us;
    }
    for (unsigned i = 0; i <= TT_SCHED_ROUND_CAP; i++) total->lease_occupancy[i] += window->lease_occupancy[i];
    total->preloaded_gain_us += window->preloaded_gain_us;
    total->preloaded_applications += window->preloaded_applications;
    if (window->lease_peak > total->lease_peak) total->lease_peak = window->lease_peak;
}
enum tt_qualification_gap { TT_GAP_EVIDENCE, TT_GAP_CONTROL, TT_GAP_ABSOLUTE,
    TT_GAP_EFFECT, TT_GAP_MARGIN, TT_GAP_DIFFERENT, TT_GAP_COUNT };

static inline enum tt_qualification_gap tt_qualification_gap(const struct tt_class *c, unsigned arm)
{
    if (c->evidence < TT_MIN_ROUNDS) return TT_GAP_EVIDENCE;
    if (arm == c->control || !(c->key.arms & (1u << arm))) return TT_GAP_CONTROL;
    const struct tt_arm_stats *a = &c->arm[arm];
    if (a->gain_us <= 2) return TT_GAP_ABSOLUTE;
    if (a->paired_mean >= log(0.95)) return TT_GAP_EFFECT;
    double margin = 2.5 * sqrt(a->paired_m2 / ((double)c->evidence * (c->evidence - 1)));
    return a->paired_mean + margin >= log(0.95) ? TT_GAP_MARGIN : TT_GAP_DIFFERENT;
}

struct tt_interval {
    uint64_t visits, applied, probes;
    double applied_gain_us;
};

struct tt_evicted_row {
    struct tt_key key;
    struct tt_interval interval;
    double gain_us;
    unsigned preferred, reusable, evidence, rounds;
    unsigned cheap, discarded;
};

struct tt_research {
    struct tt_interval slots[TT_MAX_CAPACITY], omitted;
    struct tt_evicted_row evicted[TT_EVICTED_ROWS];
    uint64_t set_evictions[TT_MAX_SETS];
    struct tt_ghost lost[TT_GHOST_BUCKETS];
    uint64_t stats[TT_STAT_COUNT], histograms[TT_HIST_COUNT][TT_HIST_BINS];
    uint64_t lost_reasons[TT_GAP_COUNT];
    uint64_t issue_ns[TT_MAX_CAPACITY];
    struct tt_probe_trace probe_trace[TT_MAX_CAPACITY];
    struct tt_schedule_window schedule_window;
    // Zero means no reusable non-baseline choice at the previous snapshot.
    uint8_t previous_reusable[TT_MAX_CAPACITY];
    uint64_t early_evictions, full_evictions, settled_evictions, learned_evictions, pending_evictions;
    uint64_t denied, accepted, discarded, cheap, invalid, expired, reset_rounds;
    uint64_t probation_hits, probation_rejections, blocked_admissions, evicted_rounds, reusable_evictions;
    uint64_t baseline_evictions, unsettled_evictions, readmissions, relearned, relearning_rounds;
    uint64_t timing_samples, classification_ns, lookup_ns;
    double evicted_gain_us, evicted_recent_gain_us;
    uint64_t eligible, evicted_rows, omitted_rows;
    uint8_t sketch[TT_SKETCH_SIZE];
};

static inline void tt_count(struct tt_research *r, enum tt_stat count)
{
    if (r) r->stats[count]++;
}

static inline void tt_record_denial(struct tt_research *r, enum tt_probe_lane lane, enum tt_stat reason,
    const struct tt_key *key, const struct tt_class *c)
{
    if (!r) return;
    tt_count(r, reason);
    unsigned i = reason - TT_STAT_DENY_SLOT;
    r->schedule_window.lane[lane].denied[i]++;
    struct tt_denial_exposure *exposure = &r->schedule_window.denied[i];
    for (unsigned a = 0; a < TT_ARMS; a++) exposure->arms[a] += (key->arms >> a) & 1u;
    if (!c) { exposure->unresident++; return; }
    if (c->remaining) exposure->continuations++;
    else exposure->admissions++;
    const struct tt_arm_stats *baseline = &c->arm[key->baseline];
    if (baseline->valid) {
        exposure->known_cost++;
        exposure->baseline_us += baseline->sum_us / baseline->valid;
    }
}

static inline void tt_record_cap_submission(struct tt_research *r, enum tt_probe_lane lane, int cap_hit, int issued)
{
    if (!r || !cap_hit) return;
    r->schedule_window.lane[lane].stats[TT_LANE_STAT_CAP_SUBMISSIONS]++;
    r->schedule_window.lane[lane].stats[TT_LANE_STAT_CAP_IDLE] += !issued;
}

static inline void tt_record_round_expiration(struct tt_db *db, const struct tt_class *c, enum tt_stat reason)
{
    struct tt_research *r = db->research;
    if (!r) return;
    tt_count(r, reason);
    r->schedule_window.lane[r->probe_trace[c - db->classes].origin_lane].stats[TT_LANE_STAT_EXPIRED]++;
}

static inline void tt_duration_record(struct tt_research *r, enum tt_histogram h, uint64_t ns)
{
    if (!r) return;
    // Bin edges 0.25, 1, 4, 16, 64, 256 and 1024 milliseconds.
    unsigned bin = (tt_bucket(ns / 250000) + 1) / 2;
    r->histograms[h][bin < TT_HIST_BINS ? bin : TT_HIST_BINS - 1]++;
}

static inline void tt_measurement_position(struct tt_research *r, unsigned position, uint64_t word, uint64_t words)
{
    if (!r) return;
    tt_count(r, TT_STAT_ISSUED);
    unsigned bin = tt_bucket(position);
    r->histograms[TT_HIST_POSITION][bin < TT_HIST_BINS ? bin : TT_HIST_BINS - 1]++;
    unsigned portion = words ? (unsigned)(word * TT_HIST_BINS / words) : 0;
    r->histograms[TT_HIST_PROGRESS][portion < TT_HIST_BINS ? portion : TT_HIST_BINS - 1]++;
}

// Mix the key hash once for distinct-key counting independently of cache set placement.
static inline void tt_research_key(struct tt_research *r, uint64_t hash)
{
    hash = tt_spread(hash);
    unsigned bucket = (unsigned)(hash >> (64 - TT_SKETCH_BITS));
    uint64_t remainder = hash << TT_SKETCH_BITS | (1ull << (TT_SKETCH_BITS - 1));
    unsigned rank = (unsigned)__builtin_clzll(remainder) + 1;
    if (rank > r->sketch[bucket]) r->sketch[bucket] = (uint8_t)rank;
    r->eligible++;
    tt_count(r, TT_STAT_ELIGIBLE);
}

static inline double tt_research_distinct(const struct tt_research *r)
{
    unsigned empty = 0;
    double sum = 0;
    for (unsigned i = 0; i < TT_SKETCH_SIZE; i++) {
        empty += r->sketch[i] == 0;
        sum += ldexp(1, -(int)r->sketch[i]);
    }
    const double m = TT_SKETCH_SIZE;
    double estimate = (0.7213 / (1 + 1.079 / m)) * m * m / sum;
    return empty && estimate <= 2.5 * m ? m * log(m / empty) : estimate;
}

static inline struct tt_evicted_row tt_research_row(const struct tt_class *c, struct tt_interval window)
{
    unsigned best = tt_best(c);
    return (struct tt_evicted_row){.key = c->key, .interval = window,
        .gain_us = best == c->key.baseline ? 0 : c->arm[best].gain_us,
        .preferred = c->preferred, .reusable = best, .evidence = c->evidence, .rounds = c->rounds,
        .cheap = c->cheap_rounds, .discarded = c->discarded_rounds};
}

static inline void tt_research_replace(struct tt_db *db, const struct tt_class *c, unsigned slot)
{
    struct tt_research *r = db->research;
    if (db->resident < db->capacity) r->early_evictions++;
    else r->full_evictions++;
    r->set_evictions[slot / db->ways]++;
    r->settled_evictions += c->settled != 0;
    r->learned_evictions += c->preferred != c->key.baseline;
    r->baseline_evictions += c->settled && c->preferred == c->key.baseline;
    r->unsettled_evictions += !c->settled;
    r->pending_evictions += c->remaining != 0;
    r->evicted_rounds += c->rounds;
    if (r->previous_reusable[slot]) tt_count(r, TT_STAT_LOST_REUSABLE_EVICTED);
    r->previous_reusable[slot] = 0;
    r->probe_trace[slot].choice_lane_plus_one = 0;
    struct tt_evicted_row row = tt_research_row(c, r->slots[slot]);
    if (row.reusable != c->key.baseline) {
        r->reusable_evictions++;
        r->evicted_gain_us += row.gain_us;
        r->evicted_recent_gain_us += row.gain_us * tt_heat(c, db->step);
    }
    if (c->evidence || c->settled) {
        uint64_t hash = tt_spread(tt_hash(&c->key, sizeof(c->key)));
        r->lost[hash & (TT_GHOST_BUCKETS - 1)] = (struct tt_ghost){hash, db->step};
    }
    struct tt_interval w = r->slots[slot];
    r->slots[slot] = (struct tt_interval){0};
    if ((c->evidence || w.probes || w.applied) && r->evicted_rows < TT_EVICTED_ROWS) {
        r->evicted[r->evicted_rows++] = row;
    } else {
        r->omitted_rows++;
        r->omitted.visits += w.visits;
        r->omitted.applied += w.applied;
        r->omitted.probes += w.probes;
        r->omitted.applied_gain_us += w.applied_gain_us;
    }
}

static inline int tt_research_readmit(struct tt_db *db, uint64_t hash)
{
    if (!db->research) return 0;
    hash = tt_spread(hash);
    struct tt_ghost *lost = &db->research->lost[hash & (TT_GHOST_BUCKETS - 1)];
    if (!lost->step || lost->hash != hash || db->step - lost->step > 262144) return 0;
    *lost = (struct tt_ghost){0};
    db->research->readmissions++;
    return 1;
}

#endif
