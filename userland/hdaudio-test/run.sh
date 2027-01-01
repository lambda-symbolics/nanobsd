#!/bin/sh
# run.sh [path/to/hdaudio.c]: extract the functions under test and run them.
set -eu
cd "$(dirname "$0")"
src=${1:-../../kernel/dev/hdaudio/hdaudio.c}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
./extract.sh "$src" > "$tmp/extracted.inc"
${CC:-cc} -std=c11 -O1 -g -Wall -Wextra -Wno-unused-parameter ${CFLAGS:-} \
    -D_DEFAULT_SOURCE -I"$tmp" hdaudio-test.c -o "$tmp/hdaudio-test"
"$tmp/hdaudio-test" "$@"
