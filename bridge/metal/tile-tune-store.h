#ifndef HAYT_TILE_TUNE_STORE_H
#define HAYT_TILE_TUNE_STORE_H
#include "tile-tune.h"

#define TT_MAX_FILE (4 * 1024 * 1024)

static inline int tt_init_configured(struct tt_db *db, enum tt_mode mode)
{
    const char *cap = getenv("HAYT_METAL_TILE_CAPACITY"), *ways = getenv("HAYT_METAL_TILE_WAYS");
    unsigned capacity = 1024, associativity = 8;
    if (cap) {
        char *end;
        unsigned long n = strtoul(cap, &end, 10);
        if (*cap && !*end && n <= TT_MAX_CAPACITY && tt_valid_layout((unsigned)n, 4)) capacity = (unsigned)n;
        else fprintf(stderr, "hayt_metal: invalid tile capacity, using %u\n", capacity);
    }
    if (ways) {
        if (!strcmp(ways, "4")) associativity = 4;
        else if (strcmp(ways, "8")) fprintf(stderr, "hayt_metal: invalid tile ways, using %u\n", associativity);
    }
    const char *admit = getenv("HAYT_METAL_TILE_ADMISSION"), *retain = getenv("HAYT_METAL_TILE_RETENTION");
    return tt_init(db, capacity, associativity, mode == TT_LEARN && (!admit || !strcmp(admit, "1")),
        !retain || !strcmp(retain, "1"));
}

static inline NSArray *tt_key_row(const struct tt_key *k)
{
    NSMutableArray *formats = [NSMutableArray arrayWithCapacity:10];
    for (unsigned i = 0; i < 10; i++) [formats addObject:@(k->formats[i])];
    return @[[NSString stringWithFormat:@"%016llx", (unsigned long long)k->pipelines],
        @(k->width), @(k->height), formats, @(k->actions), @(k->draws), @(k->instances), @(k->work),
        @(k->indirect), @(k->samples), @(k->baseline), @(k->arms)];
}

static inline int tt_number(id value, double min, double max, int integral)
{
    if (![value isKindOfClass:NSNumber.class]) return 0;
    double d = [value doubleValue];
    return isfinite(d) && d >= min && d <= max && (!integral || floor(d) == d);
}

static inline int tt_array(id value, NSUInteger count)
{
    return [value isKindOfClass:NSArray.class] && [value count] == count;
}

static inline int tt_parse_key(id value, struct tt_key *key)
{
    if (!tt_array(value, 12)) return 0;
    NSArray *row = value;
    if (![row[0] isKindOfClass:NSString.class] || [row[0] length] != 16) return 0;
    const char *hex = [row[0] UTF8String];
    if (!hex || strspn(hex, "0123456789abcdef") != 16 || hex[16]) return 0;
    if (!tt_array(row[3], 10) || !tt_number(row[1], 1, 16384, 1) || !tt_number(row[2], 1, 16384, 1)
        || !tt_number(row[4], 0, 0x3fffffff, 1)) return 0;
    for (unsigned i = 5; i < 12; i++) if (!tt_number(row[i], 0, 64, 1)) return 0;
    *key = (struct tt_key){.pipelines = strtoull(hex, NULL, 16),
        .width = [row[1] unsignedIntValue], .height = [row[2] unsignedIntValue], .actions = [row[4] unsignedIntValue],
        .draws = [row[5] unsignedCharValue], .instances = [row[6] unsignedCharValue], .work = [row[7] unsignedCharValue],
        .indirect = [row[8] unsignedCharValue], .samples = [row[9] unsignedCharValue],
        .baseline = [row[10] unsignedCharValue], .arms = [row[11] unsignedCharValue]};
    NSArray *formats = row[3];
    for (unsigned i = 0; i < 10; i++) {
        if (!tt_number(formats[i], 0, UINT16_MAX, 1)) return 0;
        key->formats[i] = [formats[i] unsignedShortValue];
    }
    return tt_key_valid(key);
}

