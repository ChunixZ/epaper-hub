#include "asset_store.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

bool asset_prepare(asset_path_t *path, const char *dst) {
    if (strlen(dst) + sizeof(".part") > sizeof(path->part)) return false;
    path->dst = dst;
    snprintf(path->part, sizeof(path->part), "%s.part", dst);
    snprintf(path->backup, sizeof(path->backup), "%s.bak", dst);
    struct stat st;
    if (stat(dst, &st) == 0) {
        // Previous power loss after installing the new file.
        return remove(path->backup) == 0 || errno == ENOENT;
    }
    if (errno != ENOENT) return false;
    // Previous power loss between the two renames.
    if (stat(path->backup, &st) != 0) return errno == ENOENT;
    return rename(path->backup, dst) == 0;
}

bool asset_matches(const char *file, size_t expected) {
    struct stat st;
    return stat(file, &st) == 0 && st.st_size > 0 &&
           (!expected || (size_t)st.st_size == expected);
}

bool asset_commit(const asset_path_t *path) {
    bool saved = rename(path->dst, path->backup) == 0;
    if (!saved && errno != ENOENT) return false;
    if (rename(path->part, path->dst) != 0) {
        if (saved) rename(path->backup, path->dst);
        return false;
    }
    if (saved) remove(path->backup);
    return true;
}

bool asset_close(FILE *file) {
    bool ok = !ferror(file) && fflush(file) == 0;
    return fclose(file) == 0 && ok;
}

bool asset_write(const char *dst, const void *data, size_t size) {
    asset_path_t path;
    if (!asset_prepare(&path, dst)) return false;
    FILE *file = fopen(path.part, "wb");
    if (!file) return false;
    bool written = fwrite(data, 1, size, file) == size;
    if (asset_close(file) && written && asset_commit(&path)) return true;
    remove(path.part);
    return false;
}
