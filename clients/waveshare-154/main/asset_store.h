#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

// One writer per destination. FAT cannot rename over an existing file.
typedef struct {
    const char *dst;
    char part[192];
    char backup[192];
} asset_path_t;

bool asset_prepare(asset_path_t *path, const char *dst);
bool asset_matches(const char *file, size_t expected);
bool asset_commit(const asset_path_t *path);
bool asset_close(FILE *file);
bool asset_write(const char *dst, const void *data, size_t size);
