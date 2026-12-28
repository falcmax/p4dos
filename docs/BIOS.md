# P4-DOS BIOS

Il BIOS è il firmware in flash dell'Olimex ESP32-P4-PC (`bios/`, progetto ESP-IDF 6.1.1). Avvia
la scheda, gestisce l'hardware e offre ai programmi la tabella delle API (vedi [API.md](API.md)).
Il sistema operativo vero e proprio, l'interprete dei comandi, sta su disco (vedi [OS.md](OS.md)).

Versione: BIOS 0.3, API 6.

## Hardware gestito

| Periferica | Uso |
|---|---|
| ESP32-P4, 2 core a 360 MHz, 32 MB PSRAM | il BIOS sul core 0, i programmi sul core 1 |
| Flash 16 MB | NVS (0x9000, 24 KB) e BIOS (`factory`, 4 MB) |
| HDMI 1280×720 (DSI → bridge) | console testo CP437 e grafica, tre frame buffer |
| USB-C seriale (COM7, 115200) | console speculare (colori ANSI, UTF-8) e tastiera |
| USB host (TinyUSB, anche dietro hub) | tastiera e mouse HID, chiavetta (D:), tastiere e controller USB MIDI |
| microSD (SDMMC) | disco C: |
| Ethernet (PHY IP101) | DHCP o indirizzo statico, NTP, server SSH/SFTP/SCP |
| ES8311 (jack 3,5 mm) | suono a 44100 Hz stereo |
| JPEG codec, PPA | decodifica/codifica JPEG, scala, rotazione e blend in hardware |

## Avvio (POST)

`app_main` (`bios/main/main.c`) segue questo ordine:

1. NVS e impostazioni del SETUP (`setup_load`).
2. Console HDMI nel modo testo scelto, banner, test della memoria (saltato con Quick Boot).
3. File system DOS, grafica, immagini, suono, loader.
4. Dischi: C: (microSD) montata una volta; D: (chiavetta) collegabile a caldo.
5. Tastiera USB, impostazioni della tastiera, rete.
6. Riepilogo (video, suono, tastiera, rete, dischi), eventuale attesa della chiavetta USB; poi
   la riga `Mouse:` se un mouse USB è collegato (con `, with wheel` se ha la rotella) e la riga
   `MIDI:` con il nome del primo dispositivo USB MIDI (`and others` se sono di più).
7. Attesa dei tasti di avvio:

| Tasto | Effetto |
|---|---|
| CANC o F2 | SETUP del BIOS |
| ESC | monitor del BIOS |
| F5 | salta CONFIG.SYS e AUTOEXEC.BAT (`P4BOOT=CLEAN`) |
| F8 | chiede conferma per ogni riga di CONFIG.SYS (`P4BOOT=STEP`) |

8. Cerca `\P4DOS\KERNEL.ELF` sui dischi nell'ordine del SETUP (C D, D C, solo C, solo D),
   imposta `COMSPEC` e lo esegue come primo programma. Senza sistema: *Non-System disk or disk
   error* (un tasto riprova, ESC apre il monitor). Quando la shell termina, un tasto riavvia.

Ctrl+Alt+Canc sulla tastiera USB riavvia la scheda in ogni momento.

## SETUP

Si apre con CANC/F2 al POST o con `SETUP` dal monitor; si disegna sempre a 80×25.

| Pagina | Contenuto |
|---|---|
| Main | data, ora, fuso orario (con ora legale), modo testo di avvio, informazioni sul sistema |
| Boot | ordine dei dischi, attesa dei tasti, attesa della chiavetta USB, Quick Boot, file di avvio |
| Keyboard | layout (UK, IT, US), Num Lock all'avvio, ritardo e velocità di ripetizione |
| Network | Ethernet, server SSH, ora da internet, modo dell'indirizzo (DHCP o statico) con indirizzo, maschera, gateway e DNS statici, password SSH, stato del collegamento |
| Exit | salva ed esci, esci senza salvare, valori predefiniti |

