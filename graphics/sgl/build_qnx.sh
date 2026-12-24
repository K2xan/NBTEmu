#!/bin/bash
# Build the emulator graphics libraries for QNX 6.5 x86 into graphics/lib
#   libGLESv2_CM.so  sgl software GLES2 + compiled HMI shaders (+ emu_log)
#   libEGL.so        sgl EGL (contexts, window surfaces, frame output)
#   libwal_nvidia.so Harman WAL stand-in (window geometry -> EGL)
set -e
cd "$(dirname "$0")"
Q=~/qsys/qgcc; [ -x $Q ] || Q=../../tools/qsys/qgcc; L=../lib
# build_qnx.sh public : without any shader of the firmware (table file instead, see sgl_tex.c) -> graphics/lib-public; only this one may be published
if [ "$1" = public ]; then L=../lib-public; mkdir -p $L; T="-DSGL_TABLE_FILE"; S=; else S=sgl_shaders.c; T=; fi
[ -x $Q ] || { echo "run graphics/toolchain/setup_qsys.sh first"; exit 1; }
[ -z "$S" ] || [ sgl_shaders.c -nt ../shaders/index.tsv ] || bash build_shaders.sh
F="$T -O3 -ffast-math -fno-finite-math-only -march=prescott -mtune=generic -mfpmath=sse -mincoming-stack-boundary=2 -std=gnu99 -Iinclude -I. -I../src -w -fno-builtin-sinf -fno-builtin-cosf -fno-builtin-sin -fno-builtin-cos"
$Q -fno-builtin -w -c -o /tmp/qnx_compat.o qnx_compat.c
$Q -shared -Wl,-soname,libGLESv2_CM.so -o $L/libGLESv2_CM.so $F sgl_gl.c sgl_raster.c sgl_tex.c sgl_remote.c $S ../src/log.c /tmp/qnx_compat.o -lm
$Q -shared -Wl,-soname,libEGL.so -o $L/libEGL.so $F sgl_egl.c emu_display.c -L$L -lGLESv2_CM
$Q -shared -Wl,-soname,libwal_nvidia.so -o $L/libwal_nvidia.so $F ../src/wal.c -L$L -lEGL -lGLESv2_CM
$Q -shared -Wl,-soname,libKD.so -o $L/libKD.so $F ../src/kd.c -L$L -lEGL -lGLESv2_CM
ls -la $L/libKD.so $L/libGLESv2_CM.so $L/libEGL.so $L/libwal_nvidia.so
