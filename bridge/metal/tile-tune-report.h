// Optional 30-second research snapshots. The existing stderr log is the export.
struct tt_research_report {
    struct tt_interval omitted;
    uint64_t set_evictions[TT_MAX_SETS];
    unsigned occupancy[9];
    uint64_t begin_ns, end_ns, frames;
    uint64_t eligible, denied, discoveries, early_evictions, full_evictions;
    uint64_t settled_evictions, learned_evictions, pending_evictions;
    uint64_t accepted, discarded, cheap, invalid, expired, reset_rounds;
    uint64_t probes, changes, fallbacks, feedback_ns, omitted_rows;
    uint64_t probation_hits, probation_rejections, blocked_admissions, evicted_rounds, reusable_evictions;
    uint64_t baseline_evictions, unsettled_evictions, readmissions, relearned, relearning_rounds;
    uint64_t timing_samples, classification_ns, lookup_ns;
    uint64_t stats[TT_STAT_COUNT], window_stats[TT_STAT_COUNT];
    uint64_t hist[TT_HIST_COUNT][TT_HIST_BINS], window_hist[TT_HIST_COUNT][TT_HIST_BINS];
    struct tt_schedule_window schedule_total, schedule_window;
    uint64_t lost_reasons[TT_GAP_COUNT], window_lost_reasons[TT_GAP_COUNT];
    unsigned live_alternates, live_gaps[TT_GAP_COUNT], undermeasured_classes;
    double distinct, evicted_gain_us, evicted_recent_gain_us;
    unsigned residents, reusable, settled, count;
    struct tt_evicted_row rows[];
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
    p->probation_hits = r->probation_hits;
    p->probation_rejections = r->probation_rejections;
    p->blocked_admissions = r->blocked_admissions;
    p->evicted_rounds = r->evicted_rounds;
    p->reusable_evictions = r->reusable_evictions;
    p->baseline_evictions = r->baseline_evictions;
    p->unsettled_evictions = r->unsettled_evictions;
    p->readmissions = r->readmissions;
    p->relearned = r->relearned;
    p->relearning_rounds = r->relearning_rounds;
    p->timing_samples = r->timing_samples;
    p->classification_ns = r->classification_ns;
    p->lookup_ns = r->lookup_ns;
    p->evicted_gain_us = r->evicted_gain_us;
    p->evicted_recent_gain_us = r->evicted_recent_gain_us;
    p->residents = p->reusable = p->settled = p->count = 0;
    p->live_alternates = p->undermeasured_classes = 0;
    memset(p->live_gaps, 0, sizeof(p->live_gaps));
    memset(p->occupancy, 0, sizeof(p->occupancy));
    unsigned filled = 0;
    for (unsigned i = 0; i < tt_live.capacity; i++) {
        const struct tt_class *c = &tt_live.classes[i];
        if (c->key.pipelines) {
            struct tt_evicted_row row = tt_research_row(c, r->slots[i]);
            p->residents++;
            p->reusable += row.reusable != c->key.baseline;
            p->settled += c->settled != 0;
            if (c->preferred != c->key.baseline) {
                p->live_alternates++;
                if (c->preferred != row.reusable) p->live_gaps[tt_qualification_gap(c, c->preferred)]++;
            }
            unsigned prior = r->previous_reusable[i];
            if (prior && row.reusable == c->key.baseline) {
                tt_count(r, TT_STAT_LOST_REUSABLE);
                r->lost_reasons[tt_qualification_gap(c, prior - 1)]++;
            }
            r->previous_reusable[i] = row.reusable == c->key.baseline ? 0 : row.reusable + 1;
            p->undermeasured_classes += row.interval.visits >= 12 && row.evidence < TT_MIN_ROUNDS;
            p->rows[p->count++] = row;
            filled++;
        }
        if (i % tt_live.ways == tt_live.ways - 1) { p->occupancy[filled]++; filled = 0; }
    }
    memcpy(p->rows + p->count, r->evicted, r->evicted_rows * sizeof(*r->evicted));
    p->count += (unsigned)r->evicted_rows;
    for (unsigned i = 0; i < TT_STAT_COUNT; i++) {
        p->window_stats[i] = r->stats[i] - p->stats[i];
        p->stats[i] = r->stats[i];
    }
    for (unsigned i = 0; i < TT_HIST_COUNT; i++) for (unsigned j = 0; j < TT_HIST_BINS; j++) {
        p->window_hist[i][j] = r->histograms[i][j] - p->hist[i][j];
        p->hist[i][j] = r->histograms[i][j];
    }
    p->schedule_window = r->schedule_window;
    tt_accumulate_schedule(&p->schedule_total, &p->schedule_window);
    r->schedule_window = (struct tt_schedule_window){0};
    if (tt_live.scheduler) r->schedule_window.lease_peak = tt_active_probe_leases(tt_live.scheduler, now);
    for (unsigned i = 0; i < TT_GAP_COUNT; i++) {
        p->window_lost_reasons[i] = r->lost_reasons[i] - p->lost_reasons[i];
        p->lost_reasons[i] = r->lost_reasons[i];
    }
    memset(r->slots, 0, tt_live.capacity * sizeof(*r->slots));
    r->evicted_rows = r->omitted_rows = 0;
    r->omitted = (struct tt_interval){0};
    tt_research_begin = now;
    tt_research_pending = 1;
    return 1;
}

