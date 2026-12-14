#!/usr/bin/env bash
set -euo pipefail

compiler="${CXX:-x86_64-w64-mingw32-g++}"
resources="${WINDRES:-x86_64-w64-mingw32-windres}"
cd -- "$(dirname -- "$0")"
mkdir -p build
"$resources" --preprocessor "$compiler" --preprocessor-arg=-E --preprocessor-arg=-xc --preprocessor-arg=-DRC_INVOKED -O coff resources.rc build/resources.o
"$compiler" -std=c++20 -DUNICODE -D_UNICODE -O2 -Wall -Wextra -Wpedantic -flarge-source-files \
    -ffunction-sections -fdata-sections -municode -mwindows -static -s \
    main.cpp build/resources.o -o build/MMM-UI.exe -Wl,--gc-sections \
    -ld2d1 -ldwrite -ldwmapi -lws2_32 -lwinhttp -lgdi32 -ladvapi32 -lshell32 -luser32 -lole32 -luuid -lpropsys -lshlwapi
