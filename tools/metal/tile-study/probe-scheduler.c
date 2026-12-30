/* Synthetic streaming replay. Both policies see the same pass order and budget. */
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include "../../../bridge/metal/tile-tune.h"

enum { FRAMES = 24000, EARLY = 32, LATE = 4, LARGE = 768, KEYS = LARGE + 2 * (EARLY + LATE), FLIGHT = 8 };
enum scenario { FREQUENT, SPARSE, CHEAP, WORKING_SET, TRANSITIONS, SCENARIOS };
static const char *names[] = {"frequent_late", "sparse_late", "cheap_high_work", "working_set", "transitions"};
struct probe { uint64_t ticket; unsigned id, arm, frame; };
struct trial {
    unsigned issued[KEYS], seen[KEYS], learned[KEYS];
    unsigned first, targets, target_probes, starved, target_starved, ready, got_evidence;
    double saved_us, potential_us;
};

static struct tt_key make_key(unsigned id)
{
    // Vary work independently of the winner, including an expensive small pass.
    return (struct tt_key){.pipelines = id + 1, .width = id % 3 ? 320 : 1280, .height = 720,
        .formats = {115}, .draws = 1, .work = id % 2 ? 10 : 18, .samples = 1, .arms = 15};
}

static int winner(enum scenario scene, unsigned id)
{
    if (scene == CHEAP) return 0;
    if (scene == WORKING_SET) return id % 5 == 0;
    return id % (EARLY + LATE) >= EARLY;
}

static double time_us(enum scenario scene, unsigned id, unsigned arm)
{
    static const double early[] = {100, 100, 95, 97}, late[] = {500, 500, 350, 475};
    if (scene == CHEAP && id >= EARLY) return 5;
    return winner(scene, id) ? late[arm] : early[arm];
}

static void finish(struct tt_db *db, struct trial *trial, struct probe *p, enum scenario scene,
                   uint64_t frame, unsigned seed)
{
    if (!p->ticket) return;
    // A completion arrives four submits after issue, giving the ticket time to block another sample.
    unsigned observed = p->arm == TT_DRIVER ? TT_32X32 : p->arm;
    uint64_t random = tt_spread((uint64_t)p->frame * 31337 + (uint64_t)p->id * 23 + seed);
    double jitter = (int)(random % 2501) / 10000.0 - 0.125;
    struct tt_key key = make_key(p->id);
    const struct tt_class *owner = tt_ticket_class(db, p->ticket);
    assert(!owner || owner == tt_lookup(db, &key));
    tt_count(db->research, TT_STAT_GPU_CALLBACK);
    tt_feedback(db, p->ticket, frame * UINT64_C(1000000) + 50000,
        time_us(scene, p->id, p->arm) * (1 + jitter), observed);
    const struct tt_class *c = tt_lookup(db, &key);
    if (c && winner(scene, p->id) && tt_best(c) != TT_DRIVER && !trial->learned[p->id]) {
        trial->learned[p->id] = 1;
        if (!trial->first) trial->first = (unsigned)frame;
    }
    assert(!tt_ticket_class(db, p->ticket));
    *p = (struct probe){0};
}

