#!/usr/bin/env python3
"""Scarica dall'ESP32 le misure del BME280 e le richieste di wake.

L'ESP32 misura il BME280 ogni minuto, anche quando il Pi è spento, e tiene
tutto nella sua memoria (flash e, se c'è, microSD) finché il Pi non lo
scarica. Quando il Pi è acceso, :func:`sync`:

1. manda ``HELLO`` e riceve ``INFO`` (stato dell'ESP, del sensore e della memoria);
2. manda ``TIME`` con l'ora del Pi, che l'ESP salva accanto ai record successivi;
3. manda ``GET,<n>`` e riceve una pagina di record (``M`` misure, ``W``
   richieste di wake), poi ``END``;
4. salva su disco i record nuovi: misure in un CSV dentro ``data/bme280/``,
   wake in ``data/wakes.csv``;
5. solo dopo il salvataggio manda ``ACK``: l'ESP cancella quei record;
6. ripete 3-5 finché ci sono record, entro un limite di tempo.

Se qualcosa va storto prima dell'ACK l'ESP tiene i record e li rimanda; i
doppioni si riconoscono dalla coppia (archivio dell'ESP, numero progressivo).
Il protocollo completo è in ``docs/protocollo-uart.md``.

Si lancia come modulo, dalla cartella raspberry_pi/::

    python3 -m smartcam.esp_link
"""
# Provenienza: scritto da noi. L'apertura della porta usa pySerial
# (https://pyserial.readthedocs.io/en/latest/shortintro.html); il checksum è
# il CRC-16/CCITT della libreria standard (binascii.crc_hqx).

import binascii
import logging
import time
from datetime import datetime, timedelta, timezone
from pathlib import Path

from . import config
from .storage import append_rows, clock_synced, iso, read_tail, utc_now

logger = logging.getLogger(__name__)

# Significato dei codici mandati dall'ESP (enum nel firmware).
STATUS = {
    0: "ok",
    1: "sensore_assente",
    2: "timeout",
    3: "fuori_scala",
    4: "senza_umidita",
}
WAKE_REASON = {0: "decider", 1: "manuale"}
WAKE_RESULT = {0: "riuscito", 1: "fallito", 2: "pi_acceso", 3: "ravvicinato"}

# Colonne comuni: identificano il record e dicono quando è successo.
_COMMON = [
    "esp_store_id",      # archivio dell'ESP: (esp_store_id, seq) è unica
    "seq",               # numero progressivo, continua anche dopo un riavvio dell'ESP
    "esp_boot_id",       # numero casuale scelto dall'ESP a ogni avvio
    "measured_at_utc",   # quando è successo sull'ESP; vuoto se non si può sapere
    "time_source",       # da dove viene measured_at_utc: age, esp_clock, unknown
    "received_at_utc",   # quando il Pi ha ricevuto la riga
    "age_ms",            # età al momento dell'invio; vuota per gli avvii precedenti
    "pi_clock_synced",   # 1 se l'orologio del Pi era sincronizzato con NTP
]
BME280_HEADER = _COMMON + ["status", "temperature_c", "humidity_pct", "pressure_hpa"]
WAKES_HEADER = _COMMON + [
    "reason",            # decider o manuale
    "result",            # riuscito, fallito, pi_acceso, ravvicinato
    "cause_seq",         # misura che ha chiesto il wake; vuoto se manuale
]

# Un'ora prima di questa vuol dire che l'orologio del Pi non è sincronizzato
# (né rete né batteria dell'RTC): in quel caso non la mandiamo all'ESP.
# È solo un controllo grossolano: Raspberry Pi OS (fake-hwclock) all'avvio
# rimette l'ora dell'ultimo spegnimento, quindi un'ora sbagliata ma
# successiva al 2026 passa. Per sapere se fidarsi c'è pi_clock_synced.
MIN_VALID_EPOCH = 1767225600  # 2026-01-01

PAGE_SIZE = 500      # record per GET: circa 3 s di trasmissione
MAX_RETRIES = 3      # pagine consecutive senza progressi prima di rinunciare
HELLO_ATTEMPTS = 3   # HELLO senza INFO prima di rinunciare


