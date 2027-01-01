# P4-DOS BIOS

The BIOS is the firmware in flash of the Olimex ESP32-P4-PC (`bios/`, an ESP-IDF 6.1.1
project). It starts the board, drives the hardware and gives programs the API table (see
[API.md](API.md)). The operating system proper, the command interpreter, lives on disk (see
[OS.md](OS.md)).

Version: BIOS 0.3 (`BIOS_VERSION` in `bios/main/bios.h`), API 12.

## Contents

- [Hardware](#hardware)
- [Power-on self test (POST)](#power-on-self-test-post)
- [Booting the kernel](#booting-the-kernel)
- [SETUP](#setup)
- [The BIOS monitor](#the-bios-monitor)
- [Serial console](#serial-console)
- [Console](#console)
- [Keyboard and mouse](#keyboard-and-mouse)
- [Drives and files](#drives-and-files)
- [Programs and processes](#programs-and-processes)
- [Graphics, images, sound](#graphics-images-sound)
- [MIDI](#midi)
- [Network](#network)
- [SSH server (SFTP and SCP)](#ssh-server-sftp-and-scp)
- [NVS (stored settings)](#nvs-stored-settings)
- [Environment variables set by the BIOS](#environment-variables-set-by-the-bios)
- [Sources](#sources)
- [Building and flashing](#building-and-flashing)

## Hardware

| Device | Use |
|---|---|
| ESP32-P4, 2 cores at 360 MHz, 32 MB PSRAM | the BIOS on core 0, programs on core 1 |
| 16 MB flash | NVS (0x9000, 24 KB) and the BIOS (`factory`, 4 MB); see `bios/partitions.csv` |
| HDMI 1280×720 (DSI to HDMI bridge) | CP437 text console and graphics, three frame buffers |
| USB-C serial (115200 baud; COM7 on the development PC) | mirrored console (ANSI colours, UTF-8) and keyboard |
| USB host (TinyUSB, also behind a hub) | HID keyboard and mouse, flash drive (D:), USB MIDI keyboards and controllers |
| microSD (SDMMC) | drive C: |
| Ethernet (IP101 PHY) | DHCP or static address, NTP, SSH/SFTP/SCP server |
| ES8311 codec (3.5 mm jack) | sound, 44100 Hz stereo |
| JPEG codec, PPA | hardware JPEG decode/encode, scaling, rotation and blending |

## Power-on self test (POST)

`app_main` (`bios/main/main.c`) runs in this order:

1. NVS and the SETUP settings (`setup_load`). If the NVS cannot be initialised it is erased
   and initialised again.
2. HDMI console in the text mode chosen in SETUP, banner (`P4-DOS BIOS 0.3`, board, chip
   revision, cores, MHz), then a quick test of 1 MB of PSRAM (skipped with Quick Boot).
3. DOS file system, graphics, images, sound, program loader.
4. Drives: C: (microSD) mounted once; D: (USB flash drive) can be plugged in at any time.
5. USB keyboard, keyboard settings, network.
6. Summary lines: `Video:`, `Sound:`, `Keyboard:`, `Network:` (Ethernet with `address from
   DHCP` or `static address a.b.c.d`, plus `SSH/SFTP/SCP server` when enabled), `Drive C:`,
   optionally a wait for the USB flash drive (*Detecting USB drives...*), `Drive D:`; then a
   `Mouse:` line if a USB mouse is connected (`, with wheel` if it has one) and a `MIDI:` line
   with the name of the first USB MIDI device (`and others` if there are more).
7. The prompt *Press DEL to enter SETUP, ESC for the BIOS monitor, F5/F8 for startup options*
   waits for the time set in SETUP (POST Key Wait):

| Key | Effect |
|---|---|
| DEL or F2 | BIOS SETUP |
| ESC | BIOS monitor |
| F5 | skip CONFIG.SYS and AUTOEXEC.BAT (`P4BOOT=CLEAN`) |
| F8 | confirm each line of CONFIG.SYS (`P4BOOT=STEP`) |

Ctrl+Alt+Del on the USB keyboard restarts the board at any time.

## Booting the kernel

After the POST the BIOS looks for `\P4DOS\KERNEL.ELF` on the drives in the SETUP order
(C then D, D then C, C only, D only). On the first drive that has it, the BIOS:

1. makes that drive current and remembers it as the boot drive (`sysinfo().boot_drive`);
2. sets `COMSPEC` to the kernel path, for example `C:\P4DOS\KERNEL.ELF`;
3. prints *Starting P4-DOS from C:...* and runs the kernel as the first program, with the same
   loader as any other program (see [Programs and processes](#programs-and-processes)).

Without a system: *Non-System disk or disk error / Replace and press any key when ready (ESC:
monitor)*. Any key tries again, ESC opens the monitor.

When the kernel ends (`EXIT`), the BIOS prints *The system has ended (code n)*; any key
restarts the board, ESC opens the monitor (whose `BOOT` starts the kernel again).

## SETUP

Opened with DEL/F2 during the POST, or with `SETUP` in the monitor. It is always drawn at
80×25, whatever the text mode.

| Page | Items |
|---|---|
| Main | System Date, System Time, Time Zone (14 zones, daylight saving included), Text Mode (80x25, 160x45, 160x60, 160x80); System Information: BIOS version, board, processor, CPU speed, internal RAM, PSRAM, flash, video, drives C: and D: |
| Boot | Boot Device Order (C: then D:, D: then C:, C: only, D: only), POST Key Wait (0.5, 1, 2, 3, 5 s), USB Drive Detection (Off, 1, 2.5, 5 s), Quick Boot, Startup Files; Boot Information: the system file found |
| Keyboard | Keyboard Layout (IT, US, UK), Num Lock at Boot, Typematic Delay (250-1000 ms), Typematic Rate (10-30 chars/s); Keyboard Information |
| Network | see below |
| Exit | Save Changes and Exit, Discard Changes and Exit, Discard Changes, Load Setup Defaults |

Keys: arrows, Tab, Enter, +/-, F1 general help, F9 setup defaults, F10 save and exit,
Esc exit without saving. Every item has its own help text on the right of the screen.
*Save Changes and Exit* saves the settings and restarts the board; *Discard Changes and Exit*
leaves SETUP and the boot goes on.

Defaults: boot order C: then D:, POST wait 1 s, USB detection 2.5 s, Quick Boot off, Startup
Files on, Num Lock on, delay 500 ms, rate 30 chars/s, Ethernet on, SSH server on, NTP on,
time zone Central Europe, text mode 80x25, DHCP.

### Network page

| Item | Meaning |
|---|---|
| Ethernet | the Ethernet port; Disabled saves about 50 KB of internal RAM |
| SSH File Server | SFTP and SCP on port 22, user `p4dos`, drives `/C` and `/D` (see [SSH server](#ssh-server-sftp-and-scp)) |
| Internet Time (NTP) | sets the clock from `pool.ntp.org` when the network is up, then every hour |
| IP Address Mode | DHCP (address from the router) or Static (the four items below) |
| Static IP Address, Static Netmask, Static Gateway, Static DNS Server | the static settings; defaults 192.168.1.119, 255.255.255.0, 192.168.1.1, 192.168.1.1 |
| SSH Password | sets the password of the user `p4dos` (until set: `p4dos`); saved with the settings |
| Network Status | Link, IP Address, Netmask, Gateway, MAC Address, SSH Login, Internet Time (read only) |

In an IP address field, Tab, Enter or `.` move to the next number, digits type it (three
digits move on), +/- change it, Backspace removes a digit. A static setting whose address or
netmask starts with 0 falls back to DHCP. `IPCONFIG /STATIC` and `IPCONFIG /DHCP` in P4-DOS
change the same settings at once, without a restart (API 12, `net_config`).

## The BIOS monitor

A minimal command line in flash (`bios/main/monitor.c`), usable without a system on disk. It
opens with ESC during the POST, from the *Non-System disk* message, or after the kernel ends.
The prompt is `MON C:\> ` (the current directory).

| Command | Effect |
|---|---|
| `HELP`, `?` | list of the commands |
| `BOOT` | leave the monitor and start the system from disk |
| `RUN file.elf [args]` | run a program (at most two arguments); prints `[exit code n]` |
| `DIR [path]` | list a directory |
| `CD path`, `C:`, `D:` | change directory or drive |
| `DEL file` | delete a file |
| `RECV path size` | receive a file over the serial port (see below) |
| `KEYB UK\|IT\|US` | keyboard layout |
| `SETUP` | BIOS SETUP |
| `KBDINFO` | keyboard and USB statistics |
| `REBOOT` | restart the board |

### RECV: receiving a file over the serial port

`RECV path size` receives `size` bytes encoded in base64 and writes them to `path`:

1. The monitor turns off the serial echo and answers `READY`.
2. The sender sends the base64 text in lines ending with CR. After every 16 lines the monitor
   sends `#` (flow control: the sender waits for it). Newlines and `=` padding are ignored.
3. When all `size` bytes have arrived, the monitor creates the missing directories of `path`,
   writes the file (created or truncated) and answers `OK xxxxxxxx`, the CRC-32 of the data
   in hex, or `ERR message`.
4. ESC aborts (`ERR aborted`); 5 s without a character gives `ERR timeout`.

The file is held in PSRAM until it is complete.

### p4upload.py

`tools/p4upload.py` (needs `pyserial`) uses the monitor to install files without moving the
SD card:

```
python tools/p4upload.py PORT local remote [local remote ...] [--boot]
python tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' --boot
```

It opens the port at 115200 baud and resets the board (RTS pulse with DTR low), waits for
the POST prompt (*ESC for the BIOS monitor*), sends ESC, waits for the `MON ...>` prompt, and
for each pair of arguments sends `recv remote size`, the data in 76-character base64 lines
with the `#` flow control, and compares the `OK` CRC-32 with its own. It stops with an error
if they differ. With `--boot` it sends `boot` at the end.

## Serial console

The USB-C port is a serial console at 115200 baud. Everything written to the screen goes to
the serial port too, with ANSI colours and CP437 converted to UTF-8. Keys typed on the
serial terminal enter the same queue as the USB keyboard (ANSI sequences and UTF-8 are
translated into P4-DOS key codes). So a program can be started from a PC by writing its name
and CR at the `C:\>` prompt.

Special characters from the serial terminal:

| Key | Effect |
|---|---|
| Ctrl+C three times within one second | stops the foreground program (like Ctrl+Break) |
| Ctrl+] | screenshot (like Print Screen) |
| Ctrl+\\ | keyboard/USB diagnostics dump (serial only) |
| Esc + letter | Alt+letter |
| xterm sequences with modifiers (`ESC [ 1 ; 2 A` = Shift+Up, `ESC [ 15 ; 5 ~` = Ctrl+F5) | the same codes as the USB keyboard |

`p4upload.py` resets the board through the port's RTS line; a terminal should leave DTR and
RTS idle to avoid resetting it.

## Console

`bios/main/console.c`. Code page 437 text on HDMI and, at the same time, on the serial port.

| Mode | Cells | Font |
|---|---|---|
| 0: 80×25 | 16×28 | VGA 8x16 drawn large (default) |
| 1: 160×45 | 8×16 | VGA 8x16 |
| 2: 160×60 | 8×12 | 8x12 derived from the VGA 8x16 (`font_8x12.c`) |
| 3: 160×80 | 8×9 | 8x8 derived from the VGA 8x16 (`font_8x8.c`), one blank line between rows |

The boot mode is chosen in SETUP (Main, Text Mode); `MODE` in P4-DOS changes it until the next
reset; programs use `con_mode` and `con_size`.

A render task on core 0 (priority 3) redraws only the cells that changed. Scrolling one line
moves the frame buffer up with DMA (`esp_async_memcpy`, PSRAM to PSRAM) and draws only the new
line, so heavy printing does not take CPU time from the program core. Without DMA the whole
screen is redrawn.

The `\a` character beeps (880 Hz). **Print Screen** (Ctrl+] from the serial port) saves the
screen, text or graphics, to `C:\SCREEN\SHOTnnnn.JPG`; a short high beep (1500 Hz) confirms the
file was written. No beep means it failed (for example, not enough free PSRAM: it needs a
2.7 MB block).

## Keyboard and mouse

`bios/main/kbd.c`, `usb_hid.c`, `mouse.c`. Full- and low-speed USB keyboards, also behind a
hub (TinyUSB, the same host as the flash drive). Layouts UK, IT and US; Caps, Num and Scroll
Lock with their LEDs; adjustable typematic delay and rate. Keys are returned as CP437
characters 0x01-0xFF or as 0x100 + PC scan code (arrows, F1-F12, ...). Shift, Ctrl and left Alt
with the function keys, Ctrl with the movement keys and Alt with letters and digits give the
extended PC BIOS codes (table in [API.md](API.md#key-codes)). Each key travels in the queue
with the modifiers held; `con_getkey` returns the code and keeps the modifiers for
`con_key_mods` (API 6). `kbd.c` also keeps the state of the USB keys for `kbd_state` (API 9).

The USB stack handles keyboards that split their 8-byte report in two packets, and lost
release reports (keys are released, modifiers kept), so keys do not stay down.

Mouse: on connection `usb_hid.c` reads the report descriptor (position of X, Y, wheel and
buttons 1-3, with or without report ID) and switches the mouse to report protocol; if the
descriptor cannot be read, the mouse stays in boot protocol (buttons and movement, no wheel).
The pointer moves in screen pixels (1280×720): half speed for slow movements (precise on the
16×28 text cells), up to 1.5× for fast ones. In text mode the console draws the cell under the
pointer in inverted colours if the program asks for it. Events enter the key queue as
`P4DOS_KEY_MOUSE` (API 7, see [API.md](API.md#mouse-api-7)); movements are merged into one; the
BIOS recognises double clicks. `exec` saves and restores the caller's mouse setting.

Special keys: Ctrl+Alt+Del restarts; **Ctrl+Break** stops the foreground program (from the
serial port: Ctrl+C three times within a second); Print Screen saves the screen.

## Drives and files

`bios/main/disk.c`, `sdcard.c`, `dosfs.c`. C: is the microSD card, D: the USB flash drive
(mounted automatically when inserted). FAT12, FAT16 and FAT32 (no exFAT), long names, names
case-insensitive. Each drive has its own current directory, as in DOS. Details are in
[OS.md](OS.md#drives-and-file-system) and [API.md](API.md#files).

## Programs and processes

`bios/main/loader.c`. A program is an ELF32 RISC-V executable (`ET_EXEC`, `EM_RISCV`) linked at
address 0 with its relocations kept and a `.note.p4dos` section (minimum API version, stack,
flags). The loader:

1. checks the ELF header and the note; a program that needs a newer API is refused with
   *Program needs API version n (this BIOS has m)*;
2. copies the `PT_LOAD` segments into PSRAM, re-applies the absolute relocations for the load
   address (`R_RISCV_32`, `HI20`, `LO12_I`, `LO12_S`; PC-relative ones need nothing), writes the
   image back to memory and drops stale cache lines;
3. creates a task on core 1, at the caller's priority, with the stack the note asks for: 32 KB
   by default, clamped to 8 KB-4 MB; stacks up to 32 KB go to internal RAM when there is room,
   others to PSRAM;
4. calls `_start(api, argc, argv)` with `argv[0]` set to the program's full path;
5. blocks the caller until the program ends (DOS model: one program in the foreground, nested
   `exec` allowed). The child inherits its caller's standard handles 0-2;
6. at the end closes graphics mode, stops the program's sounds, music, sockets and MIDI reader,
   frees its memory, and closes the files and directories it left open. Exit codes are 0-255.

The audio callback (API 11) is a second task of the program, on core 1 at priority 6, with a
16 KB stack in internal RAM: the mixer wakes it after each block and it calls the program's
callback until the stream holds about 12 ms of sound. It is stopped before the streams are
closed and the memory freed.

A fuller description of loading is in [OS.md](OS.md#loading-and-relocating-programs).

### Protection

| Event | Result |
|---|---|
| exception in the program's code (bad pointer, illegal instruction, jump out of the code) | message with the place (`crash.ELF+0x2b6`), exit code 255 |
| stack overflow | caught by the hardware stack guard (`Stack overflow at ...`), code 255 |
| Ctrl+Break / Ctrl+C three times | `^Break - X stopped`, code 254 (refused while the program is inside a BIOS call: press a key or try again) |
| exception or stack overflow in the audio callback | the audio task stops and the program ends with code 255 |
| exception inside a BIOS call made by the program (a bad pointer passed to the API, for example `f_read` into an invalid buffer) | `X crashed: Store access fault in a BIOS call near X+0x492, address 0x00000010 (BIOS pc 0x4ff09ea4)`, code 255 |

**Faults inside BIOS calls.** The program is ended where the BIOS code faulted, when that is
safe: in the program's own task, not inside an interrupt, with interrupts enabled (no critical
section or spinlock held) and the scheduler running. The mutexes the program's task holds at
that moment (console, file system, memory lists...) are given back first: every take and give
of a mutex by a program's task is tracked (`loader.c`, `-Wl,--wrap` of the FreeRTOS queue
functions, up to 8 at a time). Otherwise, as before, the board restarts with the ESP-IDF panic
report. The place given is the nearest return address into the program found on its stack:
the call itself or one just before it (the BIOS has no frame pointers). The BIOS operation is
left half done: a file being written may be incomplete.

Not covered (the board restarts): a stray write into valid BIOS memory (programs run in
machine mode, without PMP isolation), a stack overflow inside a BIOS call, any fault inside a
BIOS call made by the audio callback, and a fault while the BIOS holds a spinlock or has
interrupts disabled. The kernel itself cannot be stopped.

## Graphics, images, sound

- **Graphics** (`gfx.c`): surfaces in PSRAM, 128-byte aligned; the program's screen is scaled to
  1280×720 by the PPA into one of three frame buffers and shown from the next vertical blank
  (no tearing, 60 fps at most). `P4DOS_GFX_DIRECT` draws straight into display memory.
- **Images** (`img.c`): baseline JPEG with the hardware decoder, PNG with the chip ROM's
  inflate, BMP; saving to JPEG (hardware encoder) or BMP.
- **Sound** (`snd.c`, `snd_dec.c`): a mixer task at 44100 Hz stereo with 32 voices, 4 program
  streams, one background music stream read from disk, and a PC-speaker-like tone. It decodes
  WAV, MP3 (minimp3), Ogg Vorbis (stb_vorbis) and FLAC (dr_flac; more than 2 channels keeps the
  first two). Master volume 80 at boot, on a curve from 1 = -40 dB to 100 = +6 dB of the ES8311
  DAC.

The API is in [API.md](API.md#graphics-api-3).

## MIDI

`midi.c` uses TinyUSB's MIDI host driver (up to 4 devices, `CFG_TUH_MIDI 4`). Everything runs in
the USB task:

- **input**: each 4-byte USB-MIDI packet becomes a `p4dos_midi_t` in a ring of 1024 messages,
  with arrival time, port and cable. The length comes from the status byte (SysEx: from the
  CIN). Packets whose CIN does not match the status byte are dropped. A full ring drops new
  messages;
- **output**: `midi_write` puts bytes into a 1 KB ring per port, which the USB task passes to
  TinyUSB;
- **name**: on connection the BIOS asks for the product string; until it arrives the name is
  `USB MIDI vid:pid`.

The ring has one reader at a time: the first `midi_read` of a program drops what came before,
and the end of the program frees the reader.

The bundled DWC2 host driver has P4-DOS changes for full- and low-speed devices behind a
high-speed hub (split transactions): NAK throttling of idle bulk IN endpoints, scheduling of
periodic start splits early in the frame, MDATA continuation and retry of complete splits.
Ctrl+\\ on the serial port prints the USB and MIDI statistics.

## Network

`bios/main/net.c`. Ethernet with DHCP, or with the static address of SETUP (applied before the
link comes up and again at every cable connection; `net_config`, API 12, changes it without a
restart). With the network up, the clock is set from `pool.ntp.org` at boot and then every hour
(if Internet Time is enabled). The clock counts UTC; the SETUP time zone gives local time. The
board has no battery: the clock survives a reset but not a power-off.

`IPCONFIG` in P4-DOS shows link, address source, address, netmask, gateway, DNS, MAC, internet
time and SSH server state.

Network API for programs (API 8, `bios/main/netapi.c`): DNS with lwIP's `getaddrinfo`, ping with
a raw ICMP socket, lwIP TCP/UDP sockets in a table of 8 with their owner process (closed when the
program ends). Every wait inside the BIOS is a `select` in 100 ms steps that checks for
Ctrl+Break. TCP window 32 KB. No TLS.

## SSH server (SFTP and SCP)

`bios/components/wolfssh_server` (wolfSSH 1.4.20 and wolfCrypt from wolfSSL 5.8.2, both GPLv3).
The server accepts only SFTP and SCP; there is no shell.

| | |
|---|---|
| Port | 22 |
| User | `p4dos` |
| Password | `p4dos` until one is set in SETUP > Network > SSH Password |
| Authentication | password only |
| Host key | ECDSA P-256, generated at the first start and kept in the NVS |
| Sessions | one at a time (a second client waits) |
| Banner | `P4-DOS: drives /C (microSD) and /D (USB), e.g. /C/P4DOS/BIN` |

The address comes from DHCP or SETUP; `IPCONFIG` shows it.

**Paths.** The drives are `/C` and `/D` (also `C:/...`, `c:\...`, `D:/...`). `/` is a virtual
directory listing the drives. A path without a drive (`/P4DOS/BIN`) is on C:, so a folder named
`C` or `D` at the root of the SD card cannot be reached by name. SFTP sessions start in `/C`.
Programs go to `/C/P4DOS/BIN`.

```
scp HELLO.ELF p4dos@192.168.1.103:/C/P4DOS/BIN/
sftp p4dos@192.168.1.103
scp p4dos@192.168.1.103:D:/data.bin .
```

**SCP.** Legacy SCP (`scp -O`) uploads files and directories (`-r`); it cannot download (the
server answers *download not supported, use sftp*). OpenSSH 9 and later use the SFTP protocol
for `scp` by default, which can download.

Speed: about 1 MB/s to the SD card, 1.4 MB/s writing and 1.6 MB/s reading on the USB drive.

**Known limitations**

- `ls -l` in `sftp` shows only the names (no dates or permissions).

## NVS (stored settings)

Everything lives in the `nvs` partition (0x9000, 24 KB), namespace `bios`:

| Key | Type | Content |
|---|---|---|
| `setup` | blob | the SETUP record (`bios_setup_t`, version 1) |
| `keyb` | u8 | the keyboard layout (set from SETUP, `KEYB` or `kbd_layout`) |
| `sshpass` | string | the SSH password (absent: `p4dos`) |
| `sshkey` | blob | the SSH host key, DER (generated when absent) |

A `setup` record shorter than the current one (from an older BIOS) keeps the defaults of the
fields added since. Values out of range are replaced by their defaults. Writing the NVS
disables the flash cache, so the writer's stack must be in internal RAM: `bios_flash_call` runs
the write in a short task with an internal stack when the caller (a program such as
`IPCONFIG /STATIC` or `KEYB`) has its stack in PSRAM.

Erasing the flash (`idf.py erase-flash`) resets all of these, including the host key: SSH
clients will then warn about a changed host key.

## Environment variables set by the BIOS

| Variable | Meaning |
|---|---|
| `COMSPEC` | the kernel's path, for example `C:\P4DOS\KERNEL.ELF` |
| `P4BOOT` | `CLEAN` (F5, or Startup Files disabled in SETUP) or `STEP` (F8) |

## Sources

| File | Content |
|---|---|
| `main.c` | POST, boot order |
| `console.c`, `font_*.c` | text console, fonts |
| `kbd.c`, `usb_hid.c` | keyboard, USB HID |
| `mouse.c` | mouse |
| `midi.c` | USB MIDI (API 10) |
| `disk.c`, `sdcard.c`, `dosfs.c` | drives and DOS file services |
| `loader.c` | ELF loader, processes, protection |
| `api.c` | the API table |
| `gfx.c`, `img.c` | graphics and images |
| `snd.c`, `snd_dec.c`, `third_party/` | sound and decoders |
| `net.c` | Ethernet, NTP |
| `netapi.c` | DNS, ping and sockets for programs (API 8) |
| `setup.c` | SETUP, NVS settings |
| `monitor.c` | monitor |
| `components/wolfssh_server` | SSH server |

## Building and flashing

ESP-IDF 6.1.1 with the ESP32-P4 target. From an ESP-IDF shell:

```
cd bios
idf.py -p PORT build flash
```

On Windows from Git Bash, the ESP-IDF PowerShell environment can be loaded in one line
(adjust the paths):

```
MSYSTEM= powershell -NoProfile -ExecutionPolicy Bypass -Command 'Remove-Item env:MSYSTEM -ErrorAction SilentlyContinue; . C:\esp\v6.1.1\esp-idf\export.ps1 *> $null; Set-Location <repo>\bios; idf.py -p COM7 build flash'
```

The kernel and the programs are built with the SDK ([API.md](API.md#building-a-program)) and
copied to the disk over SFTP/SCP, with `p4upload.py`, or by moving the card.
