# Protocollo UART tra Pi ed ESP32

Le misure del BME280 e le richieste di wake passano dall'ESP al Pi su una UART a 115200 baud (8N1), sui pin descritti in [pinout.md](pinout.md). Il codice è in `firmware/esp32/main/main.ino`, sezioni 2 e 5 (ESP), e `raspberry_pi/smartcam/esp_link.py` (Pi).

## Perché così

Il piano chiede che le misure arrivino al Pi con il loro timestamp e che nessuna vada persa. I vincoli sono questi:

- il Pi è spento quasi sempre, mentre l'ESP misura ogni minuto;
- l'ESP non ha un orologio con batteria: conosce il tempo trascorso dal suo avvio e, dopo il primo scambio, l'ora che gli manda il Pi;
- un byte corrotto non deve diventare una misura sbagliata né far perdere tutto l'invio.

Per questo:

1. l'ESP salva ogni record in CSV nella flash e, se c'è, sulla microSD, finché il Pi non conferma di averlo salvato. Dopo la conferma lo cancella da tutte e due;
2. parla solo il Pi: l'ESP risponde ai comandi, così non manda niente mentre il Pi sta ancora facendo il boot;
3. i dati viaggiano come righe CSV, una per record. Ogni riga ha il suo checksum, quindi una riga rovinata si ritrasmette e le altre restano valide;
4. il checksum è un CRC-16/CCITT (polinomio 0x1021, valore iniziale 0xFFFF), più robusto dello XOR delle frasi NMEA quando le righe sono migliaia;
5. i record si chiedono a pagine da 500 (circa 3 s): il Pi salva una pagina, la conferma e passa alla successiva. Se si interrompe, quello che è già confermato non va rimandato;
6. un record è identificato da `(archivio, seq)`. `archivio` è un numero casuale scelto una volta sola, quando nasce la memoria dell'ESP; `seq` non riparte al riavvio. `boot` cambia a ogni avvio e serve a capire se l'età del record è nota.

La UART si apre solo con ALIVE alto. Quando il Pi è in halt l'ESP rimette il pin TX come ingresso, altrimenti la linea a riposo (alta) alimenterebbe il Pi attraverso RXD.

## Comandi

Le righe sono testo ASCII che termina con `\n`. I comandi del Pi non hanno checksum, le risposte dell'ESP sì (`*` seguito da quattro cifre esadecimali, CRC dei caratteri prima dell'asterisco).

| Pi → ESP | ESP → Pi | Significato |
|---|---|---|
| `HELLO` | `INFO,<archivio>,<boot>,<uptime_ms>,<chip_id>,<indirizzo>,<da_inviare>,<persi>,<flash>,<sd>*CRC` | stato dell'ESP; `chip_id` 60 = BME280, 58 = BMP280, 00 = sensore non trovato; `persi` sono i record persi dall'avvio dell'ESP; `flash` e `sd` valgono 1 se la memoria funziona |
| `TIME,<epoch_s>` | `OK,TIME*CRC` oppure `ERR,TIME*CRC` | ora UNIX del Pi, che l'ESP salva accanto ai record successivi. Se l'ora è prima del 2026 l'ESP la rifiuta |
| `GET,<max>` | righe `M,...` e `W,...`, poi `END,<n>,<ultimo_seq>,<altri>*CRC` | al massimo `max` record (non più di 500), dal più vecchio non confermato; `altri` è 1 se ne restano |
| `ACK,<seq>` | `OK,ACK,<rimasti>*CRC` | il Pi ha salvato tutti i record fino a `seq`: l'ESP li cancella da flash e microSD |
| altro | `ERR,<comando>*CRC` | comando sconosciuto |

Riga di misura:

```text
M,<seq>,<boot>,<eta_ms>,<epoch>,<esito>,<temperatura>,<umidita>,<pressione>*CRC
```

