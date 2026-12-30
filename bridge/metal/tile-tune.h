// Apple 10 tile tuner. The caller serializes access and supplies a monotonic clock.
#ifndef HAYT_TILE_TUNE_H
#define HAYT_TILE_TUNE_H
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { TT_ARMS = 4, TT_SLOTS = 256, TT_WAYS = 4, TT_MIN_ROUNDS = 8, TT_SCHEMA = 2 };
enum tt_mode { TT_OFF, TT_LEARN, TT_USE };
enum tt_event { TT_UNCHANGED, TT_SELECTED, TT_REGRESSION };
enum tt_side { TT_DRIVER, TT_32X32, TT_16X16, TT_32X16 };

struct tt_key {
    uint64_t pipelines;
    uint32_t width, height, actions;
    uint16_t formats[10];
    uint8_t draws, instances, work, indirect, samples, baseline, arms, reserved;
};

struct tt_arm_stats {
    uint64_t valid, rejected;
    double sum_us, paired_mean, paired_m2, gain_us;
};

struct tt_class {
    struct tt_key key;
    struct tt_arm_stats arm[TT_ARMS];
    uint64_t visits, last_use, next_visit, started_ns, ticket;
    double round_us[TT_ARMS];
    unsigned rounds, evidence, remaining, pending_arm, preferred, settled, audit, regressions, slow_rounds;
    unsigned cheap_rounds, discarded_rounds, control, baseline_observed;
    unsigned observed[TT_ARMS];
};

struct tt_research;

struct tt_db {
    struct tt_class classes[TT_SLOTS];
    uint64_t step, serial, next_probe_ns, hits, misses, evictions, discoveries, probes, expired;
    uint64_t changes, regressions, refused, save_count, loaded, ineligible;
    struct tt_research *research;
    uint32_t random;
    int changed, suspended;
};

struct tt_choice { unsigned side, preferred; uint64_t ticket; };

static inline uint64_t tt_mix(uint64_t a, uint64_t b)
{
    return (a ^ b) * UINT64_C(1099511628211);
}

static inline uint64_t tt_hash(const void *p, size_t n)
{
    const uint8_t *bytes = p;
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < n; i++) h = tt_mix(h, bytes[i]);
    return h;
}

static inline unsigned tt_bucket(uint64_t n)
{
    return n ? 64u - (unsigned)__builtin_clzll(n) : 0;
}

static inline int tt_key_valid(const struct tt_key *key)
{
    return key->pipelines && key->width && key->width <= 16384 && key->height && key->height <= 16384
        && key->samples == 1 && key->baseline < TT_ARMS && key->arms < (1u << TT_ARMS)
        && (key->arms & (1u << key->baseline)) && (key->arms & (key->arms - 1))
        && key->draws && key->draws <= 64 && key->instances <= 64 && key->work <= 64
        && key->indirect <= 64 && !key->reserved;
}

static inline unsigned tt_best(const struct tt_class *c)
{
    unsigned best = c->key.baseline;
    if (c->evidence < TT_MIN_ROUNDS) return best;
    for (unsigned i = 0; i < TT_ARMS; i++) {
        if (!(c->key.arms & (1u << i)) || i == c->key.baseline || i == c->control) continue;
        const struct tt_arm_stats *s = &c->arm[i];
        double margin = 2.5 * sqrt(s->paired_m2 / ((double)c->evidence * (c->evidence - 1)));
        if (s->gain_us > 2 && s->paired_mean + margin < log(0.95)
            && (best == c->key.baseline || s->paired_mean < c->arm[best].paired_mean - 0.02)) best = i;
    }
    return best;
}

#include "tile-tune-telemetry.h"

static inline struct tt_class *tt_lookup_hashed(struct tt_db *db, const struct tt_key *key, uint64_t hash, int create)
{
    unsigned set = (unsigned)(hash >> 56) % (TT_SLOTS / TT_WAYS);
    struct tt_class *victim = NULL;
    for (unsigned i = set * TT_WAYS; i < (set + 1) * TT_WAYS; i++) {
        struct tt_class *c = &db->classes[i];
        if (c->key.pipelines && !memcmp(&c->key, key, sizeof(*key))) return c;
        // Prefer unused ways, then older classes with no established choice.
        if (c->ticket) continue;
        if (!victim || (victim->key.pipelines && (!c->key.pipelines
            || c->settled < victim->settled
            || (c->settled == victim->settled && c->last_use < victim->last_use)))) victim = c;
    }
    if (!create || !victim) return NULL;
    if (db->research) tt_research_replace(db->research, victim, (unsigned)(victim - db->classes));
    if (victim->key.pipelines) db->evictions++;
    *victim = (struct tt_class){.key = *key, .preferred = key->baseline, .next_visit = 12, .control = TT_ARMS};
    db->discoveries++;
    return victim;
}

