# P4-DOS

Sistema operativo stile MS-DOS per l'Olimex ESP32-P4-PC (ESP-IDF 6.1.1).

| Livello | Dove | Cosa |
|---|---|---|
| BIOS + API | flash (`bios/`) | POST, console HDMI CP437 (80×25, 160×45, 160×60, 160×80) + seriale, tastiera USB (IT/US/UK, con Shift/Ctrl/Alt), mouse USB, MIDI USB, C: microSD, D: chiavetta USB, Ethernet + server SSH/SFTP/SCP, grafica (PPA), immagini (JPEG hardware, PNG, BMP), suono (ES8311: mixer, WAV/MP3/OGG/FLAC), loader ELF, tabella API, monitor |
| Sistema | disco, `\P4DOS\KERNEL.ELF` (`os/`) | interprete dei comandi, `.BAT`, `AUTOEXEC.BAT` |
| Programmi | disco, `.ELF` (`programs/`) | compilati con l'SDK (`sdk/`) |

Al reset il BIOS cerca `\P4DOS\KERNEL.ELF` su C:, poi su D:. ESC durante il POST apre il monitor del BIOS.

Documentazione: [BIOS](docs/BIOS.md) (avvio, SETUP, monitor, hardware, rete), [API](docs/API.md)
(riferimento per scrivere programmi) e [sistema operativo](docs/OS.md) (comandi, batch,
CONFIG.SYS, redirezione).

Comandi su file e cartelle: `DIR` (`/W /P /B /S /A:attr /O:ordine`, `DIRCMD`), `COPY` (`A+B`,
`COPY CON`, `/Y`), `XCOPY` (alberi di cartelle, `/S /E /Y /Q /H`), `MOVE`, `DEL`, `DELTREE`, `REN`,
`MD`, `RD`, `ATTRIB` (+R +H +S +A, `/S`), `TREE` (`/F /A`), `TYPE`, `MORE`, `FIND`, `SORT`; nei batch
anche `CHOICE`. `EDIT` è l'editor di testo a tutto schermo, `FM` (P4 Commander) il gestore di
file a due pannelli con copia, spostamento, cancellazione, visualizzatore e riga di comando.
`IDE` è l'ambiente di sviluppo C nello stile di Turbo C: editor con colori della sintassi, più
file, compilazione con `CC` (F9), errori con salto alla riga, esecuzione (Ctrl+F9).
`KERNEL /C comando` esegue un comando della shell da un programma. L'elenco completo è in
[OS.md](docs/OS.md).

## Struttura su disco

```
\P4DOS\KERNEL.ELF     sistema
\P4DOS\BIN\*.ELF      comandi esterni (nel PATH)
\P4DOS\TCC\          header e librerie del compilatore CC
\CONFIG.SYS           letto all'avvio, prima di AUTOEXEC.BAT
\AUTOEXEC.BAT         eseguito all'avvio
```

## Avvio, SETUP e CONFIG.SYS

Durante il POST: **CANC** (o F2) apre il SETUP del BIOS, **ESC** il monitor del BIOS,
**F5** salta CONFIG.SYS e AUTOEXEC.BAT, **F8** chiede conferma riga per riga.

Il SETUP (anche con `SETUP` dal monitor) ha cinque pagine: **Main** (data, ora, fuso orario, modo testo,
informazioni sul sistema), **Boot** (ordine dei dischi, attesa tasti, attesa chiavetta USB,
Quick Boot, file di avvio), **Keyboard** (layout, Num Lock, ritardo e velocità di
ripetizione), **Network** (Ethernet, ora da internet, server SSH, password SSH, stato del collegamento), **Exit**. Tasti: frecce, Tab, Invio, +/-, F1, F9 valori predefiniti, F10 salva
ed esci, Esc esci senza salvare. Le impostazioni stanno nella NVS (`bios`/`setup`).

Direttive di CONFIG.SYS: `REM`/`;`, `SET nome=valore`, `PATH=`, `PROMPT=`, `KEYB=UK|IT|US`,
`INSTALL=programma [argomenti]` (lo esegue subito), `SHELL=programma [argomenti]` (al posto
del prompt di P4-DOS). `FILES`, `BUFFERS`, `STACKS`, `FCBS`, `LASTDRIVE`, `DOS`, `BREAK` di un
CONFIG.SYS MS-DOS sono accettate e ignorate; `DEVICE` è segnalata come non supportata.

## Modi testo

| Modo | Celle | Font |
|---|---|---|
| 80×25 | 16×28 | VGA 8x16 ingrandito (predefinito) |
| 160×45 | 8×16 | VGA 8x16 |
| 160×60 | 8×12 | 8x12 ricavato dal VGA 8x16 (`bios/main/font_8x12.c`) |
| 160×80 | 8×9 | 8x8 ricavato dal VGA 8x16 (`bios/main/font_8x8.c`), una riga vuota tra le righe |

