---
modulo: CPP-TERMINAL-BRIDGE-Glossario
descrizione: Mappatura univoca tra termini di dominio CPP-TERMINAL M0-M8 + ARC-02 (S0-S7), identificatori GOV-01 e simboli/file sorgente C++20 e MQL5
ultimo_aggiornamento: 2026-11-27
---

# Glossario Tecnico di Dominio ↔ Codice Sorgente

Mappatura bidirezionale obbligatoria per mantenere coerenza terminologica tra requisiti in `` `BRIDGE/SPECIFICHE/` ``, codice sorgente in `` `E:\Software\CPP-TERMINAL\` `` e verifiche.

---

## 1. Mappatura Termini e Componenti

| Termine di Dominio | `document_id` Specifica | Entità / File Sorgente Principali | Ruolo / Responsabilità |
| :--- | :---: | :--- | :--- |
| **AccountKey** | `ARC-01`, `INT-02` | `core::AccountKey` (`src/core/types.hpp`) | Chiave `{ server, login }` che identifica univocamente un conto multi-broker |
| **Dual-Chart (`DATA` \| `EXEC`)** | `INT-02` | `BridgeGatewayEA.mq5`, `SessionRegistry` | Separazione fisica dei canali dati e ordini su 2 chart MQL5 per istanza portabile MT5 |
| **FrameHeader 16B (`0x5443`)** | `INT-01` | `protocol::FrameHeader` (`src/protocol/frame.hpp`) | Intestazione binaria little-endian da 16 byte con magic `"TC"`, flag `BINARY`/`CHUNK`/`PRIORITY` e `epoch_lo` |
| **Binary v2 LE** | `INT-01` | `binary_v2.cpp` (`TickV2` 50B, `PlaceOrderV2` 80B) | Codifica binaria compatta senza JSON (`~1,70M fps`, `p99=1.20 us`) |
| **Handshake HMAC-DPAPI** | `INT-01` | `hmac_auth.cpp`, `SecretStore` (`secret_store.cpp`) | Challenge-response RFC 2104 con segreto cifrato via Windows DPAPI |
| **ClockSync NTP** | `INT-01`, `INT-02` | `core::ClockSync` (`clock_sync.cpp`) | Stima offset server-PC a 4 timestamp e istogramma RTT 8 bucket isolato su `Channel::Exec` |
| **Backfill Stitching** | `ALG-01` | `BarBuilder`, `SequentialBackfillJob` (`bar_builder.cpp`, `runtime_m2_wiring.cpp`) | Cucitura lossless per `time_msc` server tra `GET_HISTORY_BARS` e tick live bufferizzati |
| **RiskManager (`R00..R19`)** | `ALG-02` | `risk::RiskManager`, `NewsCalendar`, `position_sizer.hpp` | Gate pre-trade deterministico a 19 regole bloccanti + blackout news locale CSV/JSON (`R19`) |
| **Magic32 (`0x40000000`)** | `ALG-03` | `core::make_managed_magic`, `is_managed_magic` (`types.hpp`) | Namespace riservato a bit 30 attivo per isolare ordini del terminale da EA esterni/manuali |
| **Two-Phase `CMD_ACK` & Dedup** | `INT-02`, `ALG-03` | `OrderManager`, `Files\cpp_term_dedup_<login>.bin` | Conferma ricezione prima di `OrderSendAsync` + ring binario 256 slot + divieto retry cieco su `10012` |
| **Reconciler FNV-1a** | `ALG-03` | `execution::Reconciler` (`reconciler.cpp`) | Scansione ogni `5 s` + match diretto/fuzzy sugli ordini `UNKNOWN` |
| **MultiAccountReplicator** | `ALG-03` | `execution::MultiAccountReplicator` | Copia Master -> Follower con `symbol_map`, scaling su equity e unwind `Proportional`/`FullClose` |
| **IBrokerAdapter & Replay L0–L2** | `ALG-04` | `IBrokerAdapter`, `LiveBrokerAdapter`, `ReplayAdapter` | Interfaccia unica tra Live e simulatore storico bit-identico con hash `FNV-1a` |
| **StrategyHost & EmaAtrStrategy** | `ALG-04` | `StrategyHost`, `IStrategy`, `EmaAtrStrategy` | Motore strategie C++20 con hot-reload JSON a caldo (`enabled=false` default in Live) |
| **StrategyFactory & Catalogo Bot** | `ALG-04`, `UI-02` | `StrategyFactory` (`strategy_factory.cpp`), `LaunchBotDialog` | Registro/factory bot reali con preset preconfigurati, persistenza in `config/app.json` e lancio da GUI/CLI |
| **NightOwlMrStrategy v1.52** | `ALG-04` | `NightOwlMrStrategy` (`night_owl_mr.cpp`) | Bot C++20 mean reversion notturna (`BB + RSI`), Protezione Londra (`08:00 GMT`), filtro venerdì/rollover e circuit breaker |
| **MicroScalperStrategy v1.20** | `ALG-04` | `MicroScalperStrategy` (`micro_scalper.cpp`) | Bot C++20 trend pullback (`EMA 200` slope, `EMA 21`/`BB`, `StochasticIndicator`), Time-Stop multi-barra e chiusura venerdì `20:30 GMT` |
| **Warm-Up Storico** | `ALG-01`, `ALG-04` | `IStrategy::on_warmup_bar`, `StrategyHost::on_backfill_completed` | Alimentazione deterministica degli indicatori sulle barre chiuse da backfill senza emettere ordini live |
| **PerformanceReport** | `ALG-04` | `analytics::compute_performance_metrics`, `write_html_report` | Metriche `Sharpe`, `Sortino`, `SQN`, `Expectancy`, `MFE/MAE` ed export HTML5+SVG scuro |
| **Dual-DB WAL** | `ALG-05` | `IntentJournal` (`journal.db FULL`), `PersistenceWriter` (`telemetry.db NORMAL`) | Persistenza sincrona intenti (`+1000` COID jump) separata da scrittura batch asincrona + Online Backup API |
| **TripleBuffer UiSnapshot** | `ALG-05`, `CTR-01` | `TripleBuffer<UiSnapshot>`, `SnapshotPublisher` | Trasferimento lock-free SPSC a `25 Hz` dal Core alla GUI Qt 6.8.3 |
| **Control Hub J.A.R.V.I.S.** | `UI-01`, `UI-02` | `MainWindow`, `FinancialChartWidget`, `StrategyDockWidget`, `OpsHardeningWidget` | Workspace Qt OpenGL (`kLayoutVersion = 7`, `1640x960`) con dock destro unificato a 3 schede e `AgentTimelineDock` |
| **AlertService WinHTTP** | `ALG-05` | `ops::AlertService`, `WinHttpTransport` (`alert_service.cpp`) | Invio HTTPS nativo Windows con outbox SQLite, deduplica e backoff esponenziale |
| **StandbyLease & Mt5Supervisor** | `ALG-05` | `ops::StandbyLease`, `ops::Mt5Supervisor` | Fencing epoch anti split-brain su SQLite e watchdog processi MT5 portable con DPAPI |
| **MultiAgentScheduler** | `ARC-02`, `ALG-06` | `scheduler::MultiAgentScheduler` (`multi_agent_scheduler.cpp`) | FSM 9 stati per bot, Capital-Cap Gate, arbitraggio deterministico, sospensione e recovery |
| **Slot Lease 2-Fasi** | `ALG-06` | `scheduler::SlotLease`, `journal.db.scheduler_leases` | Prenotazione capitale `SlotReserved -> ActiveInTrade / LockedUnknown` con `C_i` congelato |
| **CapitalLedger (`C_i`)** | `ALG-06` | `scheduler::CapitalLedger`, `journal.db.agent_capital` | Capitale virtuale per bot con compounding `[C_min, C_max]` e cap valuta/direzione G8 |
| **UniverseSelector (FX-20)** | `ALG-06` | `scheduler::UniverseSelector` | Ammissibilità coppie FX-G8 per bot (criteri `U1..U4`) |
| **PromotionEvaluator & efficiency_score** | `ALG-06`, `UI-03` | `scheduler::PromotionEvaluator`, `AgentEfficiency` | Promotion Gate Demo -> Live, Auto-Demotion e rank di efficienza per l'ordinamento UI |
| **SentimentService & AI-Link** | `ALG-06` | `ai::SentimentService`, `ai::AiLinkClient` | Client `WinHTTP` verso Ollama su `PC-109` (`qwen3.8:27b`, fallback `qwen2.5:7b` su `AA-LT`) e canale LAN `WORKER` HMAC/DPAPI, zero Python |
| **AgentTimelineDock** | `UI-03` | `ui::AgentTimelineDock`, `ui::AgentTimelineWidget` | Timeline OpenGL multi-bot ordinata per efficienza decrescente |

---

## 2. Convenzioni di Naming del Codice

* **Moduli Core (`ALG` / `INT`)**: namespace gerarchici `cpp_terminal::{core, protocol, market, risk, execution, strategy, analytics, ops, storage, bridge, scheduler, ai}` (`bot26::*`); divieto assoluto di `#include <Q...>`.
* **Moduli UI (`UI`)**: namespace `cpp_terminal::ui`, eredità da `QWidget` / `QMainWindow` / `QOpenGLWidget` / `QAbstractTableModel`; callback asincrone dal Core marshallate con `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.
* **Identificatori Contratto (`CTR-01-*`)**: ogni comando UI invocato (`CMD`), parametro (`PRM`), dato letto da `UiSnapshot` (`OUT`), stato globale (`STA`) ed errore notificato (`ERR`) rispecchia la nomenclatura definita in [CTR-01](./05_contratti/CTR-01_contratto_core_ui.md).