static inline NSData *tt_cache_bytes(NSString *compatibility, const struct tt_db *db)
{
    NSMutableArray *rows = [NSMutableArray arrayWithCapacity:db->resident];
    for (unsigned i = 0; i < db->capacity; i++) {
        const struct tt_class *c = &db->classes[i];
        if (!c->key.pipelines) continue;
        NSMutableArray *arms = [NSMutableArray arrayWithCapacity:TT_ARMS];
        for (unsigned a = 0; a < TT_ARMS; a++) {
            const struct tt_arm_stats *s = &c->arm[a];
            [arms addObject:@[@(s->valid), @(s->rejected), @(s->sum_us), @(s->paired_mean), @(s->paired_m2), @(s->gain_us)]];
        }
        [rows addObject:@{@"key": tt_key_row(&c->key), @"rounds": @(c->rounds), @"evidence": @(c->evidence),
            @"preferred": @(c->preferred), @"settled": @(c->settled), @"visits": @(c->visits),
            @"prior_visits": @(MAX(c->visits, c->prior_visits / 2)),
            @"baseline_observed": @(c->baseline_observed), @"control": @(c->control),
            @"regressions": @(c->regressions), @"cheap_rounds": @(c->cheap_rounds),
            @"discarded_rounds": @(c->discarded_rounds), @"arms": arms}];
    }
    NSDictionary *data = @{@"schema": @(TT_SCHEMA), @"compatibility": compatibility, @"classes": rows,
        @"capacity": @(db->capacity), @"ways": @(db->ways),
        @"sides": @[@"driver", @"32x32", @"16x16", @"32x16"],
        @"key_columns": @[@"pipeline_signature", @"width", @"height", @"formats", @"actions", @"draw_bucket",
            @"instance_bucket", @"work_bucket", @"indirect_bucket", @"samples", @"baseline", @"candidate_mask"],
        @"stat_columns": @[@"valid", @"rejected", @"sum_us", @"paired_log_ratio", @"paired_m2", @"mean_gain_us"]};
    NSData *bytes = [NSJSONSerialization dataWithJSONObject:data options:0 error:nil];
    return bytes.length <= TT_MAX_FILE ? bytes : nil;
}

static inline BOOL tt_write_cache(NSString *path, NSString *compatibility, const struct tt_db *db)
{
    NSData *bytes = tt_cache_bytes(compatibility, db);
    return bytes && bytes.length <= TT_MAX_FILE && [bytes writeToFile:path options:NSDataWritingAtomic error:nil];
}

