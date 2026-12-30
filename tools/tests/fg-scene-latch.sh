#!/bin/sh
# Standalone FG scene selection, history, HDR pass recognition tests.
set -eu

REPO="$(cd "$(dirname "$0")/../.." && pwd)"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/hayt-fg-scene-latch.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

/usr/bin/clang -arch arm64 -mmacosx-version-min=15.0 -O2 -fobjc-arc -Wall -Wno-unused-function \
    -iquote "$REPO/bridge/metal" "$REPO/tools/tests/fg-scene-latch.m" \
    -framework Foundation -framework Metal -o "$TMP/test"
"$TMP/test"
