// Optional research counters. Stores only a distinct-key sketch and one bounded window.
#ifndef HAYT_TILE_TUNE_TELEMETRY_H
#define HAYT_TILE_TUNE_TELEMETRY_H

enum { TT_SKETCH_BITS = 11, TT_SKETCH_SIZE = 1 << TT_SKETCH_BITS, TT_EVICTED_ROWS = 128 };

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
    struct tt_interval slots[TT_SLOTS], omitted;
    struct tt_evicted_row evicted[TT_EVICTED_ROWS];
    uint64_t set_evictions[TT_SLOTS / TT_WAYS];
    uint64_t early_evictions, full_evictions, settled_evictions, learned_evictions, pending_evictions;
    uint64_t denied, accepted, discarded, cheap, invalid, expired, reset_rounds;
    uint64_t eligible, evicted_rows, omitted_rows;
    unsigned resident;
    uint8_t sketch[TT_SKETCH_SIZE];
};

// Mix the key hash once for distinct-key counting independently of cache set placement.
static inline void tt_research_key(struct tt_research *r, uint64_t hash)
{
    hash = (hash ^ (hash >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    hash = (hash ^ (hash >> 27)) * UINT64_C(0x94d049bb133111eb);
    hash ^= hash >> 31;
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

static inline void tt_research_replace(struct tt_research *r, const struct tt_class *c, unsigned slot)
{
    if (!c->key.pipelines) { r->resident++; return; }
    if (r->resident < TT_SLOTS) r->early_evictions++;
    else r->full_evictions++;
    r->set_evictions[slot / TT_WAYS]++;
    r->settled_evictions += c->settled != 0;
    r->learned_evictions += c->preferred != c->key.baseline;
    r->pending_evictions += c->remaining != 0;
    struct tt_interval w = r->slots[slot];
    r->slots[slot] = (struct tt_interval){0};
    if ((c->evidence || w.probes || w.applied) && r->evicted_rows < TT_EVICTED_ROWS) {
        r->evicted[r->evicted_rows++] = tt_research_row(c, w);
    } else {
        r->omitted_rows++;
        r->omitted.visits += w.visits;
        r->omitted.applied += w.applied;
        r->omitted.probes += w.probes;
        r->omitted.applied_gain_us += w.applied_gain_us;
    }
}

#endif
