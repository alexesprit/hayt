#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "../../bridge/metal/tile-tune-metal.h"
#include "../../bridge/metal/tile-tune-store.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "tile-tune:%d: %s\n", __LINE__, #x); exit(1); } } while (0)

static struct tt_key key_for(unsigned pipeline)
{
    return (struct tt_key){.pipelines = pipeline, .width = 240, .height = 136, .formats = {MTLPixelFormatRGBA16Float},
        .draws = 1, .instances = 14, .work = 16, .samples = 1, .arms = 15};
}

static uint64_t train(struct tt_db *db, struct tt_key key, const double us[TT_ARMS], uint64_t now, unsigned visits)
{
    for (unsigned i = 0; i < visits; i++) {
        now += UINT64_C(3000000);
        struct tt_choice c = tt_choose(db, TT_LEARN, &key, 1, now);
        if (c.ticket) {
            // A common clock drift and uncorrelated timing noise.
            double clock_factor = 0.8 + (i % 107) / 250.0;
            double noise = ((int)(tt_random(db) % 21) - 10) * 0.37;
            tt_feedback(db, c.ticket, now + 1000, us[c.side] * clock_factor + noise,
                c.side == TT_DRIVER ? TT_32X32 : c.side);
        }
    }
    return now;
}

static void research_checks(void)
{
    struct tt_db *db = calloc(1, sizeof(*db));
    struct tt_research *r = calloc(1, sizeof(*r));
    CHECK(db && r && tt_init(db, 256, 4, 0, 0));
    db->research = r;
    struct tt_key first = {0};
    unsigned matched = 0;
    for (unsigned i = 1; matched < db->ways + 1; i++) {
        struct tt_key key = key_for(i);
        if (tt_set(db, tt_hash(&key, sizeof(key)))) continue;
        CHECK(!tt_choose(db, TT_LEARN, &key, 0, 0).ticket);
        if (!matched++) {
            first = key;
            struct tt_class *old = tt_lookup(db, &key);
            CHECK(old);
            old->rounds = old->evidence = 3;
        }
    }
    CHECK(!tt_lookup(db, &first));
    CHECK(db->resident == db->ways && r->early_evictions == 1 && !r->full_evictions);
    CHECK(r->set_evictions[0] == 1 && r->evicted_rows == 1 && r->evicted[0].interval.visits == 1);
    CHECK(r->evicted[0].key.pipelines == first.pipelines && r->evicted[0].rounds == 3);
    CHECK(r->eligible == db->ways + 1 && fabs(tt_research_distinct(r) - (db->ways + 1)) < 0.13);
    for (unsigned i = 1000; i < 11000; i++) {
        struct tt_key key = key_for(i);
        tt_research_key(r, tt_hash(&key, sizeof(key)));
    }
    CHECK(tt_research_distinct(r) > 9300 && tt_research_distinct(r) < 10700);
    free(r);
    tt_destroy(db);
    free(db);
}

