// Optional 30-second research snapshots. The existing stderr log is the export.
struct tt_research_report {
    struct tt_evicted_row rows[TT_SLOTS + TT_EVICTED_ROWS];
    struct tt_interval omitted;
    uint64_t set_evictions[TT_SLOTS / TT_WAYS];
    uint64_t begin_ns, end_ns, frames;
    uint64_t eligible, denied, discoveries, early_evictions, full_evictions;
    uint64_t settled_evictions, learned_evictions, pending_evictions;
    uint64_t accepted, discarded, cheap, invalid, expired, reset_rounds;
    uint64_t probes, changes, fallbacks, feedback_ns, omitted_rows;
    double distinct;
    unsigned residents, reusable, count;
};

static dispatch_queue_t tt_research_queue;
static struct tt_research_report *tt_research_report;
static _Atomic uint64_t tt_real_frames;
static uint64_t tt_research_start, tt_research_begin;
static int tt_research_pending;

static void tt_note_real_frame(void)
{
    if (tt_live.research) atomic_fetch_add_explicit(&tt_real_frames, 1, memory_order_relaxed);
}

// Caller holds tt_lock. A busy writer leaves the current interval intact.
static int tt_research_snapshot(uint64_t now)
{
    struct tt_research *r = tt_live.research;
    if (!r || tt_research_pending || now < tt_research_begin) return 0;
    struct tt_research_report *p = tt_research_report;
    p->begin_ns = tt_research_begin - tt_research_start;
    p->end_ns = now - tt_research_start;
    p->frames = atomic_load_explicit(&tt_real_frames, memory_order_relaxed);
    p->eligible = r->eligible;
    p->denied = r->denied;
    p->discoveries = tt_live.discoveries;
    p->early_evictions = r->early_evictions;
    p->full_evictions = r->full_evictions;
    p->settled_evictions = r->settled_evictions;
    p->learned_evictions = r->learned_evictions;
    p->pending_evictions = r->pending_evictions;
    p->accepted = r->accepted;
    p->discarded = r->discarded;
    p->cheap = r->cheap;
    p->invalid = r->invalid;
    p->expired = r->expired;
    p->reset_rounds = r->reset_rounds;
    p->changes = tt_live.changes;
    p->fallbacks = tt_live.regressions;
    p->probes = tt_live.probes;
    p->feedback_ns = tt_feedback_ns;
    p->distinct = tt_research_distinct(r);
    memcpy(p->set_evictions, r->set_evictions, sizeof(p->set_evictions));
    p->omitted_rows = r->omitted_rows;
    p->omitted = r->omitted;
    p->residents = p->reusable = p->count = 0;
    for (unsigned i = 0; i < TT_SLOTS; i++) {
        const struct tt_class *c = &tt_live.classes[i];
        if (!c->key.pipelines) continue;
        struct tt_evicted_row row = tt_research_row(c, r->slots[i]);
        p->residents++;
        p->reusable += row.reusable != c->key.baseline;
        p->rows[p->count++] = row;
    }
    memcpy(p->rows + p->count, r->evicted, r->evicted_rows * sizeof(*r->evicted));
    p->count += (unsigned)r->evicted_rows;
    memset(r->slots, 0, sizeof(r->slots));
    r->evicted_rows = r->omitted_rows = 0;
    r->omitted = (struct tt_interval){0};
    tt_research_begin = now;
    tt_research_pending = 1;
    return 1;
}

static void tt_research_emit(void)
{
    @autoreleasepool {
        const struct tt_research_report *p = tt_research_report;
        NSMutableArray *rows = [NSMutableArray arrayWithCapacity:p->count];
        for (unsigned i = 0; i < p->count; i++) {
            const struct tt_evicted_row *r = &p->rows[i];
            [rows addObject:@[tt_key_row(&r->key), @(r->interval.visits), @(r->interval.applied), @(r->interval.probes),
                @(r->interval.applied_gain_us), @(r->preferred), @(r->reusable), @(r->gain_us),
                @(r->evidence), @(r->rounds), @(i >= p->residents)]];
        }
        NSMutableArray *sets = [NSMutableArray arrayWithCapacity:TT_SLOTS / TT_WAYS];
        for (unsigned i = 0; i < TT_SLOTS / TT_WAYS; i++) [sets addObject:@(p->set_evictions[i])];
        NSDictionary *record = @{@"schema": @1, @"mode": tt_active == TT_LEARN ? @"learn" : @"use",
            @"begin_ms": @(p->begin_ns / 1e6), @"end_ms": @(p->end_ns / 1e6), @"real_present_requests": @(p->frames),
            @"eligible": @(p->eligible), @"denied": @(p->denied), @"admissions": @(p->discoveries),
            @"distinct_estimate": @(p->distinct), @"resident": @(p->residents), @"reusable": @(p->reusable),
            @"evictions_with_free_slots": @(p->early_evictions), @"evictions_at_capacity": @(p->full_evictions),
            @"settled_evictions": @(p->settled_evictions), @"preferred_evictions": @(p->learned_evictions),
            @"partial_round_evictions": @(p->pending_evictions), @"evictions_by_set": sets,
            @"accepted_rounds": @(p->accepted), @"discarded_rounds": @(p->discarded), @"cheap_rounds": @(p->cheap),
            @"invalid_samples": @(p->invalid), @"expired_rounds": @(p->expired), @"reset_rounds": @(p->reset_rounds),
            @"probe_requests": @(p->probes), @"changes": @(p->changes), @"fallbacks": @(p->fallbacks),
            @"feedback_cpu_ns": @(p->feedback_ns), @"omitted_rows": @(p->omitted_rows),
            @"omitted": @[@(p->omitted.visits), @(p->omitted.applied), @(p->omitted.probes), @(p->omitted.applied_gain_us)],
            @"columns": @[@"key", @"visits", @"applied", @"probes", @"applied_gain_us", @"preferred", @"reusable",
                @"reusable_gain_us", @"evidence", @"rounds", @"evicted"], @"rows": rows};
        NSData *json = [NSJSONSerialization dataWithJSONObject:record options:0 error:nil];
        NSString *line = json ? [[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding] : nil;
        if (line) fprintf(stderr, "hayt_metal: tile research %s\n", line.UTF8String);
    }
    os_unfair_lock_lock(&tt_lock);
    tt_research_pending = 0;
    os_unfair_lock_unlock(&tt_lock);
}

static void tt_research_finish(void)
{
    dispatch_sync(tt_research_queue, ^{
        os_unfair_lock_lock(&tt_lock);
        int wrote = tt_research_snapshot(now_ns());
        os_unfair_lock_unlock(&tt_lock);
        if (wrote) tt_research_emit();
    });
}

static void tt_research_open(void)
{
    const char *flag = getenv("HAYT_METAL_TILE_TELEMETRY");
    if (!flag || strcmp(flag, "1")) return;
    struct tt_research *r = calloc(1, sizeof(*r));
    tt_research_report = calloc(1, sizeof(*tt_research_report));
    if (!r || !tt_research_report) {
        free(r);
        free(tt_research_report);
        return;
    }
    for (unsigned i = 0; i < TT_SLOTS; i++) r->resident += tt_live.classes[i].key.pipelines != 0;
    tt_research_start = tt_research_begin = now_ns();
    tt_research_queue = dispatch_queue_create("hayt.metal.tile_research", DISPATCH_QUEUE_SERIAL);
    tt_live.research = r;
    atexit(tt_research_finish);
}
