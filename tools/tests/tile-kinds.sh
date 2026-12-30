#!/bin/sh
# Verifies tile-kinds.h pass table matching and bit-identical pixels across
# 32x32, 16x16, and 32x16 tile dimensions on live Metal.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/tile-kinds.XXXXXX")
trap 'rm -rf "$TMP"' EXIT

{
    printf '#import <Foundation/Foundation.h>\n#import <Metal/Metal.h>\n#include <os/lock.h>\ntypedef unsigned long long u64;\n'
    sed -nE 's/^    (K_PASS|K_END_PASS|K_DRAW|K_DRAW_INDEXED|K_DRAW_MESH|K_DRAW_GEOMETRY|K_INDIRECT|K_EXPAND_RECTS_INDIRECT|K_CLEAR_RECT|K_BARRIER|K_QUERY_BEGIN|K_QUERY_END|K_RENDER_PIPELINE|K_RASTER|K_VIEWPORTS|K_SCISSORS|K_BLEND_COLOR|K_STENCIL_REF|K_ARGS|K_VERTEX_BUFFERS) = ([0-9]+),.*/enum { \1 = \2 };/p' "$ROOT/bridge/metal/bridge-pipelines.h"
    printf '#include "%s"\n' "$ROOT/bridge/metal/tile-kinds.h"
    printf '#include "%s"\n' "$ROOT/bridge/metal/tile-apple10.h"
    printf '#import <objc/runtime.h>\n#define OBJ(x) ((__bridge id)(void *)(uintptr_t)(x))\nstatic char tt_pipeline_tag, tt_depth_tag;\n'
    printf '#include "%s"\n' "$ROOT/bridge/metal/tile-tune-pass.h"
    printf '#include "%s"\n' "$ROOT/bridge/metal/mtl4-pass-metadata.h"
    cat <<'TEST'
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "tile-kinds: %s\n", #x); return 1; } } while (0)
#define HEAD(k, l) ((u64)(k) | (u64)(l) << 16)
int main(void)
{
    @autoreleasepool {
        u64 pass[53] = { 0 };
        pass[48] = 48; pass[49] = 30;
        const u64 two[] = { HEAD(K_DRAW, 6), 4, 0, 12, 16, 0, HEAD(K_DRAW, 6), 4, 0, 12, 16, 0, HEAD(K_END_PASS, 1) };
        CHECK(tile_kinds_side(pass, two, 0, 13) == 2);
        pass[0] = 1;
        CHECK(tile_kinds_side(pass, two, 0, 13) == 0);
        pass[5] = 2; pass[10] = 3;
        pass[48] = 216; pass[49] = 136;
        CHECK(tile_apple10_shape(pass));
        pass[48] = 256; pass[49] = 160;
        CHECK(tile_apple10_shape(pass));
        pass[48] = 272;
        CHECK(!tile_apple10_shape(pass));
        pass[48] = 240; pass[49] = 136;
        pass[40] = 1;
        CHECK(!tile_apple10_shape(pass));
        pass[40] = 0; pass[44] = 1;
        CHECK(!tile_apple10_shape(pass));
        pass[44] = 0; pass[50] = 4;
        CHECK(!tile_apple10_shape(pass));
        pass[50] = 1; pass[51] = 2;
        CHECK(!tile_apple10_shape(pass));
        pass[51] = 1; pass[15] = 4;
        CHECK(!tile_apple10_shape(pass));
        pass[15] = 0;
        const u64 direct[] = { HEAD(K_DRAW, 6), MTLPrimitiveTypeTriangle, 0, 6, 4096, 0 };
        const u64 indexed[] = { HEAD(K_DRAW_INDEXED, 9), MTLPrimitiveTypeTriangleStrip, 4, 0, 1, 0, 8192, 0, 0 };
        struct tile_apple10_work work = {0};
        tile_apple10_count(&work, K_DRAW, 6, direct);
        tile_apple10_count(&work, K_DRAW_INDEXED, 9, indexed);
        CHECK(!work.unsupported && work.draws == 2 && work.instances == 12288);
        tile_apple10_count(&work, K_DRAW_INDEXED, 9, indexed);
        CHECK(work.unsupported && work.instances == 12288);
        work = (struct tile_apple10_work){0};
        tile_apple10_count(&work, K_DRAW, 2, direct);
        CHECK(work.unsupported);
        work = (struct tile_apple10_work){0};
        tile_apple10_count(&work, K_INDIRECT, 1, direct);
        CHECK(work.unsupported);
        for (size_t i = 0; i < sizeof(tile_kinds) / sizeof(*tile_kinds); i++) {
            const uint16_t *row = tile_kinds[i];
            u64 key[53] = {0};
            key[48] = row[0]; key[49] = row[1]; key[40] = row[3];
            for (unsigned c = 0; c < row[2]; c++) key[c * 5] = 1;
            struct tile_draw_counts counts = {
                row[4] ? 1ull << (2 * row[4] - 1) : 1, row[5] == 2 ? 1024 : row[5] == 1 ? 4 : 0
            };
            uint32_t kind = tile_kind_from_draws(key, counts, 0);
            CHECK(m4_cached_tile_side(key, counts) == tile_table_side(tile_table_key(key, kind)));
            CHECK(m4_cached_tile_side(key, counts) != 0);
            key[48] += 65536;
            CHECK(m4_cached_tile_side(key, counts) == 0);
        }
        const u64 passes[] = {
            HEAD(K_DRAW, 6), MTLPrimitiveTypeTriangle, 0, 6, 4096, 0,
            HEAD(K_QUERY_BEGIN, 3), 1, 2, HEAD(K_BARRIER, 2), 0,
            HEAD(K_INDIRECT, 17), 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            HEAD(K_END_PASS, 1), HEAD(K_DRAW, 6), 0, 0, 6, 1, 0
        };
        struct m4_pass_metadata facts = m4_collect_pass_metadata(passes, 0, 35, 7, 1, 1, 1, 0);
        CHECK(facts.ended && !facts.malformed && facts.after == 29 && facts.next_indirect == 8);
        CHECK(facts.barrier && facts.queries && facts.tile_work.unsupported);
        CHECK(facts.table_draws.draws == 2 && facts.table_draws.instances == 4096);
        CHECK(tile_kind_from_draws(pass, facts.table_draws, 0) == tile_kind(pass, passes, 0, 35, 0));
        CHECK(m4_cached_tile_side(pass, facts.table_draws) == tile_kinds_side(pass, passes, 0, 35));
        facts = m4_collect_pass_metadata(passes, 0, 28, 7, 1, 1, 1, 0);
        CHECK(!facts.ended && !facts.malformed && facts.after == 28);
        facts = m4_collect_pass_metadata(passes, 0, 27, 7, 1, 1, 1, 0);
        CHECK(!facts.ended && facts.malformed && facts.next_indirect == 7);
        facts = m4_collect_pass_metadata(passes, 0, 35, 7, 0, 0, 1, 0);
        CHECK(facts.ended && facts.after == 29 && !facts.queries && !facts.barrier);
        CHECK(!facts.table_draws.draws && facts.tile_work.unsupported);
        NSObject *tagged = [NSObject new];
        NSObject *depth_state = [NSObject new];
        objc_setAssociatedObject(tagged, &tt_pipeline_tag, @123, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(depth_state, &tt_depth_tag, @456, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        u64 tunable[] = {
            HEAD(K_RENDER_PIPELINE, 3), (u64)(uintptr_t)(__bridge void *)tagged, (u64)(uintptr_t)(__bridge void *)depth_state,
            HEAD(K_DRAW, 6), MTLPrimitiveTypeTriangle, 0, 6, 4096, 0, HEAD(K_END_PASS, 1)
        };
        facts = m4_collect_pass_metadata(tunable, 0, 10, 0, 1, 1, 0, 1);
        CHECK(facts.ended && !facts.tune_work.unsupported && facts.tune_work.changes == 1);
        CHECK(facts.tune_work.elements == 24576 && facts.table_draws.instances == 4096);
        u64 signature = facts.tune_work.signature;
        tunable[2] = 0;
        facts = m4_collect_pass_metadata(tunable, 0, 10, 0, 1, 1, 0, 1);
        CHECK(!facts.tune_work.unsupported && facts.tune_work.signature != signature);
        tunable[3] = HEAD(K_BARRIER, 6);
        facts = m4_collect_pass_metadata(tunable, 0, 10, 0, 1, 1, 0, 1);
        CHECK(facts.tune_work.unsupported && facts.barrier);
        uint32_t seed = 163;
        for (unsigned trial = 0; trial < 10000; trial++) {
            u64 stream[17 * 32 + 1] = {0};
            unsigned words = 0, next_indirect = 7;
            int queries = 0, barrier = 0;
            u64 draws = 0, instances = 0;
            for (unsigned command = 0; command < 32; command++) {
                seed = seed * 1664525u + 1013904223u;
                switch (seed >> 29) {
                case 0:
                    memcpy(stream + words, direct, sizeof(direct));
                    draws++; instances += direct[4]; words += 6;
                    break;
                case 1:
                    memcpy(stream + words, indexed, sizeof(indexed));
                    draws++; instances += indexed[6]; words += 9;
                    break;
                case 2:
                    stream[words] = HEAD(K_INDIRECT, 17);
                    draws++; next_indirect++; words += 17;
                    break;
                case 3:
                    stream[words] = HEAD(K_DRAW_MESH, 7);
                    draws++; words += 7;
                    break;
                case 4:
                    stream[words] = HEAD(K_BARRIER, 2);
                    barrier = 1; words += 2;
                    break;
                case 5:
                    stream[words] = HEAD(K_QUERY_END, 3);
                    queries = 1; words += 3;
                    break;
                default:
                    continue;
                }
            }
            stream[words] = HEAD(trial & 1 ? K_END_PASS : K_PASS, 1);
            facts = m4_collect_pass_metadata(stream, 0, words + 1, 7, 1, 1, 0, 0);
            CHECK(facts.ended && !facts.malformed && facts.after == words + (trial & 1));
            CHECK(facts.next_indirect == next_indirect && facts.queries == queries && facts.barrier == barrier);
            CHECK(facts.table_draws.draws == draws && facts.table_draws.instances == instances);
            const uint16_t *row = tile_kinds[trial % (sizeof(tile_kinds) / sizeof(*tile_kinds))];
            pass[48] = row[0]; pass[49] = row[1]; pass[40] = row[3];
            for (unsigned c = 0; c < 8; c++) pass[c * 5] = c < row[2];
            CHECK(m4_cached_tile_side(pass, facts.table_draws) == tile_kinds_side(pass, stream, 0, words + 1));
        }
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        if (!d) { puts("tile-kinds: no Metal device, table only"); return 0; }
        if (@available(macOS 26.0, *)) {
            MTL4RenderPassDescriptor *desc = [MTL4RenderPassDescriptor new];
            MTLTextureDescriptor *color = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
                width:240 height:136 mipmapped:NO];
            color.usage = MTLTextureUsageRenderTarget;
            for (int i = 0; i < 3; i++) {
                desc.colorAttachments[i].texture = [d newTextureWithDescriptor:color];
                desc.colorAttachments[i].loadAction = MTLLoadActionClear;
                desc.colorAttachments[i].storeAction = MTLStoreActionStore;
            }
            CHECK(tile_apple10_attachments(desc, pass, work, 0, 1));
            desc.colorAttachments[1].loadAction = MTLLoadActionDontCare;
            CHECK(!tile_apple10_attachments(desc, pass, work, 0, 1));
            desc.colorAttachments[1].loadAction = MTLLoadActionLoad;
            color.pixelFormat = MTLPixelFormatRGBA8Unorm;
            desc.colorAttachments[1].texture = [d newTextureWithDescriptor:color];
            CHECK(!tile_apple10_attachments(desc, pass, work, 0, 1));
        }
        NSError *e = nil;
        id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct O{float4 p[[position]];uint i[[flat]];};"
            "vertex O v(uint v[[vertex_id]],uint i[[instance_id]]){uint h=i*2654435761u;float2 c=float2(h&1023,(h>>10)&1023)/512-1;O o;"
            "o.p=float4(c*float2(1,.1)+float2(v&1,v>>1)*.03,float((h>>20)&255)/256,1);o.i=i;return o;}"
            "fragment uint2 f(O o[[stage_in]]){return uint2(o.i,uint(o.p.x));}" options:nil error:&e];
        MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
        pd.vertexFunction = [l newFunctionWithName:@"v"]; pd.fragmentFunction = [l newFunctionWithName:@"f"];
        pd.colorAttachments[0].pixelFormat = MTLPixelFormatRG32Uint; pd.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        id<MTLRenderPipelineState> ps = [d newRenderPipelineStateWithDescriptor:pd error:&e];
        CHECK(ps);
        MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new];
        dd.depthCompareFunction = MTLCompareFunctionLess; dd.depthWriteEnabled = YES;
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLBuffer> out[3];
        for (int k = 0; k < 3; k++) {
            MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG32Uint width:500 height:300 mipmapped:NO];
            t.usage = MTLTextureUsageRenderTarget; t.storageMode = MTLStorageModePrivate;
            id<MTLTexture> c = [d newTextureWithDescriptor:t];
            t.pixelFormat = MTLPixelFormatDepth32Float;
            MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor new];
            p.colorAttachments[0].texture = c; p.colorAttachments[0].loadAction = MTLLoadActionClear; p.colorAttachments[0].storeAction = MTLStoreActionStore;
            p.depthAttachment.texture = [d newTextureWithDescriptor:t]; p.depthAttachment.loadAction = MTLLoadActionClear; p.depthAttachment.clearDepth = 1;
            tile_set(p, (uint32_t)k + 1);
            CHECK(p.tileWidth == (k == 1 ? 16 : 32) && p.tileHeight == (k ? 16 : 32));
            id<MTLCommandBuffer> b = [q commandBuffer];
            id<MTLRenderCommandEncoder> r = [b renderCommandEncoderWithDescriptor:p];
            [r setRenderPipelineState:ps]; [r setDepthStencilState:[d newDepthStencilStateWithDescriptor:dd]];
            [r drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:20000];
            [r endEncoding];
            out[k] = [d newBufferWithLength:500 * 300 * 8 options:0];
            id<MTLBlitCommandEncoder> x = [b blitCommandEncoder];
            [x copyFromTexture:c sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(500, 300, 1)
                      toBuffer:out[k] destinationOffset:0 destinationBytesPerRow:4000 destinationBytesPerImage:1200000];
            [x endEncoding]; [b commit]; [b waitUntilCompleted];
            CHECK(!b.error);
        }
        u64 drawn = 0; for (int i = 0; i < 150000; i++) drawn += ((u64 *)out[0].contents)[i] != 0;
        CHECK(drawn > 5000);
        CHECK(!memcmp(out[0].contents, out[1].contents, 1200000));
        CHECK(!memcmp(out[0].contents, out[2].contents, 1200000));
        printf("tile-kinds: PASS (%llu pixels bit-exact across 32x32, 16x16, 32x16)\n", drawn);
    }
    return 0;
}
TEST
} > "$TMP/test.m"
/usr/bin/clang -fobjc-arc -framework Foundation -framework Metal "$TMP/test.m" -o "$TMP/test"
HAYT_METAL_TILE_KINDS=1 MTL_DEBUG_LAYER="${MTL_DEBUG_LAYER:-1}" "$TMP/test"