static int tt_report_exposure_order(const void *left, const void *right)
{
    const struct tt_evicted_row *a = left, *b = right;
    double gain_a = fabs(a->interval.applied_gain_us), gain_b = fabs(b->interval.applied_gain_us);
    if (gain_a != gain_b) return gain_a > gain_b ? -1 : 1;
    if (a->interval.probes != b->interval.probes) return a->interval.probes > b->interval.probes ? -1 : 1;
    if (a->interval.visits != b->interval.visits) return a->interval.visits > b->interval.visits ? -1 : 1;
    return 0;
}

static int tt_report_undermeasured_order(const void *left, const void *right)
{
    const struct tt_evicted_row *a = left, *b = right;
    uint64_t debt_a = a->evidence < TT_MIN_ROUNDS ? a->interval.visits : 0;
    uint64_t debt_b = b->evidence < TT_MIN_ROUNDS ? b->interval.visits : 0;
    if (debt_a != debt_b) return debt_a > debt_b ? -1 : 1;
    if (a->interval.probes != b->interval.probes) return a->interval.probes < b->interval.probes ? -1 : 1;
    return 0;
}

static NSDictionary *tt_report_attribution(const struct tt_schedule_window *window, NSArray *names)
{
#define TT_LANE_STRING(symbol, name) @#name,
    NSArray *metrics = @[TT_LANE_COUNTERS(TT_LANE_STRING)];
#undef TT_LANE_STRING
    NSArray *lanes = @[@"fixed", @"discovery", @"value"];
    NSMutableDictionary *lane_rows = [NSMutableDictionary dictionaryWithCapacity:TT_LANE_COUNT];
    for (unsigned i = 0; i < TT_LANE_COUNT; i++) {
        const struct tt_lane_stats *lane = &window->lane[i];
        NSMutableDictionary *row = [NSMutableDictionary dictionaryWithCapacity:TT_LANE_STAT_COUNT + 5];
        for (unsigned j = 0; j < TT_LANE_STAT_COUNT; j++) row[metrics[j]] = @(lane->stats[j]);
        NSMutableDictionary *denials = [NSMutableDictionary dictionaryWithCapacity:TT_DENIAL_COUNT];
        for (unsigned j = 0; j < TT_DENIAL_COUNT; j++) denials[names[TT_STAT_DENY_SLOT + j]] = @(lane->denied[j]);
        row[@"reservations"] = @(lane->stats[TT_LANE_STAT_NEW_RESERVED] + lane->stats[TT_LANE_STAT_CONT_RESERVED]);
        row[@"issues"] = @(lane->stats[TT_LANE_STAT_NEW_ISSUED] + lane->stats[TT_LANE_STAT_CONT_ISSUED]);
        row[@"denials"] = denials;
        row[@"applied_gain_us"] = @(lane->applied_gain_us);
        row[@"selected_choice_gain_us"] = @(lane->selected_choice_gain_us);
        lane_rows[lanes[i]] = row;
    }
    NSMutableDictionary *exposure = [NSMutableDictionary dictionaryWithCapacity:TT_DENIAL_COUNT];
    for (unsigned i = 0; i < TT_DENIAL_COUNT; i++) {
        const struct tt_denial_exposure *d = &window->denied[i];
        NSMutableArray *arms = [NSMutableArray arrayWithCapacity:TT_ARMS];
        for (unsigned a = 0; a < TT_ARMS; a++) [arms addObject:@(d->arms[a])];
        exposure[names[TT_STAT_DENY_SLOT + i]] = @{@"candidate_exposures": arms,
            @"admissions": @(d->admissions), @"continuations": @(d->continuations), @"unresident": @(d->unresident),
            @"known_baseline_cost": @(d->known_cost), @"baseline_cost_sum_us": @(d->baseline_us)};
    }
    NSMutableArray *occupancy = [NSMutableArray arrayWithCapacity:TT_SCHED_ROUND_CAP + 1];
    for (unsigned i = 0; i <= TT_SCHED_ROUND_CAP; i++) [occupancy addObject:@(window->lease_occupancy[i])];
    return @{@"lanes": lane_rows, @"denial_exposure": exposure, @"lease_occupancy": occupancy, @"lease_peak": @(window->lease_peak),
        @"preloaded_applications": @(window->preloaded_applications), @"preloaded_gain_us": @(window->preloaded_gain_us)};
}

