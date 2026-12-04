# Configurazione di Raspberry Pi ed ESP32-S3-CAM

Qui ci sono le configurazioni di Pi ed ESP, i collegamenti tra le due schede e l'ordine in cui fare le prove al banco. I requisiti vengono da [`plan.pdf`](plan.pdf), i pin da [pinout.md](pinout.md).

## A che punto siamo (30/11/2026)

- Il wake funziona: dal monitor dell'ESP il comando `w` accende il Pi.
- Dopo il ciclo il Pi torna in halt da solo: è il comportamento voluto di `insect-capture.service`.
- L'ESP non trova il BME280: la scansione I2C non vede nessun dispositivo, nemmeno con SDA e SCL scambiati. Non è un problema di indirizzo ma di collegamento. Vedi la sezione 2.4.
- Il ricevitore delle misure sul Pi adesso c'è (`smartcam.esp_link`), ma serve il filo in più Pi GPIO14 → ESP GPIO41.
- Il 30/11 il firmware è cambiato: il Pi non si sveglia più per il movimento ma per decisione del decider, che per ora è un segnaposto (si sveglia solo con `w`). Le misure si salvano su flash e microSD. È provato solo su PC con una scheda simulata: va compilato con Arduino IDE e provato sulla scheda.

---

## 1. Raspberry Pi 5

### 1.1 Halt e consumo

Quando il Pi non serve lo mettiamo in halt: il sistema operativo è spento ma la scheda resta alimentata e si riaccende dal pulsante o dai pad J2. Se si toglie l'alimentazione J2 non serve più a niente. ESP32 e BME280 devono restare alimentati anche con il Pi in halt.

Nella EEPROM del Pi (`sudo rpi-eeprom-config --edit`):

```ini
POWER_OFF_ON_HALT=1
WAKE_ON_GPIO=0
```

`POWER_OFF_ON_HALT=1` spegne anche il 3,3 V durante l'halt e il consumo scende a circa 0,01 W secondo la [documentazione](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#raspberry-pi-bootloader-configuration) (lo misureremo noi). Ha anche un effetto che ci serve: quando il 3,3 V si spegne, GPIO17 va a zero, quindi ALIVE basso vuol dire che l'arresto è davvero finito. `WAKE_ON_GPIO=0` disattiva il risveglio da GPIO3, perché usiamo J2.

### 1.2 `config.txt`

In `/boot/firmware/config.txt`, in fondo:

```ini
gpio=17=op,dh          # ALIVE: GPIO17 uscita alta appena possibile durante il boot
dtparam=uart0=on       # UART0 su GPIO14/15 -> /dev/ttyAMA0, collegata all'ESP
dtoverlay=uart2-pi5    # UART2 su GPIO4/5   -> /dev/ttyAMA2, collegata al GPS
dtparam=spi=on         # SPI0 per l'MCP3008
```

Sulla UART0 non deve esserci la console di Linux, altrimenti l'ESP riceve i messaggi del kernel e il prompt di login. Con `sudo raspi-config` → Interface Options → Serial Port: "login shell over serial" No, "serial port hardware" Sì. Poi controllare che in `/boot/firmware/cmdline.txt` non ci sia `console=serial0,115200`.

Dopo il riavvio:

```bash
ls -l /dev/ttyAMA0 /dev/ttyAMA2 /dev/spidev0.0   # devono esistere tutti e tre
pinctrl get 17                                   # deve dire "op dh"
```

Il GPS prima era configurato anche lui su `/dev/ttyAMA0`, cioè sugli stessi pin dell'ESP: per questo lo abbiamo spostato sulla UART2.

### 1.3 Utente, permessi e orologio

L'utente che esegue gli script deve poter usare seriali, GPIO e SPI:

```bash
sudo usermod -aG dialout,gpio,spi,video rpi5-03
```

Il timestamp delle misure dell'ESP è calcolato con l'orologio del Pi, quindi l'ora del Pi deve essere giusta. In campo senza rete serve la batteria dell'RTC sul connettore BAT del Pi 5. Si controlla con `timedatectl`. Se l'ora è prima del 2026 il Pi non la manda all'ESP (lo scrive nel log). È un controllo grossolano: Raspberry Pi OS all'avvio rimette l'ora dell'ultimo spegnimento (fake-hwclock), quindi un'ora sbagliata ma successiva al 2026 passa. In ogni CSV c'è anche una colonna (`pi_clock_synced` o `sensors_clock_synced`) che dice se in quel momento l'orologio era stato sincronizzato con NTP: così dopo si possono riconoscere i dati con l'ora non verificata.

