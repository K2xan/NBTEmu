#!/bin/bash
# host (Linux, 32-bit like the target) benchmark build with the same code generation flags as build_qnx.sh
cd "$(dirname "$0")"
F="-O3 -ffast-math -fno-finite-math-only -march=nocona -mtune=generic -mfpmath=sse -std=gnu99 -Iinclude -I. -w ${EXTRA:-}"
gcc $F -o host/bench test/bench.c sgl_gl.c sgl_raster.c sgl_tex.c sgl_shaders.c -lm -lpthread && echo built host/bench