Tasti: frecce, Tab, Invio, +/-, F1 aiuto, F9 valori predefiniti, F10 salva ed esci (riavvia),
Esc esci senza salvare. Negli indirizzi IP Tab, Invio o `.` passano al numero seguente, le cifre
lo scrivono (tre cifre passano al seguente), +/- lo cambiano, Backspace toglie una cifra. Le
impostazioni stanno nella NVS (namespace `bios`, chiave `setup`; un record più corto di un BIOS
precedente tiene i valori predefiniti dei campi nuovi: DHCP, 192.168.1.119/24, gateway e DNS
192.168.1.1). Scrivere la NVS disattiva la cache, quindi lo stack di chi scrive deve essere in RAM
interna: `bios_flash_call` fa il lavoro in un task breve con lo stack interno quando chi chiama
(un programma, per esempio `IPCONFIG /STATIC` o `KEYB`) ha lo stack in PSRAM (prima: assert in
`cache_utils.c` e riavvio).

## Monitor

Una riga di comando minima in flash, utile senza un sistema su disco. Si apre con ESC al POST o
dal messaggio *Non-System disk*.

| Comando | Effetto |
|---|---|
| `BOOT` | avvia il sistema dal disco |
| `RUN file.elf` | esegue un programma |
| `DIR [path]` | elenca una cartella |
| `CD path`, `C:`, `D:` | cambia cartella o disco |
| `DEL file` | cancella un file |
| `RECV path size` | riceve un file in base64 dalla seriale (usato da `tools/p4upload.py`) |
| `KEYB UK\|IT\|US` | layout della tastiera |
| `SETUP` | SETUP del BIOS |
| `KBDINFO` | statistiche della tastiera e dell'USB |
| `REBOOT` | riavvia |

`tools/p4upload.py` resetta la scheda, entra nel monitor, invia i file e ne verifica il CRC:

```
$PY -I tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' --boot
```

## Console

`bios/main/console.c`. Testo in code page 437 su HDMI e, in parallelo, sulla seriale con colori
ANSI e conversione in UTF-8. I tasti arrivano in un'unica coda dalla tastiera USB e dalla
seriale (le sequenze ANSI e l'UTF-8 sono tradotti nei codici P4-DOS).

| Modo | Celle | Font |
|---|---|---|
| 0: 80×25 | 16×28 | VGA 8x16 ingrandito (predefinito) |
| 1: 160×45 | 8×16 | VGA 8x16 |
| 2: 160×60 | 8×12 | 8x12 ricavato dal VGA 8x16 |
| 3: 160×80 | 8×9 | 8x8 ricavato dal VGA 8x16, una riga vuota tra le righe |

Il disegno sullo schermo lo fa un task di render sul core 0 (priorità 3) che ridisegna solo le
celle cambiate; lo scroll di una riga non ridisegna tutto: sposta il frame buffer in alto con
il DMA (`esp_async_memcpy`, GDMA AXI, da PSRAM a PSRAM) e disegna solo la riga nuova, quindi chi
stampa molto non ferma più il core dei programmi (prima il render girava sul core 1 e uno scroll
costava circa 100 ms di CPU). Se il DMA non c'è, ridisegna tutto lo schermo.

Il carattere `\a` suona un beep (880 Hz). **Stamp** (o Ctrl+] dalla seriale) salva lo schermo,
testo o grafica, in `C:\SCREEN\SHOTnnnn.JPG`; un breve beep acuto (1500 Hz) conferma che il file è
stato scritto. Se manca il beep lo screenshot non è riuscito (per esempio poca PSRAM libera: serve
un blocco di 2,7 MB).

## Tastiera