static void replay(enum scenario scene, int reserved, unsigned seed, unsigned probe_budget)
{
    struct tt_db db;
    assert(tt_init(&db, 4096, 8, 1, 1));
    if (reserved) assert(tt_enable_scheduler(&db));
    struct tt_research *r = calloc(1, sizeof(*r));
    assert(r);
    db.research = r;
    db.random = seed;
    struct trial trial = {0};
    struct probe pending[FLIGHT] = {0};
    uint64_t passes = 0, previously_issued = 0;
    uint64_t start = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    for (unsigned frame = 1; frame <= FRAMES; frame++) {
        finish(&db, &trial, &pending[(frame + FLIGHT - 4) % FLIGHT], scene, frame, seed);
        unsigned count = scene == SPARSE && frame % 13 ? EARLY : EARLY + LATE;
        unsigned base = scene == TRANSITIONS && frame / 4000 % 2 ? EARLY + LATE : 0;
        unsigned words = 100 * count;
        struct tt_probe_schedule schedule = tt_schedule(frame + seed, words);
        uint64_t now = UINT64_C(1000000) * frame;
        int sampled = 0, cap_hit = 0;
        for (unsigned pos = 0; pos < count; pos++) {
            unsigned id = scene == WORKING_SET ? (frame * 17 + pos * 3) % LARGE : base + pos;
            struct tt_key key = make_key(id);
            trial.seen[id]++;
            enum tt_probe_block block = sampled || db.probes >= probe_budget ? TT_PROBE_SLOT_USED : TT_PROBE_AVAILABLE;
            struct tt_choice choice = tt_choose_at(&db, TT_LEARN, &key, block,
                now, reserved ? &schedule : NULL, 100 * pos);
            cap_hit |= choice.cap_denied;
            passes++;
            if (winner(scene, id)) {
                double best = time_us(scene, id, TT_16X16);
                trial.potential_us += time_us(scene, id, TT_DRIVER) - best;
                if (!choice.ticket) trial.saved_us += time_us(scene, id, TT_DRIVER) - time_us(scene, id, choice.side);
            }
            if (!choice.ticket) continue;
            assert(!sampled && now - previously_issued >= 2000000);
            assert(!pending[frame % FLIGHT].ticket);
            assert(tt_ticket_class(&db, choice.ticket) == tt_lookup(&db, &key));
            sampled = 1;
            previously_issued = now;
            pending[frame % FLIGHT] = (struct probe){.ticket = choice.ticket, .id = id, .arm = choice.side, .frame = frame};
            trial.issued[id]++;
            trial.target_probes += winner(scene, id);
            tt_measurement_issued(&db, choice.ticket, now, pos + 1, 100 * pos, words);
        }
        tt_record_cap_submission(r, reserved ? schedule.lane : TT_LANE_FIXED, cap_hit, sampled);
    }
    for (uint64_t frame = FRAMES + 1; frame <= FRAMES + 4; frame++)
        finish(&db, &trial, &pending[(frame + FLIGHT - 4) % FLIGHT], scene, frame, seed);
    double ns_per_pass = (clock_gettime_nsec_np(CLOCK_MONOTONIC) - start) / (double)passes;
    unsigned choices = 0;
    for (unsigned id = 0; id < KEYS; id++) {
        struct tt_key key = make_key(id);
        const struct tt_class *c = tt_lookup(&db, &key);
        if (trial.seen[id] >= 12) {
            trial.ready++;
            trial.starved += trial.issued[id] == 0;
            if (winner(scene, id)) {
                trial.targets++;
                trial.target_starved += trial.issued[id] == 0;
            }
        }
        trial.got_evidence += c && c->evidence >= TT_MIN_ROUNDS;
        choices += trial.learned[id];
    }
    assert(db.probes == r->stats[TT_STAT_ISSUED]);
    assert(db.probes <= probe_budget && db.probes <= FRAMES / 2);
    assert(r->stats[TT_STAT_GPU_CALLBACK] == db.probes);
    assert(db.probes == r->stats[TT_STAT_FEEDBACK] + r->stats[TT_STAT_STALE_COMPLETION]);
    struct tt_lane_stats summary = {0};
    for (unsigned lane = 0; lane < TT_LANE_COUNT; lane++) {
        const struct tt_lane_stats *source = &r->schedule_window.lane[lane];
        for (unsigned i = 0; i < TT_LANE_STAT_COUNT; i++) summary.stats[i] += source->stats[i];
        for (unsigned i = 0; i < TT_DENIAL_COUNT; i++) summary.denied[i] += source->denied[i];
        summary.applied_gain_us += source->applied_gain_us;
        summary.selected_choice_gain_us += source->selected_choice_gain_us;
    }
    assert(summary.stats[TT_LANE_STAT_OPPORTUNITIES] == passes);
    assert(summary.stats[TT_LANE_STAT_NEW_RESERVED] + summary.stats[TT_LANE_STAT_CONT_RESERVED] == db.probes);
    assert(summary.stats[TT_LANE_STAT_NEW_ISSUED] + summary.stats[TT_LANE_STAT_CONT_ISSUED] == db.probes);
    assert(summary.stats[TT_LANE_STAT_ACCEPTED] == r->accepted);
    assert(summary.stats[TT_LANE_STAT_APPLIED] == r->stats[TT_STAT_OPTIMIZED]);
    assert(summary.stats[TT_LANE_STAT_APPLIED] == summary.stats[TT_LANE_STAT_CHOICE_APPLIED]
        + r->schedule_window.preloaded_applications);
    assert(fabs(summary.applied_gain_us - summary.selected_choice_gain_us
        - r->schedule_window.preloaded_gain_us) < 0.001);
    assert(summary.stats[TT_LANE_STAT_CAP_IDLE] <= summary.stats[TT_LANE_STAT_CAP_SUBMISSIONS]);
    for (unsigned i = 0; i < TT_DENIAL_COUNT; i++) {
        const struct tt_denial_exposure *exposure = &r->schedule_window.denied[i];
        assert(summary.denied[i] == r->stats[TT_STAT_DENY_SLOT + i]);
        assert(summary.denied[i] == exposure->admissions + exposure->continuations + exposure->unresident);
    }
    printf("%s,%s,%u,%llu,%llu,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu,%llu,%.3f,%.2f,%.2f\n",
        names[scene], reserved ? "reserved" : "fixed", seed, (unsigned long long)passes,
        (unsigned long long)db.probes, trial.ready, trial.starved, trial.targets, trial.target_starved,
        trial.target_probes, trial.got_evidence, trial.first, choices, (unsigned long long)r->stats[TT_STAT_COMPLETE_ROUND],
        (unsigned long long)r->accepted, (unsigned long long)r->expired, (unsigned long long)r->cheap,
        db.probes ? trial.saved_us / db.probes : 0, trial.potential_us ? trial.saved_us * 100 / trial.potential_us : 0,
        ns_per_pass);
    free(r);
    tt_destroy(&db);
}

