# Dati raccolti sul Pi

Tutto quello che il Pi raccoglie finisce in file CSV sotto `raspberry_pi/data/` (o nella cartella indicata da `SMARTCAM_DATA_DIR`). Il piano parla di un database: abbiamo scelto il CSV (scelta da confermare con il relatore) perché:

- ogni foto si porta dietro i suoi metadati in un file accanto, quindi copiare una cartella sul server basta a non perdere niente;
- si apre con pandas, R o LibreOffice senza esportare;
- se un file si rovina si perde quel file, non tutto l'archivio.

Il codice che scrive i file è `raspberry_pi/smartcam/storage.py`. Le intestazioni sono fisse e sono definite nei moduli (`BME280_HEADER` e `WAKES_HEADER` in `esp_link.py`, `SENSORS_HEADER` in `sensors.py`, `SIDECAR_HEADER` in `capture_client.py`). Se cambiamo le colonne e il file esiste già con l'intestazione vecchia, il programma lo rinomina in `<nome>.<data>.csv` e ne inizia uno nuovo.

## Struttura della cartella

```text
data/
├── bme280/
│   ├── 20261127T164956_102Z.csv            misure arrivate in uno scambio (app selettiva)
│   └── 20261128.csv                        misure di un giorno (app continuativa)
├── wakes.csv                               tutte le richieste di wake registrate dall'ESP
├── sensors.csv                             tutte le letture dei sensori del Pi
└── images/
    ├── 20261127T164953_811Z_cam0.jpg       foto
    └── 20261127T164953_811Z_cam0.csv       metadati di quella foto (una riga)
```

Il nome della foto è l'ora dello scatto in UTC con i millisecondi, più l'indice della camera. Due scatti nello stesso secondo non si sovrascrivono. Se lo scatto fallisce il CSV viene scritto lo stesso, senza il JPG accanto: `image_file` è vuoto e il motivo è in `errors`.

Convenzioni comuni a tutti i file:

- date e ore in ISO-8601 UTC con i millisecondi (`2026-11-27T16:49:53.811+00:00`);
- un valore mancante è un campo vuoto;
- i booleani sono `1` / `0`;
- separatore virgola, punto decimale, codifica UTF-8;
- tutti gli orari vengono dall'orologio del Pi, anche quelli con `time_source` = `esp_clock`: l'ESP conta il tempo a partire dall'ora che il Pi gli ha mandato. Le colonne `pi_clock_synced` (in `bme280/`, `wakes.csv` e nel CSV della foto) e `sensors_clock_synced` (in `sensors.csv`) valgono 1 se l'orologio era sincronizzato con NTP, 0 se non lo era (l'ora viene dall'RTC e potrebbe essere sbagliata se manca la batteria), vuote se non si è potuto controllare.

## `bme280/`

I file con le misure raccolte dall'ESP. Nell'app selettiva ogni risveglio crea un file con tutte le misure non ancora inviate; in quella continuativa, dove lo scambio è al minuto, si accoda a un file al giorno (UTC del Pi). Se una misura è arrivata corrotta e poi ritrasmessa può comparire più in basso di quelle successive, quindi per l'ordine va usato `seq`.

| Colonna | Significato |
|---|---|
| `esp_store_id` | archivio dell'ESP; cambia solo se la memoria viene ricreata |
| `seq` | numero progressivo, continua anche dopo un riavvio dell'ESP. La coppia (`esp_store_id`, `seq`) è unica |
| `esp_boot_id` | numero casuale scelto dall'ESP a ogni avvio |
| `measured_at_utc` | ora della misura; vuota se non si può sapere |
| `time_source` | da dove viene l'ora: `age`, `esp_clock` o `unknown` ([protocollo-uart.md](protocollo-uart.md#come-si-calcola-lora)) |
| `received_at_utc` | ora in cui il Pi ha ricevuto la riga |
| `age_ms` | quanti ms erano passati dalla misura all'invio; vuota per le misure di un avvio precedente dell'ESP |
| `pi_clock_synced` | orologio del Pi sincronizzato con NTP (vedi le convenzioni sopra) |
| `status` | `ok`, `sensore_assente`, `timeout`, `fuori_scala`, `senza_umidita` (BMP280) |
| `temperature_c` | °C |
| `humidity_pct` | umidità relativa, % |
| `pressure_hpa` | hPa |

