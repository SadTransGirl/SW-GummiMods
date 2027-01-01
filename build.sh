#!/bin/sh
# Builds every mod into mods/<name>/plugins/. Needs MinGW-w64 for 32-bit Windows
# (Debian and Ubuntu: apt install g++-mingw-w64-i686) and curl for the first run.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-i686-w64-mingw32-g++}
# SWSE's plugin header belongs to SWSE, so it is fetched from there and not kept here.
SDK=https://raw.githubusercontent.com/JohnsonMichaels/OddWorld-Strangers-Wrath-Script-Extender/90af9650e18170ad0a04dea6eb2d6a5929031d22/sdk/swse_plugin_api.h
[ -f sdk/swse_plugin_api.h ] || { mkdir -p sdk; curl -fsSL -o sdk/swse_plugin_api.h "$SDK"; }
build() {   # folder in mods, name, libraries
    mkdir -p "mods/$1/plugins"
    lib=$3
    $CXX -std=c++17 -O2 -Wall -shared -static -s -Wl,--no-insert-timestamp -Isdk -o "mods/$1/plugins/$2.dll" "src/$2/$2.cpp" $lib
    echo "built $2.dll"
}
build "SWSE Gamepad"  gamepad  "-lopengl32 -lgdi32 -lshell32 -luser32 -lole32"
build "SWSE Framecap" framecap ""
build "SWSE SMAA"     smaa     "-lopengl32 -lgdi32"
build "SWSE NoBlur"   noblur   "-lopengl32 -lgdi32"
build "SWSE Shadows"  shadows  "-lopengl32"
build "SWSE Model Fix"    modelfix   "-lopengl32"
build "SWSE Foliage Fix"  foliagefix "-lopengl32"
