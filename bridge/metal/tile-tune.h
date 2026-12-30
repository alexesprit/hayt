// Apple 10 tile tuner. The caller serializes access and supplies a monotonic clock.
#ifndef HAYT_TILE_TUNE_H
#define HAYT_TILE_TUNE_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { TT_ARMS = 4, TT_MIN_CAPACITY = 256, TT_MAX_CAPACITY = 4096, TT_TICKET_BITS = 12,
    TT_MIN_ROUNDS = 8, TT_SCHEMA = 2, TT_GHOST_BUCKETS = 2048, TT_COSTLY_BUCKETS = 512 };
#define TT_ROUND_DEADLINE_NS UINT64_C(3000000000)
_Static_assert(TT_MAX_CAPACITY == (1 << TT_TICKET_BITS), "tile ticket must cover every slot");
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
    uint64_t visits, last_use, next_visit, started_ns, ticket, prior_visits;
    double round_us[TT_ARMS];
    unsigned rounds, evidence, remaining, pending_arm, preferred, settled, audit, regressions, slow_rounds;
    unsigned cheap_rounds, discarded_rounds, control, baseline_observed;
    unsigned observed[TT_ARMS];
    uint16_t heat;
    uint8_t relearning;
    uint8_t probe_lease;
};

struct tt_ghost { uint64_t hash, step; };
struct tt_ghost_bucket { struct tt_ghost ways[2]; };
struct tt_research;
struct tt_probe_state;

struct tt_db {
    struct tt_class *classes;
    struct tt_ghost_bucket *probation;
    struct tt_probe_state *scheduler;
    unsigned capacity, ways, set_mask, resident;
    uint64_t step, serial, next_probe_ns, hits, misses, evictions, discoveries, probes, expired;
    uint64_t changes, regressions, refused, save_count, loaded, ineligible;
    struct tt_research *research;
    uint32_t random;
    int value_retention, changed, suspended;
};

struct tt_choice { unsigned side : 4, preferred : 4, cap_denied : 1; uint64_t ticket; };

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

static inline int tt_valid_layout(unsigned capacity, unsigned ways)
{
    return capacity >= TT_MIN_CAPACITY && capacity <= TT_MAX_CAPACITY && !(capacity & (capacity - 1))
        && (ways == 4 || ways == 8);
}

static inline int tt_init(struct tt_db *db, unsigned capacity, unsigned ways, int admission, int retention)
{
    if (!tt_valid_layout(capacity, ways)) return 0;
    struct tt_class *classes = calloc(capacity, sizeof(*classes));
    struct tt_ghost_bucket *probation = admission ? calloc(TT_GHOST_BUCKETS + TT_COSTLY_BUCKETS, sizeof(*probation)) : NULL;
    if (!classes || (admission && !probation)) { free(classes); free(probation); return 0; }
    *db = (struct tt_db){.classes = classes, .probation = probation, .capacity = capacity,
        .ways = ways, .set_mask = capacity / ways - 1, .value_retention = retention};
    return 1;
}

static inline void tt_destroy(struct tt_db *db)
{
    free(db->probation);
    free(db->classes);
    free(db->scheduler);
    *db = (struct tt_db){0};
}

static inline unsigned tt_set(const struct tt_db *db, uint64_t hash)
{
    // Retain the original low set bits, then split those sets at larger capacities.
    return (unsigned)((hash >> 56) | ((hash >> 40) & 0xff00)) & db->set_mask;
}