static inline int tt_parse_row(id value, struct tt_class *out)
{
    if (![value isKindOfClass:NSDictionary.class]) return 0;
    NSDictionary *row = value;
    if (!tt_parse_key(row[@"key"], &out->key) || !tt_array(row[@"arms"], TT_ARMS)
        || !tt_number(row[@"evidence"], 0, 32, 1) || !tt_number(row[@"rounds"], 0, UINT32_MAX, 1)
        || !tt_number(row[@"regressions"], 0, UINT32_MAX, 1) || !tt_number(row[@"cheap_rounds"], 0, UINT32_MAX, 1)
        || !tt_number(row[@"discarded_rounds"], 0, UINT32_MAX, 1)
        || !tt_number(row[@"baseline_observed"], 0, TT_ARMS - 1, 1) || !tt_number(row[@"control"], 0, TT_ARMS, 1)) return 0;
    out->rounds = [row[@"rounds"] unsignedIntValue];
    out->evidence = [row[@"evidence"] unsignedIntValue];
    out->regressions = [row[@"regressions"] unsignedIntValue];
    out->cheap_rounds = [row[@"cheap_rounds"] unsignedIntValue];
    out->discarded_rounds = [row[@"discarded_rounds"] unsignedIntValue];
    out->baseline_observed = [row[@"baseline_observed"] unsignedIntValue];
    out->control = [row[@"control"] unsignedIntValue];
    if (out->rounds < out->evidence || (out->evidence && !out->baseline_observed)
        || (out->control < TT_ARMS && (!(out->key.arms & (1u << out->control))
            || out->control == out->key.baseline))) return 0;
    NSArray *arms = row[@"arms"];
    for (unsigned a = 0; a < TT_ARMS; a++) {
        if (!tt_array(arms[a], 6)) return 0;
        NSArray *s = arms[a];
        if (!tt_number(s[0], 0, 1e12, 1) || !tt_number(s[1], 0, 1e12, 1)
            || !tt_number(s[2], 0, 50000 * [s[0] doubleValue], 0)
            || !tt_number(s[3], -log(8), log(8), 0) || !tt_number(s[4], 0, 600, 0)
            || !tt_number(s[5], -50000, 50000, 0)) return 0;
        if ((out->key.arms & (1u << a)) && [s[0] unsignedLongLongValue] < out->rounds) return 0;
        out->arm[a] = (struct tt_arm_stats){[s[0] unsignedLongLongValue], [s[1] unsignedLongLongValue],
            [s[2] doubleValue], [s[3] doubleValue], [s[4] doubleValue], [s[5] doubleValue]};
    }
    // Derive the choice from the evidence again. A partial block is never persisted.
    out->preferred = tt_best(out);
    out->settled = out->preferred != out->key.baseline || tt_baseline_confident(out);
    out->next_visit = out->settled ? 32 : out->cheap_rounds && !out->evidence ? 512 : 12;
    id visits = row[@"prior_visits"] ?: row[@"visits"];
    if (tt_number(visits, 0, 1e12, 1)) out->prior_visits = [visits unsignedLongLongValue];
    out->heat = tt_bucket(out->prior_visits);
    return 1;
}

static inline double tt_seed_score(const struct tt_class *c)
{
    return tt_retention_score(c, 0) + (c->preferred == c->key.baseline ? 0 :
        c->arm[c->preferred].gain_us * tt_bucket(c->prior_visits));
}

static inline void tt_seed(struct tt_db *db, const struct tt_class *decoded)
{
    unsigned set = tt_set(db, tt_hash(&decoded->key, sizeof(decoded->key)));
    if (tt_find(db, &decoded->key, set)) return;
    struct tt_class *victim = NULL;
    for (unsigned i = set * db->ways; i < (set + 1) * db->ways; i++) {
        struct tt_class *c = &db->classes[i];
        if (!c->key.pipelines) { *c = *decoded; db->resident++; return; }
        if (!victim || tt_seed_score(c) < tt_seed_score(victim)) victim = c;
    }
    // Shrinks and changes in placement retain the highest-value compatible rows.
    if (victim && tt_seed_score(decoded) > tt_seed_score(victim)) *victim = *decoded;
}

static inline int tt_read_cache(NSString *path, NSString *compatibility, struct tt_db *db)
{
    NSDictionary *attrs = [[NSFileManager defaultManager] attributesOfItemAtPath:path error:nil];
    if (!attrs) return 0;
    if (![attrs[NSFileType] isEqual:NSFileTypeRegular] || [attrs[NSFileSize] unsignedLongLongValue] > TT_MAX_FILE)
        return -1;
    NSFileHandle *handle = [NSFileHandle fileHandleForReadingAtPath:path];
    NSData *bytes = [handle readDataUpToLength:TT_MAX_FILE + 1 error:nil];
    [handle closeFile];
    if (!bytes || bytes.length > TT_MAX_FILE) return -1;
    id data = [NSJSONSerialization JSONObjectWithData:bytes options:0 error:nil];
    if (![data isKindOfClass:NSDictionary.class] || ![data[@"schema"] isEqual:@(TT_SCHEMA)]
        || ![data[@"compatibility"] isEqual:compatibility] || ![data[@"classes"] isKindOfClass:NSArray.class]
        || [data[@"classes"] count] > TT_MAX_CAPACITY) return -1;
    for (id row in data[@"classes"]) {
        struct tt_class decoded = {0};
        if (tt_parse_row(row, &decoded)) tt_seed(db, &decoded);
    }
    db->loaded = db->resident;
    return (int)db->resident;
}
#endif
