# P4-DOS

An MS-DOS-style operating system for the **Olimex ESP32-P4-PC** board, built on ESP-IDF 6.1.1.
It boots to a `C:\>` prompt on HDMI, with a USB keyboard and mouse, the microSD card as C: and a
USB flash drive as D:, and runs programs written in C that are compiled on a PC or on the board
itself.

| Layer | Where | What |
|---|---|---|
| BIOS + API | flash (`bios/`) | POST, SETUP, CP437 text console on HDMI (80×25, 160×45, 160×60, 160×80) mirrored on the serial port, USB keyboard (IT/US/UK) and mouse, USB MIDI, C: microSD, D: USB flash drive, Ethernet with an SSH/SFTP/SCP file server, graphics (PPA), images (hardware JPEG, PNG, BMP), sound (ES8311: mixer, WAV/MP3/OGG/FLAC), ELF loader, API table, monitor |
| System | disk, `\P4DOS\KERNEL.ELF` (`os/`) | command interpreter, batch files, `CONFIG.SYS`, `AUTOEXEC.BAT`, redirection and pipes |
| Programs | disk, `*.ELF` (`programs/`) | built with the SDK (`sdk/`): editor, file manager, C IDE and compiler, network tools, games, synthesizers |

Versions: BIOS 0.3, P4-DOS 0.3, API 12.

## Documentation

- [docs/BIOS.md](docs/BIOS.md): POST, SETUP (Network page included), serial monitor and `RECV`,
  SSH server (SFTP/SCP), NVS, how the kernel is started, hardware.
- [docs/API.md](docs/API.md): the `p4dos_api_t` table function by function, `P4DOS_PROGRAM()`,
  console attributes and key codes, how to write, build (`p4cc.py`) and load (`scp`,
  `p4upload.py`) a program.
- [docs/OS.md](docs/OS.md): the kernel, the shell and its commands, batch files, redirection,
  drives and file system, how ELF programs are loaded and relocated in PSRAM, the bundled
  programs.

## Screenshots

Captured on the board with Print Screen (Ctrl+] from the serial console); more in
[screenshots/](screenshots/).

| | |
|---|---|
| ![The shell: VER, MEM and DIR](screenshots/shell.jpg) | ![IDE: the BLOCKS project built with CC on the board](screenshots/ide.jpg) |
| Shell (`MEM`, `DIR /W`) | IDE: `BLOCKS.PRJ` built with `CC` on the board in 2 s |
| ![IDE with the Compile menu open](screenshots/ide-menu.jpg) | ![EDIT, the text editor](screenshots/edit.jpg) |
| IDE: Compile menu | EDIT |
| ![FM, the two-panel file manager](screenshots/fm.jpg) | ![PROPHET, the polyphonic synthesizer](screenshots/prophet.jpg) |
| FM (P4 Commander) | PROPHET (P4-5 POLYSYNTH) |
| ![DOMINIUM main menu](screenshots/dominium-menu.jpg) | ![DOMINIUM during a game](screenshots/dominium-game.jpg) |
| DOMINIUM: menu | DOMINIUM: attack phase |
| ![DOMINIUM victory](screenshots/dominium-victory.jpg) | ![BLOCKS](screenshots/blocks.jpg) |
| DOMINIUM: victory | BLOCKS |
| ![GFXDEMO primitives](screenshots/gfxdemo-primitives.jpg) | ![GFXDEMO palette plasma](screenshots/gfxdemo-plasma.jpg) |
| GFXDEMO 1: primitives, 320×240 scaled by the PPA | GFXDEMO 3: 256-colour palette plasma |
| ![VIEW showing a PNG](screenshots/view.jpg) | |
| VIEW: a PNG test image with a gradient | |

## Hardware

**Olimex ESP32-P4-PC**: ESP32-P4 (two RISC-V cores at 360 MHz, 32 MB PSRAM), 16 MB flash, HDMI
output, USB-C (serial console and power), USB host ports, microSD slot, 100 Mbit Ethernet
(IP101 PHY), ES8311 audio codec with a 3.5 mm jack.

