# P4-DOS API (versione 12)

Riferimento per chi scrive programmi P4-DOS. L'unico header è `sdk/include/p4dos.h`; il BIOS
passa al programma il puntatore alla tabella, che il crt0 dell'SDK mette in `p4dos_api`.
Il BIOS è descritto in [BIOS.md](BIOS.md), la shell in [OS.md](OS.md).

| Versione | Novità |
|---|---|
| 1 | console, file, cartelle, dischi, memoria, tempo, programmi, ambiente, tastiera |
| 2 | `net_info`, `con_mode` |
| 3 | grafica, immagini, suono |
| 4 | `f_redirect` (canali standard, redirezione e pipe della shell) |
| 5 | `f_chmod`, `f_utime` (attributi e data dei file) |
| 6 | `con_key_mods` e codici dei tasti con Shift, Ctrl, Alt |
| 7 | mouse: `mouse_mode`, `mouse_get`, `mouse_event`, `mouse_set`, `P4DOS_KEY_MOUSE` |
| 8 | rete: `net_resolve`, `net_ping`, `net_dns`, socket TCP/UDP `sock_*` |
| 9 | giochi: `kbd_state` (tasti tenuti premuti), `snd_music_volume`, `snd_pause`; musica e suoni FLAC |
| 10 | MIDI USB: `midi_info`, `midi_read`, `midi_write`; `snd_stream_queued` |
| 11 | callback audio: `snd_audio_start`, `snd_audio_stop` |
| 12 | indirizzo di rete statico: `net_config` |

## Regole dell'ABI

- La tabella cresce solo in fondo: nessuna voce viene spostata, tolta o cambiata.
- Le strutture che passano il confine iniziano con `uint32_t size` (da impostare a
  `sizeof(...)`) e crescono solo in fondo.
- Errori: valori negativi di errno (`-P4DOS_ENOENT`, ...); successo: >= 0. `strerror(-r)` dà il
  testo.
- La nota del programma (`.note.p4dos`) dice la versione minima che gli serve: il loader rifiuta
  di avviarlo su un BIOS più vecchio (*Program needs API version ...*). La nota del crt0 e quella
  di `P4DOS_PROGRAM` usano `P4DOS_API_VERSION`, cioè la versione dell'SDK con cui il programma è
  compilato: un programma compilato con l'SDK 6 vuole un BIOS con API 6 o successiva.
  `p4dos_api->version` dice la versione del BIOS su cui gira.

## Il primo programma

```c
#include <stdio.h>
#include "p4dos.h"

int main(int argc, char **argv)
{
	printf("Ciao da %s\n", argv[0]);
	p4dos_api->con_setattr(P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE));
	printf("premi un tasto\n");
	p4dos_api->con_getkey();
	return 0;
}
```

La newlib (nano) è collegata staticamente: `printf`, `fopen`, `malloc`, `time` ecc. passano per
le API (`sdk/crt/syscalls.c`). `malloc` usa `mem_alloc` (PSRAM). Lo stack è 32 KB; per cambiarlo:

```c
P4DOS_PROGRAM(256 * 1024, 0);   /* una volta in un sorgente */
```

## Compilare un programma

```
PY=C:/Users/max_s/.espressif/python_env/idf6.1_py3.13_env/Scripts/python.exe
$PY -I sdk/tools/p4cc.py -o build/HELLO.ELF programs/hello/hello.c
```

Opzioni di `p4cc.py`: più sorgenti, `-I dir`, `-D NOME=1`, `-O livello` (default `s`), `-l lib`,
`-v`. Usa il compilatore RISC-V di ESP-IDF (`rv32imafc`, `ilp32f`), collega all'indirizzo 0 con
`--emit-relocs` e lo script `sdk/ld/p4dos.ld`.

Sulla scheda lo stesso programma si compila con `CC HELLO.C` (TinyCC, vedi [OS.md](OS.md)):
stesso formato, stesse API, stesse librerie.

Ingresso: il loader chiama `_start(api, argc, argv)` del crt0, che chiama `main()`; il valore di
ritorno (o `exit()`) è il codice di uscita, restituito a chi l'ha lanciato con `exec`. `argv[0]` è il
percorso completo del programma.

## Console

