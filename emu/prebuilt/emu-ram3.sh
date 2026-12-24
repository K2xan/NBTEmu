#!/bin/ksh
# emulator: RAM disk /fs/ram3 (BMW's io-fs-media-qdb, arguments from Media.cfg). tests/live.sh starts it before the HMI, since plugins
# write there as soon as the HMI loads them; the media domain's own entry calls this too and then finds it running.
[ -e /fs/ram3/.inodes ] && exit 0   # (not /proc/mount/fs/ram3: a link made below it by a plugin is enough for that one to exist)
exec /opt/share/bin/io-fs-media "$@"   # io-fs-media-qdb is only a link to it, made later
