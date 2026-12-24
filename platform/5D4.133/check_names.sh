#!/bin/sh
# Host test of src/fileprefix.c and src/afma.c with 5D4 settings, writes off and on.
set -e
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp afma.h "$tmp"
{ grep -E '#define PROP_(FILE_PREFIX|USER_FILE_PREFIX|USER_FILE_PREFIX_2|SELECTED_FILE_PREFIX) ' ../../src/property.h
  echo '#define SW1(a, b)'
  echo 'static void press(int p) { (void)p; }'
  grep -v '^#include' ../../src/fileprefix.c
  sed -e 's/^#include "afma.h".*/#include "afma.h"/' -e '/^#include "\(dryos\|property\|menu\|bmp\|lens\).h"/d' \
      -e 's/(void \*)0xfe4aeb93/press/' ../../src/afma.c
} > "$tmp/names.inc"
for flag in "" -DCONFIG_5D4_AFMA_WRITES; do
    gcc -Wall -Wno-unused -Wno-format-truncation -fsanitize=undefined -fsanitize-trap $flag -I"$tmp" -o "$tmp/t" check_names.c
    "$tmp/t"
done