| Funzione | Descrizione |
|---|---|
| `con_write(s, len)` | scrive testo CP437; gestisce `\n \r \b \t \a`. Va sempre allo schermo, anche con l'uscita rediretta |
| `con_getkey()` | attende un tasto: carattere CP437 o 0x100 + scan code (`P4DOS_KEY_*`) |
| `con_kbhit()` | 1 se c'è un tasto in attesa |
| `con_clear()` | pulisce lo schermo con l'attributo corrente |
| `con_gotoxy(x, y)`, `con_getxy(&x, &y)` | posizione del cursore (da 0) |
| `con_setattr(a)`, `con_getattr()` | colori: `P4DOS_ATTR(fg, bg)`, 16 colori CGA |
| `con_size(&cols, &rows)` | dimensioni del modo testo |
| `con_cursor(visible)` | mostra o nasconde il cursore |
| `con_readline(buf, max)` | editor di riga; restituisce la lunghezza, -1 con Ctrl+C |
| `con_mode(mode)` (API 2) | `P4DOS_MODE_80x25`, `_160x45`, `_160x60`, `_160x80`; -1 chiede soltanto |
| `con_key_mods()` (API 6) | i modificatori premuti con l'ultimo tasto letto da `con_getkey`: `P4DOS_MOD_SHIFT`, `_CTRL`, `_ALT` (Alt sinistro), `_ALTGR` |

Tasti principali: `P4DOS_KEY_F1`-`F12`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `HOME`, `END`, `PGUP`, `PGDN`,
`INS`, `DEL`, `ESC`, `ENTER`, `BACKSPACE`, `TAB`.

Con i modificatori (API 6) i codici sono quelli del BIOS dei PC:

| Tasti | Codice |
|---|---|
| Shift+F1-F12 | `P4DOS_KEY_SHIFT_F(n)` (0x154-0x15D, 0x187, 0x188) |
| Ctrl+F1-F12 | `P4DOS_KEY_CTRL_F(n)` (0x15E-0x167, 0x189, 0x18A) |
| Alt+F1-F12 | `P4DOS_KEY_ALT_F(n)` (0x168-0x171, 0x18B, 0x18C) |
| Ctrl+frecce, Home, End, PgUp, PgDn, Ins, Canc, Tab | `P4DOS_KEY_CTRL_LEFT`, `_RIGHT`, `_UP`, `_DOWN`, `_HOME`, `_END`, `_PGUP`, `_PGDN`, `_INS`, `_DEL`, `_TAB` |
| Shift+Tab | `P4DOS_KEY_SHIFT_TAB` (0x10F) |
| Alt+lettera | 0x100 + scan code PC della lettera (Alt+X = 0x12D) |
| Alt+1-9, 0 | 0x178-0x181 |

Shift con frecce, Home, End, PgUp e PgDn dà il tasto normale: per selezionare si guarda
`con_key_mods() & P4DOS_MOD_SHIFT`. Anche Ctrl+Invio è un Invio con `P4DOS_MOD_CTRL`. Ctrl+lettera
resta il carattere da 1 a 26. Dalla seriale i modificatori arrivano dalle sequenze xterm
(`ESC [ 1 ; m X`) ed Esc + lettera vale come Alt+lettera.

### Mouse (API 7)

Il mouse USB muove un puntatore sullo schermo (coordinate in pixel 1280x720). Gli eventi arrivano
nella stessa coda dei tasti: con `mouse_mode` un programma sceglie quali vuole, e `con_getkey`
restituisce `P4DOS_KEY_MOUSE` (0x1E0) per ciascuno; `mouse_event` dice quale. Un programma parte
senza eventi (`mouse_mode(0)`): chi non usa il mouse non vede niente. Alla fine di un programma
lanciato con `exec` chi l'ha lanciato ritrova la propria impostazione.

