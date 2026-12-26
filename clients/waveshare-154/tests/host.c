#include "asset_store.h"
#include "ble_transfer.h"
#include "board_pins.h"
#include "display_state.h"
#include "ui_gfx.h"
#include <assert.h>
#include <string.h>

static void test_storage(void) {
    const char *name = "image.epimg";
    uint8_t data[EPD_BUF_SIZE] = {42};
    asset_path_t path;
    assert(asset_write(name, data, sizeof(data)));
    assert(asset_prepare(&path, name));
    assert(asset_write(path.part, data, 512));
    assert(!asset_matches(path.part, sizeof(data)));
    assert(asset_matches(name, sizeof(data)));
    assert(remove(path.part) == 0);
    assert(!asset_commit(&path));  // failed second rename rolls back
    assert(asset_matches(name, sizeof(data)));
    assert(rename(name, path.backup) == 0);  // lost power in between renames
    assert(asset_prepare(&path, name) && asset_matches(name, sizeof(data)));
    data[0] = 23;
    assert(asset_write(name, data, sizeof(data)));
    FILE *f = fopen(name, "rb");
    assert(f && fgetc(f) == 23 && fclose(f) == 0);
    assert(!asset_matches(path.backup, 0));
    assert(!asset_matches(path.part, 0));
}

static void test_pages(void) {
    ble_reading_t reading = reading_snapshot("item_ab", 30, 120, 40);
    assert(reading.len == 8 && reading.bytes[0] == 25 && !memcmp(reading.bytes + 1, "item_ab", 7));
    assert(reading_snapshot("book", 0, 100, 5).bytes[0] == 0);
    assert(reading_snapshot("book", 1, 1000, 5).bytes[0] == 1);
    assert(reading_snapshot("book", 80, 100, 20).bytes[0] == 100);
    assert(reading_snapshot(NULL, 0, 0, 0).len == 0);
    assert(reading_snapshot("book", 0, 50, 0).len == 0);
    assert(reading_snapshot("book", 20, 20, 1).len == 0);
    assert(reading_snapshot("0123456789012345678901234567890123456789012345678901234567890123", 0, 1, 1).len == 0);
    page_history_t h = {0};
    for (int i = 0; i < 35; i++) page_remember(&h, i * 100);
    for (int i = 34; i >= 3; i--) assert(page_previous(&h) == i * 100);
    assert(page_previous(&h) == -1);
    long pos = 0;
    for (int i = 0; i < 6; ++i) {
        if (page_has_next(pos, 100, 300)) pos += 100;
    }
    assert(pos == 200);
    assert(!page_has_next(300, 100, 300) && !page_has_next(200, 0, 300));
}

static void test_schedule(void) {
    assert(!strcmp(telemetry_mode(0), "clock") && !strcmp(telemetry_mode(3), "book"));
    assert(!strcmp(telemetry_mode(6), "settings") && !strcmp(telemetry_mode(-1), "unknown"));
    sync_success_t last = {0};
    record_sync(&last, 100, true, false, true);
    record_sync(&last, 200, false, true, false);
    record_sync(&last, 0, true, true, true);
    assert(last.clock_ts == 100 && last.telemetry_ts == 200 && last.diag_ts == 100);
    sync_schedule_t s = {0};
    assert(sync_due(s, 0));
    sync_finished(&s, 100, true);
    assert(!sync_due(s, 100 + 900) && sync_due(s, 100 + 1800));
    time_t now = 1900;
    int delays[] = {300, 600, 1200, 1200};
    for (unsigned i = 0; i < 4; ++i) {
        sync_finished(&s, now, false);
        now += delays[i];
        assert(!sync_due(s, now - 1) && sync_due(s, now));
    }
    sync_finished(&s, now, true);
    assert(!sync_due(s, now + 1500) && sync_due(s, now + 1800));
    assert(sync_due(s, now - 1));
}