Il modo di avvio si sceglie nel SETUP (Main, Text Mode); `MODE 160x60`, `MODE 80` o
`MODE CON COLS=160 LINES=45` lo cambiano fino al reset, `MODE` mostra quello attuale. I
programmi usano `p4dos_api->con_mode` e `con_size`. Il SETUP si disegna sempre a 80×25.

## Redirezione e pipe (API 4)

Come in DOS: `DIR > ELENCO.TXT` scrive l'uscita in un file, `>>` aggiunge in fondo, `> NUL` la
butta via, `SORT < NOMI.TXT` legge l'ingresso da un file, `DIR | SORT | MORE` passa l'uscita di un
comando al successivo; `2>` manda in un file i messaggi d'errore dei programmi (stderr), `> file 2>&1`
uscita ed errori insieme. Le pipe girano un comando dopo l'altro attraverso file temporanei
`P4PIPE0.TMP`/`P4PIPE1.TMP` in %TEMP% (se la cartella esiste) o in `\P4DOS` del disco di avvio,
cancellati alla fine.

Ogni programma ha i suoi canali 0, 1 e 2, ereditati da chi lo lancia: `p4dos_api->f_redirect(std, fd)`
li manda a un file aperto, a `P4DOS_STD_CON` o `P4DOS_STD_NUL` e restituisce l'impostazione
precedente (`P4DOS_STD_QUERY` chiede soltanto). Così `printf` di un programma qualsiasi finisce nel
file; `isatty()` dice se il canale è ancora la console.

Filtri interni: `MORE [file]` (una schermata alla volta, Q o Esc per uscire), `FIND [/V /C /N /I]
"testo" [file]` (stato di uscita 0 se trovato, 1 se no) e `SORT [/R] [/+n] [file]` (senza
distinzione tra maiuscole e minuscole). Con l'uscita rediretta TYPE /P, DIR /P e MORE non fanno pause.

## Grafica, immagini e suono (API 3)

Tutto nel BIOS in flash, per ogni programma (`sdk/include/p4dos.h`):

- **Modo grafico**: `gfx_open(w, h, formato, flag)` dà una *surface* schermo della risoluzione
  voluta (320×240, 320×200, 640×480, 1280×720...) in I8 (256 colori con palette), RGB565,
  RGB888 o ARGB8888. `gfx_present` la porta sull'uscita HDMI 1280×720 scalata dalla **PPA**
  del P4 (pixel quadrati e bande nere, oppure `P4DOS_GFX_STRETCH`, `P4DOS_GFX_INTEGER`,
  rotazione `P4DOS_GFX_ROT90/180/270`) con tre frame buffer: niente tearing, 60 Hz al
  massimo, nessun frame perso. `P4DOS_GFX_DIRECT` fa disegnare direttamente nella memoria
  video a 1280×720. `gfx_close` torna al testo, che si ridisegna.
- **Disegno** su qualsiasi surface (`gfx_new`): `gfx_fill` (PPA per i blocchi grandi),
  `gfx_pixel`, `gfx_line`, `gfx_rect`, `gfx_circle`, `gfx_text` (font del BIOS 8x8, 8x12,
  8x16, ingranditi), `gfx_blit` (con conversione di formato, colore trasparente, specchio,
  alpha), `gfx_stretch` (scala da 1/16 a 255 volte, rotazione e specchio in hardware),
  `gfx_blend` (alpha blending in hardware). Ogni surface ha un rettangolo di clip e i pixel
  sono accessibili direttamente.
- **Immagini**: `img_load`/`img_decode` per JPEG (decoder hardware, baseline), PNG (tutti i
  tipi, interlacciati compresi; inflate della ROM del chip) e BMP; `img_decode` può decodificare
  dentro una surface esistente (fotogrammi video). `img_save` in JPG (encoder hardware) o BMP.
- **Suono** sul codec ES8311 (uscita jack): mixer a 44100 Hz stereo con 32 voci (`snd_play`:
  campioni 8/16 bit mono/stereo a qualsiasi frequenza, volume, pan, loop, intonazione con
  `snd_voice`), stream che il programma riempie (`snd_stream_open/write`), musica in sottofondo
  da file (`snd_music`), tono stile PC speaker (`snd_tone`, usato anche dal carattere `\a`),
  volume generale. `snd_load` decodifica in memoria WAV (PCM 8/16/24/32 bit e float), MP3
  (minimp3), Ogg Vorbis (stb_vorbis) e FLAC (dr_flac).
- Quando un programma termina, anche per un crash o Ctrl+Break, il BIOS chiude il modo
  grafico, ferma le sue voci, i suoi stream e la sua musica e libera surface e suoni.

