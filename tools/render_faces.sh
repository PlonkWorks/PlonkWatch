#!/usr/bin/env bash
# render_faces.sh: draw every watch face on the PC, into docs/faces/.
#
#   tools/render_faces.sh              every face in faces/, in every scene
#   tools/render_faces.sh my.json      just that file (into docs/faces/ too)
#
# Builds tools/face_preview first (a minute the first time, because it compiles
# LVGL; seconds after that). The pictures are what the watch will draw: the
# preview runs the watch's own face engine. A face file with a mistake in it
# stops the script with the reason, so this is also the check to run before
# committing a face.
set -euo pipefail
cd "$(dirname "$0")/.."

cmake -S tools/face_preview -B build/face_preview > /dev/null
cmake --build build/face_preview -j "$(nproc)" > /dev/null

if [ "$#" -gt 0 ]; then faces=("$@"); else faces=(faces/*.json); fi

mkdir -p docs/faces
for face in "${faces[@]}"; do
  name=$(basename "$face" .json)
  for scene in day night low charging unset; do
    build/face_preview/face_preview "$face" "docs/faces/$name-$scene.png" "$scene"
  done
done
