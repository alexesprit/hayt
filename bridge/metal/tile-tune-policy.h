// Persistent research policy. One bounded policy and one import backup per Metal archive namespace.
#ifndef HAYT_TILE_TUNE_POLICY_H
#define HAYT_TILE_TUNE_POLICY_H
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include "tile-tune-store.h"

#define TT_POLICY_FILE @"policy.json"
#define TT_IMPORT_BACKUP @"migration.backup.json"
#define TT_LEGACY_COMPACT @"render-tile-tuning-compact.json"
#define TT_LEGACY_POLICY @"render-tile-tuning.json"

// Bump the classifier epoch when keys change meaning and the policy epoch when
// saved measurements cease to be comparable. Only epoch 1 can import unversioned headers.
enum { TT_CLASSIFIER_EPOCH = 1, TT_POLICY_EPOCH = 1 };

enum tt_policy_status {
    TT_POLICY_MISSING, TT_POLICY_UNREADABLE, TT_POLICY_INCOMPATIBLE,
    TT_POLICY_EMPTY, TT_POLICY_LOADED, TT_POLICY_MIGRATED
};
struct tt_policy_result {
    enum tt_policy_status status;
    unsigned rows, rejected;
    int from_legacy, import_failed;
};

static inline const char *tt_policy_status_name(enum tt_policy_status status)
{
    static const char *names[] = {"missing", "unreadable", "incompatible", "empty", "loaded", "migrated"};
    return names[status];
}

static inline NSString *tt_legacy_compatibility(NSString *archive, id<MTLDevice> gpu)
{
    char model[128] = {0};
    size_t n = sizeof(model);
    if (sysctlbyname("hw.model", model, &n, NULL, 0)) model[0] = 0;
    return [NSString stringWithFormat:@"bridge Apple 10 | %@ | %s | %@ | %@",
        gpu.name, model, NSProcessInfo.processInfo.operatingSystemVersionString, archive.lastPathComponent];
}

static inline NSString *tt_policy_compatibility(NSString *legacy)
{
    return [legacy stringByAppendingFormat:@" | classifier=%u | policy=%u", TT_CLASSIFIER_EPOCH, TT_POLICY_EPOCH];
}

// Resolve existing ancestors even when a cleanup has removed the archive directory.
static inline NSString *tt_policy_canonical(NSString *path)
{
    if (!path.isAbsolutePath || [path.pathComponents containsObject:@".."]) return nil;
    NSMutableArray *tail = [NSMutableArray new];
    path = path.stringByStandardizingPath;
    struct stat st;
    while (lstat(path.fileSystemRepresentation, &st)) {
        if (errno != ENOENT || [path isEqualToString:@"/"]) return nil;
        [tail addObject:path.lastPathComponent];
        path = path.stringByDeletingLastPathComponent;
    }
    char *resolved = realpath(path.fileSystemRepresentation, NULL);
    if (!resolved) return nil;
    path = [[NSFileManager defaultManager] stringWithFileSystemRepresentation:resolved length:strlen(resolved)];
    free(resolved);
    for (NSString *part in tail.reverseObjectEnumerator) path = [path stringByAppendingPathComponent:part];
    return path;
}

static inline BOOL tt_policy_contains(NSString *parent, NSString *path)
{
    if ([parent isEqualToString:@"/"]) return path.isAbsolutePath;
    return [parent caseInsensitiveCompare:path] == NSOrderedSame
        || (path.length > parent.length && [path rangeOfString:[parent stringByAppendingString:@"/"]
            options:NSAnchoredSearch | NSCaseInsensitiveSearch].location == 0);
}

static inline NSString *tt_policy_managed_cache_tree(NSString *base)
{
    if (![base hasSuffix:@"/shared/metal/hayt/cache"]) return nil;
    NSString *cache = base;
    for (unsigned i = 0; i < 4; i++) cache = cache.stringByDeletingLastPathComponent;
    if ([cache.stringByDeletingLastPathComponent.lastPathComponent isEqualToString:@"experiments"])
        cache = cache.stringByDeletingLastPathComponent.stringByDeletingLastPathComponent;
    return [cache.lastPathComponent isEqualToString:@"cache"] ? cache : nil;
}