class EspError(Exception):
    """L'ESP non risponde o risponde in modo inatteso."""


def parse_line(raw: str) -> list[str] | None:
    """Controlla il CRC e divide la riga nei campi.

    Restituisce ``None`` se la riga è vuota, senza CRC o corrotta.
    """
    line = raw.strip()
    if "*" not in line:
        return None
    text, crc = line.rsplit("*", 1)
    try:
        ok = len(crc) == 4 and int(crc, 16) == binascii.crc_hqx(text.encode("ascii"), 0xFFFF)
    except ValueError:  # CRC non esadecimale o byte non ASCII
        return None
    return text.split(",") if ok else None


def _float_or_none(s: str) -> float | None:
    return float(s) if s else None


def _measured_at(age_ms: int | None, epoch: int, received_at: datetime):
    """Ora del record e da dove viene. Mai un'ora inventata."""
    pi_clock_ok = received_at.timestamp() >= MIN_VALID_EPOCH
    if age_ms is not None and pi_clock_ok:
        return received_at - timedelta(milliseconds=age_ms), "age"
    if epoch >= MIN_VALID_EPOCH:
        return datetime.fromtimestamp(epoch, timezone.utc), "esp_clock"
    return None, "unknown"


def parse_record(fields: list[str], store_id: str, received_at: datetime) -> dict | None:
    """Trasforma una riga M o W in un dizionario con le colonne del CSV.

    Il campo ``kind`` ("M" o "W") dice in quale file va. ``None`` se la riga
    non ha il numero giusto di campi.
    """
    kind = fields[0]
    if (kind, len(fields)) not in (("M", 9), ("W", 8)):
        return None
    age_ms = int(fields[3]) if fields[3] else None
    measured_at, source = _measured_at(age_ms, int(fields[4]), received_at)
    record = {
        "kind": kind,
        "esp_store_id": store_id,
        "seq": int(fields[1]),
        "esp_boot_id": fields[2],
        "measured_at_utc": iso(measured_at),
        "time_source": source,
        "received_at_utc": iso(received_at),
        "age_ms": age_ms,
        "pi_clock_synced": clock_synced(),
    }
    if kind == "M":
        status = int(fields[5])
        record.update({
            "status": STATUS.get(status, f"sconosciuto_{status}"),
            "temperature_c": _float_or_none(fields[6]),
            "humidity_pct": _float_or_none(fields[7]),
            "pressure_hpa": _float_or_none(fields[8]),
        })
    else:
        reason, result = int(fields[5]), int(fields[6])
        record.update({
            "reason": WAKE_REASON.get(reason, f"sconosciuto_{reason}"),
            "result": WAKE_RESULT.get(result, f"sconosciuto_{result}"),
            "cause_seq": int(fields[7]) or None,
        })
    return record


def _read_reply(ser, expected: str) -> list[str]:
    """Legge righe finché ne arriva una valida che inizia con ``expected``."""
    deadline = time.monotonic() + ser.timeout * 2
    while time.monotonic() < deadline:
        raw = ser.readline().decode("ascii", errors="replace")
        if not raw:
            continue
        fields = parse_line(raw)
        if fields is None:
            logger.warning("Riga dall'ESP scartata: %r", raw)
            continue
        if fields[0] == expected:
            return fields
        if fields[0] == "ERR":
            raise EspError(f"l'ESP ha risposto ERR: {fields}")
    raise EspError(f"nessuna risposta {expected} dall'ESP")


def _send(ser, command: str) -> None:
    ser.write((command + "\n").encode("ascii"))


def _bme280_files() -> list[Path]:
    """I file di misure, dal più vecchio al più recente."""
    if not config.BME280_DIR.is_dir():
        return []
    return sorted(config.BME280_DIR.glob("*.csv"), key=lambda p: (p.stat().st_mtime, p.name))


def _saved_keys() -> set[tuple[str, int]]:
    """Coppie (archivio, seq) già salvate di recente.

    Possono tornare solo record mai confermati, cioè delle ultime pagine:
    bastano gli ultimi file. Non basta il seq più alto, perché dopo una riga
    corrotta l'ESP rimanda quella e le successive, già salvate.
    """
    keys = set()
    for path in [*_bme280_files()[-10:], config.WAKES_CSV]:
        for row in read_tail(path):
            try:
                keys.add((row["esp_store_id"], int(row["seq"])))
            except (KeyError, TypeError, ValueError):
                continue
    return keys