Misure e wake condividono il contatore `seq`, quindi i buchi nella sequenza vanno cercati unendo `bme280/` e `wakes.csv`. Un buco vuol dire record persi o rimasti su una microSD tolta ([come recuperarli](protocollo-uart.md#recuperare-le-misure-da-una-microsd)); un cambio di `esp_boot_id` vuol dire che l'ESP si è riavviato.

## `wakes.csv`

Una riga per ogni richiesta di accendere il Pi, anche quelle che non hanno mandato l'impulso. Serve allo studio energetico: confrontando richieste, accensioni e foto si vede quante accensioni sono state utili. Finché il decider è un segnaposto contiene solo i wake manuali.

| Colonna | Significato |
|---|---|
| da `esp_store_id` a `pi_clock_synced` | come in `bme280/`; l'ora è quella della richiesta |
| `reason` | `decider` o `manuale` (comando `w`) |
| `result` | `riuscito`, `fallito` (ALIVE non è salito), `pi_acceso` o `ravvicinato` (impulso non mandato) |
| `cause_seq` | `seq` della misura che ha causato la richiesta; vuoto se manuale |

## `sensors.csv`

Una riga per lettura dei sensori collegati al Pi (un "burst": i sensori vengono letti uno dopo l'altro).

| Colonna | Significato |
|---|---|
| `sensors_clock_synced` | orologio del Pi sincronizzato con NTP |
| `sensors_started_at_utc`, `sensors_finished_at_utc` | inizio e fine del burst |
| `gps_measured_at_utc` | ora in cui è arrivato il fix GPS; vuota se non c'era fix |
| `gps_latitude`, `gps_longitude` | gradi decimali, negativi a Sud e Ovest |
| `gps_altitude_m` | quota sul livello del mare |
| `gps_satellites` | satelliti usati |
| `gps_fix_quality` | campo GGA: 1 = GPS, 2 = DGPS, 4/5 = RTK |
| `gps_hdop` | diluizione orizzontale della precisione (più basso è meglio) |
| `water_present` | 1 se il sensore dell'acqua è bagnato |
| `soil_moisture_voltage` | tensione della sonda, V |
| `soil_moisture_percent` | percentuale calcolata con i due punti di calibrazione; vuota finché non li misuriamo (`python -m smartcam.sensors --calibra-suolo`) |
| `soil_wet` | solo con l'uscita digitale del modulo |
| `methane_voltage` | tensione di uscita del sensore MQ, V, già corretta per il partitore (i ppm richiedono la calibrazione) |
| `methane_alarm` | solo con l'uscita digitale del modulo |
| `sensors_ok` | sensori letti davvero |
| `sensors_dummy` | sensori disattivati in configurazione (`"dummy": True`) |
| `sensors_failed` | sensori andati in errore |
| `sensors_errors` | messaggio di errore di ognuno |

Un GPS senza fix sta in `sensors_ok` con le colonne vuote: il modulo ha risposto, è il cielo che non c'era.

## CSV accanto alla foto

Una sola riga, con intestazione. Contiene tutto quello che serve a usare la foto senza guardare gli altri file.

| Gruppo | Colonne | Note |
|---|---|---|
| foto | `image_file` (vuoto se lo scatto è fallito), `captured_at_utc`, `pi_clock_synced`, `mode`, `pi_boot_id`, `camera_index`, `size_bytes`, `sha256` | `mode` è `selective` o `continuous`; `pi_boot_id` raggruppa i dati dello stesso avvio del Pi; `sha256` serve a controllare la copia sul server |
| scatto | `width`, `height`, `quality`, `zoom`, `roi`, `timeout_ms`, `af_mode`, `af_range`, `af_speed`, `af_window`, `af_on_capture`, `shutter_us`, `denoise`, `sharpness`, `contrast` | valori effettivamente passati a `rpicam-still` |
| BME280 | `bme_esp_store_id`, `bme_seq`, `bme_measured_at_utc`, `bme_time_source`, `bme_received_at_utc`, `bme_status`, `bme_temperature_c`, `bme_humidity_pct`, `bme_pressure_hpa` | l'ultima misura dello scambio; se lo scambio non ne ha portate, l'ultima salvata sul Pi |
| file delle misure | `bme_file` | nome del file in `bme280/` con tutte le misure dello scambio; vuoto se non ne sono arrivate di nuove |
| wake | `wake_seq`, `wake_measured_at_utc`, `wake_reason`, `wake_cause_seq`, `wake_temperature_c`, `wake_humidity_pct`, `wake_pressure_hpa` | solo app selettiva: il wake che ha acceso il Pi e i valori della misura che l'ha causato (vuoti se il wake è manuale). Tutte vuote se il Pi è stato acceso in altro modo |
| ESP | `esp_sync_at_utc`, `esp_received`, `esp_remaining`, `esp_lost`, `esp_error` | esito dell'ultimo scambio; `esp_remaining` è 1 se l'ESP ha altri record da mandare |
| sensori del Pi | tutte le colonne di `sensors.csv` | l'ultima lettura dei sensori: nell'app selettiva è quella fatta subito dopo la foto, in quella continuativa la più recente |
| errori | `errors` | perché lo scatto è fallito (camera non trovata, errore o timeout di `rpicam-still`); vuoto se la foto c'è |

Le misure associate alla foto hanno sempre il loro orario, quindi si può controllare quanto sono "vecchie" rispetto a `captured_at_utc` e scartarle se serve.

## Cosa manca

- I risultati dell'analisi delle immagini (modello, versione, conteggi o aree) andranno in un altro CSV accanto alla foto quando avremo i modelli.
- Il trasferimento verso il server non c'è ancora. Il piano chiede di non cancellare gli originali prima che la copia sia verificata: lo `sha256` nel CSV della foto serve a questo.
- Per leggere tutti i CSV delle foto in un'unica tabella:

```python
import glob
import pandas as pd

foto = pd.concat(pd.read_csv(f) for f in sorted(glob.glob("data/images/*.csv")))
```
