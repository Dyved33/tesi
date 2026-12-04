# Collegamento ESP32 a Raspberry Pi 5
In questo documento viene spiegato come collegare la scheda ESP32-S3 WROOM al Raspberry Pi 5.

## Corrispondenza pin Raspberry Pi 5 - ESP32

| Pi 5 | ESP32 | Funzione |
|---|---|---|
| GND | GND | Collegare le masse delle due schede |
| J2 | GPIO 42 | `PIN_WAKE`: impulso open-drain verso massa per avviare il Pi 5 |
| GPIO 17 | GPIO 1 | `PIN_ALIVE`: indica se il Pi 5 è acceso |
| GPIO 15 | GPIO 2 | `PIN_UART_TX`: TX dell'ESP32 verso RXD del Pi 5 |
| GPIO 14 | GPIO 41 | `PIN_UART_RX`: RX dell'ESP32 da TXD del Pi 5 |

**Nota:** J2 è formato da due pad, uno quadrato e uno circolare. Il pad quadrato identifica il pin 1, non un positivo: a Pi disalimentato, individua con un multimetro quale pad è `GND` e quale è `RUN/segnale`. Collega il pad `RUN/segnale` a GPIO42 e il pad `GND` alla massa dell'ESP32. GPIO42 chiude il contatto verso massa con un impulso open-drain.

<div style="display: flex; justify-content: center;">
  <img src="circuito.png">
</div>

## Pinout Schede
<div style="justify: flex; justify-content: center;">
<img src="pi5.png">
<img src="esp32.png">
</div>