Il Pi nell'app selettiva si spegne da solo a fine ciclo, quindi per leggere i log di un ciclo bisogna guardare l'avvio precedente. Per farlo il journal deve essere persistente:

```bash
sudo mkdir -p /var/log/journal
sudo systemctl restart systemd-journald
journalctl -b -1 -u insect-capture.service   # log del ciclo dell'avvio precedente
```

### 1.4 Software

Prima configurazione: scrivere Raspberry Pi OS (Bookworm, 64 bit) sulla microSD con Raspberry Pi Imager, abilitando SSH e Wi-Fi. Prima di avviare, creare un file vuoto `maintenance` nella partizione `bootfs` (vedi 1.5). Poi:

```bash
ssh rpi5-03@rpi5-03.local
git clone <url del repository> /home/rpi5-03/progetto
cd /home/rpi5-03/progetto/raspberry_pi
python3 -m venv --system-site-packages .venv
.venv/bin/pip install -r requirements.txt
cd ..
cp raspberry_pi/systemd/.env.systemd.example .env.systemd
nano .env.systemd
```

Il virtualenv usa `gpiozero` e `lgpio` di Raspberry Pi OS (per questo `--system-site-packages`). In `.env.systemd` controllare percorsi, cadenze e porte seriali.

Prova del ciclo selettivo a mano, senza spegnimento:

```bash
bash raspberry_pi/capture_rpi.sh --oneshot            # foto + ESP + sensori
bash raspberry_pi/capture_rpi.sh --oneshot --no-esp   # se l'ESP non è collegato
```

I file finiscono in `raspberry_pi/data/` ([dati-csv.md](dati-csv.md)). L'exit code è 1 se foto, ESP o uno dei sensori non hanno funzionato; il motivo è nel log e nelle colonne `errors`, `esp_error` e `sensors_errors` del CSV della foto (che viene scritto anche se lo scatto è fallito).

Modalità continuativa (foto ogni `CAPTURE_INTERVAL` secondi, sensori ed ESP ogni `SENSOR_INTERVAL`, dentro la fascia `DAILY_WINDOW_*`):

```bash
bash raspberry_pi/capture_rpi.sh
```

### 1.5 Servizio dell'app selettiva e modalità manutenzione

[`insect-capture.service`](../raspberry_pi/systemd/insect-capture.service) a ogni boot lancia `capture_rpi.sh --oneshot` e poi spegne il Pi in ogni caso: se va tutto bene, se qualcosa fallisce o se lo script resta bloccato per più di 3 minuti. Va abilitato solo dopo aver provato tutto a mano:

```bash
sudo cp raspberry_pi/systemd/insect-capture.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable insect-capture.service
```

Non va abilitato per la raccolta continuativa né durante le prove, perché spegne il Pi a ogni avvio.

Per tenere il Pi acceso con il servizio abilitato si crea un file vuoto `maintenance` nella partizione di boot: finché esiste il servizio viene saltato.

```bash
sudo touch /boot/firmware/maintenance   # dal Pi
# dal PC: inserire la microSD e creare il file "maintenance" in "bootfs"
```

Per tornare al funzionamento normale basta cancellarlo.

---

## 2. ESP32-S3-CAM

### 2.1 Scheda e firmware

La scheda è una ESP32-S3-CAM generica: modulo ESP32-S3-N16R8 (16 MB di flash, 8 MB di PSRAM), camera OV3660, che non usiamo (si può staccare il suo cavo flat per risparmiare corrente), slot microSD, due USB-C. Non c'è uno schema ufficiale per questa revisione, quindi la mappa dei GPIO in [pinout.md](pinout.md) è da confermare al banco.

Il firmware è un unico file, `firmware/esp32/main/main.ino`. Fa quattro cose:

- misura il BME280 ogni minuto;
- salva ogni misura nella flash e, se c'è, sulla microSD, finché il Pi non l'ha scaricata;
- passa ogni misura al decider e, se risponde sì, accende il Pi;
- risponde ai comandi del Pi sulla UART.

Forecaster e decider non ci sono ancora: `deciderValuta()` (sezione 4 del firmware) risponde sempre no e il Pi si sveglia solo con il comando `w`. Tra due wake passano almeno 30 s.

In cima al file c'è l'interruttore `#define DIAGNOSTICA 0`. Con `1` lo stesso firmware ha in più i comandi per provare il cablaggio (sezione 2.3). Il codice di campo è identico nelle due versioni, quindi non ci sono due copie da tenere allineate. In campo va caricato con `0`.

