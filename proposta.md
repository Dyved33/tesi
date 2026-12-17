# Proposta: scarico dei dati con il drone o con una rete mesh Zigbee

Il piano operativo prevede che i dati della smart camera escano dal campo in due modi: rete (Wi-Fi, poi modem 4G) e scambio wireless con un secondo Raspberry Pi 5 montato su un drone. Qui confrontiamo il drone con un'alternativa: una rete mesh Zigbee tra più smart camera sparse nel campo, in cui ogni nodo inoltra i dati dei vicini fino a quello più vicino alla base.

Nessuna delle due soluzioni è ancora implementata: lo scambio con il drone è nel piano ma non nel codice, quindi il confronto riguarda il progetto, non il software di oggi. I numeri sono ordini di grandezza da letteratura e datasheet: vanno misurati al banco e in campo, come il piano chiede già per il drone.

---

## 1. Le due architetture

### Drone (come previsto dal piano)

```text
 camera A        camera B        camera C
 [Pi + ESP]      [Pi + ESP]      [Pi + ESP]
     ▲               ▲               ▲
     └──── Wi-Fi ────┴──── Wi-Fi ────┘
                     │
              drone con Pi 5  ──► a fine volo: PC / server
```

Ogni camera conserva tutto in locale. Il drone passa sopra (o vicino a) ogni camera, si collega via Wi-Fi al suo Pi, scarica i file e prosegue. È un "data mule": i dati viaggiano fisicamente con il drone.

### Mesh Zigbee (proposta)

```text
 nodo 5 ─── nodo 4 ─── nodo 2 ─── nodo 1 ─── BASE
 (il più              \           /          (coordinatore Zigbee
  lontano)             nodo 3 ───            + Pi/PC + 4G o rete)
```

Ogni camera ha una radio IEEE 802.15.4 (Zigbee) e fa da router: riceve i messaggi dei vicini e li inoltra verso la base. Il nodo più lontano non deve vedere la base, gli basta vedere un vicino. Se un collegamento cade la rete trova un altro percorso (nel disegno, il nodo 4 può passare dal 3 se il 2 è spento).

---

## 2. Il punto decisivo: quanta banda serve

Zigbee trasmette a 250 kbit/s a livello radio, ma tra intestazioni, conferme, accesso al canale e frammentazione (circa 80-100 byte utili per pacchetto) a livello applicativo restano qualche decina di kbit/s. In una catena multi-hop va peggio: i nodi usano lo stesso canale, quindi ogni salto in più riduce ancora la banda disponibile.

| Dato | Dimensione indicativa | Tempo su Zigbee (~30 kbit/s, un salto) |
|---|---|---|
| una misura del BME280 (riga CSV) | ~80 byte | trascurabile |
| un giorno di misure (1 al minuto) | ~120 KB | ~30 s |
| record di wake, risultati dell'analisi (conteggi, aree) | pochi KB al giorno | trascurabile |
| una foto JPG della Camera Module 3 a piena risoluzione | ~3-5 MB | 15-25 minuti, molto di più con più salti |
| un giorno di foto della modalità continuativa (una ogni 5 min, 12 h) | ~150 foto, ~0,5 GB | non praticabile |

Con il Wi-Fi tra due Pi 5 a breve distanza si arriva a decine di Mbit/s: mezzo gigabyte passa in qualche minuto di hovering.

In sintesi: **Zigbee va benissimo per misure, stato e comandi, ma non per le immagini**. Il drone è l'opposto: porta tanti dati ma raramente.

---

## 3. Drone: vantaggi e svantaggi

Vantaggi:

- banda alta: scarica le foto a piena risoluzione, che sono il cuore del dataset;
- nessuna infrastruttura fissa nel campo: niente base, niente antenne, niente nodi intermedi;
- ogni camera resta indipendente: se una si guasta le altre non ne risentono;
- funziona anche con camere molto distanti tra loro (centinaia di metri o campi diversi), dove una mesh richiederebbe nodi ripetitori;
- è già nel piano, quindi è il lavoro concordato con relatore e correlatori;
- il consumo radio della camera c'è solo durante lo scambio, che si può misurare a parte come chiede il piano.

Svantaggi:

