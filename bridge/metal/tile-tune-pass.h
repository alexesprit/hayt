#include "tile-tune-metal.h"

struct tt_pass_work {
    u64 signature, pipeline, depth_state, elements, indirect;
    unsigned changes, draw_flags;
    int unsupported;
};

static inline void tt_collect_command(struct tt_pass_work *f, u64 k, u64 len, const u64 *w)
{
    if (f->unsupported) return;
    switch (k) {
    case K_RENDER_PIPELINE: {
        if (len != 3 || !w[1]) { f->unsupported = 1; break; }
        if (w[1] == f->pipeline && w[2] == f->depth_state) break;
        if (++f->changes > 8) { f->unsupported = 1; break; }
        NSNumber *pipeline = objc_getAssociatedObject(OBJ(w[1]), &tt_pipeline_tag);
        NSNumber *depth = w[2] ? objc_getAssociatedObject(OBJ(w[2]), &tt_depth_tag) : nil;
        if (!pipeline || (w[2] && !depth)) { f->unsupported = 1; break; }
        f->signature = tt_mix(tt_mix(f->signature, pipeline.unsignedLongLongValue), depth.unsignedLongLongValue);
        f->pipeline = w[1];
        f->depth_state = w[2];
        break;
    }
    case K_DRAW:
    case K_DRAW_INDEXED: {
        if (!f->pipeline || len != (k == K_DRAW ? 6u : 9u)) { f->unsupported = 1; break; }
        u64 elements = w[k == K_DRAW ? 3 : 2], instances = w[k == K_DRAW ? 4 : 6];
        if (elements > UINT32_MAX || instances > UINT32_MAX || w[1] > MTLPrimitiveTypeTriangleStrip) {
            f->unsupported = 1;
            break;
        }
        u64 submitted = elements * instances;
        f->draw_flags |= 1u << ((k == K_DRAW ? 0u : 5u) + (unsigned)w[1]);
        f->elements += submitted > UINT64_MAX - f->elements ? UINT64_MAX - f->elements : submitted;
        break;
    }
    case K_INDIRECT:
        // The bound is available before encoding. The count-buffer value is not.
        if (!f->pipeline || len != 17 || w[1] == 2 || w[1] > 3 || !w[5] || w[5] > UINT32_MAX) {
            f->unsupported = 1;
            break;
        }
        f->indirect += w[5] > UINT64_MAX - f->indirect ? UINT64_MAX - f->indirect : w[5];
        f->draw_flags |= (1u << (10u + (unsigned)w[1])) | (w[6] ? 1u << 14 : 0);
        break;
    case K_DRAW_MESH:
    case K_DRAW_GEOMETRY:
        // Keep the initial mesh coverage to indirect draw records with a known bound.
        f->unsupported = 1;
        break;
    case K_RASTER:
        if (len != 8) { f->unsupported = 1; break; }
        f->signature = tt_mix(f->signature, tt_hash(w + 1, 7 * sizeof(*w)));
        break;
    case K_VIEWPORTS:
    case K_SCISSORS:
        if (len < 2 || w[1] != 1) f->unsupported = 1;
        break;
    case K_BLEND_COLOR:
    case K_STENCIL_REF:
    case K_ARGS:
    case K_VERTEX_BUFFERS:
        break;
    default:
        f->unsupported = 1;
        break;
    }
}
