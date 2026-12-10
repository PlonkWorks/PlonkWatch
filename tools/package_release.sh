#!/usr/bin/env bash
# package_release.sh: turn a finished ESP-IDF build into the two release images
# PlonkFlash (flash.plonklab.com) publishes. Run AFTER `idf.py build`, inside an
# ESP-IDF environment (it needs esptool). Used by .github/workflows/release.yml,
# and runnable locally.
#
#   usage: tools/package_release.sh [build_dir] [out_dir]      (defaults: build, dist)
#
#   PlonkWatch-factory-<version>.bin    the complete install, written at 0x0:
#                                       bootloader + partition table + app
#   PlonkWatch-Launcher-<version>.bin   the app alone (for a later OTA)
#
# The names are fixed by PlonkFlash (its docs/MANIFEST.md): sign.yml refuses others.
#
# The factory image is one block from 0x0 to the end of the app, and the gaps
# between the parts are filled with 0xFF. Flashing it therefore erases everything
# in that span. That is why partitions.csv keeps nvs (settings, timezone, phone
# pairing) BEHIND the app slot, and why this script refuses an image that would
# reach past the slot or a partition table that puts nvs back in front.
set -euo pipefail

BUILD="${1:-build}"
OUT_DIR="${2:-dist}"
NAME=PlonkWatch
CHIP=esp32s3

cd "$(dirname "$0")/.."

version=$(tr -d '[:space:]' < version.txt)
if ! [[ "$version" =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]]; then
  echo "version.txt must be MAJOR.MINOR.PATCH, plain numbers (got '$version')"; exit 1
fi

[ -f "$BUILD/flash_args" ] || { echo "missing $BUILD/flash_args (run 'idf.py build' first)"; exit 1; }

# Where each part goes comes from the build itself (flash_args), never from a
# list kept here that could drift from the partition table:
#   0x0 bootloader/bootloader.bin
#   0x8000 partition_table/partition-table.bin
#   0x10000 plonkwatch.bin
merge_args=()
app=""
app_offset=""
while read -r offset file; do
  [[ "$offset" == 0x* ]] || continue            # the first line holds esptool options
  [ -f "$BUILD/$file" ] || { echo "missing $BUILD/$file"; exit 1; }
  merge_args+=("$offset" "$BUILD/$file")
  if [ "$file" = "plonkwatch.bin" ]; then app="$BUILD/$file"; app_offset="$offset"; fi
done < "$BUILD/flash_args"
[ -n "$app" ] || { echo "$BUILD/flash_args doesn't list plonkwatch.bin"; exit 1; }

# The app must say the version it is released as. ESP-IDF writes it into the
# image (esp_app_desc_t: a 32-byte string at offset 0x30) from version.txt, but a
# stale build directory would still hold the old one.
built_version=$(dd if="$app" bs=1 skip=$((0x30)) count=32 status=none | tr -d '\0')
if [ "$built_version" != "$version" ]; then
  echo "$app reports version '$built_version', but version.txt says '$version': rebuild"
  exit 1
fi

# The app slot and nvs, from the partition table this build used.
part() {   # part <name> -> "<offset> <size>" in decimal
  awk -F, -v name="$1" '
    /^[[:space:]]*#/ { next }
    { gsub(/[[:space:]]/, "", $1) }
    $1 == name { gsub(/[[:space:]]/, "", $4); gsub(/[[:space:]]/, "", $5); print $4, $5 }
  ' partitions.csv
}
read -r slot_offset slot_size <<< "$(part factory)"
read -r nvs_offset _ <<< "$(part nvs)"
[ -n "${slot_offset:-}" ] && [ -n "${nvs_offset:-}" ] || { echo "partitions.csv: no factory or nvs line"; exit 1; }
slot_end=$(( slot_offset + slot_size ))
if [ $(( app_offset )) -ne $(( slot_offset )) ]; then
  echo "flash_args puts the app at $app_offset, partitions.csv at $slot_offset"; exit 1
fi
if [ $(( nvs_offset )) -lt "$slot_end" ]; then
  echo "partitions.csv has nvs at $nvs_offset, in front of the app slot's end:"
  echo "a flash from the site would erase the watch's settings. Move it behind the app."
  exit 1
fi

mkdir -p "$OUT_DIR"
factory="$OUT_DIR/$NAME-factory-$version.bin"
launcher="$OUT_DIR/$NAME-Launcher-$version.bin"

# "keep" leaves every image's header exactly as the build made it. Never name a
# flash mode here: forcing one rewrites the bootloader's header, and PlonkWave
# once boot-looped from a forced qio (2026-11-06).
python -m esptool --chip "$CHIP" merge-bin -o "$factory" \
  --flash-mode keep --flash-freq keep --flash-size keep "${merge_args[@]}"
cp "$app" "$launcher"

# Prove it: every part must sit in the factory image byte for byte.
for (( i = 0; i < ${#merge_args[@]}; i += 2 )); do
  offset=$(( merge_args[i] )); file=${merge_args[i+1]}
  cmp -s -n "$(stat -c %s "$file")" -i "0:$offset" "$file" "$factory" ||
    { echo "$factory differs from $file at offset ${merge_args[i]}"; exit 1; }
done

# And prove the promise above: the image ends inside the app slot.
if [ "$(stat -c %s "$factory")" -gt "$slot_end" ]; then
  echo "$factory is longer than the app slot (ends at $slot_end): it would erase what follows"
  exit 1
fi

echo "wrote $factory and $launcher"
sha256sum "$factory" "$launcher"