- serve qualcuno che faccia volare il drone, con le regole EASA (pilota con attestato, volo a vista, limiti su persone e zone) e il meteo: con pioggia o vento non si scarica niente;
- i dati arrivano a giorni di distanza: niente monitoraggio quasi in tempo reale, niente allarmi (camera guasta, BME280 staccato, disco pieno) finché il drone non passa;
- l'autonomia del drone (20-30 minuti tipici) limita quante camere e quanti dati si scaricano per volo;
- nell'app selettiva il Pi è quasi sempre in halt: quando arriva il drone qualcuno deve accenderlo. Va inventato un meccanismo (finestre a orario fisso, oppure l'ESP32-S3, che ha Wi-Fi e Bluetooth, riconosce un beacon del drone e manda il WAKE), e ogni attesa a Pi acceso costa energia;
- finché il drone non passa i dati esistono solo sulla camera: un guasto della microSD del Pi o un furto li perdono tutti (il README lo segnala già come problema aperto);
- il collegamento dipende da distanza, orientamento, box e ostacoli, e va ripetuto a ogni passaggio;
- comandi verso la camera (cambiare cadenze, forzare uno scatto) solo quando il drone è lì.

---

## 4. Mesh Zigbee: vantaggi e svantaggi

Vantaggi:

- dati quasi in tempo reale alla base: misure del BME280, record di wake, esito dei cicli, risultati dell'analisi a bordo, stato della camera (spazio libero, temperatura, errori);
- comandi verso il campo: dalla base si può chiedere a un nodo di svegliare il Pi, cambiare cadenze o soglie del decider, senza 4G su ogni nodo;
- un solo collegamento a Internet (alla base) per tutto il campo, invece di un modem 4G per camera;
- copia remota delle misure: dopo la conferma della base non sono più solo sulla camera;
- la rete si ripara da sola se un nodo cade, e si estende aggiungendo nodi;
- consumi radio bassi rispetto al Wi-Fi: una radio 802.15.4 in ricezione assorbe decine di mA, contro le centinaia di un Pi acceso con il Wi-Fi;
- si sposa bene con quello che abbiamo già: l'ESP32 è sempre acceso, i record hanno già un identificativo univoco (archivio + seq), CRC e conferma con ACK, che servono anche per un trasporto multi-hop senza duplicati;
- apre un tema in più per la tesi (rete di sensori multi-hop, affidabilità, energia per salto), in linea con lo studio energetico del lavoro TMC.

Svantaggi:

- non porta le immagini (sezione 2): per le foto serve comunque un altro canale, drone, Wi-Fi o 4G;
- i nodi che inoltrano (router) devono restare sempre in ascolto. Nello standard Zigbee solo gli end device possono dormire, i router no. Il Pi in halt non può fare da router, quindi la radio va sull'ESP o accanto all'ESP, e il suo consumo continuo si somma a quello dell'ESP. Nell'app selettiva, dove si vuole consumare il minimo, è un costo da misurare;
- l'ESP32-S3 che usiamo non ha la radio 802.15.4. Servono un ESP32-C6 o un ESP32-H2 (hanno 802.15.4 integrato, Zigbee supportato da Espressif anche nel core Arduino 3.x) o un modulo come XBee, collegato all'ESP-S3 con una UART in più. Sostituire l'S3 con un C6 vuol dire rivedere pinout, memoria e firmware;
- portata a 2,4 GHz: con antenne su PCB e nodi a un metro da terra, in un frutteto, si contano decine di metri per salto, non centinaia. Le foglie contengono acqua e attenuano: un collegamento che funziona a marzo può non funzionare a maggio con la chioma piena. Servono antenne esterne in alto sul palo e prove sul campo vero;
- il canale a 2,4 GHz è condiviso con il Wi-Fi (anche quello del drone e del modem 4G): vanno scelti canali che non si sovrappongono;
- serve una base sempre accesa e alimentata, con il coordinatore Zigbee: se cade lei, il campo è isolato (i dati restano comunque sui nodi);
- il nodo vicino alla base porta il traffico di tutti: è il collo di bottiglia e il primo a soffrire se il traffico cresce;
- Zigbee nasce per la domotica (lampadine, interruttori): per mandare record CSV bisogna usare un cluster personalizzato o messaggi grezzi, e lo stack è più complesso da imparare di un collegamento Wi-Fi tra due Pi;
- con più nodi servono più camere complete (o nodi relè senza camera) solo per coprire la distanza: costo e manutenzione aumentano.

---

## 5. Confronto riassuntivo

| Criterio | Drone | Mesh Zigbee |
|---|---|---|
| Banda | alta (decine di Mbit/s) | bassa (decine di kbit/s, meno con più salti) |
| Immagini a piena risoluzione | sì | no |
| Ritardo dei dati | giorni (passaggio del drone) | secondi o minuti |
| Comandi verso le camere | solo durante il passaggio | sempre |
| Infrastruttura fissa | nessuna | base + nodi entro portata reciproca |
| Persone necessarie | pilota a ogni scarico | nessuna dopo l'installazione |
| Dipendenza dal meteo | alta | bassa (ma la vegetazione cambia la portata) |
| Consumo sulla camera | solo durante lo scambio, più l'attesa del drone | radio sempre in ascolto sui router |
| Hardware da aggiungere | Pi 5 sul drone, Wi-Fi già presente | radio 802.15.4 su ogni nodo, coordinatore alla base |
| Rischio di perdere i dati | alto finché il drone non passa | basso per le misure, invariato per le foto |
| Distanze tra le camere | qualsiasi | limitate dalla portata per salto |
| Complessità software | trasferimento file tra due Linux | firmware Zigbee, instradamento, conferme end-to-end |

