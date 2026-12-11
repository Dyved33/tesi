/**
 * Firmware dell'ESP32-S3-CAM della smart camera.
 *
 * Cosa fa:
 * - misura il BME280 ogni minuto, anche quando il Pi è spento;
 * - salva ogni misura in CSV nella flash interna e, se c'è, anche sulla microSD;
 * - passa ogni misura al decider, che decide se accendere il Pi con un
 *   impulso su WAKE, e registra ogni richiesta di wake;
 * - quando il Pi è acceso gli manda i record, e li cancella solo dopo la sua
 *   conferma (protocollo UART in docs/protocollo-uart.md);
 * - accetta comandi dal monitor USB a 115200 baud ('h' per l'elenco).
 *
 * Cosa non fa ancora: il decider è un segnaposto che risponde sempre no (il
 * machine learning andrà lì, sezione 4). Per ora il Pi si sveglia solo con il
 * comando 'w'. La camera OV3660 della scheda non è usata: le foto le fa il Pi.
 *
 * Si apre e si carica con Arduino IDE, impostazioni in docs/setup-risveglio.md
 * (scheda "ESP32S3 Dev Module", flash da 16 MB, libreria SparkFun BME280).
 * Le partizioni sono in partitions.csv, nella cartella dello sketch.
 *
 * Il file è diviso in sezioni:
 *   1. configurazione         5. collegamento con il Pi
 *   2. memoria                6. diagnostica (solo con DIAGNOSTICA = 1)
 *   3. BME280                 7. comandi dal monitor USB
 *   4. decider                8. setup() e loop()
 *
 * Provenienza:
 * - BME280: inizializzazione e forced mode dagli esempi Example2_I2CAddress e
 *   Example6_LowPower della libreria SparkFun BME280 (MIT); tempi di
 *   conversione, registro 0xD0 e limiti di misura dal datasheet Bosch
 *   BST-BME280-DS002.
 * - Memoria: librerie LittleFS, SD_MMC e Preferences di Arduino-ESP32.
 * - Formato dei record, protocollo e macchina a stati del wake: scritti da
 *   noi. Il checksum è il CRC-16/CCITT (polinomio 0x1021, valore iniziale 0xFFFF).
 */

// Con 1 si aggiungono i comandi di prova per il cablaggio (sezione 6).
// Il firmware di campo va caricato con 0.
#ifndef DIAGNOSTICA
#define DIAGNOSTICA 0
#endif

#include <LittleFS.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <SparkFunBME280.h>
#include <Wire.h>
#include <esp_random.h>
#include <esp_timer.h>

#include <algorithm>

// ===========================================================================
// 1. CONFIGURAZIONE
// Tutti i numeri da cambiare al banco stanno qui. La mappa completa dei
// collegamenti è in docs/pinout.md: se cambiate un pin, aggiornate anche quella.
// ===========================================================================

// --- Collegamento con il Pi e BME280 ---
constexpr int PIN_WAKE = 42;     // pad J2 di segnale del Pi, diretto: ingresso a riposo, open-drain basso nell'impulso
constexpr int PIN_ALIVE = 1;     // ingresso: GPIO17 del Pi, alto quando il Pi è acceso
constexpr int PIN_UART_TX = 2;   // ESP TX -> Pi GPIO15 (RXD)
constexpr int PIN_UART_RX = 41;  // ESP RX <- Pi GPIO14 (TXD)
constexpr int PIN_I2C_SDA = 47;  // BME280 SDA
constexpr int PIN_I2C_SCL = 21;  // BME280 SCL (il GPIO48 su queste schede pilota il LED RGB)

// --- microSD sullo slot della scheda, bus a 1 bit (pin da verificare al banco) ---
constexpr int PIN_SD_CLK = 39;
constexpr int PIN_SD_CMD = 38;
constexpr int PIN_SD_D0 = 40;

// --- BME280 ---
// 0x76 con SDO a massa, 0x77 con SDO a 3,3 V: il firmware prova entrambi.
constexpr uint8_t BME_INDIRIZZI[] = {0x76, 0x77};
constexpr uint32_t I2C_FREQUENZA_HZ = 100000;  // abbassare a 50000 con cavi lunghi

// --- Tempi (millisecondi) ---
constexpr uint32_t BME_PERIODO_MS = 60000;        // una misura al minuto
constexpr uint32_t BME_RIPROVA_MS = 10000;        // nuovo tentativo se il sensore non risponde
constexpr uint32_t SD_RIPROVA_MS = 600000;        // nuovo tentativo se la microSD manca
constexpr uint32_t WAKE_IMPULSO_MS = 200;         // durata della "pressione" su J2
constexpr uint32_t WAKE_ATTESA_ALIVE_MS = 60000;  // dopo il wake, attesa massima di ALIVE (vedi more.md)
constexpr uint32_t WAKE_PAUSA_MIN_MS = 30000;     // tempo minimo tra due wake

// --- UART ---
constexpr uint32_t UART_BAUD = 115200;
constexpr size_t UART_RIGA_MAX = 64;
constexpr uint32_t PAGINA_MAX = 500;  // record al massimo per ogni GET

// --- Memoria ---
// I record stanno in file ("segmenti") da SEGMENTO_RECORD righe. Una riga è di
// circa 60-75 byte: i 12,9 MB della flash bastano per alcuni mesi di misure.
constexpr uint32_t SEGMENTO_RECORD = 256;
constexpr size_t SEGMENTI_MAX = 2048;
constexpr size_t FLASH_RISERVA = 128 * 1024;  // sotto questo spazio libero si elimina il più vecchio
constexpr size_t RIGA_MAX = 128;

// ===========================================================================
// Tipi (stanno tutti qui in alto perché Arduino IDE genera i prototipi delle
// funzioni prima della prima funzione, e lì i tipi devono essere già noti)
// ===========================================================================

