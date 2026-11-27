---
document_id: UI-02
tipo: UI
titolo: Control Hub Destro Unificato (Strategy Bot Launcher / Replay L2, Ops M6 e Telemetria)
descrizione: Specifiche del pannello laterale destro a 3 schede (STRATEGY / REPLAY con Bot Launcher modale, OPS / HARDENING M6, TELEMETRIA ENGINE), KPI Card Analytics, News R19 e controlli hardening
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: UI Desktop Qt6
ultimo_aggiornamento: 2026-11-25
supersedes: null
dipendenze:
  - ARC-01
  - UI-01
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - src/ui/strategy_dock_widget.hpp
  - src/ui/strategy_dock_widget.cpp
  - src/ui/launch_bot_dialog.hpp
  - src/ui/launch_bot_dialog.cpp
  - src/ui/ops_hardening_widget.hpp
  - src/ui/ops_hardening_widget.cpp
  - src/ui/main_window.cpp
  - resources/jarvis_theme.qss
  - src/app/main_gui.cpp
---

# Control Hub Destro Unificato M5/M6 e Telemetria (`UI-02`)

## 1. Scopo e Architettura Anti-Clipping

Il **Control Hub Destro** (`ControlHubDock`, titolo visibile `"CONTROL HUB — M5/M6 / TELEMETRIA"`, larghezza target `~445 px`) unifica in un `QTabWidget` a 3 schede tutte le funzionalità introdotte in M5 (Strategy SDK, Replay L2 e Analytics) e M6 (Backup WAL, Minidump, StandbyLease, Benchmark, News R19, AlertService), affiancate alla tabella di stato engine a 15 righe.

> [!IMPORTANT]
> **Vincoli Tassativi Anti-Clipping e Layout Responsive**:
> 1. I pannelli `StrategyDockWidget` e `OpsHardeningWidget` DEVONO essere ospitati dentro `QScrollArea` con `setWidgetResizable(true)`, `Qt::ScrollBarAlwaysOff` orizzontale e `content->setMinimumWidth(0)` affinché non si verifichi alcun taglio di pulsanti o KPI Card in colonna destra.
> 2. Ogni controllo visivo DEVE delegare l'esecuzione ai corrispondenti moduli `ALG-02`/`ALG-04`/`ALG-05` tramite il contratto [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md) senza mai bloccare l'UI durante operazioni pesanti.
> 3. I titoli dei tab e dei dock NON DEVONO contenere il carattere `&` singolo.

---

## 2. Scheda 0 — `STRATEGY / REPLAY` (`StrategyDockWidget` & `LaunchBotDialog`)

* **Tabella Bot Registrati (`StrategyHost`)**: mostra `ID`, `Bot` (etichetta/nome + tooltip con `type_key`, `account`, `warmup_bars_fed` e hint doppio click), `Sym/TF`, `Stato` (`ATTIVA` / `FERMA`), numero trade, `WR %`, `P&L`. Facendo **doppio click su una riga**, si apre `LaunchBotDialog` precompilato in modalità modifica (ID bloccato) per aggiornare tipo, account, simbolo, timeframe, etichetta, stato o parametri con `StrategyHost::update_strategy()`, eventuale ri-backfill automatico e salvataggio su `config/app.json`. Tutti i bot caricati da `config/app.json` partono con lo stato configurato (default iniziale `FERMA`).
* **Bot Launcher & Lifecycle (`+ NUOVO BOT`, `RIMUOVI`, `CHIUDI POS`, `SALVA CONFIG`)**:
  * **`+ NUOVO BOT`**: apre il dialog modale `LaunchBotDialog` con selettori: **Tipo Bot** (da `StrategyFactory::catalog()`), **Preset** (popola automaticamente simbolo, timeframe e JSON parametri), **Account** (configurati + live + wildcard), **Simbolo**, **Timeframe** (`M1..D1`), **Strategy ID** (`1..1023`, precompilato con il primo ID libero e avviso se assente da `managed_strategy_ids`), **Etichetta**, editor JSON e checkbox `Attiva subito` (deselezionata di default). Alla conferma registra il bot su `StrategyHost` e avvia `ensure_and_backfill_strategy_stream()` per backfill e warm-up.
  * **`RIMUOVI`**: rimuove il bot selezionato tramite `unregister_strategy()` previa conferma (con opzione chiusura posizioni aperte del bot) ed esegue auto-persistenza su `config/app.json`.
  * **`CHIUDI POS`**: invia `close_strategy_positions()` isolato sul solo `strategy_id` selezionato (`magic32 0x40000000`).
  * **`SALVA CONFIG`**: forza la persistenza atomica della lista bot corrente in `config/app.json` (`save_strategies_to_config_file()`); ogni operazione di lancio, rimozione, abilitazione/disabilitazione, hot-reload e caricamento `.set/.json` persiste inoltre automaticamente quando non in `--smoke-test`.
