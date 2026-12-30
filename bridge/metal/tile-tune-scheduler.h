// Apple 10 research scheduler. The render stream is consumed once in its original order.
#ifndef HAYT_TILE_TUNE_SCHEDULER_H
#define HAYT_TILE_TUNE_SCHEDULER_H

enum tt_probe_lane { TT_LANE_FIXED, TT_LANE_DISCOVERY, TT_LANE_VALUE, TT_LANE_COUNT };
struct tt_probe_schedule { uint64_t start_word, fallback_word; enum tt_probe_lane lane; };

enum { TT_SCHED_ROUND_CAP = 24 };
struct tt_probe_lease { uint64_t started_ns; unsigned slot_plus_one; };
struct tt_probe_state {
    struct tt_probe_lease rounds[TT_SCHED_ROUND_CAP];
    uint32_t visits[];
};

static inline int tt_enable_scheduler(struct tt_db *db)
{
    if (db->scheduler) return 1;
    db->scheduler = calloc(1, sizeof(*db->scheduler) + db->capacity * sizeof(uint32_t));
    return db->scheduler != NULL;
}

static inline void tt_release_probe_lease(struct tt_db *db, struct tt_class *c)
{
    if (!c->probe_lease) return;
    db->scheduler->rounds[c->probe_lease - 1].slot_plus_one = 0;
    c->probe_lease = 0;
}

static inline int tt_claim_probe_lease(struct tt_db *db, struct tt_class *c, uint64_t now)
{
    for (unsigned i = 0; i < TT_SCHED_ROUND_CAP; i++) {
        struct tt_probe_lease *lease = &db->scheduler->rounds[i];
        if (lease->slot_plus_one) {
            if (now - lease->started_ns <= TT_ROUND_DEADLINE_NS) continue;
            // Reclaim scheduler credit when a pass goes away. The old key's
            // ticket and round still follow the ordinary timeout on feedback/visit.
            db->classes[lease->slot_plus_one - 1].probe_lease = 0;
        }
        *lease = (struct tt_probe_lease){now, (unsigned)(c - db->classes) + 1};
        c->probe_lease = (uint8_t)(i + 1);
        return 1;
    }
    return 0;
}

static inline unsigned tt_active_probe_leases(const struct tt_probe_state *state, uint64_t now)
{
    unsigned active = 0;
    for (unsigned i = 0; i < TT_SCHED_ROUND_CAP; i++) {
        const struct tt_probe_lease *lease = &state->rounds[i];
        active += lease->slot_plus_one && now - lease->started_ns <= TT_ROUND_DEADLINE_NS;
    }
    return active;
}

static inline struct tt_probe_schedule tt_schedule(uint64_t seed, uint64_t words)
{
    uint64_t roll = tt_spread(seed);
    unsigned lane = (unsigned)roll & 3;
    uint64_t eighth = words / 8;
    unsigned start = lane == 1 ? 6 + ((roll >> 16) & 1) : 1 + (roll >> 32) % 7;
    return (struct tt_probe_schedule){
        .start_word = eighth * start, .fallback_word = words - eighth,
        .lane = lane == 0 ? TT_LANE_FIXED : lane == 1 ? TT_LANE_DISCOVERY : TT_LANE_VALUE,
    };
}

static inline int tt_scheduled_probe(const struct tt_probe_schedule *s, uint64_t word,
    const struct tt_class *c, uint32_t last_probe_visit, uint64_t now)
{
    if (s->lane == TT_LANE_FIXED) return 1;
    // Keep progressing classes moving through the minimum evidence gate, and
    // rescue aging blocks. The discovery lane still reserves later positions.
    if (s->lane == TT_LANE_VALUE) {
        if (c->remaining && now - c->started_ns >= TT_ROUND_DEADLINE_NS / 3) return 1;
        if (c->evidence >= 3 && c->evidence < TT_MIN_ROUNDS && c->discarded_rounds <= c->rounds) return 1;
    }
    if (word < s->start_word) return 0;
    // Complete an already sampled round when this lane reaches the class.
    if (c->remaining || word >= s->fallback_word) return 1;
    uint32_t debt = (uint32_t)c->visits - last_probe_visit;
    const struct tt_arm_stats *baseline = &c->arm[c->key.baseline];
    // Test thresholds by multiplication. The absolute mean is a priority hint,
    // distinct from the paired estimator and independent of render dimensions.
    int cheap = baseline->valid && baseline->sum_us < 8.0 * baseline->valid;
    int noisy = c->discarded_rounds > 2 && c->discarded_rounds > c->rounds;
    if (cheap || noisy || c->settled) return debt >= 512;
    if (s->lane == TT_LANE_DISCOVERY) return c->evidence < TT_MIN_ROUNDS && debt >= 24;
    return debt >= 128 || (baseline->valid && baseline->sum_us >= 24.0 * baseline->valid);
}

#endif