| Funzione | Descrizione |
|---|---|
| `mouse_mode(flags)` | `P4DOS_MOUSE_BUTTONS` (pressioni, rilasci, rotella), `_MOVE` (quando il puntatore passa a un'altra cella), `_PIXEL` (ogni movimento, per la grafica), `_CURSOR` (mostra il puntatore in modo testo: la cella in colori invertiti); restituisce i flag di prima |
| `mouse_event(&m)` | l'evento dell'ultimo `P4DOS_KEY_MOUSE` |
| `mouse_get(&m)` | lo stato adesso; restituisce 1 se c'è un mouse |
| `mouse_set(x, y)` | sposta il puntatore (pixel) |

`p4dos_mouse_t` (con `size = sizeof`): `type` (`P4DOS_MOUSE_EV_DOWN`, `_UP`, `_MOVE`, `_WHEEL`),
`x`, `y` (pixel), `col`, `row` (la cella del modo testo), `buttons` (tenuti: `P4DOS_MOUSE_LEFT`,
`_RIGHT`, `_MIDDLE`), `button` (quello premuto o rilasciato), `wheel` (> 0 lontano
dall'utente, cioè su), `clicks` (2 per il doppio clic, entro 400 ms nella stessa cella), `mods`
(`P4DOS_MOD_*` premuti), `present`.

I movimenti non si accumulano: ce n'è al massimo uno in coda, e dà la posizione nel momento in cui
viene letto.

```c
p4dos_api->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_CURSOR);
for (;;) {
	int k = p4dos_api->con_getkey();
	if (k == P4DOS_KEY_MOUSE) {
		p4dos_mouse_t m = { .size = sizeof(m) };
		p4dos_api->mouse_event(&m);
		if (m.type == P4DOS_MOUSE_EV_DOWN && m.clicks == 2)
			apri(m.col, m.row);
	}
}
```

## File

Gli handle 0, 1 e 2 sono stdin, stdout e stderr; i file aperti hanno handle >= 3.

| Funzione | Descrizione |
|---|---|
| `f_open(path, flags)` | `P4DOS_O_RDONLY/WRONLY/RDWR`, `APPEND`, `CREAT`, `TRUNC`, `EXCL`; restituisce l'handle |
| `f_close(fd)` | |
| `f_read(fd, buf, n)`, `f_write(fd, buf, n)` | byte letti o scritti; 0 a fine file |
| `f_lseek(fd, off, whence)` | `P4DOS_SEEK_SET/CUR/END`; `-ESPIPE` sulla console e NUL |
| `f_stat(path, &st)`, `f_fstat(fd, &st)` | `p4dos_stat_t`: attributi, dimensione, data (ora locale, secondi dal 1970) |
| `f_unlink`, `f_rename`, `f_mkdir`, `f_rmdir` | |
| `f_sync(fd)` | scrive su disco i dati in sospeso |
| `f_redirect(std, fd)` (API 4) | vedi sotto |
| `f_chmod(path, attr, mask)` (API 5) | porta gli attributi indicati in `mask` (`RDONLY`, `HIDDEN`, `SYSTEM`, `ARCHIVE`) ai valori di `attr`; gli altri restano. Vale per file e cartelle, non per la radice |
| `f_utime(path, mtime)` (API 5) | imposta la data di modifica (ora locale, secondi dal 1970, come in `f_stat`); anni 1980-2107 |

Attributi: `P4DOS_ATTR_RDONLY`, `HIDDEN`, `SYSTEM`, `DIR`, `ARCHIVE`, e `DEVICE` per un canale
standard che è la console o NUL. Un file in sola lettura non si apre in scrittura e non si
cancella (`-EACCES`): prima va tolto l'attributo con `f_chmod(path, 0, P4DOS_ATTR_RDONLY)`.

### Canali standard (API 4)

Ogni processo ha i suoi canali 0, 1 e 2, ereditati da chi lo lancia al momento di `exec`.
`f_redirect(std, fd)` manda il canale `std` a un file aperto (fd >= 3), a `P4DOS_STD_CON` (la
console) o a `P4DOS_STD_NUL` (le scritture spariscono, le letture danno fine file), e restituisce
l'impostazione precedente. `P4DOS_STD_QUERY` chiede soltanto. Il file resta del processo che
l'ha aperto: va chiuso dopo aver rimesso il canale com'era.

```c
int fd = p4dos_api->f_open("LOG.TXT", P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
fflush(stdout);
int old = p4dos_api->f_redirect(1, fd);
p4dos_api->exec("C:\\P4DOS\\BIN\\HELLO.ELF", 1, (char *[]){ "HELLO", NULL });
p4dos_api->f_redirect(1, old);
p4dos_api->f_close(fd);
```

Con la newlib, `isatty(1)` è 0 quando stdout è rediretto. Per una pausa o un prompt che devono
vedersi sullo schermo anche con l'uscita rediretta si usa `con_write`.

## Cartelle, dischi, percorsi

| Funzione | Descrizione |
|---|---|
| `d_open(path)`, `d_read(dh, &e)`, `d_close(dh)` | elenco di una cartella; `d_read` dà 1 per voce, 0 alla fine (`p4dos_dirent_t`) |
| `drv_get()`, `drv_set(letter)` | disco corrente (`'C'`, `'D'`) |
| `drv_info(letter, &info)` | presente, spazio totale e libero, etichetta, tipo FAT |
| `dir_get(letter, buf, max)` | cartella corrente del disco (0 = disco corrente), per esempio `C:\DIR` |
| `dir_set(path)` | cambia cartella (ed eventualmente disco) |
| `path_full(path, buf, max)` | percorso completo canonico `C:\A\B.TXT` |

`opendir` della libc non c'è: usare `d_open`.

## Memoria

| Funzione | Descrizione |
|---|---|
| `mem_alloc(size)`, `mem_free(p)`, `mem_realloc(p, size)` | PSRAM, liberata da sola quando il programma termina |
| `mem_info(&info)` | RAM interna e PSRAM: libera, totale, blocco più grande |

## Tempo

| Funzione | Descrizione |
|---|---|
| `time_ms()`, `time_us()` | dall'avvio |
| `delay_ms(ms)` | attende senza occupare la CPU |
| `time_get(&t)`, `time_set(&t)` | data e ora locali (`p4dos_time_t`, `weekday` 0 = domenica) |

## Programmi e sistema

| Funzione | Descrizione |
|---|---|
| `exec(path, argc, argv)` | esegue un `.ELF` e attende la fine; restituisce il codice di uscita (255 crash, 254 Ctrl+Break) o un errore |
| `exit(code)` | termina il programma |
| `env_get(name)`, `env_set(name, value)` | ambiente (`value` NULL toglie la variabile) |
| `env_list(i, buf, max)` | la voce i come `NOME=valore`; 0 oltre la fine |
| `reboot()` | riavvia |
| `sysinfo(&si)` | versione API e BIOS, scheda, MHz, core, revisione del chip, disco di avvio |
| `strerror(err)` | testo di un errore (err > 0) |
| `kbd_layout(name)`, `kbd_layout_name()` | layout della tastiera `UK`, `IT`, `US` |
| `net_info(&ni)` (API 2) | stato della rete: flag `P4DOS_NET_ENABLED/LINK/IP/SSH/TIME`, velocità, IP, maschera, gateway, MAC |
| `net_config(&nc, set)` (API 12) | impostazioni dell'indirizzo: `set` 0 le legge in `nc`, 1 le salva nel SETUP (NVS) e le usa subito (indirizzo statico impostato, o DHCP richiesto di nuovo). `p4dos_net_config_t`: `size`, `ip_static` (0 DHCP, 1 statico), `ip`, `netmask`, `gateway`, `dns` (4 byte ciascuno, il più significativo per primo). `-P4DOS_EINVAL` per un indirizzo non valido, `-P4DOS_EIO` se la NVS non si scrive. Usata da `IPCONFIG /STATIC` e `/DHCP` |

## Grafica (API 3)

Il programma disegna in *surface* (immagini in memoria) e ne mostra una, quella dello schermo,
con `gfx_present`: la PPA la scala all'uscita HDMI 1280×720.

`p4dos_surface_t`: `w`, `h`, `stride` (byte per riga), `format`, `pixels` (scrivibili),
`palette` (I8: 256 colori `0x00RRGGBB`), rettangolo di clip `clip_x/y/w/h`.

| Formato | Pixel |
|---|---|
| `P4DOS_PIX_I8` | 1 byte, indice nella palette |
| `P4DOS_PIX_RGB565` | `uint16_t` |
| `P4DOS_PIX_RGB888` | 3 byte: blu, verde, rosso (il formato del display) |
| `P4DOS_PIX_ARGB8888` | `uint32_t 0xAARRGGBB`, alpha 255 = opaco |

I colori si scrivono `P4DOS_RGB(r, g, b)` o `P4DOS_RGBA(r, g, b, a)`; sulle surface I8 sono indici.

| Funzione | Descrizione |
|---|---|
| `gfx_open(w, h, format, flags)` | modo grafico con una surface schermo w×h (0, 0 = 1280×720); NULL se non si può |
| `gfx_close()` | torna al testo (anche all'uscita del programma) |
| `gfx_present()` | mostra lo schermo dal prossimo vertical blank; restituisce il numero del frame |
| `gfx_vsync()` | attende il prossimo vertical blank |
| `gfx_new(w, h, format)`, `gfx_free(s)` | surface fuori schermo, azzerata |
| `gfx_fill`, `gfx_pixel`, `gfx_getpixel` | riempimento (PPA per i blocchi grandi) e singoli pixel |
| `gfx_line`, `gfx_rect`, `gfx_circle(…, filled)` | primitive |
| `gfx_text(s, x, y, text, fg, bg, font)` | testo CP437; `P4DOS_FONT_8x8/8x12/8x16`, `P4DOS_TEXT_SCALE(n)`, `P4DOS_TEXT_BG`; restituisce la larghezza |
| `gfx_blit(dst, dx, dy, src, sx, sy, w, h, flags, key)` | copia con conversione: `P4DOS_BLIT_KEY` (trasparenza), `FLIPX`, `FLIPY`, `ALPHA` |
| `gfx_stretch(dst, dx, dy, dw, dh, src, sx, sy, sw, sh, flags)` | scala in hardware da 1/16 a 255 volte, `ROT90/180/270`, `FLIPX/Y`; non su I8 |
| `gfx_blend(dst, dx, dy, src, sx, sy, w, h, alpha)` | alpha blending in hardware di una sorgente ARGB8888 |

Flag di `gfx_open`:

| Flag | Effetto |
|---|---|
| (nessuno) | pixel quadrati, bande nere |
| `P4DOS_GFX_STRETCH` | riempie tutto lo schermo |
| `P4DOS_GFX_INTEGER` | solo fattori interi: pixel netti, bordi più larghi |
| `P4DOS_GFX_ROT90/180/270` | immagine ruotata (90 = antiorario) |
| `P4DOS_GFX_DIRECT` | solo 1280×720 RGB888: si disegna nella memoria video. Dopo `gfx_present` `pixels` punta a un altro buffer con un frame vecchio: ridisegnare tutto |

```c
p4dos_surface_t *scr = p4dos_api->gfx_open(320, 240, P4DOS_PIX_RGB565, 0);
for (int f = 0; !p4dos_api->con_kbhit(); f++) {
	p4dos_api->gfx_fill(scr, 0, 0, 320, 240, P4DOS_RGB(0, 0, 64));
	p4dos_api->gfx_circle(scr, f % 320, 120, 20, P4DOS_RGB(255, 255, 0), 1);
	p4dos_api->gfx_present();
}
p4dos_api->gfx_close();
```

La PPA scala a passi di 1/16: il blocco scalato viene centrato nel rettangolo chiesto.

## Immagini (API 3)

| Funzione | Descrizione |
|---|---|
| `img_load(path, format)` | JPEG (baseline, hardware), PNG (tutti i tipi), BMP in una nuova surface; format 0 = RGB888, o ARGB8888 per un PNG trasparente |
| `img_decode(data, size, format, into)` | lo stesso da memoria; con `into` decodifica in una surface esistente delle stesse dimensioni e formato |
| `img_save(s, path, quality)` | `.JPG` (qualità 1-100, encoder hardware) o `.BMP` |
| `img_error()` | errore dell'ultimo `img_load`/`img_decode` |

Le dimensioni di un JPEG decodificato sono arrotondate al blocco (8 o 16 pixel). Niente JPEG
progressivi né GIF; l'immagine deve stare in PSRAM.

## Suono (API 3)

Mixer a 44100 Hz stereo sull'ES8311 (jack). `p4dos_sound_t`: `data` (campioni interlacciati),
`frames`, `rate`, `channels` (1 o 2), `bits` (8 senza segno o 16 con segno), `loop_start`.

| Funzione | Descrizione |
|---|---|
| `snd_load(path)`, `snd_free(snd)` | WAV (PCM 8/16/24/32 bit, float), MP3, OGG, FLAC (API 9) decodificati in memoria |
| `snd_play(snd, volume, pan, flags)` | suona su una voce libera (32 in tutto): volume 0-100, pan -100..100, `P4DOS_SND_LOOP`; restituisce la voce. I campioni devono restare in memoria |
| `snd_voice(v, volume, pan, rate)` | cambia una voce (-1 = lascia com'è; `rate` cambia l'intonazione); 1 se suona ancora |
| `snd_stop(v)` | ferma una voce, -1 tutte quelle del programma |
| `snd_stream_open(rate, channels)` | uno stream da riempire (fino a 4) |
| `snd_stream_write(st, frames, count, wait)` | accoda frame a 16 bit; con `wait` attende che ci stiano tutti; restituisce i frame presi |
| `snd_stream_close(st)` | |
| `snd_music(path, flags)` | musica in sottofondo letta da disco; NULL la ferma; `P4DOS_SND_STATUS` chiede se suona |
| `snd_tone(freq, ms, volume)` | onda quadra stile PC speaker; freq 0 la ferma |
| `snd_volume(v)` | volume generale 0-100 (80 all'avvio); -1 chiede. Va da -40 dB (1) a +6 dB (100) sul DAC dell'ES8311, in dB lineari: 80 ≈ -3 dB, 0 muto |

La musica avviata da un programma finisce con il programma; quella della shell continua.

| Funzione (API 9) | Descrizione |
|---|---|
| `snd_music_volume(v)` | volume della musica di `snd_music`, 0-100 (100 all'inizio, rimesso a 100 alla fine del programma); -1 chiede |
| `snd_pause(on)` | 1: le voci, gli stream e la musica del programma restano ferme dove sono (la musica riprende dallo stesso punto); 0 le fa ripartire |
| `snd_stream_queued(st)` (API 10) | i frame dello stream ancora da suonare (l'anello ne tiene 16384, circa 370 ms a 44100 Hz). Un sintetizzatore scrive solo quando ne restano pochi (per esempio meno di 1024, 23 ms) e così i suoni partono subito |

### Callback audio (API 11)

Invece di riempire lo stream nel ciclo del programma, il BIOS può chiamare una funzione del
programma ogni volta che serve suono: gira in un **task audio** del programma, sul core 1 con
priorità sopra quella del programma, così né il disegno dello schermo né la scrittura di un file
lo interrompono.

| Funzione | Descrizione |
|---|---|
| `snd_audio_start(rate, ch, block, cb, user)` | apre uno stream (`rate` 1000-192000, `ch` 1 o 2) e chiama `cb(frames, count, user)` per riempire `block` frame (16-2048, interleaved se stereo) alla volta, finché nello stream ci sono circa 256 frame del mixer più 2 blocchi (con 128 frame a 44100 Hz circa 12 ms di latenza). Restituisce l'handle dello stream o un errore (`-P4DOS_EBUSY` se il programma ne ha già uno). `cb` può essere chiamata già prima che `snd_audio_start` ritorni |
| `snd_audio_stop(st)` | ferma il task audio (aspetta che `cb` ritorni, al massimo 300 ms) e chiude lo stream; succede anche alla fine del programma |

La callback non deve bloccarsi, stampare, aprire file o allocare memoria: legge solo lo stato
del programma. Siccome interrompe il ciclo principale in qualunque punto, le note e i cambi
vanno passati con una coda (un anello scritto dal ciclo e letto dalla callback all'inizio del
blocco, come in `programs/prophet/engine.c`), non modificando direttamente le strutture che la
callback usa. Lo stack del task audio è di 16 KB in RAM interna. Un'eccezione o uno stack
overflow nella callback fermano il programma come un errore nel codice principale (codice 255).

```c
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

## Tastiera per i giochi (API 9)

`con_getkey` dà solo le pressioni (con la ripetizione automatica). Un gioco che deve sapere se un
tasto è **tenuto premuto** usa `kbd_state(keys)`: 32 byte, un bit per usage HID della tastiera
USB (bit `u & 7` di `keys[u >> 3]`), acceso se il tasto è giù adesso o è stato premuto dall'ultima
chiamata (un tocco breve tra due letture non si perde). Usage utili: A-Z 0x04-0x1D, 1-0
0x1E-0x27, Invio 0x28, Esc 0x29, Spazio 0x2C, F1-F12 0x3A-0x45, destra/sinistra/giù/su
0x4F-0x52, Ctrl/Shift/Alt sinistri 0xE0-0xE2. I tasti arrivano anche a `con_getkey` (da
svuotare); quelli del terminale seriale arrivano solo lì.

```c
uint8_t k[32];
p4dos_api->kbd_state(k);
const int left = k[0x50 >> 3] & (1 << (0x50 & 7));
```

## MIDI (API 10)

Il BIOS legge le tastiere e i controller **USB MIDI 1.0** (classe Audio, MIDI streaming),
anche dietro l'hub: fino a 4 dispositivi, le **porte** 0-3. Non servono driver: basta collegarli,
anche a programma avviato.

| Funzione | Descrizione |
|---|---|
| `midi_info(port, &info)` | 1 e `info` riempito se sulla porta c'è un dispositivo, 0 se no. `p4dos_midi_info_t`: `size`, `vid`, `pid`, `in_cables` (i cavi su cui manda), `out_cables` (quelli che riceve; 0 = niente `midi_write`), `name` (la stringa del prodotto USB) |
| `midi_read(ev, max)` | i messaggi arrivati, fino a `max`, senza aspettare; restituisce quanti. La prima chiamata di un programma scarta quelli arrivati prima |
| `midi_write(port, data, len)` | byte MIDI verso il dispositivo (messaggi interi, anche SysEx): restituisce quanti sono stati accodati; `-P4DOS_ENODEV` se la porta è vuota, `-P4DOS_ENOSYS` se il dispositivo non riceve MIDI |

`p4dos_midi_t` (12 byte): `time_ms` (quando è arrivato, l'orologio di `time_us` / 1000),
`port`, `cable` (il cavo virtuale del dispositivo, 0-15), `len` (byte validi in `msg`, 1-3) e
`msg[3]`: il byte di stato e i dati. Una SysEx arriva a pezzi di 3 byte al massimo. Come in MIDI,
un Note On con velocità 0 è un Note Off. L'anello tiene 1024 messaggi: un programma che
legge ogni millisecondo o ogni frame non ne perde.

```c
p4dos_midi_t ev[32];
int n = p4dos_api->midi_read(ev, 32);
for (int i = 0; i < n; i++)
	if ((ev[i].msg[0] & 0xF0) == 0x90 && ev[i].msg[2])
		printf("nota %d velocita' %d\n", ev[i].msg[1], ev[i].msg[2]);
```

Per suonare le note con poca latenza: dall'API 11 la callback audio (`snd_audio_start`, circa
12 ms, vedi `programs/prophet`); con l'API 10 uno stream (`snd_stream_open(44100, 1)`) riempito
a pezzi di 128 frame finché `snd_stream_queued` resta sotto 1024, circa 23 ms (vedi
`programs/midi`; con 512 ogni tanto lo stream si svuota e si sente un buco). Lo scroll della
console non ferma più i programmi (lo fa il DMA, sul core 0).

## Rete (API 8)

Gli indirizzi IPv4 sono `uint32_t` con il primo numero nel byte alto: `P4DOS_IP(192, 168, 1, 1)`.
I socket sono handle ≥ 0 (fino a 8 in tutto); il BIOS chiude quelli rimasti aperti alla fine del
programma. I tempi sono in ms: 0 non aspetta, -1 aspetta senza limite. Ogni attesa dentro il BIOS
controlla Ctrl+Break e in quel caso restituisce `-P4DOS_EINTR`, così il programma si può fermare.
Senza rete (disattivata, senza cavo o senza indirizzo) le funzioni danno `-P4DOS_ENETDOWN`.

| Funzione | Descrizione |
|---|---|
| `net_resolve(host, &ip)` | un nome (DNS) o `"a.b.c.d"`; `-P4DOS_ENOHOST` se il nome non esiste |
| `net_dns(i)` | il server DNS 0 o 1 (dal DHCP, o quello statico del SETUP); 0 se non c'è |
| `net_ping(ip, seq, bytes, timeout, &r)` | un echo ICMP con `bytes` byte di dati (0-1400); 0 e `p4dos_ping_t` (`ip`, `rtt_us`, `ttl`, `bytes`), o `-P4DOS_ETIMEDOUT`, `-P4DOS_EHOSTUNREACH` |
| `sock_open(type)`, `sock_close(s)` | `P4DOS_SOCK_TCP` o `P4DOS_SOCK_UDP` |
| `sock_connect(s, ip, port, timeout)` | TCP: si collega; UDP: fissa il destinatario |
| `sock_bind(s, port)`, `sock_listen(s, n)`, `sock_accept(s, &ip, &port, timeout)` | server: `accept` restituisce un nuovo socket |
| `sock_send(s, buf, n)` | manda tutto (attende se serve); restituisce n o un errore |
| `sock_recv(s, buf, n, timeout)` | i byte arrivati (fino a n); 0 quando l'altro ha chiuso; `-P4DOS_ETIMEDOUT` |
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

Non c'è TLS (niente HTTPS).

## Errori

| Codice | Nome | | Codice | Nome |
|---|---|---|---|---|
| 2 | ENOENT | | 20 | ENOTDIR |
| 5 | EIO | | 21 | EISDIR |
| 7 | E2BIG | | 22 | EINVAL |
| 8 | ENOEXEC | | 24 | EMFILE |
| 9 | EBADF | | 28 | ENOSPC |
| 12 | ENOMEM | | 29 | ESPIPE |
| 13 | EACCES | | 30 | EROFS |
| 16 | EBUSY | | 88 | ENOSYS |
| 17 | EEXIST | | 90 | ENOTEMPTY |
| 18 | EXDEV | | 91 | ENAMETOOLONG |
| 19 | ENODEV | | 4 | EINTR (Ctrl+Break) |
| 98 | EADDRINUSE | | 100 | ENETDOWN |
| 104 | ECONNRESET | | 107 | ENOTCONN |
| 110 | ETIMEDOUT | | 111 | ECONNREFUSED |
| 113 | EHOSTUNREACH | | 120 | ENOHOST (nome non trovato) |

## Limiti

- I programmi girano in modalità macchina: una scrittura errata nella RAM del BIOS non viene
  intercettata.
- newlib-nano: `printf` senza `%lld`/`%llu`.
- `fcntl()` gestisce solo `F_GETFL`/`F_SETFL`/`F_GETFD`/`F_SETFD` (basta a `fdopen`).
- `exit()` e il ritorno da `main()` eseguono `atexit` e i distruttori (`.fini_array`).
- Un solo programma in primo piano alla volta (le chiamate `exec` annidate sono permesse).

## Esempi nel repository

| Programma | Mostra |
|---|---|
| `programs/hello` | console, file, memoria |
| `programs/gfxdemo` | grafica, PPA, modo diretto, suono |
| `programs/blocks` | un gioco in più sorgenti (`BLOCKS.PRJ`, si compila sulla scheda con CC): surface 640×360 RGB565 scalata dalla PPA, sfondo e tessere fuori schermo copiati con `gfx_blit`, `gfx_text`, `gfx_circle`, riquadro semitrasparente con `gfx_blend`; effetti e musica sintetizzati in `p4dos_sound_t` e suonati con `snd_play` (la musica con `P4DOS_SND_LOOP`) |
| `programs/risk` | DOMINIUM (`DOMINIUM.PRJ`), gioco di strategia completo in 8 file (menu, mappa dei territori, regole, computer, partita). La partita usa la stessa tecnica del menu: la mappa 960×640 è preparata una volta (`gfx_stretch` in RGB888), ogni territorio cambiato viene ricolorato solo nel suo rettangolo e i segnalini, le frecce e i dadi animati sono disegnati sopra ogni frame. Grafica: surface nativa 1280×720 RGB565; PNG caricato con `img_load` e ingrandito con `gfx_stretch`; vignettatura e gradienti scritti direttamente nei pixel; pannelli semitrasparenti e dissolvenze con `gfx_blend`; puntatore del mouse disegnato in grafica (`P4DOS_MOUSE_PIXEL`). Il menu usa `P4DOS_GFX_DIRECT` (RGB888) e ridisegna solo i rettangoli cambiati: un'immagine ferma, più la storia dei rettangoli degli ultimi frame, perché i buffer ruotano. Così va a circa 48 fps; ridisegnando ogni frame tutto lo schermo 1280×720 (copia più conversione in `gfx_present`) arrivava solo a circa 9. Suono: due brani sintetizzati dal vivo nel callback audio (`snd_audio_start`, 32 kHz stereo, blocchi da 256): a ogni battuta lo spartito crea le voci, ognuna calcola i propri campioni, poi un'eco ping-pong; circa il 9% di un core e nessun buffer grande. Gli effetti sono fatti con le stesse voci al caricamento e suonati con `snd_play` |
| `programs/view` | caricamento di immagini, visualizzatore |
| `programs/crash` | la protezione dei programmi |
| `programs/mtest` | gli eventi del mouse (MTEST: li stampa, Esc esce) |
| `programs/prophet` | P4-5 POLYSYNTH, un sintetizzatore polifonico in quattro sorgenti (`PROPHET.PRJ`, si compila sulla scheda con CC): motore audio in float con polyBLEP e filtro ladder, pannello a celle 160×45 con mouse, banco di programmi su file, MIDI e tastiera del PC (`kbd_state`) |
| `programs/midi` | MIDI: monitor dei messaggi USB MIDI e sintetizzatore a 16 voci su uno stream a bassa latenza (`midi_read`, `midi_write`, `snd_stream_queued`); si compila anche sulla scheda con CC |
| `programs/net` | `PING`, `NSLOOKUP`, `WGET`: nomi, ping e un client HTTP con i socket |
| `programs/ide` | interfaccia a menu, `exec` con `f_redirect` (cattura dell'output di CC), `con_key_mods`, mouse |
