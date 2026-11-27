---
document_id: PLAN-03
tipo: PLAN
titolo: Piano Atomico di Sviluppo dello Scheduler Multi-Agent ARC-02 (100% C++20, Zero Python)
descrizione: Sequenza esecutiva a 8 milestone atomiche (S0-S7) per progettare, implementare e qualificare MultiAgentScheduler, CapitalLedger, PromotionEvaluator, SentimentService WinHTTP, Bridge 20 simboli e AgentTimelineDock OpenGL prima dei 20 bot (PLAN-02), con matrice allocazione modelli AI (sviluppo e runtime AA-LT).
versione: "1.4"
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: N/A
owner: Architettura Software
ultimo_aggiornamento: 2026-11-27
supersedes: "PLAN-03 v1.2"
dipendenze:
  - ARC-01
  - ARC-02
  - ALG-01
  - ALG-02
  - ALG-03
  - ALG-04
  - ALG-05
  - UI-01
  - UI-02
  - CTR-01
relazioni_core_ui: []
src_reference:
  - CMakeLists.txt
  - config/app.json
  - src/core/config.hpp
  - src/core/ui_snapshot.hpp
  - src/strategy/strategy_host.hpp
  - src/storage/intent_journal.hpp
  - src/storage/persistence_writer.hpp
  - src/bridge/replay_adapter.hpp
  - mql5/BridgeGatewayEA.mq5
---

# Piano Atomico di Sviluppo dello Scheduler `ARC-02` (`PLAN-03`)

## 1. Scopo, Ordine di Dipendenza e Vincolo Zero Python

Questo piano definisce i passi atomici (`S0..S7`) per progettare, implementare e qualificare il motore multi-agent descritto in [ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) prima di avviare l'espansione dei 20 nuovi bot tracciata in [PLAN-02](./PLAN-02_catalogo_20_bot_e_piano_sviluppo.md).

> [!IMPORTANT]
> **Vincoli Non Negoziabili di Implementazione**:
> 1. **Zero Python (D13)**: 100% **C++20** (`/std:c++20 /W4 /fp:precise`, MSVC x64 + Qt 6.8.3 solo in `UI`) e **MQL5** lato `BridgeGatewayEA`. È vietato introdurre script, demoni o bridge Python in qualsiasi componente (`SentimentService`, `AI-Link`, `ONNX`, ottimizzazione).
> 2. **Core 100% Qt-Free & Deterministico**: `src/scheduler/` e `src/ai/` NON DEVONO contenere `#include <Q...>` né iterare `std::unordered_*`; la simulazione su `ReplayAdapter L2` DEVE produrre hash `FNV-1a` bit-identico tra run e preset `debug-x64` / `release-x64`.
> 3. **Autorità `RiskManager` (`R00..R19`) & Incolumità Posizioni Aperte**: lo scheduler governa solo nuovi `OpenIntent`; `Modify`, `Break-Even`, `Trailing`, `Time-Stop` e `Close` su posizioni già aperte bypassano lo scheduler.
> 4. **Sequenza Bloccante**: ogni milestone ha un gate eseguibile (`ctest` / `MetaEditor64` / `--capture-ui`) bloccante per la successiva; la progettazione e codifica dei 20 bot (`PLAN-02`) inizia solo a qualifica `SW_VERIFIED` completata di `S0..S7`.

---

## 2. Mappa Dipendenze e Panoramica Milestone (`S0..S7`)

