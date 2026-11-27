---
modulo: CPP-TERMINAL-BRIDGE-RevisioneCriticita
descrizione: Registro cronologico e strutturato delle criticità rilevate e risolte durante M0-M6 e degli aspetti operativi residui pre-Live
ultimo_aggiornamento: 2026-11-27
---

# Registro delle Criticità e Decisioni Trasversali

Questo registro documenta le anomalie emerse durante l'implementazione live M0–M6 e la loro risoluzione strutturale recepita nei documenti `APPROVED`.

---

## 1. Riepilogo Criticità

| ID | Priorità | Ambito | Argomento | Stato |
| :--- | :---: | :---: | :--- | :--- |
| `CRIT-001` | Critica | `INT-02` | Tempesta riconnessioni MQL5 da underflow `ulong` e trigger `failsafe` prematuro | `Recepita` |
| `CRIT-002` | Alta | `INT-01 ↔ ARC-01` | Bind duplicato porta `26500` su Windows (`SO_REUSEADDR`) e perdita path config relativo | `Recepita` |
| `CRIT-003` | Alta | `INT-02 ↔ ALG-01` | Inquinamento RTT `p99` (`~5991 ms`) durante backfill simultaneo su `DATA` | `Recepita` |
| `CRIT-004` | Critica | `ALG-03 ↔ INT-02` | Rischio deadlock mutex su `OrderManager::send_command` e ordine campi `HandleGetCmdStatus` | `Recepita` |
| `CRIT-005` | Media | `UI-01 ↔ UI-02` | Clipping orizzontale pannello Strategy/Ops e soppressione carattere `&` nei titoli Qt | `Recepita` |
| `CRIT-006` | Alta | `VER-01 ↔ PLAN-01` | Qualifica operativa live su Demo continua prima dello sblocco `allow_live_trading: true` | `Aperta` |

---

## 2. Schede di Dettaglio

### `CRIT-001` — Tempesta Riconnessioni MQL5 & Underflow `GetTickCount64()`

* **Priorità**: `Critica` · **Stato**: `Recepita`
* **Problema**: sottrazioni dirette fra timestamp `ulong` prima del campionamento post-I/O generavano wrap a `~2^64 ms`, causando riconnessioni ~4 volte/sec su `TickmillEU-Live` ed esposizione al trigger prematuro del failsafe.
* **Risoluzione**: introdotta helper `ElapsedMs(now_ms, past_ms)` safe, campionamento `post_rx_ms` dopo `ProcessIncomingFrames()`, guardia handshake `!g_authenticated` (`5000 ms`) e check `!SocketIsConnected(sock)` in `Protocol.mqh` (recepita in [INT-02](./02_hardware_interfacce/INT-02_gateway_mql5_dual_chart.md)).

### `CRIT-002` — Bind Multiplo Silenzioso su Porta `26500` (`SO_REUSEADDR`)

* **Priorità**: `Alta` · **Stato**: `Recepita`
* **Problema**: due istanze `app_gui.exe` potevano mettersi entrambe in ascolto su `127.0.0.1:26500` su Windows, causando hijacking delle connessioni MT5 verso processi demone residui.
* **Risoluzione**: sostituito `reuse_address(true)` con `SO_EXCLUSIVEADDRUSE` su `_WIN32` in `Mt5TcpServer`, popup `QMessageBox::warning` in caso di porta occupata e `resolve_default_config_path()` relativo all'eseguibile (recepita in [INT-01](./02_hardware_interfacce/INT-01_protocollo_wire_e_sicurezza_bridge.md) e [CTR-01](./05_contratti/CTR-01_contratto_core_ui.md)).

### `CRIT-003` — Inquinamento RTT Esecutivo & Timeout Backfill Simultanei

* **Priorità**: `Alta` · **Stato**: `Recepita`
* **Problema**: `GET_HISTORY_BARS` lanciati in parallelo per 4 simboli saturavano il canale `DATA`, alzando l'RTT `p99` riportato in `Account Manager` e provocando timeout su `EURUSD`.
* **Risoluzione**: campionamento `ClockSync` isolato prioritariamente su `Channel::Exec` e serializzazione del bootstrap storico tramite `SequentialBackfillJob` (1 simbolo per volta) (recepita in [INT-02](./02_hardware_interfacce/INT-02_gateway_mql5_dual_chart.md) e [ALG-01](./03_algoritmi_core/ALG-01_market_data_bar_builder_e_indicatori.md)).

### `CRIT-004` — Deadlock `OrderManager` & Ordine Argomenti `HandleGetCmdStatus`

* **Priorità**: `Critica` · **Stato**: `Recepita`
* **Problema**: invocare `server_.send_command()` mantenendo `mutex_` bloccato poteva generare deadlock su callback sincrone di errore socket; inoltre `HandleGetCmdStatus` in MQL5 passava `(deal_ticket, position_id)` invertiti.
* **Risoluzione**: rilascio sistematico di `mutex_` prima di `send_command()`, allineamento argomenti `(order_ticket, deal_ticket, position_id)` e verifica con suite fault-injection Dual-EA `test_m3_execution_risk.cpp` (recepita in [ALG-03](./03_algoritmi_core/ALG-03_execution_engine_reconciler_e_replicatore.md) e [INT-02](./02_hardware_interfacce/INT-02_gateway_mql5_dual_chart.md)).

### `CRIT-005` — Layout Control Hub Schiacciato, Clipping & Mnemonici `&` Qt

* **Priorità**: `Media` · **Stato**: `Recepita`
* **Problema**: il pannello `StrategyDock` impilato sotto `Telemetria` in 315px subiva clipping orizzontale e nascondeva le utility M6; il carattere `&` singolo nei titoli dock veniva soppresso da Qt.
* **Risoluzione**: creato Dock Destro Unificato a 3 tab (`CONTROL HUB — M5/M6 / TELEMETRIA`, 445 px), `QScrollArea` con `ScrollBarAlwaysOff` e `setMinimumWidth(0)`, rimosso `&`, `kLayoutVersion = 6`, finestra `1640x960` verificata visivamente via `--capture-ui` (recepita in [UI-01](./04_interfaccia_utente/UI-01_shell_jarvis_chart_opengl_e_blotter.md) e [UI-02](./04_interfaccia_utente/UI-02_control_hub_strategy_e_ops_m6.md)).

### `CRIT-006` — Qualifica End-to-End Live su Conto Demo Pre-Produzione Reale

* **Priorità**: `Alta` · **Stato**: `Aperta`
* **Problema**: tutti i test automatizzati (`97/97` su `M0–M8` + `S1–S7`) includono bridge TCP locale simulato Dual-EA, mentre il rilascio in produzione reale richiede una sessione continua con il terminale `TickmillEU-Demo` connesso e test reale dell'endpoint HTTPS `AlertService`.
* **Piano di Chiusura**: tracciato nella checklist operativa di [VER-01](./07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md) e [PLAN-01](./08_piani_e_manuali/PLAN-01_stato_milestone_m0_m6_e_roadmap_fase2.md); nel frattempo `allow_live_trading: false` garantisce protezione totale sui fondi Live.
