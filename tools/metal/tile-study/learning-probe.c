/* Synthetic scheduling and estimator diagnostics using the production learner. */
#include <assert.h>
#include <stdio.h>
#include "../../../bridge/metal/tile-tune.h"

enum { EARLY = 32, LATE = 4, SUBMISSIONS = 6000 };
static const char *scenes[] = {"frequent_late_winners", "sparse_late_winners", "misleading_cost_prior"};
static const char *policies[] = {"encoder_order", "rotate_priority", "work_prior_first"};

static struct tt_key synthetic_key(unsigned id)
{
    return (struct tt_key){.pipelines = id + 1, .width = id < EARLY ? 320 : 1280, .height = 720,
        .formats = {115}, .draws = 1, .work = id < EARLY ? 10 : 18, .samples = 1, .arms = 15};
}

static double measured_us(unsigned id, unsigned side, unsigned submission, unsigned scene)
{
    static const double early[] = {100, 100, 95, 97}, late[] = {500, 500, 350, 475};
    if (id >= EARLY && scene == 2) return 5;
    uint64_t noise = tt_spread((uint64_t)submission * 31337 + (uint64_t)id * 23);
    double jitter = (int)(noise % 2501) / 10000.0 - 0.125;
    return (id < EARLY ? early[side] : late[side]) * (1 + jitter);
}

static void schedule(unsigned scene, unsigned policy)
{
    struct tt_db db;
    assert(tt_init(&db, 256, 8, 1, 1));
    struct tt_research *r = calloc(1, sizeof(*r));
    assert(r);
    db.research = r;
    unsigned early_probes = 0, late_probes = 0, first_late = 0, opportunities = 0;
    unsigned late_frames = 0, applied_winners = 0, unused = 0;
    for (unsigned frame = 0; frame < SUBMISSIONS; frame++) {
        int include_late = scene != 1 || frame % 13 == 0;
        unsigned count = EARLY + (include_late ? LATE : 0);
        unsigned offset = policy == 1 ? (unsigned)(tt_spread(frame + 1) % count)
            : policy == 2 && include_late ? EARLY : 0;
        // The alternatives change only which pass has first claim on the same
        // slot. This model can see the whole submission. It does no GPU work.
        uint64_t now = UINT64_C(1000000) * (frame + 1);
        int sampled = 0, opportunity = now >= db.next_probe_ns;
        opportunities += opportunity;
        late_frames += include_late;
        for (unsigned pos = 0; pos < count; pos++) {
            unsigned id = (offset + pos) % count;
            struct tt_key key = synthetic_key(id);
            struct tt_choice choice = tt_choose(&db, TT_LEARN, &key, !sampled, now);
            if (id >= EARLY && scene < 2 && !choice.ticket && choice.side == TT_16X16) applied_winners++;
            if (!choice.ticket) continue;
            sampled = 1;
            if (id < EARLY) early_probes++;
            else late_probes++;
            unsigned observed = choice.side == TT_DRIVER ? TT_32X32 : choice.side;
            enum tt_event event = tt_feedback(&db, choice.ticket, now + 10000,
                measured_us(id, choice.side, frame, scene), observed);
            if (id >= EARLY && event == TT_SELECTED && !first_late) first_late = frame + 1;
        }
        unused += opportunity && !sampled;
    }
    unsigned late_rounds = 0, reusable = 0;
    for (unsigned id = EARLY; id < EARLY + LATE; id++) {
        struct tt_key key = synthetic_key(id);
        const struct tt_class *c = tt_lookup(&db, &key);
        if (!c) continue;
        late_rounds += c->rounds;
        reusable += tt_best(c) != TT_DRIVER;
    }
    assert(early_probes + late_probes == db.probes && db.probes + unused == opportunities);
    printf("%s,%s,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu,%u\n", scenes[scene], policies[policy], early_probes,
        late_probes, late_rounds, first_late, reusable, unused, (unsigned long long)r->accepted,
        (unsigned long long)r->discarded, (unsigned long long)r->cheap,
        late_frames ? 100 * applied_winners / (LATE * late_frames) : 0);
    free(r);
    tt_destroy(&db);
}

static void measured_round(struct tt_db *db, struct tt_class *c, const double us[TT_ARMS], unsigned driver,
                           uint64_t *now)
{
    // Feed a balanced round directly so tests isolate estimator state from sampling.
    c->started_ns = *now += 10000000;
    c->remaining = c->key.arms;
    for (unsigned arm = 0; arm < TT_ARMS; arm++) {
        c->pending_arm = arm;
        c->ticket = (++db->serial << TT_TICKET_BITS) | (uint64_t)(c - db->classes);
        tt_feedback(db, c->ticket, *now + 1000, us[arm], arm == TT_DRIVER ? driver : arm);
    }
}

static void estimator(void)
{
    struct tt_db db;
    assert(tt_init(&db, 256, 8, 0, 0));
    struct tt_key key = synthetic_key(0);
    tt_choose(&db, TT_LEARN, &key, 0, 0);
    struct tt_class *c = tt_lookup(&db, &key);
    assert(c);
    uint64_t now = 0;
    const double gains[] = {100, 100, 85, 103}, neutral[] = {100, 100, 100, 103};
    for (unsigned i = 0; i < 8; i++) measured_round(&db, c, gains, TT_32X32, &now);
    assert(c->preferred == TT_16X16 && tt_best(c) == TT_16X16);
    unsigned audits = 0;
    while (tt_best(c) != TT_DRIVER && audits < 64) {
        measured_round(&db, c, neutral, TT_32X32, &now);
        audits++;
    }
    assert(c->preferred == TT_16X16 && tt_best(c) == TT_DRIVER && c->regressions == 0);
    fprintf(stderr, "Neutral audits: %u rounds, live=%u reusable=%u regressions=%u\n", audits,
        c->preferred, tt_best(c), c->regressions);
    measured_round(&db, c, neutral, TT_32X16, &now);
    assert(c->preferred == TT_DRIVER && !c->evidence && c->rounds == 8 + audits && c->regressions == 1);
    fprintf(stderr, "Driver control change: evidence=%u, lifetime rounds=%u, regressions=%u\n",
        c->evidence, c->rounds, c->regressions);
    tt_destroy(&db);
}

int main(void)
{
    puts("scenario,policy,early_probes,late_probes,late_rounds,first_late_submission,late_reusable,unused_budget,accepted,discarded,cheap,applied_late_winners_pct");
    for (unsigned scene = 0; scene < 3; scene++)
        for (unsigned policy = 0; policy < 3; policy++) schedule(scene, policy);
    estimator();
    return 0;
}
