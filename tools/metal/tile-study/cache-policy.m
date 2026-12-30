// Replay the live Apple 10 cache policies. Access order and discovery time are modeled.
#import <Foundation/Foundation.h>
#include <time.h>
#include "../../../bridge/metal/tile-tune-store.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "cache-policy:%d: %s\n", __LINE__, #x); exit(1); } } while (0)
enum { SURVIVORS = 256, ACCESS_COUNT = 120000, TAIL_START = 4096, MAX_KEYS = ACCESS_COUNT + TAIL_START };
enum scenario { SURVIVOR, TRANSIENT, BURSTS, LARGE, SCENES, CONFLICT, RARE };
static const char *names[] = {"survivors", "transient", "bursts", "large", "scenes", "conflict", "rare"};

struct workload { struct tt_key key; double gain; unsigned preferred; };

static unsigned next_random(uint32_t *state)
{
    uint32_t bits = *state;
    bits ^= bits << 13; bits ^= bits >> 17; bits ^= bits << 5;
    return *state = bits;
}

static struct tt_key generated_key(unsigned index, uint64_t group)
{
    return (struct tt_key){.pipelines = tt_spread(index + group), .width = 320, .height = 180,
        .formats = {115}, .draws = 1, .instances = 6, .work = 10, .samples = 1, .arms = 15};
}

static unsigned weighted_pick(const uint64_t weights[SURVIVORS], uint32_t *seed)
{
    uint64_t target = next_random(seed) % weights[SURVIVORS - 1];
    unsigned low = 0, high = SURVIVORS - 1;
    while (low < high) {
        unsigned mid = (low + high) / 2;
        if (target < weights[mid]) high = mid;
        else low = mid + 1;
    }
    return low;
}

static void make_trace(enum scenario scenario, struct workload *work, unsigned *trace, const uint64_t *weights)
{
    uint32_t seed = 54554;
    for (unsigned i = SURVIVORS; i < MAX_KEYS; i++) {
        double gain = i < TAIL_START && i % 5 == 0 ? 8 + (i % 67) : 0;
        work[i] = (struct workload){generated_key(i, 1000000), gain, TT_16X16};
    }
    struct tt_db placement = {.set_mask = 1023};
    if (scenario == CONFLICT) {
        for (unsigned i = 0, n = 0; n < 12; i++) {
            struct tt_key key = generated_key(i, 2000000);
            if (!tt_set(&placement, tt_hash(&key, sizeof(key)))) {
                work[256 + n] = (struct workload){key, n < 6 ? 100.0 : 0, TT_16X16};
                n++;
            }
        }
    }
    if (scenario == RARE) {
        work[4095].key.work = 18;
        work[4095].gain = 1800;
    }
    for (unsigned i = 0; i < ACCESS_COUNT; i++) {
        unsigned value = next_random(&seed);
        unsigned hot = weighted_pick(weights, &seed);
        switch (scenario) {
        case SURVIVOR: trace[i] = hot; break;
        case TRANSIENT: trace[i] = value % 100 < 30 ? TAIL_START + i : hot; break;
        case BURSTS: trace[i] = value % 100 < 10 ? TAIL_START + i : value % 100 < 32
            ? TAIL_START + (i / 400) * 400 + (value >> 7) % 32 : hot; break;
        case LARGE: trace[i] = value % 100 < 13 ? TAIL_START + i : 256 + (value >> 7) % 900; break;
        case SCENES: trace[i] = value % 100 < 15 ? TAIL_START + i : value % 100 < 30 ? hot
            : 256 + (i / 40000 % 2) * 500 + (value >> 7) % 500; break;
        case CONFLICT: trace[i] = 256 + (value % 100 < 80 ? (value >> 7) % 6 : 6 + (value >> 7) % 6); break;
        case RARE: trace[i] = i % 769 == 0 ? 4095 : value % 100 < 56 ? TAIL_START + i : hot; break;
        }
    }
}

