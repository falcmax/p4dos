# P4-DOS: il sistema operativo

Il sistema è `\P4DOS\KERNEL.ELF` (sorgente `os/kernel.c`), l'interprete dei comandi: il
COMMAND.COM di P4-DOS. È un programma come gli altri, caricato dal BIOS (vedi [BIOS.md](BIOS.md))
e scritto con le API (vedi [API.md](API.md)).

Versione: P4-DOS 0.3.

## Disco di sistema

```
\P4DOS\KERNEL.ELF     sistema
\P4DOS\BIN\*.ELF      comandi esterni (nel PATH)
\CONFIG.SYS           letto all'avvio, prima di AUTOEXEC.BAT
\AUTOEXEC.BAT         eseguito all'avvio
```

Il BIOS cerca il sistema su C: e su D: nell'ordine scelto nel SETUP. Esempi dei due file di avvio
sono in `disk/`.

## Avvio

1. Banner `P4-DOS 0.3`.
2. `CONFIG.SYS` del disco di avvio, poi `AUTOEXEC.BAT`. `P4BOOT=CLEAN` (F5 al POST, o file di
   avvio disattivati nel SETUP) li salta; `P4BOOT=STEP` (F8) chiede conferma per ogni riga di
   CONFIG.SYS e per AUTOEXEC.BAT.
3. Se CONFIG.SYS ha `SHELL=`, esegue quel programma; quando termina torna al prompt di P4-DOS.
4. Prompt dei comandi.

### CONFIG.SYS

| Direttiva | Effetto |
|---|---|
| `REM ...`, `; ...` | commento |
| `SET nome=valore` | variabile d'ambiente |
| `PATH=dir;dir` | percorso di ricerca dei programmi |
| `PROMPT=testo` | prompt |
| `KEYB=UK\|IT\|US` | layout della tastiera |
| `INSTALL=programma [argomenti]` | esegue subito il programma |
| `SHELL=programma [argomenti]` | il programma al posto del prompt di P4-DOS |
| `FILES`, `BUFFERS`, `STACKS`, `FCBS`, `LASTDRIVE`, `DOS`, `BREAK` | accettate e ignorate (compatibilità con MS-DOS) |
| `DEVICE` | segnalata come non supportata |

## Riga di comando