`bios/main/kbd.c` e `usb_hid.c`. Tastiere USB full e low speed anche dietro un hub (TinyUSB, lo
stesso host della chiavetta). Layout UK, IT e US; Caps, Num e Scroll Lock con i LED; ripetizione
regolabile. Codici restituiti: caratteri CP437 da 0x01 a 0xFF oppure 0x100 + scan code PC (frecce,
F1-F12, ...). Shift, Ctrl e Alt sinistro con i tasti funzione, Ctrl con i tasti di movimento e
Alt con lettere e cifre danno i codici estesi del BIOS dei PC (tabella in [API.md](API.md)).
Una tastiera low speed dietro l'hub a volte manda il report di 8 byte in due pezzi (6+2, 5+3) e
uno dei due si perde: la testa si usa subito (i tasti mancanti valgono su), la coda la completa.
Una coda vuota arrivata senza testa mentre ci sono tasti premuti è un rilascio con la testa
persa: i tasti vanno su e i modificatori restano (prima veniva ignorata e il tasto restava giù
ripetendosi, per esempio Invio fino al tasto successivo). Nel log di Ctrl+\ è la riga `L`.
Ogni tasto viaggia nella coda con i modificatori premuti (bit 16 e oltre); `con_getkey` restituisce
il codice e tiene i modificatori per `con_key_mods` (API 6). Dalla seriale i modificatori delle
sequenze xterm (`ESC [ 1 ; 2 A` = Shift+su, `ESC [ 15 ; 5 ~` = Ctrl+F5) e Esc + lettera (Alt)
vengono tradotti allo stesso modo.

Mouse (`mouse.c`): il report di boot di molti mouse non ha la rotella, quindi al collegamento
`usb_hid.c` legge il report descriptor (posizione di X, Y, rotella e pulsanti 1-3, con o senza
report ID) e passa il mouse in report protocol (SET_PROTOCOL); se il descrittore non si legge
resta in boot protocol (pulsanti e spostamento). Il parser `libusbhid` è corretto per gli usage
in lista (prima un OR li mescolava: Wheel dopo Y diventava Hat switch). Ctrl+\ sulla seriale
mostra per ogni slot HID anche `layout`, `report` e la posizione della rotella. Il puntatore si muove in pixel sullo schermo
1280x720: metà velocità per i movimenti lenti (precisi sulle celle 16x28 del testo), fino a 1,5x
per quelli veloci, con il resto frazionario tenuto per il report seguente; in modo testo la console disegna la cella sotto il
puntatore in colori invertiti, se il programma lo chiede. Gli eventi entrano nella coda dei tasti
come `P4DOS_KEY_MOUSE` (API 7, vedi [API.md](API.md)); i movimenti sono uniti in uno solo; il
doppio clic è riconosciuto dal BIOS. `exec` salva e ripristina l'impostazione del mouse di chi
lancia il programma.

Tasti speciali: Ctrl+Alt+Canc riavvia; **Ctrl+Break** ferma il programma in primo piano (dalla
seriale: Ctrl+C tre volte entro un secondo); Stamp salva lo schermo.

## Dischi e file

`bios/main/disk.c` e `dosfs.c`. C: è la microSD, D: la chiavetta USB (montaggio automatico quando
la si inserisce). FAT12, FAT16 e FAT32 (niente exFAT), nomi lunghi, maiuscole e minuscole non
distinte. Ogni disco ha la sua cartella corrente, come in DOS.

- Percorsi DOS (`C:\DIR\FILE.TXT`, `\DIR`, `..\X`), accettato anche `/`.
- Fino a 64 file e 16 cartelle aperti in tutto; ogni handle appartiene al processo che l'ha
  aperto e viene chiuso quando il processo termina.
- Gli handle 0, 1 e 2 di ogni processo sono la console, un file o NUL (redirezione, API 4).
- Le date dei file sono in ora locale secondo il fuso del SETUP.
- Attributi (sola lettura, nascosto, di sistema, archivio) e data dei file si cambiano con
  `f_chmod` e `f_utime` (API 5); FatFs rifiuta di scrivere o cancellare i file in sola lettura.

## Programmi e processi

`bios/main/loader.c`. Un programma è un ELF32 RISC-V collegato all'indirizzo 0 con le
rilocazioni conservate e una sezione `.note.p4dos` (versione API minima, stack, flag).

1. Il loader copia i segmenti in PSRAM, applica le rilocazioni assolute (R_RISCV_32, HI20,
   LO12_I, LO12_S), scrive l'immagine in memoria e invalida le cache.
2. Crea un task sul core 1 con lo stack richiesto: 32 KB se non indicato, da 8 KB a 4 MB;
   fino a 32 KB in RAM interna se c'è posto, altrimenti in PSRAM.
