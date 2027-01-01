#!/bin/sh
# Exercise audio(4)'s restart path against a free-running three-block ring.
set -eu
here=$(dirname "$0")
src=${1:-$here/../../kernel/dev/audio/audio.c}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
awk '
    /^audio_(pmixer_(start|halt)|pintr|suspend|resume|idle_wake)\(/ { print prev; body=1 }
    body { print }
    /^}$/ { body=0 }
    { prev=$0 }
' "$src" > "$tmp/mixer.inc"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter ${CFLAGS:-} \
    -UNDEBUG -I"$tmp" "$here/mixer-resume.c" -o "$tmp/test"
"$tmp/test"
