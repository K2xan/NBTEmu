# NBTemu

**A virtual BMW NBT iDrive head unit, with the 6WB instrument cluster and head-up display, on your Windows PC.**
Develop and test head unit mods at your desk instead of in the car.

![NBTemu while driving in Sport: speed and speed limit on the head-up display, a turn arrow in the cluster](docs/images/window.png)

- **Real software, no imitation.** The head unit's own QNX system runs in QEMU, and the cluster's own software runs in a small emulator made for this project. They draw everything you see on the iDrive screen, the cluster and the HUD.
- **Drive without a car.** Throttle, brake, gears, speed limits and driving modes, straight from the window.
- **Made for mods.** Log in to the head unit over SSH and install your mod the way you would in the car. The turn arrow above is drawn by [nbt-aacp](https://github.com/valinet/nbt-aacp), unchanged.
- **Simple to set up.** Choose your psdzdata folder and press one button.


| Eco Pro, Comfort and Sport on the 6WB |
|---|
| ![The cluster in Eco Pro, Comfort and Sport](docs/images/modes.png) |

| iDrive |
|---|
| ![The iDrive main menu](docs/images/idrive.png) |

## Install

You need:

- Windows 10 or 11 (64-bit), a processor with VT-x or AMD-V, about 5 GB of free disk space
- the Windows feature *Windows Hypervisor Platform* (the setup can turn it on; Windows then needs a restart)
- a psdzdata folder that contains the 15 files below (1.15 GB together). The rest of psdzdata is not used. The 24-11 data has them; ISTA usually keeps
  them in `PSdZ\Data_swi\psdzdata`. A "lite" psdzdata normally leaves these files out.

| Folder | Files | Version (end of the file name) |
|---|---|---|
| `swe\btld` | `btld_00001275.bin` | `003_013_001` |
| `swe\swfl` | `swfl_00001280.bin`, `swfl_000021d2.bin`, `swfl_0000127f.bin`, `swfl_00001fa1.bin`, `swfl_00001fa5.bin`, `swfl_00001fab.bin`, `swfl_00001e6b.bin`, `swfl_0000127d.bin` | `003_013_001` |
| `swe\swfl` | `swfl_000016e6`, `swfl_000016e7`, `swfl_000016e8`, each as `.bin` and `.xml` | `007_000_001` |

For example `swe\btld\btld_00001275.bin.003_013_001`.

Then:

1. Unpack `NBTemu.zip` from the releases page into a folder of your own (not *Program Files*).
2. Start `NBTemu.exe`. It is not signed, so Windows may show a warning the first time. Choose your psdzdata folder with **Browse** and press **Set up**. The setup only looks inside the folder you choose.
3. Press **Start NBTemu**. From now on `NBTemu.exe` starts the emulator directly. The first picture takes about a minute.

`NBTemu.exe /setup` opens the setup again, for example to change the language. The old state of the head unit is then kept as `disk\mods-old.qcow2`.

## What works

| | |
|---|---|
| iDrive screen, controller, menus | yes |
| 6WB cluster and head-up display | yes: speed, revs, gear, warnings, lists from the head unit |
| Car (tab *Vehicle*) | nine cars that came with a 6WB, each with its engines, from 518d to 760i. The rev counter, red area, shifting, power gauge and M badge follow |
| Equipment of the car | selectable under *Vehicle*: ACC, lane assist, collision warning, night vision, start/stop, shift lights, road signs, HUD and more; driving modes; BMW or M50d welcome picture |
| Simulated driving | yes, in the window. *Start demo drive* follows a sample route |
| Turn directions in the cluster | yes, with [nbt-aacp](https://github.com/valinet/nbt-aacp) installed; no phone needed |
| iDrive settings of the cluster and the HUD (*Settings > Instr. cluster display* and *Head-up display*) | yes, saved over a restart. The brightness follows the slider only roughly |
| Steering-wheel roller (lists on the HUD) | yes, if iDrive has a list for the current source. There is no radio reception, so use *Go to saved stations* first |
| USB sticks | partly: iDrive shows the stick about 1.5 minutes after the start, but music does not play yet |
| AUX | not tested in the current version |
| SSH into the head unit | yes |
| Mods that draw in the cluster | yes, tested with the demo of [nbt-aacp](https://github.com/valinet/nbt-aacp) |
| Navigation maps | not included; the map needs your own activation code |
| Phone, Bluetooth, WLAN, radio reception, camera | no hardware behind them |

## Installing a mod

The window must be running. The head unit is then reachable as `root` on `127.0.0.1`, port `2222`, with the key `runner\ssh\nbtemu_rsa`. That key is made during
the setup, so it is different on every PC. From the NBTemu folder:

```
ssh -F runner\ssh\config nbt
```

Installers that work over SSH in the car can use the same address and key. What you install stays after a restart. To go back to the factory state, close
the window and delete `disk\mods.qcow2`.

The port only listens on your own PC. The emulated head unit itself can reach your network through QEMU.

### Directions in the cluster without a phone

With [nbt-aacp](https://github.com/valinet/nbt-aacp) installed, open **Cluster / HUD** in the window and press **Start demo drive**. The car follows a sample route and
slows down for the turns; arrow, street, distance and lanes appear on the 6WB, drawn by the mod itself. The distance follows the car's speed. To drive yourself, press
only **Route directions** and use the throttle, the brake or *Hold speed*.

For your own route or a fixed picture there is also a command. The window must be running and *Route directions* off. From the NBTemu folder:

```
python\python.exe tools\mods\navsim.py
```

`--hold 70` stands still 70 m before the turn, `--route my.json` takes your own route; the start of the file explains the rest. A phone, its USB connection and the mod's
decoding of the phone's messages are not part of this test.

## Limits

- This is an early version. So far it has been tested on Windows 11 with an Intel processor.
- The emulator is made for exactly these firmware versions, because it relies on fixed addresses in them.
- The car around the head unit is simulated. Something that works here can still behave differently in a real car.
- The coding of the virtual car is an F11 with navigation, 6WB and HUD (`emu/cars/f11.txt`). The cluster's coding values were chosen by hand.
- On some PCs (seen on an AMD Ryzen 7 7700) BMW's software gets stuck when it wakes the second processor core. NBTemu notices that after about 10 seconds and starts the head unit with one core instead (this workaround has not been confirmed on such a PC yet). It remembers this in `runner\live\one-core.txt`; `stuck.txt` next to it shows where it got stuck.

## Problems and contributions

Press **Make log** at the bottom left of the window. It puts the logs, some facts about your PC (Windows version, processor, memory, graphics card) and a picture of the
window in one zip file in the folder `logs`, and shows you the file. Nothing is sent. Your Windows user name, computer name and VINs are taken out of the texts, but look
through the file before you share it. Then open an issue and attach it.

See also [CONTRIBUTING.md](CONTRIBUTING.md). Never attach BMW files, activation codes or your VIN.

## Building it yourself

Started from the source folder, NBTemu uses the QEMU installed in `C:\Program Files\qemu`.

The source is in this repository; the programs that run *inside* the head unit are only in the release.

- `tools/setup/` setup (`setup.py`), its window (`NBTemu.cs`) and `release.py`, which makes the release folder and checks it for BMW content
- `emu/src/` programs and libraries for the head unit: MOST/Jacinto, DSI services, amplifier, network, screen
- `graphics/sgl/` OpenGL ES library for the head unit; sends the drawing commands to the window, which draws them on your graphics card
- `kombi/` the cluster and HUD emulator (`build.sh`, needs MSYS2 gcc)
- `runner/` the window (WebView2) and the start script
- `tools/build/`, `tests/live.sh` boot image and boot script

The head unit programs need the headers and libraries of a QNX 6.5/6.6 SDK of your own (`tools/qsys/qgcc` shows the compiler settings). It is licensed software and
not included. The finished programs in the release contain no part of it: `tools/qsys/start.c` replaces its start-up files, and the libraries are the ones from your own head unit software.

## Licence

Copyright (C) 2026 [K2xan](https://github.com/K2xan) and contributors.

NBTemu is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License, version 3 (`LICENSE`). It comes without any
warranty. If you pass on a changed version, you have to offer its source code under the same licence.

This covers NBTemu's own files. The software from your psdzdata belongs to BMW and its suppliers: never pass on a folder in which the setup has run.

## Third-party parts

The OpenGL ES and EGL headers in `graphics/sgl/include` are from the Khronos Group, under the free licences at the top of each file; a few lines that other vendors had added are removed.

In the release: Python (PSF licence, `python\LICENSE.txt`) and the Microsoft WebView2 SDK (`runner\webview2\LICENSE.txt`). 
[QEMU](https://www.qemu.org) 11.1.0 (GPL version 2) comes in the `qemu` folder, reduced to the files NBTemu uses and otherwise unchanged; see `qemu\README-NBTemu.txt` there.

This project is not connected to BMW. BMW, iDrive and other names belong to their owners. The pictures show BMW's software running; its design belongs to BMW and is not covered by the licence above.