L'editor di riga ha frecce sinistra/destra, Home, Fine, Ins (inserimento o sovrascrittura),
Canc, Backspace, Esc (cancella la riga) e uno storico di 16 comandi (freccia su/giù, F3 ripete
l'ultimo). Righe fino a 127 caratteri.

Un comando interno attaccato al suo argomento è riconosciuto: `CD..`, `CD\`, `DIR/W`.

### Prompt

`PROMPT testo` (senza testo: `$P$G`). Codici:

| Codice | | Codice | |
|---|---|---|---|
| `$P` | disco e cartella | `$D` | data |
| `$N` | disco | `$T` | ora |
| `$G` | `>` | `$V` | versione |
| `$L` | `<` | `$_` | a capo |
| `$B` | `\|` | `$$` | `$` |
| `$Q` | `=` | | |

## Comandi interni

| Comando | Descrizione |
|---|---|
| `X:` | cambia disco (C: microSD, D: chiavetta USB) |
| `ATTRIB [+R\|-R] [+H\|-H] [+S\|-S] [+A\|-A] [files] [/S] [/D]` | mostra o cambia gli attributi: R sola lettura, H nascosto, S di sistema, A archivio. Senza `+`/`-` elenca i file con i loro attributi. `/S` scende nelle sottocartelle (`ATTRIB dir /S` = tutto quello che c'è sotto `dir`), `/D` include le cartelle |
| `CALL file [argomenti]` | esegue un file batch e torna (vedi *File batch*) |
| `CD` / `CHDIR [path]` | mostra o cambia la cartella corrente |
| `CHOICE [/C[:]tasti] [/N] [/S] [/T[:]c,nn] [testo]` | chiede un tasto fra quelli di `/C` (default `YN`); `ERRORLEVEL` = la sua posizione (1 = il primo). `/N` non mostra `[Y,N]?`, `/S` distingue maiuscole e minuscole, `/T:c,nn` sceglie `c` dopo `nn` secondi (anche nella forma di Windows `/T nn /D c`), `/M testo` |
| `CLS` | pulisce lo schermo |
| `COPY [/Y\|/-Y] src[+src...] [dest]` | copia file (caratteri jolly ammessi) mantenendo la data dell'originale. Chiede prima di sovrascrivere un file (non nei batch, come MS-DOS 6.2; `/Y` mai, `/-Y` sempre, `COPYCMD=/Y` cambia il default). `A+B C` unisce A e B in C, `A+B` aggiunge B in fondo ad A, `*.TXT TUTTI.TXT` unisce tutti i file in uno. `COPY CON file` scrive un file dalla tastiera: si chiude con Ctrl+Z o F6 (Invio), Ctrl+C rinuncia. `/A`, `/B` e `/V` sono accettati e ignorati |
| `DATE [gg-mm-aaaa]` | mostra o imposta la data |
| `DEL` / `ERASE files` | cancella file (caratteri jolly ammessi); i file in sola lettura danno "Access denied" |
| `DELTREE [/Y] path [path...]` | cancella cartelle con tutto il contenuto (anche file nascosti e in sola lettura) e file; chiede conferma per ognuno, `/Y` no. Caratteri jolly ammessi; la radice di un disco non si cancella |
| `DIR [path] [opzioni]` | elenco dei file (vedi sotto) |
| `ECHO [ON\|OFF\|testo]`, `ECHO.` | mostra un testo o accende/spegne l'eco dei comandi; `ECHO.` scrive una riga vuota. Come in MS-DOS toglie solo lo spazio dopo `ECHO`: gli altri spazi iniziali restano |
| `EXIT` | esce dall'interprete (il BIOS chiede di riavviare) |
| `FOR %V IN (insieme) DO comando` | ripete il comando per ogni voce (vedi *File batch*) |
| `GOTO etichetta` | salta a `:etichetta` in un file batch |
| `FIND [/V /C /N /I] "testo" [files]` | righe che contengono il testo: `/V` quelle che non lo contengono, `/C` solo il conteggio, `/N` numeri di riga, `/I` ignora maiuscole e minuscole. Stato di uscita 0 se trovato, 1 se no, 2 per errore |
| `HELP`, `?` | elenco dei comandi |
| `IF [NOT] condizione comando` | esegue il comando se la condizione è vera (vedi *File batch*) |
| `IPCONFIG [/STATIC ip [mask [gw [dns]]] \| /DHCP]` | rete: collegamento, origine dell'indirizzo (DHCP o statico), indirizzo, maschera, gateway, DNS, MAC, ora da internet, server SSH. `/STATIC` imposta un indirizzo fisso (maschera predefinita 255.255.255.0, gateway il .1 della rete, DNS = gateway), `/DHCP` torna al DHCP: salvato nel SETUP e usato subito, senza riavvio (API 12) |
| `KEYB [UK\|IT\|US]` | layout della tastiera |
| `MD` / `MKDIR dir` | crea una cartella |
| `MEM` | memoria libera |
| `MOVE [/Y\|/-Y] files[,files...] dest` | sposta file (anche su un altro disco: copia e poi cancella) o rinomina una cartella (`MOVE VECCHIA NUOVA`). Mostra `origine => destinazione [ok]`; chiede prima di sovrascrivere come `COPY`. Più file vanno in una cartella; se `dest` finisce con `\` la cartella viene creata |
| `MODE [80x25\|160x45\|160x60\|160x80]` | modo testo; anche `MODE CON COLS=c LINES=l`; senza argomenti mostra il modo attuale |
| `MORE [file]` | mostra un file o l'uscita di un altro comando una schermata alla volta (un tasto continua, Q o Esc esce) |
| `PATH [dir;dir]` | mostra o imposta il percorso di ricerca; `PATH ;` lo cancella |
| `PAUSE` | attende un tasto |
| `PLAY [file] [/L]` | musica WAV/MP3/OGG/FLAC in sottofondo (`/L` in loop); `PLAY` da solo la ferma |
| `PROMPT [testo]` | imposta il prompt |
| `REBOOT` | riavvia la scheda |
| `REM` | commento (nei file batch) |
| `REN` / `RENAME vecchio nuovo` | rinomina un file |
| `RD` / `RMDIR dir` | cancella una cartella vuota |
| `SET [nome[=valore]]` | mostra o imposta le variabili d'ambiente; `SET nome=` la toglie |
| `SHIFT` | sposta gli argomenti del batch: `%2` diventa `%1` |
| `SORT [/R] [/+n] [file]` | righe in ordine senza distinguere maiuscole e minuscole; `/R` inverso, `/+n` dalla colonna n |
| `TIME [hh:mm[:ss]]` | mostra o imposta l'ora |
| `TREE [path] [/F] [/A]` | disegna l'albero delle cartelle; `/F` anche i file, `/A` con caratteri ASCII invece delle linee CP437 |
| `TYPE file [/P]` | mostra un file di testo (`/P` una schermata alla volta) |
| `VER` | versione di P4-DOS, del BIOS e delle API |
| `VOL [d:]` | etichetta e spazio di un disco |
| `VOLUME [0-100]` | mostra o imposta il volume del suono |
| `XCOPY src [dest] [/S] [/E] [/Y] [/-Y] [/Q] [/H]` | copia file e alberi di cartelle (vedi sotto) |

Ctrl+C o Esc interrompono gli elenchi lunghi (`DIR`, `TYPE`, `FIND`, `MORE`, `TREE`) e `XCOPY`.

### DIR

| Opzione | Effetto |
|---|---|
| `/W` | largo: tanti nomi per riga quanti ne stanno (5 a 80 colonne, 10 a 160) |
| `/P` | una schermata alla volta |
| `/B` | solo i nomi, senza intestazione e totali (con `/S` il percorso completo): comodo per `FOR` e le pipe |
| `/S` | anche le sottocartelle, ognuna con i suoi totali, poi *Total Files Listed* |
| `/A` | tutti i file, anche nascosti e di sistema |
| `/A:attr` | solo i file con quegli attributi: `D` cartelle, `H` nascosti, `S` di sistema, `R` sola lettura, `A` archivio; `-` davanti esclude (`/A:-D` solo i file, `/A:HR`) |
| `/O` | in ordine, cartelle prima e poi per nome |
| `/O:ordine` | `N` nome, `E` estensione, `S` dimensione, `D` data, `G` cartelle prima; `-` davanti inverte (`/O:-D` i più recenti prima, `/O:GN`) |

Senza `/A` i file nascosti e di sistema non sono mostrati. Le opzioni si possono attaccare
(`/W/P`, `/OS`, `/AH`) e si annullano con `-` (`/-P`, `/-O`). La variabile `DIRCMD` contiene
opzioni usate ogni volta (`SET DIRCMD=/O:GN /P`); quelle scritte dopo `DIR` le sostituiscono.
Un'opzione sconosciuta dà *Invalid switch*.

### XCOPY

- `src` è un file, un modello con caratteri jolly (`\DOC\*.TXT`) o una cartella (vuol dire
  tutto il suo contenuto). `dest` è per default la cartella corrente.
- La destinazione è una cartella se esiste già, se finisce con `\`, se `src` è una cartella o
  contiene caratteri jolly, o con `/S`. Le cartelle mancanti vengono create. Per un solo file verso
  un nome che non esiste, XCOPY chiede se è un file (F) o una cartella (D).
- `/S` copia anche le sottocartelle (solo quelle con file), `/E` anche quelle vuote.
- Un file che esiste già fa chiedere `Overwrite ... (Yes/No/All)?`; `/Y` sovrascrive senza
  chiedere (anche i file in sola lettura), `/-Y` torna a chiedere.
- `/Q` non mostra i nomi dei file copiati; `/H` copia anche i file nascosti e di sistema, che
  altrimenti vengono saltati.
- Le copie mantengono la data degli originali; gli attributi no (la copia ha solo A).
- Copiare una cartella dentro se stessa con `/S` dà `Cannot perform a cyclic copy`.
- Stato di uscita (`ERRORLEVEL`), come in MS-DOS: 0 copiato, 1 nessun file trovato, 2 interrotto
  con Ctrl+C, 4 parametri sbagliati o percorso inesistente, 5 errore di scrittura.

## Programmi e file batch

Un nome che non è un comando interno viene cercato come `.BAT` e poi come `.ELF`, nella cartella
corrente e poi nelle cartelle del `PATH`. `NOME.ELF` esplicito salta la ricerca del batch.
*Bad command or file name* se non c'è. Dopo un programma la shell riaccende il cursore.

Programmi esterni nel repository (`programs/`, da copiare in `\P4DOS\BIN`):

| Programma | Descrizione |
|---|---|
| `HELLO` | programma di esempio: argomenti, file, memoria |
| `GFXDEMO [1-6] [file]` | demo di grafica e suono (primitive, sprite, plasma, PPA, modo diretto, suono) |
| `PING host [-n n] [-l byte] [-w ms] [-t]` | echo ICMP come in Windows (4 volte, 32 byte; `-t` fino a Esc o Ctrl+C) con le statistiche |
| `NSLOOKUP nome ...` | il server DNS e l'indirizzo IPv4 di ogni nome |
| `PROPHET [/BENCH]` | P4-5 POLYSYNTH, sintetizzatore polifonico analogico (vedi sotto); `/BENCH` misura la CPU da 0 a 8 voci |
| `MIDI [/Q]` | monitor e sintetizzatore USB MIDI: elenca i dispositivi, mostra ogni messaggio (canale, nota, velocità, controller, pitch bend) e le note premute su una tastiera di 5 ottave (C2-C7), e le suona con un sintetizzatore a 16 voci (sustain CC 64, pitch bend ±2 semitoni, modulazione = vibrato, volume CC 7). Tasti: 1-4 forma d'onda (sinusoide, dente di sega, quadra, organo), + e - volume, T nota di prova verso il dispositivo, Spazio spegne tutte le note, Esc esce. La barra del titolo mostra il carico della CPU del sintetizzatore e i buchi (stream rimasto vuoto). `/Q` niente elenco dei messaggi |
| `WGET url [-O file]` | scarica un file via HTTP (segue i redirect; `-O -` lo mostra a schermo; niente HTTPS); avanzamento in KB e KB/s |
| `BLOCKS` | gioco a blocchi che cadono (frecce, Su/X e Z ruotano, Spazio fa cadere, C tiene da parte, P pausa, M musica, Esc esce); il record in `BLOCKS.HI` accanto al programma; un file `MUSIC.MP3`, `.OGG` o `.WAV` nella stessa cartella sostituisce la musica sintetizzata (suonato con `snd_music`) |
| `DOMINIUM` | gioco di strategia e conquista del mondo, da 2 a 6 eserciti umani o del computer (vedi sotto) |
| `VIEW file\|*.JPG ...` | visualizzatore di immagini JPEG/PNG/BMP (Spazio/frecce, Home, I informazioni, Esc) |
| `CRASH NULL\|READ\|ILL\|JUMP\|STACK\|LOOP` | prova la protezione dei programmi |
| `EDIT [file]` | editor di testo a tutto schermo (vedi sotto) |
| `FM [cartella [cartella]]` | P4 Commander, gestore di file a due pannelli (vedi sotto) |

### DOMINIUM

Gioco di strategia a territori (sorgenti in `programs/risk`, sulla scheda in `D:\RISK` con
`DOMINIUM.PRJ`). La mappa del mondo è `RISK.PNG` (720×480) nella cartella del programma,
ingrandita a 1080×720 con la PPA; se manca, al suo posto c'è una pergamena vuota.

- **Caricamento**: il titolo, la mappa che compare man mano e una barra di avanzamento reale.
  La barra segue la lettura della mappa, la preparazione degli sfondi e la sintesi degli
  effetti sonori, uno alla volta. La musica parte subito.
- **Menu iniziale**: a sinistra gli eserciti (da 2 a 6; ognuno Umano o Computer, colori Rosso,
  Blu, Verde, Oro, Viola, Nero), a destra le regole:
  - Difficoltà: Recluta, Ufficiale, Generale.
  - Territori: Casuali o A turno.
  - Obiettivo: Mondo, Missioni o Capitali.
  - Carte: Crescenti o Fisse.
  - Musica Sì/No e Volume.

  Sotto, i pulsanti START THE CONQUEST e QUIT (i nomi delle voci sono in inglese, vedi Lingua).
- **Tasti**: frecce Su/Giù (o Tab) scelgono, Sinistra/Destra cambiano il valore, Invio conferma,
  M accende o spegne la musica, Esc esce.
- **Mouse**: il puntatore seleziona; il clic sulla metà sinistra del valore lo fa scorrere
  indietro, sul resto avanti; il tasto destro va indietro; la rotellina cambia il valore.
- **Musica**: due brani originali che si alternano, ognuno suonato una volta per intero:
  una marcia in re minore (16 battute, 96 BPM: ottoni, corni, archi, basso, timpani, rullante,
  piatto; circa 40 s) e un notturno, un valzer lento in la minore ben diverso (3/4, 84 BPM,
  32 battute, circa 68 s: flauto, arpa, archi morbidi e basso; niente ottoni né rullante, timpani
  solo all'inizio delle frasi). Sono sintetizzati dal vivo in stereo a
  32 kHz nel callback audio (`snd_audio_start`) con un'eco ping-pong: a ogni battuta lo spartito
  mette le sue note in un insieme di 80 voci. Non occupano memoria (la vecchia marcia
  pre-calcolata prendeva 5 MB di PSRAM) e costano circa il 9% di un core. Un file `MUSIC.MP3`,
  `.OGG` o `.WAV` nella cartella li sostituisce. Compilando con `-DMUSIC_LOAD` all'uscita viene
  stampato il carico del callback.
  Effetti sintetizzati: dadi, conquista (ottoni e timpani), armate piazzate, fanfara di vittoria.
- **Opzioni**: salvate in `DOMINIUM.CFG` accanto al programma.
- **Fluidità**: il menu e la partita sono in modo grafico diretto e ridisegnano solo ciò che
  cambia (puntatore, segnalini, territori, pannello), circa 48 fps nel menu.
- **Lingua**: tutti i testi del gioco (menu, istruzioni, messaggi, nomi dei territori) sono in
  inglese: nel menu le voci sono Players, Difficulty (Recruit/Officer/General), Territories
  (Random/Draft), Goal (World/Missions/Capitals), Cards (Rising/Fixed), Music, Volume,
  START THE CONQUEST e QUIT.

#### La partita

Lo schermo ha in alto il round, l'esercito di turno e l'obiettivo (la missione si vede solo se
tocca a un umano); a sinistra la mappa 960×640 con ogni territorio colorato come il suo
padrone e una pedina con il numero di armate; a destra il pannello con i comandanti (territori,
armate, carte), la fase con le istruzioni, i pulsanti, i dadi dell'ultima battaglia e le carte
del giocatore umano; in basso l'ultimo messaggio e i tasti F, M, Esc.

- **Territori**: 42 in 6 continenti (bonus 5, 2, 5, 3, 7, 2). *Random* li distribuisce a caso;
  *Draft* li fa scegliere uno per volta a turno. Poi le armate iniziali (40, 35, 30, 25 o 20 a
  testa, secondo il numero di eserciti) si schierano una alla volta.
- **Turno**: rinforzi (territori/3, minimo 3, più i bonus dei continenti interi e le carte),
  attacchi, uno spostamento finale tra territori propri collegati. Chi ha conquistato almeno un
  territorio pesca una carta.
- **Battaglia**: l'attaccante tira fino a 3 dadi, il difensore fino a 2 (3 su una capitale);
  a parità vince il difensore. Dopo la conquista si scelgono le armate da spostare (almeno
  quante i dadi tirati).
- **Carte**: 42 con fante, cannone o cavaliere più 2 jolly. Tris *Rising*: 4, 6, 8, 10, 12, 15
  armate e poi +5 ogni volta; *Fixed*: fanti 4, cannoni 6, cavalieri 8, uno per tipo 10. +2 armate
  su un territorio posseduto della carta. Con 5 carte il cambio è obbligatorio. Chi elimina un
  esercito ne prende le carte.
- **Obiettivi**: *World* conquistare tutto; *Missions* una missione segreta (continenti, numero
  di territori, o eliminare un esercito: se lo elimina un altro diventa 24 territori); *Capitals*
  ogni esercito ha una capitale con 4 armate in più e vince chi le prende tutte.
- **Computer**: *Recruit* gioca a caso e si ferma spesso; *Officer* rinforza i confini
  minacciati e attacca quando è in vantaggio; *General* sceglie un continente da prendere,
  ammassa lì le armate, rompe i bonus degli altri e punta a capitali e nemici della missione.
- **Mouse**: clic su un territorio proprio per rinforzare, scegliere da dove attaccare o
  spostare, poi clic sul bersaglio (i bersagli possibili sono tratteggiati); il tasto destro
  mette tutte le armate restanti o annulla la scelta; la rotellina cambia quante armate
  spostare; clic sui pulsanti del pannello.
- **Tastiera**: le frecce spostano il cursore tra le pedine (parte dalla pedina più grande di
  chi gioca), Invio fa clic, Backspace fa clic destro, Spazio e le lettere tra parentesi quadre
  usano i pulsanti (A mette le armate da solo, T cambia le carte, B attacca fino alla fine),
  F velocità alta, M musica, Esc chiede se tornare al menu (Y/N).
- **Fine**: il vincitore appare al centro con una fanfara; Invio torna al menu.

#### File e strumenti

- `RISK.TER`: la mappa dei territori, generata sul PC da `tools/mkterr.py` (Python con PIL)
  a partire da `RISK.PNG`: riempimento a partire da uno o più punti per territorio, poi RLE
  ("TER1", larghezza, altezza, coppie quantità/territorio) e la posizione delle 42 pedine
  ("POS1"), scelta lontano dai confini e dalle scritte. Senza il file il gioco usa posizioni
  predefinite e il territorio più vicino al clic.
- `tools/sim.c` (DOMSIM): fa giocare tra loro solo eserciti del computer, con tutte le opzioni,
  e dopo ogni mossa controlla lo stato (nessun territorio vuoto, carte coerenti). 60 partite in
  circa 6 secondi.

### PROPHET (P4-5 POLYSYNTH)

Sintetizzatore polifonico con l'architettura dei classici polifonici analogici di fine anni '70
(sorgenti in `programs/prophet`, sulla scheda in `D:\PROPHET` con `PROPHET.PRJ`). Per voce
(fino a 8, 5 di serie): oscillatore A (dente di sega e/o impulso con larghezza, hard sync su B),
oscillatore B (dente di sega, triangolo, impulso, *Lo freq* 7 ottave sotto come LFO per voce,
tastiera on/off, intonazione fine), rumore, filtro passa-basso a 4 poli risonante (24 dB/ottava,
fino all'auto-oscillazione) con inviluppo e inseguimento della tastiera, due inviluppi ADSR.
**Poly-mod**: inviluppo del filtro e oscillatore B modulano a frequenza audio l'intonazione e la
larghezza di A e il filtro. **Wheel-mod**: LFO globale (triangolo, dente di sega, quadra, casuale)
mescolato al rumore, con la rotella di modulazione verso le intonazioni, le larghezze e il filtro.
Glide, unison, velocità verso filtro e volume, pitch bend, drift analogico.

Pannello in modo 160×45: frecce per scegliere, `+` `-` (e `[` `]` di 10, `0`-`9` dallo 0 al
100%) per cambiare, Invio o Spazio per gli interruttori; il mouse seleziona (un clic sulla barra
imposta il valore, la rotella lo cambia, con Shift di 10). PgUp/PgDn cambiano programma, F2 lo
memorizza, F3 lo rinomina, F5 suono iniziale, F6 suono di fabbrica dello slot. Tab: la tastiera
del PC suona (righe Z-M e Q-P, Sinistra/Destra l'ottava). MIDI: note, velocità, pitch bend,
modulazione (CC 1), volume (CC 7), sustain (CC 64), program change (mostrato nella riga di stato), cutoff (CC 74), risonanza
(CC 71), quantità dell'inviluppo (CC 79), attacco (CC 73), rilascio (CC 72). I 40 programmi
stanno in `PROPHET.BNK` accanto al programma (creato con 12 suoni di fabbrica se manca).

CPU per voce: circa 3% compilato con GCC (p4cc), 9% con CC sulla scheda (5 voci ≈ 45%); la
riga in basso mostra CPU, buchi dello stream, voci in uso e livello. Con l'API 11 il suono lo fa
la callback audio del BIOS (circa 12 ms di latenza, non si interrompe mentre si disegna il
pannello o si salva il banco); con l'API 10 lo fa il ciclo principale (circa 25 ms).

### EDIT

`EDIT file` apre un file, o ne inizia uno nuovo se non esiste; senza nome il file si chiama al
primo salvataggio. In alto il nome (con `*` se ci sono modifiche), in basso i tasti principali,
INS/OVR, riga e colonna; i messaggi e le domande compaiono nella riga in basso.

| Tasti | Effetto |
|---|---|
| frecce, PgUp, PgDn | muovono il cursore; su e giù restano nella stessa colonna |
| Home | all'inizio del testo della riga, la seconda volta all'inizio della riga |
| End | in fondo alla riga |
| Ctrl+T / Ctrl+B | inizio / fine del file |
| Ins | inserimento o sovrascrittura |
| Invio | va a capo mantenendo il rientro della riga |
| Backspace / Canc | cancellano; all'inizio o alla fine della riga uniscono le righe |
| Tab | inserisce un tabulatore (mostrato ogni 8 colonne) |
| F2 o Ctrl+S | salva |
| F4 | salva con un altro nome (chiede se sostituire un file esistente) |
| Esc, F10 o Ctrl+Q | esce; con modifiche non salvate chiede *Save the changes (Y/N)?* (Esc torna al testo) |
| Ctrl+F | cerca (senza distinguere maiuscole e minuscole); arrivato in fondo riparte dall'inizio |
| F3 o Ctrl+L | cerca ancora |
| Ctrl+R | sostituisce: per ogni testo trovato chiede Yes, No, All o Esc |
| Ctrl+G | va alla riga |
| Ctrl+Y | cancella la riga |
| Ctrl+K | taglia la riga; più Ctrl+K di seguito tagliano un blocco di righe |
| Ctrl+D | copia la riga |
| Ctrl+U | incolla le righe tagliate o copiate (anche più volte) |
| F1 | aiuto |

Il file mantiene il suo fine riga (CR LF o LF; nella riga in basso `(LF)` indica un file Unix);
un file nuovo usa CR LF. Un `^Z` finale da vecchi programmi DOS viene tolto. Il testo sta in
PSRAM, quindi la dimensione del file è limitata solo dalla memoria. Non c'è ancora selezione con
Shift: si taglia e incolla a righe intere (l'API 6 ora passa Shift ai programmi, vedi
[API.md](API.md)).

### FM (P4 Commander)

Gestore di file a due pannelli nello stile di Norton Commander e FAR (richiede API 6). Ogni pannello
mostra una cartella con nome, dimensione e data (con 160 colonne anche l'ora); sotto, il file sotto
il cursore con dimensione, data e attributi, e lo spazio libero o il totale dei file selezionati.
In basso la riga di comando e i tasti funzione. La lettera nell'angolo in alto a sinistra è
l'ordinamento. Cartelle in bianco, programmi (`.ELF`, `.BAT`) in verde, file nascosti in ciano
scuro, selezionati in giallo.

| Tasti | Effetto |
|---|---|
| frecce, PgUp, PgDn, Home, End | muovono il cursore (sinistra e destra di una pagina) |
| Tab | passa all'altro pannello |
| Invio | entra nella cartella; esegue `.ELF` e `.BAT`; mostra le immagini con `VIEW`, suona WAV/MP3/OGG/FLAC con `PLAY`; gli altri file li apre nel visualizzatore |
| Backspace, Ctrl+PgUp | cartella superiore (Ctrl+PgDn entra) |
| Ins, Spazio, Shift+frecce | seleziona o deseleziona |
| `+` / `-` / `*` | seleziona con una maschera (`*.TXT`) / deseleziona / inverte la selezione dei file |
| Alt+lettera | va al prossimo nome che inizia con quella lettera |
| F1 | aiuto |
| F2, Alt+F1, Alt+F2 | scelta del disco (pannello attivo, sinistro, destro) |
| F3 | visualizzatore (testo o esadecimale con F4); su una cartella ne calcola la dimensione |
| F4 / Shift+F4 | apre il file in `EDIT` (i sorgenti C e i `.PRJ` in `IDE`) / chiede il nome di un file da creare o aprire |
| F5 | copia nella cartella dell'altro pannello (la destinazione si può cambiare); cartelle comprese, con data e attributi |
| F6 | sposta o rinomina (stesso disco: rinomina; tra C: e D: copia e cancella) |
| F7 | crea una cartella (anche più livelli: `A\B\C`) |
| F8 o Canc | cancella, cartelle comprese (chiede conferma per le cartelle piene); toglie la sola lettura |
| F9 | cambia l'ordinamento: nome, estensione, data, dimensione (Ctrl+F3, F4, F5, F6 direttamente) |
| Ctrl+R | rilegge la cartella |
| Ctrl+U | scambia i pannelli |
| F10 | esce; la shell resta nella cartella del pannello attivo |

Con il mouse: clic su un file per spostarci il cursore (e sul pannello per renderlo attivo),
doppio clic come Invio, tasto destro seleziona o deseleziona, la rotella scorre, un clic sulla
barra in basso preme il tasto funzione.

Le operazioni lavorano sui file selezionati, o sul file sotto il cursore. La finestra di
avanzamento mostra il file e una barra del totale; Esc chiede se interrompere. Se il file di
destinazione esiste: Yes, No, All, Skip all o Esc.

Quello che si scrive va nella riga di comando; Invio la esegue nella cartella del pannello
attivo tramite la shell (`KERNEL /C`), poi *Press any key* torna ai pannelli. `CD cartella` e
`X:` cambiano invece la cartella del pannello. Ctrl+Invio aggiunge il nome del file sotto il
cursore, Ctrl+F il percorso completo, Ctrl+E e Ctrl+X scorrono i comandi precedenti, Esc o
Ctrl+Y cancellano la riga.

### KERNEL /C

`KERNEL /C comando` (anche `%COMSPEC% /C ...`) esegue una sola riga di comando, compresi i comandi
interni, redirezione e pipe, ed esce con il suo ERRORLEVEL, senza CONFIG.SYS né AUTOEXEC.BAT.
Con un solo argomento tra virgolette (`KERNEL /C "DIR /W"`) la riga è presa così com'è. Serve ai
programmi che devono usare i comandi della shell, come FM.

### CC (compilatore C)

`CC` è TinyCC 0.9.28 (port RV32 di russross/tinycc) adattato a P4-DOS: compila e collega i
programmi C direttamente sulla scheda, senza PC. Gli header (newlib, `p4dos.h`) sono in
`C:\P4DOS\TCC\INCLUDE`, crt0, syscalls e librerie (`libc.a`, `libm.a`, `libgcc.a` della newlib-nano
dell'SDK) in `C:\P4DOS\TCC\LIB`.

```
CC HELLO.C                       compila e collega: HELLO.ELF
CC -o PROVA.ELF A.C B.C -lm      più sorgenti, nome dell'eseguibile
CC -c A.C                        solo l'oggetto A.O (anche oggetti fatti con GCC)
CC -DDEBUG=1 -I INC -O2 X.C      definizioni, cartelle di include
CC @FILE.RSP                     opzioni lette da un file
CC -v                            versione
```

Gli eseguibili hanno lo stesso formato di quelli di `p4cc.py` (ET_EXEC all'indirizzo 0 con le sole
rilocazioni assolute in `.rela.p4dos`) e usano le stesse API; `P4DOS_PROGRAM()` vale anche qui.
ABI `ilp32f` come GCC: i `float` usano l'FPU, i `double` le routine di `libgcc` (come GCC), il
`long double` è a 128 bit. Oggetti di TCC e di GCC si possono collegare insieme.

Tempi indicativi: `HELLO.C` 1,2 s, FM (2000 righe) 1,4 s, TCC stesso (`tcc.c`, 40 000 righe)
4,5 s. Il codice è più lento di GCC `-Os` (cicli interi circa 4 volte, `double` simile) ma più
piccolo. CC si compila da solo: `CC -DONE_SOURCE=1 -I. -o CC2.ELF TCC.C HOST.C` dà un compilatore
identico al successivo passaggio.

Limiti: nessuna ottimizzazione; niente `__atomic_*` né `<sys/mman.h>`; `printf` della nano senza
`%lld`; un programma con molte variabili locali può superare i 32 KB di stack predefiniti
(aumentarli con `P4DOS_PROGRAM`).

### IDE

Ambiente di sviluppo C a caratteri nello stile di Turbo C (richiede API 6 e `CC`).
`IDE [file ...] [progetto.PRJ]`; senza argomenti riapre i file della volta precedente.

Schermo: barra dei menu, una linguetta per ogni file aperto (fino a 9, `*` se modificato), il
testo con i numeri di riga e i colori della sintassi C (parole chiave, commenti, preprocessore,
stringhe, numeri), la finestra Messaggi (dopo una compilazione con errori o avvisi), la riga di
stato con riga:colonna e INS/OVR. I menu si aprono con F10 o Alt + la lettera rossa (File, Edit,
Search, Compile, Run, Options, Window, Help).

| Tasti | Effetto |
|---|---|
| frecce, PgUp, PgDn, Home, End | muovono (Home: prima al testo, poi alla colonna 1) |
| Ctrl+frecce, Ctrl+Home/End | parola per parola, inizio e fine del file; Ctrl+Su/Giù scorrono |
| Shift + movimento, Ctrl+A | selezionano |
| Ctrl+X, Ctrl+C, Ctrl+V | taglia, copia, incolla (senza selezione: la riga intera); anche Shift+Del, Ctrl+Ins, Shift+Ins |
| Ctrl+Z, Ctrl+Shift+Z | annulla, ripristina (senza limite pratico, per comando) |
| Ctrl+Y, Ctrl+D | cancella, duplica la riga |
| Tab, Shift+Tab | indenta; con più righe selezionate indenta o toglie un livello a tutte |
| Invio | mantiene l'indentazione; dopo `{` aggiunge un livello, `}` lo toglie |
| Ctrl+F, F3 o Ctrl+L, Ctrl+R | cerca, cerca ancora, sostituisci (Y/N/All) |
| Ctrl+G, Ctrl+] | vai alla riga, parentesi corrispondente |
| Ctrl+N, Ctrl+O, F2 o Ctrl+S | nuovo, apri (finestra con le cartelle e una maschera, `*.C;*.H;*.PRJ`), salva |
| Alt+F3 o Ctrl+W, Alt+1..9, Ctrl+Tab | chiude il file, va a un file |
| F9 | salva tutto e compila con `CC` il file (o il progetto): `NOME.ELF` nella sua cartella |
| Alt+F9 | compila solo l'oggetto (`-c`) |
| Ctrl+F9 | compila se serve ed esegue; alla fine *press a key* torna all'IDE |
| F6, Alt+F8, Alt+F7 | passa ai messaggi e torna; errore successivo, precedente |
| Invio su un messaggio | apre il file e va alla riga (evidenziata in rosso) |
| Alt+X o Ctrl+Q | esce (chiede di salvare i file modificati) |

Con il mouse: clic nel testo sposta il cursore, trascinando si seleziona (Shift+clic estende la
selezione), doppio clic seleziona la parola; la rotella scorre il testo o i messaggi; clic sui menu
(e sulle voci), sulle linguette dei file, sui tasti della riga di stato, su un messaggio (doppio
clic va alla riga); nella finestra Apri clic sceglie e doppio clic apre.

Il menu Compile sceglie il progetto e le opzioni di CC; Run gli argomenti del programma; Options
la tabulazione (2, 4, 8), tab o spazi, l'indentazione automatica, i numeri di riga, maiuscole
nella ricerca e il modo testo (80x25, 160x45, 160x60, 160x80). File > DOS shell apre la shell
(`EXIT` torna).

Un progetto è un file di testo `.PRJ` nella cartella dei sorgenti: un sorgente per riga, `-o
NOME.ELF` per il programma (altrimenti il nome del progetto), le altre righe che iniziano con `-`
sono opzioni di CC; `;` inizia un commento.

```
; PROVA.PRJ
main.c
util.c
-o PROVA.ELF
-DDEBUG=1
```

L'IDE disegna in un buffer e manda allo schermo solo le celle cambiate, una volta prima di
attendere un tasto: menu e finestre non sfarfallano mentre si ridisegnano o si muove il mouse.

L'IDE scrive `C:\P4DOS\IDE.RSP` (gli argomenti per CC) e `C:\P4DOS\IDE.LOG` (il suo output, letto
nei messaggi); le opzioni e i file aperti, con la posizione del cursore, sono in `C:\P4DOS\IDE.INI`.

### File batch

- Una riga per comando; righe vuote ed etichette (`:nome`) sono saltate.
- `@` all'inizio della riga: la riga non viene mostrata anche con `ECHO ON`.
- Ctrl+C o Esc durante il batch: *Terminate batch job (Y/N)? Y*.
- Un batch può chiamarne un altro, con o senza `CALL`, fino a 8 livelli; alla fine si torna al
  batch che l'ha chiamato (diversamente da MS-DOS, dove senza `CALL` non si torna).

**Variabili nelle righe**

| Scrittura | Valore |
|---|---|
| `%0` | il nome del batch come è stato scritto |
| `%1`-`%9` | gli argomenti (dopo `SHIFT`, quelli successivi) |
| `%NOME%` | variabile d'ambiente; vuota se non esiste |
| `%ERRORLEVEL%` | codice di uscita dell'ultimo programma |
| `%CD%`, `%DATE%`, `%TIME%` | cartella corrente, data `gg/mm/aaaa`, ora `hh:mm:ss` |
| `%%` | un `%` |

Le variabili `%NOME%`, `%ERRORLEVEL%` ecc. valgono anche al prompt dei comandi; lì una variabile
che non esiste resta scritta com'è.

**ERRORLEVEL.** È il codice di uscita dell'ultimo programma `.ELF` (255 crash, 254 Ctrl+Break,
1 se il programma non c'è) o di `FIND` (0 trovato, 1 no, 2 errore). Gli altri comandi interni
non lo cambiano.

**IF**

| Forma | Vera se |
|---|---|
| `IF ERRORLEVEL n comando` | ERRORLEVEL è n o più |
| `IF EXIST file comando` | il file o la cartella esiste (`D:\` vale se il disco c'è; caratteri jolly ammessi, solo per i file) |
| `IF stringa1==stringa2 comando` | le stringhe sono uguali, virgolette comprese |
| `IF /I stringa1==stringa2 comando` | uguali senza distinguere maiuscole e minuscole |
| `IF NOT ... comando` | la condizione è falsa |

**GOTO etichetta** continua dalla riga dopo `:etichetta` (maiuscole e minuscole non contano);
`GOTO :EOF` finisce il batch. Un'etichetta che non c'è dà *Label not found* e ferma il batch.

**SHIFT** sposta gli argomenti di uno: `%1` prende il valore di `%2` e così via.

**FOR %%V IN (insieme) DO comando** (al prompt `%V`): esegue il comando una volta per ogni voce
dell'insieme, separate da spazi, virgole o punti e virgola, sostituendo `%%V`. Una voce con
caratteri jolly diventa l'elenco dei file corrispondenti, con la cartella come è scritta.

```
@ECHO OFF
REM COPIA.BAT: copia i file indicati sulla chiavetta
IF "%1"=="" GOTO uso
IF NOT EXIST D:\ GOTO nousb
:ancora
IF "%1"=="" GOTO :EOF
COPY %1 D:\
SHIFT
GOTO ancora
:uso
ECHO uso: COPIA file [file ...]
GOTO :EOF
:nousb
ECHO inserire la chiavetta USB
```

```
FOR %%F IN (*.TXT) DO TYPE %%F
FIND "errore" LOG.TXT > NUL
IF ERRORLEVEL 1 ECHO nessun errore
```

## Redirezione e pipe

| Sintassi | Effetto |
|---|---|
| `cmd > file` | l'uscita in un file (lo crea o lo svuota) |
| `cmd >> file` | l'uscita in fondo a un file |
| `cmd < file` | l'ingresso da un file |
| `cmd > NUL` | l'uscita viene buttata |
| `cmd 2> file`, `cmd 2>> file` | i messaggi d'errore (stderr) in un file |
| `cmd > file 2>&1` | uscita ed errori nello stesso file |
| `cmd1 \| cmd2` | l'uscita di cmd1 diventa l'ingresso di cmd2 (fino a 8 comandi) |

Valgono per i comandi interni, per i file batch e per i programmi (che ereditano i canali dalla
shell). I nomi tra virgolette possono contenere spazi; `<`, `>` e `|` tra virgolette non sono
operatori. `CON` indica la console.

Le pipe sono in stile DOS: i comandi girano uno dopo l'altro e passano i dati in file temporanei
`P4PIPE0.TMP`/`P4PIPE1.TMP` nella cartella `%TEMP%` (se esiste) o in `\P4DOS` del disco di avvio,
cancellati alla fine. Con l'uscita rediretta `TYPE /P`, `DIR /P` e `MORE` non fanno pause; il
prompt di `MORE` va sempre sullo schermo.

```
DIR > ELENCO.TXT
ECHO fine >> ELENCO.TXT
DIR \P4DOS\BIN | FIND /I ".ELF"
TYPE NOMI.TXT | SORT | MORE
SORT /R < NOMI.TXT > ORDINATI.TXT
HELLO > NUL
```

`2>` vale per quello che i programmi scrivono su stderr; i comandi interni scrivono i loro
messaggi su stdout, come in MS-DOS, quindi `2>` non li cattura (`DIR X > NUL` nasconde anche
*File not found*). `1>` è lo stesso di `>`.

## Variabili d'ambiente

| Variabile | Uso |
|---|---|
| `PATH` | dove cercare programmi e batch |
| `ERRORLEVEL`, `CD`, `DATE`, `TIME` | calcolate al momento (vedi *File batch*), se non c'è una variabile con lo stesso nome |
| `PROMPT` | il prompt |
| `TEMP` | cartella dei file temporanei delle pipe |
| `COMSPEC` | percorso del sistema (impostata dal BIOS) |
| `P4BOOT` | modo di avvio scelto al POST (impostata dal BIOS) |

## Compilare e installare il sistema

```
PY=C:/Users/max_s/.espressif/python_env/idf6.1_py3.13_env/Scripts/python.exe
$PY -I sdk/tools/p4cc.py -o build/KERNEL.ELF os/kernel.c
scp build/KERNEL.ELF p4dos@192.168.1.113:/C/P4DOS/KERNEL.ELF
```

Il nuovo sistema parte al riavvio successivo (`REBOOT`).

Il compilatore `CC` vive nel repository `tinycc-rv32` (branch `p4dos`, cartella `p4dos/`):
`sh p4dos/build.sh` compila `build/CC.ELF` con `p4cc.py` e prepara in `build/sd/P4DOS/TCC` gli
header e le librerie da copiare in `C:\P4DOS\TCC` (`build/sd/upload.txt` è il batch per `sftp`). Senza rete:
`$PY -I tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' --boot`.
