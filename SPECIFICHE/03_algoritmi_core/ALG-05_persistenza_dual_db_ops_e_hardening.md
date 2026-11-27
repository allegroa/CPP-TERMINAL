---
document_id: ALG-05
tipo: ALG
titolo: Persistenza Dual-DB SQLite WAL, SnapshotPublisher, Logging e Ops M6
descrizione: Architettura Dual-DB SQLite (journal FULL + telemetry NORMAL), Online Backup API, TripleBuffer GUI, spdlog async overrun_oldest, AlertService WinHTTP, StandbyLease, Mt5Supervisor e CrashHandler
versione: "2.2"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Core Infrastructure & Ops
ultimo_aggiornamento: 2026-11-24
supersedes: null
dipendenze:
  - ARC-01
  - INT-01
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - src/storage/sqlite_db.hpp
  - src/storage/sqlite_db.cpp
  - src/storage/intent_journal.hpp
  - src/storage/intent_journal.cpp
  - src/storage/persistence_writer.hpp
  - src/storage/persistence_writer.cpp
  - src/core/logger.hpp
  - src/core/logger.cpp
  - src/core/crash_handler.hpp
  - src/core/crash_handler.cpp
  - src/core/triple_buffer.hpp
  - src/core/ui_snapshot.hpp
  - src/core/snapshot_publisher.hpp
  - src/core/snapshot_publisher.cpp
  - src/ops/alert_service.hpp
  - src/ops/alert_service.cpp
  - src/ops/standby_lease.hpp
  - src/ops/standby_lease.cpp
  - src/ops/mt5_supervisor.hpp
  - src/ops/mt5_supervisor.cpp
---

# Persistenza Dual-DB WAL, Telemetry Snapshot e Ops M6 (`ALG-05`)

## 1. Scopo e Confini di Responsabilità

Questo modulo assicura durabilità delle transazioni ordini, telemetria asincrona ad alta frequenza senza stalli, pubblicazione lock-free verso la UI Qt6, alerting HTTPS esterno, prevenzione split-brain in failover e diagnostica post-crash.

> [!IMPORTANT]
> **Vincoli Tassativi di Persistenza & Continuità**:
> 1. **`journal.db` (`synchronous = FULL`, `journal_mode = WAL`, `foreign_keys = ON`)**: ogni creazione/transizione di `client_order_id`, salto COID (`+1000` al riavvio), incremento `epoch` e `kill_switch_latched` DEVE essere persistita in modo durevole prima dell'effetto operativo.
> 2. **Separazione `telemetry.db`**: la scrittura di tick/deal/metriche/alert gira su thread dedicato `PersistenceWriter` con `synchronous = NORMAL` affinché il Core non subisca mai stalli disco.
> 3. **Shutdown Ordinato**: allo spegnimento `SnapshotPublisher::stop()` DEVE precedere `Reconciler::stop_periodic()` -> `Mt5TcpServer::stop()` -> `PersistenceWriter::stop()` -> `IntentJournal::close()`.

---

## 2. Architettura Dual-DB SQLite 3.54.1 e Online Backup

| Database | Modalità Sync & Writer | Schema Tabelle / Contenuto | Garanzie Chiave |
| :--- | :--- | :--- | :--- |
| **`data/journal.db`** | `WAL` + `synchronous=FULL` (Core via `IntentJournal`) | `schema_migrations`, `accounts`, `orders` (29 colonne timing/prezzi/retcode), `order_events`, `engine_state` | Zero perdita intenti su crash OS; allocatore COID con salto `+1000` da `coid_high_water`; `epoch` monotono e `kill_switch_latched`. |
| **`data/telemetry.db`** | `WAL` + `synchronous=NORMAL` (`PersistenceWriter` thread) | `deals`, `positions_snapshot`, `risk_events`, `symbol_specs`, `clock_sync`, `latency_metrics`, `alerts_outbox` | Coda limitata (`16.384` record) in batch non bloccanti con contatori `written_count` / `dropped_count`. |

* **Backup a Caldo Consistente (`backup_to`)**: implementato su entrambi i DB mediante **SQLite Online Backup API (`sqlite3_backup_init`/`step`/`finish`)**, copiando un'immagine consistente e verificabile con `PRAGMA integrity_check = ok` mentre il sistema è in funzione e senza alterare `coid_high_water` né `epoch`.

---

## 3. Pubblicazione UI Lock-Free & Logging Asincrono

### 3.1 `TripleBuffer<UiSnapshot>` e `SnapshotPublisher`

