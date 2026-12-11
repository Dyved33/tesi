# Impostazioni e problemi risolti

In questo file ci sono le impostazioni da usare per caricare il firmware e per il Pi, e una breve descrizione dei problemi risolti con la loro soluzione. Le configurazioni complete sono in [setup-risveglio.md](docs/setup-risveglio.md).

## 1. Impostazioni di Arduino IDE

Scheda: ESP32-S3-CAM generica con modulo **ESP32-S3-N16R8**, cioè 16 MB di flash quad SPI e 8 MB di PSRAM octal (OPI).

Pacchetti da installare:
- Board Manager: "esp32" di Espressif, versione 3.x;
- Library Manager: "SparkFun BME280". LittleFS, SD_MMC e Preferences sono già inclusi nel pacchetto ESP32.

Menu *Strumenti*:

| Voce | Valore | Perché |
|---|---|---|
| Board | ESP32S3 Dev Module | scheda generica per i moduli ESP32-S3 |
| USB CDC On Boot | Disabled | il monitor passa dalla USB-C del convertitore USB-seriale ("COM") |
| CPU Frequency | 240MHz (WiFi) | valore predefinito |
| Core Debug Level | None | |
| USB DFU On Boot | Disabled | |
| Erase All Flash Before Sketch Upload | **Disabled** | con Enabled ogni caricamento cancella le misure salvate in LittleFS |
| Events Run On / Arduino Runs On | Core 1 | valori predefiniti |
| Flash Mode | QIO 80MHz | la flash dell'N16R8 è quad SPI. Le voci "OPI" valgono solo per i moduli con flash octal (es. N32R8V) |
| Flash Size | 16MB (128Mb) | serve per usare `partitions.csv` |
| Partition Scheme | qualsiasi | vale il file `partitions.csv` nella cartella dello sketch (3 MB al programma, 12,9 MB alle misure) |
| PSRAM | Disabled | il firmware non la usa. Se un giorno servisse, scegliere "OPI PSRAM": "QSPI PSRAM" non è adatta all'N16R8 |
| Upload Mode | UART0 / Hardware CDC | |
| Upload Speed | 921600 (115200 se dà errori) | |
| USB Mode | Hardware CDC and JTAG | |

Dopo il caricamento: Serial Monitor a 115200 baud. All'avvio deve comparire "Memoria: flash ok". Se compare "NON DISPONIBILE", controllare Flash Size e `partitions.csv`.

Se il caricamento resta fermo su "Connecting...", tenere premuto BOOT, premere e rilasciare RST, poi rilasciare BOOT.

Il firmware di campo va caricato con `#define DIAGNOSTICA 0`.

## 2. Struttura delle cartelle sul Raspberry Pi

Il repository viene clonato in `/home/rpi5-03/progetto`. È il percorso che usano `insect-capture.service` (`WorkingDirectory`, `PROJECT_DIR`, `EnvironmentFile`, `ExecStart`): se cambia la cartella, vanno aggiornati anche quei percorsi.

```
/home/rpi5-03/progetto/
├── .env.systemd              # copiato da raspberry_pi/systemd/.env.systemd.example (non va in git)
└── raspberry_pi/
    ├── .venv/                # virtualenv con --system-site-packages (gpiozero, lgpio)
    ├── capture_rpi.sh        # avvio dello scatto, a mano o da systemd
    ├── requirements.txt
    ├── smartcam/             # package Python
    ├── systemd/
    │   └── insect-capture.service   # da copiare in /etc/systemd/system/
    └── data/                 # dati raccolti (non va in git); cambia con SMARTCAM_DATA_DIR
        ├── images/           # foto JPG con accanto il CSV dei metadati
        ├── bme280/           # misure arrivate dall'ESP, un CSV per scambio
        ├── wakes.csv         # richieste di wake dell'ESP
        └── sensors.csv       # letture dei sensori del Pi
```

File di sistema coinvolti:
- `/boot/firmware/config.txt`: `gpio=17=op,dh`, `dtparam=uart0=on`, `dtoverlay=uart2-pi5`, `dtparam=spi=on`;
- `/boot/firmware/maintenance`: se esiste, il servizio viene saltato e il Pi resta acceso;
- `/var/log/journal/`: rende il journal persistente, così con `journalctl -b -1 -u insect-capture.service` si leggono i log del ciclo precedente.

## 3. Problemi risolti

### 3.1 Il Pi si spegneva circa 4 s dopo il wake

**Sintomo.** Dopo il comando `w` il LED del Pi diventava verde e tornava rosso dopo circa 4 s. Il Pi si spegneva anche con il file `maintenance` presente, quindi non era il servizio a spegnerlo.

**Causa.** A riposo il firmware teneva GPIO42, collegato al pad J2, a massa in open-drain. L'impulso rilasciava il pad per 200 ms e il ritorno a massa accendeva il Pi. Così però, per il Pi 5, il pulsante di accensione risultava premuto per tutto il tempo dopo l'avvio, e il Pi 5 si spegne quando il pulsante resta premuto.

**Soluzione** (`firmware/esp32/main/main.ino`, `impulsoWake()`). La logica è stata invertita, come se si premesse davvero il pulsante:
- a riposo GPIO42 è un ingresso ad alta impedenza, quindi il pulsante è rilasciato;
- durante l'impulso GPIO42 diventa un'uscita open-drain bassa per 200 ms, quindi J2 va a massa come quando si preme il pulsante.

Il pin non viene mai portato a 3,3 V, quindi l'ESP non spinge tensione nel Pi.

### 3.2 Il primo `HELLO` del Pi riceveva `ERR`

**Sintomo.** All'avvio il sync con l'ESP falliva al primo scambio: l'ESP rispondeva `ERR` invece di `INFO`.

**Causa.** L'ESP apre la UART appena ALIVE sale, quando il TX del Pi non è ancora configurato. I byte spuri prodotti durante il boot del Pi restano nel buffer dell'ESP, quindi il primo comando arrivava come `<spazzatura>HELLO` e non veniva riconosciuto.

**Soluzione** (`raspberry_pi/smartcam/esp_link.py`, `sync()`):
1. il Pi manda prima un `\n` vuoto, che chiude la riga sporca nel buffer dell'ESP;
2. aspetta 0,3 s e svuota il proprio buffer di ricezione, così butta la risposta a quella riga;
3. manda `HELLO` e, se non arriva `INFO`, riprova fino a 3 volte (`HELLO_ATTEMPTS`), svuotando ogni volta il buffer.
