# Guida al codice

Qui spieghiamo cosa fa ogni file sorgente e cosa non fa ancora. Gli obiettivi completi sono in [`plan.pdf`](plan.pdf): il codice di oggi ne copre una parte.

## Il quadro generale

```text
ESP32-S3-CAM (sempre acceso)               Raspberry Pi 5 (acceso solo quando serve)

BME280 ──I2C──► misura ogni minuto
                → flash (+ microSD)
                → decider ── WAKE (GPIO42 → J2) ──► il Pi si accende
ALIVE ◄────────────── GPIO17 alto ─────────  systemd lancia capture_rpi.sh --oneshot
                                             1. foto con rpicam-still
UART ◄─── HELLO / TIME / GET / ACK ──────── 2. esp_link scarica le misure e i wake
     ───► INFO / M / W / END / OK ────────►     → bme280/<scambio>.csv, wakes.csv
     (dopo l'ACK l'ESP cancella)             3. sensors legge GPS, acqua, suolo, metano → sensors.csv
                                             4. CSV accanto alla foto con tutti i metadati
                                             5. poweroff → ALIVE torna basso
```

Cosa funziona oggi:

- il wake del Pi dall'ESP con il comando `w` (provato il 27/11 con il firmware di allora);
- salvataggio delle misure su flash e microSD, scaricamento a pagine e record di wake (provati su PC facendo girare il firmware con librerie Arduino simulate, da provare sulle schede);
- foto, sensori del Pi e CSV dei metadati (provati su PC con una camera finta e senza sensori);
- la modalità continuativa con cadenze separate per foto e sensori e la fascia oraria.

Cosa manca: forecaster e decider, analisi delle immagini, trasferimento al server, accesso remoto.

---

## Firmware ESP32: `firmware/esp32/main/main.ino`

Il firmware è un unico sketch per Arduino IDE, diviso in sezioni numerate:

| Sezione | Contenuto |
|---|---|
| 1. configurazione | pin (collegamento con il Pi, BME280, microSD), tempi, dimensioni della memoria |
| 2. memoria | record in CSV su flash e microSD, non ancora confermati dal Pi |
| 3. BME280 | inizializzazione, misura in forced mode, scansione I2C |
| 4. decider | `deciderValuta()`, segnaposto per il machine learning |
| 5. collegamento con il Pi | WAKE, ALIVE e protocollo UART |
| 6. diagnostica | comandi di prova del cablaggio, compilati solo con `DIAGNOSTICA 1` |
| 7. comandi dal monitor USB | `w`, `r`, `s`, `i`, `h` |
| 8. `setup()` e `loop()` | |

Prima c'erano `main.ino` e `main_diagnostica.ino`, due copie dello stesso codice nella stessa cartella. Così non compilava, perché Arduino IDE unisce tutti i `.ino` di una cartella e `setup()` e `loop()` risultavano definite due volte. In più ogni modifica andava fatta due volte. Adesso c'è un file solo, e l'interruttore `#define DIAGNOSTICA` in cima decide se compilare anche i comandi di prova. Abbiamo anche tolto la configurazione PlatformIO: usiamo solo Arduino IDE.

I tipi (`EsitoMisura`, `Misura`, `Riga`, `Segmento`, `StatoWake` e gli altri) sono tutti in alto, prima delle funzioni, perché Arduino IDE genera da solo i prototipi delle funzioni e li mette prima della prima funzione: lì i tipi devono essere già definiti.

### `loop()`