---

## 6. Cosa proponiamo: soluzione ibrida

Le due tecnologie non si escludono, perché portano dati diversi:

- **Zigbee per il "piano di controllo"**: misure del BME280, wake, stato dei nodi, risultati dell'analisi (conteggi, aree, presenza), comandi. Tutto piccolo e utile subito;
- **drone (o Wi-Fi/4G dove c'è) per le immagini**: arrivano più tardi, ma il drone sa già, grazie alla mesh, quali camere hanno foto nuove, quanto spazio resta e se qualcuna è guasta. Può anche chiedere via mesh di accendere il Pi di una camera poco prima di arrivare, risolvendo il problema del Pi in halt.

Nell'app selettiva il Pi analizza la foto a bordo: se il risultato (insetto sì/no, conteggio) viaggia sulla mesh, molte foto potrebbero non servire subito alla base, e il drone diventa un mezzo per costruire il dataset, non per il monitoraggio.

---

## 7. Cosa cambierebbe nel nostro codice

- Radio: aggiungere un ESP32-H2/C6 (o XBee) collegato all'ESP32-S3 con una UART libera, oppure passare all'ESP32-C6. La prima strada lascia intatto il firmware attuale e il collegamento con il Pi.
- Conferme: oggi l'ESP cancella le misure dopo l'`ACK` del Pi. Con la mesh l'`ACK` deve arrivare dalla base (end-to-end), non dal vicino che ha inoltrato, altrimenti un nodo intermedio che si spegne fa perdere dati. La coppia (archivio, seq) basta già a scartare i duplicati alla base, ma l'archivio va reso univoco tra nodi (aggiungendo un id del nodo).
- Protocollo: il formato delle righe CSV con CRC si può riusare quasi tale e quale; le righe vanno spezzate o compresse per stare nei pacchetti Zigbee.
- Pi: `esp_link` resta com'è per lo scambio locale; alla base serve un programma che riceva dal coordinatore e scriva gli stessi CSV di [dati-csv.md](docs/dati-csv.md), con una colonna in più per il nodo.
- Energia: misurare l'ESP con la radio in ascolto (prova 19 delle [prove al banco](docs/setup-risveglio.md#4-prove-al-banco)), per vedere quanto pesa sull'app selettiva.

## 8. Prove per decidere

1. Due nodi al banco (ESP32-H2 o C6 di sviluppo): throughput reale e consumo in ricezione.
2. Portata in campo: due nodi a distanze crescenti tra i filari, antenna su PCB ed esterna, con e senza box, a più altezze. Ripetere quando le foglie sono cresciute.
3. Tre o più nodi in catena: banda e ritardo per salto, cosa succede spegnendo un nodo intermedio.
4. Per il drone, le prove già previste dal piano (throughput, tempo di trasferimento, interruzioni, ripresa) e il tempo totale per scaricare tutte le camere in un volo.

---

## 9. Domande aperte

Da chiarire tra noi e con il relatore prima di scegliere:

1. Quante camere ci saranno in campo e a che distanza tra loro e dalla base? Con 2-3 camere vicine la mesh è poco utile; con molte camere sparse diventa interessante.
2. Esiste una "base" con corrente e connessione (un casale, un capanno) vicino al campo?
3. Le immagini devono arrivare in tempo reale o basta che arrivino a fine campagna? E basterebbero i risultati dell'analisi a bordo?
4. Le camere restano alimentate dalla rete elettrica anche in campo? Se sì, il consumo dei router Zigbee non è un problema; se andranno a batteria e pannello, diventa centrale.
5. Lo scambio con il drone è un requisito fisso del piano (per esempio perché fa parte di un altro progetto del gruppo) o un'opzione sostituibile?
6. Va bene aggiungere hardware (ESP32-H2/C6 o XBee) a ogni box, e c'è budget per una camera o un relè in più?
7. In alternativa a Zigbee: valutiamo anche Thread (stessa radio, ma con IPv6), LoRa (portata di chilometri ma banda ancora più bassa e limiti di duty cycle a 868 MHz) o una mesh Wi-Fi (più banda, ma più consumo)?
