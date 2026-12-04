# Collegamento del BME280 all'ESP32-S3-CAM

Per temperatura, umidità e pressione usiamo il modulo GY-BME280, collegato via I2C solo all'ESP32. La mappa completa dei pin è in [`docs/pinout.md`](../../../docs/pinout.md); qui riportiamo solo la parte del sensore. I pin sono definiti in `firmware/esp32/main/main.ino`, sezione 1 (`PIN_I2C_SDA`, `PIN_I2C_SCL`).

| GY-BME280 | ESP32-S3-CAM | Funzione |
|---|---|---|
| VCC | 3V3 | Alimentazione a 3,3 V |
| GND | GND | Massa |
| SDA | GPIO47 | Dati I2C |
| SCL | GPIO21 | Clock I2C (non più GPIO48, che su queste schede pilota il LED RGB) |
| CSB | 3V3 | Seleziona la modalità I2C |
| SDO | GND | Indirizzo `0x76` (a 3V3 diventa `0x77`; il firmware prova entrambi) |

Il modulo ha già i pull-up da 10 kΩ su SDA e SCL. Nello schema c'è il simbolo del chip BME280: sul modulo i pin VDD e VDDIO sono collegati insieme al VCC, e così sono anche nello schema.

L'immagine qui sotto va riesportata da KiCad: mostra ancora la versione precedente alle correzioni del 04/12/2026 (SCL su GPIO47, SDA su GPIO48, VDDIO scollegato).

<div style="display: flex; justify-content: center;">
  <img src="output.png">
</div>

---
**Nota:** nella cartella c'è anche il [datasheet del modulo](GY-BME280%20Breakout%20Board%203in1%20sensor%20for%20temperature%20humidity%20and%20air%20pressure-GY-BME280.pdf).
