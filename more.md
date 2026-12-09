# Altro che si può fare per la tesi

## Documentazione del codice

- Sphinx. Le docstring sono già in stile Google, quindi bastano le estensioni `sphinx.ext.autodoc` e `sphinx.ext.napoleon`. In `conf.py` bisogna aggiungere `raspberry_pi/` a `sys.path` e impostare `autodoc_mock_imports = ["gpiozero", "serial", "pynmea2"]`: così la documentazione si genera anche su PC, senza le librerie hardware.
- Doxygen. In `firmware/esp32/main/main.ino` i commenti delle funzioni vanno arricchiti con `@brief`, `@param` e `@return`.
- Breathe. Fa entrare la documentazione Doxygen del firmware nello stesso sito Sphinx, così c'è un'unica documentazione per tutto il progetto.

## Test e integrazione continua

- Test con pytest. Si possono testare su PC le parti che non dipendono dall'hardware: `parse_gga`, `build_center_roi`, `resolve_af_settings`, `in_daily_window`, `storage.append_rows` e `esp_link.sync()`. Per quest'ultimo basta un finto ESP su una pseudo-seriale (`pty.openpty()`), come abbiamo fatto a mano nella revisione del 27/11.
- GitHub Actions. Un workflow che a ogni push lancia i test e compila il firmware con `arduino-cli` in tutte e due le versioni (`DIAGNOSTICA` 0 e 1) e fa girare la simulazione su PC del firmware contro `esp_link` (fatta a mano nella revisione del 30/11), così ci accorgiamo subito se un commit rompe la compilazione (è già successo: a novembre due `.ino` nella stessa cartella impedivano di compilare).

## Licenza

Manca un file `LICENSE`. Il codice usa o adatta parti con licenza MIT (pynmea2, SparkFun BME280) e BSD (gpiozero). Chiedono tutte di mantenere l'avviso di copyright.

## Diario delle prove al banco

Un file (es. `docs/diario-prove.md`) in cui annotare ogni prova: data, configurazione hardware, pin, alimentazione, misure, foto e risultato. Sarà la base del capitolo sperimentale della tesi.

## Versioni del codice

Usare i tag git per segnare le tappe principali (es. `v0.1-banco`, `v0.2-box`, `v1.0-campo`). Così nella tesi si può citare la versione esatta del codice usata per ogni esperimento.

## Uniformità della lingua

Commenti, documenti e messaggi di log sono in italiano; i nomi delle funzioni sono in italiano nel firmware e in inglese nel codice Python, e le colonne dei CSV sono in inglese. Conviene decidere una regola e scriverla in `docs/guida-codice.md`.

## ALIVE e `gpio=17=op,dh` sul Pi 5 (da verificare)

Alla prima prova completa il Pi si accendeva dal wake, faceva il ciclo e tornava in halt, ma sul monitor seriale dell'ESP compariva solo "Wake fallito: ALIVE ancora basso" e non "ALIVE alto: Pi acceso, UART aperta". Senza ALIVE l'ESP non apre la UART, quindi il Pi non riceve risposta a `HELLO` (si arrende dopo circa 4 s), il ciclo finisce subito e le misure del BME280 non vengono scaricate.

Cosa abbiamo cambiato: `WAKE_ATTESA_ALIVE_MS` è passato da 15 s a 60 s. Il Pi 5 potrebbe alzare GPIO17 più tardi del previsto, e 15 s erano pochi. Il timeout però decide solo l'esito scritto nel record `W` (riuscito o fallito). Lo scambio dei dati dipende solo dal livello di ALIVE, che l'ESP controlla a ogni giro di `loop()`. Se ALIVE salisse anche dopo il timeout, la UART si aprirebbe comunque e i dati passerebbero.

Il dubbio aperto è se `gpio=17=op,dh` in `config.txt` venga davvero applicato sul Pi 5, e quando. Sul Pi 5 i GPIO sono sull'RP1 e non è detto che il firmware li imposti come sui modelli precedenti. Prove da fare:

1. Con il file `maintenance` presente e il Pi acceso: `pinctrl get 17` deve dire `op dh`.
2. Firmware con `DIAGNOSTICA 1`: mandare `w` e subito dopo `l`, che segue ALIVE per 20 s e stampa ogni cambio con il tempo. Così si vede se e dopo quanti millisecondi ALIVE sale. Se servono più di 20 s, ripetere `l`.
3. Sul Pi, dopo un ciclo: `journalctl -u insect-capture -b -1` per vedere se il sync con l'ESP è fallito (`nessuna risposta INFO`).

Se GPIO17 non si alza da `config.txt`, l'alternativa è alzarlo da Linux il prima possibile, con una piccola unità systemd che esegue `pinctrl set 17 op dh` all'inizio del boot. In questo caso ALIVE salirebbe qualche secondo più tardi, e va considerato anche che durante lo spegnimento il pin resta alto fino a quando si spegne il 3,3 V (`POWER_OFF_ON_HALT=1`), come già previsto.

Da verificare (09/12): dopo `w` il LED del Pi diventa verde e torna rosso dopo circa 4 s, un tempo che sembra corto per un avvio completo di Linux più il ciclo di `insect-capture`. Un'ipotesi da escludere riguarda il WAKE: a riposo il firmware tiene il pad J2 a massa, quindi per il Pi il pulsante risulta premuto mentre si avvia, e il Pi 5 si spegne se il pulsante resta premuto. Per distinguere i due casi basta la prova 10 di [setup-risveglio.md](docs/setup-risveglio.md): con il file `maintenance` presente, il servizio viene saltato e il Pi deve restare acceso.
- Se resta acceso, il Pi completava davvero il ciclo e si spegneva da solo. Allora si guarda `journalctl -u insect-capture -b -1` e la configurazione di GPIO17.
- Se torna rosso anche con `maintenance`, lo spegne il pulsante tenuto premuto. In quel caso il pin deve stare in alta impedenza a riposo e andare a massa solo durante l'impulso.