static inline uint64_t tt_spread(uint64_t hash)
{
    hash = (hash ^ (hash >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    hash = (hash ^ (hash >> 27)) * UINT64_C(0x94d049bb133111eb);
    return hash ^ (hash >> 31);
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

static inline unsigned tt_heat(const struct tt_class *c, uint64_t step)
{
    uint64_t age = (step >> 10) - (c->last_use >> 10);
    return age < 16 ? c->heat >> age : 0;
}

#include "tile-tune-scheduler.h"
#include "tile-tune-telemetry.h"

static inline struct tt_class *tt_find(struct tt_db *db, const struct tt_key *key, unsigned set)
{
    for (unsigned i = set * db->ways; i < (set + 1) * db->ways; i++) {
        struct tt_class *c = &db->classes[i];
        if (c->key.pipelines && !memcmp(&c->key, key, sizeof(*key))) return c;
    }
    return NULL;
}

static inline struct tt_class *tt_lookup(struct tt_db *db, const struct tt_key *key)
{
    return db->classes ? tt_find(db, key, tt_set(db, tt_hash(key, sizeof(*key)))) : NULL;
}

static inline double tt_retention_score(const struct tt_class *c, uint64_t step)
{
    // Keep useful baselines and partial learning. Give recurrent gains more weight.
    // Even a confident decision loses its protection after enough idle accesses.
    uint64_t age = (step - c->last_use) >> 12;
    unsigned heat = tt_heat(c, step);
    double gain = c->preferred == c->key.baseline ? 0 : c->arm[c->preferred].gain_us;
    gain = gain > 0 ? gain : 0;
    double evidence = (c->evidence + (c->settled ? 16 : 0)) * 2;
    return heat + (age < 8 ? (evidence + gain * (1 + tt_bucket(heat))) / (1u << age) : 0);
}

static inline struct tt_class *tt_victim(struct tt_db *db, unsigned set, uint64_t now)
{
    struct tt_class *victim = NULL;
    double lowest = 0;
    for (unsigned i = set * db->ways; i < (set + 1) * db->ways; i++) {
        struct tt_class *c = &db->classes[i];
        if (!c->key.pipelines) return c;
        if (c->ticket && (!db->value_retention || now - c->started_ns <= TT_ROUND_DEADLINE_NS)) continue;
        if (db->value_retention) {
            double score = tt_retention_score(c, db->step);
            if (victim && (score > lowest || (score == lowest && c->last_use >= victim->last_use))) continue;
            lowest = score;
        } else if (victim && (c->settled > victim->settled
            || (c->settled == victim->settled && c->last_use >= victim->last_use))) continue;
        victim = c;
    }
    return victim;
}

static inline int tt_second_touch(struct tt_db *db, const struct tt_key *key, uint64_t hash)
{
    // Reserve a separate history for passes whose geometry or target suggests
    // higher cost. Long gaps are tolerated without probing a one-off pass.
    int costly = key->work >= 16 || key->instances >= 12
        || (key->draws >= 3 && (uint64_t)key->width * key->height >= 2000000);
    unsigned count = costly ? TT_COSTLY_BUCKETS : TT_GHOST_BUCKETS;
    unsigned index = (costly ? TT_GHOST_BUCKETS : 0) + ((unsigned)tt_spread(hash) & (count - 1));
    struct tt_ghost *ways = db->probation[index].ways;
    uint64_t age_limit = costly ? 262144 : 65536;
    for (unsigned i = 0; i < 2; i++) {
        if (!ways[i].step || ways[i].hash != hash) continue;
        int recent = db->step - ways[i].step <= age_limit;
        ways[i].step = db->step;
        return recent;
    }
    unsigned oldest = ways[0].step <= ways[1].step ? 0 : 1;
    ways[oldest] = (struct tt_ghost){hash, db->step};
    return 0;
}

static inline struct tt_class *tt_admit(struct tt_db *db, const struct tt_key *key, uint64_t hash,
                                        unsigned set, uint64_t now)
{
    if (db->probation) {
        int recent = tt_second_touch(db, key, hash);
        if (db->research) {
            db->research->probation_hits += recent;
            db->research->probation_rejections += !recent;
        }
        if (!recent) return NULL;
    }
    struct tt_class *victim = tt_victim(db, set, now);
    if (!victim) {
        if (db->research) db->research->blocked_admissions++;
        return NULL;
    }
    int relearning = tt_research_readmit(db, hash);
    if (victim->key.pipelines) {
        tt_release_probe_lease(db, victim);
        if (db->research) tt_research_replace(db, victim, (unsigned)(victim - db->classes));
        if (victim->ticket) {
            db->expired++;
            if (db->research) {
                db->research->expired++;
                tt_record_round_expiration(db, victim, TT_STAT_EXPIRE_EVICTED_TICKET);
                tt_duration_record(db->research, TT_HIST_ROUND_NS, now - victim->started_ns);
            }
        } else if (victim->remaining) {
            tt_record_round_expiration(db, victim, TT_STAT_EVICTED_PARTIAL);
            tt_duration_record(db->research, TT_HIST_ROUND_NS, now - victim->started_ns);
        }
        db->evictions++;
    } else db->resident++;
    *victim = (struct tt_class){.key = *key, .preferred = key->baseline, .next_visit = 12,
        .control = TT_ARMS, .relearning = relearning};
    if (db->scheduler) db->scheduler->visits[victim - db->classes] = 0;
    db->discoveries++;
    return victim;
}

static inline void tt_research_choice(struct tt_research *r, struct tt_interval *interval, const struct tt_class *c,
    enum tt_probe_lane lane, int probe)
{
    if (!interval) return;
    if (probe) interval->probes++;
    else if (c->preferred != c->key.baseline) {
        double gain = c->arm[c->preferred].gain_us;
        interval->applied++;
        interval->applied_gain_us += gain;
        r->schedule_window.lane[lane].stats[TT_LANE_STAT_APPLIED]++;
        r->schedule_window.lane[lane].applied_gain_us += gain;
        unsigned choice_source = r->probe_trace[interval - r->slots].choice_lane_plus_one;
        if (choice_source) {
            struct tt_lane_stats *source = &r->schedule_window.lane[choice_source - 1];
            source->stats[TT_LANE_STAT_CHOICE_APPLIED]++;
            source->selected_choice_gain_us += gain;
        } else {
            r->schedule_window.preloaded_applications++;
            r->schedule_window.preloaded_gain_us += gain;
        }
        tt_count(r, TT_STAT_OPTIMIZED);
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

static inline void tt_retry(struct tt_db *db, struct tt_class *c, unsigned delay)
{
    tt_release_probe_lease(db, c);
    c->remaining = 0;
    c->next_visit = c->visits + delay;
}

static inline struct tt_choice tt_choose_at(struct tt_db *db, enum tt_mode mode, const struct tt_key *key,
    enum tt_probe_block block, uint64_t now, const struct tt_probe_schedule *schedule, uint64_t word)
{
    struct tt_choice choice = {.side = key->baseline, .preferred = key->baseline};
    if (mode == TT_OFF || !db->classes) return choice;
    if (db->suspended || !tt_key_valid(key)) {
        tt_count(db->research, db->suspended ? TT_STAT_SUSPENDED : TT_STAT_INVALID_KEY);
        return choice;
    }
    uint64_t hash = tt_hash(key, sizeof(*key));
    struct tt_research *research = db->research;
    enum tt_probe_lane lane = schedule ? schedule->lane : TT_LANE_FIXED;
    if (research) tt_research_key(research, hash);
    if (research && mode == TT_LEARN) research->schedule_window.lane[lane].stats[TT_LANE_STAT_OPPORTUNITIES]++;
    if (mode == TT_LEARN) db->step++;
    unsigned set = tt_set(db, hash);
    struct tt_class *c = tt_find(db, key, set);
    if (c) db->hits++;
    else {
        db->misses++;
        if (mode == TT_LEARN) c = tt_admit(db, key, hash, set, now);
    }
    if (!c) {
        if (research) {
            research->denied++;
            if (mode == TT_LEARN) tt_record_denial(research, lane, TT_STAT_DENY_NO_RESIDENT, key, NULL);
        }
        return choice;
    }
    struct tt_interval *interval = research ? &research->slots[c - db->classes] : NULL;
    if (interval) interval->visits++;
    choice.side = choice.preferred = c->preferred;
    if (mode != TT_LEARN) { tt_research_choice(research, interval, c, lane, 0); return choice; }
    if (db->value_retention || research) {
        unsigned heat = tt_heat(c, db->step);
        c->heat = heat < UINT16_MAX ? heat + 1 : heat;
    }
    c->last_use = db->step;
    c->visits++;
    if ((c->ticket || c->remaining) && now - c->started_ns > TT_ROUND_DEADLINE_NS) {
        if (c->ticket) c->arm[c->pending_arm].rejected++;
        db->expired++;
        if (research) {
            research->expired++;
            tt_record_round_expiration(db, c, c->ticket ? TT_STAT_EXPIRE_PENDING : TT_STAT_EXPIRE_PARTIAL);
            tt_duration_record(research, TT_HIST_ROUND_NS, now - c->started_ns);
        }
        c->ticket = 0;
        tt_retry(db, c, 0);
        db->changed = 1;
    }
    enum tt_stat denied = TT_STAT_COUNT;
    if (c->ticket) denied = TT_STAT_DENY_TICKET;
    else if (c->visits < c->next_visit) denied = TT_STAT_DENY_BACKOFF;
    else if (block == TT_PROBE_SLOT_USED) denied = TT_STAT_DENY_SLOT;
    else if (block == TT_PROBE_COUNTER_FULL) denied = TT_STAT_DENY_COUNTER_FULL;
    else if (now < db->next_probe_ns) denied = TT_STAT_DENY_COOLDOWN;
    else if (db->serial == (UINT64_MAX >> TT_TICKET_BITS)) denied = TT_STAT_DENY_SERIAL;
    else {
        if (research) research->schedule_window.lane[lane].stats[TT_LANE_STAT_READY]++;
        if (schedule && db->scheduler) {
            if (!tt_scheduled_probe(schedule, word, c, db->scheduler->visits[c - db->classes], now)) denied = TT_STAT_DENY_SCHEDULER;
            else if (!c->remaining) {
                unsigned active = research ? tt_active_probe_leases(db->scheduler, now) : 0;
                int claimed = tt_claim_probe_lease(db, c, now);
                if (research) {
                    struct tt_schedule_window *w = &research->schedule_window;
                    w->lease_occupancy[active]++;
                    if (active + claimed > w->lease_peak) w->lease_peak = active + claimed;
                }
                if (!claimed) denied = TT_STAT_DENY_ROUND_SLOTS;
            }
        }
    }
    if (denied != TT_STAT_COUNT) {
        choice.cap_denied = research && denied == TT_STAT_DENY_ROUND_SLOTS;
        tt_record_denial(research, lane, denied, key, c);
        tt_research_choice(research, interval, c, lane, 0);
        return choice;
    }
    int continuation = c->remaining != 0;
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
    if (schedule && db->scheduler) db->scheduler->visits[c - db->classes] = (uint32_t)c->visits;
    c->ticket = (++db->serial << TT_TICKET_BITS) | (uint64_t)(c - db->classes);
    db->next_probe_ns = now + UINT64_C(2000000);
    db->probes++;
    choice.side = arm;
    choice.ticket = c->ticket;
    if (research) {
        unsigned slot = (unsigned)(c - db->classes);
        struct tt_probe_trace *trace = &research->probe_trace[slot];
        if (!continuation) {
            trace->origin_lane = lane;
            trace->issued = 0;
        }
        trace->reservation_lane = lane;
        research->issue_ns[slot] = now;
        research->schedule_window.lane[lane].stats[continuation ? TT_LANE_STAT_CONT_RESERVED : TT_LANE_STAT_NEW_RESERVED]++;
        tt_count(research, TT_STAT_RESERVED);
    }
    tt_research_choice(research, interval, c, lane, 1);
    return choice;
}

static inline struct tt_choice tt_choose(struct tt_db *db, enum tt_mode mode, const struct tt_key *key,
                                         int can_probe, uint64_t now)
{
    return tt_choose_at(db, mode, key, can_probe ? TT_PROBE_AVAILABLE : TT_PROBE_SLOT_USED, now, NULL, 0);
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

static inline struct tt_class *tt_ticket_class(struct tt_db *db, uint64_t ticket)
{
    unsigned slot = (unsigned)(ticket & (TT_MAX_CAPACITY - 1));
    if (!ticket || slot >= db->capacity) return NULL;
    struct tt_class *c = &db->classes[slot];
    return c->ticket == ticket ? c : NULL;
}

static inline void tt_measurement_issued(struct tt_db *db, uint64_t ticket, uint64_t now,
    unsigned position, uint64_t word, uint64_t words)
{
    struct tt_research *r = db->research;
    if (!r) return;
    struct tt_class *c = tt_ticket_class(db, ticket);
    if (!c) return;
    struct tt_probe_trace *trace = &r->probe_trace[c - db->classes];
    struct tt_lane_stats *lane = &r->schedule_window.lane[trace->reservation_lane];
    lane->stats[trace->issued ? TT_LANE_STAT_CONT_ISSUED : TT_LANE_STAT_NEW_ISSUED]++;
    if (trace->issued && now >= trace->last_issue_ns)
        tt_duration_record(r, TT_HIST_INTERVAL_NS, now - trace->last_issue_ns);
    trace->issued = 1;
    trace->last_issue_ns = now;
    tt_measurement_position(r, position, word, words);
}

static inline enum tt_event tt_feedback(struct tt_db *db, uint64_t ticket, uint64_t now, double us, unsigned observed)
{
    struct tt_class *c = tt_ticket_class(db, ticket);
    if (!c) {
        if (ticket) tt_count(db->research, TT_STAT_STALE_COMPLETION);
        return TT_UNCHANGED;
    }
    if (db->research) {
        tt_count(db->research, TT_STAT_FEEDBACK);
        uint64_t issued = db->research->issue_ns[c - db->classes];
        if (issued && now >= issued) tt_duration_record(db->research, TT_HIST_FEEDBACK_NS, now - issued);
    }
    c->ticket = 0;
    unsigned arm = c->pending_arm;
    struct tt_arm_stats *s = &c->arm[arm];
    db->changed = 1;
    if (!isfinite(us) || us < 1 || us > 50000 || observed == TT_DRIVER || observed >= TT_ARMS
        || (arm != TT_DRIVER && arm != observed) || now - c->started_ns > TT_ROUND_DEADLINE_NS) {
        s->rejected++;
        if (db->research) {
            db->research->invalid++;
            if (now - c->started_ns > TT_ROUND_DEADLINE_NS) tt_record_round_expiration(db, c, TT_STAT_EXPIRE_FEEDBACK);
            else if (observed == TT_DRIVER || observed >= TT_ARMS || (arm != TT_DRIVER && arm != observed))
                tt_count(db->research, TT_STAT_INVALID_TILE);
            else tt_count(db->research, TT_STAT_INVALID_TIMING);
            tt_duration_record(db->research, TT_HIST_ROUND_NS, now - c->started_ns);
        }
        db->refused++;
        tt_retry(db, c, 16);
        return TT_UNCHANGED;
    }
    s->valid++;
    tt_count(db->research, TT_STAT_VALID);
    s->sum_us += us;
    c->round_us[arm] = us;
    c->observed[arm] = observed;
    c->remaining &= ~(1u << arm);
    if (c->remaining) return TT_UNCHANGED;
    tt_count(db->research, TT_STAT_COMPLETE_ROUND);
    tt_duration_record(db->research, TT_HIST_ROUND_NS, now - c->started_ns);

    double baseline_us = c->round_us[c->key.baseline];
    if (baseline_us < 8) {
        // A few microseconds of synchronization can dominate these passes.
        c->cheap_rounds++;
        if (db->research) db->research->cheap++;
        tt_retry(db, c, 512);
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
            tt_count(db->research, TT_STAT_REJECT_CONTROL);
            if (db->research) db->research->discarded++;
            db->refused++;
            tt_retry(db, c, 8);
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
            tt_count(db->research, TT_STAT_REJECT_RATIO);
            if (db->research) db->research->discarded++;
            tt_retry(db, c, 32);
            return TT_UNCHANGED;
        }
    }
    if (c->baseline_observed && (c->baseline_observed != baseline_observed || c->control != control)) {
        int changed = c->preferred != c->key.baseline;
        tt_clear_evidence(c);
        tt_count(db->research, TT_STAT_RESET_CONTROL);
        if (db->research) db->research->reset_rounds++;
        c->baseline_observed = baseline_observed;
        c->control = control;
        tt_retry(db, c, 4);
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
        tt_count(db->research, TT_STAT_RESET_REGRESSION);
        if (db->research) db->research->reset_rounds++;
        tt_retry(db, c, 16);
        return TT_REGRESSION;
    }

    // Age the confidence window without discarding longer-term diagnostic totals.
    if (c->evidence >= 32) {
        c->evidence /= 2;
        for (unsigned i = 0; i < TT_ARMS; i++) c->arm[i].paired_m2 *= 0.5;
    }
    c->evidence++;
    c->rounds++;
    if (db->research) {
        db->research->accepted++;
        unsigned lane = db->research->probe_trace[c - db->classes].origin_lane;
        db->research->schedule_window.lane[lane].stats[TT_LANE_STAT_ACCEPTED]++;
        db->research->relearning_rounds += c->relearning != 0;
    }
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
    if (db->research && c->relearning && c->settled) {
        db->research->relearned++;
        c->relearning = 0;
    }
    if (!c->settled || old != c->preferred) c->audit = 0;
    else if (c->audit < 3) c->audit++;
    tt_retry(db, c, c->settled ? 32u << c->audit : c->evidence < 12 ? 4 : 24);
    if (old == c->preferred) return TT_UNCHANGED;
    if (db->research) {
        struct tt_probe_trace *trace = &db->research->probe_trace[c - db->classes];
        trace->choice_lane_plus_one = trace->origin_lane + 1;
    }
    db->changes++;
    return TT_SELECTED;
}
#endif
