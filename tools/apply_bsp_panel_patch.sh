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
  echo "BSP panel patch: Waveshare component is not on disk after configure" >&2
  exit 1
fi

# The marker is the sleep-in command, not merely the function name. An older
# patch added the functions but sent display-off (0x28) instead of 0x10.
if grep -q 'panel sleep-in 0x10' "$cfile" && grep -q 'bsp_display_reinit_panel' "$hfile"; then
  echo "BSP panel patch: already applied"
  exit 0
fi

if grep -q 'bsp_display_reinit_panel' "$cfile"; then
  echo "BSP panel patch: an older panel helper is present and this patch will not apply cleanly" >&2
  exit 1
fi

patch --forward --batch --directory "$root" -p1 < "$patch"
echo "BSP panel patch: applied"
