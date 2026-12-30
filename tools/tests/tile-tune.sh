#!/bin/sh
# Offline policy and cache regression, plus descriptor admission with a live Metal device if available.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/hayt-tile-tune.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
xcrun clang -fobjc-arc -Wall -Wextra -Werror -framework Foundation -framework Metal \
    "$ROOT/tools/tests/tile-tune.m" -o "$TMP/test"
"$TMP/test" "$TMP/cache.json"
