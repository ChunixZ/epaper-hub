#include "asset_store.h"
#include "media_sync.h"
#include <assert.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned requests;
static size_t length;
static bool fetch(const void *data, const char *api, const char *part) {
    ++requests;
    return data && asset_write(part, data, length);
}

static bool block_meta_commit(const void *data, const char *api, const char *part) {
    // Simulate an I/O failure on the metadata rename after the new body was staged.
    return mkdir("meta.json.bak", 0700) == 0 && asset_write(part, data, length);
}

static void check(const char *file, const char *text) {
    char buf[40] = {0};
    FILE *in = fopen(file, "rb");
    assert(in && fread(buf, 1, sizeof(buf), in) == strlen(text));
    assert(!strcmp(buf, text) && fclose(in) == 0);
}

int main(void) {
    int synced = 0;
    media_item_t book = {"content.txt", 3, "11507a0e2f5e69d5", "meta.json", "new title"};
    assert(asset_write(book.dst, "old", 3) && asset_write(book.meta_path, "old title", 9));
    length = 3;
    assert(!media_sync(&book, fetch, NULL, "", &synced));
    assert(!media_sync(&book, fetch, "bad", "", &synced));
    assert(!media_sync(&book, block_meta_commit, "new", "", &synced));
    assert(rmdir("meta.json.bak") == 0);
    check(book.dst, "old");
    check(book.meta_path, "old title");
    assert(media_sync(&book, fetch, "new", "", &synced));
    check(book.dst, "new");
    check(book.meta_path, "new title");
    book.meta_json = "renamed";
    assert(media_sync(&book, fetch, NULL, "", &synced));
    check(book.meta_path, "renamed");
    assert(synced == 1 && requests == 3);

    // Reset after replacing content and moving the old metadata aside.
    assert(rename(book.dst, "content.txt.bak") == 0);
    assert(asset_write("body.tmp", "bad", 3) && rename("body.tmp", book.dst) == 0);
    assert(rename(book.meta_path, "meta.json.bak") == 0);
    assert(asset_write("meta.json.part", "partial", 7));
    book.sha256 = "cba06b5736faf67e";
    assert(!media_sync(&book, fetch, NULL, "", &synced));
    check(book.dst, "new");
    check(book.meta_path, "renamed");

    unsigned char pixels[5000] = {0};
    media_item_t photo = {"same.epimg", sizeof(pixels),
        "e53130831c13dabff71d5d1797e3aaa467b4b7d32b3b8782c4ff03d76976f2aa", NULL, NULL};
    assert(asset_write(photo.dst, pixels, sizeof(pixels)));
    memset(pixels, 1, sizeof(pixels));
    length = 4999;
    assert(!media_sync(&photo, fetch, pixels, "", &synced));
    length = sizeof(pixels);
    assert(media_sync(&photo, fetch, pixels, "", &synced));
    assert(media_sync(&photo, fetch, NULL, "", &synced));
    assert(synced == 2 && requests == 6);
    photo.sha256 = "not a digest";
    assert(!media_sync(&photo, fetch, pixels, "", &synced));
    photo.sha256 = NULL;  // no trustworthy cache key on old gateways
    memset(pixels, 0, sizeof(pixels));
    assert(media_sync(&photo, fetch, pixels, "", &synced));
    photo.sha256 = "7CA5BD879F393D9D";
    assert(media_sync(&photo, fetch, NULL, "", &synced));
    assert(synced == 3 && requests == 7);
    puts("PASS: media revisions, metadata recovery, same-size replacement and legacy manifests");
}