| Milestone | Dominio | Dipende da | Modello AI Consigliato | Deliverable Principali | Gate Bloccante |
| :---: | :--- | :---: | :--- | :--- | :--- |
| **`S0`** | Governance `GOV-01` | — | **High-Reasoning** (`Gemini High/Pro` · `Claude Opus`) | Chiusura 7 punti `ARC-02` Sez. 9, `ALG-06`, `UI-03`, `CTR-01`, `GLOSSARIO`, `ARC-02 -> APPROVED` | `lint_specs.py --strict --check-index` (`0` err/warn sui doc coinvolti) |
| **`S1`** | Dati, Config & Dual-DB | `S0` | **Fast Coding** (`Claude Sonnet` · `Gemini Flash/Pro` · `Codex Med`) | `scheduler_types.hpp`, `config.hpp/.cpp`, migrazioni `journal.db` e `telemetry.db` | `test_s1_scheduler_storage` (`ctest` Debug/Release/ASan) |
| **`S2`** | Capitale & Universo | `S1` | **High-Reasoning** (design) + **Fast Coding** (test) (`Claude Sonnet` · `Gemini Pro`) | `CapitalLedger` (`C_i` compounding, cap valuta G8 15%), `UniverseSelector` (`FX-20`) | `test_s2_capital_universe` |
| **`S3`** | Core Scheduler & Replay (COMPLETATA) | `S2` | **High-Reasoning Obbligatorio** (`Claude Opus` · `Gemini High` · `Codex High`) | `MultiAgentScheduler` (FSM 9 stati, Lease 2-fasi, arbitraggio, warm indicators), wiring `StrategyHost`/`ReplayAdapter` | `test_s3_scheduler_fsm` (`100` bot / `20` sym bit-identico) |
| **`S4`** | Promozione & Quarantena (COMPLETATA) | `S1..S3` | **Fast Coding** (`Claude Sonnet` · `Gemini Flash/Pro`) | `PromotionEvaluator`, `efficiency_score/rank`, Auto-Demotion, `AlertService` WinHTTP, Demo -> Live manuale | `test_s4_promotion_demotion` |
| **`S5`** | Bridge MT5 & Scalabilità (COMPLETATA) | `S1`, `S3` | **High-Reasoning** (`Claude Opus` · `Gemini High`) | `BridgeGatewayEA.mq5` (`20` simboli, Binary v2), verifica Hedging `POOL_DEMO`, `101..399` | `test_s5_bridge_20sym_100bot` (`p99 EXEC`, `MetaEditor` 0 warn) |
| **`S6`** | AI & Sentiment C++20 (COMPLETATA) | `S1`, `S3` | **High-Reasoning** (`AI-Link`) + **Fast Coding** (`WinHTTP`) · **Runtime `PC-109`**: **`qwen3.8:27b`** | `SentimentService` (`WinHTTP` + `nlohmann/json` verso `PC-109:11434`), `AI-Link` HMAC/DPAPI | `test_s6_sentiment_ailink` (`PC-109` offline, replay deterministico) |
| **`S7`** | Snapshot & Timeline UI (COMPLETATA) | `S3..S6` | **High-Reasoning** (OpenGL/`TripleBuffer`) + **Fast Coding** (Dock) (`Claude Sonnet` · `Gemini Pro/High`) | `UiSnapshot` esteso, `AgentTimelineWidget` (`QOpenGLWidget`), `AgentTimelineDock`, `MainWindow` | `test_s7_timeline_ui` + `--capture-ui` (`>= 60 FPS`, zero clipping) |
| **`Post`** | `PLAN-02` (20 Bot) | `S0..S7` | **Fast Coding** (`BOT-01..18`, anche locale `qwen2.5-coder:14b`) + **High-Reasoning** (`BOT-13/19/20`) · **Runtime ML**: `.onnx` tabellari | Implementazione 20 archetipi `IStrategy`, indicatori `ALG-01`, ottimizzazione `app_optimizer.exe` (`PROC-02`) | Factory Gate `PROC-02` + `Promotion Gate` `ARC-02` |

---

## 3. Dettaglio Passi Atomici (`S0..S7`)

### `S0` — Chiusura Decisioni Aperte & Scomposizione `GOV-01` (COMPLETATA 2026-11-27)
- [x] Confermare i 7 punti aperti di [ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) Sez. 9 (chiusi come `D15..D21`).
- [x] Creare [ALG-06](../03_algoritmi_core/ALG-06_multi_scheduled_agent_scheduler.md) (macchina a stati `AgentScheduleState`, `CapitalLedger`, `UniverseSelector`, arbitraggio, `PromotionEvaluator`, `SentimentService`/`AI-Link`).
- [x] Creare [UI-03](../04_interfaccia_utente/UI-03_agent_timeline_dock.md) (`AgentTimelineDock`, `AgentTimelineWidget` OpenGL, virtualizzazione 100+ corsie, anti-collisione P&L, badge `AA-LT`).
- [x] Promuovere in [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md) gli ID (`CMD-26..33`, `PRM-15..23`, `OUT-11..13`, `STA-07..09`, `ERR-09..16`, con nuovo `ERR-16`) con binding simmetrico `ALG-06 <-> CTR-01 <-> UI-03`.
- [x] Aggiornare [GLOSSARIO.md](../GLOSSARIO.md), [INDEX.md](../INDEX.md) e portare `ARC-02` a `stato_doc: APPROVED`.
- **Modello AI**: High-Reasoning (`Gemini High/Pro` · `Claude Opus`) per coerenza normativa e contrattuale `GOV-01`.
- **Gate**: `lint_specs.py` senza errori né warning su tutti i documenti creati/modificati.