3. Chi lancia il programma resta fermo finché questo non termina (modello DOS: un programma in
   primo piano, chiamate annidate permesse). Il figlio eredita i canali 0-2 di chi lo lancia.
4. All'uscita il BIOS libera memoria, file e cartelle rimasti aperti, chiude il modo grafico e
   ferma suoni e musica del programma.
5. La callback audio (API 11, `proc_audio_start` / `proc_audio_stop`) è un secondo task del
   programma sul core 1 a priorità 6 con 16 KB di stack in RAM interna: `snd.c` lo sveglia dopo
   ogni blocco del mixer (`xTaskNotifyGive`) e lui chiama la callback finché lo stream non ha
   circa 12 ms di suono. Viene fermato prima di chiudere gli stream e liberare la memoria.

### Protezione

| Evento | Risultato |
|---|---|
| eccezione nel codice del programma (puntatore errato, istruzione illegale, salto fuori dal codice) | messaggio con il punto (`crash.ELF+0x2b6`), codice di uscita 255 |
| stack overflow | intercettato dalla guardia hardware dello stack, codice 255 |
| Ctrl+Break / tre Ctrl+C | `^Break - X stopped`, codice 254 (rifiutato se il programma è dentro una chiamata al BIOS) |
| eccezione o stack overflow nella callback audio | il task audio si ferma, il `break_task` porta il task principale all'uscita con codice 255 |

Non protetto: una scrittura errata in RAM valida del BIOS, un errore dentro una chiamata al
BIOS (riavvia la scheda). La shell non si può fermare.

## Grafica, immagini, suono

- **Grafica** (`gfx.c`): surface in PSRAM allineate a 128 byte; lo schermo del programma viene
  scalato a 1280×720 dalla PPA in uno dei tre frame buffer e mostrato dal vertical blank
  successivo (niente tearing, al massimo 60 fps). Il modo `DIRECT` disegna nella memoria video.
- **Immagini** (`img.c`): JPEG baseline con il decoder hardware, PNG con l'inflate della ROM del
  chip, BMP; salvataggio in JPEG (encoder hardware) o BMP.
