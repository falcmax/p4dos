# P4-DOS

Sistema operativo stile MS-DOS per l'Olimex ESP32-P4-PC (ESP-IDF 6.1.1).

| Livello | Dove | Cosa |
|---|---|---|
| BIOS + API | flash (`bios/`) | POST, console HDMI 80×25 CP437 + seriale, tastiera USB (IT/US), C: microSD, D: chiavetta USB, loader ELF, tabella API, monitor |
| Sistema | disco, `\P4DOS\KERNEL.ELF` (`os/`) | interprete dei comandi, `.BAT`, `AUTOEXEC.BAT` |
| Programmi | disco, `.ELF` (`programs/`) | compilati con l'SDK (`sdk/`) |

Al reset il BIOS cerca `\P4DOS\KERNEL.ELF` su C:, poi su D:. ESC durante il POST apre il monitor del BIOS.

## Struttura su disco

```
\P4DOS\KERNEL.ELF     sistema
\P4DOS\BIN\*.ELF      comandi esterni (nel PATH)
\CONFIG.SYS           letto all'avvio, prima di AUTOEXEC.BAT
\AUTOEXEC.BAT         eseguito all'avvio
```

## Avvio, SETUP e CONFIG.SYS

Durante il POST: **CANC** (o F2) apre il SETUP del BIOS, **ESC** il monitor del BIOS,
**F5** salta CONFIG.SYS e AUTOEXEC.BAT, **F8** chiede conferma riga per riga.

Il SETUP (anche con `SETUP` dal monitor) ha quattro pagine: **Main** (data, ora,
informazioni sul sistema), **Boot** (ordine dei dischi, attesa tasti, attesa chiavetta USB,
Quick Boot, file di avvio), **Keyboard** (layout, Num Lock, ritardo e velocità di
ripetizione), **Exit**. Tasti: frecce, Tab, Invio, +/-, F1, F9 valori predefiniti, F10 salva
ed esci, Esc esci senza salvare. Le impostazioni stanno nella NVS (`bios`/`setup`).

Direttive di CONFIG.SYS: `REM`/`;`, `SET nome=valore`, `PATH=`, `PROMPT=`, `KEYB=UK|IT|US`,
`INSTALL=programma [argomenti]` (lo esegue subito), `SHELL=programma [argomenti]` (al posto
del prompt di P4-DOS). `FILES`, `BUFFERS`, `STACKS`, `FCBS`, `LASTDRIVE`, `DOS`, `BREAK` di un
CONFIG.SYS MS-DOS sono accettate e ignorate; `DEVICE` è segnalata come non supportata.

## Formato dei programmi

ELF32 RISC-V (`rv32imafc`, `ilp32f`) collegato all'indirizzo 0 con le rilocazioni
(`--emit-relocs`), sezione `.note.p4dos` (versione API, stack, flag). Il loader lo copia in
PSRAM, lo riloca, sincronizza le cache e lo esegue in un task proprio; memoria e file lasciati
aperti vengono liberati all'uscita. Ingresso: `_start(api, argc, argv)` del crt0 → `main()`.
La newlib (nano) è collegata staticamente e le sue chiamate di sistema passano per l'API
(`sdk/include/p4dos.h`, tabella solo in aggiunta).

## Compilare

BIOS (da Git Bash, come gli altri progetti):

```
MSYSTEM= powershell -NoProfile -ExecutionPolicy Bypass -Command 'Remove-Item env:MSYSTEM -ErrorAction SilentlyContinue; . C:\esp\v6.1.1\esp-idf\export.ps1 *> $null; Set-Location C:\Users\max_s\ESP32-Workspace\p4dos\bios; idf.py -p COM7 build flash'
```

Sistema e programmi (Python del venv di IDF):

```
PY=C:/Users/max_s/.espressif/python_env/idf6.1_py3.13_env/Scripts/python.exe
$PY -I sdk/tools/p4cc.py -o build/KERNEL.ELF os/kernel.c
$PY -I sdk/tools/p4cc.py -o build/HELLO.ELF programs/hello/hello.c
```

Installazione sulla SD dalla seriale (resetta la scheda, entra nel monitor, verifica il CRC):

```
$PY -I tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' build/HELLO.ELF 'C:\P4DOS\BIN\HELLO.ELF' disk/AUTOEXEC.BAT 'C:\AUTOEXEC.BAT' --boot
```

In alternativa si copiano i file sulla SD o sulla chiavetta dal PC.

## Limiti

- un crash di un programma riavvia la scheda (protezione U-mode/PMP: fase successiva);
- newlib-nano: `printf` senza `%lld`/`%llu`; `opendir` della libc non disponibile (usare `p4dos_api->d_open`);
- niente redirezione `>`/`|` nella shell; orologio non mantenuto allo spegnimento (`DATE`/`TIME`);
- solo FAT12/16/32 (niente exFAT).
