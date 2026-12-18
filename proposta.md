# Proposta: come far uscire i dati dal campo (drone, mesh Zigbee, compressione)

## In breve

- Una camera produce due tipi di dati: **misure, stato e comandi** (pochi KB al giorno, utili subito) e **foto** (fino a 1-1,5 GB al giorno, utili soprattutto per il dataset).
- La mesh Zigbee porta bene i dati piccoli, ma per le foto ha troppo poca banda: può portare solo ritagli e miniature (sezione 6). Il drone porta le foto, ma passa di rado e con le impostazioni di oggi fatica a scaricare una settimana di foto in un volo.
- Il problema vero è il volume delle foto, e va ridotto all'origine: salvare solo le foto utili, ritagliare, comprimere quanto basta.
- Proposta: **due livelli**. I dati piccoli viaggiano sempre (mesh o 4G); le foto, ridotte, con il drone o il 4G.

Nessuna soluzione è ancora implementata. I numeri sono ordini di grandezza da verificare con le prove della sezione 10; le fonti sono in fondo.

---

## 1. Quanti dati produce una camera

Impostazioni attuali: una misura del BME280 al minuto, due fotocamere, JPG a 4608×2592 con qualità 95 (`capture_client.py`).

| Dato | Al giorno, per camera | Urgenza |
|---|---|---|
| misure del BME280 (~80 byte l'una) | ~120 KB | subito |
| wake, stato, risultati dell'analisi, comandi | pochi KB | subito |
| foto, modalità continuativa (~290 foto da 3-6 MB) | **1-1,5 GB** | può aspettare |
| foto, app selettiva (es. 20 scatti × 2 camere) | ~100-250 MB | può aspettare |

Con la modalità continuativa la microSD da 32 GB del Pi si riempie in **circa tre settimane**: le foto sono un problema anche senza radio.

---

## 2. Le due opzioni

**Drone (come da piano).** Ogni camera conserva tutto in locale; il drone passa vicino, si collega via Wi-Fi al Pi e scarica i file nuovi.

```text
 camera A    camera B    camera C
     ▲           ▲           ▲
     └── Wi-Fi ──┴── Wi-Fi ──┘
                 │
          drone con Pi 5 ──► PC / server
```

**Mesh Zigbee.** Ogni camera ha una radio 802.15.4 e inoltra i messaggi dei vicini fino alla base. Al nodo più lontano basta vedere un vicino; se un collegamento cade, la rete trova un altro percorso.

```text
 nodo 4 ─── nodo 3 ─── nodo 2 ─── nodo 1 ─── BASE (coordinatore + rete o 4G)
```

Altre radio considerate e scartate come soluzione principale: LoRa (troppo lenta), Wi-Fi HaLow (in Europa i limiti di duty cycle ne tagliano la banda [B5]), mesh Wi-Fi (consuma troppo). Il **4G su ogni camera**, già nel piano, resta un'alternativa valida per tutto, se c'è copertura.

---

## 3. La banda

Zigbee trasmette a 250 kbit/s, ma a livello applicativo restano circa 30 kbit/s [B2], e ogni salto in più ne toglie ancora (con la stessa radio, Thread passa da ~91 a ~25 kbit/s tra uno e tre salti [B3]). Il Wi-Fi tra due Pi vicini fa 20-100 Mbit/s.

| Dato | Zigbee (un salto) | Drone (Wi-Fi) |
|---|---|---|
| un giorno di misure | ~30 s | trascurabile |
| una foto a qualità 95 | ~15-25 min | 1-2 s |
| una settimana di foto, modalità continuativa (~8 GB) | impossibile | **11-55 min** |

- Zigbee va benissimo per misure, stato e comandi, non per le foto intere.
- Anche il drone ha un limite: con un'autonomia di 20-30 minuti, una settimana di foto di una sola camera può occupare tutto il volo.

In un frutteto le foglie attenuano molto il segnale a 2,4 GHz [B1], e la perdita cambia tra lungo i filari e attraverso [B4]: la portata va misurata in campo, anche con la chioma piena.

---

## 4. Ridurre il volume delle foto

Tre leve, dalla più efficace:

1. **Salvare meno foto.** L'analisi a bordo decide se tenere la foto a piena qualità (insetto trovato) o solo ridotta. Se metà delle foto è vuota, il volume si dimezza.
2. **Tenere solo la parte utile.** Un ritaglio 256×256 attorno a un insetto pesa ~20 KB invece di 3-6 MB.
3. **Comprimere meglio.**

| Formato (foto intera) | Dimensione indicativa |
|---|---|
| JPG qualità 95 (oggi) | 3-6 MB |
| JPG qualità 85 | ~1,5-2 MB, differenza quasi invisibile |
| AVIF / JPEG XL | ~0,5-1 MB, ma codifica lenta sul Pi |
| JPEG XL senza perdita | ~80% del JPG, reversibile |

Attenzione: gli insetti sono pochi pixel e la compressione con perdita cancella proprio i dettagli fini. La qualità va scelta misurando l'effetto sull'analisi (prova 1), e il dataset va conservato a buona qualità.

Effetto sulla modalità continuativa:

| Scenario | Al giorno | microSD piena dopo | Settimana con il drone | 4G al mese |
|---|---|---|---|---|
| oggi (qualità 95) | ~1,2 GB | ~3 settimane | 11-55 min | ~36 GB |
| qualità 85 | ~0,5 GB | ~2 mesi | 5-25 min | ~15 GB |
| qualità 85 + metà delle foto ridotte | ~0,25 GB | ~3-4 mesi | 2-12 min | ~8 GB |

---

## 5. Energia

Nell'app selettiva il Pi è quasi sempre in halt (~0,01 W), quindi una radio sempre accesa va confrontata con l'ESP. Correnti dai datasheet [B6-B8]:

| Componente | Corrente |
|---|---|
| ESP32-S3 come oggi (240 MHz, mai in sleep) | 33-66 mA |
| ESP32-H2 in ascolto Zigbee | 25 mA |
| ESP32-C6 in ascolto Zigbee | 74 mA |

- Con l'alimentazione da rete il consumo della mesh non conta.
- A batteria, un router Zigbee su ogni camera aumenta il consumo giornaliero di circa un terzo (H2) o lo raddoppia (C6). In quel caso le camere dovrebbero essere *end device* che dormono, e i router stare solo dove c'è corrente.
- Da fare comunque: l'ESP32-S3 a 240 MHz senza sleep è già oggi il consumo più grande in halt. Abbassare la frequenza o usare il light-sleep tra le misure è probabilmente il guadagno maggiore per lo studio energetico.

---

## 6. Immagini con Zigbee: la nostra proposta

Le foto intere non passano, ma la mesh può portare **le informazioni utili delle foto**, se le si manda in ordine di importanza e senza saturare la rete.

| Priorità | Cosa | Peso | Quando |
|---|---|---|---|
| 1 | risultato dell'analisi (presenza, conteggio, posizione) | < 1 KB | subito, sempre |
| 2 | ritaglio di ogni nuovo rilevamento | ~20 KB | in coda, automatico |
| 3 | miniatura 640×360 | 30-50 KB | solo su richiesta della base |
| – | foto intera | 3-6 MB | non sulla mesh: resta sulla camera |

Come funziona:

- **Coda notturna.** Di notte le camere non scattano e la rete è libera: i ritagli si accumulano di giorno e partono di notte. In una notte un collegamento a ~30 kbit/s porta un centinaio di MB teorici; anche tenendosi larghi (più salti, ritrasmissioni) restano 30-40 MB, cioè **un paio di migliaia di ritagli a notte per tutto il campo**.
- **Quota per camera.** Ogni camera ha un tetto di dati per notte (per esempio 5 MB, ~250 ritagli), così una camera con molti rilevamenti non blocca le altre. Quello che non entra resta in coda per la notte dopo.
- **Niente doppioni.** Se lo stesso insetto resta fermo davanti alla camera, si manda solo il primo ritaglio.
- **Foto intere.** Restano sulla camera e si recuperano con il drone, con il 4G o, se mancano entrambi, a mano (microSD o chiavetta) a intervalli regolari. La base sa sempre quali foto ci sono e dove.

Così alla base arrivano entro un giorno tutti i rilevamenti, con un'immagine che li documenta, e le foto intere servono solo al dataset. Funziona solo se c'è l'analisi a bordo: senza analisi la mesh può portare solo miniature a richiesta.

---

## 7. Normativa e costi

- **Drone:** Regolamento UE 2019/947, categoria "open" [B9]. Nel frutteto probabilmente sottocategoria A3: volo a vista, massimo 120 m, pilota con attestato A1/A3, operatore registrato su D-Flight (ENAC).
- **Radio a 2,4 GHz:** potenza massima 20 dBm EIRP [B10]. Con antenne esterne la potenza di trasmissione va ridotta.
- **Privacy:** se camere o drone riprendono persone si applica il GDPR.
- **Costi indicativi (dicembre 2026):** ESP32-H2 di sviluppo 8-20 €; SIM 4G da ~2 €/mese (solo dati piccoli) a ~10 €/mese (foto come oggi). Il drone dipende da cosa ha già il gruppo.

---

## 8. Confronto

| | Drone | Mesh Zigbee | 4G su ogni camera |
|---|---|---|---|
| Foto intere | sì, se stanno nel volo | no | sì, con costo del traffico |
| Ritagli e miniature | sì | sì (sezione 6) | sì |
| Ritardo dei dati | giorni | minuti (ritagli: una notte) | minuti |
| Comandi e allarmi | solo durante il passaggio | sempre | sempre |
| Pi in halt all'arrivo dei dati | va svegliato al momento giusto | non serve per i dati piccoli | non serve |
| Infrastruttura | nessuna | base + nodi entro portata | copertura 4G |
| Persone | pilota a ogni scarico, meteo buono | nessuna | nessuna |
| Consumo | solo durante lo scambio | basso, da curare a batteria | modem durante l'invio |
| Rischio di perdere dati | alto finché il drone non passa | basso per misure e ritagli | basso |

---

## 9. Proposta: due livelli

- **Livello 1, sempre attivo:** misure, stato, risultati, comandi e ritagli (sezione 6). Sulla mesh se le camere sono molte e c'è una base, altrimenti sul 4G.
- **Livello 2, quando possibile:** foto ridotte all'origine, con il drone o il 4G.

I livelli si aiutano: il drone sa prima di partire quali camere hanno foto nuove, può far accendere il Pi giusto poco prima di arrivare, e la conferma del server torna alla camera sul livello 1, così le foto si cancellano solo quando sono al sicuro.

In ordine di priorità:

1. **Subito, serve comunque:** scegliere la qualità JPG con la prova 1, salvare a piena qualità solo le foto utili, ridurre il consumo dell'ESP.
2. **Con il drone:** trasferimento con verifica degli hash (già nel CSV della foto) e cancellazione solo dopo la conferma del server.
3. **Solo se le domande della sezione 11 lo giustificano:** la mesh Zigbee, con un ESP32-H2 collegato all'ESP32-S3 su una UART libera, conferme dalla base (non dal vicino) e un id del nodo nei record.

---

## 10. Prove per decidere

| # | Prova | Serve a capire |
|---|---|---|
| 1 | stessa scena a qualità 95, 90, 85, 75: dimensione dei file ed effetto sull'analisi | quanto comprimere |
| 2 | consumi di ESP (a 240 e 80 MHz) e Pi nelle varie fasi (prova 19 di [setup-risveglio.md](docs/setup-risveglio.md#4-prove-al-banco)) | quanto pesa una radio sempre accesa |
| 3 | drone: velocità di scarico in hovering con il box | quante camere per volo |
| 4 | due ESP32-H2 al banco, poi in campo lungo e attraverso i filari, con le foglie cresciute | banda e portata reali della mesh |

---

## 11. Domande per il relatore

1. Quante camere, a che distanza, e c'è una base con corrente e rete vicino al campo?
2. C'è copertura 4G nel campo?
3. Le camere saranno alimentate da rete o a batteria?
4. Che qualità serve alle foto per il dataset, e servono anche quelle senza insetti?
5. Il drone è un requisito fisso del piano? Chi lo pilota e ogni quanto?
6. Le camere possono riprendere persone (GDPR)?

---

## Fonti

Lette in sintesi: prima di citarle nella tesi vanno lette per intero.

- [B1] ITU-R, *Recommendation P.833-10: Attenuation in vegetation*, 2021. <https://www.itu.int/dms_pubrec/itu-r/rec/p/R-REC-P.833-10-202109-I!!PDF-E.pdf>
- [B2] K. Mikhaylov et al., *Journal of High Speed Networks*, 2013 (throughput massimo di 30 kbit/s su ZigBee). <https://cc.oulu.fi/~kmikhayl/site-assets/pdfs/2013_JHSN.pdf>
- [B3] Microchip, documentazione Thread, *4.5 Throughput*. <https://onlinedocs.microchip.com/oxy/GUID-805FABA4-363D-4B30-8CFD-6599D3A8146C-en-US-1/GUID-80A94410-0EFC-4F96-84C4-41326127C139.html>
- [B4] *Direction-Dependent Path Loss Modeling in Olive Orchards for Precision Agriculture*, arXiv:2604.19427, 2026. <https://arxiv.org/abs/2604.19427>
- [B5] ZHAW, Wi-Fi HaLow e duty cycle in Europa, 2025. <https://www.zhaw.ch/storage/engineering/institute-zentren/isc/Dateienablage_News/ZHAW_WiFi_HaLow_ISC_InEs_22.01.2025_V2.pdf>
- [B6] Espressif, *ESP32-S3 Series Datasheet* v2.2, sez. 5.6. <https://documentation.espressif.com/esp32-s3_datasheet_en.pdf>
- [B7] Espressif, *ESP32-H2 Series Datasheet* v1.3, sez. 5.5. <https://documentation.espressif.com/esp32-h2_datasheet_en.pdf>
- [B8] Espressif, *ESP32-C6 Series Datasheet* v1.6, sez. 5.6. <https://documentation.espressif.com/esp32-c6_datasheet_en.pdf>
- [B9] Regolamento di esecuzione (UE) 2019/947 e FAQ EASA sulla categoria "open". <https://eur-lex.europa.eu/eli/reg_impl/2019/947/oj>, <https://www.easa.europa.eu/en/the-agency/faqs/open-category>
- [B10] CEPT, *ERC Recommendation 70-03*, febbraio 2025. <https://docdb.cept.org/download/4635>
- Per il drone come raccoglitore di dati in agricoltura: rassegna in *AgriEngineering* 8(2):41, 2026 <https://www.mdpi.com/2624-7402/8/2/41> e *Sensors* 19(21):4690, 2019 <https://www.mdpi.com/1424-8220/19/21/4690>.