You also need:

- a microSD card formatted FAT32 (FAT12/16 also work; exFAT does not);
- a USB keyboard (optional with the serial console), optionally a USB mouse, a USB flash drive,
  a USB MIDI device;
- an HDMI display (720p);
- optionally an Ethernet cable to a network with DHCP.

## Repository layout

```
bios/         BIOS: ESP-IDF project (main/ sources, components/, partitions.csv, sdkconfig.defaults)
os/kernel.c   the command interpreter (KERNEL.ELF)
sdk/          include/p4dos.h, crt/ (crt0, syscalls), ld/p4dos.ld, tools/p4cc.py
programs/     example and utility programs
tools/        p4upload.py: install files over the serial port
disk/         sample CONFIG.SYS and AUTOEXEC.BAT
docs/         documentation
```

## Building and flashing the BIOS

Install ESP-IDF 6.1.1 with the ESP32-P4 target. Then, from an ESP-IDF shell:

```
cd bios
idf.py set-target esp32p4      # only if the build directory does not exist yet
idf.py -p PORT build flash
```

`PORT` is the USB-C serial port of the board (for example `COM7` on Windows,
`/dev/ttyACM0` on Linux). On Windows from Git Bash see the one-line command in
[docs/BIOS.md](docs/BIOS.md#building-and-flashing).

## Building the system and the programs

`sdk/tools/p4cc.py` uses ESP-IDF's `riscv32-esp-elf-gcc` (found under `~/.espressif`, via
`IDF_TOOLS_PATH`, `P4CC_GCC` or the `PATH`):

```
python -I sdk/tools/p4cc.py -o build/KERNEL.ELF os/kernel.c
python -I sdk/tools/p4cc.py -o build/HELLO.ELF programs/hello/hello.c
python -I sdk/tools/p4cc.py -o build/EDIT.ELF programs/edit/edit.c
python -I sdk/tools/p4cc.py -o build/FM.ELF programs/fm/fm.c
python -I sdk/tools/p4cc.py -O2 -o build/IDE.ELF programs/ide/ide.c
python -I sdk/tools/p4cc.py -o build/VIEW.ELF programs/view/view.c
python -I sdk/tools/p4cc.py -o build/GFXDEMO.ELF programs/gfxdemo/gfxdemo.c
python -I sdk/tools/p4cc.py -o build/PING.ELF programs/net/ping.c
python -I sdk/tools/p4cc.py -o build/NSLOOKUP.ELF programs/net/nslookup.c
python -I sdk/tools/p4cc.py -o build/WGET.ELF programs/net/wget.c
python -I sdk/tools/p4cc.py -O2 -o build/MIDI.ELF programs/midi/midi.c
python -I sdk/tools/p4cc.py -O2 -o build/PROPHET.ELF programs/prophet/main.c programs/prophet/engine.c programs/prophet/patch.c programs/prophet/ui.c
python -I sdk/tools/p4cc.py -o build/BLOCKS.ELF programs/blocks/main.c programs/blocks/game.c programs/blocks/draw.c programs/blocks/sound.c
python -I sdk/tools/p4cc.py -O2 -o build/DOMINIUM.ELF programs/risk/main.c programs/risk/draw.c programs/risk/menu.c programs/risk/music.c programs/risk/world.c programs/risk/game.c programs/risk/ai.c programs/risk/play.c
```

