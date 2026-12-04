# Collegamento del BME280 all'ESP32-S3-CAM

Per temperatura, umidità e pressione usiamo il modulo GY-BME280, collegato via I2C solo all'ESP32. La mappa completa dei pin è in [`docs/pinout.md`](../../../docs/pinout.md); qui riportiamo solo la parte del sensore.

## Pin del modulo e assegnazione firmware attuale

- **VCC**: 3,3 V.
- **GND**: massa comune.
- **SDA**: GPIO47 secondo l'assegnazione attuale in `firmware/esp32/main/main.ino`.
- **SCL**: GPIO21 secondo l'assegnazione attuale in `firmware/esp32/main/main.ino`.
- **CSB**: collegare a 3,3 V per forzare I2C.
- **SDO**: collegare a GND per indirizzo I2C `0x76`; a 3,3 V seleziona `0x77`.

| GY-BME280 | ESP32-S3-CAM | Funzione |
|---|---:|---|
| VCC | 3V3 | Alimentazione |
| GND | GND | Massa |
| SDA | GPIO47 | Dati I2C |
| SCL | GPIO21 | Clock I2C |
| CSB | 3V3 | Seleziona modalità I2C |
| SDO | GND | Indirizzo `0x76` |

<div style="display: flex; justify-content: center;">
  <img src="output.png">
</div>

---
**Nota:** Nella cartella c'è anche il [datasheet del modulo](GY-BME280%20Breakout%20Board%203in1%20sensor%20for%20temperature%20humidity%20and%20air%20pressure-GY-BME280.pdf).