def _read_page(ser, store_id: str) -> tuple[list[dict], int | None, bool, bool]:
    """Chiede una pagina. Restituisce record, seq da confermare, se ce ne sono
    altri e se qualche riga è arrivata rovinata."""
    _send(ser, f"GET,{PAGE_SIZE}")
    records, ack_seq, broken = [], None, False
    while True:
        raw = ser.readline().decode("ascii", errors="replace")
        if not raw:
            if not records and not broken:
                raise EspError("timeout durante GET")
            # L'ESP ha smesso di mandare righe ma END non è arrivato (o è
            # arrivato rovinato): non sappiamo se manca qualcosa, quindi non
            # confermiamo niente e la pagina verrà richiesta. I record arrivati
            # si salvano comunque: i doppioni si scartano con (archivio, seq).
            logger.warning("END non ricevuto: la pagina verrà richiesta di nuovo")
            return records, None, True, True
        fields = parse_line(raw)
        if fields is not None and fields[0] == "END" and len(fields) == 4:
            break
        try:
            record = parse_record(fields, store_id, utc_now()) if fields else None
        except ValueError:  # CRC giusto ma numeri malformati
            record = None
        if record is None:
            # Da qui in poi non confermiamo niente: la riga persa resta
            # nell'ESP e arriverà con la prossima richiesta.
            logger.warning("Riga corrotta durante GET: %r", raw)
            broken = True
            continue
        records.append(record)
        if not broken:
            ack_seq = record["seq"]
    # END,<numero_righe>,<ultimo_seq>,<altri>
    if not broken and len(records) != int(fields[1]):
        # Manca una riga intera e non sappiamo quale: non confermiamo niente.
        logger.warning("Ricevuti %d record su %s", len(records), fields[1])
        broken, ack_seq = True, None
    return records, ack_seq, fields[3] == "1", broken


