#!/bin/ksh
# emulator stand-in for /opt/mm/bin/mmlauncher.sh: same mmlauncher and config (no Gracenote DB), but with
# AUTO_START_PROCESS = 1 (qdb + mme-becker start right away; NBTMediaMainApp's start request never reaches it)
sed -e 's/^AUTO_START_PROCESS *= *0/AUTO_START_PROCESS        = 1/' /opt/mm/etc/mmlauncher_B069_without_gracenote.cfg > /dev/shmem/mmlauncher.cfg
[ -n "$EMU_MMLAUNCHER_TRACE" ] && export LD_PRELOAD=/boot/lib/libemu-opentrace.so
exec /opt/mm/bin/mmlauncher -c /dev/shmem/mmlauncher.cfg -v --heartbeat-interval=2 --tp=/opt/mm/bin/mmlauncher.hbtc >/fs/sda1/mmlauncher.log 2>&1
