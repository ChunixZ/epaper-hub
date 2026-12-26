#!/bin/sh
set -eu
cd "$(dirname "$0")"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
app=../ePaperHubApp/ePaperHubApp
xcrun swiftc "$app/Models.swift" "$app/CompanionNavigation.swift" "$app/GatewayAPI.swift" "$app/DeviceReadings.swift" "$app/GatewayStore.swift" \
    "$app/PhotoRaster.swift" "$app/BookLibrary.swift" "$app/PhotoTransferQueue.swift" "$app/../ePaperHubWidget/WidgetReadings.swift" \
    DeviceReadingsTests.swift CompanionTests.swift ContentTests.swift GatewayStoreTests.swift -o "$out/readings"
"$out/readings"
