# P4-DOS: the operating system

The system is `\P4DOS\KERNEL.ELF` (source `os/kernel.c`), the command interpreter: P4-DOS's
COMMAND.COM. It is a program like any other, loaded by the BIOS (see [BIOS.md](BIOS.md)) and
written with the API (see [API.md](API.md)); its note carries the `P4DOS_PROG_SYSTEM` flag.

Version: P4-DOS 0.3 (`OS_VERSION` in `os/kernel.c`).

## Contents

- [System disk](#system-disk)
- [Startup](#startup)
- [Command line](#command-line)
- [Internal commands](#internal-commands)
- [Programs and batch files](#programs-and-batch-files)
- [External programs](#external-programs)
- [Batch files](#batch-files)
- [Redirection and pipes](#redirection-and-pipes)
- [Environment variables](#environment-variables)
- [Drives and file system](#drives-and-file-system)
- [Loading and relocating programs](#loading-and-relocating-programs)
- [Building and installing the system](#building-and-installing-the-system)

## System disk

```
\P4DOS\KERNEL.ELF     the system
\P4DOS\BIN\*.ELF      external commands (on the PATH)
\P4DOS\TCC\           headers and libraries of the CC compiler
\CONFIG.SYS           read at startup, before AUTOEXEC.BAT
\AUTOEXEC.BAT         run at startup
```

The BIOS looks for the system on C: and D: in the order chosen in SETUP. Examples of the two
startup files are in `disk/`.

## Startup

1. Banner `P4-DOS 0.3`.
2. `CONFIG.SYS` from the boot drive, then `AUTOEXEC.BAT`. `P4BOOT=CLEAN` (F5 at the POST, or
   Startup Files disabled in SETUP) skips them; `P4BOOT=STEP` (F8) asks for each line of
   CONFIG.SYS and for AUTOEXEC.BAT.
3. If CONFIG.SYS has `SHELL=`, that program runs; when it ends, the P4-DOS prompt follows.
4. The command prompt (`C:\>` with the default `PROMPT $P$G`).

`EXIT` ends the interpreter; the BIOS then offers to restart (see
[BIOS.md](BIOS.md#booting-the-kernel)).

### CONFIG.SYS

| Directive | Effect |
|---|---|
| `REM ...`, `; ...` | comment |
| `SET name=value` | environment variable |
| `PATH=dir;dir` | program search path |
| `PROMPT=text` | prompt |
| `KEYB=UK\|IT\|US` | keyboard layout |
| `INSTALL=program [arguments]` | runs the program at once |
| `SHELL=program [arguments]` | the program instead of the P4-DOS prompt |
| `FILES`, `BUFFERS`, `STACKS`, `FCBS`, `LASTDRIVE`, `DOS`, `BREAK` | accepted and ignored (MS-DOS compatibility) |
| `DEVICE` | reported as not supported |

The sample `disk/AUTOEXEC.BAT` sets `PROMPT $P$G` and `PATH C:\P4DOS\BIN;D:\P4DOS\BIN`; the
sample `disk/CONFIG.SYS` sets `TEMP=C:\TEMP`.

## Command line

The line editor has left/right arrows, Home, End, Ins (insert or overwrite), Del, Backspace,
Esc (clears the line) and a history of 16 commands (up/down arrows; F3 repeats the last one).
Lines are up to 127 characters.

An internal command joined to its argument is recognised: `CD..`, `CD\`, `DIR/W`.

### Prompt

`PROMPT text` (without text: `$P$G`). Codes:

| Code | | Code | |
|---|---|---|---|
| `$P` | drive and directory | `$D` | date |
| `$N` | drive | `$T` | time |
| `$G` | `>` | `$V` | version |
| `$L` | `<` | `$_` | new line |
| `$B` | `\|` | `$$` | `$` |
| `$Q` | `=` | | |

## Internal commands

`HELP` (or `?`) lists them.

| Command | Description |
|---|---|
| `X:` | change drive (C: microSD, D: USB flash drive) |
| `ATTRIB [+R\|-R] [+H\|-H] [+S\|-S] [+A\|-A] [files] [/S] [/D]` | show or change attributes: R read-only, H hidden, S system, A archive. Without `+`/`-` lists the files with their attributes. `/S` descends into subdirectories (`ATTRIB dir /S` = everything under `dir`), `/D` includes directories |
| `CALL file [arguments]` | runs a batch file and returns (see [Batch files](#batch-files)) |
| `CD` / `CHDIR [path]` | show or change the current directory |
| `CHOICE [/C[:]keys] [/N] [/S] [/T[:]c,nn] [text]` | waits for one of the keys of `/C` (default `YN`); `ERRORLEVEL` = its position (1 = the first). `/N` hides `[Y,N]?`, `/S` is case-sensitive, `/T:c,nn` picks `c` after `nn` seconds (also the Windows form `/T nn /D c`), `/M text` |
| `CLS` | clear the screen |
| `COPY [/Y\|/-Y] src[+src...] [dest]` | copy files (wildcards allowed), keeping the original's date. Asks before overwriting (not in batch files, as in MS-DOS 6.2; `/Y` never, `/-Y` always, `COPYCMD=/Y` changes the default). `A+B C` joins A and B into C, `A+B` appends B to A, `*.TXT ALL.TXT` joins all files into one. `COPY CON file` writes a file from the keyboard: end with Ctrl+Z or F6 (then Enter), Ctrl+C gives up. `/A`, `/B` and `/V` are accepted and ignored |
| `DATE [dd-mm-yyyy]` | show or set the date |
| `DEL` / `ERASE files` | delete files (wildcards allowed); read-only files give *Access denied* |
| `DELTREE [/Y] path [path...]` | delete directories with all their contents (hidden and read-only files too) and files; asks for each, `/Y` does not. Wildcards allowed; a drive's root cannot be deleted |
| `DIR [path] [options]` | list files (see [DIR](#dir)) |
| `ECHO [ON\|OFF\|text]`, `ECHO.` | show text or turn command echo on/off; `ECHO.` writes an empty line. As in MS-DOS only the space after `ECHO` is removed |
| `EXIT` | leave the interpreter (the BIOS offers to restart) |
| `FIND [/V /C /N /I] "text" [files]` | lines containing the text: `/V` those that don't, `/C` only the count, `/N` line numbers, `/I` case-insensitive. Exit status 0 found, 1 not found, 2 error |
| `FOR %V IN (set) DO command` | repeats the command for each item (see [Batch files](#batch-files)) |
| `GOTO label` | jump to `:label` in a batch file |
| `HELP`, `?` | list of commands |
| `IF [NOT] condition command` | runs the command if the condition is true (see [Batch files](#batch-files)) |
| `IPCONFIG [/STATIC ip [mask [gw [dns]]] \| /DHCP]` | network: link, address source (DHCP or static), address, netmask, gateway, DNS, MAC, internet time, SSH server. `/STATIC` sets a fixed address (default netmask 255.255.255.0, gateway the network's .1, DNS = gateway), `/DHCP` returns to DHCP: saved in SETUP and used at once, without restart (API 12) |
| `KEYB [UK\|IT\|US]` | keyboard layout |
| `MD` / `MKDIR dir` | create a directory |
| `MEM` | free memory |
| `MODE [80x25\|160x45\|160x60\|160x80]` | text mode; also `MODE CON COLS=c LINES=l`, `MODE 80`, `CO80`; without arguments shows the current mode |
| `MORE [file]` | show a file or another command's output one screen at a time (a key continues, Q or Esc quits) |
| `MOVE [/Y\|/-Y] files[,files...] dest` | move files (also to the other drive: copy then delete) or rename a directory (`MOVE OLD NEW`). Shows `source => destination [ok]`; asks before overwriting like `COPY`. Several files go into a directory; if `dest` ends with `\` the directory is created |
| `PATH [dir;dir]` | show or set the search path; `PATH ;` clears it |
| `PAUSE` | wait for a key |
| `PLAY [file] [/L]` | WAV/MP3/OGG/FLAC music in the background (`/L` loop); `PLAY` alone stops it |
| `PROMPT [text]` | set the prompt |
| `REBOOT` | restart the board |
| `REM` | comment (in batch files) |
| `REN` / `RENAME old new` | rename a file |
| `RD` / `RMDIR dir` | delete an empty directory |
| `SET [name[=value]]` | show or set environment variables; `SET name=` removes it |
| `SHIFT` | shift the batch arguments: `%2` becomes `%1` |
| `SORT [/R] [/+n] [file]` | lines in case-insensitive order; `/R` reverse, `/+n` from column n |
| `TIME [hh:mm[:ss]]` | show or set the time |
| `TREE [path] [/F] [/A]` | draw the directory tree; `/F` files too, `/A` ASCII instead of CP437 lines |
| `TYPE file [/P]` | show a text file (`/P` one screen at a time) |
| `VER` | P4-DOS, BIOS and API versions |
| `VOL [d:]` | label and space of a drive |
| `VOLUME [0-100]` | show or set the sound volume |
| `XCOPY src [dest] [/S] [/E] [/Y] [/-Y] [/Q] [/H]` | copy files and directory trees (see [XCOPY](#xcopy)) |

Ctrl+C or Esc interrupt long listings (`DIR`, `TYPE`, `FIND`, `MORE`, `TREE`) and `XCOPY`.

### DIR

| Option | Effect |
|---|---|
| `/W` | wide: as many names per line as fit (5 at 80 columns, 10 at 160) |
| `/P` | one screen at a time |
| `/B` | names only, no header or totals (with `/S` the full path): handy for `FOR` and pipes |
| `/S` | subdirectories too, each with its totals, then *Total Files Listed* |
| `/A` | all files, hidden and system too |
| `/A:attr` | only files with those attributes: `D` directories, `H` hidden, `S` system, `R` read-only, `A` archive; `-` excludes (`/A:-D` files only, `/A:HR`) |
| `/O` | sorted, directories first, then by name |
| `/O:order` | `N` name, `E` extension, `S` size, `D` date, `G` directories first; `-` reverses (`/O:-D` newest first, `/O:GN`) |

Without `/A` hidden and system files are not shown. Options can be joined (`/W/P`, `/OS`,
`/AH`) and cancelled with `-` (`/-P`, `/-O`). The `DIRCMD` variable holds options used every
time (`SET DIRCMD=/O:GN /P`); those written after `DIR` override them. An unknown option gives
*Invalid switch*.

### XCOPY

- `src` is a file, a wildcard pattern (`\DOC\*.TXT`) or a directory (meaning all its contents).
  `dest` defaults to the current directory.
- The destination is a directory if it exists, ends with `\`, if `src` is a directory or has
  wildcards, or with `/S`. Missing directories are created. For a single file to a name that
  does not exist, XCOPY asks whether it is a file (F) or a directory (D).
- `/S` copies subdirectories too (only those with files), `/E` empty ones as well.
- An existing file asks `Overwrite ... (Yes/No/All)?`; `/Y` overwrites without asking (read-only
  files too), `/-Y` asks again.
- `/Q` hides the names of copied files; `/H` copies hidden and system files too, otherwise
  skipped.
- Copies keep the originals' dates, not their attributes (the copy has only A).
- Copying a directory into itself with `/S` gives *Cannot perform a cyclic copy*.
- Exit status (`ERRORLEVEL`), as in MS-DOS: 0 copied, 1 no file found, 2 stopped with Ctrl+C,
  4 bad parameters or path not found, 5 write error.

## Programs and batch files

A name that is not an internal command is looked for as `.BAT` and then as `.ELF`, in the
current directory and then in the `PATH` directories. An explicit `NAME.ELF` skips the batch
search. *Bad command or file name* if nothing is found. After a program the shell turns the
cursor back on.

The shell runs a program with the API's `exec`: the shell waits until it ends, then puts the
exit code in `ERRORLEVEL` (255 crash, 254 Ctrl+Break).

### KERNEL /C

`KERNEL /C command` (also `%COMSPEC% /C ...`) runs one command line, internal commands,
redirection and pipes included, and exits with its ERRORLEVEL, without CONFIG.SYS or
AUTOEXEC.BAT. With a single quoted argument (`KERNEL /C "DIR /W"`) the line is taken as it is.
It lets programs use shell commands, as FM does.

## External programs

The repository's programs (`programs/`, to be copied into `\P4DOS\BIN`):

| Program | Description |
|---|---|
| `HELLO` | example program: arguments, files, memory |
| `GFXDEMO [1-6] [file]` | graphics and sound demo (primitives, sprites, plasma, PPA, direct mode, sound; `6 file` plays a file with `snd_load`) |
| `VIEW file\|*.JPG ...` | JPEG/PNG/BMP image viewer (Space/arrows, Home, I information, Esc) |
| `CRASH NULL\|READ\|ILL\|JUMP\|STACK\|CON\|FILE\|LOOP` | tests program protection (`CON`, `FILE [file]`: a bad pointer passed to the BIOS) |
| `MTEST` | prints mouse events (Esc exits) |
| `PING host [-n n] [-l bytes] [-w ms] [-t]` | ICMP echo as in Windows (4 times, 32 bytes; `-t` until Esc or Ctrl+C) with statistics |
| `NSLOOKUP name ...` | the DNS server and the IPv4 address of each name |
| `WGET url [-O file]` | downloads a file over HTTP (follows redirects; `-O -` shows it on screen; no HTTPS); progress in KB and KB/s |
| `EDIT [file]` | full-screen text editor (see [EDIT](#edit)) |
| `FM [dir [dir]]` | P4 Commander, two-panel file manager (see [FM](#fm-p4-commander)) |
| `IDE [files] [project.PRJ]` | Turbo C-style C development environment (see [IDE](#ide)) |
| `CC` | C compiler on the board (see [CC](#cc-c-compiler)) |
| `MIDI [/Q]` | USB MIDI monitor and 16-voice synthesizer (keys 1-4 waveform, +/- volume, T test note to the device, Space all notes off, Esc exits; `/Q` no message list) |
| `PROPHET [/BENCH]` | P4-5 POLYSYNTH, polyphonic synthesizer (see [PROPHET](#prophet-p4-5-polysynth)); `/BENCH` measures the CPU load for 0 to 8 voices |
| `BLOCKS` | falling-blocks game (arrows, Up/X and Z rotate, Space drops, C holds, P pause, M music, Esc exits); high score in `BLOCKS.HI` next to the program; a `MUSIC.MP3`, `.OGG` or `.WAV` in the same directory replaces the synthesised music |
| `DOMINIUM` | world-conquest strategy game, 2 to 6 human or computer armies (see [DOMINIUM](#dominium)) |

### EDIT

`EDIT file` opens a file, or starts a new one if it does not exist; without a name the file is
named at the first save. The top line shows the name (`*` if modified), the bottom line the main
keys, INS/OVR, line and column; messages and questions appear on the bottom line.

| Keys | Effect |
|---|---|
| arrows, PgUp, PgDn | move the cursor; up and down keep the column |
| Home | start of the line's text, the second time start of the line |
| End | end of the line |
| Ctrl+T / Ctrl+B | start / end of the file |
| Ins | insert or overwrite |
| Enter | new line keeping the indentation |
| Backspace / Del | delete; at the start or end of a line they join lines |
| Tab | inserts a tab (shown every 8 columns) |
| F2 or Ctrl+S | save |
| F4 | save under another name (asks before replacing a file) |
| Esc, F10 or Ctrl+Q | quit; with unsaved changes asks *Save the changes (Y/N)?* (Esc goes back) |
| Ctrl+F | find (case-insensitive), wrapping at the end |
| F3 or Ctrl+L | find again |
| Ctrl+R | replace: Yes, No, All or Esc for each match |
| Ctrl+G | go to line |
| Ctrl+Y | delete the line |
| Ctrl+K | cut the line; consecutive Ctrl+K cut a block of lines |
| Ctrl+D | copy the line |
| Ctrl+U | paste the cut or copied lines (repeatable) |
| F1 | help |

The file keeps its line ending (CR LF or LF; `(LF)` on the bottom line marks a Unix file); a new
file uses CR LF. A trailing `^Z` from old DOS programs is removed. The text lives in PSRAM, so
file size is limited only by memory. Cut and paste work on whole lines.

### FM (P4 Commander)

Two-panel file manager in the style of Norton Commander and FAR (needs API 6). Each panel shows
a directory with name, size and date (time too at 160 columns); below, the file under the cursor
with size, date and attributes, and the free space or the total of the selected files. At the
bottom, the command line and the function keys. The letter in the top-left corner is the sort
order. Directories in white, programs (`.ELF`, `.BAT`) in green, hidden files in dark cyan,
selected ones in yellow.

| Keys | Effect |
|---|---|
| arrows, PgUp, PgDn, Home, End | move the cursor (left and right by a page) |
| Tab | switch panel |
| Enter | enter the directory; run `.ELF` and `.BAT`; show images with `VIEW`, play WAV/MP3/OGG/FLAC with `PLAY`; other files open in the viewer |
| Backspace, Ctrl+PgUp | parent directory (Ctrl+PgDn enters) |
| Ins, Space, Shift+arrows | select or deselect |
| `+` / `-` / `*` | select by mask (`*.TXT`) / deselect / invert the file selection |
| Alt+letter | next name starting with that letter |
| F1 | help |
| F2, Alt+F1, Alt+F2 | choose drive (active, left, right panel) |
| F3 | viewer (text, or hex with F4); on a directory computes its size |
| F4 / Shift+F4 | open the file in `EDIT` (C sources and `.PRJ` in `IDE`) / ask for a file name to create or open |
| F5 | copy to the other panel's directory (the destination can be edited); directories too, with dates and attributes |
| F6 | move or rename (same drive: rename; between C: and D: copy and delete) |
| F7 | create a directory (several levels: `A\B\C`) |
| F8 or Del | delete, directories too (asks for non-empty ones); clears read-only |
| F9 | change the sort order: name, extension, date, size (Ctrl+F3, F4, F5, F6 directly) |
| Ctrl+R | reread the directory |
| Ctrl+U | swap the panels |
| F10 | quit; the shell stays in the active panel's directory |

With the mouse: click a file to move the cursor (and on a panel to make it active), double click
as Enter, right button selects or deselects, the wheel scrolls, a click on the bottom bar presses
that function key.

Operations work on the selected files, or on the file under the cursor. The progress window
shows the file and a total bar; Esc asks whether to stop. If a destination file exists: Yes, No,
All, Skip all or Esc.

Typing goes to the command line; Enter runs it in the active panel's directory through the shell
(`KERNEL /C`), then *Press any key* returns to the panels. `CD dir` and `X:` change the panel's
directory instead. Ctrl+Enter inserts the name under the cursor, Ctrl+F its full path, Ctrl+E and
Ctrl+X go through earlier commands, Esc or Ctrl+Y clear the line.

### CC (C compiler)

`CC` is TinyCC 0.9.28 (RV32 port of russross/tinycc) adapted to P4-DOS: it compiles and links C
programs on the board, without a PC. Headers (newlib, `p4dos.h`) are in `C:\P4DOS\TCC\INCLUDE`;
crt0, syscalls and libraries (`libc.a`, `libm.a`, `libgcc.a` from the SDK's newlib-nano) in
`C:\P4DOS\TCC\LIB`. Its source is in the separate `tinycc-rv32` repository (branch `p4dos`).

```
CC HELLO.C                       compile and link: HELLO.ELF
CC -o TEST.ELF A.C B.C -lm       several sources, executable name
CC -c A.C                        object A.O only (GCC objects can be linked too)
CC -DDEBUG=1 -I INC -O2 X.C      definitions, include directories
CC @FILE.RSP                     options read from a file
CC -v                            version
```

Executables have the same format as those of `p4cc.py` (ET_EXEC at address 0 with only the
absolute relocations, in `.rela.p4dos`) and use the same API; `P4DOS_PROGRAM()` works here too.
ABI `ilp32f` as with GCC: `float` uses the FPU, `double` the `libgcc` routines, `long double` is
128-bit. TCC and GCC objects can be linked together.

Typical times: `HELLO.C` 1.2 s, FM (2000 lines) 1.4 s, TCC itself (`tcc.c`, 40 000 lines) 4.5 s.
The code is slower than GCC `-Os` (integer loops about 4 times) but smaller. CC compiles itself:
`CC -DONE_SOURCE=1 -I. -o CC2.ELF TCC.C HOST.C`.

Limits: no optimisation; no `__atomic_*` or `<sys/mman.h>`; nano `printf` without `%lld`; a
program with many local variables may exceed the default 32 KB stack (raise it with
`P4DOS_PROGRAM`).

### IDE

Text-mode C development environment in the style of Turbo C (needs API 6 and `CC`).
`IDE [file ...] [project.PRJ]`; without arguments it reopens the files of the last session.

The screen has a menu bar, a tab for each open file (up to 9, `*` if modified), the text with
line numbers and C syntax colours, the Messages window (after a build with errors or warnings),
and the status line with line:column and INS/OVR. Menus open with F10 or Alt + the red letter
(File, Edit, Search, Compile, Run, Options, Window, Help).

| Keys | Effect |
|---|---|
| arrows, PgUp, PgDn, Home, End | move (Home: first to the text, then to column 1) |
| Ctrl+arrows, Ctrl+Home/End | word by word, start and end of file; Ctrl+Up/Down scroll |
| Shift + movement, Ctrl+A | select |
| Ctrl+X, Ctrl+C, Ctrl+V | cut, copy, paste (without selection: the whole line); also Shift+Del, Ctrl+Ins, Shift+Ins |
| Ctrl+Z, Ctrl+Shift+Z | undo, redo |
| Ctrl+Y, Ctrl+D | delete, duplicate the line |
| Tab, Shift+Tab | indent; with several lines selected, indent or unindent them all |
| Enter | keeps the indentation; after `{` adds a level, `}` removes one |
| Ctrl+F, F3 or Ctrl+L, Ctrl+R | find, find again, replace (Y/N/All) |
| Ctrl+G, Ctrl+] | go to line, matching bracket |
| Ctrl+N, Ctrl+O, F2 or Ctrl+S | new, open (dialog with directories and a mask, `*.C;*.H;*.PRJ`), save |
| Alt+F3 or Ctrl+W, Alt+1..9, Ctrl+Tab | close the file, go to a file |
| F9 | save all and build the file (or project) with `CC`: `NAME.ELF` in its directory |
| Alt+F9 | compile the object only (`-c`) |
| Ctrl+F9 | build if needed and run; at the end *press a key* returns to the IDE |
| F6, Alt+F8, Alt+F7 | switch to messages and back; next, previous error |
| Enter on a message | opens the file at the line (highlighted in red) |
| Alt+X or Ctrl+Q | quit (asks to save modified files) |

With the mouse: click in the text moves the cursor, dragging selects (Shift+click extends),
double click selects the word; the wheel scrolls the text or the messages; click on menus, file
tabs, status-line keys, a message (double click goes to the line); in the Open dialog click
chooses and double click opens.

The Compile menu sets the project and CC options; Run the program's arguments; Options the tab
width (2, 4, 8), tabs or spaces, auto-indent, line numbers, case in search and the text mode.
File > DOS shell opens the shell (`EXIT` returns).

A project is a `.PRJ` text file in the sources' directory: one source per line, `-o NAME.ELF` for
the program (otherwise the project's name), other lines starting with `-` are CC options; `;`
starts a comment.

```
; TEST.PRJ
main.c
util.c
-o TEST.ELF
-DDEBUG=1
```

The IDE writes `C:\P4DOS\IDE.RSP` (CC's arguments) and `C:\P4DOS\IDE.LOG` (its output, read into
the messages); options and open files, with cursor positions, are in `C:\P4DOS\IDE.INI`.

### DOMINIUM

Territory strategy game (sources in `programs/risk`, `DOMINIUM.PRJ`; all game text is in
English). The world map is `RISK.PNG` (720×480) in the program's directory, enlarged by the PPA;
the territory map is `RISK.TER`, generated on the PC by `programs/risk/tools/mkterr.py` from the PNG. Without
the files the game uses an empty parchment, default positions and the nearest territory to a
click.

- **Menu**: 2 to 6 armies (each Human or Computer), Difficulty (Recruit/Officer/General),
  Territories (Random/Draft), Goal (World/Missions/Capitals), Cards (Rising/Fixed), Music, Volume,
  START THE CONQUEST and QUIT. Arrows/Tab select, Left/Right change, Enter confirms, M music,
  Esc exits; the mouse works too. Options are saved in `DOMINIUM.CFG`.
- **Game**: 42 territories in 6 continents; reinforcements (territories/3, at least 3, plus
  continent bonuses and cards), attacks with up to 3 attacking and 2 defending dice (3 on a
  capital; ties go to the defender), a final move. Mouse: click own territory, then the target;
  right button places all or cancels; the wheel changes the number of armies. Keyboard: arrows
  move between counters, Enter clicks, Backspace right-clicks, A auto-places, T trades cards,
  B attacks to the end, F fast, M music, Esc asks to return to the menu.
- **Music**: two original pieces synthesised live in the audio callback; a `MUSIC.MP3`, `.OGG`
  or `.WAV` in the directory replaces them.
- `programs/risk/tools/sim.c` (DOMSIM) plays computer armies against each other and checks the game state
  after every move.

### PROPHET (P4-5 POLYSYNTH)

Polyphonic synthesizer (sources in `programs/prophet`, `PROPHET.PRJ`). Per voice (up to 8, 5 by
default): oscillator A (saw and/or pulse with width, hard sync to B), oscillator B (saw,
triangle, pulse, *Lo freq* as a per-voice LFO, keyboard on/off, fine tune), noise, resonant 4-pole
low-pass filter with envelope and keyboard tracking, two ADSR envelopes; poly-mod, wheel-mod with
a global LFO, glide, unison, velocity, pitch bend, analogue drift.

Panel in 160×45 mode: arrows select, `+` `-` (`[` `]` by 10, `0`-`9` from 0 to 100%) change,
Enter or Space toggle; the mouse selects (click on a bar sets, the wheel changes, Shift by 10).
PgUp/PgDn change program, F2 stores, F3 renames, F5 initial sound, F6 factory sound of the slot.
Tab: the PC keyboard plays (rows Z-M and Q-P, Left/Right the octave). MIDI: notes, velocity,
pitch bend, modulation (CC 1), volume (CC 7), sustain (CC 64), program change, cutoff (CC 74),
resonance (CC 71), envelope amount (CC 79), attack (CC 73), release (CC 72). The 40 programs are
in `PROPHET.BNK` next to the program (created with 12 factory sounds if missing). Sound comes
from the BIOS audio callback (API 11), about 12 ms of latency.

## Batch files

- One command per line; empty lines and labels (`:name`) are skipped.
- `@` at the start of a line: the line is not shown even with `ECHO ON`.
- Ctrl+C or Esc during a batch: *Terminate batch job (Y/N)?*.
- A batch can call another, with or without `CALL`, up to 8 levels; at the end control returns
  to the calling batch (unlike MS-DOS, where without `CALL` it does not).

**Variables in lines**

| Form | Value |
|---|---|
| `%0` | the batch name as typed |
| `%1`-`%9` | the arguments (after `SHIFT`, the following ones) |
| `%NAME%` | environment variable; empty if it does not exist |
| `%ERRORLEVEL%` | exit code of the last program |
| `%CD%`, `%DATE%`, `%TIME%` | current directory, date `dd/mm/yyyy`, time `hh:mm:ss` |
| `%%` | a `%` |

`%NAME%`, `%ERRORLEVEL%` and so on work at the command prompt too; there a variable that does
not exist stays as written.

**ERRORLEVEL** is the exit code of the last `.ELF` program (255 crash, 254 Ctrl+Break, 1 if the
program is not found), of `FIND` (0 found, 1 not, 2 error), of `CHOICE` and of `XCOPY`. Other
internal commands do not change it.

**IF**

| Form | True if |
|---|---|
| `IF ERRORLEVEL n command` | ERRORLEVEL is n or more |
| `IF EXIST file command` | the file or directory exists (`D:\` is true if the drive is there; wildcards allowed, for files only) |
| `IF string1==string2 command` | the strings are equal, quotes included |
| `IF /I string1==string2 command` | equal ignoring case |
| `IF NOT ... command` | the condition is false |

**GOTO label** continues after `:label` (case-insensitive); `GOTO :EOF` ends the batch. A missing
label gives *Label not found* and stops the batch.

**SHIFT** shifts the arguments by one: `%1` takes the value of `%2` and so on.

**FOR %%V IN (set) DO command** (`%V` at the prompt) runs the command once for each item of the
set, separated by spaces, commas or semicolons, replacing `%%V`. An item with wildcards becomes
the list of matching files, with the directory as written.

```
@ECHO OFF
REM TOUSB.BAT: copy the given files to the USB drive
IF "%1"=="" GOTO usage
IF NOT EXIST D:\ GOTO nousb
:again
IF "%1"=="" GOTO :EOF
COPY %1 D:\
SHIFT
GOTO again
:usage
ECHO usage: TOUSB file [file ...]
GOTO :EOF
:nousb
ECHO insert the USB flash drive
```

```
FOR %%F IN (*.TXT) DO TYPE %%F
FIND "error" LOG.TXT > NUL
IF ERRORLEVEL 1 ECHO no errors
```

## Redirection and pipes

| Syntax | Effect |
|---|---|
| `cmd > file` | output to a file (created or emptied) |
| `cmd >> file` | output appended to a file |
| `cmd < file` | input from a file |
| `cmd > NUL` | output discarded |
| `cmd 2> file`, `cmd 2>> file` | error messages (stderr) to a file |
| `cmd > file 2>&1` | output and errors to the same file |
| `cmd1 \| cmd2` | cmd1's output becomes cmd2's input (up to 8 commands) |

They work for internal commands, batch files and programs (which inherit the handles from the
shell, see `f_redirect` in [API.md](API.md#standard-handles-api-4)). Quoted names may contain
spaces; `<`, `>` and `|` inside quotes are not operators. `CON` means the console.

Pipes are DOS-style: commands run one after the other and pass data through temporary files
`P4PIPE0.TMP`/`P4PIPE1.TMP` in `%TEMP%` (if that directory exists) or in `\P4DOS` of the boot
drive, deleted at the end. With redirected output `TYPE /P`, `DIR /P` and `MORE` do not pause;
`MORE`'s prompt always goes to the screen.

```
DIR > LIST.TXT
ECHO end >> LIST.TXT
DIR \P4DOS\BIN | FIND /I ".ELF"
TYPE NAMES.TXT | SORT | MORE
SORT /R < NAMES.TXT > SORTED.TXT
HELLO > NUL
```

`2>` applies to what programs write on stderr; internal commands write their messages on stdout,
as in MS-DOS, so `2>` does not catch them (`DIR X > NUL` hides *File not found* too). `1>` is the
same as `>`.

## Environment variables

| Variable | Use |
|---|---|
| `PATH` | where programs and batch files are searched |
| `ERRORLEVEL`, `CD`, `DATE`, `TIME` | computed on the fly (see [Batch files](#batch-files)), unless a variable with the same name exists |
| `PROMPT` | the prompt |
| `TEMP` | directory for the pipes' temporary files |
| `DIRCMD`, `COPYCMD` | default options of `DIR` and `COPY`/`MOVE` |
| `COMSPEC` | the system's path (set by the BIOS) |
| `P4BOOT` | boot mode chosen at the POST (set by the BIOS) |

## Drives and file system

| Drive | Medium | BIOS mount | SSH path |
|---|---|---|---|
| C: | microSD card (SDMMC slot 0, 4-bit, 20 MHz), mounted once at boot | `/C` | `/C` |
| D: | USB flash drive (USB mass storage, also behind a hub), hot-plugged | `/D` | `/D` |

- File systems: FAT12, FAT16 and FAT32 through FatFs; no exFAT. A card that cannot be mounted is
  not formatted automatically; prepare it with FAT32 on a PC.
- Long file names; names are case-insensitive.
- DOS paths (`C:\DIR\FILE.TXT`, `\DIR`, `..\X`); `/` is accepted too. Each drive has its own
  current directory, as in DOS.
- Up to 64 open files and 16 open directories in all. Each handle belongs to the process that
  opened it and is closed when that process ends.
- Handles 0, 1 and 2 of each process are the console, a file or NUL (redirection, API 4).
- File dates are local time, in the SETUP time zone.
- Attributes (read-only, hidden, system, archive) and dates are changed with `ATTRIB` and the
  API's `f_chmod`/`f_utime`; FatFs refuses to write or delete read-only files.
- Screenshots go to `C:\SCREEN\SHOTnnnn.JPG`.

Programs access files directly through FatFs with drive prefixes (`bios/main/dosfs.c`); the VFS
mounts `/C` and `/D` serve the SSH server and other BIOS code that uses stdio. Over SSH the
drives are `/C` and `/D` (see [BIOS.md](BIOS.md#ssh-server-sftp-and-scp)).

## Loading and relocating programs

A P4-DOS program, the kernel included, is an ELF32 RISC-V executable built by `p4cc.py` or `CC`
(see [API.md](API.md#building-a-program)):

- linked at address 0 by `sdk/ld/p4dos.ld` as one image: `.note.p4dos`, `.text` (crt0's
  `_start` first), `.rodata`, init/fini arrays, `.data`, `.bss`;
- with its relocations kept (`--emit-relocs`, `--no-relax`), so it can run at any address;
- with a `.note.p4dos` note (name `P4DOS`, type 0x50340001): magic `PROG`, minimum API
  version, stack size, flags. `P4DOS_PROGRAM()` in a source puts its note ahead of crt0's
  default.

`exec` (`bios/main/loader.c`) then:

1. Resolves the path and reads the ELF header: it must be `ET_EXEC` for `EM_RISCV`; a bad file
   gives `-ENOEXEC`.
2. Reads the note. A program that needs a newer API than the BIOS's is refused (*Program needs
   API version n (this BIOS has m)*).
3. Allocates one block in PSRAM (4 KB aligned) for the whole image, up to 64 MB, copies the
   `PT_LOAD` segments into it at their link offsets and zeroes `.bss`.
4. Walks the relocation sections and adds the load address to every absolute reference:
   `R_RISCV_32` (data words), `R_RISCV_HI20` with `LO12_I`/`LO12_S` (`lui`+`addi`/load/store
   pairs). PC-relative relocations (branches, `jal`, `call`, `auipc` pairs, `32_PCREL`) need
   nothing, since the image moves as a whole; `RELAX`/`ALIGN` are ignored; other types refuse the
   program.
5. Writes the image back from the cache to PSRAM and drops stale instruction cache lines, so
   the CPU fetches the new code.
6. Copies the arguments (`argv[0]` = full path) into a block of the process, allocates the stack
   (internal RAM up to 32 KB when possible, otherwise PSRAM) and starts a FreeRTOS task on core 1
   at the caller's priority, with a hardware stack guard. The task calls
   `_start(api, argc, argv)`.
7. Waits until the program ends, then releases everything the program held: graphics mode,
   sounds and music, sockets, MIDI reader, memory, files and directories.

Programs execute from PSRAM: the BIOS is built without ESP-IDF's memory protection
(`CONFIG_ESP_SYSTEM_MEMPROT` off in `bios/sdkconfig.defaults`), whose PMP setup would make the
PSRAM heap non-executable. Faults in the program's own code end only the program (see
[BIOS.md](BIOS.md#protection)).

## Building and installing the system

```
python -I sdk/tools/p4cc.py -o build/KERNEL.ELF os/kernel.c
scp -O build/KERNEL.ELF p4dos@<board-ip>:/C/P4DOS/KERNEL.ELF
```

The new system starts at the next restart (`REBOOT`). Without a network:

```
python -I tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' --boot
```

The `CC` compiler lives in the `tinycc-rv32` repository (branch `p4dos`, directory `p4dos/`):
`sh p4dos/build.sh` builds `build/CC.ELF` with `p4cc.py` and prepares in `build/sd/P4DOS/TCC`
the headers and libraries to copy into `C:\P4DOS\TCC` (`build/sd/upload.txt` is a batch file
for `sftp`).
