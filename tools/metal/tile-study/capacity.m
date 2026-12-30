// Offline lookup and JSON costs using a retained-cache replay and a synthetic long tail.
#import <Foundation/Foundation.h>
#include <stdio.h>
#include <time.h>
#include "../../../bridge/metal/tile-tune-store.h"

enum { HOT = 256, TAIL = 4096, ACCESS_COUNT = 200000, WARMUP = 50000 };

struct access {
    struct tt_key key;
    uint64_t hash;
    unsigned settled, useful;
};

struct result { unsigned misses, hot_misses, evictions, free_slot_evictions, useful_evictions; double ns; };

static unsigned random32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

static struct result run(const struct access *keys, const unsigned *trace, unsigned capacity,
                         unsigned ways, int protect)
{
    struct result result = {0};
    struct tt_class *slots = calloc(capacity, sizeof(*slots));
    uint64_t ghost[1024] = {0};
    unsigned occupied = 0, sets = capacity / ways;
    unsigned shift = sets <= 256 ? 56 : 64 - (unsigned)__builtin_ctz(sets);
    uint64_t begin = 0;
    for (unsigned q = 0; q < ACCESS_COUNT; q++) {
        if (q == WARMUP) begin = clock_gettime_nsec_np(CLOCK_MONOTONIC);
        unsigned k = trace[q];
        const struct access *a = &keys[k];
        unsigned base = ((unsigned)(a->hash >> shift) & (sets - 1)) * ways;
        struct tt_class *hit = NULL, *victim = NULL;
        for (unsigned i = base; i < base + ways; i++) {
            struct tt_class *c = &slots[i];
            if (c->key.pipelines && !memcmp(&c->key, &a->key, sizeof(a->key))) { hit = c; break; }
            unsigned keep = c->settled;
            if (protect && c->preferred != c->key.baseline) keep++;
            unsigned other = victim ? victim->settled : 0;
            if (protect && victim && victim->preferred != victim->key.baseline) other++;
            if (!victim || (victim->key.pipelines && (!c->key.pipelines || keep < other
                || (keep == other && c->last_use < victim->last_use)))) victim = c;
        }
        if (hit) { hit->last_use = q; continue; }
        if (q >= WARMUP) {
            result.misses++;
            result.hot_misses += k < HOT;
        }
        if (victim->key.pipelines) {
            if (protect) {
                unsigned g = (unsigned)(a->hash >> 32) & 1023;
                if (ghost[g] != a->hash) { ghost[g] = a->hash; continue; }
            }
            if (q >= WARMUP) {
                result.evictions++;
                result.free_slot_evictions += occupied < capacity;
                result.useful_evictions += victim->preferred != victim->key.baseline;
            }
        } else occupied++;
        *victim = (struct tt_class){.key = a->key, .last_use = q, .settled = a->settled,
            .preferred = a->key.baseline ^ (a->useful ? 1 : 0)};
    }
    result.ns = (clock_gettime_nsec_np(CLOCK_MONOTONIC) - begin) / (double)(ACCESS_COUNT - WARMUP);
    free(slots);
    return result;
}

static void json_cost(NSArray *rows, unsigned capacity)
{
    NSMutableArray *sample = [NSMutableArray arrayWithCapacity:capacity];
    for (unsigned i = 0; i < capacity; i++) [sample addObject:rows[i % rows.count]];
    NSDictionary *root = @{@"schema": @2, @"classes": sample};
    uint64_t encode_ns = 0, decode_ns = 0;
    size_t bytes = 0;
    for (unsigned i = 0; i < 6; i++) {
        @autoreleasepool {
            uint64_t t = clock_gettime_nsec_np(CLOCK_MONOTONIC);
            NSData *data = [NSJSONSerialization dataWithJSONObject:root options:NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys error:nil];
            if (i) encode_ns += clock_gettime_nsec_np(CLOCK_MONOTONIC) - t;
            bytes = data.length;
            t = clock_gettime_nsec_np(CLOCK_MONOTONIC);
            NSDictionary *decoded = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
            unsigned valid = 0;
            for (NSDictionary *row in decoded[@"classes"]) {
                struct tt_class c = {0};
                valid += tt_parse_row(row, &c);
            }
            if (i) decode_ns += clock_gettime_nsec_np(CLOCK_MONOTONIC) - t;
            if (valid != capacity) exit(2);
        }
    }
    printf("%u,%zu,%zu,%.3f,%.3f\n", capacity, capacity * sizeof(struct tt_class), bytes,
        encode_ns / 5e6, decode_ns / 5e6);
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    @autoreleasepool {
        NSData *bytes = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:argv[1]]];
        if (!bytes) return 2;
        NSDictionary *data = [NSJSONSerialization JSONObjectWithData:bytes options:0 error:nil];
        NSArray *rows = data[@"classes"];
        if (rows.count != HOT) return 2;
        struct access *keys = calloc(HOT + TAIL, sizeof(*keys));
        unsigned *trace = malloc(ACCESS_COUNT * sizeof(*trace));
        if (!keys || !trace) return 2;
        unsigned weights[HOT], total = 0;
        unsigned i = 0;
        for (NSDictionary *row in rows) {
            struct tt_class c = {0};
            if (!tt_parse_row(row, &c)) return 2;
            keys[i] = (struct access){c.key, tt_hash(&c.key, sizeof(c.key)), c.settled, c.preferred != c.key.baseline};
            total += [row[@"visits"] unsignedIntValue];
            weights[i++] = total;
        }
        if (!total) return 2;
        uint32_t seed = 163;
        for (i = HOT; i < HOT + TAIL; i++) {
            keys[i].key = keys[i % HOT].key;
            uint64_t high = random32(&seed);
            keys[i].key.pipelines = high << 32 | random32(&seed);
            keys[i].hash = tt_hash(&keys[i].key, sizeof(keys[i].key));
        }
        printf("class_bytes=%zu db_bytes=%zu\n", sizeof(struct tt_class), sizeof(struct tt_db));
        puts("capacity,class_storage_bytes,json_bytes,encode_ms,json_parse_and_validation_ms");
        for (unsigned cap = 256; cap <= 4096; cap *= 2) json_cost(rows, cap);
        puts("scenario,capacity,ways,probation,miss_pct,hot_misses,evictions,evictions_with_free_slots,preferred_evictions,lookup_ns");
        for (unsigned tail = 0; tail <= 1; tail++) {
            seed = 54554;
            for (i = 0; i < ACCESS_COUNT; i++) {
                if (tail && random32(&seed) % 100 < 8) {
                    trace[i] = HOT + (random32(&seed) % TAIL);
                } else {
                    unsigned target = random32(&seed) % total, low = 0, high = HOT - 1;
                    while (low < high) {
                        unsigned mid = (low + high) / 2;
                        if (target < weights[mid]) high = mid;
                        else low = mid + 1;
                    }
                    trace[i] = low;
                }
            }
            for (unsigned cap = 256; cap <= 4096; cap *= 2) {
                for (unsigned ways = 4; ways <= 8; ways *= 2) {
                    for (unsigned protect = 0; protect <= 1; protect++) {
                        struct result r = run(keys, trace, cap, ways, protect);
                        printf("%s,%u,%u,%u,%.3f,%u,%u,%u,%u,%.1f\n", tail ? "long_tail" : "resident_mix",
                            cap, ways, protect, 100.0 * r.misses / (ACCESS_COUNT - WARMUP), r.hot_misses,
                            r.evictions, r.free_slot_evictions, r.useful_evictions, r.ns);
                    }
                }
            }
        }
        free(trace);
        free(keys);
    }
    return 0;
}
