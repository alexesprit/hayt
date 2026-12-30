#pragma once

enum fg_scene_mode {
    FG_SCENE_COMPOSITED,
    FG_SCENE_PRESENT_PLANE,
    FG_SCENE_BEFORE_UI_DRAW,
    FG_SCENE_PQ_COVERAGE,
};

// A view of the snapshots in the current submit_lock interval. Texture references
// keep the objects alive. Their contents are protected by the existing render/FG
// queue handoffs. A consumer outside those handoffs needs its own GPU snapshot.
struct fg_frame_inputs {
    id<MTLTexture> picture, color, previous, overlay, coverage, depth, previous_depth, motion;
    u64 frame, previous_frame, depth_serial;
    float jitter_x, jitter_y, motion_x, motion_y, near_z, far_z, fov, dt;
    enum fg_scene_mode mode;
    BOOL pq, reset, from_pass, linear_depth, reverse_z, jitter_known, dejittered, separate_overlay;
};

static struct {
    u64 frame, depth_serial;
    NSUInteger width, height;
    MTLPixelFormat motion_format;
    enum fg_scene_mode mode;
    BOOL valid, pq, from_pass, linear_depth, reverse_z, dejittered;
} fg_input_history;

static BOOL fg_inputs_requested(void)
{
    return (mfx_fg_enabled && mfx_fg_ok) || mfx_redstone_enabled;
}

// A view must cover the same level and slice, as well as naming the same allocation.
static BOOL fg_same_picture(id<MTLTexture> a, id<MTLTexture> b)
{
    return a && b && (a == b || (a.width == b.width && a.height == b.height && a.pixelFormat == b.pixelFormat
        && a.parentRelativeLevel == b.parentRelativeLevel && a.parentRelativeSlice == b.parentRelativeSlice
        && (a.parentTexture ?: a) == (b.parentTexture ?: b)));
}

static void fg_scene_next(id<MTLTexture> src, BOOL pq)
{
    fg_scene_target = nil;
    fg_scene_layer = nil;
    fg_scene_taken = fg_scene_shown = fg_scene_ambiguous_layer = NO;
    fg_scene_out.w = src.width;
    fg_scene_out.h = src.height;
    fg_scene_out.format = src.pixelFormat;
    fg_scene_out.pq = pq && (src.pixelFormat == MTLPixelFormatRGB10A2Unorm || src.pixelFormat == MTLPixelFormatBGR10A2Unorm);
}

static struct fg_frame_inputs fg_take_frame_inputs(
    u64 frame, id<MTLTexture> picture, id<MTLTexture> overlay, BOOL pq, BOOL have_snapshot)
{
    struct fg_frame_inputs in = { .frame = frame, .picture = picture, .color = picture, .pq = pq, .overlay = overlay };
    // Keep the overlay for presentation. A distinct backing texture is required to trust the picture as a separate scene.
    in.separate_overlay = picture && overlay && !fg_pass_tex_aliases(picture, overlay);
    BOOL split = picture && fg_curr_color && fg_same_picture(fg_composite_target, picture)
        && fg_curr_color.width == picture.width && fg_curr_color.height == picture.height
        && fg_curr_color.pixelFormat == picture.pixelFormat
        && (!fg_scene_shown || (pq && fg_scene_cover));
    if (split) {
        in.color = fg_curr_color;
        in.coverage = fg_scene_shown ? fg_scene_cover : nil;
        in.mode = in.coverage ? FG_SCENE_PQ_COVERAGE : FG_SCENE_BEFORE_UI_DRAW;
    } else if (in.separate_overlay) {
        in.mode = FG_SCENE_PRESENT_PLANE;
    }

    if (have_snapshot && picture) {
        in.linear_depth = fg_snap_redstone;
        in.depth = in.linear_depth ? rs_depth[rs_turn] : fg_depth_r32f;
        in.motion = in.linear_depth ? rs_motion : fg_motion_snap;
        in.depth_serial = in.linear_depth ? rs_depth_no[rs_turn] : 0;
        in.from_pass = fg_snap_from_pass;
        in.reset = fg_snap_reset;
        in.reverse_z = fg_snap_depth_rev;
        in.motion_x = in.linear_depth ? 1.0f : (fg_mv_scale_custom ? fg_mv_sx : fg_snap_mv_sx);
        in.motion_y = in.linear_depth ? 1.0f : (fg_mv_scale_custom ? fg_mv_sy : fg_snap_mv_sy);
        in.near_z = fg_snap_near;
        in.far_z = fg_snap_far;
        in.fov = fg_snap_fov;
        in.dt = fg_snap_dt;
        in.jitter_known = fg_snap_jitter_known;
        in.dejittered = fg_snap_dejittered;
        if (in.jitter_known) {
            in.jitter_x = fg_snap_jitter_x;
            in.jitter_y = fg_snap_jitter_y;
        }
    }
    if (fg_input_history.valid && frame > fg_input_history.frame && frame - fg_input_history.frame == 1
        && atomic_load_explicit(&fg_prev_ready, memory_order_acquire)
        && fg_input_history.pq == pq && fg_input_history.width == in.depth.width
        && fg_input_history.height == in.depth.height && fg_input_history.from_pass == in.from_pass
        && fg_input_history.linear_depth == in.linear_depth && fg_input_history.dejittered == in.dejittered
        && fg_input_history.reverse_z == in.reverse_z && fg_input_history.motion_format == in.motion.pixelFormat
        && fg_prev_color.width == picture.width && fg_prev_color.height == picture.height
        && fg_prev_color.pixelFormat == picture.pixelFormat && in.depth && in.motion) {
        in.previous = fg_prev_color;
        in.previous_frame = fg_input_history.frame;
        if (in.linear_depth && fg_input_history.depth_serial == rs_depth_no[!rs_turn])
            in.previous_depth = rs_depth[!rs_turn];
    }
    fg_composite_target = nil;
    fg_scene_next(picture, pq);
    fg_snap_w = fg_snap_h = 0;
    return in;
}