### `S1` — Modelli Dati, Configurazione & Migrazioni Dual-DB WAL (COMPLETATA 2026-11-27)
- [x] Creare `src/scheduler/scheduler_types.hpp` (enum `PoolId`, `AgentScheduleState`, `AgentMaturityState`, `SuspensionPolicy`, `BotActivitySegment`, `SchedulerPoolSnapshot`, `SentimentSnapshot`, `ClusterNodeStatus`).
- [x] Estendere `src/core/config.hpp/.cpp` e `config/app.json` con sezioni `scheduler`, `capital_model`, `promotion_gate`, `auto_demotion`, `cluster` (allowlist `PC-109` `192.168.1.109:11434`, modello `qwen3.8:27b`) e `managed_strategy_ids` `101..399`.
- [x] Aggiungere migrazione idempotente in `src/storage/intent_journal.hpp/.cpp` (`journal.db` `WAL` + `synchronous=FULL`): tabelle `scheduler_leases`, `agent_capital`, `agent_lifecycle`.
- [x] Aggiungere migrazione idempotente e writer batch in `src/storage/persistence_writer.hpp/.cpp` (`telemetry.db` `WAL` + `synchronous=NORMAL`): tabelle `bot_activity_segments` (indice `(open_ts_msc, close_ts_msc)`), `scheduler_events`, `ccy_exposure_samples`, `sentiment_snapshots`, `cluster_events`.
- **Modello AI**: Fast Coding (`Qwen su PC 109` / `qwen3.8:27b` · `Claude Sonnet`) su schemi e test già definiti in `S0`.
- **Gate**: unit test `tests/unit/test_s1_scheduler_storage.cpp` (verificati enum, vincoli normativi config e DDL SQLite).

### `S2` — `CapitalLedger`, Cap Valuta/Direzione G8 & `UniverseSelector` (COMPLETATA 2026-11-27)
- [x] Implementare `src/scheduler/capital_ledger.hpp/.cpp`: calcolo `C_i = clamp(1000 + net_pnl_cum_i, C_min=500, C_max=3000)` aggiornato esclusivamente a chiusura netta (`profit + commission + swap + fee`) e lease rilasciato; congelamento `C_i` per tutta la durata del lease; esposizione per `(ccy_G8, dir)` con cap `15%` (`15.000 EUR`); sizing `lots = floor_to_step(risk_money / loss_per_lot_at_SL)` con `risk_money = 1% * C_i` e scarto `LOT_BELOW_MIN`; trigger `CAPITAL_FLOOR` (`QUARANTINED`) se `C_i < C_min`.
- [x] Implementare `src/scheduler/universe_selector.hpp/.cpp`: verifica periodica su `SymbolSpecCache` per le 20 coppie FX-G8 (margine `0.01 <= 5.5% * C_i`, SL minimo `<= 1% * C_i`, costo RAW `<= 20%` TP, ammissione condizionata `GBPAUD` solo per `C_i >= ~1075 EUR`).
- **Modello AI**: Continuazione Diretta con `qwen3.8:27b` su PC 109 per edge-case `/fp:precise` e formule di compounding.
- **Gate**: unit test `tests/unit/test_s2_capital_universe.cpp` (verificati invariante P&L floating ignorato, sforamento post-aggiornamento, cap `EUR LONG` bloccato a 15k, floor 500 EUR e filtro `GBPAUD`).

