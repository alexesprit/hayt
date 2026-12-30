// The observed HDR10 path draws the scene in nits, draws HUD into cleared RGBA8,
// blends it over the scene, and encodes the result as PQ. Capture just before the
// blend. This pass signature was observed on Apple family 10 (M5 Pro only).
#pragma once

static NSString *const FG_SCENE_SOURCE =
    @"#include <metal_stdlib>\n"
    @"using namespace metal;\n"
    @"kernel void wmScene(texture2d<float, access::read> scene [[texture(0)]], texture2d<float, access::read> layer [[texture(1)]],\n"
    @"                    texture2d<float, access::write> color [[texture(2)]], texture2d<float, access::write> cover [[texture(3)]],\n"
    @"                    uint2 p [[thread_position_in_grid]])\n"
    @"{\n"
    @"    float3 y = pow(clamp(scene.read(p).rgb / 10000.0f, 0.0f, 1.0f), 0.1593017578125f);\n"
    @"    color.write(float4(pow((0.8359375f + 18.8515625f * y) / (1.0f + 18.6875f * y), 78.84375f), 1.0f), p);\n"
    @"    cover.write(float4(layer.read(p).a), p);\n"
    @"}\n";

static BOOL fg_scene_on(void)
{
    if (fg_scene_failed || !fg_scene_out.pq || !fg_inputs_requested()) return NO;
    static int on = -1;
    if (on < 0) {
#ifdef HAYT_BRIDGE_CONFIG_VERSION
        if (g_bridge_cfg_set) {
            on = g_bridge_cfg.fg_scene != 0 ? 1 : 0;
        } else
#endif
        {
            const char *e = getenv("HAYT_METALFX_FG_SCENE");
            on = !e || strcmp(e, "0") != 0;
        }
    }
    return on;
}

static BOOL fg_scene_pipeline(void)
{
    if (!fg_scene_pso) {
        NSError *e = nil;
        id<MTLFunction> f = [[device newLibraryWithSource:FG_SCENE_SOURCE options:nil error:&e] newFunctionWithName:@"wmScene"];
        fg_scene_pso = f ? [device newComputePipelineStateWithFunction:f error:&e] : nil;
        if (!fg_scene_pso) {
            fprintf(stderr, "hayt_metal: FG scene: %s\n", e.localizedDescription.UTF8String ?: "not made");
            fg_scene_failed = YES;
        }
    }
    return !fg_scene_failed;
}

// Exactly one draw in the pass that starts at `at`.
static BOOL fg_scene_one_draw(const u64 *w, u64 at, u64 count)
{
    unsigned draws = 0;
    while (at < count) {
        u64 op = w[at] & 0xffff, size = (w[at] >> 16) & 0xffff;
        if (!size || size > count - at) return NO;
        switch (op) {
        case K_END_PASS: return size == 1 && draws == 1;
        case K_DRAW: case K_DRAW_INDEXED: if (++draws > 1) return NO; break;
        case K_RENDER_PIPELINE: case K_RASTER: case K_VIEWPORTS: case K_SCISSORS:
        case K_ARGS: case K_VERTEX_BUFFERS: case K_BLEND_COLOR: case K_STENCIL_REF: break;
        default: return NO;
        }
        at += size;
    }
    return NO;
}

static BOOL fg_scene_before_blend(const u64 *o, const u64 *w, u64 at, u64 count)
{
    if (!fg_scene_layer || !o[0] || o[1] || o[2] || o[40] || o[44] || o[50] > 1 || o[51] > 1) return NO;
    id<MTLTexture> t = OBJ(o[0]);
    if (!fg_same_picture(t, fg_scene_target) || !(t.usage & MTLTextureUsageShaderRead)) return NO;
    for (int i = 1; i < 8; ++i) if (o[5 * i]) return NO;
    return fg_scene_one_draw(w, at, count);
}

// Each render pass in order, before it is encoded; `o` its words, its commands from `at`. YES: the layer goes over the
// scene in it, so the scene and the layer are to be taken now. Under submit_lock.
static BOOL fg_scene_pass(const u64 *o, const u64 *w, u64 at, u64 count)
{
    if (!o[0] || !fg_scene_on()) return NO;
    __unsafe_unretained id<MTLTexture> t = OBJ(o[0]);
    if (t.width != fg_scene_out.w || t.height != fg_scene_out.h) return NO;
    MTLPixelFormat f = t.pixelFormat;
    if (f == MTLPixelFormatRG11B10Float) {
        if (fg_scene_before_blend(o, w, at, count)) return fg_scene_pipeline();
        fg_scene_target = !o[1] && !(o[2] >> 8) ? t : nil;
        fg_scene_layer = nil;
        fg_scene_taken = fg_scene_shown = fg_scene_ambiguous_layer = NO;
    } else if (f == MTLPixelFormatRGBA8Unorm || f == MTLPixelFormatRGBA8Unorm_sRGB) {
        if (!o[1] && o[2] == 1 && !(o[4] >> 32) && fg_scene_target && !fg_scene_taken && !fg_scene_ambiguous_layer
            && t.sampleCount == 1 && (t.usage & MTLTextureUsageShaderRead)) {
            if (fg_scene_layer && !fg_same_picture(fg_scene_layer, t)) {
                fg_scene_layer = nil;
                fg_scene_ambiguous_layer = YES;
            } else {
                fg_scene_layer = t;
            }
        }
    } else if (f == fg_scene_out.format && fg_scene_taken && fg_composite_check(o, w, at, count, NULL)) {
        // The sum goes into a picture to present, and nothing after it writes there in this submission.
        fg_composite_target = t;
        fg_scene_shown = YES;
    }
    return NO;
}

static BOOL fg_shadow_checks(void)
{
    static int mode = -1;
    if (mode < 0) {
        const char *e = getenv("HAYT_METALFX_FG_SHADOWS");
        mode = !e ? 0 : !strcmp(e, "1") ? 1 : !strcmp(e, "all") ? 2 : 0;
        if (mode) fprintf(stderr, "hayt_metal: FG settle: fixed-shadow checks enabled for %s\n",
                          mode == 1 ? "HDR10 frames" : "all frames");
    }
    return mode == 2 || (mode == 1 && fg_scene_out.pq);
}