static inline struct tt_class *tt_lookup(struct tt_db *db, const struct tt_key *key, int create)
{
    return tt_lookup_hashed(db, key, tt_hash(key, sizeof(*key)), create);
}

static inline void tt_research_choice(struct tt_interval *interval, const struct tt_class *c, int probe)
{
    if (!interval) return;
    if (probe) interval->probes++;
    else if (c->preferred != c->key.baseline) {
        interval->applied++;
        interval->applied_gain_us += c->arm[c->preferred].gain_us;
    }
}

static inline uint32_t tt_random(struct tt_db *db)
{
    uint32_t x = db->random ? db->random : UINT32_C(0x5dfb09df);
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return db->random = x;
}

static inline void tt_retry(struct tt_class *c, unsigned delay)
{
    c->remaining = 0;
    c->next_visit = c->visits + delay;
}

static inline struct tt_choice tt_choose(struct tt_db *db, enum tt_mode mode, const struct tt_key *key,
                                         int can_probe, uint64_t now)
{
    struct tt_choice choice = {.side = key->baseline, .preferred = key->baseline};
    if (mode == TT_OFF || db->suspended || !tt_key_valid(key)) return choice;
    uint64_t hash = tt_hash(key, sizeof(*key));
    struct tt_research *research = db->research;
    if (research) tt_research_key(research, hash);
    struct tt_class *c = tt_lookup_hashed(db, key, hash, 0);
    if (c) db->hits++;
    else {
        db->misses++;
        if (mode == TT_LEARN) c = tt_lookup_hashed(db, key, hash, 1);
    }
    if (!c) {
        if (research) research->denied++;
        return choice;
    }
    struct tt_interval *interval = research ? &research->slots[c - db->classes] : NULL;
    if (interval) interval->visits++;
    choice.side = choice.preferred = c->preferred;
    if (mode != TT_LEARN) { tt_research_choice(interval, c, 0); return choice; }
    c->last_use = ++db->step;
    c->visits++;
    if ((c->ticket || c->remaining) && now - c->started_ns > UINT64_C(3000000000)) {
        if (c->ticket) c->arm[c->pending_arm].rejected++;
        db->expired++;
        if (research) research->expired++;
        c->ticket = 0;
        tt_retry(c, 0);
        db->changed = 1;
    }
    if (!can_probe || c->ticket || c->visits < c->next_visit || now < db->next_probe_ns) {
        tt_research_choice(interval, c, 0);
        return choice;
    }
    if (!c->remaining) {
        c->remaining = c->key.arms;
        c->started_ns = now;
    }
    unsigned rank = tt_random(db) % (unsigned)__builtin_popcount(c->remaining);
    unsigned arm = 0;
    for (; arm < TT_ARMS; arm++) {
        if (!(c->remaining & (1u << arm))) continue;
        if (!rank--) break;
    }
    c->pending_arm = arm;
    c->ticket = (++db->serial << 8) | (uint64_t)(c - db->classes);
    db->next_probe_ns = now + UINT64_C(2000000);
    db->probes++;
    choice.side = arm;
    choice.ticket = c->ticket;
    tt_research_choice(interval, c, 1);
    return choice;
}

static inline int tt_baseline_confident(const struct tt_class *c)
{
    if (c->evidence < TT_MIN_ROUNDS) return 0;
    for (unsigned i = 0; i < TT_ARMS; i++) {
        if (!(c->key.arms & (1u << i)) || i == c->key.baseline || i == c->control) continue;
        const struct tt_arm_stats *s = &c->arm[i];
        double margin = 2.5 * sqrt(s->paired_m2 / ((double)c->evidence * (c->evidence - 1)));
        if (s->paired_mean - margin < log(0.95)) return 0;
    }
    return 1;
}

static inline void tt_clear_evidence(struct tt_class *c)
{
    for (unsigned i = 0; i < TT_ARMS; i++) {
        c->arm[i].paired_mean = c->arm[i].paired_m2 = c->arm[i].gain_us = 0;
    }
    c->evidence = c->settled = c->audit = c->slow_rounds = 0;
    c->preferred = c->key.baseline;
}

