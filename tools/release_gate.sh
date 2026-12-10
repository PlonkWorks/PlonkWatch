#!/usr/bin/env bash
# release_gate.sh — should this push to main build a release? Used by .github/workflows/release.yml.
#
#   usage: tools/release_gate.sh            (reads ./version.txt)
#
# The rule: build when ./version.txt is NOT YET PUBLISHED on flash.plonklab.com.
#
#   published (the manifest answers 200)   -> no build. A version is never built twice once it's
#                                             out: these builds aren't byte-reproducible, and
#                                             the server refuses different bytes for a version.
#   not published (404)                    -> build. Rebuilding an unpublished version is safe:
#                                             nothing anywhere has its bytes yet, and PlonkFlash's
#                                             signer only accepts the NEWEST release build of main.
#   anything else (server down, 5xx, ...)  -> FAIL the run, loudly. Never guess either way.
#
# Why not "did the version change in this push?" (PlonkWave's rule until 2026-11-29): a release PR merged
# seconds before a fix it needed built 1.0.2 without the fix. The fix reached main in the next
# push, but the version hadn't changed, so nothing rebuilt, and 1.0.2 couldn't be signed without a
# needless bump. With this rule, the next push to main simply builds 1.0.2 again.
#
# Writes release=true|false (and version=x.y.z when true) to $GITHUB_OUTPUT when that's set.
#
# Limit: this reads the public URL, so it only fits a PUBLIC project. For a private one (step 4c)
# the server answers anonymous requests without saying whether the release exists.
set -euo pipefail

PROJECT=plonkwatch
SERVER="${PLONKFLASH_SERVER:-https://flash.plonklab.com}"   # override only to test this script

ver=$(tr -d '[:space:]' < version.txt)
if ! [[ "$ver" =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]]; then
  echo "version.txt must be MAJOR.MINOR.PATCH, plain numbers (got '$ver')"; exit 1
fi

url="$SERVER/files/$PROJECT/$ver/manifest.json"
# --retry covers brief outages (timeouts, 5xx). A 404 or 200 is an answer, not an error.
code=$(curl -s -o /dev/null -w '%{http_code}' --max-time 20 --retry 3 --retry-delay 5 "$url" || true)

out() { if [ -n "${GITHUB_OUTPUT:-}" ]; then echo "$1" >> "$GITHUB_OUTPUT"; fi; }

case "$code" in
  200)
    echo "Version $ver is already published ($url answered 200): nothing to build."
    echo "To ship new code, bump version.txt on develop."
    out "release=false"
    ;;
  404)
    echo "Version $ver isn't published yet ($url answered 404): building it."
    out "release=true"
    out "version=$ver"
    ;;
  *)
    echo "Can't tell whether $ver is published: $url answered '${code:-nothing}'."
    echo "Not building, and failing so this is noticed. Re-run the workflow once the server answers."
    exit 1
    ;;
esac