static void cache_policy_checks(NSString *path)
{
    struct tt_db db, resized;
    CHECK(!tt_init(&db, 300, 4, 1, 1) && !tt_init(&db, 256, 16, 1, 1));
    for (unsigned capacity = 256; capacity <= 4096; capacity *= 2) {
        for (unsigned ways = 4; ways <= 8; ways *= 2) {
            CHECK(tt_init(&db, capacity, ways, 1, 1));
            struct tt_key key = key_for(1);
            for (; tt_set(&db, tt_hash(&key, sizeof(key))) != db.set_mask; key.pipelines++) {}
            CHECK(!tt_choose(&db, TT_USE, &key, 1, 0).ticket && !db.step);
            CHECK(!tt_choose(&db, TT_LEARN, &key, 1, 0).ticket && !db.resident);
            db.step += 100000;
            CHECK(!tt_choose(&db, TT_LEARN, &key, 1, 0).ticket && db.resident == 1);
            struct tt_class *entry = tt_lookup(&db, &key);
            CHECK(entry == &db.classes[capacity - ways]);
            entry->next_visit = 1;
            struct tt_choice issued = tt_choose(&db, TT_LEARN, &key, 1, 1000);
            CHECK(issued.ticket && (issued.ticket & (TT_MAX_CAPACITY - 1)) == capacity - ways);
            CHECK(tt_ticket_class(&db, issued.ticket) == entry);
            if (capacity < TT_MAX_CAPACITY) CHECK(!tt_ticket_class(&db, (1ull << TT_TICKET_BITS) | capacity));
            tt_destroy(&db);
        }
    }

    CHECK(tt_init(&db, 256, 4, 1, 1));
    struct tt_key one_off = key_for(2);
    one_off.work = 3; one_off.instances = 1;
    tt_choose(&db, TT_LEARN, &one_off, 0, 0);
    db.step += 65537;
    tt_choose(&db, TT_LEARN, &one_off, 0, 0);
    CHECK(!tt_lookup(&db, &one_off));
    tt_choose(&db, TT_LEARN, &one_off, 0, 0);
    CHECK(db.resident == 1);
    tt_destroy(&db);

    CHECK(tt_init(&db, 4096, 8, 0, 1));
    struct tt_key conflicts[9];
    for (unsigned next = 1, n = 0; n < 9; next++) {
        struct tt_key key = key_for(next);
        if (tt_set(&db, tt_hash(&key, sizeof(key))) == db.set_mask) conflicts[n++] = key;
    }
    for (unsigned n = 0; n < 8; n++) tt_choose(&db, TT_LEARN, &conflicts[n], 0, 0);
    struct tt_class *entry = tt_lookup(&db, &conflicts[0]);
    const double benefits[] = {120, 118, 78, 91};
    uint64_t now = train(&db, conflicts[0], benefits, 0, 1000);
    CHECK(entry->preferred == TT_16X16 && entry->settled);
    tt_choose(&db, TT_LEARN, &conflicts[8], 0, now);
    CHECK(tt_lookup(&db, &conflicts[0]) == entry && !tt_lookup(&db, &conflicts[1]));
    entry->next_visit = 0;
    uint64_t old = tt_choose(&db, TT_LEARN, &conflicts[0], 1, now += 3000000).ticket;
    CHECK(old && tt_ticket_class(&db, old) == entry);
    db.step += 65536;
    for (unsigned n = 2; n < 9; n++) tt_choose(&db, TT_LEARN, &conflicts[n], 0, now);
    // An active ticket protects the only stale way. After expiry its slot can be reused.
    CHECK(tt_victim(&db, db.set_mask, now) != entry);
    CHECK(tt_victim(&db, db.set_mask, now += UINT64_C(4000000000)) == entry);
    tt_choose(&db, TT_LEARN, &conflicts[1], 0, now);
    CHECK(tt_lookup(&db, &conflicts[1]) == entry && !tt_ticket_class(&db, old));
    entry->next_visit = 0;
    uint64_t newer = tt_choose(&db, TT_LEARN, &conflicts[1], 1, now).ticket;
    CHECK(newer && newer != old && tt_feedback(&db, old, now, 100, TT_16X16) == TT_UNCHANGED);
    CHECK(entry->ticket == newer && !entry->evidence);
    tt_destroy(&db);

    CHECK(tt_init(&db, 4096, 4, 0, 1));
    struct tt_key winner = key_for(1);
    train(&db, winner, benefits, 0, 1000);
    for (unsigned n = 2; db.resident < db.capacity; n++) {
        CHECK(n < 100000);
        struct tt_key key = key_for(n);
        struct tt_class seed = {.key = key, .preferred = TT_DRIVER, .control = TT_ARMS};
        tt_seed(&db, &seed);
    }
    CHECK(tt_write_cache(path, @"resized", &db));
    CHECK(tt_init(&resized, 4096, 4, 0, 0));
    CHECK(tt_read_cache(path, @"resized", &resized) == 4096 && tt_lookup(&resized, &winner)->preferred == TT_16X16);
    tt_destroy(&resized);
    CHECK(tt_init(&resized, 256, 8, 0, 1));
    CHECK(tt_read_cache(path, @"resized", &resized) == 256 && tt_lookup(&resized, &winner)->preferred == TT_16X16);
    CHECK(tt_choose(&resized, TT_USE, &winner, 1, 0).side == TT_16X16 && !resized.probes);
    tt_destroy(&resized);
    tt_destroy(&db);
}

static void hardware_checks(void) API_AVAILABLE(macos(26.0))
{
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) return;
    MTL4RenderPassDescriptor *pass = [MTL4RenderPassDescriptor new];
    pass.renderTargetWidth = 256;
    pass.renderTargetHeight = 120;
    MTLTextureDescriptor *tex = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
        width:256 height:120 mipmapped:NO];
    tex.storageMode = MTLStorageModePrivate;
    tex.usage = MTLTextureUsageRenderTarget;
    pass.colorAttachments[0].texture = [device newTextureWithDescriptor:tex];
    struct tt_key key = key_for(1);
    CHECK(tt_pass_attachments(pass, 1, 0, &key) && key.arms == 15 && key.width == 256);
    pass.renderTargetArrayLength = 2;
    CHECK(!tt_pass_attachments(pass, 1, 0, &key));
    pass.renderTargetArrayLength = 1;
    pass.imageblockSampleLength = 4;
    CHECK(!tt_pass_attachments(pass, 1, 0, &key));
    pass.imageblockSampleLength = 0;
    if ([device supportsTextureSampleCount:4]) {
        tex.textureType = MTLTextureType2DMultisample;
        tex.sampleCount = 4;
        pass.colorAttachments[0].texture = [device newTextureWithDescriptor:tex];
        CHECK(pass.colorAttachments[0].texture && !tt_pass_attachments(pass, 1, 0, &key));
    }
}