* **Controlli Replay Deterministico Polimorfico**:
  * Combo selettore fedeltà **`L0 Basic` | `L1 Lat+Slip` | `L2 Broker`**.
  * Combo numero barre **`120` | `180` | `250` | `500`**.
  * Selettore sorgente **`CSV...` / `Sintetico`**: permette di testare su CSV storico tick/M1 reale o serie sintetica adattata a `selected.timeframe` e `SymbolSpec` (`EURUSD`/`GBPUSD`/`XAUUSD`).
  * Pulsanti **`ESEGUI REPLAY`** (istanzia tramite `StrategyFactory::create()` il tipo del bot selezionato con i parametri nell'editor JSON, esegue doppio run deterministico e popola le 8 KPI Card) e **`REPORT HTML`** (genera report HTML5+SVG autonomo e lo apre via `QDesktopServices::openUrl`).
* **Griglia `2x4` di `#KpiCard` Analytics**:

| Card | KPI Mostrati | Origine |
| :---: | :--- | :--- |
| `0` | `NET P&L` | `ReplayReport::net_pnl` |
| `1` | `WR / PF` | `win_rate_pct` + `profit_factor` |
| `2` | `MAX DD%` | `PerformanceMetrics::max_drawdown_pct` |
| `3` | `SHARPE / SQN` | `sharpe_ratio` + `sqn` |
| `4` | `SORTINO` | `PerformanceMetrics::sortino_ratio` |
| `5` | `MFE / MAE` | `max_favorable_excursion` / `max_adverse_excursion` |
| `6` | `FILL / REJ` | `orders_filled` / `orders_rejected` |
| `7` | `HASH FNV1A` | `deterministic_hash` (16 cifre hex `0x...`) |

* **Gestione Live & Hot-Reload**: pulsante **`ABILITA / DISABILITA`** ed editor JSON (`QPlainTextEdit`) con **`APPLICA HOT-RELOAD`**, **`CARICA (.set/.json)`** (importa preset MT5 `.set` UTF-8/UTF-16 o `.json` ed esegue hot-reload immediato) ed **`ESPORTA`** (salva il JSON corrente su file), validati da `IStrategy::validate_params()`. Anche `LaunchBotDialog` include **`CARICA DA FILE (.set/.json)`** per importare un preset prima del lancio.

---

## 3. Scheda 1 — `OPS / HARDENING M6` (`OpsHardeningWidget`)

1. **Resilienza Dual-DB, CrashDump & Hot-Standby**:
   * **`BACKUP WAL`**: esegue Online Backup API di `journal.db` e `telemetry.db` con verifica `PRAGMA integrity_check=ok` e stato visuale dimensioni.
   * **`MINIDUMP .DMP`**: genera snapshot diagnostico immediato via `crash_handler::write_minidump_now()` nella cartella `` `logs/` ``.
   * **`LEASE EPOCH`**: verifica/acquisisce lease SQLite tramite `StandbyLease::try_acquire` e mostra `owner_id`, `epoch` e `ttl`.
2. **Benchmark Microsecondi Integrato (`ESEGUI BENCH`)**:
   * Esegue mini-benchmark locale e aggiorna **4 KPI Card**: Throughput `Binary v2` (`fps`), Latenze `Binary v2` (`p50/p99 us`), Throughput `Replay L2` (`tps`) e `Hash L2`.
3. **Calendario News Blackout (`R19`)**:
   * Pulsanti `CARICA CSV/JSON`, `+ AGGIUNGI TEST` (evento ad alto impatto imminente sulla finestra server), `SVUOTA` + `QTableWidget` eventi attivi; emette `newsCountChanged(int)` per aggiornare il badge `NEWS R19: N` nella Top Bar.
4. **AlertService WinHTTP & Outbox SQLite**:
   * Input URL Webhook HTTPS + checkbox abilitazione + pulsanti `ACCODA ALERT` e `PROCESSA OUTBOX` con contatori live (`PENDING / SENT / FAILED`).

---

## 4. Scheda 2 — `TELEMETRIA ENGINE` (15 Righe Live)

| Riga | Sottosistema Visualizzato | Dato Esposto |
| :---: | :--- | :--- |
| `0..5` | `Core C++20`, `Bridge TCP Asio`, `Auth DPAPI + HMAC`, `Dual-DB SQLite WAL`, `Magic32 Namespace`, `Live Guardrail` | Stato statico configurazione / sicurezza |
| `6..12` | `Epoch Journal`, `Specs Cache (M2)`, `Ticks / Barre M2`, `Telemetry DB Scritti`, `Kill Switch`, `Ordini / Drift M3`, `Snapshot M4 (Hz/Seq)` | Valori dinamici aggiornati a `25 Hz` da `UiSnapshot` |
| `13..14` | `Binary v2 LE`, `Ops M6 / Guardrail` | Stato protocollo compatto v2 e moduli hardening attivi |

---

## 5. Supporto CLI Ispezione & Cattura Visiva (`main_gui.cpp`)

* `--capture-ui <path.png>`: avvia la finestra reale (`1640x960`), attende il rendering OpenGL composito e salva screenshot completo (`capture_window_with_gl()`) uscendo con exit code `0`.
* `--hub-tab <0|1|2>`: seleziona automaticamente all'avvio la scheda del Control Hub desiderata (`0 = STRATEGY / REPLAY`, `1 = OPS / HARDENING M6`, `2 = TELEMETRIA ENGINE`).

---

## 6. Binding verso Core/Algoritmo

| Scheda / Controllo `UI-02` | ID Contratto (`CTR-01`) |
| :--- | :--- |
| Tab 0: Tabella strategie, `ABILITA/DISABILITA`, `APPLICA HOT-RELOAD`, editor JSON | `CTR-01-CMD-12..13`, `CTR-01-PRM-07`, `CTR-01-OUT-07`, `CTR-01-ERR-06` |
| Tab 0: Bot Launcher (`+ NUOVO BOT`, doppio click modifica, `RIMUOVI`, `CHIUDI POS`, `SALVA CONFIG`) | `CTR-01-CMD-19..22`, `CTR-01-CMD-24`, `CTR-01-PRM-13`, `CTR-01-OUT-07`, `CTR-01-ERR-06` |
| Tab 0: Import/Export Parametri (`CARICA (.set/.json)`, `ESPORTA`, `CARICA DA FILE`) | `CTR-01-CMD-23`, `CTR-01-PRM-07`, `CTR-01-ERR-06` |
| Tab 0: `L0/L1/L2`, `120..500`, `CSV...`, `ESEGUI REPLAY`, `REPORT HTML`, 8 KPI Card | `CTR-01-CMD-14..15`, `CTR-01-PRM-05..06`, `CTR-01-PRM-14`, `CTR-01-OUT-07` |
| Tab 1: `BACKUP WAL`, `MINIDUMP .DMP`, `LEASE EPOCH`, `ESEGUI BENCH` (4 KPI Card) | `CTR-01-CMD-16`, `CTR-01-OUT-09`, `CTR-01-ERR-07` |
| Tab 1: `NewsCalendar R19` + `newsCountChanged` | `CTR-01-CMD-17`, `CTR-01-PRM-11`, `CTR-01-OUT-10` |
| Tab 1: `AlertService WinHTTP` (`ACCODA ALERT`, `PROCESSA OUTBOX`) | `CTR-01-CMD-18`, `CTR-01-PRM-12`, `CTR-01-OUT-10`, `CTR-01-ERR-08` |
| Tab 2: `TELEMETRIA ENGINE` (15 righe) | `CTR-01-OUT-08` |

---

## 7. Criteri di Verifica (`VER`)

* Verifica visiva diretta via `app_gui.exe --capture-ui ... --hub-tab 0` e `--hub-tab 1` con zero clipping orizzontale su `1640x960` in preset Release (rif. [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md)).

---

## 8. Questioni Aperte e Decisioni Rinviate

* Aggiunta di un'eventuale Scheda 3 nel Control Hub per la configurazione visuale live delle rotte `MultiAccountReplicator`.