Comandi: `PLAY file [/L]` suona un WAV/MP3/OGG/FLAC in sottofondo (`/L` in loop, `PLAY` da solo lo
ferma), `VOLUME [0-100]`. **Stamp** sulla tastiera (Ctrl+] da terminale seriale) salva lo
schermo in `C:\SCREEN\SHOTnnnn.JPG`.

Programmi: `VIEW file|*.JPG ...` (visualizzatore: Spazio/frecce, Home, I, Esc) e `GFXDEMO [1-6]`
(primitive, sprite, plasma con palette, PPA, modo diretto, suono; `GFXDEMO 6 file` suona anche
un file con `snd_load`). Prestazioni misurate: 320×240 → 960×720 a 60 fps (la PPA impiega
11-12 ms per frame), JPEG 1920×1080 decodificato in circa 100 ms.

`BLOCKS` (`programs/blocks`) è un gioco a blocchi che cadono scritto come progetto di prova per
le API di grafica e suono e compilato sulla scheda: `CC -o BLOCKS.ELF MAIN.C GAME.C DRAW.C SOUND.C`
(o `IDE BLOCKS.PRJ` e F9), circa 2 s.

`DOMINIUM` (`programs/risk`, su D: in `\RISK`) è un gioco di strategia e conquista del mondo
da 2 a 6 eserciti, umani o del computer (3 livelli), sulla mappa `RISK.PNG` (720×480) con i
42 territori ricavati da `RISK.TER`. Ha la schermata di caricamento, il menu con le opzioni e
la partita completa: schieramento, rinforzi, carte, attacchi con i dadi animati, spostamenti,
obiettivi Mondo, Missioni o Capitali. Si gioca con mouse e tastiera; testi del gioco in inglese.
La musica alterna due brani originali (una marcia e un notturno) suonati dal vivo nel callback audio. Si compila sulla scheda con
`IDE DOMINIUM.PRJ` e F9, oppure
`CC -O2 main.c draw.c menu.c music.c world.c game.c ai.c play.c -o DOMINIUM.ELF`.

## MIDI USB (API 10)