### `S3` — `MultiAgentScheduler` Core, Slot Lease 2-Fasi & `ReplayAdapter L2` (COMPLETATA 2026-11-27)
- [x] Implementare `src/scheduler/multi_agent_scheduler.hpp/.cpp`: FSM a 9 stati, valutazione single-thread atomica nel Core Domain, separazione netta `POOL_DEMO` (`Capital-Cap Gate`, `K_max` derivato) vs `POOL_LIVE` (`K_max_live = 3`, `1%` equity conto, `R16`, `R02_LIVE_LOCK`), policy configurabili `STRICT_GLOBAL_SUSPEND` e `PER_BOT_CAPITAL_ADMISSION`, arbitraggio deterministico anti-starvation con tie-breaker `(last_trade_ts_asc, strategy_id_asc)`, ricostruzione lease/capitale post-riavvio sincronizzata con `Reconciler`.
- [x] Integrare in `src/strategy/strategy_host.hpp/.cpp`: percorso di bypass totale per azioni su posizioni aperte (`Modify/BE/Trailing/Close`); invocazione continua di `on_bar`/`on_tick` in `SUSPENDED_NO_SLOT`; instradamento dei soli `OpenIntent` attraverso `MultiAgentScheduler` prima di `RiskManager` (`R00..R19`).
- [x] Integrare in `src/bridge/replay_adapter.hpp/.cpp`: simulazione `POOL_DEMO` multi-bot (`100` bot / `20` simboli) con registrazione segmenti `BotActivitySegment` e hash `FNV-1a`.
- **Modello AI**: **High-Reasoning Obbligatorio** (`Claude Opus` · `Gemini High` · `Codex High`) per FSM, section-critical lock/determinismo `FNV-1a` e recovery `10012`.
- **Gate**: `tests/unit/test_s3_scheduler_fsm.cpp` (verificata contesa simultanea, tie-breaker deterministico, FSM 9 stati, timeout lease 10s, policy di sospensione e recovery Reconciler; 71/71 CTest passati).

### `S4` — `PromotionEvaluator`, Auto-Demotion & Quarantena (COMPLETATA 2026-11-27)
- [x] Implementare `src/scheduler/promotion_evaluator.hpp/.cpp`: aggregazione metrica da `telemetry.db` sui deal netti reali (`>= 30` trade, `>= 20` giorni attivi, `PF >= 1.30`, `NetPnL > 0`, `DD <= 3.0%` su `C_i` di picco, `SQN >= 1.20`, drift vs Replay `<= 30%`, `0` errori critici, `C_i >= 1000 EUR`), normalizzazione comparativa su base `1000 EUR` e calcolo deterministico di `efficiency_score` + `efficiency_rank` (da `SQN`, `PF` netto, rendimento su `1000 EUR` penalizzato per `DD%`, con bot senza trade chiusi e `QUARANTINED` in coda).
- [x] Implementare transizione `DEMO_PROBATION -> PROMOTION_READY` con invio notifica `AlertService` (`WinHTTP`) e comando manuale operatore `CMD-27` (`LIVE_ACTIVE`, bloccato da `R02_LIVE_LOCK` se disattivo, senza ereditare `C_i` Demo).
- [x] Implementare `Auto-Demotion` verso `QUARANTINED` (`consecutive_sl`, `max_bot_dd_pct`, `rolling_20_pf < 0.85`, `CAPITAL_FLOOR`).
- **Modello AI**: Fast Coding (`Claude Sonnet` · `Gemini Flash/Pro`) per aggregazioni `SQN`/`PF`/`efficiency_score` e alert.
- **Gate**: `tests/unit/test_s4_promotion_demotion.cpp` (blocco soglie, transizione manuale, trigger auto-quarantena; 77/77 CTest passati).

### `S5` — Scalabilità Bridge MT5 (`20` Simboli & `100` Bot) (COMPLETATA 2026-11-27)
- [x] Aggiornare `mql5/BridgeGatewayEA.mq5` (`MODE_DATA` & `MODE_EXEC`): sottoscrizione obbligatoria su `MarketWatch` dei 20 simboli FX-G8 (`SymbolSelect`), negoziazione forzata **Binary v2 LE** (`TickV2` 50B), `SequentialBackfillJob` compatibile con stato `WARMING_UP` per-bot, verifica rate limit su modifiche/chiusure multiple.
- [x] Aggiornare `src/bridge/mt5_session.cpp` e `src/bridge/runtime_m2_wiring.cpp`: verifica esplicita modalità conto **Hedging** per `POOL_DEMO` (blocco ammissione agent con alert se Netting) e gestione `managed_strategy_ids` `101..399`.
- **Modello AI**: High-Reasoning (`Claude Opus` · `Gemini High`) per MQL5 non bloccante, framing `Binary v2` e throughput `EXEC`.
- **Gate**: `tests/unit/test_s5_bridge_20sym_100bot.cpp` con benchmark RTT `p99` canale `EXEC` a `100` posizioni aperte e `20` stream `Binary v2` (83/83 CTest passati).