static inline NSString *tt_policy_default_store(NSString *archive)
{
    NSString *cache = tt_policy_managed_cache_tree(tt_policy_canonical(archive.stringByDeletingLastPathComponent));
    if (cache) return [cache.stringByDeletingLastPathComponent stringByAppendingPathComponent:@"tile-tuning"];
    return [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/Hayt/TileTuning"];
}

static inline NSString *tt_policy_directory(NSString *store, NSString *archive)
{
    store = tt_policy_canonical(store);
    // The namespace is the archive base. The leaf remains part of compatibility.
    NSString *base = tt_policy_canonical(archive.stringByDeletingLastPathComponent);
    if (!store || !base || tt_policy_contains(base, store) || tt_policy_contains(store, base)) return nil;
    for (NSString *p = store; p.length > 1; p = p.stringByDeletingLastPathComponent) {
        struct stat marker;
        if (lstat([p stringByAppendingPathComponent:@".hayt-root"].fileSystemRepresentation, &marker) == 0) return nil;
    }
    // hayt-local's shared and experiment archive roots both live below this cache tree.
    NSString *cache = tt_policy_managed_cache_tree(base);
    if (cache && tt_policy_contains(cache, store)) return nil;
    NSData *name = [base dataUsingEncoding:NSUTF8StringEncoding];
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(name.bytes, (CC_LONG)name.length, digest);
    NSMutableString *id_string = [NSMutableString stringWithCapacity:sizeof(digest) * 2];
    for (unsigned i = 0; i < sizeof(digest); i++) [id_string appendFormat:@"%02x", digest[i]];
    NSString *directory = [store stringByAppendingPathComponent:id_string];
    struct stat st;
    if (lstat(directory.fileSystemRepresentation, &st) == 0 && !S_ISDIR(st.st_mode)) return nil;
    return directory;
}

static inline NSData *tt_policy_read_bytes(NSString *path, enum tt_policy_status *status)
{
    int fd = open(path.fileSystemRepresentation, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        *status = errno == ENOENT ? TT_POLICY_MISSING : TT_POLICY_UNREADABLE;
        return nil;
    }
    *status = TT_POLICY_UNREADABLE;
    struct stat st;
    NSData *bytes = nil;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= TT_MAX_FILE) {
        NSMutableData *data = [NSMutableData dataWithLength:(NSUInteger)st.st_size];
        size_t done = 0;
        while (done < data.length) {
            ssize_t n = read(fd, (char *)data.mutableBytes + done, data.length - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            done += (size_t)n;
        }
        if (done == data.length) bytes = data;
    }
    close(fd);
    return bytes;
}

static inline int tt_policy_lock(NSString *directory)
{
    NSDictionary *attributes = @{NSFilePosixPermissions: @0700};
    if (![[NSFileManager defaultManager] createDirectoryAtPath:directory withIntermediateDirectories:YES
        attributes:attributes error:nil]) return -1;
    NSString *path = [directory stringByAppendingPathComponent:@"writer.lock"];
    int fd = open(path.fileSystemRepresentation, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (fd >= 0) {
        struct stat st;
        if (!fstat(fd, &st) && S_ISREG(st.st_mode) && !flock(fd, LOCK_EX | LOCK_NB)) return fd;
        close(fd);
    }
    return -1;
}

// Writer lock held. A killed writer leaves at most one staging file for its successor.
static inline BOOL tt_policy_publish(NSString *path, NSData *bytes, BOOL exclusive)
{
    if (!bytes.length || bytes.length > TT_MAX_FILE) return NO;
    NSString *parent = path.stringByDeletingLastPathComponent;
    NSString *tmp = [parent stringByAppendingPathComponent:@".publish"];
    const char *stage = tmp.fileSystemRepresentation;
    if (unlink(stage) && errno != ENOENT) return NO;
    int fd = open(stage, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return NO;
    size_t done = 0;
    while (done < bytes.length) {
        ssize_t n = write(fd, (const char *)bytes.bytes + done, bytes.length - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
    BOOL written = done == bytes.length && !fsync(fd);
    if (close(fd)) written = NO;
    if (written && !renamex_np(stage, path.fileSystemRepresentation, exclusive ? RENAME_EXCL : 0)) {
        int dirfd = open(parent.fileSystemRepresentation, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dirfd >= 0) { (void)fsync(dirfd); close(dirfd); }
        return YES;
    }
    unlink(stage);
    return NO;
}

static inline struct tt_policy_result tt_policy_load(NSString *directory, NSString *archive,
    NSString *legacy_compatibility, struct tt_db *db, BOOL writable)
{
    struct tt_policy_result result = {.status = TT_POLICY_UNREADABLE};
    if (!directory) return result;
    NSString *path = [directory stringByAppendingPathComponent:TT_POLICY_FILE];
    NSString *compatibility = tt_policy_compatibility(legacy_compatibility);
    NSData *bytes = tt_policy_read_bytes(path, &result.status);
    if (result.status == TT_POLICY_MISSING && TT_CLASSIFIER_EPOCH == 1 && TT_POLICY_EPOCH == 1) {
        result.from_legacy = 1;
        bytes = tt_policy_read_bytes([archive stringByAppendingPathComponent:TT_LEGACY_COMPACT], &result.status);
        if (result.status == TT_POLICY_MISSING)
            bytes = tt_policy_read_bytes([archive stringByAppendingPathComponent:TT_LEGACY_POLICY], &result.status);
    }
    if (!bytes) return result;
    id doc = [NSJSONSerialization JSONObjectWithData:bytes options:0 error:nil];
    if (![doc isKindOfClass:NSDictionary.class] || ![doc[@"schema"] isKindOfClass:NSNumber.class]
        || ![doc[@"compatibility"] isKindOfClass:NSString.class]) return result;
    if (![doc[@"schema"] isEqual:@(TT_SCHEMA)]
        || ![doc[@"compatibility"] isEqual:result.from_legacy ? legacy_compatibility : compatibility]) {
        result.status = TT_POLICY_INCOMPATIBLE;
        return result;
    }
    if (![doc[@"classes"] isKindOfClass:NSArray.class] || [doc[@"classes"] count] > TT_MAX_CAPACITY) return result;
    for (id row in doc[@"classes"]) {
        struct tt_class decoded = {0};
        if (!tt_parse_row(row, &decoded)) { result.rejected++; continue; }
        result.rows++;
        if (db) tt_seed(db, &decoded);
    }
    if (!result.rows && result.rejected) return result;
    if (db) db->loaded = db->resident;
    result.status = result.rows ? TT_POLICY_LOADED : TT_POLICY_EMPTY;
    if (result.from_legacy && writable) {
        NSString *backup = [directory stringByAppendingPathComponent:TT_IMPORT_BACKUP];
        NSMutableDictionary *updated = [doc mutableCopy];
        updated[@"compatibility"] = compatibility;
        NSData *policy = [NSJSONSerialization dataWithJSONObject:updated options:0 error:nil];
        enum tt_policy_status existing;
        NSData *saved = tt_policy_read_bytes(backup, &existing);
        BOOL backed_up = saved ? [saved isEqualToData:bytes]
            : existing == TT_POLICY_MISSING && tt_policy_publish(backup, bytes, YES);
        if (backed_up && tt_policy_publish(path, policy, YES)) result.status = TT_POLICY_MIGRATED;
        else result.import_failed = 1;
    }
    return result;
}

static inline BOOL tt_policy_reset(NSString *directory, NSString *legacy_compatibility)
{
    NSData *empty = tt_cache_bytes(tt_policy_compatibility(legacy_compatibility), &(struct tt_db){0});
    return tt_policy_publish([directory stringByAppendingPathComponent:TT_POLICY_FILE], empty, NO);
}
#endif