// I numeri dei tre enum qui sotto vengono mandati al Pi così come sono: se si
// aggiunge un valore va aggiunto anche in raspberry_pi/smartcam/esp_link.py.
enum EsitoMisura : uint8_t {
  MISURA_OK = 0,
  MISURA_SENSORE_ASSENTE = 1,  // il sensore non ha risposto all'inizializzazione
  MISURA_TIMEOUT = 2,          // il sensore non ha finito la conversione in tempo
  MISURA_FUORI_SCALA = 3,      // valori NaN o fuori dai limiti del datasheet
  MISURA_SENZA_UMIDITA = 4,    // il chip è un BMP280: niente umidità
};

enum MotivoWake : uint8_t { WAKE_DECIDER = 0, WAKE_MANUALE = 1 };

enum EsitoWake : uint8_t {
  WAKE_RIUSCITO = 0,
  WAKE_FALLITO = 1,       // impulso mandato, ma ALIVE non è salito
  WAKE_PI_ACCESO = 2,     // impulso non mandato: il Pi era già acceso
  WAKE_RAVVICINATO = 3,   // impulso non mandato: wake in corso o troppo recente
};

struct Misura {
  uint32_t seq;
  EsitoMisura esito;
  float t, h, p;  // °C, %, hPa; NAN se non disponibile
};

// Un file di record: contiene i seq da primo a ultimo.
struct Segmento {
  uint32_t primo, ultimo;
};

// Una riga letta dalla memoria.
struct Riga {
  char tipo;             // 'M' misura, 'W' richiesta di wake
  uint32_t seq, boot, epoch;
  uint64_t ms;           // millisecondi dall'avvio dell'ESP
  const char *campi;     // il resto della riga, dipende dal tipo
};

enum class StatoWake { RIPOSO, IMPULSO, ATTESA_ALIVE };

// ===========================================================================
// 2. MEMORIA
// Ogni record è una riga CSV con il suo CRC:
//
//   M,<seq>,<boot>,<ms>,<epoch>,<esito>,<temp>,<umid>,<press>*CRC
//   W,<seq>,<boot>,<ms>,<epoch>,<motivo>,<esito>,<seq_misura>*CRC
//
// La riga viene scritta nella flash (LittleFS, resiste ai riavvii) e, se c'è la
// microSD, anche lì. La SD fa da copia e da estensione: se la flash si riempie
// il segmento più vecchio si toglie dalla flash e si legge dalla SD. Dopo
// l'ACK del Pi i record si cancellano da tutte e due.
//
// Il contatore seq non riparte al riavvio: l'ultimo confermato sta in NVS.
// "archivio" è un numero casuale scelto una volta sola, quando nasce la
// memoria: la coppia (archivio, seq) identifica un record per sempre.
// ===========================================================================

static Preferences nvs;
static bool flashPronta = false, sdPronta = false;
static uint32_t sdUltimoTentativoMs = 0;
static Segmento segmenti[SEGMENTI_MAX];
static size_t numSegmenti = 0;
static bool segmentoAperto = false;  // false: il prossimo record apre un file nuovo
static uint32_t archivioId = 0;
static uint32_t bootId = 0;
static uint32_t prossimoSeq = 1;
static uint32_t ultimoConfermato = 0;
static uint32_t recordPersi = 0;
static uint32_t epochAllAvvio = 0;  // ora UNIX ricevuta dal Pi riportata all'avvio dell'ESP

// Come millis(), ma a 64 bit: non torna a zero dopo 49 giorni.
uint64_t oraMs() { return esp_timer_get_time() / 1000; }

// Ora UNIX di un istante di questo avvio (0 se il Pi non ha ancora mandato l'ora).
uint32_t epochDi(uint64_t ms) { return epochAllAvvio ? epochAllAvvio + (uint32_t)(ms / 1000) : 0; }

uint16_t crc16(const char *testo) {
  uint16_t crc = 0xFFFF;
  for (; *testo; testo++) {
    crc ^= (uint16_t)((uint8_t)*testo) << 8;
    for (int i = 0; i < 8; i++) crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
  }
  return crc;
}

// Un float con due decimali, oppure campo vuoto se è NaN.
void formatta(char *dest, size_t n, float v) {
  if (isnan(v)) dest[0] = '\0';
  else snprintf(dest, n, "%.2f", v);
}

void percorsoFlash(char *dest, size_t n, uint32_t primo) {
  snprintf(dest, n, "/bme/%010lu.csv", (unsigned long)primo);
}

// Su SD la cartella porta l'ID dell'archivio: una SD usata su un'altra
// scheda non si mescola con i dati di questa.
void cartellaSd(char *dest, size_t n) { snprintf(dest, n, "/bme_%08lX", (unsigned long)archivioId); }

void percorsoSd(char *dest, size_t n, uint32_t primo) {
  snprintf(dest, n, "/bme_%08lX/%010lu.csv", (unsigned long)archivioId, (unsigned long)primo);
}

bool accoda(fs::FS &fs, const char *percorso, const char *riga) {
  File f = fs.open(percorso, FILE_APPEND);
  if (!f) return false;
  const size_t n = strlen(riga);
  const bool ok = f.write((const uint8_t *)riga, n) == n;
  f.close();  // con la chiusura la riga è su disco
  return ok;
}

// Legge una riga (senza '\n'). Le righe più lunghe del buffer vengono troncate:
// il CRC non torna e la riga viene scartata.
bool leggiRiga(File &f, char *dest, size_t n) {
  size_t i = 0;
  int c = -1;
  while ((c = f.read()) >= 0 && c != '\n') {
    if (i < n - 1) dest[i++] = (char)c;
  }
  dest[i] = '\0';
  return i > 0 || c == '\n';
}

// Controlla il CRC e divide la riga. Modifica testo (toglie "*CRC").
bool analizzaRiga(char *testo, Riga &r) {
  char *asterisco = strrchr(testo, '*');
  if (!asterisco) return false;
  *asterisco = '\0';
  if (strtoul(asterisco + 1, nullptr, 16) != crc16(testo)) return false;
  if ((testo[0] != 'M' && testo[0] != 'W') || testo[1] != ',') return false;
  r.tipo = testo[0];
  char *c = testo + 2;
  r.seq = strtoul(c, &c, 10);
  if (*c++ != ',') return false;
  r.boot = strtoul(c, &c, 16);
  if (*c++ != ',') return false;
  r.ms = strtoull(c, &c, 10);
  if (*c++ != ',') return false;
  r.epoch = strtoul(c, &c, 10);
  if (*c++ != ',') return false;
  r.campi = c;
  return true;
}