Gira ogni 10 ms e chiama quattro funzioni, che non aspettano eventi esterni (l'invio di una pagina al Pi può durare circa 3 s):

1. `bmeAggiorna()`: se il sensore non è pronto riprova a inizializzarlo ogni 10 s; ogni minuto fa una misura, la salva (anche se il sensore manca, con l'esito di errore) e la passa al decider;
2. `memoriaAggiorna()`: se la microSD manca riprova a montarla ogni 10 minuti;
3. `linkAggiorna()`: segue ALIVE, apre o chiude la UART, porta avanti l'impulso di WAKE e risponde ai comandi del Pi;
4. `leggiComandiUsb()`: comandi dal monitor.

Prima l'attesa di ALIVE dopo il wake fermava tutto per 15 secondi. Adesso il wake è una piccola macchina a stati (`RIPOSO → IMPULSO → ATTESA_ALIVE`).

### Memoria

Ogni record è una riga CSV con il suo CRC: una misura (`M`) o una richiesta di wake (`W`). Le righe stanno in segmenti da 256 nella flash (LittleFS) e, se c'è, anche sulla microSD. Misure e wake condividono il numero progressivo `seq`, che non riparte al riavvio. `memoriaSalva()` scrive un record; `memoriaConferma(seq)`, chiamata solo dall'`ACK`, cancella da entrambe le memorie i segmenti confermati per intero, mentre quelli confermati in parte restano, e l'ultimo `seq` confermato, salvato in NVS, evita di rimandarne i record. `liberaFlash()` elimina i segmenti più vecchi quando lo spazio sta per finire. Dopo un riavvio si apre sempre un segmento nuovo, perché l'ultimo potrebbe finire a metà riga.

`partitions.csv`, nella cartella dello sketch, dà 3 MB al programma e 12,9 MB alle misure. Il formato e i casi di guasto sono in [protocollo-uart.md](protocollo-uart.md#la-memoria-dellesp).

### BME280

`bmeInizializza()` legge il registro dell'ID chip (0xD0) agli indirizzi 0x76 e 0x77 e inizializza la libreria SparkFun sul primo che risponde. Il controllo dell'ID lo facciamo noi perché la libreria accetta anche il BMP280, che non ha l'umidità: in quel caso l'esito delle misure è `MISURA_SENZA_UMIDITA` e l'umidità resta vuota.

`bmeMisura()` usa il forced mode: il sensore fa una conversione e torna a dormire. Con l'oversampling x1 la conversione dura al massimo 9,3 ms, quindi aspettiamo 10 ms e poi il bit "measuring", con un limite di 100 ms. Se il limite scade (per esempio il cavo si è staccato e il registro si legge 0xFF) il sensore viene segnato come non pronto e reinizializzato. I valori fuori dai limiti del datasheet vengono scartati.

### Decider

`deciderValuta()` riceve ogni misura appena salvata e dice se svegliare il Pi. Per ora risponde sempre no: il machine learning andrà lì dentro. La OV3660 non è usata e la Camera Module 3, che sta sul Pi, serve solo a fare le foto.

### Collegamento con il Pi

Il protocollo è in [protocollo-uart.md](protocollo-uart.md). Due dettagli:

- la UART si apre solo con ALIVE alto e, quando si chiude, il pin TX torna un ingresso per non alimentare il Pi in halt attraverso il suo RXD;
- `linkRichiediWake()` non manda l'impulso se ALIVE è già alto, perché un'altra pressione di J2 a Pi acceso lo spegnerebbe. Ogni richiesta lascia un record `W` con motivo, esito e misura che l'ha causata.

### Diagnostica

Con `DIAGNOSTICA 1` si aggiungono i comandi `p`, `a`, `l`, `u`, `z` (tabella in [setup-risveglio.md](setup-risveglio.md#23-comandi-dal-monitor)). Il più utile per il problema del BME280 è `p`: legge SDA e SCL con il pulldown interno attivo, e da lì si capisce se il modulo è collegato e alimentato senza bisogno del multimetro.

Il firmware compila senza warning su PC con `g++ -Wall -Wextra` e librerie Arduino simulate, in tutte e due le versioni (30/11/2026). Va ancora compilato con Arduino IDE e caricato sulla scheda.

---

## Software del Raspberry Pi: `raspberry_pi/`

```text
raspberry_pi/
├── capture_rpi.sh            avvio (a mano o da systemd)
├── requirements.txt          dipendenze Python
├── smartcam/                 package Python
│   ├── capture_client.py     programma principale: foto + raccolta dati
│   ├── esp_link.py           scarica dall'ESP misure del BME280 e wake
│   ├── sensors.py            sensori collegati al Pi
│   ├── gps_reader.py         GPS (NMEA)
│   ├── storage.py            scrittura dei CSV
│   └── config.py             percorsi, porte, cadenze
├── systemd/
│   ├── insect-capture.service
│   └── .env.systemd.example
└── data/                     dati raccolti (non nel repository)
```

I moduli usano import relativi, quindi vanno lanciati come moduli dalla cartella `raspberry_pi/`:

```bash
cd raspberry_pi
.venv/bin/python -m smartcam.capture_client --oneshot
.venv/bin/python -m smartcam.esp_link
.venv/bin/python -m smartcam.sensors
.venv/bin/python -m smartcam.gps_reader
```

### `capture_rpi.sh`

Carica `.env.systemd` (con `set -a`, altrimenti le variabili non arrivano a Python), attiva il virtualenv in `VENV_DIR` e lancia `smartcam.capture_client` con gli stessi argomenti. Non spegne il Pi: lo fa l'unità systemd.

### `smartcam/capture_client.py`

È il programma principale e ha due modalità.

Con `--oneshot` (app selettiva) fa, in quest'ordine:

1. la foto, per prima perché è il motivo per cui il Pi è stato acceso;
2. lo scambio con l'ESP (`esp_link.sync()`);
3. la lettura dei sensori (`sensors.read_and_save()`);
4. il CSV accanto alla foto (scritto anche se lo scatto è fallito, con il motivo in `errors`), con impostazioni di scatto, `sha256` del file, ultima misura del BME280, nome del CSV con tutte le misure ricevute, wake che ha acceso il Pi con la misura che l'ha causato, esito dello scambio con l'ESP e lettura dei sensori.

Senza `--oneshot` (app continuativa) ripete i passi 2-3 ogni `--sensor-interval` secondi e 1-4 ogni `--interval` secondi, solo dentro la fascia `DAILY_WINDOW_START`-`DAILY_WINDOW_END`. Le scadenze avanzano di un periodo fisso sul tempo monotono, quindi la durata dello scatto non fa slittare la cadenza.

Lo scatto lancia `rpicam-still` con un timeout, così una camera bloccata non blocca il ciclo. Abbiamo valutato la libreria [Picamera2](https://github.com/raspberrypi/picamera2), che terrebbe la camera aperta nel ciclo continuo (senza rifare ogni volta accensione e autofocus) e darebbe i metadati di scatto (esposizione, guadagno, posizione della lente). Per ora restiamo su `rpicam-still` perché lo scatto andrebbe riscritto e provato sulla camera vera; se lo faremo, quei metadati andranno aggiunti al CSV della foto. Il nome del file è l'ora UTC con i millisecondi più l'indice della camera (`--camera`, per quando avremo la seconda). `--zoom` fa un ritaglio centrale con `--roi`: non aggiunge dettaglio. Il profilo `macro` cambia solo i valori di default dell'autofocus. `--no-esp` serve per provare al banco senza ESP.

### `smartcam/esp_link.py`

Implementa il lato Pi del [protocollo UART](protocollo-uart.md). `sync()` manda `HELLO` e `TIME`, poi chiede i record a pagine con `GET`. Di ogni pagina scrive le misure in un CSV dentro `data/bme280/` e i wake in `data/wakes.csv`, solo quelli non ancora presenti (controllando la coppia archivio/seq negli ultimi file), e solo dopo che i file sono su disco manda `ACK`. Se una riga arriva corrotta l'ACK si ferma al record prima e il resto viene richiesto; se manca o è rovinata la riga `END` la pagina non viene confermata e si richiede. Dopo `ESP_SYNC_BUDGET` secondi smette e il resto arriva la volta dopo. `latest_measurement()` dà l'ultima misura, `wake_of_this_boot()` il wake che ha acceso il Pi, scartando quelli troppo vecchi rispetto all'avvio di Linux. Gli errori non generano eccezioni: finiscono nel campo `error` del risultato e poi nel CSV della foto.

### `smartcam/sensors.py`

Legge una volta tutti i sensori configurati nel dizionario `SENSORS` e aggiunge una riga a `data/sensors.csv`. Rispetto alla versione precedente:

- il sensore dell'acqua usa `is_active` di gpiozero: prima il valore veniva invertito due volte e "bagnato" usciva al contrario;
- un sensore che va in errore finisce in `sensors_failed` con il suo messaggio, invece di essere sostituito dal dummy e contato come "ok". Il dummy si sceglie solo esplicitamente (`"dummy": True`) e ha la sua colonna;
- sono state tolte le varianti con RPi.GPIO, che sul Pi 5 non funziona;
- la percentuale di umidità del suolo si calcola solo dopo aver inserito le due tensioni di calibrazione (`volt_dry`, `volt_wet`), e funziona sia per le sonde in cui la tensione sale con l'acqua sia per quelle in cui scende;
- per il metano salviamo la tensione: i ppm richiedono la calibrazione in aria pulita. Il modulo MQ-4 esce a 5 V, quindi tra sensore e MCP3008 c'è un partitore (10 kΩ + 18 kΩ, valori in `SENSORS`) e il codice riporta la lettura alla tensione vera del sensore;
- l'uscita digitale del metano (`digital_alarm_level`) è attiva bassa come quella del suolo, perché così fanno quasi tutti i moduli MQ: da verificare sul modulo vero;
- `python -m smartcam.sensors --calibra-suolo` stampa la media di 10 letture della sonda del suolo: serve a trovare `volt_dry` e `volt_wet` (prova 16 in [setup-risveglio.md](setup-risveglio.md#c-sensori-del-pi)).

Pin, canali e porte sono quelli di [pinout.md](pinout.md), ma i modelli dei sensori non sono ancora stati scelti.

### `smartcam/gps_reader.py`

Apre la seriale del GPS (UART2, `/dev/ttyAMA2`) e aspetta al massimo 5 s una frase GGA con un fix valido. Il parsing lo fa pynmea2, che controlla il checksum e accetta `$GPGGA` e `$GNGGA`; le frasi con qualità 0 vengono scartate perché pynmea2 restituirebbe coordinate 0,0. Nessun fix non è un errore (restituisce `None`), mentre porta o librerie mancanti sì.

### `smartcam/storage.py`

Funzioni per scrivere i CSV. `append_rows()` crea il file con l'intestazione, fa `fsync` prima di tornare e, se trova un file con intestazione diversa, lo rinomina invece di mescolare colonne diverse. `write_sidecar()` scrive il CSV di una foto. `read_tail()` legge solo la fine di un file, che cresce per mesi. `clock_synced()` chiede a `timedatectl` se l'orologio del Pi è sincronizzato con NTP; il risultato finisce nelle colonne `*clock_synced` di tutti i CSV. Il formato dei file è in [dati-csv.md](dati-csv.md).

### `systemd/insect-capture.service` e `.env.systemd.example`

L'unità dell'app selettiva: al boot lancia `capture_rpi.sh --oneshot` e poi spegne il Pi in ogni caso (successo, errore o timeout di 3 minuti). Se esiste `/boot/firmware/maintenance` viene saltata. Non aspetta più la rete, che allungava il boot senza motivo. Utente e percorsi (`rpi5-03`, `/home/rpi5-03/progetto`) vanno adattati al proprio Pi.

`.env.systemd.example` è il modello del file con percorsi, cadenze, fascia oraria e porte seriali; va copiato nella root del progetto come `.env.systemd`.

---

## Da dove viene il codice

All'inizio di ogni file c'è una sezione "Provenienza" che distingue le parti scritte da noi da quelle prese o adattate da fonti esterne.

| Parte | Fonte |
|---|---|
| Inizializzazione e forced mode del BME280 (`main.ino`, sezione 3) | esempi `Example2_I2CAddress` e `Example6_LowPower` della libreria [SparkFun BME280](https://github.com/sparkfun/SparkFun_BME280_Arduino_Library), MIT |
| Tempi di conversione, registro ID, limiti di misura | datasheet Bosch BME280 (BST-BME280-DS002) |
| Memoria (`main.ino`, sezione 2) | librerie LittleFS, SD_MMC e Preferences di Arduino-ESP32 |
| Checksum del protocollo UART | CRC-16/CCITT, algoritmo standard (sul Pi `binascii.crc_hqx`) |
| Parsing NMEA (`gps_reader.py`) | libreria [pynmea2](https://github.com/Knio/pynmea2), MIT |
| Lettura MCP3008 e ingressi digitali (`sensors.py`) | [gpiozero](https://gpiozero.readthedocs.io/en/stable/), BSD |
| Riga `SCRIPT_DIR=...` in `capture_rpi.sh` | risposta molto nota su Stack Overflow |
| Opzioni di `rpicam-still` | documentazione ufficiale Raspberry Pi |
| Direttive dell'unità systemd | documentazione di systemd |

Il resto (formato dei record, protocollo UART, gestione dei segmenti, macchina a stati del wake, comandi di diagnostica, raccolta dati e formato dei CSV) è scritto da noi.

Quando copiamo o adattiamo codice da internet aggiungiamo subito nel file un commento con l'URL, l'autore o il progetto, la licenza e cosa abbiamo modificato.
