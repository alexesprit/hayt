// Offline inspection, migration and reset. Never opens the game or a command queue.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "../../../bridge/metal/tile-tune-policy.h"

int main(int argc, const char **argv)
{
    @autoreleasepool {
        if (argc != 4 || (strcmp(argv[1], "inspect") && strcmp(argv[1], "migrate") && strcmp(argv[1], "reset"))) {
            fprintf(stderr, "usage: tile-policy inspect|migrate|reset ABSOLUTE_STORE ABSOLUTE_METAL_ARCHIVE_LEAF\n");
            return 2;
        }
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        if (![gpu supportsFamily:MTLGPUFamilyApple10] || [gpu supportsFamily:(MTLGPUFamily)1011]
            || ![gpu supportsFamily:MTLGPUFamilyMetal4]) {
            fprintf(stderr, "tile-policy: this tool requires an Apple 10 Metal 4 GPU\n");
            return 1;
        }
        NSString *archive = [NSString stringWithUTF8String:argv[3]];
        NSString *directory = tt_policy_directory([NSString stringWithUTF8String:argv[2]], archive);
        if (!directory || ![archive.lastPathComponent hasPrefix:@"metal-cache-"]) {
            fprintf(stderr, "tile-policy: invalid store or archive leaf\n");
            return 2;
        }
        BOOL inspect = !strcmp(argv[1], "inspect"), reset = !strcmp(argv[1], "reset");
        int writer = inspect ? -1 : tt_policy_lock(directory);
        if (!inspect && writer < 0) {
            fprintf(stderr, "tile-policy: writer unavailable at %s\n", directory.fileSystemRepresentation);
            return 1;
        }
        NSString *legacy = tt_legacy_compatibility(archive, gpu);
        if (reset && !tt_policy_reset(directory, legacy)) {
            close(writer);
            fprintf(stderr, "tile-policy: reset could not publish an empty policy\n");
            return 1;
        }
        struct tt_policy_result r = tt_policy_load(directory, archive, legacy, NULL, !inspect && !reset);
        if (writer >= 0) close(writer);
        printf("status=%s source=%s valid_rows=%u rejected_rows=%u migration_failed=%d\npolicy=%s\n",
            tt_policy_status_name(r.status), r.status == TT_POLICY_MISSING ? "none" : r.from_legacy ? "archive" : "store",
            r.rows, r.rejected, r.import_failed,
            [directory stringByAppendingPathComponent:TT_POLICY_FILE].fileSystemRepresentation);
        return r.status == TT_POLICY_UNREADABLE || r.status == TT_POLICY_INCOMPATIBLE || r.import_failed
            || (!inspect && r.status == TT_POLICY_MISSING);
    }
}
