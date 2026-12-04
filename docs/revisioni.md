# Registro delle revisioni

Qui teniamo traccia di cosa cambiamo nel repository a ogni revisione e perché. La revisione più recente sta in alto.

## 04/12/2026: controllo di coerenza, schemi elettrici corretti

### Schemi KiCad

- `hardware/pi5->esp32/`: la resistenza da 10 kΩ era tra WAKE (GPIO42/J2) e GND, cioè proprio dove non deve stare perché terrebbe J2 premuto. Spostata su ALIVE, verso GND lato ESP. Aggiunte le tre resistenze da 1 kΩ in serie su ALIVE e sulle due linee UART (R3-R5). L'ESP ora è `U1` e i numeri dei pin del Pi sono quelli fisici dell'header (prima erano numerati in senso antiorario, quindi GPIO17 risultava il pin 6 invece dell'11).
- `hardware/sensors/BME280/`: SCL era collegato a GPIO47 e SDA a GPIO48. Ora SDA va a GPIO47 e SCL a GPIO21, come nel firmware. Collegato al 3,3 V il pin VDDIO, che era scollegato.
- Riscritti `pi5->esp32.md` (diceva di collegare J2 al GPIO1, che è ALIVE) e `GY-BME280.md` (SCL sul GPIO48 e vecchio percorso del firmware).
- Le immagini `circuito.png` e `output.png` vanno riesportate da KiCad.

### Codice

- Il CSV della foto si scrive anche quando lo scatto fallisce, con `image_file` vuoto e il motivo in `errors`. Prima la colonna `errors` restava sempre vuota.
- `esp_link`: se la riga `END` arriva rovinata o non arriva, la pagina non viene confermata e si richiede, invece di interrompere tutto lo scambio.
- `sensors.py`: uscita digitale del metano attiva bassa, come su quasi tutti i moduli MQ (da verificare).

### Documentazione e repository

- Allineati README, pinout, configurazione, dati e protocollo allo stato attuale (GPIO35-37 sull'header, LED sul GPIO2 da verificare, secondo partitore per DO del metano, limite del controllo dell'ora con fake-hwclock).
- `.obsidian/workspace.json` tolto dal repository e aggiunto al `.gitignore`; tolta la cartella vuota `static/`.

## 30/11/2026: wake deciso dalle misure, memoria su flash e microSD

Avevamo frainteso il procedimento: non è una camera a rilevare l'evento che accende il Pi. L'ESP riceve i dati del BME280 e, quando il machine learning (da fare) riconosce certi valori, sveglia il Pi, che scatta la foto e salva i metadati. In più l'ESP deve conservare tutte le misure e mandarle al Pi al risveglio, non tenerle solo in RAM.

### Firmware ESP32

- Tolto il rilevamento del movimento con la OV3660: sezione camera, comando `c`, record `E`. La PSRAM non serve più.
- Nuovo `deciderValuta()`: riceve ogni misura e per ora risponde sempre no. Il Pi si sveglia solo con `w`.
- Le misure si salvano in CSV nella flash (LittleFS) e, se c'è, sulla microSD. Resistono ai riavvii e, dopo l'ACK del Pi, si cancellano da tutte e due. Nuovo file `partitions.csv`.
- Ogni richiesta di wake lascia un record `W` con motivo, esito e misura che l'ha causata.
- `seq` non riparte al riavvio; i record si identificano con (archivio, seq).
- Nuovo comando di diagnostica `z` per ripristinare una flash guasta. Tolti i GPIO 38-40 dalla ricerca `a`, perché ora sono della microSD.

### Protocollo e software del Pi

- Righe CSV con CRC-16 al posto dello XOR, e `GET` a pagine con un limite di tempo: così anche mesi di misure non superano il timeout del servizio.
- L'ora di una misura è vuota (`time_source` = `unknown`) se l'ESP si è riavviato prima di riceverla.
- `bme280.csv` diventa la cartella `bme280/`, con un CSV per risveglio (uno al giorno nell'app continuativa); `camera_events.csv` diventa `wakes.csv`.
- Nel CSV della foto: nome del file con tutte le misure (`bme_file`), wake che ha acceso il Pi e misura che l'ha causato.

Il firmware e il Pi vanno aggiornati insieme, perché il protocollo non è compatibile con quello di prima.

### Come è stato provato

Su PC, con il firmware vero compilato con librerie Arduino simulate e collegato a `esp_link.py` su una pseudo-seriale: riavvii, righe corrotte, caduta prima dell'ACK, SD assente, inserita dopo o guasta, flash guasta o piena, riga troncata, wake riuscito, fallito e ignorato. Non è ancora stato compilato con Arduino IDE né provato sulla scheda.

## 27/11/2026 (seconda parte): chiusura di `issues.md`

Abbiamo chiuso tutte le voci rimaste aperte e tolto `issues.md`. Le cose che si possono fare solo con le schede in mano sono diventate passi delle [prove al banco](setup-risveglio.md#4-prove-al-banco) con il risultato atteso, e il resto è nella lista "Da fare" del README.

### Codice

- Orologio del Pi: tutti i CSV hanno una colonna (`pi_clock_synced` o `sensors_clock_synced`) che dice se in quel momento l'orologio era sincronizzato con NTP. Serve a riconoscere i dati raccolti con un'ora non verificata, per esempio in campo senza rete e senza batteria dell'RTC. La funzione è `storage.clock_synced()`.
- Metano: dimensionato il partitore tra l'uscita a 5 V del modulo MQ-4 e l'MCP3008 (10 kΩ + 18 kΩ, al massimo 3,21 V sul canale). `sensors.py` riporta la lettura alla tensione vera del sensore ([pinout.md](pinout.md)).
- Umidità del suolo: nuovo comando `python -m smartcam.sensors --calibra-suolo`, che dà la media di 10 letture per trovare i due punti di calibrazione (prova 16).
- Picamera2: valutata e non adottata, per ora resta `rpicam-still`. Il motivo è scritto in [guida-codice.md](guida-codice.md) e nel commento di `capture_client.py`.
- `.gitignore`: aggiunto `.history/` (cronologia locale di VS Code).

### Spostato nelle prove al banco

- Livello di WAKE durante il reset dell'ESP (prova 5).
- Back-powering tra le schede attraverso ALIVE e UART (prova 8).
- BME280 che non risponde e controllo BME280/BMP280 (prova 3).
- Camera e taratura del movimento, consumi (allora prove 4, 18, 19; il movimento è stato tolto il 30/11 e oggi i consumi sono la prova 19).
- Sensore acqua, calibrazione del suolo e partitore del metano (prove 15-17).

### Spostato nella lista "Da fare" del README

- Aggiornare gli schemi KiCad ai collegamenti di [pinout.md](pinout.md).
- Montare la batteria dell'RTC del Pi.

### Da fare a mano con git

- Togliere dal repository le due cartelle `configurazioni_fisiche/*/.history`, registrate per sbaglio come submodule senza `.gitmodules`, e `.vscode/c_cpp_properties.json`, che è nel `.gitignore` ma era stato aggiunto prima della regola. Fatto il 04/12/2026 (commit `54df94c`).

## 27/11/2026: firmware in un file, raccolta dati completa, documentazione

Siamo partiti dal piano operativo e abbiamo ricontrollato documentazione, firmware e script del Pi. La mattina avevamo provato il wake: il Pi si accendeva con il comando `w` dell'ESP, ma l'ESP non trovava il BME280.

### Firmware ESP32

- Prima c'erano `src/main/main.ino` e `src/main/main_diagnostica.ino`, identici e nella stessa cartella, quindi il progetto non compilava. Adesso c'è un solo file, `firmware/esp32/main/main.ino`, diviso in 8 sezioni numerate. In cima c'è l'interruttore `#define DIAGNOSTICA`: con 1 si aggiungono i comandi di prova del cablaggio (`p`, `a`, `l`, `u`, `c`), con 0 è il firmware di campo.
- Tolti `platformio.ini`, `include/secrets.h.example` (non era usato) e la cartella `src/`: il firmware si apre e si carica con Arduino IDE ([setup-risveglio.md §2.2](setup-risveglio.md#22-caricare-il-firmware-arduino-ide)).
- La camera OV3660 della scheda adesso è usata per rilevare il movimento: confronto a blocchi con uno sfondo che si aggiorna lentamente. Un movimento accende il Pi, con almeno 30 s tra due wake. Le soglie vanno tarate. La Camera Module 3 non si può collegare all'ESP32-S3 (ha un'interfaccia MIPI CSI-2, l'ESP32-S3 solo quella parallela), quindi resta sul Pi.
- Il BME280 viene misurato ogni minuto anche a Pi spento. Misure ed eventi della camera restano in un buffer di 48 ore finché il Pi non conferma di averli salvati.
- L'indirizzo del BME280 viene cercato in automatico (0x76 e 0x77) e il firmware legge il chip ID, perché la libreria accetta anche il BMP280, che non ha l'umidità.
- Il wake non blocca più il `loop()` per 15 secondi: è una macchina a stati.
- Pin attuali: SDA 47, SCL 21 (il GPIO48 pilota il LED RGB), RX dal Pi sul GPIO41 (filo nuovo).

### Collegamento Pi–ESP

- La UART adesso va nei due sensi: serve il filo Pi GPIO14 → 1 kΩ → ESP GPIO41.
- Nuovo protocollo `HELLO` / `TIME` / `GET` / `ACK` con checksum. Il Pi ricava l'ora di ogni misura dalla sua età, quindi l'ora della misura è distinta da quella di ricezione, come chiede il piano ([protocollo-uart.md](protocollo-uart.md)).
- Il GPS era configurato sulla stessa UART dell'ESP: spostato sulla UART2, GPIO4/5.

### Software del Pi

- Nuovo modulo `esp_link.py` che scarica misure ed eventi dall'ESP. Prima sul Pi non c'era nessun programma che leggesse la UART.
- I metadati non sono più in un JSON scritto solo con il GPS: accanto a ogni foto c'è un CSV con tutto. Le serie temporali sono in `bme280.csv`, `camera_events.csv` e `sensors.csv` ([dati-csv.md](dati-csv.md)). Abbiamo valutato SQLite e scelto i CSV.
- `capture_client.py` fa tutto il ciclo (foto, ESP, sensori, CSV) e ha la modalità continuativa con cadenze separate e fascia oraria.
- `sensors.py`: corretto il sensore d'acqua che dava il risultato al contrario; un sensore guasto non risulta più "ok"; tolto RPi.GPIO, che sul Pi 5 non funziona; umidità del suolo calcolata da due punti di calibrazione.
- `capture_rpi.sh` esporta le variabili di `.env.systemd`, che prima non arrivavano a Python.
- Nomi delle foto in UTC con i millisecondi; un solo `--timeout-ms`.
- Nuovi moduli `config.py` (percorsi, porte, cadenze) e `storage.py` (scrittura dei CSV); tolto `photo_metadata.py`.
- L'unità systemd non aspetta più la rete. Lo spegnimento a fine ciclo è voluto.

### Documentazione

- Nuovi: [pinout.md](pinout.md) (tutti i pin di Pi, ESP32 e BME280), [protocollo-uart.md](protocollo-uart.md), [dati-csv.md](dati-csv.md) e questo registro.
- Riscritti README, [setup-risveglio.md](setup-risveglio.md), [guida-codice.md](guida-codice.md) e la lista dei problemi aperti (allora `issues.md`).
- `hardware/sensors/BME280/GY-BME280.md.md` rinominato in `GY-BME280.md`.

### File tolti

- `db/init.sql`: bozza PostgreSQL incompleta e non usata.
- `raspberry_pi/data/sensors.csv`: conteneva una riga di prova; adesso `raspberry_pi/data/` è nel `.gitignore`.

### Come è stato provato

- Firmware: compilato senza warning, con `DIAGNOSTICA` a 0 e a 1. Non è ancora stato caricato sulla scheda.
- Software del Pi: provato su PC con un finto ESP su una pseudo-seriale, che parla lo stesso protocollo del firmware, una camera finta e nessun sensore. Abbiamo provato anche il caso di una riga corrotta: la misura arriva al giro successivo e non si perde niente.
- Da fare sulle schede: BME280, UART con il filo nuovo, camera e soglie del movimento.

## 10/11/2026: prima revisione del codice

Prima lettura completa del codice, con l'elenco dei problemi trovati in `issues.md`. Corretti i problemi bloccanti del ciclo di scatto: package `smartcam`, spegnimento garantito dall'unità systemd, gestione degli exit code. Parser GPS sostituito con pynmea2, ADC letto con `gpiozero.MCP3008`.