int main(int argc, const char **argv)
{
    @autoreleasepool {
        CHECK(argc == 2);
        research_checks();
        NSString *path = [NSString stringWithUTF8String:argv[1]];
        cache_policy_checks(path);
        struct tt_db *db = calloc(1, sizeof(*db));
        struct tt_db *resumed = calloc(1, sizeof(*resumed));
        CHECK(db && resumed && tt_init(db, 256, 4, 0, 0) && tt_init(resumed, 4096, 8, 1, 1));
        struct tt_key dense = key_for(11), post = key_for(12);
        struct tt_choice c = tt_choose(db, TT_OFF, &dense, 1, 0);
        CHECK(c.side == TT_DRIVER && !c.ticket && !db->discoveries);
        const double benefits[TT_ARMS] = {120, 118, 78, 91};
        const double baseline[TT_ARMS] = {83, 83, 115, 102};
        const double alternate[TT_ARMS] = {83, 83, 115, 61};
        uint64_t now = train(db, dense, benefits, 0, 1500);
        struct tt_class *entry = tt_lookup(db, &dense);
        CHECK(entry && entry->preferred == TT_16X16 && entry->evidence >= TT_MIN_ROUNDS);
        CHECK(db->probes < 100 && entry->settled);
        now = train(db, post, baseline, now, 1100);
        CHECK(tt_lookup(db, &post)->preferred == TT_DRIVER && tt_lookup(db, &post)->settled);
        struct tt_key aged = dense;
        aged.work++;
        CHECK(tt_choose(db, TT_USE, &aged, 1, now).side == TT_DRIVER);
        now = train(db, aged, alternate, now, 1200);
        CHECK(tt_lookup(db, &aged)->preferred == TT_32X16);
        struct tt_key legacy = key_for(14);
        legacy.baseline = TT_16X16;
        const double driver_wins[] = {100, 101, 145, 109};
        now = train(db, legacy, driver_wins, now, 1200);
        CHECK(tt_lookup(db, &legacy)->preferred == TT_DRIVER);

        CHECK(tt_write_cache(path, @"test GPU / driver / policy", db));
        CHECK(tt_read_cache(path, @"test GPU / different driver / policy", resumed) == -1);
        CHECK(tt_read_cache(path, @"test GPU / driver / policy", resumed) == 4);
        CHECK(tt_lookup(resumed, &dense)->evidence == entry->evidence);
        uint64_t probes = resumed->probes;
        for (unsigned i = 0; i < 1000; i++) {
            c = tt_choose(resumed, TT_USE, &dense, 1, now);
            CHECK(c.side == TT_16X16 && !c.ticket);
        }
        CHECK(resumed->probes == probes && !resumed->changed);
        struct tt_key msaa = dense;
        msaa.samples = 4;
        c = tt_choose(resumed, TT_LEARN, &msaa, 1, now);
        CHECK(c.side == TT_DRIVER && !c.ticket && !tt_lookup(resumed, &msaa));

        now = train(db, dense, baseline, now, 2700);
        CHECK(entry->preferred == TT_DRIVER && entry->regressions == 1);
        struct tt_key invalid = key_for(13);
        do {
            now += UINT64_C(3000000);
            c = tt_choose(db, TT_LEARN, &invalid, 1, now);
        } while (!c.ticket);
        uint64_t expired = c.ticket;
        now += UINT64_C(4000000000);
        c = tt_choose(db, TT_LEARN, &invalid, 1, now);
        CHECK(c.ticket && c.ticket != expired && db->expired == 1);
        CHECK(tt_feedback(db, expired, now, 120, TT_32X32) == TT_UNCHANGED);
        CHECK(tt_feedback(db, c.ticket, now, NAN, TT_32X32) == TT_UNCHANGED);
        entry = tt_lookup(db, &invalid);
        unsigned rejects = 0;
        for (unsigned i = 0; i < TT_ARMS; i++) rejects += (unsigned)entry->arm[i].rejected;
        CHECK(entry->evidence == 0 && rejects == 2);
        for (unsigned i = 100; i < 20000; i++) {
            struct tt_key candidate = key_for(i);
            CHECK(!tt_choose(db, TT_LEARN, &candidate, 0, now).ticket);
        }
        unsigned resident = 0;
        for (unsigned i = 0; i < db->capacity; i++) resident += db->classes[i].key.pipelines != 0;
        CHECK(resident == db->resident && resident <= db->capacity && db->evictions);
        CHECK([@"{\"schema\":1," writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil]);
        tt_destroy(resumed);
        CHECK(tt_init(resumed, 512, 4, 0, 0));
        CHECK(tt_read_cache(path, @"test GPU / driver / policy", resumed) == -1);
        CHECK(tt_choose(resumed, TT_USE, &dense, 1, now).side == TT_DRIVER);
        if (@available(macOS 26.0, *)) hardware_checks();
        tt_destroy(resumed);
        tt_destroy(db);
        free(resumed);
        free(db);
        puts("tile-tune: PASS (convergence, baseline, regression, noise, bounded cache, persistence, invalidation and use mode)");
    }
    return 0;
}