void elencaSegmenti(fs::FS &fs, const char *cartella) {
  File dir = fs.open(cartella);
  if (!dir || !dir.isDirectory()) return;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const char *nome = strrchr(f.name(), '/');
    const uint32_t primo = strtoul(nome ? nome + 1 : f.name(), nullptr, 10);
    if (primo > 0 && numSegmenti < SEGMENTI_MAX) segmenti[numSegmenti++] = {primo, primo};
  }
}

uint32_t ultimoSeqNelFile(fs::FS &fs, const char *percorso) {
  uint32_t massimo = 0;
  if (!fs.exists(percorso)) return 0;
  File f = fs.open(percorso, FILE_READ);
  char testo[RIGA_MAX];
  Riga r;
  while (f && leggiRiga(f, testo, sizeof(testo))) {
    if (analizzaRiga(testo, r) && r.seq > massimo) massimo = r.seq;
  }
  return massimo;
}

void eliminaFile(uint32_t primo, bool ancheSd) {
  char p[48];
  percorsoFlash(p, sizeof(p), primo);
  if (flashPronta && LittleFS.exists(p)) LittleFS.remove(p);
  percorsoSd(p, sizeof(p), primo);
  if (ancheSd && sdPronta && SD_MMC.exists(p)) SD_MMC.remove(p);
}

void togliPrimoSegmento() {
  numSegmenti--;
  memmove(segmenti, segmenti + 1, numSegmenti * sizeof(Segmento));
  if (numSegmenti == 0) segmentoAperto = false;
}

// Con ancheSd = false i file sulla SD restano: potrebbero essere record che il
// Pi non ha mai ricevuto perché la SD in quel momento era fuori.
void eliminaConfermati(bool ancheSd) {
  while (numSegmenti > 0 && segmenti[0].ultimo <= ultimoConfermato) {
    eliminaFile(segmenti[0].primo, ancheSd);
    togliPrimoSegmento();
  }
}

// Ricostruisce l'elenco dei segmenti da flash e SD. Serve all'avvio e quando
// compare una SD.
void indicizza() {
  char p[48];
  numSegmenti = 0;
  segmentoAperto = false;  // mai continuare un file di prima: potrebbe finire a metà riga
  if (flashPronta) elencaSegmenti(LittleFS, "/bme");
  if (sdPronta) {
    cartellaSd(p, sizeof(p));
    elencaSegmenti(SD_MMC, p);
  }
  std::sort(segmenti, segmenti + numSegmenti,
            [](const Segmento &a, const Segmento &b) { return a.primo < b.primo; });
  numSegmenti = std::unique(segmenti, segmenti + numSegmenti,
                            [](const Segmento &a, const Segmento &b) { return a.primo == b.primo; }) -
                segmenti;
  for (size_t i = 0; i + 1 < numSegmenti; i++) segmenti[i].ultimo = segmenti[i + 1].primo - 1;
  if (numSegmenti > 0) {
    Segmento &s = segmenti[numSegmenti - 1];
    percorsoFlash(p, sizeof(p), s.primo);
    if (flashPronta) s.ultimo = std::max(s.ultimo, ultimoSeqNelFile(LittleFS, p));
    percorsoSd(p, sizeof(p), s.primo);
    if (sdPronta) s.ultimo = std::max(s.ultimo, ultimoSeqNelFile(SD_MMC, p));
    prossimoSeq = std::max(prossimoSeq, s.ultimo + 1);
  }
  prossimoSeq = std::max(prossimoSeq, ultimoConfermato + 1);
  eliminaConfermati(false);
}

bool sdMonta() {
  char p[48];
  sdUltimoTentativoMs = millis();
  SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0);
  // 1 bit; non formattiamo mai la SD da soli.
  sdPronta = SD_MMC.begin("/sdcard", true, false);
  if (sdPronta && SD_MMC.cardType() == CARD_NONE) {
    SD_MMC.end();
    sdPronta = false;
  }
  if (sdPronta) {
    cartellaSd(p, sizeof(p));
    if (!SD_MMC.exists(p)) SD_MMC.mkdir(p);
  }
  return sdPronta;
}

void nuovoArchivio() {
  do archivioId = esp_random(); while (archivioId == 0);
  ultimoConfermato = 0;
  nvs.putUInt("archivio", archivioId);
  nvs.putUInt("confermato", 0);
}

void memoriaInizializza() {
  nvs.begin("smartcam", false);
  archivioId = nvs.getUInt("archivio", 0);
  ultimoConfermato = nvs.getUInt("confermato", 0);
  if (archivioId == 0) nuovoArchivio();

  flashPronta = LittleFS.begin(false);
  // Formattiamo da soli solo la prima volta: dopo, una flash che non si monta
  // potrebbe contenere misure non ancora mandate al Pi.
  if (!flashPronta && !nvs.getBool("formattata", false)) flashPronta = LittleFS.begin(true);
  if (flashPronta) {
    nvs.putBool("formattata", true);
    if (!LittleFS.exists("/bme")) LittleFS.mkdir("/bme");
  }
  sdMonta();
  indicizza();
  Serial.printf("Memoria: flash %s, microSD %s, archivio %08lX, prossimo record %lu\n",
                flashPronta ? "ok" : "NON DISPONIBILE", sdPronta ? "ok" : "assente",
                (unsigned long)archivioId, (unsigned long)prossimoSeq);
}

void memoriaAggiorna() {
  if (!sdPronta && millis() - sdUltimoTentativoMs >= SD_RIPROVA_MS && sdMonta()) {
    Serial.println("microSD trovata");
    indicizza();
  }
}