def sync(dest: Path | None = None, port: str = config.ESP_PORT,
         baudrate: int = config.ESP_BAUD, timeout_s: float = 2.0,
         budget_s: float = config.ESP_SYNC_BUDGET) -> dict:
    """Scarica i record dall'ESP, li salva e conferma la ricezione.

    Args:
        dest: CSV in cui accodare le misure; se manca se ne crea uno nuovo.
        budget_s: dopo questo tempo non si chiedono altre pagine; quello che
            resta arriva la volta dopo.

    Returns:
        Un dizionario con ``info`` (risposta a HELLO), ``received`` (righe
        valide), ``saved`` (righe nuove scritte nei CSV), ``acked`` (ultimo
        seq confermato), ``remaining`` (True se l'ESP ha altri record), ``file``
        (CSV delle misure, None se non ne sono arrivate di nuove), ``records``
        (i record ricevuti, per seq) ed ``error`` (None se è andato tutto bene).
    """
    result = {"info": None, "received": 0, "saved": 0, "acked": None, "remaining": False,
              "file": None, "records": {}, "error": None}
    if dest is None:
        dest = config.BME280_DIR / f"{utc_now().strftime('%Y%m%dT%H%M%S_%f')[:-3]}Z.csv"
    started = time.monotonic()
    try:
        import serial  # import qui: il resto del modulo si usa anche senza pyserial

        with serial.Serial(port, baudrate=baudrate, timeout=timeout_s) as ser:
            # L'ESP apre la UART appena ALIVE sale, quando il TX del Pi non è
            # ancora configurato: i byte spuri del boot restano nel suo buffer e
            # il primo HELLO arriverebbe come "<spazzatura>HELLO" (risposta ERR).
            # Un "\n" chiude quella riga; la sua risposta la buttiamo.
            _send(ser, "")
            time.sleep(0.3)
            ser.reset_input_buffer()

            for attempt in range(1, HELLO_ATTEMPTS + 1):
                _send(ser, "HELLO")
                try:
                    info = _read_reply(ser, "INFO")
                    break
                except EspError as exc:
                    if attempt == HELLO_ATTEMPTS:
                        raise
                    logger.warning("HELLO fallito (%s), riprovo", exc)
                    ser.reset_input_buffer()
            result["info"] = dict(zip(
                ["esp_store_id", "esp_boot_id", "uptime_ms", "chip_id", "i2c_address",
                 "buffered", "lost", "flash_ok", "sd_ok"],
                info[1:],
            ))
            logger.info("ESP: %s", result["info"])
            if result["info"].get("lost", "0") != "0":
                logger.warning("L'ESP ha perso %s record", result["info"]["lost"])
            store_id = result["info"]["esp_store_id"]

            now = time.time()
            if now >= MIN_VALID_EPOCH:
                _send(ser, f"TIME,{int(now)}")
                _read_reply(ser, "OK")
            else:
                logger.warning("Orologio del Pi non sincronizzato: TIME non inviato")

            saved, failures = _saved_keys(), 0
            while True:
                records, ack_seq, more, broken = _read_page(ser, store_id)
                result["remaining"] = more or broken
                new = []
                for r in records:
                    result["records"][r["seq"]] = r
                    if (store_id, r["seq"]) not in saved:
                        saved.add((store_id, r["seq"]))
                        new.append(r)
                result["received"] = len(result["records"])
                # Prima su disco (append_rows fa fsync), poi l'ACK.
                n = append_rows(dest, BME280_HEADER,
                                [_without_kind(r) for r in new if r["kind"] == "M"])
                if n:
                    result["file"] = dest
                result["saved"] += n + append_rows(
                    config.WAKES_CSV, WAKES_HEADER,
                    [_without_kind(r) for r in new if r["kind"] == "W"])

                if ack_seq is not None:
                    _send(ser, f"ACK,{ack_seq}")
                    _read_reply(ser, "OK")
                    result["acked"] = ack_seq
                failures = failures + 1 if ack_seq is None and broken else 0
                if not result["remaining"]:
                    break
                if failures >= MAX_RETRIES:
                    raise EspError("troppe righe corrotte di fila")
                if time.monotonic() - started > budget_s:
                    logger.warning("Tempo scaduto: il resto arriverà al prossimo scambio")
                    break
    except Exception as exc:  # porta assente, ESP muta, errore di scrittura...
        result["error"] = f"{type(exc).__name__}: {exc}"
        logger.error("Sync con l'ESP fallito: %s", result["error"])
    return result


def _without_kind(record: dict) -> dict:
    return {k: v for k, v in record.items() if k != "kind"}


def latest_measurement(result: dict | None = None) -> dict | None:
    """L'ultima misura: quella dello scambio, altrimenti l'ultima salvata su disco."""
    received = [r for r in (result or {}).get("records", {}).values() if r["kind"] == "M"]
    if received:
        return max(received, key=lambda r: r["seq"])
    for path in reversed(_bme280_files()):
        rows = read_tail(path, max_bytes=16 * 1024)
        if rows:
            return rows[-1]
    return None


def wake_of_this_boot(result: dict | None, uptime_s: float) -> dict | None:
    """Il wake che ha acceso il Pi per questo avvio, o None.

    È l'ultimo wake riuscito dello scambio, ma solo se è di poco precedente
    all'avvio di Linux (30 s di margine per il bootloader): se il Pi è stato
    acceso dal pulsante non gli attribuiamo un wake vecchio.
    """
    wakes = [r for r in (result or {}).get("records", {}).values()
             if r["kind"] == "W" and r["result"] == "riuscito" and r["age_ms"] is not None
             and (utc_now() - datetime.fromisoformat(r["received_at_utc"])).total_seconds()
             + r["age_ms"] / 1000 <= uptime_s + 30]
    return max(wakes, key=lambda r: r["seq"]) if wakes else None


def main() -> int:
    logging.basicConfig(format="%(asctime)s [%(levelname)s] %(message)s", level=logging.INFO)
    result = sync()
    print({k: v for k, v in result.items() if k != "records"})
    return 0 if result["error"] is None else 1


if __name__ == "__main__":
    raise SystemExit(main())