static inline enum tt_event tt_feedback(struct tt_db *db, uint64_t ticket, uint64_t now, double us, unsigned observed)
{
    if (!ticket) return TT_UNCHANGED;
    struct tt_class *c = &db->classes[ticket & (TT_SLOTS - 1)];
    if (c->ticket != ticket) return TT_UNCHANGED;
    c->ticket = 0;
    unsigned arm = c->pending_arm;
    struct tt_arm_stats *s = &c->arm[arm];
    db->changed = 1;
    if (!isfinite(us) || us < 1 || us > 50000 || observed == TT_DRIVER || observed >= TT_ARMS
        || (arm != TT_DRIVER && arm != observed) || now - c->started_ns > UINT64_C(3000000000)) {
        s->rejected++;
        if (db->research) db->research->invalid++;
        db->refused++;
        tt_retry(c, 16);
        return TT_UNCHANGED;
    }
    s->valid++;
    s->sum_us += us;
    c->round_us[arm] = us;
    c->observed[arm] = observed;
    c->remaining &= ~(1u << arm);
    if (c->remaining) return TT_UNCHANGED;

    double baseline_us = c->round_us[c->key.baseline];
    if (baseline_us < 8) {
        // A few microseconds of synchronization can dominate these passes.
        c->cheap_rounds++;
        if (db->research) db->research->cheap++;
        tt_retry(c, 512);
        return TT_UNCHANGED;
    }
    // If the driver reports the same dimensions as an explicit arm, that arm
    // is a negative control. Keep genuine driver/forced comparisons distinct
    // when the encoder reports different dimensions.
    unsigned baseline_observed = c->observed[c->key.baseline];
    unsigned control = TT_ARMS;
    for (unsigned i = 0; i < TT_ARMS; i++) {
        if ((c->key.arms & (1u << i)) && i != c->key.baseline && c->observed[i] == baseline_observed)
            control = i;
    }
    if (control < TT_ARMS) {
        double control_us = c->round_us[control];
        if (control_us > 1.25 * baseline_us || baseline_us > 1.25 * control_us) {
            c->discarded_rounds++;
            if (db->research) db->research->discarded++;
            db->refused++;
            tt_retry(c, 8);
            return TT_UNCHANGED;
        }
        baseline_us = sqrt(baseline_us * control_us);
    }
    for (unsigned i = 0; i < TT_ARMS; i++) {
        if (!(c->key.arms & (1u << i))) continue;
        double ratio = c->round_us[i] / baseline_us;
        if (ratio < 0.125 || ratio > 8) {
            db->refused++;
            c->discarded_rounds++;
            if (db->research) db->research->discarded++;
            tt_retry(c, 32);
            return TT_UNCHANGED;
        }
    }
    if (c->baseline_observed && (c->baseline_observed != baseline_observed || c->control != control)) {
        int changed = c->preferred != c->key.baseline;
        tt_clear_evidence(c);
        if (db->research) db->research->reset_rounds++;
        c->baseline_observed = baseline_observed;
        c->control = control;
        tt_retry(c, 4);
        if (changed) { c->regressions++; db->regressions++; return TT_REGRESSION; }
        return TT_UNCHANGED;
    }
    c->baseline_observed = baseline_observed;
    c->control = control;
    if (c->preferred != c->key.baseline && c->round_us[c->preferred] > baseline_us * 1.08) c->slow_rounds++;
    else c->slow_rounds = 0;
    if (c->slow_rounds >= 3) {
        c->regressions++;
        db->regressions++;
        tt_clear_evidence(c);
        if (db->research) db->research->reset_rounds++;
        tt_retry(c, 16);
        return TT_REGRESSION;
    }

    // Age the confidence window without discarding longer-term diagnostic totals.
    if (c->evidence >= 32) {
        c->evidence /= 2;
        for (unsigned i = 0; i < TT_ARMS; i++) c->arm[i].paired_m2 *= 0.5;
    }
    c->evidence++;
    c->rounds++;
    if (db->research) db->research->accepted++;
    for (unsigned i = 0; i < TT_ARMS; i++) {
        if (!(c->key.arms & (1u << i))) continue;
        struct tt_arm_stats *a = &c->arm[i];
        double ratio = log(c->round_us[i] / baseline_us);
        double delta = ratio - a->paired_mean;
        a->paired_mean += delta / c->evidence;
        a->paired_m2 += delta * (ratio - a->paired_mean);
        a->gain_us += (baseline_us - c->round_us[i] - a->gain_us) / c->evidence;
    }
    unsigned old = c->preferred;
    unsigned best = tt_best(c);
    if (best != c->key.baseline) c->preferred = best;
    c->settled = c->preferred != c->key.baseline || tt_baseline_confident(c);
    if (!c->settled || old != c->preferred) c->audit = 0;
    else if (c->audit < 3) c->audit++;
    tt_retry(c, c->settled ? 32u << c->audit : c->evidence < 12 ? 4 : 24);
    if (old == c->preferred) return TT_UNCHANGED;
    db->changes++;
    return TT_SELECTED;
}
#endif