// Apre la copia più completa di un segmento: se una scrittura è fallita su una
// delle due memorie, l'altra ha più righe.
File apriSegmento(uint32_t primo) {
  char p[48];
  File f, g;
  percorsoFlash(p, sizeof(p), primo);
  if (flashPronta && LittleFS.exists(p)) f = LittleFS.open(p, FILE_READ);
  percorsoSd(p, sizeof(p), primo);
  if (sdPronta && SD_MMC.exists(p)) g = SD_MMC.open(p, FILE_READ);
  if (!f || (g && g.size() > f.size())) return g;
  return f;
}

// Toglie dalla flash i segmenti più vecchi finché non c'è spazio. Quelli che
// hanno una copia intera su SD restano leggibili da lì, gli altri sono persi.
void liberaFlash() {
  char pf[48], ps[48];
  for (size_t i = 0;
       i < numSegmenti && LittleFS.totalBytes() - LittleFS.usedBytes() < FLASH_RISERVA;) {
    percorsoFlash(pf, sizeof(pf), segmenti[i].primo);
    if (!LittleFS.exists(pf)) {
      i++;
      continue;
    }
    percorsoSd(ps, sizeof(ps), segmenti[i].primo);
    bool copia = false;
    if (sdPronta && SD_MMC.exists(ps)) {
      File a = LittleFS.open(pf, FILE_READ), b = SD_MMC.open(ps, FILE_READ);
      copia = a && b && b.size() >= a.size();
    }
    LittleFS.remove(pf);
    if (copia) {
      i++;
    } else {
      recordPersi += segmenti[i].ultimo - std::max(segmenti[i].primo, ultimoConfermato + 1) + 1;
      eliminaFile(segmenti[i].primo, true);
      numSegmenti--;
      memmove(segmenti + i, segmenti + i + 1, (numSegmenti - i) * sizeof(Segmento));
    }
  }
}

void preparaSegmento() {
  if (segmentoAperto) {
    const Segmento &s = segmenti[numSegmenti - 1];
    if (prossimoSeq - s.primo < SEGMENTO_RECORD) return;
  }
  // usedBytes() è lenta: lo spazio si controlla solo quando si apre un file.
  if (flashPronta) liberaFlash();
  if (numSegmenti == SEGMENTI_MAX) {
    recordPersi += segmenti[0].ultimo - segmenti[0].primo + 1;
    eliminaFile(segmenti[0].primo, true);
    togliPrimoSegmento();
  }
  segmenti[numSegmenti++] = {prossimoSeq, prossimoSeq};
  segmentoAperto = true;
}

// Salva un record e restituisce il suo seq. ms è l'istante in cui è successo.
uint32_t memoriaSalva(char tipo, uint64_t ms, const char *campi) {
  char testo[RIGA_MAX], p[48];
  preparaSegmento();
  const uint32_t seq = prossimoSeq++;
  Segmento &s = segmenti[numSegmenti - 1];
  s.ultimo = seq;
  const int n = snprintf(testo, sizeof(testo) - 8, "%c,%lu,%08lX,%llu,%lu,%s", tipo,
                         (unsigned long)seq, (unsigned long)bootId, (unsigned long long)ms,
                         (unsigned long)epochDi(ms), campi);
  snprintf(testo + n, sizeof(testo) - n, "*%04X\n", crc16(testo));

  bool salvato = false;
  percorsoFlash(p, sizeof(p), s.primo);
  if (flashPronta) {
    salvato = accoda(LittleFS, p, testo);
    if (!salvato) Serial.println("Scrittura sulla flash fallita");
  }
  percorsoSd(p, sizeof(p), s.primo);
  if (sdPronta) {
    if (accoda(SD_MMC, p, testo)) {
      salvato = true;
    } else {
      Serial.println("Scrittura sulla microSD fallita: la considero assente");
      SD_MMC.end();
      sdPronta = false;
      sdUltimoTentativoMs = millis();
    }
  }
  if (!salvato) {
    recordPersi++;
    Serial.printf("Record %lu perso: nessuna memoria disponibile\n", (unsigned long)seq);
  }
  return seq;
}

// Il Pi ha salvato tutti i record fino a seq: si cancellano da flash e SD. Il
// valore va in NVS prima di cancellare, così un'interruzione a metà non fa danni.
void memoriaConferma(uint32_t seq) {
  if (seq <= ultimoConfermato || seq >= prossimoSeq) return;
  ultimoConfermato = seq;
  nvs.putUInt("confermato", ultimoConfermato);
  eliminaConfermati(true);
}

// Record non confermati (è una stima per eccesso: conta anche quelli persi).
uint32_t daInviare() { return prossimoSeq - 1 - ultimoConfermato; }

// ===========================================================================
// 3. BME280
// ===========================================================================

static BME280 bme;
static bool bmePronto = false;
static uint8_t bmeIndirizzo = 0;
static uint8_t bmeChipId = 0;  // 0x60 = BME280, 0x58 = BMP280, 0 = non trovato
static uint32_t bmeUltimaMisuraMs = 0;
static uint32_t bmeUltimoTentativoMs = 0;
static bool bmePrimaMisuraFatta = false;

// Legge il registro dell'ID chip (0xD0) senza passare dalla libreria.
// Restituisce 0 se all'indirizzo non risponde nessuno.
uint8_t leggiChipId(uint8_t addr) {
  Wire.beginTransmission(addr);
  Wire.write(0xD0);
  if (Wire.endTransmission(false) != 0) return 0;
  if (Wire.requestFrom(addr, (uint8_t)1) != 1) return 0;
  return Wire.read();
}

// Cerca il sensore agli indirizzi di BME_INDIRIZZI. Il chip ID lo
// controlliamo noi perché la libreria accetta anche il BMP280, che non ha
// l'umidità.
bool bmeInizializza() {
  bmeUltimoTentativoMs = millis();
  bmePronto = false;
  bmeIndirizzo = bmeChipId = 0;
  for (uint8_t addr : BME_INDIRIZZI) {
    const uint8_t id = leggiChipId(addr);
    if (id != 0x60 && id != 0x58) continue;
    bme.setI2CAddress(addr);
    if (!bme.beginI2C(Wire)) continue;
    // beginI2C() lascia il sensore in normal mode: lo mettiamo a dormire,
    // si sveglia solo quando bmeMisura() chiede una misura forced.
    bme.setMode(MODE_SLEEP);
    bmePronto = true;
    bmeIndirizzo = addr;
    bmeChipId = id;
    Serial.printf("BME280 trovato: indirizzo 0x%02X, chip ID 0x%02X%s\n", addr, id,
                  id == 0x58 ? " (BMP280, senza umidità)" : "");
    return true;
  }
  return false;
}

