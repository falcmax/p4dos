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
| `CD` / `CHDIR [path]` | mostra o cambia la cartella corrente |
| `CLS` | pulisce lo schermo |
| `COPY src [dest]` | copia file (caratteri jolly ammessi) |
| `DATE [gg-mm-aaaa]` | mostra o imposta la data |
| `DEL` / `ERASE files` | cancella file (caratteri jolly ammessi) |
| `DIR [path] [/W] [/P] [/A]` | elenco: `/W` largo, `/P` una schermata alla volta, `/A` anche i file nascosti e di sistema |
| `ECHO [ON\|OFF\|testo]`, `ECHO.` | mostra un testo o accende/spegne l'eco dei comandi; `ECHO.` scrive una riga vuota |
| `EXIT` | esce dall'interprete (il BIOS chiede di riavviare) |
| `FIND [/V /C /N /I] "testo" [files]` | righe che contengono il testo: `/V` quelle che non lo contengono, `/C` solo il conteggio, `/N` numeri di riga, `/I` ignora maiuscole e minuscole. Stato di uscita 0 se trovato, 1 se no, 2 per errore |
| `HELP`, `?` | elenco dei comandi |
| `IPCONFIG` | rete: collegamento, indirizzo, maschera, gateway, MAC, ora da internet, server SSH |
| `KEYB [UK\|IT\|US]` | layout della tastiera |
| `MD` / `MKDIR dir` | crea una cartella |
| `MEM` | memoria libera |
| `MODE [80x25\|160x45\|160x60\|160x80]` | modo testo; anche `MODE CON COLS=c LINES=l`; senza argomenti mostra il modo attuale |
| `MORE [file]` | mostra un file o l'uscita di un altro comando una schermata alla volta (un tasto continua, Q o Esc esce) |
| `PATH [dir;dir]` | mostra o imposta il percorso di ricerca; `PATH ;` lo cancella |
| `PAUSE` | attende un tasto |
| `PLAY [file] [/L]` | musica WAV/MP3/OGG in sottofondo (`/L` in loop); `PLAY` da solo la ferma |
| `PROMPT [testo]` | imposta il prompt |
| `REBOOT` | riavvia la scheda |
| `REM` | commento (nei file batch) |
| `REN` / `RENAME vecchio nuovo` | rinomina un file |
| `RD` / `RMDIR dir` | cancella una cartella vuota |
| `SET [nome[=valore]]` | mostra o imposta le variabili d'ambiente; `SET nome=` la toglie |
| `SORT [/R] [/+n] [file]` | righe in ordine senza distinguere maiuscole e minuscole; `/R` inverso, `/+n` dalla colonna n |
| `TIME [hh:mm[:ss]]` | mostra o imposta l'ora |
| `TYPE file [/P]` | mostra un file di testo (`/P` una schermata alla volta) |
| `VER` | versione di P4-DOS, del BIOS e delle API |
| `VOL [d:]` | etichetta e spazio di un disco |
| `VOLUME [0-100]` | mostra o imposta il volume del suono |

Ctrl+C o Esc interrompono gli elenchi lunghi (`DIR`, `TYPE`, `FIND`, `MORE`).

## Programmi e file batch

Un nome che non è un comando interno viene cercato come `.BAT` e poi come `.ELF`, nella cartella
corrente e poi nelle cartelle del `PATH`. `NOME.ELF` esplicito salta la ricerca del batch.
*Bad command or file name* se non c'è. Dopo un programma la shell riaccende il cursore.

Programmi esterni nel repository (`programs/`, da copiare in `\P4DOS\BIN`):

| Programma | Descrizione |
|---|---|
| `HELLO` | programma di esempio: argomenti, file, memoria |
| `GFXDEMO [1-6] [file]` | demo di grafica e suono (primitive, sprite, plasma, PPA, modo diretto, suono) |
| `VIEW file\|*.JPG ...` | visualizzatore di immagini JPEG/PNG/BMP (Spazio/frecce, Home, I informazioni, Esc) |
| `CRASH NULL\|READ\|ILL\|JUMP\|STACK\|LOOP` | prova la protezione dei programmi |

### File batch

- Una riga per comando; righe vuote ed etichette (`:nome`) sono saltate.
- `@` all'inizio della riga: la riga non viene mostrata anche con `ECHO ON`.
- `%0`-`%9`: il nome del batch e i suoi argomenti; `%NOME%`: variabile d'ambiente; `%%`: `%`.
- Un batch può chiamarne un altro (fino a 8 livelli).
- Ctrl+C o Esc durante il batch: *Terminate batch job (Y/N)? Y*.
- Non ci sono `GOTO`, `IF`, `FOR`, `CALL` né `SHIFT`.

## Redirezione e pipe

| Sintassi | Effetto |
|---|---|
| `cmd > file` | l'uscita in un file (lo crea o lo svuota) |
| `cmd >> file` | l'uscita in fondo a un file |
| `cmd < file` | l'ingresso da un file |
| `cmd > NUL` | l'uscita viene buttata |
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

Non c'è `2>`: i messaggi d'errore dei programmi su stderr vanno sempre allo schermo.

## Variabili d'ambiente

| Variabile | Uso |
|---|---|
| `PATH` | dove cercare programmi e batch |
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

Il nuovo sistema parte al riavvio successivo (`REBOOT`). Senza rete:
`$PY -I tools/p4upload.py COM7 build/KERNEL.ELF 'C:\P4DOS\KERNEL.ELF' --boot`.
