#!/bin/sh
# Builds VrrDeflicker.exe with MinGW-w64.
#   Linux (cross-compile):  sh build.sh        needs g++-mingw-w64-x86-64
#   Windows (MSYS2 MinGW):  CROSS= sh build.sh
# The end-to-end test builds its own exe with the test hooks (tests/wine_test.sh):
#   DEFINES=-DVRRDEFLICKER_TEST OUT=build/test EXE=build/test/VrrDeflicker.exe sh build.sh
set -e
cd "$(dirname "$0")"
CROSS=${CROSS-x86_64-w64-mingw32-}
OUT=${OUT:-build}
EXE=${EXE:-VrrDeflicker.exe}
DEFINES=${DEFINES:-}
WARN="-Wall -Wextra"
mkdir -p $OUT
${CROSS}windres res/app.rc -O coff -o $OUT/app.res.o
${CROSS}gcc -std=c11 -O2 $WARN $DEFINES -c src/amd.c -o $OUT/amd.o
for unit in main ui config nvidia lfc gpu util; do
    ${CROSS}g++ -std=c++17 -O2 $WARN $DEFINES -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -c src/$unit.cpp -o $OUT/$unit.o
done
${CROSS}g++ -municode -mwindows -static -s -o "$EXE" \
    $OUT/main.o $OUT/ui.o $OUT/config.o $OUT/nvidia.o $OUT/lfc.o $OUT/gpu.o $OUT/util.o $OUT/amd.o $OUT/app.res.o \
    -lshell32 -luser32 -ladvapi32 -lsetupapi -lcfgmgr32
echo "built $EXE"