The on-board C compiler `CC` comes from the separate `tinycc-rv32` repository (branch `p4dos`),
see [docs/OS.md](docs/OS.md#cc-c-compiler).

## Quick start

1. Flash the BIOS (above) and connect HDMI, keyboard and the microSD card.
2. Put the system on the card. Either copy the files from a PC:

   ```
   <card>\P4DOS\KERNEL.ELF
   <card>\P4DOS\BIN\HELLO.ELF        (and the other programs)
   <card>\AUTOEXEC.BAT               (from disk/)
   <card>\CONFIG.SYS                 (from disk/)
   ```

   or send them over the serial port through the BIOS monitor (resets the board, checks the
   CRC-32; needs `pyserial`):

   ```
   python -I tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' build/HELLO.ELF 'C:\P4DOS\BIN\HELLO.ELF' disk/AUTOEXEC.BAT 'C:\AUTOEXEC.BAT' disk/CONFIG.SYS 'C:\CONFIG.SYS' --boot
   ```

3. Restart the board. During the POST: **DEL** (or F2) opens SETUP, **ESC** the BIOS monitor,
   **F5** skips CONFIG.SYS and AUTOEXEC.BAT, **F8** confirms them line by line. Then the BIOS
   loads `\P4DOS\KERNEL.ELF` from C: (or D:) and shows the `C:\>` prompt.
4. Type `HELP` for the commands, `HELLO` to run the example program, `IPCONFIG` to see the
   network address.
5. With Ethernet connected, copy programs over SSH (user `p4dos`, password `p4dos`; change it in
   SETUP > Network):

   ```
   scp -O build/HELLO.ELF p4dos@<board-ip>:/C/P4DOS/BIN/
   sftp p4dos@<board-ip>
   ```

   Use `scp -O` (legacy SCP) to overwrite files: in SFTP mode the server does not shorten a file
   replaced by a shorter one (see [known limitations](docs/BIOS.md#ssh-server-sftp-and-scp)).

The serial console (USB-C, 115200 baud) mirrors the screen and accepts keys: typing a program's
name followed by CR at the prompt runs it.

## Writing a program

```c
#include <stdio.h>
#include "p4dos.h"

P4DOS_PROGRAM(64 * 1024, 0);   /* optional: 64 KB stack instead of 32 KB */

int main(int argc, char **argv)
{
	p4dos_api->con_setattr(P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE));
	printf("Hello from %s\n", argv[0]);
	return 0;
}
```

Build it with `p4cc.py`, copy it to `\P4DOS\BIN` and run it by name. The full reference is in
[docs/API.md](docs/API.md).

Programs can also be written and built on the PC with [ESP32 Studio](https://github.com/falcmax/esp32studio),
a Windows IDE for ESP-IDF with a *P4-DOS program* project type: it builds with the SDK, shows errors in its
Problems panel and uploads the `.ELF` to the board over SSH (SCP) or the serial port. On the board itself,
the `IDE` program builds them with the `CC` compiler.

## Limitations

- Programs run in machine mode like the BIOS: a stray write into valid BIOS RAM is not caught
  and can hang or restart the board; a fault inside a BIOS call made by a program restarts the
  board; the shell itself cannot be stopped.
- newlib-nano: `printf` without `%lld`/`%llu`; no `opendir` (use `p4dos_api->d_open`).
- The board has no battery: without a network the clock is lost at power-off.
- FAT12/16/32 only (no exFAT).
- Graphics: the PPA scales in steps of 1/16; baseline JPEG only; no GIF; an image must fit in
  PSRAM (about 24 MB free).
- SSH: SFTP and SCP only (no shell), password login only, one session at a time; overwriting a
  file over SFTP does not shorten it (use `scp -O`); `ls -l` shows only names; legacy SCP cannot
  download (use SFTP).
- No TLS (no HTTPS).

## Licence

Copyright (C) 2026 Massimo Taricco.

P4-DOS is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License version 3, as published by the Free Software Foundation. It is
distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE).

Third-party code keeps its own licence. The SSH server uses wolfSSH and wolfCrypt (wolfSSL), which are GPLv3
(`bios/components/wolfssh_server/VERSIONS`). The audio decoders are minimp3, stb_vorbis and
dr_flac (`bios/main/third_party/`); other components keep their own licence files.