### `S6` — `SentimentService` C++20 (`WinHTTP`) & Protocollo LAN `AI-Link` (Zero Python) (COMPLETATA 2026-11-27)
- [x] Implementare `src/ai/sentiment_service.hpp/.cpp` (100% Qt-free, zero Python): client REST asincrono su **Windows `WinHTTP`** + `nlohmann/json` che interroga `http://192.168.1.109:11434/api/generate` (Ollama su `PC-109`, `qwen3.8:27b`), mantiene cache lock-free/read-only di `SentimentSnapshot`, applica TTL con fallback neutro `0.0` (`SENTIMENT_STALE`), persiste su `telemetry.db.sentiment_snapshots` e supporta sorgente timestampata deterministica in `ReplayAdapter` (zero lookahead).
- [x] Implementare `src/ai/ai_link_client.hpp/.cpp` (100% C++20): riuso framing `16 B` + HMAC-SHA256 + DPAPI (`INT-01`) su canale logico `WORKER`, bind solo LAN privata con allowlist (`AA-LT`, `WORKER-CPU`), heartbeat `NODE_ONLINE / DEGRADED / OFFLINE`, divieto strutturale di emissione `PLACE_ORDER` da worker.
- **Modello AI**: Sviluppo = High-Reasoning (`Claude Sonnet`/`Gemini Pro`) su sicurezza `AI-Link` HMAC/DPAPI + Fast Coding su client `WinHTTP`; Runtime `PC-109` = **`qwen3.8:27b`** (`PC-109:11434`, `format:"json"`, `temperature:0`, TTL `15m`).
- **Gate**: `tests/unit/test_s6_sentiment_ailink.cpp` (`AA-LT` offline -> trading invariato, TTL scaduto -> neutro, replay storico bit-identico, host fuori allowlist rifiutato in HMAC; 90/90 CTest passati).

### `S7` — `UiSnapshot` Compatto & `AgentTimelineDock` OpenGL (`Qt 6.8.3`) (COMPLETATA 2026-11-27)
- [x] Estendere `src/core/ui_snapshot.hpp` e `src/core/snapshot_publisher.cpp` (`TripleBuffer` 25 Hz, struct fisse senza allocazioni nel Core) con `SchedulerPoolSnapshot`, `efficiency_score` / `efficiency_rank` per bot, barra esposizione valuta G8, stato nodi `AA-LT` / `SentimentSnapshot` e ring delta `BotActivitySegment` (`CMD-30` per query storico `15m..7d` da `telemetry.db`).
- [x] Implementare `src/ui/agent_timeline_widget.hpp/.cpp` (`QOpenGLWidget`, tema `#020408` / `#00E5FF`, `20-30 Hz`) e `src/ui/agent_timeline_dock.hpp/.cpp`: ordinamento di default `EFFICIENCY_DESC` (bot più efficienti in alto, meno efficienti in basso, zero-trade/`QUARANTINED` in coda, anti-jitter aggiornato solo a chiusura trade, selettore `Efficienza* | P&L | Simbolo | Stato | ID`), colonna fissa sx (`~230 px` con rank `#1..#N`), virtualizzazione `100+` righe, linea `ARMED_WAITING`, tratteggio/banda ambra `SUSPENDED_NO_SLOT`, segmenti `5 px` glow `#00FFAA`/`#FF2244` con anti-collisione etichette P&L (`>=48 px` / `>=64 px`), colonna dx (`~125 px`), pan/zoom `15m..7d`, `LIVE FOLLOW`, crosshair tooltip completo, click-to-inspect sincronizzato su `FinancialChartWidget` (`CMD-31`), azioni contestuali (`CMD-26..29`, `CMD-32..33`).
- [x] Integrare `AgentTimelineDock` in `src/ui/main_window.hpp/.cpp` (`kLayoutVersion = 7`, dockabile e staccabile su secondo monitor).
- **Modello AI**: High-Reasoning su `QOpenGLWidget` / `TripleBuffer` zero-alloc + Fast Coding (`Claude Sonnet` · `Gemini Pro/High`) su Dock/toolbar e test UI.
- **Gate**: `tests/unit/test_s7_timeline_ui.cpp` (verifica ordinamento decrescente `EFFICIENCY_DESC` e stabilità anti-jitter su tick floating; 97/97 CTest passati al 100%) + `app_gui.exe` (compilata e verificata con windeployqt).

