// Opt-in Metal 4 tile selection for Apple 10, measured on one M5 Pro.
// The existing table remains the comparison baseline and the fallback.
enum tile_apple10_mode {
    TILE_APPLE10_OFF, TILE_APPLE10_INSPECT, TILE_APPLE10_AB, TILE_APPLE10_16, TILE_APPLE10_32X16,
};

static enum tile_apple10_mode tile_apple10_mode(int family)
{
    if (family != 1010) return TILE_APPLE10_OFF;
    static enum tile_apple10_mode mode;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const char *s = getenv("HAYT_METAL_TILE_APPLE10");
        if (s && !strcmp(s, "inspect")) mode = TILE_APPLE10_INSPECT;
        else if (s && !strcmp(s, "ab")) mode = TILE_APPLE10_AB;
        else if (s && !strcmp(s, "16x16")) mode = TILE_APPLE10_16;
        else if (s && !strcmp(s, "32x16")) mode = TILE_APPLE10_32X16;
        if (mode) fprintf(stderr, "hayt_metal: Apple 10 tile study %s (A/B columns: baseline, 16x16, 32x16)\n", s);
    });
    return mode;
}

static int tile_apple10_shape(const u64 *o)
{
    // This envelope spans 35–40 forced 32x32 tiles. At the next tile
    // column, 16x16 lost its synthetic advantage, so leave it to stock.
    if (o[48] < 216 || o[48] > 256 || o[49] < 136 || o[49] > 160
        || o[40] || o[44] || o[50] > 1 || o[51] > 1) return 0;
    return o[0] && o[5] && o[10] && !(o[15] || o[20] || o[25] || o[30] || o[35]);
}

struct tile_apple10_work {
    unsigned draws, instances;
    int unsupported;
};

static void tile_apple10_count(struct tile_apple10_work *work, u64 k, u64 len, const u64 *cmd)
{
    if (work->unsupported) return;
    if (k == K_DRAW || k == K_DRAW_INDEXED) {
        if (len != (k == K_DRAW ? 6u : 9u)) {
            work->unsupported = 1;
            return;
        }
        u64 primitive = cmd[1];
        u64 elements = cmd[k == K_DRAW ? 3 : 2];
        u64 instances = cmd[k == K_DRAW ? 4 : 6];
        if ((primitive != MTLPrimitiveTypeTriangle && primitive != MTLPrimitiveTypeTriangleStrip)
            || elements < 3 || elements > 24 || !instances || instances > 16384 - work->instances
            || work->draws == 32) {
            work->unsupported = 1;
            return;
        }
        work->draws++;
        work->instances += (unsigned)instances;
    } else if (k == K_DRAW_MESH || k == K_DRAW_GEOMETRY || k == K_INDIRECT
        || k == K_EXPAND_RECTS_INDIRECT || k == K_CLEAR_RECT || k == K_BARRIER) {
        work->unsupported = 1;
    }
}

static int tile_apple10_attachments(MTL4RenderPassDescriptor *pass, const u64 *o,
                                   struct tile_apple10_work work, int inspect,
                                   int eligible_work) API_AVAILABLE(macos(26.0))
{
    MTLPixelFormat format[3];
    NSUInteger samples[3];
    MTLLoadAction load[3];
    MTLStoreAction store[3];
    int compatible = 1;
    for (unsigned i = 0; i < 3; i++) {
        __unsafe_unretained MTLRenderPassColorAttachmentDescriptor *c = pass.colorAttachments[i];
        __unsafe_unretained id<MTLTexture> texture = c.texture;
        format[i] = texture.pixelFormat;
        samples[i] = texture.sampleCount;
        load[i] = c.loadAction;
        store[i] = c.storeAction;
        // Use the native attachment view and effective actions after store elision.
        compatible &= texture.textureType == MTLTextureType2D && samples[i] == 1
            && (format[i] == MTLPixelFormatRGBA8Unorm || format[i] == MTLPixelFormatRGBA16Float
                || format[i] == MTLPixelFormatRGBA32Float)
            && format[i] == format[0] && (load[i] == MTLLoadActionLoad || load[i] == MTLLoadActionClear)
            && (store[i] == MTLStoreActionStore || store[i] == MTLStoreActionDontCare);
    }
    if (inspect) {
        // Under submit_lock. Log a bounded sample even if the attachments do not qualify.
        static unsigned seen;
        unsigned n = seen++;
        if (n < 2048 && !(n & 63)) {
            fprintf(stderr, "hayt_metal: Apple 10 tile candidate %llux%llu draws=%u instances=%u formats=%lu/%lu/%lu "
                "samples=%lu/%lu/%lu load=%lu/%lu/%lu store=%lu/%lu/%lu work_ok=%d attachments_ok=%d\n",
                (unsigned long long)o[48], (unsigned long long)o[49], work.draws, work.instances,
                (unsigned long)format[0], (unsigned long)format[1], (unsigned long)format[2],
                (unsigned long)samples[0], (unsigned long)samples[1], (unsigned long)samples[2],
                (unsigned long)load[0], (unsigned long)load[1], (unsigned long)load[2],
                (unsigned long)store[0], (unsigned long)store[1], (unsigned long)store[2], eligible_work, compatible);
        }
    }
    return compatible;
}
