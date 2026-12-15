#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 EduardoVibe
# Builds everything. Requires: pip install ziglang
set -e
Z="python3 -m ziglang cc"
CORE="src/hle.c src/midi.c src/msm6025.c src/arm7.c"
$Z -target x86_64-windows-gnu -DUNICODE -D_UNICODE -O2 -municode -Wl,--subsystem,windows \
  -Wno-misleading-indentation -Wno-macro-redefined -s -o RD5340.exe \
  src/win32.c src/win_audio.c src/app.rc $CORE \
  -lgdi32 -luser32 -lcomdlg32 -lshell32 -lcomctl32 -lwinmm
$Z -target wasm32-wasi -O3 -s -mexec-model=reactor -Wno-misleading-indentation -o web/rd5340.wasm src/wasm.c $CORE
python3 - <<'P'
import base64
h=open('web/page.html',encoding='utf-8').read().replace('@@WASM@@',base64.b64encode(open('web/rd5340.wasm','rb').read()).decode())
open('RD5340.html','w',encoding='utf-8').write(h)
P
make -s
