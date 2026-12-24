# build kombi-emu.exe with MSYS2 (ucrt64) gcc, or kombi-emu with gcc on Linux
cd "$(dirname "$0")"; case "$(uname -s)" in Linux) gcc -O2 -w -o kombi-emu tx49.c -lm -lpthread ;; *) PATH=/c/msys64/ucrt64/bin:$PATH gcc -O2 -march=x86-64-v2 -w -static -o ${1:-kombi-emu.exe} tx49.c -lws2_32 -lwinmm -lm ;; esac