- **Suono** (`snd.c`, `snd_dec.c`): un task mixer a 44100 Hz stereo con 32 voci, 4 stream dei
  programmi, uno stream di musica in sottofondo letta da disco e un tono tipo PC speaker.
  Decodifica WAV, MP3 (minimp3), Ogg Vorbis (stb_vorbis) e FLAC (dr_flac, pubblico dominio o
  MIT-0; oltre 2 canali tiene i primi due). Volume della musica (`snd_music_volume`) e pausa
  dei suoni di un programma (`snd_pause`: il mixer salta le sue voci e i suoi stream, la musica
  aspetta con l'anello pieno) dall'API 9. `kbd.c` tiene lo stato dei tasti USB per `kbd_state`.
  Volume generale (`snd_volume`, `VOLUME`): 80 all'avvio, sulla curva 1-100 → da -40 a +6 dB del
  DAC (`esp_codec_dev_set_vol_curve`); la curva predefinita di esp_codec_dev era 0-100 → -50..0 dB
  e il vecchio 70 dava -15 dB, troppo basso sull'uscita di linea. Callback audio dall'API 11
  (`snd_audio_start`): vedi il punto 5 dei processi.

## MIDI

`midi.c` usa il driver MIDI host di TinyUSB (`class/midi/midi_host.c`, `CFG_TUH_MIDI 4` in
`components/tinyusb_host/include/tusb_config.h`). Tutto gira nel task USB (`usb_hid.c`):

- **ingresso**: ogni pacchetto USB-MIDI di 4 byte diventa un `p4dos_midi_t` in un anello di 1024
  messaggi, con l'ora d'arrivo, la porta e il cavo. La lunghezza viene dal byte di stato (alcuni
  dispositivi non mettono il CIN giusto); per le SysEx dal CIN. Un anello pieno scarta i nuovi;
- **uscita**: `midi_write` mette i byte in un anello di 1 KB per porta, e il task USB li passa a
  `tuh_midi_stream_write` (`midi_poll`, dopo ogni `tuh_task`), perché TinyUSB va chiamato solo
  dal suo task;
- **nome**: al collegamento il BIOS chiede la stringa del prodotto (`tuh_descriptor_get_product_string`);
  finché non arriva il nome è `USB MIDI vid:pid`.

**Driver DWC2** (`hcd_dwc2.c`, modo slave): una tastiera MIDI è Full-Speed dietro l'hub
High-Speed, quindi il suo endpoint bulk IN si interroga con split transaction; finché non si
preme un tasto risponde NAK a ogni complete split, e il driver riprovava subito: circa 200000
interrupt al secondo, che lasciavano senza CPU il BIOS (schermo che lampeggia, suono
distorto). Dopo ogni NAK un bulk IN con split aspetta 8 SOF (1 ms) prima del token
successivo (`in_wait`, ripreso in `handle_sof_irq`).

**Tempi degli split periodici.** La causa principale dei tasti persi o ripetuti era il momento
in cui partono gli split. Gli start split periodici (tastiera, mouse) ora partono solo nei
microframe 0-3 del frame (`periodic_split_late`: altrimenti l'endpoint aspetta, tramite
l'handler del SOF, il primo microframe buono); partiti tardi, il TT non finiva la transazione a
bassa velocità entro il frame e l'interrogazione finiva in NYET dopo NYET (prima 1 su 5 con il
limite di 3 NYET). Le interrogazioni bulk con split di un dispositivo inattivo (la tastiera MIDI)
partono solo nei microframe 6-7, così la loro transazione full-speed non occupa il bus del TT
mentre serve la tastiera: con la Korg collegata le interrogazioni della tastiera abbandonate sono
passate dal 15% allo 0,4%. Il limite di NYET di un complete split periodico è 6
(`HCD_XFER_PERIOD_SPLIT_NYET_MAX` 7, era 3). BMDS (da cui viene questo driver) aveva lo stesso
problema e lo correggeva con SET_IDLE 500 ms, che la tastiera SiGma 1c4f:007c ignora.

Con un dispositivo full-speed attivo sullo stesso Transaction Translator dell'hub (uno solo per
tutte le porte) il report di 8 byte della tastiera a bassa velocità scavalca spesso il confine
di un microframe: il complete split restituisce la prima parte con PID **MDATA** e il resto
arriva con il complete split del microframe dopo. Il driver chiudeva il trasferimento alla
prima parte (report a pezzi, coda spesso persa: caratteri mancanti, tasti che si ripetono).
Ora `handle_rxflvl_irq` ricorda il PID di ogni pacchetto e, dopo un MDATA, `handle_channel_in_slave`
fa un altro complete split per il resto del buffer; se non arriva (NAK, errore, troppi NYET,
frame overrun) consegna la parte ricevuta, che `usb_hid.c` tratta come un report a pezzi.
L'interrupt di halt resta abilitato durante la continuazione: un frame overrun ferma il canale
e senza di esso il trasferimento restava appeso per sempre. Un errore di transazione (XactErr)
su un complete split periodico fa ripetere il complete split nel microframe dopo (fino a 3
errori): il TT ha ancora il dato, che il dispositivo considera consegnato; il driver ripartiva
con uno start split e il dato andava perso (un rilascio perso: il tasto si ripeteva fino al
tasto seguente, o per sempre). Il dump conta per ogni endpoint periodico gli esiti
(`kick`, `nak`, `nyet`, `xerr`, `frmor`...). I pacchetti USB MIDI il cui CIN non
corrisponde al byte di stato vengono scartati (`bad packets`): un pacchetto rovinato dava
messaggi spuri, per esempio un Program Change. Ctrl+\ sulla seriale stampa anche gli interrupt
USB al secondo, i canali DWC2 in uso, i PID e le lunghezze dei dati periodici con split, le
continuazioni MDATA, i report della tastiera interi e a pezzi (con la coda arrivata o persa), i
dispositivi collegati, le porte MIDI e gli ultimi 16 messaggi MIDI.

