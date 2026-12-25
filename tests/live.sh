# Live mode: boots the NBT with the HMI and serves the screen + controller to the Windows viewer
# (runner/live.ps1).  Frames -> raw live disk (/dev/hd1) via emu-live; commands <- /dev/ser9 (QEMU COM2 tcp chardev).
echo "== NBT emulator LIVE boot =="
export PATH=/boot/bin:$PATH; emu-ioapic 11   # shared PCI interrupt line: level, not edge (lost interrupts froze USB/network)
/boot/bin/emu-clock boot > /dev/null     # only with QEMU's own timer: fewer clock ticks (emu/src/emu-clock.c)
pci-poulsbo &
sleep 1
devb-ahci-hb ahci blk cache=16m &
waitfor /dev/hd0t177 120
mount -t qnx6 /dev/hd0t177 /fs/sda0
mount -t qnx6 /dev/hd0t178 /fs/sda1
# multimedia/system quota partitions (srv-hddmgr would mount them; it waits for its EIDE driver hook)
[ -e /dev/hd0t179 ] && mount -t qnx6 /dev/hd0t179 /mnt/quota/mm
[ -e /dev/hd0t180 ] && mount -t qnx6 /dev/hd0t180 /mnt/quota/sys
echo "system mounted"
export PATH=/boot/bin:/bin:/opt/sys/bin
export LD_LIBRARY_PATH=/boot/lib:/lib:/opt/sys/lib
export SYS_ICUDT_FILE=/opt/sys/etc/icudt40l.dat MALLOC_ARENA_CACHE_MAXBLK=0 MALLOC_ARENA_SIZE=4096 MALLOC_BAND_CONFIG_STR=0 MALLOC_MEMORY_BANDCONFIG=1 MALLOC_MMAP_NOZERO=1
export HB_ASSERTION_BACKTRACE_DIR=/var/dump HB_ASSERTION_BACKTRACE_MAX=50 HB_ENABLE_ABORT_ON_FATAL_ERROR=1 HB_ENABLE_ABORT_ON_FAILED_MEMORY_ALLOCATION=1
mkdir -p /var/dump /var/opt/hmi/data/rw /var/opt/sys/persistence/early /var/opt/sys/persistence/normal
# starter.cfg.emu names the nav domain config NavigationEceUsa.cfg.emu (st_nav links a traced copy there): stock here
ln -sP /opt/nav/eceusa/bin/NavigationEceUsa.cfg /opt/nav/eceusa/bin/NavigationEceUsa.cfg.emu
export EMU_JACINTO_LOG=/fs/sda1/jacinto.log EMU_FRAMEDUMP=0 EMU_LIVE=1 EMU_MOSTINJ=1 EMU_MOST_REG=0131:E501,0100:0300,0100:2000,0100:240B,0100:1502,0100:E000,0100:8200,0100:8202,0100:0660,0100:E100,0100:E101,0100:0500 EMU_JACINTO_REG=0131:E501,0100:0300,0100:2000,0100:240B,0100:1502,0100:E000,0100:8200,0100:8202,0100:0660,0100:E100,0100:E101,0100:0500 EMU_CCS_SETTLE_MS=400 EMU_KOMBI=1
# GPU rendering: the HMI's GL calls are streamed to the live window and drawn with WebGL (graphics/sgl/sgl_remote.c);
# set SGL_REMOTE=0 here to go back to the software renderer
export SGL_REMOTE=HmiMain3D
# graphics log stays in /fs/sda1/gltrace.log: serial output is slow under WHPX and costs the HMI frame time
# system settings / coding come from the emulated SysetService master (emu-dsi), like in the car
export EMU_MSGTRACE=none SYSTEM_EINSTELLUNGEN_COUNTRY=2 EMU_ONOFF_STATE=_Early,_Intermediate,_LastModeDefault EMU_ONOFF_TRIGGER=0x815132c EMU_CODING=0 EMU_DSI_SYNC_FILE=/boot/bin/emu-syset-sync.bin EMU_DSI_KICK=HDDMgr.DSYSOnOff:FullyOperable@5000
# trace of the HMI's own messages into runner/live/console.log: EMU_OTF=1, only messages with one of these words (slower, normally off)
export EMU_OTF=0 EMU_OTF_MATCH=InstrumentCluster,KEY_MFL,openCurrentState,isModeAccess,showMenu,KIList,IC\ mode,CPeerICList
# audio: emu-ioamp (started by the starter in place of dev-ioamp-router) -> /dev/shmem/emu-audio -> emu-live -> viewer
# audio services of the Jacinto processor: without them the media app never starts its USB detection
export EMU_DSI_ATTRS=HDDSafeModeController.DSYSNBTHDDSafeModeAdmin/0xc0000000=00000000+HDDSafeModeController.DSYSNBTHDDSafeModeAdmin/0xc0000001=00000000+HDDSafeModeController.DSYSNBTHDDSafeModeAdmin/0xc0000002=00000000 EMU_DSI_STUBS=AudioRouter.DMMRouting:2.1,AudioManagement.DMMAudioManagement:1.0,Car.DSYSMOSTRouting:3.0,StartupShutdown.DSYSStartupShutdown:2.6,HDDSafeModeController.DSYSNBTHDDSafeModeAdmin:1.1,ConnectionMaster.DMMNBTConnectionMaster:0.3
export EMU_IOAMP_LOG=/dev/shmem/emu-ioamp.log EMU_IOAMP_VERBOSE=1
# our input channel (QEMU COM2 = TCP 5556 <- NBTemu window) is /dev/ser9: /dev/ser2..ser4 are the NBT's own UARTs
# (emu-serpl011: ser3/ser4 ISA UARTs, ser2 stub), started by the starter
devc-ser8250 -u9 -b115200 2f8,3 &
waitfor /dev/ser9 5
waitfor /dev/hd1 20
/boot/bin/emu-live /dev/hd1 /dev/ser9 &
# MOST setup: register the controller in most-bl, then ignition/power mode 5 (HMI accepts input from then on)
( sleep 38; echo "REG 2003:D102,2002:1001,2002:CF01,2002:D126,0131:E501,0100:0300,0100:2000,0100:240B,0100:1502,0100:E000,0100:8200,0100:8202,0100:0660,0100:E100,0100:E101,0100:0500" >> /dev/shmem/emu-most-in
  sleep 2; echo "POWER 3" >> /dev/shmem/emu-sipc-in
  sleep 1; emu-clock > /dev/shmem/emu-clock.log 2>&1 ) &    # started: from now on real time (it ran twice as fast, see emu/src/emu-clock.c)