---

## 4. Decisioni `S0` Confermate (`ARC-02` `D15..D21`)

I 7 default seguenti sono stati confermati il 2026-11-27 e registrati in [ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) Sez. 0:

| # | Punto Aperto (`ARC-02` Sez. 9) | Default Raccomandato |
| :-: | :--- | :--- |
| `1` | Capitale iniziale in Live | `C_i` Demo non ereditato; Live usa sizing `1%` equity conto (`K_max_live = 3`) |
| `2` | Metriche Demo vs Live | Nessun fattore correttivo nel Promotion Gate; verifica post-promozione in Live |
| `3` | Paniere 20 coppie & Archetipi | Confermate 20 FX-G8 (`GBPAUD` condizionato `C_i >= 1075 EUR`), collaudo motore sui 3 bot attuali, poi `PLAN-02` Wave 1–4; `XAUUSD` escluso dal pool FX-20 |
| `4` | Soglie Promotion Gate | `>= 30` trade, `>= 20` giorni, `PF >= 1.30`, `DD <= 3.0%`, `SQN >= 1.20`, `auto_promote_to_live = false` |
| `5` | Politica di sospensione | `STRICT_GLOBAL_SUSPEND` default (switch configurabile a `PER_BOT_CAPITAL_ADMISSION`) |
| `6` | Pesi e soglie Sentiment | `w_sent = 0.15`, `ttl_ms = 900000` (`15 min`), `R20_SENTIMENT_BLACKOUT = false` default |
| `7` | Posizionamento `AgentTimelineDock` | Dock inferiore/centrale ridimensionabile in `MainWindow`, staccabile (`floating`) su secondo monitor |

---

## 5. Matrice Allocazione Modelli AI: Sviluppo vs Runtime `AA-LT`

### 5.1 Flusso di Sviluppo a 2 Fasi (IDE / Agent)
1. **Fase Plan & Review (High-Reasoning)**: `Gemini High/Pro`, `Claude Opus` o `Codex High` progettano header, macchine a stati, invarianti di concorrenza/determinismo (`S0`, `S3`, `S5` e design di `S2/S6/S7`) ed eseguono code review finale.
2. **Fase Implementazione & Test (Fast Coding)**: `Claude Sonnet`, `Gemini Flash/Pro` o `Codex Med` implementano sorgenti ripetitivi, migrazioni SQLite, test `Catch2` e iterano build MSVC/CTest (`S1`, `S4`, bot standard `BOT-01..18`); `qwen2.5-coder:14b` su `AA-LT` è utilizzabile per snippet/refactor locali offline.

### 5.2 Modelli Runtime su `PC-109` (`192.168.1.109`, Zero Python)

| Compito Runtime | Modello Consigliato | Alternativa Veloce / Deterministica | Vincolo Operativo |
| :--- | :--- | :--- | :--- |
| **Sentiment News / Macro (`S6`)** | **`qwen3.8:27b`** (Ollama `:11434`, `format:"json"`, `temp:0`) | `aura-27b` / `gemma4:12b`, oppure **`FinBERT.onnx`** (`< 5 ms`, zero LLM) | Solo filtro/feature, TTL `15 min`, fallback neutro `0.0` se offline |
| **Filtro Segnali Numerici (`PLAN-02`)** | **`LightGBM` / `XGBoost` / `RF regolarizzato` -> `.onnx`** | Nessun LLM ammesso sul loop tick/barra | Inferenza C++20 `ONNX Runtime` (`< 0.1 ms`), ammessa solo con `ROC AUC > 0.50` OOS |