* `TripleBuffer<UiSnapshot>` permette al thread produttore (`SnapshotPublisher`, frequenza configurabile `20–30 Hz`, default `25 Hz`) di pubblicare uno snapshot completo (stato globale, `accounts`, `account_manual_trading`, `positions`, `pendings`, `managed_orders`, `strategies`, istogramma RTT 8 bucket) senza mutex contesi con il thread grafico Qt.

### 3.2 Logging Multi-Sink & JSONL Execution Audit

* `logger.cpp` configura `spdlog` asincrono con overflow policy **`overrun_oldest`** verso:
  1. File di log giornaliero `` `logs/terminal_YYYY-MM-DD.log` ``.
  2. File **JSONL audit ordini** `` `logs/execution_YYYY-MM-DD.jsonl` `` (`log_execution_jsonl`).
  3. **`GuiLogRingBuffer`** circolare in RAM da `20.000` righe con indice monotonico `seq` ed estrazione incrementale `snapshot_since(last_seq, max_rows)` esente da duplicati durante wraparound.

---

## 4. Moduli Operativi e Hardening M6

| Modulo (`src/ops/`, `src/core/`) | Funzionamento & Garanzie |
| :--- | :--- |
| **`AlertService` + `WinHttpTransport`** | Client HTTPS nativo Windows **WinHTTP** (zero dipendenze OpenSSL) con outbox persistente `telemetry.db.alerts_outbox`. Implementa deduplicazione temporale su `alert_key` (`dedup_window_ms = 60000`), retry con backoff esponenziale (`base_backoff_ms * 2^retry`) e stato terminale `FAILED` oltre `max_retries`. |
| **`StandbyLease`** | Gestione lock **Hot-Standby** tramite transazioni atomiche SQLite (`try_acquire`, `renew`, `release`, `is_active_owner`) basata su `owner_id`, scadenza `ttl_ms` e **fencing monotonico `epoch`** per prevenire condizioni di split-brain. |
| **`Mt5Supervisor` + `Win32ProcessRunner`** | Avvio e supervisione processi `terminal64.exe /portable /config:<startup.ini>` via `CreateProcessW`. Legge credenziali proxy/account cifrate via **DPAPI** (`SecretStore`), genera il file INI runtime e gestisce auto-restart watchdog con backoff esponenziale fino a `max_restarts`. |
| **`crash_handler`** | Installa all'avvio (`main_headless`, `main_gui`) `SetUnhandledExceptionFilter` con caricamento dinamico `DbgHelp.dll` (`MiniDumpWriteDump`) per scrivere automaticamente file `` `.dmp` `` diagnostici in `` `logs/` `` ed espone `write_minidump_now()` su comando manuale. |

---

## 5. Contratto di Interfaccia verso UI

Rinvio al contratto condiviso [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md):

| Asse `CTR-01` | ID Pertinenti | Descrizione Sintetica |
| :--- | :--- | :--- |
| Comandi (`CMD`) | `CTR-01-CMD-16` (`Backup/Minidump/Lease/Benchmark`), `CTR-01-CMD-18` (`AlertService WinHTTP`) | Invocazione controllata utility hardening M6 e accodamento/processamento outbox alert |
| Output (`OUT`) / Errori (`ERR`) | `CTR-01-OUT-05`, `CTR-01-OUT-06`, `CTR-01-OUT-08`, `CTR-01-ERR-07..08` | Snapshot `UiSnapshot`, stream log incrementale `seq`, istogramma RTT, contatori outbox e backup |

---

## 6. Criteri di Verifica (`VER`)

* `test_m2_market_storage.cpp`: `PRAGMA` Dual-DB (`FULL`/`NORMAL`, `WAL`, `FK=1`), salto COID `+1000`, `PersistenceWriter` batch.
* `test_m4_ui_core.cpp`: `TripleBuffer` 15k publish, `GuiLogRingBuffer::snapshot_since` > 20k wraparound, `SnapshotPublisher` 30 Hz.
* `test_m6_hardening_ops.cpp`: retry `AlertService` (`TC2`), `StandbyLease` + `Mt5Supervisor` + `write_minidump_now` (`TC6`), soak `20.000` tick + Online Backup WAL con `PRAGMA integrity_check=ok` (`TC7`). Rif. [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md).

---

## 7. Questioni Aperte e Decisioni Rinviate

* Collegamento di `Mt5Supervisor` come demone di avvio automatico opzionale nella modalità headless VPS `app_headless.exe` tramite sezione dedicata in `config/app.json`.
