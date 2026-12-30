// Optional research counters. Stores only a distinct-key sketch and one bounded window.
#ifndef HAYT_TILE_TUNE_TELEMETRY_H
#define HAYT_TILE_TUNE_TELEMETRY_H

enum { TT_SKETCH_BITS = 11, TT_SKETCH_SIZE = 1 << TT_SKETCH_BITS, TT_EVICTED_ROWS = 128,
    TT_MAX_SETS = TT_MAX_CAPACITY / 4, TT_RESEARCH_ROWS = 256 };

struct tt_interval {
    uint64_t visits, applied, probes;
    double applied_gain_us;
};

struct tt_evicted_row {
    struct tt_key key;
    struct tt_interval interval;
    double gain_us;
    unsigned preferred, reusable, evidence, rounds;
};

struct tt_research {
    struct tt_interval slots[TT_MAX_CAPACITY], omitted;
    struct tt_evicted_row evicted[TT_EVICTED_ROWS];
    uint64_t set_evictions[TT_MAX_SETS];
    struct tt_ghost lost[TT_GHOST_BUCKETS];
    uint64_t early_evictions, full_evictions, settled_evictions, learned_evictions, pending_evictions;
    uint64_t denied, accepted, discarded, cheap, invalid, expired, reset_rounds;
    uint64_t probation_hits, probation_rejections, blocked_admissions, evicted_rounds, reusable_evictions;
    uint64_t baseline_evictions, unsettled_evictions, readmissions, relearned, relearning_rounds;
    uint64_t timing_samples, classification_ns, lookup_ns;
    double evicted_gain_us, evicted_recent_gain_us;
    uint64_t eligible, evicted_rows, omitted_rows;
    uint8_t sketch[TT_SKETCH_SIZE];
};

// Mix the key hash once for distinct-key counting independently of cache set placement.
static inline void tt_research_key(struct tt_research *r, uint64_t hash)
{
    hash = tt_spread(hash);
    unsigned bucket = (unsigned)(hash >> (64 - TT_SKETCH_BITS));
    uint64_t remainder = hash << TT_SKETCH_BITS | (1ull << (TT_SKETCH_BITS - 1));
    unsigned rank = (unsigned)__builtin_clzll(remainder) + 1;
    if (rank > r->sketch[bucket]) r->sketch[bucket] = (uint8_t)rank;
    r->eligible++;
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
        .preferred = c->preferred, .reusable = best, .evidence = c->evidence, .rounds = c->rounds};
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
