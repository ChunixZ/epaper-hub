#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/driver"
touch "$tmp/driver/gpio.h"
cat > "$tmp/esp_heap_caps.h" <<'STUB'
#define heap_caps_malloc(n, caps) malloc(n)
#define heap_caps_calloc(n, s, caps) calloc(n, s)
STUB
"${CC:-cc}" -std=c11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I "$tmp" -I main tests/host.c main/ui_gfx.c main/qr_v3.c main/asset_store.c -o "$tmp/host"
(cd "$tmp" && ./host)
"${CC:-cc}" -std=c11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I main tests/wifi_select.c main/wifi_select.c -o "$tmp/wifi"
"$tmp/wifi"
set --
if [ "$(uname -s)" != Darwin ]; then set -- -lcrypto; fi
"${CC:-cc}" -std=c11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I main tests/media_sync.c main/media_sync.c main/asset_store.c "$@" -o "$tmp/media"
(cd "$tmp" && ./media)
echo '#define CONFIG_EPAPER_DEFAULT_GATEWAY_URL "http://example.test"' > "$tmp/sdkconfig.h"
"${CC:-cc}" -std=c11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I "$tmp" -I tests/stubs -I main tests/config_store.c main/config_store.c -o "$tmp/config"
"$tmp/config"
echo '#define RTC_DATA_ATTR' > "$tmp/esp_attr.h"
"${CC:-cc}" -std=c11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I "$tmp" -I tests/stubs -I main tests/status_reporting.c main/status_reporting.c -o "$tmp/reporting"
"$tmp/reporting"
"${CC:-cc}" -std=c11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I main tests/buttons.c main/button_gestures.c -o "$tmp/buttons"
"$tmp/buttons"
"${CC:-cc}" -std=c11 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I main tests/fw_utils.c -o "$tmp/fw_utils"
"$tmp/fw_utils"