static NSDictionary *tt_report_scheduler(struct tt_research_report *p)
{
#define TT_STAT_STRING(symbol, name) @#name,
    NSArray *names = @[TT_SCHED_COUNTERS(TT_STAT_STRING)];
#undef TT_STAT_STRING
    NSArray *hist_names = @[@"probe_ordinal", @"probe_stream_eighth", @"feedback_latency", @"round_duration", @"inter_sample_interval"];
    NSArray *gap_names = @[@"evidence", @"control", @"absolute_gain", @"relative_effect", @"uncertainty", @"different_arm"];
    NSMutableDictionary *session = [NSMutableDictionary dictionaryWithCapacity:TT_STAT_COUNT + TT_HIST_COUNT];
    NSMutableDictionary *window = [NSMutableDictionary dictionaryWithCapacity:TT_STAT_COUNT + TT_HIST_COUNT];
    for (unsigned i = 0; i < TT_STAT_COUNT; i++) {
        session[names[i]] = @(p->stats[i]);
        window[names[i]] = @(p->window_stats[i]);
    }
    session[@"excluded_passes"] = @(p->stats[TT_STAT_TOTAL] - MIN(p->stats[TT_STAT_TOTAL], p->stats[TT_STAT_ELIGIBLE]));
    window[@"excluded_passes"] = @(p->window_stats[TT_STAT_TOTAL] - MIN(p->window_stats[TT_STAT_TOTAL], p->window_stats[TT_STAT_ELIGIBLE]));
    for (unsigned i = 0; i < TT_HIST_COUNT; i++) {
        NSMutableArray *total = [NSMutableArray arrayWithCapacity:TT_HIST_BINS];
        NSMutableArray *recent = [NSMutableArray arrayWithCapacity:TT_HIST_BINS];
        for (unsigned j = 0; j < TT_HIST_BINS; j++) {
            [total addObject:@(p->hist[i][j])];
            [recent addObject:@(p->window_hist[i][j])];
        }
        session[hist_names[i]] = total;
        window[hist_names[i]] = recent;
    }
    NSMutableDictionary *live_gaps = [NSMutableDictionary dictionaryWithCapacity:TT_GAP_COUNT];
    NSMutableDictionary *lost = [NSMutableDictionary dictionaryWithCapacity:TT_GAP_COUNT];
    NSMutableDictionary *lost_window = [NSMutableDictionary dictionaryWithCapacity:TT_GAP_COUNT];
    for (unsigned i = 0; i < TT_GAP_COUNT; i++) {
        live_gaps[gap_names[i]] = @(p->live_gaps[i]);
        lost[gap_names[i]] = @(p->lost_reasons[i]);
        lost_window[gap_names[i]] = @(p->window_lost_reasons[i]);
    }
    NSMutableArray *undermeasured = [NSMutableArray arrayWithCapacity:16];
    if (p->undermeasured_classes) {
        qsort(p->rows, p->residents, sizeof(*p->rows), tt_report_undermeasured_order);
        for (unsigned i = 0; i < MIN(p->undermeasured_classes, 16); i++) {
            const struct tt_evicted_row *r = &p->rows[i];
            [undermeasured addObject:@[tt_key_row(&r->key), @(r->interval.visits), @(r->interval.probes),
                @(r->evidence), @(r->rounds), @(r->cheap), @(r->discarded)]];
        }
    }
    return @{@"policy": tt_scheduler_enabled ? @"reserved" : @"fixed", @"session": session, @"window": window,
        @"attribution": @{@"session": tt_report_attribution(&p->schedule_total, names),
            @"window": tt_report_attribution(&p->schedule_window, names)},
        @"duration_bin_edges_ms": @[@0.25, @1, @4, @16, @64, @256, @1024], @"live_alternates": @(p->live_alternates),
        @"reload_qualified": @(p->reusable), @"live_reload_disagreements": live_gaps,
        @"lost_qualification": lost, @"window_lost_qualification": lost_window,
        @"undermeasured_classes": @(p->undermeasured_classes), @"undermeasured": undermeasured,
        @"undermeasured_columns": @[@"key", @"visits", @"reserved_probes", @"evidence", @"rounds", @"cheap", @"discarded"]};
}

