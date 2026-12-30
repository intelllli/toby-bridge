#!/usr/bin/env bash
# Mac : clang et le vrai SDK. Linux, ou ZIG=1 : zig (pip install ziglang) et les déclarations minimales.
set -e
cd "$(dirname "$0")"; OUT=../../resources; SRC=toby-engine-mac.cpp
if [ "$(uname)" = Darwin ] && [ -z "$ZIG" ]; then
  clang++ -std=c++17 -O2 -I.. -arch x86_64 -arch arm64 -mmacosx-version-min=12.0 $SRC -o $OUT/toby-engine-mac -framework ApplicationServices -framework AppKit -lobjc
  codesign -f -s - $OUT/toby-engine-mac
else
  for a in $([ "$SEUL" = arm64 ] && echo aarch64 || echo x86_64 aarch64); do python3 -m ziglang c++ -target $a-macos.12.0 -std=c++17 -O2 -I.. -DTOBY_STUBS $SRC stubs/CoreFoundation.tbd stubs/ApplicationServices.tbd stubs/objc.tbd -o $OUT/toby-engine-mac-$a; done
fi
ls -la $OUT
