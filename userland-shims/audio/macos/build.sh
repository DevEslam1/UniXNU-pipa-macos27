#!/bin/bash
# Builds PipaAudio.driver from the single-source hal/PipaAudioPlugIn.c, signed ad hoc, into OUTDIR.
#   build.sh OUTDIR ABIDIR     ABIDIR holds ShengAudioAbi.h (the kernel package folder)
set -eu
H=$(cd "$(dirname "$0")" && pwd); HAL="$H/../../../hal"; B=$1/PipaAudio.driver; S=$(xcrun --sdk macosx --show-sdk-path)
rm -rf "$B"; mkdir -p "$B/Contents/MacOS"; cp "$HAL/Info.plist" "$B/Contents/"
xcrun clang -target arm64e-apple-macos27.0 -isysroot "$S" -I "$2" -I "$HAL" -O2 -g0 -Wall -Wextra -Werror -bundle -fvisibility=hidden \
  -framework CoreFoundation -framework IOKit "$HAL/PipaAudioPlugIn.c" -o "$B/Contents/MacOS/PipaAudio"
codesign --force --sign - --pagesize 4096 --identifier org.unixnu.pipa.audio "$B"; codesign --verify --strict "$B"
codesign --display --verbose=4 "$B" 2>&1 | grep '^CDHash='
