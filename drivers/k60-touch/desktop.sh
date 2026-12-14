#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")"
aarch64-w64-mingw32-clang -std=c11 -O2 -Wall -Wextra -Werror -municode -mwindows \
    desktop.c -static -luser32 -lgdi32 -lcfgmgr32 -Wl,--no-insert-timestamp -o "$1/K60Touch.exe"