La Camera Module 3 non si può collegare all'ESP32-S3: usa un'interfaccia MIPI CSI-2 e l'ESP32-S3 ha solo l'interfaccia parallela (DVP) della OV3660. La CM3 resta quindi sul Pi e serve solo a fare le foto: non sveglia niente. A decidere sono le misure del BME280.

### 2.2 Caricare il firmware (Arduino IDE)

1. Installare il supporto per le schede ESP32 (Board Manager: "esp32" di Espressif, versione 3.x) e la libreria "SparkFun BME280" dal Library Manager. LittleFS, SD_MMC e Preferences sono già nel pacchetto ESP32.
2. Aprire `firmware/esp32/main/main.ino`.
3. Impostare:
   - scheda "ESP32S3 Dev Module";
   - Flash Size "16MB (128Mb)";
   - Partition Scheme: qualsiasi, perché vale il file `partitions.csv` nella cartella dello sketch (3 MB per il programma, 12,9 MB per le misure);
   - PSRAM: non serve;
   - USB CDC On Boot "Disabled" (il monitor passa dal convertitore USB-seriale);
   - Upload Speed 921600 (se dà errori, 115200).
4. Collegare la USB-C del convertitore USB-seriale (di solito marcata "COM"), scegliere la porta e caricare. Se l'upload resta fermo su "Connecting...", tenere premuto BOOT, premere e rilasciare RST, poi rilasciare BOOT.
5. Aprire il Serial Monitor a 115200 baud.

Conviene caricare il firmware con il Pi spento o scollegato, finché non abbiamo verificato cosa fanno i pin durante il reset.

### 2.3 Comandi dal monitor

| Comando | Cosa fa |
|---|---|
| `w` | wake del Pi; non fa niente se il Pi è già acceso o se l'ultimo wake è di meno di 30 s fa |
| `r` | misura subito e la salva |
| `s` | stato: boot ID, Pi acceso/spento, BME280, flash e microSD, record da inviare, ora ricevuta dal Pi |
| `i` | scansione del bus I2C |
| `h` | aiuto |

In più, con `DIAGNOSTICA 1`:

| Comando | Cosa fa |
|---|---|
| `p` | livello delle linee SDA e SCL: dice se il modulo BME280 è collegato e alimentato |
| `a` | cerca dispositivi I2C su tutte le coppie dei GPIO liberi 14, 21, 47, 48 |
| `l` | segue ALIVE per 20 s e stampa ogni cambio |
| `u` | ponte UART: quello che arriva dal Pi va sul monitor e viceversa (`~` per uscire) |
| `z` | formatta la flash, ma solo se non si monta; le misure che conteneva sono perse e nasce un archivio nuovo |

Questi comandi bloccano il firmware per qualche secondo, ed è il motivo per cui non stanno nella versione di campo.

### 2.4 Il BME280 non viene trovato

La scansione I2C che non trova niente su nessun indirizzo, nemmeno scambiando SDA e SCL, vuol dire che il chip non risponde proprio. L'indirizzo (0x76 o 0x77) non c'entra: il firmware prova entrambi. Con `DIAGNOSTICA 1`:

1. `p` controlla le due linee. Con il pulldown interno attivo, una linea collegata a un modulo alimentato legge HIGH perché i pull-up del modulo sono più forti. Se una legge LOW il filo non arriva su quel GPIO, oppure il modulo non è alimentato;
2. con il multimetro: 3,3 V tra VCC e GND del modulo, continuità da GPIO47 a SDA e da GPIO21 a SCL. Controllare anche le saldature dell'header del modulo, che sui moduli economici spesso arrivano non saldati;
3. `a` prova tutte le coppie dei GPIO liberi. Se il sensore risponde su un'altra coppia, i fili sono su pin diversi da quelli che pensiamo (succede facilmente leggendo la serigrafia dell'header);
4. quando risponde, il messaggio all'avvio (o `s`) dice se è un BME280 (chip ID 0x60) o un BMP280 (0x58, senza umidità).

### 2.5 Memoria e decider

Ogni misura del BME280 viene prima salvata e poi passata a `deciderValuta()`. Se la risposta è sì l'ESP manda l'impulso WAKE. Il machine learning andrà dentro quella funzione, senza toccare il resto. Ogni richiesta di wake lascia un record con motivo, esito e misura che l'ha causata.