L'anello ha un lettore alla volta: la prima `midi_read` di un programma scarta quello che è
arrivato prima (le note suonate mentre c'era la shell), e la fine del programma (`midi_proc_end`)
libera il lettore. Lo stream audio dà `snd_stream_queued` (API 10) per tenere bassa la latenza.

## Rete

`bios/main/net.c` e il componente `wolfssh_server`. Ethernet con DHCP o con l'indirizzo statico
del SETUP (`apply_static`: DHCP fermato, `esp_netif_set_ip_info` e il DNS, prima del collegamento
e di nuovo a ogni collegamento del cavo; `net_config`, API 12, lo cambia senza riavviare). Il POST
mostra quale (`address from DHCP` o `static address ...`). Con la rete l'orologio
si regola da `pool.ntp.org` all'avvio e poi ogni ora (l'orologio conta in UTC, il fuso del
SETUP dà l'ora locale).

Server SSH (wolfSSH, solo SFTP e SCP; niente shell): utente `p4dos`, password `p4dos` di
default (si cambia nel SETUP). La chiave dell'host e la password stanno nella NVS.

- I dischi sono `/C` e `/D` (anche `C:/...` e `D:\...`). `/` è una cartella virtuale che elenca
  i dischi presenti; un percorso senza disco (`/P4DOS/BIN`) è su C:. La sessione SFTP parte da
  `/C`.
- Velocità: circa 1 MB/s verso la SD, 1,4 MB/s in scrittura e 1,6 MB/s in lettura sulla chiavetta.
- `ls -l` mostra solo i nomi.

API di rete per i programmi (API 8, `bios/main/netapi.c`): DNS con `getaddrinfo` di lwIP, ping
con un socket raw ICMP, socket TCP/UDP lwIP in una tabella di 8 con il processo proprietario
(chiusi da `sock_proc_end` alla fine del programma). I socket sono non bloccanti: ogni attesa è
una `select` a passi di 100 ms che guarda `proc_break_pending()`, perché Ctrl+Break ferma un
programma solo mentre esegue il suo codice (il loader segna `break_req` prima di provarci).
Finestra TCP 32 KB: circa 670 KB/s da un server in Inghilterra.

```
scp HELLO.ELF p4dos@192.168.1.113:/C/P4DOS/BIN/
sftp p4dos@192.168.1.113
```

## Variabili d'ambiente impostate dal BIOS

| Variabile | Significato |
|---|---|
| `COMSPEC` | percorso di KERNEL.ELF, per esempio `C:\P4DOS\KERNEL.ELF` |
| `P4BOOT` | `CLEAN` (F5, o file di avvio disattivati nel SETUP) oppure `STEP` (F8) |

## Sorgenti

| File | Contenuto |
|---|---|
| `main.c` | POST, ordine di avvio |
| `console.c`, `font_*.c` | console testo, font |
| `kbd.c`, `usb_hid.c` | tastiera |
| `mouse.c` | mouse |
| `midi.c` | USB MIDI (API 10) |
| `disk.c`, `sdcard.c`, `dosfs.c` | dischi e servizi file DOS |
| `loader.c` | loader ELF, processi, protezione |
| `api.c` | la tabella delle API |
| `gfx.c`, `img.c` | grafica e immagini |
| `snd.c`, `snd_dec.c`, `third_party/` | suono e decoder |
| `net.c`, `components/wolfssh_server` | rete, NTP, SSH |
| `netapi.c` | DNS, ping e socket per i programmi (API 8) |
| `setup.c` | SETUP |
| `monitor.c` | monitor |

## Compilare e installare

Da Git Bash:

```
MSYSTEM= powershell -NoProfile -ExecutionPolicy Bypass -Command 'Remove-Item env:MSYSTEM -ErrorAction SilentlyContinue; . C:\esp\v6.1.1\esp-idf\export.ps1 *> $null; Set-Location C:\Users\max_s\ESP32-Workspace\p4dos\bios; idf.py -p COM7 build flash'
```

Il sistema e i programmi si compilano con l'SDK ([API.md](API.md#compilare-un-programma)) e si
copiano sul disco via SFTP/SCP, con `p4upload.py` o togliendo la scheda.
