#!/usr/bin/env bash
# The panel handle is static inside Waveshare's BSP, and managed_components/
# is gitignored. This applies the helpers screen.c needs (sleep-in, re-init,
# and deep standby) onto the downloaded 2.0.0 tree. Idempotent. A BSP version bump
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

# Patch 1: sleep-in and re-init. The marker is the sleep-in command, not
# merely the function name. An older patch added the functions but sent
# display-off (0x28) instead of 0x10.
if grep -q 'panel sleep-in 0x10' "$cfile" && grep -q 'bsp_display_reinit_panel' "$hfile"; then
  echo "BSP panel patch: already applied"
elif grep -q 'bsp_display_reinit_panel' "$cfile"; then
  echo "BSP panel patch: an older panel helper is present and this patch will not apply cleanly" >&2
  exit 1
else
  patch --forward --batch --directory "$root" -p1 < "$patch"
  echo "BSP panel patch: applied"
fi

# Patch 2 (on top of patch 1): deep standby, for screen off. Its own file, so
# a tree that already has patch 1 only needs this one.
standby_patch="$root/components/board/patches/bsp-panel-deep-standby.patch"
if grep -q 'panel deep standby 0x4F' "$cfile" && grep -q 'bsp_display_panel_deep_standby' "$hfile"; then
  echo "BSP deep-standby patch: already applied"
else
  patch --forward --batch --directory "$root" -p1 < "$standby_patch"
  echo "BSP deep-standby patch: applied"
fi

# Patch 3 (on top of 1 and 2): wake in the dark. The init table no longer
# turns the display on at full brightness, re-init and sleep-out leave the
# display off, and bsp_display_show() turns it on once a frame is drawn.
dark_patch="$root/components/board/patches/bsp-panel-dark-wake.patch"
if grep -q 'bsp_display_show' "$cfile" && grep -q 'bsp_display_show' "$hfile"; then
  echo "BSP dark-wake patch: already applied"
else
  patch --forward --batch --directory "$root" -p1 < "$dark_patch"
  echo "BSP dark-wake patch: applied"
fi

# Patch 4: LVGL's draw buffer in internal DMA-capable RAM, so the display's SPI
# sends straight from it. It was in PSRAM and every chunk was copied into a
# temporary internal buffer first, which ran out: full-screen redraws failed
# (2026-12-08). Keep CONFIG_BSP_DISPLAY_LVGL_BUF_HEIGHT small (sdkconfig.defaults).
dma_patch="$root/components/board/patches/bsp-panel-dma-buffer.patch"
if grep -q 'PlonkWatch: a DMA-capable buffer' "$cfile"; then
  echo "BSP DMA-buffer patch: already applied"
else
  patch --forward --batch --directory "$root" -p1 < "$dma_patch"
  echo "BSP DMA-buffer patch: applied"
fi

# Patch 5: register the display as a SPI panel, not an RGB one. It is a QSPI
# (SH8601) panel, but the BSP used lvgl_port_add_disp_rgb(), whose RGB-type
# flush path signals the draw buffer free synchronously -- before the SPI DMA
# has finished reading it. Harmless while the buffer was non-DMA (the SPI driver
# copied each chunk first), but once patch 4 made it DMA-capable, LVGL overwrote
# the buffer mid-transfer: black horizontal bands every frame (2026-12-09).
# lvgl_port_add_disp() registers on_color_trans_done, so the buffer is reused
# only after each chunk's DMA completes.
qspi_patch="$root/components/board/patches/bsp-panel-qspi-flush.patch"
if grep -q 'this is a QSPI panel (SH8601)' "$cfile"; then
  echo "BSP QSPI-flush patch: already applied"
else
  patch --forward --batch --directory "$root" -p1 < "$qspi_patch"
  echo "BSP QSPI-flush patch: applied"
fi
