# Collegamento ESP32 – Raspberry Pi 5

Questo schema collega la ESP32-S3-CAM (N16R8) al Raspberry Pi 5. È la stessa cosa descritta in [`docs/pinout.md`](../../docs/pinout.md), che resta il riferimento: se cambia un pin va aggiornato prima lì, poi qui e nello schema.

## Collegamenti

| Segnale | ESP32 | Componenti in mezzo | Raspberry Pi 5 |
|---|---|---|---|
| WAKE (`PIN_WAKE`) | GPIO42 | nessuno, collegamento diretto | pad J2 di segnale |
| ALIVE (`PIN_ALIVE`) | GPIO1 | R3 1 kΩ in serie; R2 10 kΩ verso GND lato ESP | GPIO17 (pin 11) |
| UART ESP → Pi (`PIN_UART_TX`) | GPIO2 | R4 1 kΩ in serie | GPIO15 RXD (pin 10) |
| UART Pi → ESP (`PIN_UART_RX`) | GPIO41 | R5 1 kΩ in serie | GPIO14 TXD (pin 8) |
| Massa | GND | | GND (es. pin 6) e pad J2 di massa |

Nello schema i numeri dei pin del Pi sono quelli fisici dell'header. L'ESP ha il suo alimentatore USB e non va alimentata dal Pi, perché deve restare accesa quando il Pi è in halt.

Note:

- su GPIO42 non va messa nessuna resistenza verso GND: terrebbe J2 sempre premuto ([pinout.md §4](../../docs/pinout.md#4-wake-sui-pad-j2));
- le resistenze da 1 kΩ limitano il back-powering quando una delle due schede è spenta (prova 8 in [setup-risveglio.md](../../docs/setup-risveglio.md#b-schede-collegate));
- quale dei due pad J2 sia la massa va misurato con il multimetro a Pi spento, prima di collegare GPIO42 al pad di segnale.

L'immagine qui sotto va riesportata da KiCad: mostra ancora la versione precedente alle correzioni del 04/12/2026 (10 kΩ su WAKE e nessuna resistenza da 1 kΩ).

<div style="display: flex; justify-content: center;">
  <img src="circuito.png">
</div>

## Pinout delle schede

`esp32.png` è il pinout della Freenove ESP32-S3 WROOM, la scheda più simile alla nostra: le posizioni sull'header vanno comunque controllate sulla serigrafia.

<div style="display: flex; justify-content: center;">
<img src="pi5.png">
<img src="esp32.png">
</div>
