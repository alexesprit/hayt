/* Standalone Apple 10 tile sizing study. No game shaders or assets. */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../../../bridge/metal/tile-tune-metal.h"
#include "../../../bridge/metal/tile-tune-store.h"

#define REQUIRE(test, ...) do { if (!(test)) { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); exit(1); } } while (0)

enum Depth { NoDepth, Depth, DepthStencil };
enum Actions { ClearStore, LoadStore, ClearDiscard };
struct Workload {
    const char *name;
    unsigned width, height, colors, bytes, samples, draws, instances, quads, span, fragment_steps;
    enum Depth depth;
    enum Actions actions;
    bool blend;
};
#define SMALL 240, 136
#define HEAVY 8192, 1, 12
static const struct Workload workloads[] = {
    {"small",             SMALL,    3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-216",         216, 136, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-240x160",     240, 160, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-256x136",     256, 136, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-256x160",     256, 160, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-272x144",     272, 144, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-288x180",     288, 180, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-320",         320, 180, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-480",         480, 272, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-1280",       1280, 720, 3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-4k-inst",     SMALL,    3, 8, 1,   1, 4096, 1, 12, 0, NoDepth, ClearStore, true},
    {"small-16k-inst",    SMALL,    3, 8, 1,   1, 16384,1, 12, 0, NoDepth, ClearStore, true},
    {"small-128-inst",    SMALL,    3, 8, 1,   1, 128,  1, 12, 0, NoDepth, ClearStore, true},
    {"small-32-draws",    SMALL,    3, 8, 1,  32, 256,  1, 12, 0, NoDepth, ClearStore, true},
    {"small-4-quads",     SMALL,    3, 8, 1,   1, 2048, 4, 12, 0, NoDepth, ClearStore, true},
    {"small-sparse",      SMALL,    3, 8, 1,   1, 8192, 1,  2, 0, NoDepth, ClearStore, true},
    {"small-wide-quads",  SMALL,    3, 8, 1,   1, 8192, 1, 32, 0, NoDepth, ClearStore, true},
    {"small-fragment",    SMALL,    3, 8, 1,   1, HEAVY,  24, NoDepth, ClearStore, true},
    {"small-opaque",      SMALL,    3, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, false},
    {"small-rgba8",       SMALL,    3, 4, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-rgba32f",     SMALL,    3,16, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-one-mrt",     SMALL,    1, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-six-mrt",     SMALL,    6, 8, 1,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-depth",       SMALL,    3, 8, 1,   1, HEAVY,   0, Depth, ClearStore, true},
    {"small-stencil",     SMALL,    3, 8, 1,   1, HEAVY,   0, DepthStencil, ClearStore, true},
    {"small-2x",          SMALL,    3, 8, 2,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-2x-rgba8",    SMALL,    3, 4, 2,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-4x",          SMALL,    3, 4, 4,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-4x-hdr",      SMALL,    3, 8, 4,   1, HEAVY,   0, NoDepth, ClearStore, true},
    {"small-load",        SMALL,    3, 8, 1,   1, HEAVY,   0, NoDepth, LoadStore, true},
    {"small-discard",     SMALL,    3, 8, 1,   1, HEAVY,   0, NoDepth, ClearDiscard, true},
    {"720p-three",       1280, 720, 3, 4, 1, 128, 32, 1, 32, 0, DepthStencil, ClearStore, false},
    {"720p-six",         1280, 720, 6, 4, 1, 128, 32, 1, 32, 0, DepthStencil, ClearStore, false},
    {"720p-six-hdr",     1280, 720, 6, 8, 1, 128, 32, 1, 32, 0, DepthStencil, ClearStore, false},
    {"720p-six-frag",    1280, 720, 6, 4, 1, 128, 32, 1, 32,24, DepthStencil, ClearStore, false},
    {"720p-six-low",     1280, 720, 6, 4, 1,   8, 32, 1, 32, 0, DepthStencil, ClearStore, false},
    {"720p-post",        1280, 720, 1, 8, 1,   1,  1, 1,  0,24, NoDepth, ClearStore, false},
    {"shadow",            768, 768, 0, 0, 1, 128, 32, 1, 32, 0, Depth, ClearStore, false},
};
#undef SMALL
#undef HEAVY

static const unsigned tile[][2] = {{0, 0}, {16, 16}, {32, 16}, {32, 32}};

static NSString *shader(struct Workload w)
{
    NSMutableString *s = [NSMutableString stringWithString:
        @"#include <metal_stdlib>\nusing namespace metal;\n"
         "struct V { float4 p [[position]]; uint h [[flat]]; };\n"
         "vertex V v(uint vid [[vertex_id]], uint iid [[instance_id]]) {\n"
         "  const float2 corners[] = {{0,0},{1,0},{0,1},{0,1},{1,0},{1,1}};\n"
         "  uint h = (iid * QUADS + vid / 6) * 0x9e3779b9u; h ^= h >> 16; h *= 0x85ebca6bu; h ^= h >> 13;\n"
         "  float2 pos = SPAN ? (float2(h % WIDTH, (h >> 16) % HEIGHT) + corners[vid % 6] * SPAN)"
         " / float2(WIDTH, HEIGHT) : corners[vid % 6];\n"
         "  return {float4(pos * 2 - 1, (float(h & 1023) + 0.5f) / 1024.0f, 1), h};\n"
         "}\n"];
    if (w.colors) {
        [s appendString:@"struct F {\n"];
        for (unsigned i = 0; i < w.colors; i++)
            [s appendFormat:@"float4 c%u [[color(%u)]];\n", i, i];
        [s appendString:
            @"};\nfragment F f(V v [[stage_in]]) {\n"
             "  float x = fract(float(v.h & 8191u) / 8192.0f + v.p.x * 0.017f + v.p.y * 0.023f);\n"
             "  for (uint i = 0; i < STEPS; ++i) x = fract(fma(x, x * 0.73f + 1.17f, 0.13f));\n"
             "  F f;\n"];
        for (unsigned i = 0; i < w.colors; i++)
            [s appendFormat:@"f.c%u = float4(x, fract(x + %ff), 1.0f - x, 0.35f);\n", i, i * 0.17 + 0.1];
        [s appendString:@"return f; }\n"];
    }
    return [NSString stringWithFormat:@"#define WIDTH %u\n#define HEIGHT %u\n#define SPAN %u\n"
            "#define QUADS %u\n#define STEPS %u\n%@", w.width, w.height, w.span, w.quads, w.fragment_steps, s];
}

static id<MTLTexture> texture(id<MTLDevice> d, struct Workload w, MTLPixelFormat format, unsigned samples)
{
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
        width:w.width height:w.height mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget;
    td.storageMode = MTLStorageModePrivate;
    td.sampleCount = samples;
    if (samples > 1) td.textureType = MTLTextureType2DMultisample;
    id<MTLTexture> t = [d newTextureWithDescriptor:td];
    REQUIRE(t, "%s: texture allocation failed", w.name);
    return t;
}

struct Sample { double pass_us, buffer_us; NSUInteger width, height; };
static struct Sample encode(id<MTL4CommandQueue> queue, id<MTL4CommandBuffer> cb, id<MTL4CommandAllocator> allocator,
                            id<MTL4CounterHeap> counter, uint64_t frequency, MTL4RenderPassDescriptor *p,
                            id<MTLRenderPipelineState> ps, id<MTLDepthStencilState> ds, struct Workload w)
{
    [allocator reset];
    if (counter) [counter invalidateCounterRange:NSMakeRange(0, 2)];
    [cb beginCommandBufferWithAllocator:allocator];
    if (counter) [cb writeTimestampIntoHeap:counter atIndex:0];
    id<MTL4RenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:p];
    REQUIRE(r, "%s: render encoder failed", w.name);
    struct Sample sample = {.width = r.tileWidth, .height = r.tileHeight};
    [r setRenderPipelineState:ps];
    if (ds) [r setDepthStencilState:ds];
    for (unsigned i = 0; i < w.draws; i++) {
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 * w.quads
            instanceCount:w.instances baseInstance:(NSUInteger)i * w.instances];
    }
    [r endEncoding];
    if (counter) [cb writeTimestampIntoHeap:counter atIndex:1];
    [cb endCommandBuffer];

    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block id<MTL4CommitFeedback> feedback;
    MTL4CommitOptions *options = [MTL4CommitOptions new];
    [options addFeedbackHandler:^(id<MTL4CommitFeedback> f) {
        feedback = f;
        dispatch_semaphore_signal(done);
    }];
    [queue commit:&cb count:1 options:options];
    REQUIRE(!dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)),
        "%s: GPU timeout", w.name);
    REQUIRE(!feedback.error, "%s: %s", w.name, feedback.error.description.UTF8String);
    if (counter) {
        NSData *time = [counter resolveCounterRange:NSMakeRange(0, 2)];
        const uint64_t *ticks = time.bytes;
        REQUIRE(time.length == 16 && ticks[0] && ticks[1] > ticks[0] && ticks[1] != UINT64_MAX,
            "%s: invalid GPU timestamps", w.name);
        sample.pass_us = (ticks[1] - ticks[0]) * 1e6 / frequency;
    }
    sample.buffer_us = (feedback.GPUEndTime - feedback.GPUStartTime) * 1e6;
    return sample;
}