static enum fg_scene_mode fg_input_scene_mode(const struct fg_frame_inputs *in, BOOL use_capture)
{
    if (use_capture || in->mode == FG_SCENE_PRESENT_PLANE) return in->mode;
    return FG_SCENE_COMPOSITED;
}

static id<MTLTexture> fg_input_previous(const struct fg_frame_inputs *in, enum fg_scene_mode mode)
{
    return mode == fg_input_history.mode ? in->previous : nil;
}

static id<MTLTexture> fg_input_color(const struct fg_frame_inputs *in, enum fg_scene_mode mode)
{
    return mode == FG_SCENE_BEFORE_UI_DRAW || mode == FG_SCENE_PQ_COVERAGE ? in->color : in->picture;
}

static void fg_input_advance(const struct fg_frame_inputs *in, enum fg_scene_mode mode)
{
    fg_input_history.frame = in->frame;
    fg_input_history.width = in->depth.width;
    fg_input_history.height = in->depth.height;
    fg_input_history.depth_serial = in->depth_serial;
    fg_input_history.motion_format = in->motion.pixelFormat;
    fg_input_history.mode = mode;
    fg_input_history.valid = in->depth && in->motion;
    fg_input_history.pq = in->pq;
    fg_input_history.from_pass = in->from_pass;
    fg_input_history.linear_depth = in->linear_depth;
    fg_input_history.reverse_z = in->reverse_z;
    fg_input_history.dejittered = in->dejittered;
}

static void fg_input_rotate(const struct fg_frame_inputs *in, enum fg_scene_mode mode)
{
    id<MTLTexture> old_color = fg_prev_color;
    u64 old_w = fg_prev_w, old_h = fg_prev_h, old_fmt = fg_prev_fmt, old_usage = fg_prev_usage;
    fg_prev_color = fg_curr_color;
    fg_prev_w = fg_curr_w;
    fg_prev_h = fg_curr_h;
    fg_prev_fmt = fg_curr_fmt;
    fg_prev_usage = fg_curr_usage;
    fg_curr_color = old_color;
    fg_curr_w = old_w;
    fg_curr_h = old_h;
    fg_curr_fmt = old_fmt;
    fg_curr_usage = old_usage;
    fg_input_advance(in, mode);
}

static void fg_input_discard(void)
{
    fg_input_history.valid = NO;
    fg_composite_target = nil;
    fg_scene_next(nil, NO);
    atomic_store_explicit(&fg_snap_valid, 0, memory_order_release);
    atomic_store_explicit(&fg_prev_ready, 0, memory_order_release);
    fg_pass_reset_frame();
    fg_need_reset = 1;
}
