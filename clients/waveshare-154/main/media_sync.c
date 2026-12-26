#include "media_sync.h"
#include "asset_store.h"
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifdef ESP_PLATFORM
#include "esp_task_wdt.h"
#include "mbedtls/sha256.h"
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/evp.h>
#endif

static bool file_digest(FILE *file, uint8_t digest[32]) {
    uint8_t buf[1024];
#ifdef ESP_PLATFORM
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    bool ok = mbedtls_sha256_starts(&sha, 0) == 0;
#elif defined(__APPLE__)
    CC_SHA256_CTX sha;
    bool ok = CC_SHA256_Init(&sha);
#else
    EVP_MD_CTX *sha = EVP_MD_CTX_new();
    bool ok = sha && EVP_DigestInit_ex(sha, EVP_sha256(), NULL);
#endif
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof(buf), file)) > 0) {
#ifdef ESP_PLATFORM
        (void)esp_task_wdt_reset();
        ok = mbedtls_sha256_update(&sha, buf, n) == 0;
#elif defined(__APPLE__)
        ok = CC_SHA256_Update(&sha, buf, (CC_LONG)n);
#else
        ok = EVP_DigestUpdate(sha, buf, n);
#endif
    }
    ok = ok && !ferror(file) && feof(file);
#ifdef ESP_PLATFORM
    ok = ok && mbedtls_sha256_finish(&sha, digest) == 0;
    mbedtls_sha256_free(&sha);
#elif defined(__APPLE__)
    ok = ok && CC_SHA256_Final(digest, &sha);
#else
    ok = ok && EVP_DigestFinal_ex(sha, digest, NULL);
    EVP_MD_CTX_free(sha);
#endif
    return ok;
}

static bool matches(const char *path, const media_item_t *item) {
    if (!asset_matches(path, item->size)) return false;
    if (!item->sha256) return true;
    FILE *in = fopen(path, "rb");
    if (!in) return false;
    uint8_t digest[32];
    bool ok = file_digest(in, digest);
    if (fclose(in) != 0 || !ok) return false;
    char hex[65];
    for (size_t i = 0; i < sizeof(digest); i++) snprintf(hex + 2*i, 3, "%02x", digest[i]);
    return !strncasecmp(hex, item->sha256, strlen(item->sha256));
}

// A pending meta.part marks an unfinished book update. Keep the previous
// content until meta.part has been renamed, including across a reset.
static bool recover_book(const asset_path_t *meta, const char *dst) {
    char backup[sizeof(meta->backup)];
    if (snprintf(backup, sizeof(backup), "%s.bak", dst) >= (int)sizeof(backup)) return false;
    struct stat st;
    if (stat(meta->part, &st) != 0) return errno == ENOENT;
    if (stat(backup, &st) == 0) {
        if (remove(dst) != 0 && errno != ENOENT) return false;
        if (rename(backup, dst) != 0) return false;
    } else if (errno != ENOENT) return false;
    return remove(meta->part) == 0;
}

static bool commit_book(const asset_path_t *body, const asset_path_t *meta, const char *json) {
    FILE *out = fopen(meta->part, "wb");
    if (!out) return false;
    size_t n = strlen(json);
    bool written = fwrite(json, 1, n, out) == n;
    if (!asset_close(out) || !written) {
        remove(meta->part);
        return false;
    }
    bool saved = rename(body->dst, body->backup) == 0;
    if (!saved && errno != ENOENT) {
        remove(meta->part);
        return false;
    }
    bool installed = rename(body->part, body->dst) == 0;
    if (!installed || !asset_commit(meta)) {
        if (installed && !saved) remove(body->dst);
        recover_book(meta, body->dst);
        return false;
    }
    if (saved) remove(body->backup);
    return true;
}

static bool refresh_metadata(const char *path, const char *json) {
    // Avoid writing the same manifest entry to the card on every sync.
    size_t n = strlen(json);
    char buf[512];
    if (n <= sizeof(buf) && asset_matches(path, n)) {
        FILE *in = fopen(path, "rb");
        if (in) {
            bool same = fread(buf, 1, n, in) == n && !memcmp(buf, json, n);
            if (fclose(in) == 0 && same) return true;
        }
    }
    return asset_write(path, json, n);
}

bool media_sync(const media_item_t *item, media_fetch_t fetch, const void *ctx,
                const char *api, int *synced) {
    asset_path_t body, meta;
    if (item->sha256) {
        size_t n = strlen(item->sha256);
        if ((n != 16 && n != 64) || strspn(item->sha256, "0123456789abcdefABCDEF") != n) return false;
    }
    if (item->meta_path && (!item->meta_json || !asset_prepare(&meta, item->meta_path) ||
                            !recover_book(&meta, item->dst))) return false;
    if (!asset_prepare(&body, item->dst)) return false;
    if (item->sha256 && matches(body.dst, item)) {
        // A title can change independently of the content.
        return !item->meta_path || refresh_metadata(meta.dst, item->meta_json);
    }
    if (!fetch(ctx, api, body.part) || !matches(body.part, item) ||
        !(item->meta_path ? commit_book(&body, &meta, item->meta_json) : asset_commit(&body))) {
        remove(body.part);
        return false;
    }
    ++*synced;
    return true;
}