# the list of the HMI (CA.00 C01 info, C02 content, C03 position) is subscribed by the cluster itself (kombi/, through the window)
( waitfor /srv/servicebroker 120; /boot/bin/emu-dsi ) &
# serial ports: once the starter has started emu-serpl011, say hello on ser3/ser4 (Serial tab of the window)
# EMU_SER_ECHO=N: echo whatever arrives on /dev/serN back (test of the window -> guest direction; it takes the port
# away from the tuner driver, so leave it empty normally)
EMU_SER_ECHO=
( waitfor /dev/ser4 120 && for n in 3 4; do echo "NBTemu: /dev/ser$n up" > /dev/ser$n; done
  if [ -n "$EMU_SER_ECHO" ]; then stty -echo raw < /dev/ser$EMU_SER_ECHO; cat /dev/ser$EMU_SER_ECHO > /dev/ser$EMU_SER_ECHO; fi ) &
# network + SSH: QEMU usb-net (USB CDC Ethernet) on the pci-ohci controller <-> emu-usbnet <-> tap0 in io-pkt, in
# QEMU's user network (10.0.2.15, host = 10.0.2.2).  The firmware's sshd listens on 2022, QEMU forwards Windows
# 127.0.0.1:2222 to it:  ssh -F runner\ssh\config nbt
# (the firmware's devnp-ecm.so can't be used: it only reads configuration index 0, which is usb-net's RNDIS one)
( waitfor /dev/socket 120 && waitfor /dev/io-usb/io-usb 120 || exit 0
  # the firmware's host keys are 0755 on the rootfs, which sshd refuses: 0600 copies in RAM
  for k in rsa dsa; do cp /etc/ssh/ssh_host_${k}_key /dev/shmem/emu-ssh_host_${k}_key; chmod 600 /dev/shmem/emu-ssh_host_${k}_key; done
  # emu-usbnet opens the cloning /dev/tap and writes the new interface's name to /dev/shmem/emu-usbnet.if
  # (seen twice in 2026-12-22's first boots, not since: it hangs without a word; so try again after 15 s)
  for n in 1 2 3 4; do
    /boot/bin/emu-usbnet -v > /dev/shmem/emu-usbnet.log 2>&1 &
    waitfor /dev/shmem/emu-usbnet.if 15 2> /dev/null && break
    echo "emu-net: no network yet, try $n: $(cat /dev/shmem/emu-usbnet.log)" > /dev/ser1; slay -f -s KILL emu-usbnet > /dev/null
  done
  sleep 1; IF=$(cat /dev/shmem/emu-usbnet.if)
  ifconfig $IF 10.0.2.15 netmask 255.255.255.0 up
  route add default 10.0.2.2 > /dev/null
  # the firmware's firewall (pf) blocks every interface it does not know: give the virtual cable BMW's own rules for the
  # OBD/ENET port (22 SSH, 6801 diagnosis ...), in the place the firmware keeps for them
  # (the firmware loads its rule set later and clears that place, so look again for a while)
  # (port 22 belongs to the firmware's inetd, whose sshd refuses the 0755 host keys of this rootfs: ours is on 2022)
  sed -e 's/"vlan0"/"'$IF'"/' -e '/^block on/a\
pass quick on $obd_if proto tcp from any to any port 2022 keep state' /opt/sys/etc/pf_OBD_vlan0.conf > /dev/shmem/emu-pf.conf
  ( n=0; while [ $n -lt 60 ]; do
      case "$(pfctl -a filter_OBD -s rules 2>/dev/null)" in *$IF*) ;; *) pfctl -a filter_OBD -f /dev/shmem/emu-pf.conf; echo "emu-net: firewall rules for $IF loaded ($n)" > /dev/ser1 ;; esac
      n=$((n+1)); sleep 3; done ) > /dev/shmem/emu-pf.log 2>&1 &
  # sshd can't load its key ("RSA_blinding_on failed") and then runs without one when the starter's /bin/random is not up yet: wait, and try again
  waitfor /dev/urandom 60; n=0
  while /bin/sshd -f /boot/bin/emu-sshd_config 2> /dev/shmem/emu-sshd.err; grep -q "Could not load" /dev/shmem/emu-sshd.err && [ $n -lt 60 ]; do n=$((n+1)); slay -f sshd > /dev/null; sleep 1; done
  echo "emu-net: sshd started, $n failed tries" > /dev/ser1
  ping -c 2 10.0.2.2 > /dev/ser1 2>&1
  echo "emu-net: $(cat /dev/shmem/emu-usbnet.log) - sshd on 2022 (Windows: 127.0.0.1:2222)" > /dev/ser1 ) &
# RAM disk /fs/ram3 before the HMI: mods (aacp) write there as soon as the HMI loads them; the media domain is much later here
sh /boot/bin/emu-ram3.sh -d tmp,minsize=15M,maxsize=35M,mount=/fs/ram3 -c mcache=0,pages=0,bundles=0,files=1k
waitfor /fs/ram3/.inodes 5
echo "== starter (emulator cfg)"
/opt/sys/bin/starter -s -g -e -vv -p 30 -S libnbt_starter_plugin.so -O verbose=0 -c /boot/bin/starter.cfg.emu </dev/null
sleep 100000
