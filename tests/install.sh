echo "== NBTemu: make the head unit's hard disk =="
pci-poulsbo &
sleep 1
devb-ahci-hb ahci blk cache=16m &
waitfor /dev/hd1 60 || echo INSTALL_FAILED no disks
export PATH=/proc/boot:/boot/bin
fdisk /dev/hd0 delete -a
fdisk /dev/hd0 add -t 177 -c 0,2303
fdisk /dev/hd0 add -t 178 -c 2304,2487
fdisk /dev/hd0 add -t 179 -c 2488,2887
fdisk /dev/hd0 add -t 180 -c 2888,3071
fdisk /dev/hd0 show
mount -e /dev/hd0
waitfor /dev/hd0t180 20
for t in 177 178 179 180; do mkqnx6fs -q /dev/hd0t$t || echo INSTALL_FAILED format t$t; done
mount -t qnx6 /dev/hd0t177 /fs/sda0 || echo INSTALL_FAILED mount
cd /fs/sda0
echo "unpacking ..."
tar xf /dev/hd1 || echo INSTALL_FAILED unpack
cd /
PATH=/fs/sda0/bin:$PATH; export LD_LIBRARY_PATH=/boot/lib:/fs/sda0/lib
mount -t qnx6 /dev/hd0t179 /mnt/q1 && mkdir -p /mnt/q1/mm
df -h
echo "writing ..."
sleep 12
umount -f /mnt/q1; umount -f /fs/sda0 || echo INSTALL_FAILED unmount
sleep 1
echo INSTALL_DONE
