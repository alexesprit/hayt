#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

typedef uint64_t u64;
enum { K_PASS = 1, K_END_PASS, K_DRAW, K_DRAW_INDEXED, K_RENDER_PIPELINE, K_RASTER,
       K_VIEWPORTS, K_SCISSORS, K_ARGS, K_VERTEX_BUFFERS, K_BLEND_COLOR, K_STENCIL_REF, K_INDIRECT };
#define OBJ(h) ((__bridge id)(void *)(uintptr_t)(h))
#define HANDLE(o) ((u64)(uintptr_t)(__bridge void *)(o))
#define COMMAND(op, size) ((op) | ((u64)(size) << 16))

static id<MTLDevice> device;
static BOOL mfx_fg_enabled = YES;
static int mfx_fg_ok = 1, mfx_redstone_enabled;
static id<MTLTexture> fg_composite_target, fg_scene_target, fg_scene_layer, fg_scene_cover;
static BOOL fg_scene_taken, fg_scene_shown, fg_scene_ambiguous_layer;
static struct { NSUInteger w, h; MTLPixelFormat format; BOOL pq; } fg_scene_out;
static id<MTLComputePipelineState> fg_scene_pso;
static BOOL fg_scene_failed;
static _Atomic int fg_prev_ready, fg_snap_valid;
static int fg_need_reset, fg_snap_from_pass, fg_snap_depth_rev, fg_snap_reset;
static BOOL fg_snap_redstone, fg_snap_dejittered, fg_snap_jitter_known;
static float fg_snap_near, fg_snap_far, fg_snap_fov, fg_snap_dt, fg_snap_mv_sx, fg_snap_mv_sy;
static float fg_snap_jitter_x, fg_snap_jitter_y, fg_mv_sx, fg_mv_sy;
static int fg_mv_scale_custom, rs_turn;
static u64 rs_depth_no[2];
static NSUInteger fg_snap_w, fg_snap_h;
static id<MTLTexture> fg_prev_color, fg_curr_color, fg_depth_r32f, fg_motion_snap, rs_depth[2], rs_motion;
static u64 fg_prev_w, fg_prev_h, fg_prev_fmt, fg_prev_usage, fg_curr_w, fg_curr_h, fg_curr_fmt, fg_curr_usage;
static void fg_pass_reset_frame(void) {}
static BOOL fg_pass_tex_aliases(id<MTLTexture> a, id<MTLTexture> b)
{
    return (a.parentTexture ?: a) == (b.parentTexture ?: b);
}
// The standalone fg-ui-split fixture checks the real stream-tail matcher.
static BOOL fg_composite_check(const u64 *o, const u64 *w, u64 at, u64 count, void *out)
{
    return o[0] && !o[2] && at + 1 == count && w[at] == COMMAND(K_END_PASS, 1);
}

#include "fg-input.h"
#include "fg-split-repeat.h"
#include "fg-scene.h"

static id<MTLTexture> texture(MTLPixelFormat fmt, NSUInteger w, NSUInteger h, MTLTextureUsage use)
{
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt width:w height:h mipmapped:NO];
    d.storageMode = MTLStorageModeShared;
    d.usage = use;
    id<MTLTexture> t = [device newTextureWithDescriptor:d];
    assert(t);
    return t;
}

