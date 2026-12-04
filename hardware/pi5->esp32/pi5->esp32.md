# Collegamento Esp32 a Raspberry Pi 5
In questo documento viene spiegato come collegare la scheda ESP32-S3 WROOM al Raspberry Pi 5.

## Corrispondenza pin Raspberry Pi 5 - ESP32

| Pi 5 | ESP32 | Funzione |
|---|---|---|
| GND | GND | Per il circuito è necessario collegare i gnd delle due schede |
| J2 | GPIO 42 | `PIN_WAKE`. Risveglio del pi5 tramite cortocircuito sui connettori J2 |
| GPIO 17 | GPIO 1  | `PIN_ALIVE`. Indica se il pi5 è attivo |
| GPIO 15 | GPIO 2  | GPIO 2 dell' ESP32: `PIN_UART_TX`. GPIO 15 del pi5: `RXD` |
| GPIO 14 | GPIO 41 | GPIO 41 dell' ESP32: `PIN_UART_RX`. GPIO 14 del pi5: `TXD` |

**Nota:** Il pad `J2` è formato da 2 pin uno di forma quadrata e uno di forma circolare. Il pin quadrato corrisponde al + del cortocircuito, quindi va collegato al `GPIO 1` del `esp32`.

<div style="display: flex; justify-content: center;">
  <img src="circuito.png">
</div>

## Pinout Schede
<div style="justify: flex; justify-content: center;">
<img src="pi5.png">
<img src="esp32.png">
</div>