static void model_measurement(struct tt_class *c, const struct workload *w)
{
    // A fixed observation budget keeps the model focused on lost residency.
    // The real learner interleaves GPU measurements with contention and noise.
    if (!c || c->settled || c->visits < 12 || c->visits % 4) return;
    c->evidence = ++c->rounds;
    c->control = TT_ARMS;
    c->baseline_observed = TT_32X32;
    for (unsigned a = 0; a < TT_ARMS; a++) c->arm[a].valid = c->rounds;
    if (c->evidence < TT_MIN_ROUNDS) return;
    if (w->gain > 2) {
        c->preferred = w->preferred;
        c->arm[c->preferred].gain_us = w->gain;
        c->arm[c->preferred].paired_mean = -0.35;
    }
    c->settled = 1;
}

static void replay(const struct workload *work, const unsigned *trace, enum scenario scenario, unsigned capacity,
                   unsigned ways, unsigned admit, unsigned retain)
{
    struct tt_db db;
    CHECK(tt_init(&db, capacity, ways, admit, retain));
    struct tt_research *r = calloc(1, sizeof(*r));
    CHECK(r);
    db.research = r;
    double possible = 0, captured = 0, rare = 0, possible_rare = 0, phase[3] = {0}, phase_ideal[3] = {0};
    for (unsigned i = 0; i < ACCESS_COUNT; i++) {
        unsigned index = trace[i], part = i / 40000;
        const struct workload *w = &work[index];
        struct tt_choice choice = tt_choose(&db, TT_LEARN, &w->key, 0, i);
        double learned = choice.preferred != w->key.baseline ? w->gain : 0;
        possible += w->gain; captured += learned;
        phase[part] += learned; phase_ideal[part] += w->gain;
        if (scenario == RARE && index == 4095) { rare += learned; possible_rare += w->gain; }
        model_measurement(tt_lookup(&db, &w->key), w);
    }
    printf("%s,%u,%u,%u,%u,%llu,%llu,%llu,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n",
        names[scenario], capacity, ways, admit, retain, db.hits, db.misses, db.discoveries, db.resident, db.evictions,
        r->early_evictions, r->probation_rejections, r->reusable_evictions, r->baseline_evictions, r->evicted_rounds,
        r->readmissions, captured / ACCESS_COUNT, 100 * captured / possible, possible_rare ? 100 * rare / possible_rare : 0,
        100 * phase[0] / phase_ideal[0], 100 * phase[1] / phase_ideal[1], 100 * phase[2] / phase_ideal[2]);
    CHECK(db.hits + db.misses == ACCESS_COUNT && db.evictions == r->full_evictions + r->early_evictions);
    free(r);
    tt_destroy(&db);
}

static void persistence(NSString *path, const struct tt_class *examples, unsigned capacity)
{
    struct tt_db live, resumed;
    CHECK(tt_init(&live, capacity, 4, 1, 1));
    size_t size = 0;
    for (unsigned i = 0; live.resident < capacity; i++) {
        CHECK(i < 100000);
        struct tt_class sample = examples[i % SURVIVORS];
        sample.key.pipelines = tt_spread(i + 4000000);
        tt_seed(&live, &sample);
    }
    unsigned reusable = 0;
    for (unsigned i = 0; i < capacity; i++) reusable += live.classes[i].preferred != live.classes[i].key.baseline;
    uint64_t write_ns = 0, read_ns = 0;
    for (unsigned i = 0; i < 4; i++) @autoreleasepool {
        CHECK(tt_init(&resumed, capacity, 4, 0, 1));
        uint64_t start = clock_gettime_nsec_np(CLOCK_MONOTONIC);
        CHECK(tt_write_cache(path, @"offline capacity study", &live));
        uint64_t after_write = clock_gettime_nsec_np(CLOCK_MONOTONIC);
        CHECK(tt_read_cache(path, @"offline capacity study", &resumed) == (int)capacity);
        uint64_t after_read = clock_gettime_nsec_np(CLOCK_MONOTONIC);
        if (i) { write_ns += after_write - start; read_ns += after_read - after_write; }
        unsigned restored = 0;
        for (unsigned j = 0; j < capacity; j++) {
            const struct tt_class *c = &live.classes[j];
            struct tt_choice choice = tt_choose(&resumed, TT_USE, &c->key, 1, 0);
            CHECK(!choice.ticket && choice.side == c->preferred);
            restored += choice.side != c->key.baseline;
        }
        CHECK(restored == reusable && !resumed.probes);
        tt_destroy(&resumed);
        size = [[[NSFileManager defaultManager] attributesOfItemAtPath:path error:nil][NSFileSize] unsignedLongLongValue];
    }
    printf("%u,%zu,%zu,%zu,%.3f,%.3f,%u\n", capacity, capacity * sizeof(*live.classes),
        (TT_GHOST_BUCKETS + TT_COSTLY_BUCKETS) * sizeof(*live.probation), size, write_ns / 3e6, read_ns / 3e6, reusable);
    tt_destroy(&live);
}

