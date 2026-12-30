// Session controls and persistence for the Metal 4 Apple 10 tile tuner.
#include "tile-tune-policy.h"

static char tt_pipeline_tag, tt_depth_tag;
static enum tt_mode tt_active;
static os_unfair_lock tt_lock = OS_UNFAIR_LOCK_INIT;
static struct tt_db tt_live;
static NSString *tt_path, *tt_compat;
static dispatch_queue_t tt_queue;
static int tt_file_lock = -1;
static uint64_t tt_last_report, tt_last_save, tt_feedback_ns;
static uint64_t tt_frequency;
static unsigned tt_reported_changes;
static int tt_save_pending;
static int tt_scheduler_enabled;

#include "tile-tune-report.h"

static enum tt_mode tt_requested(void)
{
    static enum tt_mode mode;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const char *s = getenv("HAYT_METAL_TILE_TUNE");
        if (s && !strcmp(s, "learn")) mode = TT_LEARN;
        else if (s && !strcmp(s, "use")) mode = TT_USE;
    });
    return mode;
}

static void tt_save(void)
{
    size_t bytes = tt_live.capacity * sizeof(*tt_live.classes);
    struct tt_class *classes = malloc(bytes);
    os_unfair_lock_lock(&tt_lock);
    if (!classes || !tt_live.changed) {
        tt_save_pending = 0;
        os_unfair_lock_unlock(&tt_lock);
        free(classes);
        return;
    }
    struct tt_db snapshot = tt_live;
    memcpy(classes, tt_live.classes, bytes);
    snapshot.classes = classes;
    tt_live.changed = 0;
    os_unfair_lock_unlock(&tt_lock);
    BOOL ok = tt_policy_publish(tt_path, tt_cache_bytes(tt_compat, &snapshot), NO);
    free(classes);
    os_unfair_lock_lock(&tt_lock);
    if (ok) tt_live.save_count++;
    else tt_live.changed = 1;
    tt_save_pending = 0;
    os_unfair_lock_unlock(&tt_lock);
    if (!ok) fprintf(stderr, "hayt_metal: tile tune could not save %s\n", tt_path.UTF8String);
}

static void tt_save_at_exit(void)
{
    if (!tt_queue) return;
    dispatch_sync(tt_queue, ^{ @autoreleasepool { tt_save(); } });
}

static void tt_open_cache(NSString *root, id<MTLDevice> gpu, int family) API_AVAILABLE(macos(26.0))
{
    enum tt_mode requested = tt_requested();
    if (!requested || family != 1010 || ![gpu supportsFamily:MTLGPUFamilyMetal4]) return;
    const char *override = getenv("HAYT_METAL_TILE_STORE");
    NSString *store = override && *override ? [NSString stringWithUTF8String:override]
        : tt_policy_default_store(root);
    NSString *directory = tt_policy_directory(store, root);
    NSString *legacy = tt_legacy_compatibility(root, gpu);
    tt_compat = tt_policy_compatibility(legacy);
    tt_path = [directory stringByAppendingPathComponent:TT_POLICY_FILE];
    if (requested == TT_LEARN && !(tt_frequency = [gpu queryTimestampFrequency])) {
        requested = TT_USE;
        fprintf(stderr, "hayt_metal: tile tune has no GPU timestamp frequency, using read-only mode\n");
    }
    if (requested == TT_LEARN) {
        tt_file_lock = directory ? tt_policy_lock(directory) : -1;
        if (tt_file_lock < 0) {
            requested = TT_USE;
            fprintf(stderr, "hayt_metal: tile tune cache writer unavailable, using read-only mode\n");
        }
    }
    if (!tt_init_configured(&tt_live, requested)) {
        if (tt_file_lock >= 0) { close(tt_file_lock); tt_file_lock = -1; }
        fprintf(stderr, "hayt_metal: tile tune cache allocation failed\n");
        return;
    }
    struct tt_policy_result policy = tt_policy_load(directory, root, legacy, &tt_live, requested == TT_LEARN);
    if (requested == TT_LEARN && (policy.status == TT_POLICY_UNREADABLE
        || policy.status == TT_POLICY_INCOMPATIBLE || policy.import_failed)) {
        close(tt_file_lock);
        tt_file_lock = -1;
        requested = TT_USE;
    }
    tt_active = requested;
    const char *scheduler = getenv("HAYT_METAL_TILE_SCHEDULER");
    if (requested == TT_LEARN && scheduler && !strcmp(scheduler, "1")) {
        tt_scheduler_enabled = tt_enable_scheduler(&tt_live);
        if (!tt_scheduler_enabled) fprintf(stderr, "hayt_metal: tile scheduler allocation failed, using fixed order\n");
    }
    if (tt_active == TT_LEARN) {
        tt_live.random = arc4random();
        tt_queue = dispatch_queue_create("hayt.metal.tile_tune_save", DISPATCH_QUEUE_SERIAL);
        atexit(tt_save_at_exit);
    }
    fprintf(stderr, "hayt_metal: tile tune %s loaded=%u cache=%s capacity=%u ways=%u admission=%d retention=%d scheduler=%s (candidate mask: driver/32x32/16x16/32x16)\n",
        tt_active == TT_LEARN ? "learn" : "use", tt_live.resident, tt_path.UTF8String ?: "(invalid store path)", tt_live.capacity, tt_live.ways,
        tt_live.probation != NULL, tt_live.value_retention, tt_scheduler_enabled ? "reserved" : "fixed");
    fprintf(stderr, "hayt_metal: tile tune storage status=%s source=%s valid_rows=%u rejected_rows=%u retained=%u migration_failed=%d writable=%d\n",
        tt_policy_status_name(policy.status), policy.status == TT_POLICY_MISSING ? "none" : policy.from_legacy ? "archive" : "store",
        policy.rows, policy.rejected, tt_live.resident, policy.import_failed, tt_active == TT_LEARN);
    tt_research_open();
}