static unsigned hot_cost(int reserved, int telemetry)
{
    struct tt_db db;
    assert(tt_init(&db, 4096, 8, 0, 1));
    if (reserved) assert(tt_enable_scheduler(&db));
    if (telemetry) { db.research = calloc(1, sizeof(*db.research)); assert(db.research); }
    struct tt_key key = make_key(1);
    tt_choose(&db, TT_LEARN, &key, 0, 0);
    struct tt_class *c = tt_lookup(&db, &key);
    assert(c);
    uint64_t start = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    unsigned issued = 0;
    for (unsigned i = 0; i < 1000000; i++) {
        uint64_t now = (uint64_t)(i + 1) * 1000000;
        struct tt_probe_schedule schedule = tt_schedule(i + 1, 1000);
        struct tt_choice ch = tt_choose_at(&db, TT_LEARN, &key, TT_PROBE_AVAILABLE, now,
            reserved ? &schedule : NULL, i % 1000);
        if (!ch.ticket) continue;
        issued++;
        tt_measurement_issued(&db, ch.ticket, now, 1, i % 1000, 1000);
        tt_feedback(&db, ch.ticket, now + 1000, time_us(FREQUENT, 1, ch.side),
            ch.side == TT_DRIVER ? TT_32X32 : ch.side);
    }
    fprintf(stderr, "%s hot lookup telemetry=%s: %.2f ns/iteration, %u probes\n", reserved ? "reserved" : "fixed",
        telemetry ? "on" : "off",
        (clock_gettime_nsec_np(CLOCK_MONOTONIC) - start) / 1000000.0, issued);
    free(db.research);
    tt_destroy(&db);
    return issued;
}

int main(int argc, char **argv)
{
    assert(argc <= 2);
    unsigned budget = argc == 2 ? (unsigned)strtoul(argv[1], NULL, 10) : FRAMES / 2;
    assert(budget > 0 && budget <= FRAMES / 2);
    fprintf(stderr, "class=%zu bytes, planner=%zu bytes, telemetry=%zu bytes, scheduler at 4096=%zu bytes, budget=%u\n",
        sizeof(struct tt_class), sizeof(struct tt_probe_schedule), sizeof(struct tt_research),
        sizeof(struct tt_probe_state) + 4096 * sizeof(uint32_t), budget);
    puts("scenario,policy,seed,passes,probes,recurring,starved,targets,starved_targets,target_probes,classes_evidence8,first_target_ms,targets_ever_learned,complete_blocks,accepted,expired,cheap,captured_us_per_probe,captured_pct,ns_per_pass");
    const unsigned seeds[] = {163, 9173, 54443};
    for (unsigned i = 0; i < sizeof(seeds) / sizeof(*seeds); i++)
        for (enum scenario scene = FREQUENT; scene < SCENARIOS; scene++) {
            replay(scene, i & 1, seeds[i], budget);
            replay(scene, !(i & 1), seeds[i], budget);
        }
    for (int reserved = 0; reserved < 2; reserved++) {
        unsigned count = hot_cost(reserved, 0);
        for (unsigned i = 0; i < 7; i++) assert(hot_cost(reserved, !(i & 2)) == count);
    }
    return 0;
}
