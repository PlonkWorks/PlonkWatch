#!/usr/bin/env bash
# The panel handle is static inside Waveshare's BSP, and managed_components/
# is gitignored. This applies the two helpers screen.c needs (sleep-in and
# re-init) onto the downloaded 2.0.0 tree. Idempotent. A BSP version bump
# that moves the context makes this fail the configure, on purpose.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
comp="$root/managed_components/waveshare__esp32_s3_touch_amoled_2_06"
cfile="$comp/esp32_s3_touch_amoled_2_06.c"
hfile="$comp/include/bsp/display.h"
patch="$root/components/board/patches/bsp-panel-power.patch"

if [[ ! -f "$cfile" || ! -f "$hfile" ]]; then
  echo "BSP panel patch: component not downloaded yet, skipping"
  exit 0
fi

if grep -q 'bsp_display_reinit_panel' "$cfile" && grep -q 'bsp_display_reinit_panel' "$hfile"; then
  echo "BSP panel patch: already applied"
  exit 0
fi

patch --forward --batch --directory "$root" -p1 < "$patch"
echo "BSP panel patch: applied"
