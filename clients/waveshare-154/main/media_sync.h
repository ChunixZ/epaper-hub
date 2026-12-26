#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef bool (*media_fetch_t)(const void *ctx, const char *api, const char *part);

typedef struct {
    const char *dst;
    size_t size;
    const char *sha256;  // NULL for old manifests, otherwise 16 or 64 hex digits
    const char *meta_path;  // books only
    const char *meta_json;
} media_item_t;

bool media_sync(const media_item_t *item, media_fetch_t fetch, const void *ctx,
                const char *api, int *synced);