// Una misura in forced mode. I valori non disponibili valgono NAN.
EsitoMisura bmeMisura(float &t, float &h, float &p) {
  t = h = p = NAN;
  if (!bmePronto) return MISURA_SENSORE_ASSENTE;

  // Con oversampling x1 (il default della libreria) la conversione dura al
  // massimo 9,3 ms (datasheet, sezione 9.1): aspettiamo 10 ms e poi il bit
  // "measuring", con un limite di 100 ms.
  bme.setMode(MODE_FORCED);
  delay(10);
  const uint32_t inizio = millis();
  while (bme.isMeasuring()) {
    if (millis() - inizio > 100) {
      // Con il bus scollegato il registro di stato si legge 0xFF e il bit
      // resta a 1: segniamo il sensore come perso, verrà reinizializzato.
      bmePronto = false;
      return MISURA_TIMEOUT;
    }
    delay(1);
  }

  t = bme.readTempC();
  p = bme.readFloatPressure() / 100.0f;  // la libreria restituisce Pa
  if (bmeChipId == 0x60) h = bme.readFloatHumidity();

  // Limiti di funzionamento del datasheet: -40..85 °C, 300..1100 hPa, 0..100 %.
  const bool tOk = isfinite(t) && t >= -40 && t <= 85;
  const bool pOk = isfinite(p) && p >= 300 && p <= 1100;
  const bool hOk = isfinite(h) && h >= 0 && h <= 100;
  if (!tOk || !pOk || (bmeChipId == 0x60 && !hOk)) {
    t = h = p = NAN;
    return MISURA_FUORI_SCALA;
  }
  return bmeChipId == 0x60 ? MISURA_OK : MISURA_SENZA_UMIDITA;
}

bool deciderValuta(const Misura &m);                          // sezione 4
bool linkRichiediWake(MotivoWake motivo, uint32_t seqMisura);  // sezione 5

// Misura, salva e interroga il decider. Anche una misura fallita viene
// salvata con il suo esito: così sul Pi si vede quando il sensore non andava.
void bmeMisuraESalva() {
  Misura m;
  char t[12], h[12], p[12], campi[48];
  const uint64_t istante = oraMs();
  m.esito = bmeMisura(m.t, m.h, m.p);
  formatta(t, sizeof(t), m.t);
  formatta(h, sizeof(h), m.h);
  formatta(p, sizeof(p), m.p);
  snprintf(campi, sizeof(campi), "%u,%s,%s,%s", m.esito, t, h, p);
  m.seq = memoriaSalva('M', istante, campi);
  Serial.printf("Misura %lu: esito %u, %.2f C, %.2f %%, %.2f hPa\n",
                static_cast<unsigned long>(m.seq), m.esito, m.t, m.h, m.p);
  bmeUltimaMisuraMs = millis();
  bmePrimaMisuraFatta = true;
  if (deciderValuta(m)) linkRichiediWake(WAKE_DECIDER, m.seq);
}

void bmeAggiorna() {
  const uint32_t adesso = millis();
  if (!bmePronto && adesso - bmeUltimoTentativoMs >= BME_RIPROVA_MS) bmeInizializza();
  if (!bmePrimaMisuraFatta || adesso - bmeUltimaMisuraMs >= BME_PERIODO_MS) bmeMisuraESalva();
}

void scansionaI2c() {
  Serial.printf("Scansione I2C (SDA=%d SCL=%d)\n", PIN_I2C_SDA, PIN_I2C_SCL);
  int trovati = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() != 0) continue;
    trovati++;
    Serial.printf("  0x%02X risponde, chip ID 0x%02X\n", addr, leggiChipId(addr));
  }
  if (trovati == 0) Serial.println("  nessun dispositivo (con DIAGNOSTICA = 1: comandi p e a)");
}

// ===========================================================================
// 4. DECIDER
// Riceve ogni misura del BME280, appena salvata, e dice se svegliare il Pi.
// È un segnaposto: il machine learning (forecaster e decider) andrà qui dentro
// e il resto del firmware non dovrà cambiare. L'ora, se serve ai gradi-giorno,
// è epochDi(oraMs()).
// ===========================================================================

bool deciderValuta(const Misura &m) {
  if (m.esito != MISURA_OK) return false;  // mai svegliare il Pi su una misura non valida
  return false;
}

// ===========================================================================
// 5. COLLEGAMENTO CON IL PI
//
// WAKE  ESP GPIO42 -> pad J2 di segnale, collegamento diretto. A riposo il pin
//       è un ingresso (alta impedenza); l'impulso porta il pad a massa per
//       200 ms (open-drain basso), come premere il pulsante, e accende il Pi
//       in halt. Il pin non va mai a 3,3 V.
// ALIVE Pi GPIO17 -> ESP: alto mentre il Pi è acceso. Con POWER_OFF_ON_HALT=1
//       torna basso quando l'arresto è finito.
// UART  aperta solo con ALIVE alto. Il Pi fa le domande, l'ESP risponde:
//
//   Pi -> ESP        ESP -> Pi
//   HELLO            INFO,<archivio>,<boot>,<uptime_ms>,<chip_id>,<indirizzo>,
//                        <da_inviare>,<persi>,<flash>,<sd>*CRC
//   TIME,<epoch_s>   OK,TIME*CRC
//   GET,<max>        M,<seq>,<boot>,<eta_ms>,<epoch>,<esito>,<temp>,<umid>,<press>*CRC
//                    W,<seq>,<boot>,<eta_ms>,<epoch>,<motivo>,<esito>,<seq_misura>*CRC
//                    END,<numero_righe>,<ultimo_seq>,<altri>*CRC
//   ACK,<seq>        OK,ACK,<rimasti>*CRC
//
// <eta_ms> è da quanto tempo esiste il record. È vuoto se il record viene da
// un avvio precedente dell'ESP: allora vale <epoch>, se diverso da 0.
// ===========================================================================

