# P4-DOS API (version 12)

Reference for writing P4-DOS programs. The only header is `sdk/include/p4dos.h`. The BIOS
passes every program a pointer to the API table, `p4dos_api_t`; the SDK's crt0 keeps it in the
global `p4dos_api`. The BIOS is described in [BIOS.md](BIOS.md), the shell in [OS.md](OS.md).

## Contents

- [API versions](#api-versions)
- [ABI rules](#abi-rules)
- [Writing a program](#writing-a-program)
- [Building a program](#building-a-program)
- [Loading a program onto the board](#loading-a-program-onto-the-board)
- [The table header](#the-table-header)
- [Console](#console)
- [Key codes](#key-codes)
- [Mouse (API 7)](#mouse-api-7)
- [Files](#files)
- [Directories, drives, paths](#directories-drives-paths)
- [Memory](#memory)
- [Time](#time)
- [Programs and system](#programs-and-system)
- [Keyboard](#keyboard)
- [Network information (API 2, 12)](#network-information-api-2-12)
- [Graphics (API 3)](#graphics-api-3)
- [Images (API 3)](#images-api-3)
- [Sound (API 3)](#sound-api-3)
- [Games (API 9)](#games-api-9)
- [MIDI (API 10)](#midi-api-10)
- [Network sockets (API 8)](#network-sockets-api-8)
- [Errors](#errors)
- [Limits](#limits)
- [Examples in the repository](#examples-in-the-repository)

## API versions

`P4DOS_API_VERSION` in the header is 12.

| Version | Added |
|---|---|
| 1 | console, files, directories, drives, memory, time, programs, environment, keyboard |
| 2 | `net_info`, `con_mode` |
| 3 | graphics, images, sound |
| 4 | `f_redirect` (standard handles, the shell's redirection and pipes) |
| 5 | `f_chmod`, `f_utime` (file attributes and dates) |
| 6 | `con_key_mods` and key codes with Shift, Ctrl, Alt |
| 7 | mouse: `mouse_mode`, `mouse_get`, `mouse_event`, `mouse_set`, `P4DOS_KEY_MOUSE` |
| 8 | network: `net_resolve`, `net_ping`, `net_dns`, TCP/UDP sockets `sock_*` |
| 9 | games: `kbd_state`, `snd_music_volume`, `snd_pause`; FLAC sounds and music |
| 10 | USB MIDI: `midi_info`, `midi_read`, `midi_write`; `snd_stream_queued` |
| 11 | audio callback: `snd_audio_start`, `snd_audio_stop` |
| 12 | static network address: `net_config` |

## ABI rules

- The table only grows at the end: no slot is ever moved, removed or changed.
- Structures crossing the boundary start with `uint32_t size` (set it to `sizeof(...)`) and only
  grow at the end.
- Errors are negative errno values (`-P4DOS_ENOENT`, ...); success is >= 0. `strerror(-r)` gives
  the text.
- The program's note (`.note.p4dos`) gives the minimum API version it needs: the loader refuses
  to start it on an older BIOS (*Program needs API version ...*). Both crt0's default note and
  `P4DOS_PROGRAM` use `P4DOS_API_VERSION`, the version of the SDK the program was built with: a
  program built with SDK 6 needs a BIOS with API 6 or later. `p4dos_api->version` is the
  version of the BIOS it runs on; a program that wants to run on older BIOSes checks it before
  calling newer slots.

## Writing a program

```c
#include <stdio.h>
#include "p4dos.h"

int main(int argc, char **argv)
{
	printf("Hello from %s\n", argv[0]);
	p4dos_api->con_setattr(P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE));
	printf("press a key\n");
	p4dos_api->con_getkey();
	return 0;
}
```

**Entry.** The loader calls `_start(api, argc, argv)` from the SDK's crt0
(`sdk/crt/crt0.c`). crt0 stores `api` in `p4dos_api`, checks the table's magic, makes `stdout`
unbuffered (so text reaches the console before a following `con_setattr` or `con_gotoxy`),
registers the destructors with `atexit`, runs the constructors, and calls `main()`. The value
`main` returns, or the argument of `exit()`, is the exit code (0-255) returned to whoever ran
the program with `exec`; the shell puts it in `ERRORLEVEL`. `argv[0]` is the program's full path.

**C library.** newlib-nano is linked statically. Its system calls go through the API
(`sdk/crt/syscalls.c`): `open`/`read`/`write`/`lseek`/`close`/`stat`/`fstat`/`isatty`/
`unlink`/`rename`/`mkdir`/`rmdir`/`chdir`/`getcwd` use the file API, `malloc`/`free`/
`realloc`/`calloc`/`memalign` use `mem_alloc` (PSRAM), `gettimeofday`/`time` the clock,
`_exit` the `exit` slot. `printf` with `%f` is linked in. `opendir` is not available: use
`d_open`. C++ sources (`.cpp`, `.cc`, `.cxx`) are built with `-fno-exceptions -fno-rtti`.

### P4DOS_PROGRAM()

```c
P4DOS_PROGRAM(stack_bytes, flags);   /* once, in one source file */
```

Declares the program's note in section `.note.p4dos`: `P4DOS_PROG_MAGIC`, `P4DOS_API_VERSION`,
the stack size and the flags (`p4dos_prog_note_t`). The linker script puts it before crt0's
default note (`.note.p4dos.default`: 32 KB stack, no flags), so the loader finds it first. It
is only needed to change the stack:

```c
P4DOS_PROGRAM(256 * 1024, 0);
```

| Field | Meaning |
|---|---|
| `stack_size` | bytes; 0 = default 32 KB. The loader clamps it to 8 KB-4 MB and rounds it to 16 bytes. Up to 32 KB it goes to internal RAM when there is room, otherwise PSRAM |
| `flags` | `P4DOS_PROG_SYSTEM` (0x1) marks the operating system itself (KERNEL.ELF); 0 for ordinary programs |

## Building a program

`sdk/tools/p4cc.py` builds a `.ELF` with ESP-IDF's RISC-V toolchain:

```
python -I sdk/tools/p4cc.py -o OUT.ELF source.c [more.c ...] [-I dir] [-D NAME=1] [-O level] [-l lib] [-v]
python -I sdk/tools/p4cc.py -o build/HELLO.ELF programs/hello/hello.c
```

Use the Python of ESP-IDF's virtual environment (or any Python 3; the script uses only the
standard library).

| Option | Meaning |
|---|---|
| `-o OUT.ELF` | output file (required) |
| `-I dir` | include directory (repeatable) |
| `-D NAME[=value]` | definition (repeatable) |
| `-O level` | optimisation, default `s` (`-O2`, `-O0`...) |
| `-l lib` | extra library (repeatable) |
| `-v` | print the compiler commands |

The compiler is `riscv32-esp-elf-gcc`, found in this order: the `P4CC_GCC` variable, the
newest under `$IDF_TOOLS_PATH/tools/riscv32-esp-elf/` or `~/.espressif/tools/riscv32-esp-elf/`,
then `PATH`. Flags: `-march=rv32imafc_zicsr_zifencei_zaamo_zalrsc -mabi=ilp32f -mcmodel=medany
-mno-relax`, function and data sections, `-std=gnu11` (C++: `gnu++17`). crt0 and syscalls are
compiled with every program. The link uses `-nostartfiles -static -Wl,--emit-relocs
-Wl,--no-relax -Wl,--gc-sections` and the script `sdk/ld/p4dos.ld` (one image at address 0:
note, text, rodata, init/fini arrays, data, bss), then newlib-nano (`-lc_nano -lm_nano -lgcc`,
plus `-lstdc++ -lsupc++` for C++). Debug information is stripped.

On the board the same program can be built with `CC HELLO.C` (TinyCC, see
[OS.md](OS.md#cc-c-compiler)): same format, same API, same libraries.

## Loading a program onto the board

Programs on the `PATH` go to `\P4DOS\BIN` (C: or D:). Three ways:

1. **SSH** (network, see [BIOS.md](BIOS.md#ssh-server-sftp-and-scp)); the board's address is
   shown by `IPCONFIG`:

   ```
   scp -O build/HELLO.ELF p4dos@192.168.1.103:/C/P4DOS/BIN/
   ```

   Use `scp -O` (legacy SCP) when overwriting a file: SFTP does not shorten an existing file
   that is replaced by a shorter one.

2. **Serial port**, through the BIOS monitor (resets the board, CRC-32 checked):

   ```
   python -I tools/p4upload.py COM7 build/HELLO.ELF 'C:\P4DOS\BIN\HELLO.ELF' --boot
   ```

3. Copy the file onto the SD card or the USB flash drive from a PC.

Then type `HELLO` at the `C:\>` prompt (on the keyboard, or on the serial terminal followed by
CR). The shell finds `HELLO.ELF` in the current directory or on the `PATH`.

## The table header

| Field | Meaning |
|---|---|
| `magic` | `P4DOS_API_MAGIC` (0x41443450, "P4DA") |
| `version` | the BIOS's API version |
| `size` | `sizeof(p4dos_api_t)` as built into the BIOS |
| `reserved` | |

## Console

| Function | Description |
|---|---|
| `void con_write(const char *s, uint32_t len)` | writes CP437 text; handles `\n \r \b \t \a`. Always goes to the screen, even with redirected output |
| `int con_getkey(void)` | waits for a key: a CP437 character or 0x100 + scan code (`P4DOS_KEY_*`) |
| `int con_kbhit(void)` | 1 if a key is waiting |
| `void con_clear(void)` | clears the screen with the current attribute |
| `void con_gotoxy(int x, int y)`, `void con_getxy(int *x, int *y)` | cursor position (0-based) |
| `void con_setattr(uint8_t a)`, `uint8_t con_getattr(void)` | colours (see below) |
| `void con_size(int *cols, int *rows)` | size of the text mode |
| `void con_cursor(int visible)` | shows or hides the cursor |
| `int con_readline(char *buf, int max)` | line editor; returns the length, -1 on Ctrl+C |
| `int con_mode(int mode)` (API 2) | sets `P4DOS_MODE_80x25` (0), `_160x45` (1), `_160x60` (2), `_160x80` (3) and clears the screen; -1 only asks. Returns the mode in use, or -1 for an invalid mode |
| `uint32_t con_key_mods(void)` (API 6) | the modifiers held with the last key `con_getkey` returned: `P4DOS_MOD_SHIFT`, `_CTRL`, `_ALT` (left Alt), `_ALTGR` (right Alt); 0 for keys from the serial port |

### Console attributes

An attribute is a byte: bits 0-3 foreground, bits 4-6 background, the 16 CGA colours.
`P4DOS_ATTR(fg, bg)` builds it.

| Value | Colour | Value | Colour |
|---|---|---|---|
| 0 | `P4DOS_BLACK` | 8 | `P4DOS_DARKGRAY` |
| 1 | `P4DOS_BLUE` | 9 | `P4DOS_LIGHTBLUE` |
| 2 | `P4DOS_GREEN` | 10 | `P4DOS_LIGHTGREEN` |
| 3 | `P4DOS_CYAN` | 11 | `P4DOS_LIGHTCYAN` |
| 4 | `P4DOS_RED` | 12 | `P4DOS_LIGHTRED` |
| 5 | `P4DOS_MAGENTA` | 13 | `P4DOS_LIGHTMAGENTA` |
| 6 | `P4DOS_BROWN` | 14 | `P4DOS_YELLOW` |
| 7 | `P4DOS_LIGHTGRAY` | 15 | `P4DOS_WHITE` |

The background uses colours 0-7. On the serial port the attributes become ANSI colours.

## Key codes

Main keys: `P4DOS_KEY_F1`-`F12`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `HOME`, `END`, `PGUP`, `PGDN`,
`INS`, `DEL` (0x100 + PC scan code), and `ESC` (0x1B), `ENTER` (0x0D), `BACKSPACE` (0x08),
`TAB` (0x09).

With modifiers (API 6) the codes are those of the PC BIOS:

| Keys | Code |
|---|---|
| Shift+F1-F12 | `P4DOS_KEY_SHIFT_F(n)` (0x154-0x15D, 0x187, 0x188) |
| Ctrl+F1-F12 | `P4DOS_KEY_CTRL_F(n)` (0x15E-0x167, 0x189, 0x18A) |
| Alt+F1-F12 | `P4DOS_KEY_ALT_F(n)` (0x168-0x171, 0x18B, 0x18C) |
| Ctrl+arrows, Home, End, PgUp, PgDn, Ins, Del, Tab | `P4DOS_KEY_CTRL_LEFT`, `_RIGHT`, `_UP`, `_DOWN`, `_HOME`, `_END`, `_PGUP`, `_PGDN`, `_INS`, `_DEL`, `_TAB` |
| Shift+Tab | `P4DOS_KEY_SHIFT_TAB` (0x10F) |
| Alt+letter | 0x100 + the letter's PC scan code (Alt+X = 0x12D) |
| Alt+1-9, 0 | 0x178-0x181 |
| a mouse event (API 7) | `P4DOS_KEY_MOUSE` (0x1E0) |

Shift with the arrows, Home, End, PgUp and PgDn gives the plain key: to select text, check
`con_key_mods() & P4DOS_MOD_SHIFT`. Ctrl+Enter is also Enter with `P4DOS_MOD_CTRL`.
Ctrl+letter stays the character 1-26. From the serial port the modifiers come from xterm
sequences (`ESC [ 1 ; m X`), and Esc + letter counts as Alt+letter.

## Mouse (API 7)

The USB mouse moves a pointer on the screen (pixel coordinates 1280×720). Events arrive in the
same queue as keys: with `mouse_mode` a program picks which ones it wants, and `con_getkey`
returns `P4DOS_KEY_MOUSE` (0x1E0) for each; `mouse_event` says which. A program starts with no
events (`mouse_mode(0)`): a program that does not use the mouse sees nothing. When a program run
with `exec` ends, its caller gets its own setting back.

| Function | Description |
|---|---|
| `uint32_t mouse_mode(uint32_t flags)` | `P4DOS_MOUSE_BUTTONS` (presses, releases, wheel), `_MOVE` (when the pointer reaches another text cell), `_PIXEL` (every movement, for graphics), `_CURSOR` (show the pointer in text mode: the cell in inverted colours); returns the previous flags |
| `int mouse_event(p4dos_mouse_t *m)` | the event of the last `P4DOS_KEY_MOUSE` |
| `int mouse_get(p4dos_mouse_t *m)` | the state now; returns 1 if a mouse is connected |
| `void mouse_set(int x, int y)` | moves the pointer (pixels) |

`p4dos_mouse_t` (set `size = sizeof`): `type` (`P4DOS_MOUSE_EV_DOWN`, `_UP`, `_MOVE`, `_WHEEL`;
0 for `mouse_get`), `x`, `y` (pixels, 0-1279 and 0-719), `col`, `row` (the text cell),
`buttons` (held: `P4DOS_MOUSE_LEFT`, `_RIGHT`, `_MIDDLE`), `button` (the one pressed or released),
`wheel` (steps, > 0 away from the user, i.e. scroll up), `clicks` (2 for a double click, within
400 ms in the same cell), `mods` (`P4DOS_MOD_*` held), `present`.

Movements do not pile up: at most one is in the queue, and it gives the position at the time it
is read.

```c
p4dos_api->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_CURSOR);
for (;;) {
	int k = p4dos_api->con_getkey();
	if (k == P4DOS_KEY_MOUSE) {
		p4dos_mouse_t m = { .size = sizeof(m) };
		p4dos_api->mouse_event(&m);
		if (m.type == P4DOS_MOUSE_EV_DOWN && m.clicks == 2)
			open_item(m.col, m.row);
	}
}
```

## Files

Handles 0, 1 and 2 are stdin, stdout and stderr; opened files have handles >= 3. Paths are DOS
style (`C:\DIR\FILE.TXT`, `\DIR`, `FILE.TXT`, `..\X`) or with `/`; names are case-insensitive.

| Function | Description |
|---|---|
| `int f_open(const char *path, int flags)` | `P4DOS_O_RDONLY`, `_WRONLY`, `_RDWR`, `_APPEND`, `_CREAT`, `_TRUNC`, `_EXCL` (newlib's values); returns the handle |
| `int f_close(int fd)` | |
| `int32_t f_read(int fd, void *buf, uint32_t n)`, `int32_t f_write(int fd, const void *buf, uint32_t n)` | bytes read or written; 0 at end of file |
| `int32_t f_lseek(int fd, int32_t off, int whence)` | `P4DOS_SEEK_SET`, `_CUR`, `_END`; `-ESPIPE` on the console and NUL |
| `int f_stat(const char *path, p4dos_stat_t *st)`, `int f_fstat(int fd, p4dos_stat_t *st)` | `p4dos_stat_t`: `attr`, `file_size`, `mtime` (local time, seconds since 1970) |
| `int f_unlink(path)`, `int f_rename(from, to)`, `int f_mkdir(path)`, `int f_rmdir(path)` | |
| `int f_sync(int fd)` | writes pending data to disk |
| `int f_redirect(int std, int fd)` (API 4) | see [Standard handles](#standard-handles-api-4) |
| `int f_chmod(const char *path, uint32_t attr, uint32_t mask)` (API 5) | sets the attributes in `mask` (`RDONLY`, `HIDDEN`, `SYSTEM`, `ARCHIVE`) to their values in `attr`; the others stay. Works on files and directories, not on the root |
| `int f_utime(const char *path, int64_t mtime)` (API 5) | sets the modification time (local time, seconds since 1970, as `f_stat` gives it); years 1980-2107 |

Attributes: `P4DOS_ATTR_RDONLY` (0x01), `HIDDEN` (0x02), `SYSTEM` (0x04), `DIR` (0x10),
`ARCHIVE` (0x20), and `DEVICE` (0x40) for a standard handle that is the console or NUL. A
read-only file cannot be opened for writing or deleted (`-EACCES`): first remove the attribute
with `f_chmod(path, 0, P4DOS_ATTR_RDONLY)`.

### Standard handles (API 4)

Each process has its own handles 0, 1 and 2, inherited from its caller at `exec`.
`f_redirect(std, fd)` points handle `std` to an open file (fd >= 3), to `P4DOS_STD_CON` (the
console) or to `P4DOS_STD_NUL` (writes vanish, reads give end of file), and returns the previous
setting. `P4DOS_STD_QUERY` only asks. The file still belongs to the process that opened it: close
it after putting the handle back.

```c
int fd = p4dos_api->f_open("LOG.TXT", P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
fflush(stdout);
int old = p4dos_api->f_redirect(1, fd);
p4dos_api->exec("C:\\P4DOS\\BIN\\HELLO.ELF", 1, (char *[]){ "HELLO", NULL });
p4dos_api->f_redirect(1, old);
p4dos_api->f_close(fd);
```

With newlib, `isatty(1)` is 0 when stdout is redirected. A pause or prompt that must be seen on
screen even with redirected output uses `con_write`.

## Directories, drives, paths

| Function | Description |
|---|---|
| `int d_open(const char *path)`, `int d_read(int dh, p4dos_dirent_t *e)`, `int d_close(int dh)` | list a directory; `d_read` gives 1 per entry, 0 at the end. `p4dos_dirent_t`: `attr`, `file_size`, `mtime`, `name[256]` |
| `int drv_get(void)`, `int drv_set(int letter)` | current drive (`'C'`, `'D'`) |
| `int drv_info(int letter, p4dos_drive_info_t *info)` | `present`, `total_bytes`, `free_bytes`, `label`, `fs_type` (`FAT12`, `FAT16`, `FAT32`) |
| `int dir_get(int letter, char *buf, uint32_t max)` | current directory of the drive (0 = current drive), for example `C:\DIR` |
| `int dir_set(const char *path)` | changes directory (and drive, if given) |
| `int path_full(const char *path, char *buf, uint32_t max)` | canonical full path `C:\A\B.TXT` |

## Memory

| Function | Description |
|---|---|
| `void *mem_alloc(uint32_t size)`, `void mem_free(void *p)`, `void *mem_realloc(void *p, uint32_t size)` | PSRAM, freed automatically when the program ends |
| `int mem_info(p4dos_mem_info_t *info)` | internal RAM and PSRAM: `internal_free`, `internal_total`, `psram_free`, `psram_total`, `psram_largest` |

## Time

| Function | Description |
|---|---|
| `uint32_t time_ms(void)`, `uint64_t time_us(void)` | since boot |
| `void delay_ms(uint32_t ms)` | waits without using the CPU |
| `int time_get(p4dos_time_t *t)`, `int time_set(const p4dos_time_t *t)` | local date and time (`year`, `month`, `day`, `hour`, `minute`, `second`, `weekday` with 0 = Sunday) |

## Programs and system

| Function | Description |
|---|---|
| `int exec(const char *path, int argc, char **argv)` | runs a `.ELF` and waits for its end; returns the exit code (255 crash, 254 Ctrl+Break) or a negative error. The child gets `argv[0]` = its full path, then `argv[1..]` |
| `void exit(int code)` | ends the program (the C `exit()` also runs `atexit` and destructors) |
| `const char *env_get(const char *name)`, `int env_set(const char *name, const char *value)` | environment (`value` NULL removes the variable) |
| `int env_list(int i, char *buf, uint32_t max)` | entry i as `NAME=value`; 0 past the end |
| `void reboot(void)` | restarts the board |
| `int sysinfo(p4dos_sysinfo_t *si)` | `api_version`, `bios_version`, `board`, `cpu_mhz`, `cores`, `chip_revision` (103 = v1.3), `boot_drive` |
| `const char *strerror(int err)` | text of an error (err > 0) |

## Keyboard

| Function | Description |
|---|---|
| `int kbd_layout(const char *name)` | sets the layout `UK` (also `GB`), `IT` or `US`, case-insensitive, and saves it in the NVS; `-P4DOS_EINVAL` for an unknown name |
| `const char *kbd_layout_name(void)` | the layout in use |

## Network information (API 2, 12)

| Function | Description |
|---|---|
| `int net_info(p4dos_net_info_t *ni)` (API 2) | `flags` (`P4DOS_NET_ENABLED`, `_LINK`, `_IP`, `_SSH`, `_TIME`), `speed_mbps` (10/100, 0 without link), `ip`, `netmask`, `gateway`, `mac` (strings), `ssh_sessions` (SSH sessions ended since boot) |
| `int net_config(p4dos_net_config_t *nc, int set)` (API 12) | address settings: `set` 0 reads them into `nc`; 1 saves them in SETUP (NVS) and uses them at once (static address set, or DHCP asked again). `p4dos_net_config_t`: `size`, `ip_static` (0 DHCP, 1 static), `ip`, `netmask`, `gateway`, `dns` (4 bytes each, most significant first). `-P4DOS_EINVAL` for an invalid address, `-P4DOS_EIO` if the NVS cannot be written. Used by `IPCONFIG /STATIC` and `/DHCP` |

## Graphics (API 3)

The program draws into *surfaces* (pictures in memory) and shows one of them, the screen
surface, with `gfx_present`: the PPA scales it to the 1280×720 HDMI output.

`p4dos_surface_t`: `w`, `h`, `stride` (bytes per row), `format`, `pixels` (writable), `palette`
(I8: 256 colours `0x00RRGGBB`, writable), clip rectangle `clip_x/y/w/h`.

| Format | Pixel |
|---|---|
| `P4DOS_PIX_I8` (1) | 1 byte, palette index |
| `P4DOS_PIX_RGB565` (2) | `uint16_t` |
| `P4DOS_PIX_RGB888` (3) | 3 bytes: blue, green, red (the display's format) |
| `P4DOS_PIX_ARGB8888` (4) | `uint32_t 0xAARRGGBB`, alpha 255 = opaque |

Colours are written `P4DOS_RGB(r, g, b)` or `P4DOS_RGBA(r, g, b, a)`; on I8 surfaces they are
palette indices.

| Function | Description |
|---|---|
| `p4dos_surface_t *gfx_open(int w, int h, int format, uint32_t flags)` | graphics mode with a w×h screen surface (0, 0 = 1280×720); NULL if not possible. Calling it again changes the mode |
| `void gfx_close(void)` | back to text (also when the program ends) |
| `uint32_t gfx_present(void)` | shows the screen from the next vertical blank; returns the frame number. Waits only while the previous picture is still being put on screen |
| `uint32_t gfx_vsync(void)` | waits for the next vertical blank; frame number |
| `p4dos_surface_t *gfx_new(int w, int h, int format)`, `void gfx_free(p4dos_surface_t *s)` | off-screen surface, cleared to 0 |
| `gfx_fill(s, x, y, w, h, color)`, `gfx_pixel(s, x, y, color)`, `gfx_getpixel(s, x, y)` | fill (PPA for large blocks) and single pixels |
| `gfx_line(s, x0, y0, x1, y1, color)`, `gfx_rect(s, x, y, w, h, color)`, `gfx_circle(s, cx, cy, r, color, filled)` | primitives |
| `int gfx_text(s, x, y, text, fg, bg, font)` | CP437 text; `font` = `P4DOS_FONT_8x8/8x12/8x16` \| `P4DOS_TEXT_SCALE(n)` (1-15) \| `P4DOS_TEXT_BG`; returns the width drawn |
| `gfx_blit(dst, dx, dy, src, sx, sy, w, h, flags, key)` | copy with format conversion: `P4DOS_BLIT_KEY` (pixels equal to `key` are transparent), `FLIPX`, `FLIPY`, `ALPHA` (ARGB8888 source blended by its alpha) |
| `int gfx_stretch(dst, dx, dy, dw, dh, src, sx, sy, sw, sh, flags)` | hardware scale from 1/16 to 255 times, `P4DOS_BLIT_ROT90/180/270`, `FLIPX/Y`; I8 is not accepted as destination |
| `int gfx_blend(dst, dx, dy, src, sx, sy, w, h, alpha)` | hardware alpha blend of an ARGB8888 source: its alpha times `alpha`/255 |

`gfx_open` flags:

| Flag | Effect |
|---|---|
| (none) | square pixels, black bars |
| `P4DOS_GFX_STRETCH` | fill the whole screen |
| `P4DOS_GFX_INTEGER` | whole scale factors only: sharp pixels, wider borders |
| `P4DOS_GFX_ROT90/180/270` | picture turned (90 = counter-clockwise) |
| `P4DOS_GFX_DIRECT` | 1280×720 RGB888 only: draw into display memory. After `gfx_present`, `pixels` points to another buffer holding an older frame: redraw everything |

```c
p4dos_surface_t *scr = p4dos_api->gfx_open(320, 240, P4DOS_PIX_RGB565, 0);
for (int f = 0; !p4dos_api->con_kbhit(); f++) {
	p4dos_api->gfx_fill(scr, 0, 0, 320, 240, P4DOS_RGB(0, 0, 64));
	p4dos_api->gfx_circle(scr, f % 320, 120, 20, P4DOS_RGB(255, 255, 0), 1);
	p4dos_api->gfx_present();
}
p4dos_api->gfx_close();
```

The PPA scales in steps of 1/16: the scaled block is centred in the requested rectangle.

## Images (API 3)

| Function | Description |
|---|---|
| `p4dos_surface_t *img_load(const char *path, int format)` | JPEG (baseline, hardware), PNG (all types, interlaced too), BMP into a new surface; `format` 0 = RGB888, or ARGB8888 for a transparent PNG. NULL on error |
| `p4dos_surface_t *img_decode(const void *data, uint32_t size, int format, p4dos_surface_t *into)` | the same from memory; with `into`, decodes into an existing surface of the same size and format (video frames without allocating) |
| `int img_save(const p4dos_surface_t *s, const char *path, int quality)` | `.JPG` (quality 1-100, hardware encoder) or `.BMP` |
| `int img_error(void)` | the error of the last `img_load`/`img_decode` |

Decoded JPEG sizes are rounded to the block (8 or 16 pixels). No progressive JPEG, no GIF; the
image must fit in PSRAM.

## Sound (API 3)

A 44100 Hz stereo mixer on the ES8311 (jack). `p4dos_sound_t`: `data` (interleaved samples),
`frames`, `rate`, `channels` (1 or 2), `bits` (8 unsigned or 16 signed), `loop_start`.

| Function | Description |
|---|---|
| `p4dos_sound_t *snd_load(const char *path)`, `void snd_free(p4dos_sound_t *snd)` | WAV (PCM 8/16/24/32 bit, float), MP3, OGG, FLAC (API 9) decoded into memory |
| `int snd_play(const p4dos_sound_t *snd, int volume, int pan, uint32_t flags)` | plays on a free voice (32 in all): volume 0-100, pan -100..100, `P4DOS_SND_LOOP`; returns the voice. The descriptor is copied; the samples must stay in memory |
| `int snd_voice(int v, int volume, int pan, int rate)` | changes a voice (-1 = keep; `rate` in Hz changes the pitch); 1 if still playing |
| `void snd_stop(int v)` | stops a voice; -1 all the program's voices |
| `int snd_stream_open(int rate, int channels)` | a stream to fill (up to 4) |
| `int snd_stream_write(int st, const int16_t *frames, uint32_t count, int wait)` | queues 16-bit frames; with `wait` waits until all fit; returns the frames taken |
| `void snd_stream_close(int st)` | |
| `int snd_music(const char *path, uint32_t flags)` | background music read from disk; NULL stops it; `P4DOS_SND_LOOP`; `P4DOS_SND_STATUS` asks whether it plays |
| `void snd_tone(int freq, int ms, int volume)` | PC-speaker-like square wave; freq 0 stops |
| `int snd_volume(int v)` | master volume 0-100 (80 at boot); -1 asks. From -40 dB (1) to +6 dB (100) on the ES8311 DAC: 80 ≈ -3 dB, 0 mute |
| `int snd_music_volume(int v)` (API 9) | volume of the `snd_music` music, 0-100 (100 at start, reset to 100 when the program ends); -1 asks |
| `void snd_pause(int on)` (API 9) | 1: the program's voices, streams and music stay where they are (the music resumes from the same point); 0 restarts them |
| `int snd_stream_queued(int st)` (API 10) | frames of the stream still to play (the ring holds 16384, about 370 ms at 44100 Hz). A synthesizer writes only when few remain (say below 1024, 23 ms), so notes start at once |

Music started by a program ends with the program; the shell's music goes on.

### Audio callback (API 11)

Instead of filling a stream in its main loop, a program can have the BIOS call one of its
functions whenever sound is needed. The function runs in the program's **audio task**, on core 1
above the program's priority, so neither screen drawing nor file writing interrupts it.

| Function | Description |
|---|---|
| `int snd_audio_start(int rate, int ch, int block, p4dos_audio_cb_t cb, void *user)` | opens a stream (`rate` 1000-192000, `ch` 1 or 2) and calls `cb(frames, count, user)` to fill `block` frames (16-2048, interleaved if stereo) at a time, while the stream holds less than about 256 mixer frames plus 2 blocks (with 128 frames at 44100 Hz, about 12 ms of latency). Returns the stream handle or an error (`-P4DOS_EBUSY` if the program already has one). `cb` can be called before `snd_audio_start` returns |
| `void snd_audio_stop(int st)` | stops the audio task (waits up to 300 ms for `cb` to return) and closes the stream; also done when the program ends |

The callback must not block, print, open files or allocate memory: it only reads the program's
state. Since it interrupts the main loop anywhere, notes and changes should be passed through a
queue (a ring written by the loop and read by the callback at the start of each block, as in
`programs/prophet/engine.c`). The audio task's stack is 16 KB of internal RAM. An exception or
stack overflow in the callback stops the program like one in the main code (code 255).

```c
static float phase;
static void cb(int16_t *f, int n, void *user)
{
	for (int i = 0; i < n; i++, phase += 440.0f / 44100.0f)
		f[i] = phase - (int)phase < 0.5f ? 8000 : -8000;
}
...
int st = p4dos_api->snd_audio_start(44100, 1, 128, cb, NULL);
...
p4dos_api->snd_audio_stop(st);
```

## Games (API 9)

`con_getkey` gives only presses (with auto-repeat). A game that must know whether a key is
**held** uses `void kbd_state(uint8_t keys[32])`: one bit per USB keyboard HID usage (bit `u & 7`
of `keys[u >> 3]`), set if the key is down now or was pressed since the last call (a short tap
between two reads is not lost). Useful usages: A-Z 0x04-0x1D, 1-0 0x1E-0x27, Enter 0x28, Esc 0x29,
Space 0x2C, F1-F12 0x3A-0x45, right/left/down/up 0x4F-0x52, left Ctrl/Shift/Alt 0xE0-0xE2. The keys
also reach `con_getkey` (drain it); keys from the serial terminal reach only `con_getkey`.

```c
uint8_t k[32];
p4dos_api->kbd_state(k);
const int left = k[0x50 >> 3] & (1 << (0x50 & 7));
```

`snd_music_volume` and `snd_pause` are in [Sound](#sound-api-3).

## MIDI (API 10)

The BIOS reads **USB MIDI 1.0** keyboards and controllers (Audio class, MIDI streaming), also
behind a hub: up to 4 devices, **ports** 0-3 (`P4DOS_MIDI_PORTS`). No drivers are needed; devices
can be plugged in while a program runs.

| Function | Description |
|---|---|
| `int midi_info(int port, p4dos_midi_info_t *info)` | 1 and `info` filled if a device is on the port, 0 if not. `p4dos_midi_info_t`: `size`, `vid`, `pid`, `in_cables` (cables it sends on), `out_cables` (cables it receives; 0 = no `midi_write`), `name` (the USB product string) |
| `int midi_read(p4dos_midi_t *ev, int max)` | the messages that arrived, up to `max`, without waiting; returns how many. A program's first call drops those that arrived before |
| `int midi_write(int port, const uint8_t *data, int len)` | MIDI bytes to the device (whole messages, SysEx too): returns how many were queued; `-P4DOS_ENODEV` if the port is empty, `-P4DOS_ENOSYS` if the device does not receive MIDI |

`p4dos_midi_t` (12 bytes): `time_ms` (arrival, the `time_us` clock / 1000), `port`, `cable` (the
device's virtual cable, 0-15), `len` (valid bytes in `msg`, 1-3) and `msg[3]`: status byte and
data. A SysEx arrives in pieces of at most 3 bytes. As in MIDI, a Note On with velocity 0 is a
Note Off. The ring holds 1024 messages: a program that reads every millisecond or every frame
loses none.

```c
p4dos_midi_t ev[32];
int n = p4dos_api->midi_read(ev, 32);
for (int i = 0; i < n; i++)
	if ((ev[i].msg[0] & 0xF0) == 0x90 && ev[i].msg[2])
		printf("note %d velocity %d\n", ev[i].msg[1], ev[i].msg[2]);
```

To play notes with low latency: from API 11 the audio callback (`snd_audio_start`, about 12 ms,
see `programs/prophet`); with API 10 a stream (`snd_stream_open(44100, 1)`) filled in pieces of
128 frames while `snd_stream_queued` stays below 1024, about 23 ms (see `programs/midi`).

## Network sockets (API 8)

IPv4 addresses are `uint32_t` with the first number in the top byte: `P4DOS_IP(192, 168, 1, 1)`.
Sockets are handles >= 0 (up to 8 in all); the BIOS closes those left open when the program
ends. Timeouts are in ms: 0 does not wait, -1 waits without limit. Every wait inside the BIOS
checks Ctrl+Break and then returns `-P4DOS_EINTR`, so the program can be stopped. Without a
network (disabled, no cable or no address) the functions return `-P4DOS_ENETDOWN`.

| Function | Description |
|---|---|
| `int net_resolve(const char *host, uint32_t *ip)` | a name (DNS) or `"a.b.c.d"`; `-P4DOS_ENOHOST` if the name does not exist |
| `uint32_t net_dns(int i)` | DNS server 0 or 1 (from DHCP, or the static one from SETUP); 0 if none |
| `int net_ping(uint32_t ip, int seq, int bytes, int timeout, p4dos_ping_t *r)` | one ICMP echo with `bytes` data bytes (0-1400); 0 and `p4dos_ping_t` (`ip`, `rtt_us`, `ttl`, `bytes`), or `-P4DOS_ETIMEDOUT`, `-P4DOS_EHOSTUNREACH` |
| `int sock_open(int type)`, `int sock_close(int s)` | `P4DOS_SOCK_TCP` (1) or `P4DOS_SOCK_UDP` (2) |
| `int sock_connect(int s, uint32_t ip, int port, int timeout)` | TCP: connects; UDP: sets the destination |
| `int sock_bind(int s, int port)`, `int sock_listen(int s, int n)`, `int sock_accept(int s, uint32_t *ip, int *port, int timeout)` | server; `bind` port 0 = any; `accept` returns a new socket |
| `int32_t sock_send(int s, const void *buf, uint32_t n)` | sends everything (waits if needed); returns n or an error |
| `int32_t sock_recv(int s, void *buf, uint32_t n, int timeout)` | bytes received (up to n); 0 when the other side has closed; `-P4DOS_ETIMEDOUT` |
| `sock_sendto(s, buf, n, ip, port)`, `sock_recvfrom(s, buf, n, &ip, &port, timeout)` | UDP |

```c
uint32_t ip;
if (p4dos_api->net_resolve("example.com", &ip) == 0) {
	int s = p4dos_api->sock_open(P4DOS_SOCK_TCP);
	if (p4dos_api->sock_connect(s, ip, 80, 5000) == 0) {
		const char *q = "GET / HTTP/1.0\r\nHost: example.com\r\n\r\n";
		p4dos_api->sock_send(s, q, strlen(q));
		char buf[512];
		int32_t n;
		while ((n = p4dos_api->sock_recv(s, buf, sizeof(buf), 5000)) > 0)
			fwrite(buf, 1, n, stdout);
	}
	p4dos_api->sock_close(s);
}
```

There is no TLS (no HTTPS).

## Errors

Return values are the negated codes; the values are newlib's errno values.

| Code | Name | | Code | Name |
|---|---|---|---|---|
| 2 | ENOENT | | 20 | ENOTDIR |
| 4 | EINTR (Ctrl+Break) | | 21 | EISDIR |
| 5 | EIO | | 22 | EINVAL |
| 7 | E2BIG | | 24 | EMFILE |
| 8 | ENOEXEC | | 28 | ENOSPC |
| 9 | EBADF | | 29 | ESPIPE |
| 12 | ENOMEM | | 30 | EROFS |
| 13 | EACCES | | 88 | ENOSYS |
| 16 | EBUSY | | 90 | ENOTEMPTY |
| 17 | EEXIST | | 91 | ENAMETOOLONG |
| 18 | EXDEV | | 98 | EADDRINUSE |
| 19 | ENODEV | | 100 | ENETDOWN |
| 104 | ECONNRESET | | 107 | ENOTCONN |
| 110 | ETIMEDOUT | | 111 | ECONNREFUSED |
| 113 | EHOSTUNREACH | | 120 | ENOHOST (name not found) |

All names are prefixed `P4DOS_` in the header (`P4DOS_ENOENT`).

## Limits

- Programs run in machine mode: a stray write into the BIOS's RAM is not caught.
- newlib-nano: `printf` without `%lld`/`%llu`.
- `fcntl()` handles only `F_GETFL`/`F_SETFL`/`F_GETFD`/`F_SETFD` (enough for `fdopen`).
- `exit()` and returning from `main()` run `atexit` handlers and destructors (`.fini_array`).
- One program in the foreground at a time (nested `exec` calls are allowed).

## Examples in the repository

| Program | Shows |
|---|---|
| `programs/hello` | console, files, memory |
| `programs/gfxdemo` | graphics, PPA, direct mode, sound |
| `programs/blocks` | a game in several sources (`BLOCKS.PRJ`, also builds on the board with CC): a 640×360 RGB565 surface scaled by the PPA, off-screen tiles with `gfx_blit`, `gfx_text`, `gfx_circle`, a translucent panel with `gfx_blend`; effects and music synthesised into `p4dos_sound_t` and played with `snd_play` |
| `programs/risk` | DOMINIUM (`DOMINIUM.PRJ`), a complete strategy game in 8 files: native 1280×720 graphics, `P4DOS_GFX_DIRECT` with redraw of changed rectangles only, PNG loaded with `img_load` and scaled with `gfx_stretch`, translucent panels with `gfx_blend`, mouse pointer drawn in graphics (`P4DOS_MOUSE_PIXEL`), music synthesised live in the audio callback |
| `programs/view` | image loading, a viewer |
| `programs/crash` | program protection |
| `programs/mtest` | mouse events (MTEST prints them, Esc exits) |
| `programs/prophet` | P4-5 POLYSYNTH, a polyphonic synthesizer in four sources (`PROPHET.PRJ`): float audio engine in the audio callback, 160×45 panel with the mouse, program bank on file, MIDI and PC keyboard (`kbd_state`) |
| `programs/midi` | USB MIDI monitor and 16-voice synthesizer on a low-latency stream (`midi_read`, `midi_write`, `snd_stream_queued`) |
| `programs/net` | `PING`, `NSLOOKUP`, `WGET`: names, ping and an HTTP client with sockets |
| `programs/ide` | menu interface, `exec` with `f_redirect` (capturing CC's output), `con_key_mods`, mouse |