Le tastiere e i controller USB MIDI si collegano a una porta USB (anche dietro l'hub) e il POST
li elenca nella riga `MIDI:`. I programmi leggono i messaggi con `midi_read` e ne mandano con
`midi_write`. `MIDI` (`programs/midi`) è un monitor dei messaggi con un sintetizzatore a 16
voci che suona le note con circa 25 ms di latenza (`snd_stream_queued`); il sorgente si compila
anche sulla scheda: `CC -o MIDIT.ELF MIDI.C`. `PROPHET` (`programs/prophet`, su D: in
`\PROPHET`) è P4-5 POLYSYNTH, un sintetizzatore polifonico analogico (2 oscillatori, filtro a 4
poli, poly-mod, 40 programmi) suonabile da MIDI o dalla tastiera del PC, con circa 12 ms di
latenza grazie alla callback audio dell'API 11 (`snd_audio_start`); si compila sulla scheda con
`IDE PROPHET.PRJ` e F9 (circa 2 s).

## Rete e trasferimento file

Ethernet (PHY IP101) con indirizzo da DHCP o statico (pagina Network del SETUP, o
`IPCONFIG /STATIC 192.168.1.119` e `IPCONFIG /DHCP` dalla shell); `IPCONFIG` mostra collegamento,
indirizzo, MAC e stato del server. Il BIOS ha un server SSH (wolfSSH) che accetta solo SFTP e
SCP: utente `p4dos`, password predefinita `p4dos` (si cambia nella pagina Network del SETUP).
I dischi sono `/C` e `/D` (anche `C:/...`, `D:\...`); un percorso senza disco è su C:.

```
scp HELLO.ELF p4dos@192.168.1.103:/C/P4DOS/BIN/
scp p4dos@192.168.1.103:D:/dati.bin .
sftp p4dos@192.168.1.103
```

Circa 1 MB/s verso la SD, 1,4 MB/s in scrittura e 1,6 MB/s in lettura sulla chiavetta. La
chiave dell'host e la password stanno nella NVS. wolfSSH e wolfCrypt sono GPLv3.

Con la rete attiva l'orologio si regola da `pool.ntp.org` (NTP) all'avvio e poi ogni ora;
l'orologio conta in UTC e il fuso orario del SETUP (ora legale compresa) dà l'ora locale di
`DATE`, `TIME` e delle date dei file.

Un programma legge lo stato della rete con `p4dos_api->net_info` (API versione 2) e usa la rete
con l'API 8: `net_resolve`, `net_ping` e socket TCP/UDP (`sock_*`). Programmi: `PING host`,
`NSLOOKUP nome`, `WGET http://...` (HTTP, niente HTTPS).

## Formato dei programmi

ELF32 RISC-V (`rv32imafc`, `ilp32f`) collegato all'indirizzo 0 con le rilocazioni
(`--emit-relocs`), sezione `.note.p4dos` (versione API, stack, flag). Il loader lo copia in
PSRAM, lo riloca, sincronizza le cache e lo esegue in un task proprio; memoria e file lasciati
aperti vengono liberati all'uscita. Ingresso: `_start(api, argc, argv)` del crt0 → `main()`.
La newlib (nano) è collegata staticamente e le sue chiamate di sistema passano per l'API
(`sdk/include/p4dos.h`, tabella solo in aggiunta).

## Protezione dei programmi

Un programma che va in errore termina e si torna al prompt, senza riavviare la scheda:

```
crash.ELF crashed: Store access fault at crash.ELF+0x2b6, address 0x00000000
```

- eccezioni nel codice del programma (accesso a indirizzo non valido, istruzione illegale,
  salto fuori dal codice: viene indicato il punto di chiamata) → codice di uscita 255;
- stack overflow: lo intercetta la guardia hardware dello stack (`Stack overflow at ...`);
- **Ctrl+Break** sulla tastiera USB, oppure **Ctrl+C tre volte entro un secondo** (da terminale
  seriale), ferma il programma in primo piano (`^Break - X stopped`, codice 254). Se in quel
  momento il programma è fermo dentro una chiamata al BIOS (attesa di un tasto, I/O) il comando
  viene rifiutato: premere un tasto o riprovare;
- memoria e file del programma vengono liberati come in un'uscita normale.

`programs/crash/crash.c` (CRASH.ELF) prova i casi: `CRASH NULL | READ | ILL | JUMP | STACK | LOOP`.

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
$PY -I sdk/tools/p4cc.py -o build/GFXDEMO.ELF programs/gfxdemo/gfxdemo.c
$PY -I sdk/tools/p4cc.py -o build/VIEW.ELF programs/view/view.c
$PY -I sdk/tools/p4cc.py -o build/EDIT.ELF programs/edit/edit.c
$PY -I sdk/tools/p4cc.py -o build/FM.ELF programs/fm/fm.c
$PY -I sdk/tools/p4cc.py -O2 -o build/IDE.ELF programs/ide/ide.c
$PY -I sdk/tools/p4cc.py -o build/PING.ELF programs/net/ping.c
$PY -I sdk/tools/p4cc.py -O2 -o build/MIDI.ELF programs/midi/midi.c
$PY -I sdk/tools/p4cc.py -O2 -o build/PROPHET.ELF programs/prophet/main.c programs/prophet/engine.c programs/prophet/patch.c programs/prophet/ui.c
$PY -I sdk/tools/p4cc.py -o build/NSLOOKUP.ELF programs/net/nslookup.c
$PY -I sdk/tools/p4cc.py -o build/WGET.ELF programs/net/wget.c
$PY -I sdk/tools/p4cc.py -o build/BLOCKS.ELF programs/blocks/main.c programs/blocks/game.c programs/blocks/draw.c programs/blocks/sound.c
$PY -I sdk/tools/p4cc.py -O2 -o build/DOMINIUM.ELF programs/risk/main.c programs/risk/draw.c programs/risk/menu.c programs/risk/music.c programs/risk/world.c programs/risk/game.c programs/risk/ai.c programs/risk/play.c
```

Installazione sulla SD dalla seriale (resetta la scheda, entra nel monitor, verifica il CRC):

```
$PY -I tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' build/HELLO.ELF 'C:\P4DOS\BIN\HELLO.ELF' disk/AUTOEXEC.BAT 'C:\AUTOEXEC.BAT' --boot
```

In alternativa si copiano i file sulla SD o sulla chiavetta dal PC.

Sulla scheda stessa si compila con `CC` (TinyCC per P4-DOS, repository `tinycc-rv32` branch
`p4dos`): `CC HELLO.C` produce `HELLO.ELF`. Vedi [docs/OS.md](docs/OS.md).

## Limiti

- i programmi girano in modalità macchina come il BIOS: una scrittura errata in RAM valida del
  BIOS non viene intercettata e può bloccare o riavviare la scheda; un errore dentro una
  chiamata al BIOS fatta dal programma riavvia la scheda; la shell (KERNEL.ELF) non si può fermare;
- newlib-nano: `printf` senza `%lld`/`%llu`; `opendir` della libc non disponibile (usare `p4dos_api->d_open`);
- senza rete l'orologio non è mantenuto allo spegnimento (`DATE`/`TIME`);
- solo FAT12/16/32 (niente exFAT);
- grafica: la PPA scala a passi di 1/16 (il blocco scalato viene centrato nel rettangolo
  chiesto); JPEG solo baseline (non progressivi); niente GIF; un'immagine deve stare in PSRAM
  (circa 24 MB liberi: una foto da 12 MP non ci sta);
- SFTP: `ls -l` mostra solo i nomi (wolfSSH senza data e permessi).