static void test_transfer(void) {
    ble_transfer_t rx = {0};
    assert(!transfer_chunk(&rx, 1, 0, 100));
    transfer_begin(&rx, 1, 5000);
    assert(transfer_chunk(&rx, 1, 0, 200));
    assert(!transfer_chunk(&rx, 2, 1, 200));
    assert(!transfer_end(&rx, 2, 1));
    assert(transfer_chunk(&rx, 1, 1, 4800));
    assert(transfer_end(&rx, 1, 2) && !transfer_end(&rx, 1, 2));
    transfer_begin(&rx, 3, 5000);
    assert(!transfer_chunk(&rx, 3, 1, 5000));  // first packet missing
    assert(!transfer_end(&rx, 3, 2));
    transfer_begin(&rx, 4, 5000);
    assert(!transfer_chunk(&rx, 4, 0, 5001));
    transfer_begin(&rx, 5, 5000);
    assert(transfer_chunk(&rx, 5, 0, 200) && !transfer_end(&rx, 5, 1));
    transfer_begin(&rx, 6, 5000);
    assert(transfer_chunk(&rx, 6, 0, 5000) && !transfer_end(&rx, 6, 0));
}

static void test_layout(void) {
    uint8_t fb[EPD_BUF_SIZE];
    char reply[1024] = "A";
    for (int i = 0; i < 100; i++) strcat(reply, "中a文");
    for (int px = 16; px <= 24; px += 4) {
        gfx_set_pref_font_px(px);
        for (int height = 18; height <= 20; height += 2) {
            gfx_clear(fb, true);
            const char *title = "Host主机";
            assert(gfx_text_utf8_box(fb, 6, 24, 188, height, title, true) == strlen(title));
            int ink = 0;
            for (int i = 0; i < EPD_BUF_SIZE; ++i) {
                if (fb[i] == 255) continue;
                assert(i / 25 >= 24 && i / 25 < 24 + height);
                ++ink;
            }
            assert(ink > 0);
        }
        size_t pos = 0;
        while (reply[pos]) {
            size_t n = gfx_text_utf8_box(fb, 6, 48, 188, 148, reply + pos, true);
            assert(n > 0 && n <= strlen(reply + pos));
            pos += n;
            assert((reply[pos] & 0xc0) != 0x80);
        }
    }

    // One synthetic 24 px EPF glyph for 中 with ink at both corners.
    uint8_t font[20 + 24 * 3] = {'E','P','F','1', 24,0,3,0, 1,0,0,0, 0,0,0,0, 0x2d,0x4e,0,0};
    font[20] = 0x80;
    font[sizeof(font) - 1] = 1;
    assert(asset_write("test.epf", font, sizeof(font)) && gfx_load_epf_font("test.epf"));
    gfx_clear(fb, true);
    assert(gfx_text_utf8_box(fb, 0, 0, 188, 18, "中", true) == 3);
    assert(fb[0] == 0x7f && fb[15 * 25 + 1] == 0xfe && fb[23 * 25 + 2] == 0xff);
}

static char status_bytes[BLE_STATUS_CAP];
static uint16_t expected_seq, status_limit;
static bool status_complete;

static bool collect_status(uint16_t id, uint16_t seq, const uint8_t *data, uint16_t size) {
    assert(id == 42 && !status_complete && size && size <= status_limit);
    assert((seq & 0x7fff) == expected_seq++);
    size_t offset = strlen(status_bytes);
    assert(offset + size < sizeof(status_bytes));
    memcpy(status_bytes + offset, data, size);
    status_bytes[offset + size] = 0;
    status_complete = !(seq & 0x8000);
    return true;
}

static void test_status(void) {
    const uint16_t mtus[] = {23, 185, 247, 512};
    const char *core = "{\"ver\":\"v0.9.24\",\"bat_pct\":71,\"mode\":3}";
    char json[512];
    const char *name = "家庭无线网络测试名称";
    snprintf(json, sizeof(json), "%.*s,\"ssid\":\"%s\",\"wifi_list\":[\"%s1\",\"%s2\",\"%s3\",\"%s4\",\"%s5\"]}",
             (int)strlen(core) - 1, core, name, name, name, name, name, name);
    for (unsigned i = 0; i < 4; ++i) {
        status_limit = mtus[i] - 11;
        for (int fragments = 0; fragments <= 1; ++fragments) {
            expected_seq = 0;
            status_complete = false;
            status_bytes[0] = 0;
            bool ok = send_status(42, mtus[i], fragments, json, core, collect_status);
            if (!fragments && !i) { assert(!ok); continue; }
            assert(ok && status_complete);
            assert(!strcmp(status_bytes, fragments || strlen(json) <= status_limit ? json : core));
        }
    }
}

int main(void) {
    test_status();
    test_storage();
    test_pages();
    test_schedule();
    test_transfer();
    test_layout();
    puts("PASS: asset recovery, paging, sync schedule, BLE transfers, text layout and EPF");
    return 0;
}
