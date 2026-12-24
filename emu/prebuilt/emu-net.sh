#!/bin/ksh
# Emulator network (replaces scr_initialize_mmipc_network.sh): there is no mmipc link to the
# Jacinto, so put the Intel-side DSI addresses and the Jacinto address (emu-jacinto) on loopback.

ifconfig lo0 127.0.0.1 up
ifconfig lo0 alias 160.48.199.99 netmask 255.255.255.255     # DSI_IP_ADDRESS (HU Intel)
ifconfig lo0 alias 160.48.199.254 netmask 255.255.255.255    # mmipc0 address of the Intel side
ifconfig lo0 alias 160.48.199.253 netmask 255.255.255.255    # Jacinto (served by emu-jacinto)
/boot/bin/emu-jacinto 5555 > ${EMU_JACINTO_LOG:-/fs/sda1/jacinto.log} 2>&1 &
echo "emu-net: lo0 up with 127.0.0.1, 160.48.199.99, 160.48.199.254, Jacinto 160.48.199.253"
exit 0