- `boot`: 8 cifre esadecimali;
- `eta_ms`: da quanti millisecondi è stata fatta la misura. È vuoto se la misura viene da un avvio precedente dell'ESP;
- `epoch`: ora UNIX della misura secondo l'ESP, 0 se in quel momento non la conosceva;
- `esito`: 0 ok, 1 sensore assente, 2 timeout della conversione, 3 valori fuori scala, 4 BMP280 (manca l'umidità);
- temperatura in °C, umidità in %, pressione in hPa, con due decimali. Un valore non disponibile è un campo vuoto.

Anche le misure fallite vengono salvate con il loro esito: così sul Pi si vede quando il sensore non ha funzionato.

Riga di richiesta di wake:

```text
W,<seq>,<boot>,<eta_ms>,<epoch>,<motivo>,<esito>,<seq_misura>*CRC
```

- `motivo`: 0 decider, 1 comando `w` dal monitor;
- `esito`: 0 riuscito (ALIVE è salito), 1 fallito (impulso mandato, ALIVE ancora basso dopo 60 s), 2 Pi già acceso, 3 wake in corso o troppo ravvicinato. Negli ultimi due casi l'impulso non è partito;
- `seq_misura`: la misura che ha causato la richiesta, 0 se manuale.

Misure e wake usano lo stesso contatore `seq`, quindi un solo `ACK` li conferma tutti e due.

## Come si calcola l'ora

| `time_source` | Quando | Ora della misura |
|---|---|---|
| `age` | misura dell'avvio corrente dell'ESP e orologio del Pi plausibile | ora di ricezione − `eta_ms` |
| `esp_clock` | negli altri casi, se l'ESP conosceva l'ora | `epoch` |
| `unknown` | l'ESP si è riavviato prima di ricevere l'ora | vuota: non ne inventiamo una |

## Una sessione tipica

I CRC qui sono omessi.

```text
Pi:  HELLO
ESP: INFO,9B41C7E2,3FA2C011,7260345,60,76,4,0,1,1
Pi:  TIME,1795776000
ESP: OK,TIME
Pi:  GET,500
ESP: M,119,3FA2C011,180512,1795775819,0,17.92,72.01,1009.90
ESP: M,120,3FA2C011,120511,1795775879,0,17.95,71.88,1009.88
ESP: M,121,3FA2C011,60510,1795775939,0,18.01,71.60,1009.85
ESP: W,122,3FA2C011,60480,1795775939,0,0,121
ESP: END,4,122,0
     (il Pi scrive le misure in bme280/ e il wake in wakes.csv, poi fsync)
Pi:  ACK,122
ESP: OK,ACK,0
```

## La memoria dell'ESP

I record stanno in file ("segmenti") da 256 righe, nella cartella `/bme` della flash e in `/bme_<archivio>` sulla microSD, nello stesso formato CSV delle righe UART (con i millisecondi dall'avvio al posto dell'età). Una riga è circa 65 byte: i 12,9 MB della flash bastano, a una misura al minuto, per alcuni mesi.

- **Solo flash**: quando lo spazio sta per finire si elimina il segmento più vecchio e si contano i record persi.
- **Flash e microSD**: ogni riga si scrive su entrambe. Se la flash si riempie si toglie da lì il segmento più vecchio, che resta leggibile dalla SD.
- Se una scrittura fallisce su una delle due memorie, il `GET` legge la copia più completa.
- L'ultimo `seq` confermato sta in NVS (una piccola area della flash separata dai file) e si aggiorna prima di cancellare i file.
- I file si cancellano interi: se un segmento è confermato solo in parte resta finché non lo è tutto, ma i suoi record già confermati non vengono rimandati.

### Recuperare le misure da una microSD

Serve quando la SD è stata tolta mentre conteneva misure già eliminate dalla flash. Reinserirla non basta: se nel frattempo il Pi ha confermato record più recenti, l'ESP non rimanda quelli vecchi, però non li cancella. Si legge la SD da un PC: nella cartella `bme_<archivio>` ci sono i file CSV con le righe `M` e `W`, senza intestazione. Le colonne sono quelle descritte sopra, con i millisecondi dall'avvio dell'ESP al posto di `eta_ms`. I record da recuperare sono quelli il cui `seq` manca in `bme280/` e `wakes.csv`.

## Cosa succede se qualcosa va storto

| Caso | Comportamento |
|---|---|
| il Pi si spegne prima dell'ACK | l'ESP tiene i record e li rimanda; il Pi scarta quelli già salvati guardando `(archivio, seq)` |
| una riga arriva corrotta | il Pi la scarta e conferma solo fino al record prima; richiede subito il resto, al massimo tre volte di fila senza progressi |
| manca una riga intera | il numero di righe in `END` non torna: il Pi non conferma la pagina e la richiede |
| `END` arriva rovinato o non arriva | dopo 2 s senza righe il Pi non conferma la pagina e la richiede (al massimo tre volte di fila) |
| i record sono troppi | dopo `ESP_SYNC_BUDGET` secondi (90) il Pi smette di chiedere pagine; il resto arriva al ciclo dopo (`esp_remaining` = 1) |
| l'ESP non risponde | l'errore finisce nella colonna `esp_error` del CSV della foto; i record restano nell'ESP |
| l'ESP si riavvia o manca la corrente | i record già scritti restano in memoria; si perde al più quello in scrittura |
| la microSD manca o si guasta | si continua con la flash; si ritenta ogni 10 minuti |
| la flash non si monta | si usa la SD. Il firmware non la riformatta da solo, perché potrebbe contenere misure non inviate (comando `z` della diagnostica) |
| la microSD viene tolta mentre contiene segmenti non più in flash | quei record non arrivano al Pi ma restano sulla SD e si [recuperano a mano](#recuperare-le-misure-da-una-microsd) |

## Prova a mano

Con il firmware compilato con `DIAGNOSTICA 1`, il comando `u` collega la UART del Pi al monitor USB. Sul Pi:

```bash
picocom -b 115200 /dev/ttyAMA0      # per uscire: Ctrl+A poi Ctrl+X
```

Anche senza ponte si può scrivere `HELLO` o `GET,10` direttamente in picocom e vedere le risposte. Oppure, dalla cartella `raspberry_pi/`:

```bash
.venv/bin/python -m smartcam.esp_link
```