static HardwareSerial uartPi(1);  // la UART0 è il monitor USB
static StatoWake statoWake = StatoWake::RIPOSO;
static uint32_t inizioWakeMs = 0;
static uint64_t inizioWakeOraMs = 0;
static MotivoWake motivoWake = WAKE_MANUALE;
static uint32_t misuraWake = 0;  // seq della misura che ha chiesto il wake, 0 se manuale
static bool nessunWake = true;   // nessun wake dall'avvio: la pausa minima non si applica
static bool aliveVecchio = false;
static char riga[UART_RIGA_MAX];
static size_t lunghezzaRiga = 0;

// Riposo (false): ingresso, alta impedenza; il pad J2 resta al livello del Pi
// (pulsante rilasciato).
// Impulso (true): open-drain a livello basso, J2 a massa: è come premere il
// pulsante. Il pin non viene mai portato alto, così l'ESP non spinge tensione
// nel Pi. Tenere J2 a massa a riposo equivale al pulsante sempre premuto, e il
// Pi 5 si spegne dopo l'avvio (vedi more.md).
void impulsoWake(bool attivo) {
  if (attivo) {
    digitalWrite(PIN_WAKE, LOW);  // livello impostato prima di diventare uscita
    pinMode(PIN_WAKE, OUTPUT_OPEN_DRAIN);
    digitalWrite(PIN_WAKE, LOW);
  } else {
    pinMode(PIN_WAKE, INPUT);
  }
}

void inviaRiga(const char *testo) { uartPi.printf("%s*%04X\n", testo, crc16(testo)); }

// Manda al massimo `massimo` record non confermati, dal più vecchio.
void rispondiGet(uint32_t massimo) {
  char testo[RIGA_MAX], uscita[RIGA_MAX], eta[24];
  uint32_t inviati = 0, ultimoVisto = ultimoConfermato;
  bool altri = false;
  for (size_t i = 0; i < numSegmenti && !altri; i++) {
    File f = apriSegmento(segmenti[i].primo);
    if (!f) {
      // Record mai salvati, oppure solo sulla SD che è stata tolta: in questo
      // caso restano sulla SD e si recuperano a mano.
      Serial.printf("Segmento %lu non leggibile, saltato\n", (unsigned long)segmenti[i].primo);
      continue;
    }
    Riga r;
    while (leggiRiga(f, testo, sizeof(testo))) {
      if (!analizzaRiga(testo, r)) {
        Serial.println("Riga rovinata in memoria, saltata");
        continue;
      }
      if (r.seq <= ultimoConfermato) continue;
      if (inviati == massimo) {
        altri = true;
        break;
      }
      eta[0] = '\0';
      if (r.boot == bootId) snprintf(eta, sizeof(eta), "%llu", (unsigned long long)(oraMs() - r.ms));
      snprintf(uscita, sizeof(uscita), "%c,%lu,%08lX,%s,%lu,%s", r.tipo, (unsigned long)r.seq,
               (unsigned long)r.boot, eta, (unsigned long)r.epoch, r.campi);
      inviaRiga(uscita);
      inviati++;
      ultimoVisto = r.seq;
    }
  }
  snprintf(uscita, sizeof(uscita), "END,%lu,%lu,%d", (unsigned long)inviati,
           (unsigned long)ultimoVisto, altri ? 1 : 0);
  inviaRiga(uscita);
  Serial.printf("Inviati al Pi %lu record%s\n", (unsigned long)inviati, altri ? ", ce ne sono altri" : "");
}

void eseguiComandoPi(char *cmd) {
  char testo[RIGA_MAX];

  if (strcmp(cmd, "HELLO") == 0) {
    snprintf(testo, sizeof(testo), "INFO,%08lX,%08lX,%llu,%02X,%02X,%lu,%lu,%d,%d",
             (unsigned long)archivioId, (unsigned long)bootId, (unsigned long long)oraMs(), bmeChipId,
             bmeIndirizzo, (unsigned long)daInviare(), (unsigned long)recordPersi,
             flashPronta ? 1 : 0, sdPronta ? 1 : 0);
    inviaRiga(testo);
  } else if (strncmp(cmd, "TIME,", 5) == 0) {
    const unsigned long epoch = strtoul(cmd + 5, nullptr, 10);
    if (epoch < 1767225600UL) {  // prima del 2026: l'orologio del Pi non è sincronizzato
      inviaRiga("ERR,TIME");
      return;
    }
    epochAllAvvio = epoch - (uint32_t)(oraMs() / 1000);
    inviaRiga("OK,TIME");
  } else if (strncmp(cmd, "GET,", 4) == 0) {
    const uint32_t n = strtoul(cmd + 4, nullptr, 10);
    rispondiGet(n == 0 ? PAGINA_MAX : std::min(n, PAGINA_MAX));
  } else if (strncmp(cmd, "ACK,", 4) == 0) {
    memoriaConferma(strtoul(cmd + 4, nullptr, 10));
    snprintf(testo, sizeof(testo), "OK,ACK,%lu", (unsigned long)daInviare());
    inviaRiga(testo);
  } else if (cmd[0] != '\0') {
    snprintf(testo, sizeof(testo), "ERR,%.60s", cmd);
    inviaRiga(testo);
  }
}

void leggiComandiPi() {
  while (uartPi.available()) {
    const char c = uartPi.read();
    if (c == '\r') continue;
    if (c == '\n') {
      riga[lunghezzaRiga] = '\0';
      eseguiComandoPi(riga);
      lunghezzaRiga = 0;
    } else if (lunghezzaRiga < UART_RIGA_MAX - 1) {
      riga[lunghezzaRiga++] = c;
    } else {
      lunghezzaRiga = 0;  // riga troppo lunga: la scartiamo
    }
  }
}