static void tt_research_emit(void)
{
    @autoreleasepool {
        struct tt_research_report *p = tt_research_report;
        NSDictionary *scheduler = tt_report_scheduler(p);
        if (p->residents > TT_RESEARCH_ROWS || p->undermeasured_classes)
            qsort(p->rows, p->residents, sizeof(*p->rows), tt_report_exposure_order);
        NSMutableArray *rows = [NSMutableArray arrayWithCapacity:MIN(p->residents, TT_RESEARCH_ROWS) + p->count - p->residents];
        for (unsigned i = 0; i < p->count; i++) {
            const struct tt_evicted_row *r = &p->rows[i];
            if (i >= TT_RESEARCH_ROWS && i < p->residents) {
                p->omitted_rows++;
                p->omitted.visits += r->interval.visits;
                p->omitted.applied += r->interval.applied;
                p->omitted.probes += r->interval.probes;
                p->omitted.applied_gain_us += r->interval.applied_gain_us;
                continue;
            }
            [rows addObject:@[tt_key_row(&r->key), @(r->interval.visits), @(r->interval.applied), @(r->interval.probes),
                @(r->interval.applied_gain_us), @(r->preferred), @(r->reusable), @(r->gain_us),
                @(r->evidence), @(r->rounds), @(i >= p->residents)]];
        }
        NSMutableArray *sets = [NSMutableArray arrayWithCapacity:tt_live.set_mask + 1];
        for (unsigned i = 0; i <= tt_live.set_mask; i++) [sets addObject:@(p->set_evictions[i])];
        NSMutableArray *occupancy = [NSMutableArray arrayWithCapacity:tt_live.ways + 1];
        for (unsigned i = 0; i <= tt_live.ways; i++) [occupancy addObject:@(p->occupancy[i])];
        NSDictionary *record = @{@"schema": @1, @"mode": tt_active == TT_LEARN ? @"learn" : @"use", @"scheduler": scheduler,
            @"capacity": @(tt_live.capacity), @"ways": @(tt_live.ways), @"admission": @(tt_live.probation != NULL),
            @"value_retention": @(tt_live.value_retention), @"set_occupancy_histogram": occupancy,
            @"begin_ms": @(p->begin_ns / 1e6), @"end_ms": @(p->end_ns / 1e6), @"real_present_requests": @(p->frames),
            @"eligible": @(p->eligible), @"denied": @(p->denied), @"admissions": @(p->discoveries),
            @"distinct_estimate": @(p->distinct), @"resident": @(p->residents), @"reusable": @(p->reusable), @"settled": @(p->settled),
            @"evictions_with_free_slots": @(p->early_evictions), @"evictions_at_capacity": @(p->full_evictions),
            @"settled_evictions": @(p->settled_evictions), @"preferred_evictions": @(p->learned_evictions),
            @"partial_round_evictions": @(p->pending_evictions), @"evictions_by_set": sets,
            @"probation_hits": @(p->probation_hits), @"probation_rejections": @(p->probation_rejections),
            @"blocked_admissions": @(p->blocked_admissions), @"baseline_evictions": @(p->baseline_evictions),
            @"unsettled_evictions": @(p->unsettled_evictions), @"reusable_evictions": @(p->reusable_evictions),
            @"evicted_rounds": @(p->evicted_rounds), @"evicted_gain_us_per_occurrence_sum": @(p->evicted_gain_us),
            @"evicted_recent_gain_us_estimate": @(p->evicted_recent_gain_us),
            @"evidence_readmissions": @(p->readmissions), @"relearned_choices": @(p->relearned), @"relearning_rounds": @(p->relearning_rounds),
            @"cpu_samples": @(p->timing_samples), @"classification_cpu_ns": @(p->classification_ns), @"lookup_cpu_ns": @(p->lookup_ns),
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
    tt_research_report = calloc(1, sizeof(*tt_research_report) + (tt_live.capacity + TT_EVICTED_ROWS) * sizeof(struct tt_evicted_row));
    if (!r || !tt_research_report) {
        free(r);
        free(tt_research_report);
        return;
    }
    tt_research_start = tt_research_begin = now_ns();
    tt_research_queue = dispatch_queue_create("hayt.metal.tile_research", DISPATCH_QUEUE_SERIAL);
    tt_live.research = r;
    for (unsigned i = 0; i < tt_live.capacity; i++) {
        const struct tt_class *c = &tt_live.classes[i];
        if (c->key.pipelines && c->preferred != c->key.baseline)
            r->previous_reusable[i] = c->preferred + 1;
    }
    atexit(tt_research_finish);
}
