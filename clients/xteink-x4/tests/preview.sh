#!/bin/sh
# Run after build.py --current. Keep generated previews under build/.
set -eu
cd "$(dirname "$0")/.."
up=build/integrated
out=build/dashboard-preview
mkdir -p "$out"
clang++ -std=c++17 -Wall -Wextra -fsanitize=address,undefined \
  -Isrc -I"$up/src/activities/home" -I"$up/lib/Utf8" tests/dashboard_preview.cpp \
  src/HubDashboardLayout.cpp src/HubDailyLayout.cpp "$up/lib/Utf8/Utf8.cpp" -o "$out/preview"
cd "$out"
./preview
echo "Dashboard checks passed. Previews in $PWD"
clang++ -std=c++17 -Wall -Wextra -fsanitize=address,undefined -I../../src ../../tests/push_frame.cpp -o push_frame
./push_frame