static void tt_note_pipeline(id pipeline, NSData *dedup_key)
{
    if (tt_active && pipeline && dedup_key.length)
        objc_setAssociatedObject(pipeline, &tt_pipeline_tag,
            @(tt_hash(dedup_key.bytes, dedup_key.length)), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

// Called outside GPU profiling locks, and never acquires submit_lock.
static void tt_complete_reason(uint64_t ticket, double us, unsigned observed, enum tt_stat reason)
{
    if (!ticket) return;
    uint64_t now = now_ns();
    os_unfair_lock_lock(&tt_lock);
    struct tt_class *c = tt_ticket_class(&tt_live, ticket);
    struct tt_research *research = tt_live.research;
    if (research && reason == TT_STAT_DENY_HEAP && c) {
        unsigned slot = (unsigned)(c - tt_live.classes);
        enum tt_probe_lane lane = research->probe_trace[slot].reservation_lane;
        tt_record_denial(research, lane, reason, &c->key, c);
        tt_research_choice(research, &research->slots[slot], c, lane, 0);
    } else tt_count(research, reason);
    if (c && research && reason != TT_STAT_GPU_CALLBACK) research->issue_ns[c - tt_live.classes] = 0;
    enum tt_event change = tt_feedback(&tt_live, ticket, now, us, observed);
    if (change && tt_reported_changes++ < 12) {
        fprintf(stderr, "hayt_metal: tile tune %s %ux%u pipelines=%016llx side=%u rounds=%u evidence=%u gain_us=%.2f\n",
            change == TT_REGRESSION ? "fallback" : "selected", c->key.width, c->key.height,
            (unsigned long long)c->key.pipelines, c->preferred, c->rounds, c->evidence, c->arm[c->preferred].gain_us);
    }
    tt_feedback_ns += now_ns() - now;
    os_unfair_lock_unlock(&tt_lock);
}

static void tt_complete(uint64_t ticket, double us, unsigned observed)
{
    tt_complete_reason(ticket, us, observed, TT_STAT_GPU_CALLBACK);
}

// Submission-side maintenance also covers read-only sessions and cache misses.
static void tt_maintenance(uint64_t now)
{
    os_unfair_lock_lock(&tt_lock);
    if (!tt_last_report) tt_last_report = tt_last_save = now;
    if (now - tt_last_report >= UINT64_C(30000000000)) {
        unsigned resident = 0, settled = 0, learning = 0;
        uint64_t valid = 0, rejected = 0;
        for (unsigned i = 0; i < tt_live.capacity; i++) {
            const struct tt_class *c = &tt_live.classes[i];
            if (!c->key.pipelines) continue;
            resident++;
            settled += c->settled != 0;
            learning += c->remaining != 0;
            for (unsigned a = 0; a < TT_ARMS; a++) {
                valid += c->arm[a].valid;
                rejected += c->arm[a].rejected;
            }
        }
        fprintf(stderr, "hayt_metal: tile tune classes=%u discovered=%llu settled=%u in_progress=%u "
            "hits=%llu misses=%llu skipped=%llu evicted=%llu probes=%llu valid=%llu rejected=%llu "
            "expired=%llu refused=%llu changes=%llu fallbacks=%llu saves=%llu feedback_cpu_ms=%.2f\n",
            resident, (unsigned long long)tt_live.discoveries, settled, learning,
            (unsigned long long)tt_live.hits, (unsigned long long)tt_live.misses, (unsigned long long)tt_live.ineligible,
            (unsigned long long)tt_live.evictions, (unsigned long long)tt_live.probes, (unsigned long long)valid,
            (unsigned long long)rejected, (unsigned long long)tt_live.expired, (unsigned long long)tt_live.refused,
            (unsigned long long)tt_live.changes, (unsigned long long)tt_live.regressions,
            (unsigned long long)tt_live.save_count, tt_feedback_ns / 1e6);
        tt_last_report = now;
        tt_reported_changes = 0;
        if (tt_research_snapshot(now)) dispatch_async(tt_research_queue, ^{ tt_research_emit(); });
    }
    if (tt_queue && tt_live.changed && !tt_save_pending && now - tt_last_save >= UINT64_C(30000000000)) {
        tt_last_save = now;
        tt_save_pending = 1;
        dispatch_async(tt_queue, ^{ @autoreleasepool { tt_save(); } });
    }
    os_unfair_lock_unlock(&tt_lock);
}

static void tt_gpu_fault(void)
{
    if (!tt_active) return;
    os_unfair_lock_lock(&tt_lock);
    if (!tt_live.suspended) {
        tt_live.suspended = 1;
        if (tt_active == TT_LEARN) {
            for (unsigned i = 0; i < tt_live.capacity; i++) {
                struct tt_class *c = &tt_live.classes[i];
                if (c->ticket) tt_count(tt_live.research, TT_STAT_FAULT_TICKET);
                else if (c->remaining) tt_count(tt_live.research, TT_STAT_FAULT_PARTIAL);
                if (c->preferred != c->key.baseline || c->ticket) tt_clear_evidence(c);
                c->ticket = 0;
                tt_release_probe_lease(&tt_live, c);
                c->remaining = 0;
            }
            tt_live.changed = 1;
        }
        fprintf(stderr, "hayt_metal: tile tune suspended after a Metal 4 submission error; using baseline for this session\n");
    }
    os_unfair_lock_unlock(&tt_lock);
}
