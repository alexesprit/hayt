#ifndef HAYT_TILE_TUNE_METAL_H
#define HAYT_TILE_TUNE_METAL_H
#include "tile-tune.h"

static inline unsigned tt_observed_size(NSUInteger width, NSUInteger height)
{
    if (width == 16 && height == 16) return TT_16X16;
    if (width == 32 && height == 16) return TT_32X16;
    if (width == 32 && height == 32) return TT_32X32;
    return TT_DRIVER;
}

static inline unsigned tt_color_bytes(MTLPixelFormat f)
{
    switch (f) {
    case MTLPixelFormatR8Unorm: case MTLPixelFormatRG8Unorm:
    case MTLPixelFormatR16Float: case MTLPixelFormatR32Float: case MTLPixelFormatRG16Float:
    case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatRGBA8Unorm_sRGB:
    case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatBGRA8Unorm_sRGB:
    case MTLPixelFormatRGB10A2Unorm: case MTLPixelFormatRG11B10Float:
    case MTLPixelFormatBGR10A2Unorm:
        return 4; // Use at least four bytes for an occupied color slot.
    case MTLPixelFormatRG32Float: case MTLPixelFormatRGBA16Float: return 8;
    case MTLPixelFormatRGBA32Float: return 16;
    default: return 0;
    }
}

static inline int tt_attachment(MTLRenderPassAttachmentDescriptor *a, struct tt_key *key, unsigned i)
{
    __unsafe_unretained id<MTLTexture> t = a.texture;
    if (!t) return 0;
    if (t.textureType != MTLTextureType2D || t.sampleCount != 1 || t.storageMode == MTLStorageModeMemoryless
        || a.resolveTexture || a.loadAction > MTLLoadActionClear || a.storeAction > MTLStoreActionStore) return -1;
    MTLPixelFormat f = t.pixelFormat;
    unsigned bytes = 0;
    if (i < 8) bytes = tt_color_bytes(f);
    else if (i == 8) {
        if (f == MTLPixelFormatDepth16Unorm || f == MTLPixelFormatDepth32Float) bytes = 4;
        else if (f == MTLPixelFormatDepth32Float_Stencil8) bytes = 8;
    } else {
        if (f == MTLPixelFormatStencil8 || f == MTLPixelFormatDepth32Float_Stencil8) bytes = 4;
    }
    if (!bytes) return -1;
    key->formats[i] = (uint16_t)f;
    key->actions |= ((uint32_t)a.loadAction | (a.storeAction == MTLStoreActionStore ? 4u : 0)) << (3u * i);
    return (int)bytes;
}

static inline int tt_pass_attachments(MTL4RenderPassDescriptor *p, unsigned colors, unsigned ds,
                                       struct tt_key *key) API_AVAILABLE(macos(26.0))
{
    if (!p.renderTargetWidth || p.renderTargetWidth > 16384 || !p.renderTargetHeight || p.renderTargetHeight > 16384
        || p.renderTargetArrayLength > 1 || p.defaultRasterSampleCount > 1 || p.rasterizationRateMap
        || p.imageblockSampleLength || p.threadgroupMemoryLength || !(colors || ds)) return 0;
    unsigned bytes = 0;
    for (unsigned i = 0; i < 10; i++) {
        if (i < 8 ? !(colors & (1u << i)) : !(ds & (1u << (i - 8)))) continue;
        __unsafe_unretained MTLRenderPassAttachmentDescriptor *a =
            i < 8 ? p.colorAttachments[i] : i == 8 ? p.depthAttachment : p.stencilAttachment;
        int b = tt_attachment(a, key, i);
        if (b <= 0) return 0;
        bytes += (unsigned)b;
    }
    // These initial arms all fit the documented sizes at 1x. The byte cap is a
    // conservative admission rule, not a claim about physical Apple tile memory.
    if (bytes > 48) return 0;
    key->width = (uint32_t)p.renderTargetWidth;
    key->height = (uint32_t)p.renderTargetHeight;
    key->samples = 1;
    key->arms = (1u << TT_ARMS) - 1;
    return 1;
}
#endif