static void lookup_cost(const struct workload *work, unsigned capacity, unsigned ways)
{
    enum { ITERATIONS = 300000 };
    struct tt_db db;
    CHECK(tt_init(&db, capacity, ways, 1, 1));
    uint64_t *hashes = malloc(MAX_KEYS * sizeof(*hashes));
    CHECK(hashes);
    for (unsigned i = 0; i < MAX_KEYS; i++) hashes[i] = tt_hash(&work[i].key, sizeof(struct tt_key));
    const struct tt_key *key = &work[0].key;
    tt_choose(&db, TT_LEARN, key, 0, 0);
    tt_choose(&db, TT_LEARN, key, 0, 0);
    uint64_t start = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    for (unsigned i = 0; i < ITERATIONS; i++) tt_choose(&db, TT_USE, key, 0, 0);
    uint64_t after_lookup = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    for (unsigned i = 0; i < ITERATIONS; i++) {
        unsigned index = i % 2 ? (i & 255) : TAIL_START + i % ACCESS_COUNT;
        db.step++;
        db.hits += tt_second_touch(&db, &work[index].key, hashes[index]);
    }
    uint64_t after_admission = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    CHECK(db.hits >= ITERATIONS);
    printf("%u,%u,%.2f,%.2f\n", capacity, ways, (after_lookup - start) / (double)ITERATIONS,
        (after_admission - after_lookup) / (double)ITERATIONS);
    free(hashes);
    tt_destroy(&db);
}

int main(int argc, char **argv)
{
    CHECK(argc == 3);
    @autoreleasepool {
        NSData *data = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:argv[1]]];
        CHECK(data);
        NSArray *rows = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil][@"classes"];
        CHECK(rows.count == SURVIVORS);
        struct workload *work = calloc(MAX_KEYS, sizeof(*work));
        unsigned *trace = calloc(ACCESS_COUNT, sizeof(*trace));
        CHECK(work && trace);
        struct tt_class examples[SURVIVORS] = {0};
        uint64_t weights[SURVIVORS], total = 0;
        for (unsigned i = 0; i < SURVIVORS; i++) {
            CHECK(tt_parse_row(rows[i], &examples[i]));
            const struct tt_class *c = &examples[i];
            work[i] = (struct workload){c->key, c->preferred == c->key.baseline ? 0 : c->arm[c->preferred].gain_us, c->preferred};
            total += c->prior_visits;
            weights[i] = total;
        }
        CHECK(total);
        puts("scenario,capacity,ways,admission,retention,hits,misses,admissions,resident,evictions,placement_evictions,probation_rejections,lost_choices,lost_baselines,lost_rounds,known_readmissions,gain_us_per_access,value_pct,rare_value_pct,phase1_pct,phase2_pct,phase3_pct");
        for (enum scenario s = SURVIVOR; s <= RARE; s++) {
            make_trace(s, work, trace, weights);
            for (unsigned cap = 256; cap <= 4096; cap *= 2)
                for (unsigned ways = 4; ways <= 8; ways *= 2)
                    for (unsigned admit = 0; admit <= 1; admit++)
                        for (unsigned retain = 0; retain <= 1; retain++) replay(work, trace, s, cap, ways, admit, retain);
        }
        puts("capacity,class_bytes,admission_bytes,compact_bytes,write_ms,startup_ms,reusable_restored");
        NSString *path = [NSString stringWithUTF8String:argv[2]];
        for (unsigned cap = 256; cap <= 4096; cap *= 2) persistence(path, examples, cap);
        puts("capacity,ways,hot_use_ns,second_touch_ns");
        for (unsigned cap = 256; cap <= 4096; cap *= 2)
            for (unsigned ways = 4; ways <= 8; ways *= 2) lookup_cost(work, cap, ways);
        free(trace);
        free(work);
    }
    return 0;
}
