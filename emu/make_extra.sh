#!/bin/bash
# Collect everything the emulator adds to the boot image into emu/ifs_extra
# (img_shell.py puts *.so* into /boot/lib and the rest into /boot/bin).
set -e
E=$(cd "$(dirname "$0")" && pwd); N=$(dirname "$E")
mkdir -p "$E/ifs_extra"
[ -x ~/qsys/qgcc ] || { echo "run graphics/toolchain/setup_qsys.sh first"; exit 1; }
~/qsys/qgcc -std=gnu99 -o "$E/emu-stubdev" "$E/src/emu-stubdev.c"
~/qsys/qgcc -o "$E/emu-count" "$E/src/emu-count.c"
~/qsys/qgcc -std=gnu99 -o "$E/emu-b64" "$E/src/emu-b64.c"
~/qsys/qgcc -std=gnu99 -o "$E/emu-pack" "$E/src/emu-pack.c"
~/qsys/qgcc -std=gnu99 -O0 -shared -fPIC -o "$E/ifs_extra/libemu-opentrace.so" "$E/src/emu-opentrace.c"
~/qsys/qgcc -std=gnu99 -O1 -fno-builtin -o "$E/ifs_extra/emu-ioapic" "$E/src/emu-ioapic.c"
~/qsys/qgcc -std=gnu99 -O0 -shared -fPIC -DEMU_MSGTRACE_HOOKS -Wl,-z,now -o "$E/ifs_extra/libemu-msgtrace.so" "$E/src/emu-opentrace.c"
~/qsys/qgcc -std=gnu99 -O0 -o "$E/emu-jacinto" "$E/src/emu-jacinto.c" -lsocket
~/qsys/qgcc -std=gnu99 -O0 -o "$E/ifs_extra/emu-live" "$E/src/emu-live.c"
~/qsys/qgcc -std=gnu99 -O1 -o "$E/ifs_extra/emu-clock" "$E/src/emu-clock.c"
~/qsys/qgcc -std=gnu99 -O0 -o "$E/ifs_extra/emu-dsi" "$E/src/emu-dsi.c"
~/qsys/qgcc -std=gnu99 -O1 -o "$E/ifs_extra/emu-ioamp" "$E/src/emu-ioamp.c"
~/qsys/qgcc -std=gnu99 -O1 -o "$E/ifs_extra/emu-sbtest" "$E/src/emu-sbtest.c"
~/qsys/qgcc -std=gnu99 -O1 -o "$E/ifs_extra/emu-a2itest" "$E/src/emu-a2itest.c" -lm
cp "$E/emu-stubdev" "$E/emu-jacinto" "$E/emu-pack" "$E/emu-b64" "$E/emu-count" "$E/emu-net.sh" "$E/emu-watch.sh" "$E/emu-mmlauncher.sh" "$E/emu-umass-delay" "$E/emu-nme-wrap" "$E/emu-serpl011" "$E/ifs_extra/"
cp "$N"/graphics/lib/*.so "$E/ifs_extra/"
( cd "$N" && python3 tools/dsi/mksync.py --out "$E/ifs_extra/emu-syset-sync.bin" >/dev/null )
( cd "$N" && [ -d fsc ] && python3 tools/emu/mkfscreq.py fsc "$E/ifs_extra/emu-fsc-store.txt" >/dev/null )
( cd "$N" && f=$(ls fsc/FSC_*_00A9*.FSC 2>/dev/null | head -1) && [ -n "$f" ] && python3 tools/emu/mkmapcode.py "$f" "$E/ifs_extra/emu-map-code.txt" >/dev/null )
sed -e "s#mem=name=/ram/dma,##" -e "s#disk=timeout=4:5:4:4@0:0:0#disk=timeout=20:20:20:20@0:0:0#" -e "s#cmd_timeout=2#cmd_timeout=15#" -e "/type=OAP/d" -e "s#^vendor=0xffff,device=0xffff,type=MSD,driver=devb-umass,#vendor=0xffff,device=0xffff,type=MSD,driver=/boot/bin/emu-umass-delay,#" "$N/firmware/rootfs_hu/istep/opt/sys/etc/umass-enum.cfg" > "$E/ifs_extra/umass-enum.cfg.emu"
python3 "$N/tools/emu/gen_starter_cfg.py" "$@" > /dev/null
ls "$E/ifs_extra"