static NSData *read_color(id<MTLDevice> d, id<MTLCommandQueue> queue, id<MTLTexture> t, unsigned bytes)
{
    NSUInteger row = t.width * bytes;
    NSUInteger length = row * t.height;
    id<MTLBuffer> output = [d newBufferWithLength:length options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cb = [queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    [blit copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
        sourceSize:MTLSizeMake(t.width, t.height, 1) toBuffer:output destinationOffset:0
        destinationBytesPerRow:row destinationBytesPerImage:length];
    [blit endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    REQUIRE(!cb.error, "readback: %s", cb.error.description.UTF8String);
    return [NSData dataWithBytes:output.contents length:length];
}

static uint32_t random_next(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

static void study(id<MTLDevice> d, struct Workload w, int rounds, uint32_t seed, bool verify,
                  struct tt_db *db, enum tt_mode mode)
{
    if (![d supportsTextureSampleCount:w.samples]) {
        fprintf(stderr, "%s: %ux MSAA unavailable\n", w.name, w.samples);
        return;
    }
    NSError *error = nil;
    id<MTLLibrary> lib = [d newLibraryWithSource:shader(w) options:nil error:&error];
    REQUIRE(lib, "%s: %s", w.name, error.description.UTF8String);
    MTLPixelFormat color = w.bytes == 4 ? MTLPixelFormatRGBA8Unorm
        : w.bytes == 8 ? MTLPixelFormatRGBA16Float : MTLPixelFormatRGBA32Float;
    MTLPixelFormat depth = w.depth == DepthStencil ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatDepth32Float;
    MTLRenderPipelineDescriptor *pipeline = [MTLRenderPipelineDescriptor new];
    pipeline.vertexFunction = [lib newFunctionWithName:@"v"];
    if (w.colors) pipeline.fragmentFunction = [lib newFunctionWithName:@"f"];
    pipeline.rasterSampleCount = w.samples;
    if (w.depth) pipeline.depthAttachmentPixelFormat = depth;
    if (w.depth == DepthStencil) pipeline.stencilAttachmentPixelFormat = depth;
    for (unsigned i = 0; i < w.colors; i++) {
        MTLRenderPipelineColorAttachmentDescriptor *c = pipeline.colorAttachments[i];
        c.pixelFormat = color;
        c.blendingEnabled = w.blend;
        c.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
        c.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    }
    id<MTLRenderPipelineState> ps = [d newRenderPipelineStateWithDescriptor:pipeline error:&error];
    REQUIRE(ps, "%s: %s", w.name, error.description.UTF8String);
    MTLDepthStencilDescriptor *depthDesc = [MTLDepthStencilDescriptor new];
    depthDesc.depthCompareFunction = MTLCompareFunctionLess;
    depthDesc.depthWriteEnabled = YES;
    if (w.depth == DepthStencil) {
        MTLStencilDescriptor *stencil = [MTLStencilDescriptor new];
        stencil.stencilCompareFunction = MTLCompareFunctionEqual;
        depthDesc.frontFaceStencil = depthDesc.backFaceStencil = stencil;
    }
    id<MTLDepthStencilState> ds = w.depth ? [d newDepthStencilStateWithDescriptor:depthDesc] : nil;

    id<MTL4CommandQueue> queue = [d newMTL4CommandQueue];
    id<MTL4CommandBuffer> cb = [d newCommandBuffer];
    id<MTL4CommandAllocator> allocator = [d newCommandAllocator];
    MTL4CounterHeapDescriptor *counterDesc = [MTL4CounterHeapDescriptor new];
    counterDesc.type = MTL4CounterHeapTypeTimestamp;
    counterDesc.count = 2;
    bool need_counter = !db || mode == TT_LEARN;
    id<MTL4CounterHeap> counter = need_counter ? [d newCounterHeapWithDescriptor:counterDesc error:&error] : nil;
    uint64_t frequency = need_counter ? [d queryTimestampFrequency] : 0;
    REQUIRE(queue && cb && allocator && (!need_counter || (counter && frequency)), "Metal 4 setup failed");
    MTLResidencySetDescriptor *residentDesc = [MTLResidencySetDescriptor new];
    id<MTLResidencySet> resident = [d newResidencySetWithDescriptor:residentDesc error:&error];
    REQUIRE(resident, "residency set: %s", error.description.UTF8String);
    MTL4RenderPassDescriptor *pass = [MTL4RenderPassDescriptor new];
    pass.renderTargetWidth = w.width;
    pass.renderTargetHeight = w.height;
    id<MTLTexture> output[6] = {nil};
    for (unsigned i = 0; i < w.colors; i++) {
        MTLRenderPassColorAttachmentDescriptor *c = pass.colorAttachments[i];
        c.texture = texture(d, w, color, w.samples);
        [resident addAllocation:c.texture];
        c.loadAction = MTLLoadActionClear;
        c.clearColor = MTLClearColorMake(0.11, 0.22, 0.33, 1);
        c.storeAction = w.actions == ClearDiscard ? MTLStoreActionDontCare : MTLStoreActionStore;
        if (w.samples > 1) {
            c.resolveTexture = texture(d, w, color, 1);
            [resident addAllocation:c.resolveTexture];
            c.storeAction = MTLStoreActionMultisampleResolve;
        }
        output[i] = c.resolveTexture ?: c.texture;
    }
    if (w.depth) {
        pass.depthAttachment.texture = texture(d, w, depth, w.samples);
        [resident addAllocation:pass.depthAttachment.texture];
        pass.depthAttachment.loadAction = MTLLoadActionClear;
        pass.depthAttachment.clearDepth = 1;
        pass.depthAttachment.storeAction = MTLStoreActionDontCare;
    }
    if (w.depth == DepthStencil) {
        pass.stencilAttachment.texture = pass.depthAttachment.texture;
        pass.stencilAttachment.loadAction = MTLLoadActionClear;
        pass.stencilAttachment.storeAction = MTLStoreActionDontCare;
    }
    [resident commit];
    [queue addResidencySet:resident];

    if (db) {
        struct tt_key key = {.pipelines = tt_hash(w.name, strlen(w.name)), .draws = tt_bucket(w.draws),
            .instances = tt_bucket((uint64_t)w.draws * w.instances),
            .work = tt_bucket((uint64_t)w.draws * w.instances * w.quads * 6)};
        for (unsigned i = 0; i < 8; i++) {
            encode(queue, cb, allocator, nil, 0, pass, ps, ds, w);
            if (w.actions == LoadStore) {
                for (unsigned j = 0; j < w.colors; j++) pass.colorAttachments[j].loadAction = MTLLoadActionLoad;
            }
        }
        unsigned ds_mask = w.depth == DepthStencil ? 3 : w.depth == Depth ? 1 : 0;
        bool eligible = tt_pass_attachments(pass, (1u << w.colors) - 1, ds_mask, &key);
        for (int round = 0; round < rounds; round++) {
            @autoreleasepool {
                uint64_t now = clock_gettime_nsec_np(CLOCK_MONOTONIC);
                struct tt_probe_schedule schedule;
                if (db->scheduler) schedule = tt_schedule(db->step + 1, 1);
                struct tt_choice choice = eligible ? tt_choose_at(db, mode, &key, TT_PROBE_AVAILABLE,
                    now, db->scheduler ? &schedule : NULL, 1) : (struct tt_choice){0};
                const unsigned tune_to_study[] = {0, 3, 1, 2};
                pass.tileWidth = tile[tune_to_study[choice.side]][0];
                pass.tileHeight = tile[tune_to_study[choice.side]][1];
                tt_record_cap_submission(db->research, db->scheduler ? schedule.lane : TT_LANE_FIXED,
                    choice.cap_denied, choice.ticket != 0);
                if (choice.ticket) tt_measurement_issued(db, choice.ticket, now, 1, 0, 1);
                struct Sample t = encode(queue, cb, allocator, choice.ticket ? counter : nil, frequency, pass, ps, ds, w);
                if (choice.ticket) tt_count(db->research, TT_STAT_GPU_CALLBACK);
                enum tt_event event = tt_feedback(db, choice.ticket, clock_gettime_nsec_np(CLOCK_MONOTONIC),
                    t.pass_us, tt_observed_size(t.width, t.height));
                if (event) fprintf(stderr, "%s: trial %d choice=%u (%s)\n", w.name, round + 1,
                    tt_lookup(db, &key)->preferred, event == TT_REGRESSION ? "fallback" : "selected");
                printf("%s,%d,%u,%u,%u,%lu,%lu,%.3f,%.3f\n", w.name, round, choice.side,
                    choice.preferred, choice.ticket != 0, t.width, t.height, t.pass_us, t.buffer_us);
            }
        }
        struct tt_class *result = eligible ? tt_lookup(db, &key) : NULL;
        fprintf(stderr, "%s: pipeline=%016llx eligible=%d preferred=%u rounds=%u evidence=%u\n",
            w.name, (unsigned long long)key.pipelines, eligible, result ? result->preferred : 0,
            result ? result->rounds : 0, result ? result->evidence : 0);
        return;
    }

    // Apple documents 32x16 as the maximum at 4x on Apple 10.
    unsigned arms = w.samples == 4 ? 3 : 4;
    struct Sample observed[4] = {0};
    id<MTLCommandQueue> readback = verify ? [d newCommandQueue] : nil;
    NSData *reference[6] = {nil};
    for (unsigned arm = 0; arm < arms; arm++) {
        pass.tileWidth = tile[arm][0];
        pass.tileHeight = tile[arm][1];
        if (w.actions == LoadStore) {
            struct Workload clear = w;
            clear.draws = 0;
            for (unsigned i = 0; i < w.colors; i++) pass.colorAttachments[i].loadAction = MTLLoadActionClear;
            encode(queue, cb, allocator, counter, frequency, pass, ps, ds, clear);
            for (unsigned i = 0; i < w.colors; i++) pass.colorAttachments[i].loadAction = MTLLoadActionLoad;
        }
        observed[arm] = encode(queue, cb, allocator, counter, frequency, pass, ps, ds, w);
        if (verify && w.actions != ClearDiscard) {
            for (unsigned i = 0; i < w.colors; i++) {
                NSData *pixels = read_color(d, readback, output[i], w.bytes);
                if (arm == 0) {
                    reference[i] = pixels;
                    const uint8_t *data = pixels.bytes;
                    bool varied = false;
                    for (NSUInteger at = w.bytes; at < pixels.length; at += w.bytes) {
                        if (memcmp(data, data + at, w.bytes)) { varied = true; break; }
                    }
                    REQUIRE(varied, "%s: color %u is uniform", w.name, i);
                } else {
                    REQUIRE([pixels isEqualToData:reference[i]], "%s: arm %u differs on color %u", w.name, arm, i);
                }
            }
        }
        if (arm) {
            REQUIRE(observed[arm].width == tile[arm][0] && observed[arm].height == tile[arm][1],
                "%s: arm %u reported %lux%lu", w.name, arm, observed[arm].width, observed[arm].height);
        }
    }
    fprintf(stderr, "%s: stock reports %lux%lu, %u arms%s\n", w.name, observed[0].width, observed[0].height,
        arms, verify && w.colors && w.actions != ClearDiscard ? ", color output bit-exact" : "");
    for (int round = -6; round < rounds; round++) {
        @autoreleasepool {
            unsigned order[] = {0, 1, 2, 3};
            for (unsigned i = arms - 1; i > 0; i--) {
                unsigned j = random_next(&seed) % (i + 1);
                unsigned temp = order[i];
                order[i] = order[j];
                order[j] = temp;
            }
            for (unsigned position = 0; position < arms; position++) {
                unsigned arm = order[position];
                pass.tileWidth = tile[arm][0];
                pass.tileHeight = tile[arm][1];
                struct Sample t = encode(queue, cb, allocator, counter, frequency, pass, ps, ds, w);
                if (round >= 0)
                    printf("%s,%d,%u,%u,%lu,%lu,%.3f,%.3f\n", w.name, round, position, arm,
                        t.width, t.height, t.pass_us, t.buffer_us);
            }
        }
    }
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        REQUIRE(argc <= 6, "usage: tile-study [rounds [seed [case-prefix [verify|learn|use|off [cache.json]]]]]");
        int rounds = argc > 1 ? atoi(argv[1]) : 41;
        uint32_t seed = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 163;
        const char *prefix = argc > 3 ? argv[3] : "";
        const char *action = argc > 4 ? argv[4] : "";
        bool verify = !strcmp(action, "verify");
        bool tune = !strcmp(action, "learn") || !strcmp(action, "use") || !strcmp(action, "off");
        enum tt_mode mode = !strcmp(action, "learn") ? TT_LEARN : !strcmp(action, "use") ? TT_USE : TT_OFF;
        REQUIRE((!action[0] || verify || tune) && ((mode != TT_OFF) == (argc == 6)), "invalid study mode or cache path");
        REQUIRE(rounds > 0 && seed, "positive rounds and nonzero seed required");
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        REQUIRE(d && [d supportsFamily:MTLGPUFamilyMetal4], "a live Metal 4 device is required");
        fprintf(stderr, "%s, %s, rounds=%d, seed=%u\n", d.name.UTF8String,
            NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String, rounds, seed);
        struct tt_db storage = {0};
        struct tt_db *db = tune ? &storage : NULL;
        REQUIRE(!tune || ([d supportsFamily:MTLGPUFamilyApple10]
            && ![d supportsFamily:(MTLGPUFamily)1011]), "autotune study requires Apple 10");
        REQUIRE(mode == TT_OFF || tt_init_configured(db, mode), "could not allocate tile study cache");
        NSString *cache = argc == 6 ? [NSString stringWithUTF8String:argv[5]] : nil;
        NSString *compat = [NSString stringWithFormat:@"standalone | %@ | %@", d.name,
            NSProcessInfo.processInfo.operatingSystemVersionString];
        if (db) {
            db->random = seed;
            const char *scheduler = getenv("HAYT_METAL_TILE_SCHEDULER"), *telemetry = getenv("HAYT_METAL_TILE_TELEMETRY");
            if (mode == TT_LEARN && scheduler && !strcmp(scheduler, "1"))
                REQUIRE(tt_enable_scheduler(db), "could not allocate tile scheduler");
            if (mode != TT_OFF && telemetry && !strcmp(telemetry, "1")) {
                db->research = calloc(1, sizeof(*db->research));
                REQUIRE(db->research, "could not allocate tile telemetry");
            }
            int loaded = cache ? tt_read_cache(cache, compat, db) : 0;
            fprintf(stderr, "standalone tile tune loaded=%d mode=%s capacity=%u ways=%u\n", loaded, action, db->capacity, db->ways);
            puts("case,round,arm,preferred,profiled,encoder_tile_width,encoder_tile_height,pass_us,buffer_us");
        } else {
            puts("case,round,position,arm,encoder_tile_width,encoder_tile_height,pass_us,buffer_us");
        }
        bool matched = false;
        for (size_t i = 0; i < sizeof(workloads) / sizeof(*workloads); i++) {
            if (strncmp(workloads[i].name, prefix, strlen(prefix))) continue;
            @autoreleasepool { study(d, workloads[i], rounds, seed ^ (uint32_t)i ?: 1, verify, db, mode); }
            matched = true;
        }
        REQUIRE(matched, "no case matches '%s'", prefix);
        if (mode == TT_LEARN) REQUIRE(tt_write_cache(cache, compat, db), "could not write tile study cache");
        if (db && db->research) {
            static const char *lanes[] = {"fixed", "discovery", "value"};
            unsigned long long issues = 0, accepted = 0;
            for (unsigned i = 0; i < TT_LANE_COUNT; i++) {
                const struct tt_lane_stats *lane = &db->research->schedule_window.lane[i];
                unsigned long long opened = lane->stats[TT_LANE_STAT_NEW_ISSUED], continued = lane->stats[TT_LANE_STAT_CONT_ISSUED];
                issues += opened + continued;
                accepted += lane->stats[TT_LANE_STAT_ACCEPTED];
                fprintf(stderr, "tile-study telemetry lane=%s opportunities=%llu admission=%llu continuation=%llu accepted=%llu applied_gain_us=%.3f\n",
                    lanes[i], (unsigned long long)lane->stats[TT_LANE_STAT_OPPORTUNITIES], opened, continued,
                    (unsigned long long)lane->stats[TT_LANE_STAT_ACCEPTED], lane->applied_gain_us);
            }
            REQUIRE(issues == db->probes && issues == db->research->stats[TT_STAT_ISSUED]
                && accepted == db->research->accepted, "tile telemetry did not reconcile");
            free(db->research);
        }
        if (db) tt_destroy(db);
    }
    return 0;
}
