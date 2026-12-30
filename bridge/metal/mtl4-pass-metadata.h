// First Metal 4 pass only. The Apple 10 experiment shares the existing scan
// for merge boundaries, split precursors, occlusion queries and tile counts.
struct m4_pass_metadata {
    u64 after, next_indirect;
    struct tile_apple10_work tile_work;
    struct tile_draw_counts table_draws;
    struct tt_pass_work tune_work;
    int ended, malformed, barrier, queries;
};

static inline struct m4_pass_metadata m4_collect_pass_metadata(
    const u64 *w, u64 from, u64 words, u64 indirect_seen, int extra, int table_tiles, int apple10_tiles, int tune_tiles)
{
    struct m4_pass_metadata facts = {.after = words, .next_indirect = indirect_seen};
    for (u64 i = from; i < words;) {
        u64 k = w[i] & 0xffff, len = (w[i] >> 16) & 0xffff;
        if (!len || len > words - i) { facts.malformed = 1; break; }
        if (k == K_END_PASS || k == K_PASS) {
            facts.after = k == K_END_PASS ? i + len : i;
            facts.ended = 1;
            break;
        }
        if (k == K_INDIRECT && len == 17) facts.next_indirect++;
        if (extra) {
            facts.barrier |= k == K_BARRIER;
            facts.queries |= k == K_QUERY_BEGIN || k == K_QUERY_END;
            if (table_tiles) tile_count_draw(&facts.table_draws, k, len, w + i);
        }
        if (apple10_tiles) tile_apple10_count(&facts.tile_work, k, len, w + i);
        if (tune_tiles) tt_collect_command(&facts.tune_work, k, len, w + i);
        i += len;
    }
    return facts;
}

// Only the six exact table fields are cached. Submit_lock serializes access.
static uint32_t m4_cached_tile_side(const u64 *o, struct tile_draw_counts counts)
{
    struct tile_table_key key = tile_table_key(o, tile_kind_from_draws(o, counts, 0));
    if (!key.width || !key.height || key.width > UINT16_MAX || key.height > UINT16_MAX) return 0;
    const u64 packed = key.width | key.height << 16 | (u64)key.colors << 32 | (u64)key.depth << 36
        | (u64)key.draws << 37 | (u64)key.instances << 41;
    static struct { u64 key; uint32_t side; } cache[256];
    const unsigned slot = (unsigned)((packed * 0x9E3779B97F4A7C15ull) >> 56);
    if (cache[slot].key != packed) {
        cache[slot].key = packed;
        cache[slot].side = tile_table_side(key);
    }
    return cache[slot].side;
}

static int m4_tile_scan_on(int family)
{
    if (family != 1010) return 0;
    static int on;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const char *s = getenv("HAYT_METAL_TILE_SCAN");
        on = s && !strcmp(s, "1");
        if (on) fprintf(stderr, "hayt_metal: Apple 10 combined render pass metadata scan\n");
    });
    return on;
}