static void test_selection(void)
{
    fg_split_refusals_reset();
    for (int i = 0; i < 10; i++) fg_split_refused(YES, NO);
    assert(fg_split_refusals == 8);
    fg_split_refused(YES, YES);
    assert(fg_split_refusals == 0);

    id<MTLTexture> picture = texture(MTLPixelFormatRGBA8Unorm, 192, 108, MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView);
    id<MTLTexture> overlay = texture(MTLPixelFormatRGBA8Unorm_sRGB, 96, 54, MTLTextureUsageShaderRead);
    fg_prev_color = picture;
    fg_depth_r32f = texture(MTLPixelFormatR32Float, 128, 72, MTLTextureUsageShaderRead);
    fg_motion_snap = texture(MTLPixelFormatRG16Float, 128, 72, MTLTextureUsageShaderRead);
    fg_snap_jitter_known = fg_snap_dejittered = YES;
    fg_snap_jitter_x = 0.25f;
    struct fg_frame_inputs in = fg_take_frame_inputs(20, picture, overlay, NO, YES);
    assert(in.mode == FG_SCENE_PRESENT_PLANE && in.color == picture && in.overlay == overlay && !in.coverage);
    assert(in.depth == fg_depth_r32f && in.motion == fg_motion_snap && in.jitter_x == 0.25f && !in.previous);
    assert(!fg_scene_on());
    atomic_store(&fg_prev_ready, 1);
    fg_input_advance(&in, in.mode);
    in = fg_take_frame_inputs(21, picture, overlay, NO, YES);
    assert(fg_input_previous(&in, in.mode) == picture && in.previous_frame == 20);
    assert(!fg_input_previous(&in, FG_SCENE_COMPOSITED));
    in = fg_take_frame_inputs(22, picture, overlay, NO, YES);
    assert(!in.previous);
    fg_depth_r32f = texture(MTLPixelFormatR32Float, 96, 54, MTLTextureUsageShaderRead);
    fg_motion_snap = texture(MTLPixelFormatRG16Float, 96, 54, MTLTextureUsageShaderRead);
    in = fg_take_frame_inputs(21, picture, overlay, NO, YES);
    assert(!in.previous);
    id<MTLTexture> alias = [picture newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm_sRGB];
    assert(alias && alias != picture);
    in = fg_take_frame_inputs(21, picture, alias, NO, NO);
    assert(in.mode == FG_SCENE_COMPOSITED && in.overlay == alias && !in.separate_overlay && !in.depth && !in.motion);

    id<MTLTexture> hdr = texture(MTLPixelFormatRGB10A2Unorm, 192, 108, MTLTextureUsageShaderRead);
    id<MTLTexture> scene = texture(MTLPixelFormatRG11B10Float, 192, 108, MTLTextureUsageShaderRead);
    id<MTLTexture> hud = texture(MTLPixelFormatRGBA8Unorm, 192, 108, MTLTextureUsageShaderRead);
    fg_curr_color = texture(hdr.pixelFormat, hdr.width, hdr.height, MTLTextureUsageShaderRead);
    fg_scene_cover = texture(MTLPixelFormatR8Unorm, hdr.width, hdr.height, MTLTextureUsageShaderRead);
    fg_scene_next(hdr, YES);
    assert(fg_scene_on() && !fg_scene_pso);
    u64 end[] = {COMMAND(K_END_PASS, 1)};
    u64 draw[] = {COMMAND(K_DRAW, 6), MTLPrimitiveTypeTriangle, 0, 6, 1, 0, COMMAND(K_END_PASS, 1)};
    u64 indirect[] = {COMMAND(K_INDIRECT, 2), 0, COMMAND(K_END_PASS, 1)};
    u64 pass[52] = {HANDLE(scene)};
    assert(!fg_scene_pass(pass, end, 0, 1) && fg_scene_target == scene);
    pass[0] = HANDLE(hud); pass[2] = 1; pass[4] = 0x3f800000ull << 32;
    assert(!fg_scene_pass(pass, end, 0, 1) && !fg_scene_layer);
    pass[4] = 0;
    assert(!fg_scene_pass(pass, end, 0, 1) && fg_scene_layer == hud);
    pass[0] = HANDLE(scene); pass[2] = 0;
    assert(!fg_scene_before_blend(pass, indirect, 0, 3));
    pass[40] = HANDLE(fg_depth_r32f);
    assert(!fg_scene_before_blend(pass, draw, 0, 7));
    pass[40] = 0;
    assert(fg_scene_before_blend(pass, draw, 0, 7) && fg_scene_pass(pass, draw, 0, 7));
    assert(fg_scene_pso && !fg_scene_failed);
    fg_scene_taken = YES;
    pass[0] = HANDLE(hdr);
    assert(!fg_scene_pass(pass, end, 0, 1) && fg_scene_shown);
    in = fg_take_frame_inputs(23, hdr, overlay, YES, YES);
    assert(in.mode == FG_SCENE_PQ_COVERAGE && in.color == fg_curr_color && in.coverage == fg_scene_cover);
    assert(in.overlay == overlay && !fg_composite_target && !fg_scene_shown);
    assert(fg_take_frame_inputs(24, hdr, nil, YES, YES).mode == FG_SCENE_COMPOSITED);
    fg_composite_target = hdr;
    assert(fg_take_frame_inputs(25, picture, nil, NO, YES).mode == FG_SCENE_COMPOSITED);
    fg_composite_target = hdr;
    assert(fg_take_frame_inputs(26, hdr, nil, YES, YES).mode == FG_SCENE_BEFORE_UI_DRAW);
    fg_input_discard();
    assert(!atomic_load(&fg_prev_ready) && !fg_input_history.valid);

    fg_snap_redstone = YES;
    rs_depth[0] = fg_depth_r32f;
    rs_motion = fg_motion_snap;
    rs_depth_no[0] = 1;
    fg_prev_color = picture;
    atomic_store(&fg_prev_ready, 1);
    in = fg_take_frame_inputs(27, picture, overlay, NO, YES);
    fg_input_advance(&in, in.mode);
    rs_turn = 1;
    rs_depth[1] = texture(MTLPixelFormatR32Float, 96, 54, MTLTextureUsageShaderRead);
    rs_depth_no[1] = 2;
    in = fg_take_frame_inputs(28, picture, overlay, NO, YES);
    assert(in.depth == rs_depth[1] && in.previous_depth == rs_depth[0] && in.previous_frame == 27);
    rs_depth_no[0] = 3;
    assert(!fg_take_frame_inputs(28, picture, overlay, NO, YES).previous_depth);
    fg_snap_redstone = NO;
}

int main(void)
{
    @autoreleasepool {
        device = MTLCreateSystemDefaultDevice();
        if (!device) { puts("fg-scene-latch: skipped (no Metal device)"); return 0; }
        test_selection();
        puts("fg-scene-latch: PASS (scene selection, HDR pass recognition and temporal history)");
    }
}