La flash interna basta da sola per alcuni mesi di misure. La microSD è facoltativa: formattata FAT32, fa da seconda copia e da estensione quando la flash si riempie. Il firmware non formatta mai la SD. I dettagli sono in [protocollo-uart.md](protocollo-uart.md#la-memoria-dellesp).

### 2.6 Collegamento con il Pi

I fili sono in [pinout.md](pinout.md), il protocollo in [protocollo-uart.md](protocollo-uart.md). In breve: l'ESP apre la UART quando ALIVE sale, il Pi chiede i record con `GET` e li conferma con `ACK` dopo averli salvati. I record confermati si cancellano da flash e microSD, gli altri restano.

---

## 3. Circuito di risveglio (WAKE → J2)

```text
ESP GPIO42 ─────────────────────► J2 segnale
ESP GND    ─────────────────────► J2 massa (massa comune)

Pi GPIO17 ──[1 kΩ]──┬──► ESP GPIO1 (ALIVE)
                  [10 kΩ]
                    │
GND comune ─────────┴─── (masse di Pi ed ESP collegate)
```

A riposo GPIO42 è un ingresso (alta impedenza) e non disturba il pad. Per l'impulso il firmware lo porta a massa per 200 ms come uscita open-drain: è come premere il pulsante. Il pin non viene mai portato alto, così l'ESP non spinge tensione nel Pi.

Da verificare prima di collegarlo al Pi:

- quale dei due pad J2 è la massa (con il multimetro, a Pi spento);
- che GPIO42 non vada a livello basso durante il reset dell'ESP, altrimenti ogni reset dell'ESP accende (o spegne) il Pi (prova 5);
- che non ci sia back-powering tra le schede quando una delle due è spenta: ALIVE e la linea Pi TXD → ESP GPIO41 possono alimentare l'ESP spento attraverso i diodi di protezione, e la TX dell'ESP può alimentare il Pi in halt. Per questo ci sono le resistenze da 1 kΩ in serie e il firmware tiene la TX come ingresso finché ALIVE è basso. Si misura con la prova 8 della sezione 4.

Lo schema KiCad in [`hardware/pi5->esp32/`](../hardware/pi5-%3Eesp32/) non corrisponde ancora a [pinout.md](pinout.md): ha la 10 kΩ su GPIO42 invece che su ALIVE e mancano le resistenze da 1 kΩ in serie. Per cablare vale pinout.md (è nella lista "Da fare" del README).

---

## 4. Prove al banco

Andare in ordine e passare alla prova dopo solo se il risultato è quello atteso. Scollegare l'alimentazione prima di cambiare i collegamenti. Per ogni prova annotare data, pin, alimentazione, misura e risultato (vedi `more.md`, diario delle prove). Finché queste prove non sono fatte, firmware e software del Pi sono stati provati solo in compilazione e su PC.

### A. Schede separate

1. Pi da solo. Avviarlo, controllare EEPROM (`rpi-eeprom-config`), `config.txt` e i comandi di 1.2. Fare `sudo halt` e verificare che il pulsante lo riaccenda. Con `timedatectl` controllare che l'ora sia giusta anche dopo aver tolto la rete e riavviato: se non lo è, manca la batteria dell'RTC (1.3).
2. ALIVE sul Pi. Misurare GPIO17 (pin 11) rispetto a GND con il Pi acceso, durante lo spegnimento e in halt. Ci aspettiamo 3,3 V da acceso e 0 V in halt.
3. BME280. Caricare il firmware con `DIAGNOSTICA 1`, aprire il monitor e seguire la sezione 2.4 (`p`, `i`, `a`) finché all'avvio non compare "BME280 trovato". Controllare il chip ID: se è 0x58 il modulo è un BMP280 e l'umidità non ci sarà, quindi va comprato un BME280 vero.
4. Memoria. All'avvio deve comparire "Memoria: flash ok". Se dice "NON DISPONIBILE" controllare Flash Size 16MB e `partitions.csv`. Fare qualche misura con `r`, premere RST e controllare con `s` che i record da inviare siano ancora lì. Poi inserire una microSD FAT32 e riavviare: deve dire "microSD ok" (se no, controllare i pin 38, 39, 40 in [pinout.md](pinout.md#3-esp32-s3-cam)). Ripetere togliendo l'alimentazione invece di premere RST.
5. WAKE al reset. Con l'oscilloscopio su GPIO42 e una resistenza da 10 kΩ tra GPIO42 e 3V3 dell'ESP (solo per la prova, al posto del pad J2), premere RST dell'ESP e togliere e ridare alimentazione: il pin deve restare alto, senza impulsi verso il basso. Se un impulso c'è, ogni reset dell'ESP accenderebbe il Pi (o lo spegnerebbe se acceso). Non mettere mai una resistenza tra GPIO42 e GND: terrebbe J2 premuto.
6. WAKE senza Pi. Con la stessa resistenza verso 3V3, mandare l'impulso (`w`) e controllare che GPIO42 scenda a 0 V per circa 200 ms e poi torni alto. Con il multimetro, a Pi spento, trovare quale pad J2 è la massa e misurare la tensione del pad di segnale a Pi in halt: deve essere al massimo 3,3 V.

### B. Schede collegate

7. Collegare GPIO42 → pad J2 di segnale, ALIVE (con 1 kΩ e 10 kΩ) e massa comune. ESP alimentata per conto suo.
8. Back-powering. Con il Pi acceso e l'ESP senza alimentazione, misurare il 3V3 dell'ESP: deve restare vicino a 0 V. Se sale sopra qualche centinaio di mV la corrente passa da ALIVE, da GPIO41 o da GPIO42 (il pad J2 ha la sua tensione di riposo) attraverso i diodi di protezione: aumentare le resistenze in serie su ALIVE e UART (per esempio 4,7 kΩ), staccare per prova il filo di WAKE per capire se è lui, e rimisurare. Poi il contrario: Pi in halt ed ESP accesa, sul pin 10 (RXD) del Pi non deve arrivare tensione.
9. Con il Pi acceso, comando `l`: ALIVE deve essere HIGH. Comando `w`: deve rifiutarsi di mandare l'impulso.
10. Con il file `maintenance` presente, `sudo halt`, poi `w`: un solo impulso, il Pi si avvia, ALIVE sale. Il Pi deve restare acceso (il servizio è saltato).
11. UART. Collegare le due linee con le resistenze da 1 kΩ. Con il comando `u` e `picocom -b 115200 /dev/ttyAMA0` sul Pi, quello che si scrive da una parte deve comparire dall'altra.
12. Sul Pi: `.venv/bin/python -m smartcam.esp_link` deve scaricare le misure in un nuovo file di `data/bme280/` e i wake in `data/wakes.csv`; lanciato una seconda volta deve ricevere solo quelli nuovi.
13. Ciclo completo. `bash raspberry_pi/capture_rpi.sh --oneshot`: una foto, il suo CSV, una riga in `sensors.csv`, un file in `bme280/` con le misure nuove, il cui nome è nella colonna `bme_file` del CSV della foto.
14. Solo a questo punto: caricare il firmware con `DIAGNOSTICA 0`, abilitare il servizio (1.5), togliere `maintenance` e mettere il Pi in halt. Il comando `w` deve accendere il Pi, che fa il ciclo e torna in halt da solo; ALIVE deve tornare basso, e nel CSV della foto `wake_reason` deve essere `manuale`.

### C. Sensori del Pi

Da fare quando avremo i modelli definitivi.

15. Sensore acqua. Bagnare il contatto e lanciare `.venv/bin/python -m smartcam.sensors`: `water_present` deve essere 1, e 0 con il contatto asciutto.
16. Umidità del suolo, calibrazione. Con la sonda all'aria lanciare `.venv/bin/python -m smartcam.sensors --calibra-suolo` e scrivere la media in `volt_dry` (`SENSORS` in `sensors.py`). Ripetere con la sonda in un bicchiere d'acqua fino alla linea indicata sulla scheda e scrivere la media in `volt_wet`. Da quel momento `soil_moisture_percent` viene calcolata.
17. Metano. Prima di collegarlo all'MCP3008, misurare con il multimetro l'uscita del partitore (10 kΩ + 18 kΩ, vedi [pinout.md](pinout.md)) con il modulo alimentato: non deve superare 3,3 V. Poi controllare che `methane_voltage` nel CSV corrisponda alla tensione misurata direttamente su AO.

### D. In campo

18. Memoria. Lasciare il Pi in halt per qualche giorno, poi svegliarlo e controllare che non ci siano buchi nei `seq` (unendo `bme280/` e `wakes.csv`) e quanto dura lo scambio. Ripetere con e senza microSD.
19. Consumi. Misurare la corrente dell'ESP (con e senza microSD, con e senza flat della OV3660) e quella del Pi nelle varie fasi (halt, avvio, scatto, spegnimento), come chiede il piano per lo studio energetico.
