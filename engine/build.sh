#!/usr/bin/env bash
# Linux : apt install g++-mingw-w64-x86-64 nlohmann-json3-dev. Windows : MSYS2/MinGW-w64, même commande.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++-posix}; RC=${RC:-x86_64-w64-mingw32-windres}
$RC engine.rc -O coff -o engine.res.o
$CXX -std=c++17 -O2 -s -static -mconsole -DNDEBUG -Wall -Wno-misleading-indentation -I. toby-engine.cpp engine.res.o -o ../resources/toby-engine.exe \
  -lole32 -loleaut32 -luuid -lgdiplus -lgdi32 -lshell32 -ldwmapi -luser32 -ladvapi32
rm -f engine.res.o; ls -la ../resources/toby-engine.exe