void apriUart() {
  uartPi.begin(UART_BAUD, SERIAL_8N1, PIN_UART_RX, PIN_UART_TX);
  lunghezzaRiga = 0;
  Serial.println("ALIVE alto: Pi acceso, UART aperta");
}

void chiudiUart() {
  uartPi.end();
  // TX torna un ingresso: una linea TX a riposo è alta e alimenterebbe il Pi
  // spento attraverso il suo RXD.
  pinMode(PIN_UART_TX, INPUT);
  Serial.println("ALIVE basso: Pi spento, UART chiusa");
}

void salvaWake(MotivoWake motivo, EsitoWake esito, uint32_t seqMisura, uint64_t ms) {
  char campi[32];
  snprintf(campi, sizeof(campi), "%u,%u,%lu", motivo, esito, (unsigned long)seqMisura);
  memoriaSalva('W', ms, campi);
}

// Chiede di accendere il Pi. Non fa niente se il Pi è già acceso (un'altra
// pressione di J2 lo spegnerebbe), se c'è già un wake in corso o se l'ultimo
// è troppo recente. Ogni richiesta lascia un record 'W': quelle ignorate
// subito, quelle partite quando si sa se il Pi si è acceso.
bool linkRichiediWake(MotivoWake motivo, uint32_t seqMisura) {
  const uint32_t adesso = millis();
  if (statoWake != StatoWake::RIPOSO ||
      (!nessunWake && adesso - inizioWakeMs < WAKE_PAUSA_MIN_MS)) {
    Serial.println("Wake ignorato: ce n'è uno in corso o troppo recente");
    salvaWake(motivo, WAKE_RAVVICINATO, seqMisura, oraMs());
    return false;
  }
  if (digitalRead(PIN_ALIVE) == HIGH) {
    Serial.println("Wake ignorato: il Pi è già acceso");
    salvaWake(motivo, WAKE_PI_ACCESO, seqMisura, oraMs());
    return false;
  }
  Serial.println("Impulso WAKE");
  impulsoWake(true);
  statoWake = StatoWake::IMPULSO;
  inizioWakeMs = adesso;
  inizioWakeOraMs = oraMs();
  motivoWake = motivo;
  misuraWake = seqMisura;
  nessunWake = false;
  return true;
}

// Macchina a stati del wake: così loop() non resta mai bloccato.
void aggiornaWake(bool alive) {
  const uint32_t trascorso = millis() - inizioWakeMs;
  switch (statoWake) {
    case StatoWake::RIPOSO:
      break;
    case StatoWake::IMPULSO:
      if (trascorso >= WAKE_IMPULSO_MS) {
        impulsoWake(false);
        statoWake = StatoWake::ATTESA_ALIVE;
      }
      break;
    case StatoWake::ATTESA_ALIVE:
      if (alive) {
        salvaWake(motivoWake, WAKE_RIUSCITO, misuraWake, inizioWakeOraMs);
        Serial.printf("Wake riuscito: ALIVE alto dopo %lu ms\n", (unsigned long)trascorso);
        statoWake = StatoWake::RIPOSO;
      } else if (trascorso >= WAKE_ATTESA_ALIVE_MS) {
        salvaWake(motivoWake, WAKE_FALLITO, misuraWake, inizioWakeOraMs);
        Serial.println("Wake fallito: ALIVE ancora basso");
        statoWake = StatoWake::RIPOSO;
      }
      break;
  }
}

void linkAggiorna() {
  const bool alive = digitalRead(PIN_ALIVE) == HIGH;
  if (alive && !aliveVecchio) apriUart();
  if (!alive && aliveVecchio) chiudiUart();
  aliveVecchio = alive;
  aggiornaWake(alive);
  if (alive) leggiComandiPi();
}

// ===========================================================================
// 6. DIAGNOSTICA (compilata solo con DIAGNOSTICA = 1)
// Prove di cablaggio al banco. Alcune sono bloccanti (durano qualche
// secondo): per questo non stanno nel firmware di campo.
// ===========================================================================
#if DIAGNOSTICA

// GPIO liberi su cui cercare il BME280 se non risponde dove ce lo aspettiamo.
// Esclusi: WAKE, ALIVE, UART, connettore camera (4-13, 15-18), USB (19-20),
// PSRAM (35-37), microSD (38-40), UART0 (43-44) e strapping (0, 3, 45, 46).
constexpr int PIN_CANDIDATI[] = {21, 47, 48, 14};

int scansionaSilenziosa() {
  int trovati = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) trovati++;
  }
  return trovati;
}

void ripristinaI2c() {
  Wire.end();
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, I2C_FREQUENZA_HZ);
}

// Il modulo alimentato mantiene alte le linee SDA e SCL.
void diagLineeI2c() {
  Wire.end();
  const int pin[] = {PIN_I2C_SDA, PIN_I2C_SCL};
  const char *nome[] = {"SDA", "SCL"};
  for (int i = 0; i < 2; i++) {
    pinMode(pin[i], INPUT_PULLDOWN);
    delay(5);
    const bool alto = digitalRead(pin[i]) == HIGH;
    Serial.printf("  %s (GPIO%d): %s\n", nome[i], pin[i],
                  alto ? "HIGH, il modulo è collegato e alimentato"
                       : "LOW, filo staccato o modulo non alimentato");
  }
  ripristinaI2c();
}

void diagTutteLeCoppie() {
  int coppie = 0;
  for (int sda : PIN_CANDIDATI) {
    for (int scl : PIN_CANDIDATI) {
      if (sda == scl) continue;
      Wire.end();
      Wire.begin(sda, scl, 100000);
      Wire.setTimeOut(20);
      if (scansionaSilenziosa() > 0) {
        Serial.printf("  qualcosa risponde con SDA=%d SCL=%d\n", sda, scl);
        coppie++;
      }
    }
  }
  if (coppie == 0) Serial.println("  nessuna coppia risponde: controllare alimentazione e massa");
  ripristinaI2c();
}

void diagSeguiAlive(uint32_t durataMs) {
  const uint32_t inizio = millis();
  int vecchio = -1;
  while (millis() - inizio < durataMs) {
    const int livello = digitalRead(PIN_ALIVE);
    if (livello != vecchio) {
      Serial.printf("  t=%5lu ms  ALIVE %s\n", (unsigned long)(millis() - inizio),
                    livello ? "HIGH" : "LOW");
      vecchio = livello;
    }
    delay(100);
  }
}

// Collega la UART del Pi al monitor USB, finché non si scrive '~'.
// Sul Pi: picocom -b 115200 /dev/ttyAMA0
void diagPonteUart() {
  if (!aliveVecchio) uartPi.begin(UART_BAUD, SERIAL_8N1, PIN_UART_RX, PIN_UART_TX);
  Serial.println("  ponte UART attivo, '~' per uscire");
  while (true) {
    while (uartPi.available()) Serial.write(uartPi.read());
    while (Serial.available()) {
      const char c = Serial.read();
      if (c == '~') {
        if (!aliveVecchio) chiudiUart();
        Serial.println("\n  ponte chiuso");
        return;
      }
      uartPi.write(c);
    }
    delay(1);
  }
}

// Formatta la flash, ma solo se non si monta: con la flash sana non fa niente.
// Crea un archivio nuovo, perché i vecchi seq non sono più noti.
void diagRipristinaFlash() {
  if (flashPronta) {
    Serial.println("  la flash è sana, non la tocco");
    return;
  }
  if (!LittleFS.format() || !LittleFS.begin(false)) {
    Serial.println("  formattazione fallita: controllare partitions.csv e Flash Size 16MB");
    return;
  }
  flashPronta = true;
  nvs.putBool("formattata", true);
  LittleFS.mkdir("/bme");
  nuovoArchivio();
  prossimoSeq = 1;
  recordPersi = 0;
  if (sdPronta) sdMonta();
  indicizza();
  Serial.println("  flash formattata, archivio nuovo");
}

void diagAiuto() {
  Serial.println("Diagnostica: p linee I2C, a scansione su tutte le coppie di pin,");
  Serial.println("             l segui ALIVE 20 s, u ponte UART, z ripristina flash guasta");
}

bool eseguiComandoDiagnostica(char c) {
  switch (c) {
    case 'p': diagLineeI2c(); return true;
    case 'a': diagTutteLeCoppie(); return true;
    case 'l': diagSeguiAlive(20000); return true;
    case 'u': diagPonteUart(); return true;
    case 'z': diagRipristinaFlash(); return true;
    default: return false;
  }
}

#endif  // DIAGNOSTICA

// ===========================================================================
// 7. COMANDI DAL MONITOR USB
// ===========================================================================

void stampaStato() {
  Serial.printf("Boot ID %08lX, acceso da %lu s, ora UNIX dal Pi %lu\n", (unsigned long)bootId,
                (unsigned long)(oraMs() / 1000), (unsigned long)epochDi(oraMs()));
  Serial.printf("Pi: %s\n", aliveVecchio ? "acceso (ALIVE alto)" : "spento");
  if (bmePronto) Serial.printf("BME280: indirizzo 0x%02X, chip ID 0x%02X\n", bmeIndirizzo, bmeChipId);
  else Serial.println("BME280: non trovato");
  Serial.printf("Memoria: flash %s, microSD %s, archivio %08lX\n", flashPronta ? "ok" : "NON DISPONIBILE",
                sdPronta ? "ok" : "assente", (unsigned long)archivioId);
  if (flashPronta) {
    Serial.printf("Flash: %u KB usati su %u\n", (unsigned)(LittleFS.usedBytes() / 1024),
                  (unsigned)(LittleFS.totalBytes() / 1024));
  }
  Serial.printf("Record da inviare al Pi: %lu, persi %lu\n", (unsigned long)daInviare(),
                (unsigned long)recordPersi);
}

void stampaAiuto() {
  Serial.println("Comandi: w wake Pi, r misura subito, s stato, i scansione I2C, h aiuto");
#if DIAGNOSTICA
  diagAiuto();
#endif
}

void leggiComandiUsb() {
  while (Serial.available()) {
    const char c = tolower(Serial.read());
#if DIAGNOSTICA
    if (eseguiComandoDiagnostica(c)) continue;
#endif
    switch (c) {
      case 'w': linkRichiediWake(WAKE_MANUALE, 0); break;
      case 'r': bmeMisuraESalva(); break;
      case 's': stampaStato(); break;
      case 'i': scansionaI2c(); break;
      case 'h': stampaAiuto(); break;
      default: break;  // invio, spazi, caratteri sconosciuti
    }
  }
}

// ===========================================================================
// 8. SETUP E LOOP
// ===========================================================================

void setup() {
  Serial.begin(115200);
  delay(500);  // tempo per aprire il monitor

  impulsoWake(false);                  // riposo: J2 in alta impedenza
  pinMode(PIN_ALIVE, INPUT_PULLDOWN);  // basso se il Pi è spento o scollegato
  pinMode(PIN_UART_TX, INPUT);         // TX non pilotato finché il Pi è spento
  do bootId = esp_random(); while (bootId == 0);

  Serial.printf("\nFirmware smart camera%s, boot ID %08lX\n",
                DIAGNOSTICA ? " (DIAGNOSTICA)" : "", (unsigned long)bootId);
  Serial.printf("Pin: WAKE=%d ALIVE=%d UART TX=%d RX=%d I2C SDA=%d SCL=%d\n", PIN_WAKE, PIN_ALIVE,
                PIN_UART_TX, PIN_UART_RX, PIN_I2C_SDA, PIN_I2C_SCL);

  memoriaInizializza();
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, I2C_FREQUENZA_HZ);
  if (!bmeInizializza()) {
    Serial.println("BME280 non trovato, riprovo ogni 10 s");
    scansionaI2c();
  }
  stampaAiuto();
}

void loop() {
  bmeAggiorna();
  memoriaAggiorna();
  linkAggiorna();
  leggiComandiUsb();
  delay(10);
}
