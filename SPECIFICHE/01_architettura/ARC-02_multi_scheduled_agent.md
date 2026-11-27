---
document_id: ARC-02
tipo: ARC
titolo: Multi-Scheduled Agent Orchestrator, Modello Capitale per Bot, Promozione Demo-Live e Timeline Operativa
descrizione: Specifica architetturale dello scheduler multi-bot a slot di capitale (1000 EUR per bot con compounding, tetto aggregato allocato 100000 EUR) su 20 valute, portafoglio iniziale >= 20 archetipi bot post-motore (PLAN-02), pipeline di promozione Demo->Live con selezione manuale, integrazione Ollama su PC 109 (192.168.1.109, qwen3.8:27b), stack 100% C++20/MQL5 (zero Python) e grafico temporale scorrevole multi-linea in CPP-TERMINAL.
versione: "1.8"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Architettura Software
ultimo_aggiornamento: 2026-11-27
supersedes: "ARC-02 v1.7"
dipendenze:
  - ARC-01
  - INT-01
  - INT-02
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
  - src/scheduler/scheduler_types.hpp
  - src/scheduler/capital_ledger.hpp
  - src/scheduler/capital_ledger.cpp
  - src/scheduler/universe_selector.hpp
  - src/scheduler/universe_selector.cpp
  - src/scheduler/multi_agent_scheduler.hpp
  - src/scheduler/multi_agent_scheduler.cpp
  - src/scheduler/promotion_evaluator.hpp
  - src/scheduler/promotion_evaluator.cpp
  - src/ai/sentiment_service.hpp
  - src/ai/sentiment_service.cpp
  - src/ai/ai_link_client.hpp
  - src/ai/ai_link_client.cpp
  - src/core/ui_snapshot.hpp
  - src/ui/agent_timeline_widget.hpp
  - src/ui/agent_timeline_widget.cpp
  - src/ui/agent_timeline_dock.hpp
  - src/ui/agent_timeline_dock.cpp
  - src/ui/main_window.cpp
  - mql5/Protocol.mqh
  - mql5/BridgeGatewayEA.mq5
---

# Multi-Scheduled Agent Orchestrator, Modello Capitale per Bot, Promozione Demo-Live e Timeline Operativa (`ARC-02`)

## 0. Registro Decisioni (v1.8)

| # | Parametro | Decisione | Stato |
| :-: | :--- | :--- | :--- |
| D1 | Definizione di "capitale investito" | **Capitale allocato**: somma dei capitali `C_i` dei bot con lease attivo (`SLOT_RESERVED`, `ACTIVE_IN_TRADE`, `LOCKED_UNKNOWN`) | CONFERMATA |
| D2 | Conto del tetto 100.000 EUR | Un solo conto **Demo** con equity reale `> 100.000 EUR` e modalità **Hedging** | CONFERMATA |
| D3 | Scheduler | **Attivo su `POOL_DEMO`** (tetto 100k). `POOL_LIVE` mantiene regole proprie e separate (Sez. 4.1) | CONFERMATA |
| D4 | Bot per simbolo | **Nessun limite per simbolo** (`max_bots_per_symbol = unlimited`); unico freno alla concentrazione: cap valuta/direzione | CONFERMATA |
| D5 | Cap valuta G8 e direzione netta | **15%** del tetto (`15.000 EUR` allocati per valuta e direzione) | CONFERMATA |
| D6 | Capitale per bot nel tempo | **Compounding**: `C_i = 1000 EUR + net_pnl_cum_i`; il tetto 100k resta sul capitale allocato | CONFERMATA |
| D7 | Pavimento / tetto capitale per bot | `C_min = 500 EUR`, `C_max = 3000 EUR` | CONFERMATA |
| D8 | Range `strategy_id` agent | Esteso a `101..399` (299 ID, contenuto nel limite `1..1023` di `magic32`) | CONFERMATA |
| D9 | Selezione bot per Live | **Selezione manuale da operatore**: i bot in `PROMOTION_READY` vengono scelti e attivati manualmente sui 3 slot Live | CONFERMATA |
| D10 | Modello Sentiment su `PC-109` / `AA-LT` | **Ollama** su `PC-109` (`192.168.1.109:11434`, modello primario `qwen3.8:27b`; alternativa `qwen2.5:7b` / `qwen2.5-coder:14b` su `AA-LT`) interrogato via REST/JSON | CONFERMATA |
| D11 | Rete e Identità Nodi | **MASTER**: hostname locale, **AI Worker**: `PC-109` (`192.168.1.109`, porta `11434` Ollama, modello `qwen3.8:27b`) | CONFERMATA |
| D12 | Catalogo bot post-motore | Sviluppo di **almeno 20 nuovi archetipi bot** (`IStrategy` C++20, non-martingale, hard SL) da MQL5 Docs/CodeBase, MQL5 Market e fonti Git, tracciati in [PLAN-02](../08_piani_e_manuali/PLAN-02_catalogo_20_bot_e_piano_sviluppo.md) | CONFERMATA |
| D13 | Regola Zero Python | **Divieto assoluto di Python** nell'intero stack di trading, scheduler, `SentimentService`, `AI-Link`, inferenza ML e ottimizzazione: solo **C++20** (+ MQL5 lato `BridgeGatewayEA`) | CONFERMATA |
| D14 | Ordinamento UI dei bot | **Ordinamento per efficienza decrescente di default** (`EFFICIENCY_DESC`): bot più efficienti in alto, meno efficienti in basso (`efficiency_score` calcolato nel Core su deal netti chiusi; anti-jitter, mai riordinato sul P&L floating) | CONFERMATA |
| D15 | Capitale iniziale in Live | `C_i` Demo **non ereditato**; in Live sizing `1%` dell'equity conto, `K_max_live = 3` | CONFERMATA |
| D16 | Metriche Demo vs Live | Nessun fattore correttivo nel Promotion Gate; valutazione effettiva post-promozione sotto lo scheduler Live (solo un sottoinsieme dei promossi opera in contemporanea) | CONFERMATA |
| D17 | Paniere e archetipi | 20 coppie FX-G8 di Sez. 2.4 (`GBPAUD` condizionato da `U1`), collaudo motore con i 3 archetipi esistenti, poi [PLAN-02](../08_piani_e_manuali/PLAN-02_catalogo_20_bot_e_piano_sviluppo.md) Wave 1–4; `XAUUSD` escluso dal pool FX-20 | CONFERMATA |
| D18 | Soglie Promotion Gate | `>= 30` trade, `>= 20` giorni, `PF >= 1.30`, `DD <= 3.0%`, `SQN >= 1.20`, `auto_promote_to_live = false` | CONFERMATA |
| D19 | Politica di sospensione | `STRICT_GLOBAL_SUSPEND` di default, commutabile a runtime in `PER_BOT_CAPITAL_ADMISSION` | CONFERMATA |
| D20 | Sentiment | `w_sent = 0.15`, `ttl_ms = 900000` (`15 min`), `R20_SENTIMENT_BLACKOUT` disattivo di default | CONFERMATA |
| D21 | Posizionamento timeline | `AgentTimelineDock` inferiore/centrale ridimensionabile, staccabile su monitor secondario ([UI-03](../04_interfaccia_utente/UI-03_agent_timeline_dock.md)) | CONFERMATA |

## 1. Scopo, Verifica dei Requisiti e Miglioramenti Introdotti

Questa specifica definisce l'estensione di `CPP-TERMINAL` (Bridge MT5) per orchestrare **fino a 100 bot autonomi simultanei** (limite nominale, derivato dal capitale) su un paniere di **20 coppie valutarie**, gestire il ciclo di validazione **Demo -> Live**, applicare la **sospensione dinamica a capitale esaurito** e visualizzare l'operatività storica e live tramite un **grafico temporale scorrevole multi-linea**.

### 1.1 Verifica Critica dei Requisiti e Miglioramenti Progettuali

| Requisito | Criticità / Ambiguità Rilevata | Miglioramento Normativo Introdotto |
| :--- | :--- | :--- |
| **1000 EUR per bot, tetto 100.000 EUR di capitale investito** | "Capitale investito" ambiguo (allocato, margine, notional). Con compounding `C_i` varia nel tempo e `K_max` non è costante. | **`Capital-Cap Gate`**: capitale allocato = somma `C_i` dei lease attivi (D1). `C_i` aggiornato solo a lease rilasciato (determinismo). `K_max` nominale `floor(100000 / 1000) = 100`, effettivo derivato dal gate. |
| **Almeno 20 bot in attesa, sospesi quando non c'è capitale** | Disattivare un bot (`enabled = false`) congela gli indicatori (`EMA200`, `BB`, `RSI`, `ATR`). | Distinzione netta tra `DISABLED` e **`SUSPENDED_NO_SLOT`**: indicatori sempre caldi via `on_bar`/`on_tick` in sola lettura; bloccata solo l'apertura di nuovi trade. |
| **Blocco immediato quando il capitale è saturo** | Race condition (TOCTOU) se 2+ bot emettono segnale sullo stesso millisecondo. | **Slot Lease a 2 fasi** (`RESERVED -> ACTIVE_IN_TRADE`) + **Arbitraggio Deterministico** anti-starvation, valutazione del gate in sezione critica single-thread (Core Thread). |
| **Nessun limite bot per simbolo** | Fino a 100 bot su 20 simboli: concentrazione su un singolo simbolo o valuta. | **Cap valuta/direzione in capitale** (non in conteggio bot): `sum(C_i) <= 15%` del tetto per ogni (valuta G8, direzione netta). Sostituisce `max_same_ccy_dir_bots` di v1.1. |
| **Demo su conto unico con equity > 100k** | Il margine reale non è più limitante; i bot condividono un conto ma hanno capitali virtuali distinti. | Gate di margine reale mantenuto come **controllo secondario di sicurezza**. Ogni bot dimensiona i lotti su `C_i` (equity virtuale), non sull'equity del conto. P&L per bot ricostruito da `magic32`. |
| **Compounding del capitale per bot** | Rischio feedback positivo (un bot vincente accaparra capitale) o collasso di un bot perdente. | Pavimento `C_min` (sotto: `QUARANTINED`) e tetto `C_max`; aggiornamento solo su chiusura trade e con lease rilasciato; mai su P&L floating. |
| **Demo e Live con regole diverse** | Il Promotion Gate valuta bot in Demo (con scheduler a 100 slot) che poi passano in Live (regole proprie, capienza minore). | Metriche del gate indipendenti dagli slot; differenza di capienza dichiarata in Sez. 4.1 e decisione D16. |
| **Scalabilità Bridge MT5 a 20 simboli e 100 bot** | Polling JSON su 20 simboli satura il canale `DATA`; fino a 100 posizioni simultanee aumentano il traffico `EXEC`. | **Binary v2 LE (`TickV2` 50B)** obbligatorio, `WARMING_UP` durante `SequentialBackfillJob`, range `strategy_id` `101..399`, test di carico `EXEC` p99 (Sez. 7). |
| **Operare su tutti i PC in rete** | Più host che inviano ordini causerebbero split-brain sullo stesso conto. | **Un solo nodo MASTER** abilitato agli ordini; gli altri PC sono worker di calcolo (Sez. 8). |
| **AI e sentiment analysis (GPU su `AA-LT`)** | Latenza o indisponibilità del nodo AI non devono alterare il trading; rischio lookahead nel replay. | Servizio AI/sentiment in LAN con fallback neutro deterministico, sentiment solo come feature/filtro (Sez. 8). |
| **Grafico temporale scorrevole multi-linea con P&L sopra la linea** | Con 100 corsie le etichette si sovrappongono; al riavvio i segmenti storici andrebbero persi. | **`AgentTimelineWidget` (`QOpenGLWidget`, 20-30 Hz)** con virtualizzazione righe, raggruppamento per simbolo, persistenza segmenti su `telemetry.db`, anti-collisione label, click-to-inspect. |

> [!IMPORTANT]
> **Invarianti Architetturali Non Negoziabili**:
> 1. **Core 100% Qt-Free e Deterministico**: `MultiAgentScheduler`, `UniverseSelector`, `CapitalLedger` e `PromotionEvaluator` DEVONO risiedere nel **Dominio 2 (Core Engine Thread)** senza dipendenze Qt né iterazione su `std::unordered_*`, garantendo parità bit-identica tra Live/Demo e `ReplayAdapter` ([ALG-04](../03_algoritmi_core/ALG-04_strategy_sdk_replay_e_analytics.md)).
> 2. **Autorità Incondizionata `RiskManager` (`R00..R19`)**: l'assegnazione di uno slot NON sostituisce né bypassa i 20 controlli pre-trade di [ALG-02](../03_algoritmi_core/ALG-02_risk_manager_e_position_sizer.md) (inclusi SL obbligatorio `R13`, `R02_LIVE_LOCK`, `KillSwitch HARD`).
> 3. **Incolumità delle Posizioni Aperte**: `SUSPENDED_NO_SLOT` NON DEVE mai bloccare SL, TP, Break-Even, Trailing Stop, Time-Stop, chiusura venerdì o `CLOSE_POSITION` di posizioni già aperte.
> 4. **Zero Backpressure `UI -> Core`**: la timeline riceve snapshot *read-only* tramite `TripleBuffer<UiSnapshot>` ([CTR-01](../05_contratti/CTR-01_contratto_core_ui.md)).
> 5. **Invariante di Capitale**: in ogni istante di ammissione `sum(C_i dei lease attivi) <= capital_cap_eur`. `C_i` è immutabile durante un lease.
> 6. **Stack 100% C++20 + MQL5 (Zero Python — D13)**: nessuno script, servizio ponte o runtime Python è ammesso in produzione, su `AA-LT`, in `SentimentService`, nell'inferenza ML (`ONNX Runtime C++`) né nei worker di ottimizzazione (`app_optimizer.exe`).

---

## 2. Modello Capitale, Universo delle 20 Valute e Vincoli Finanziari

### 2.1 Parametri del Modello Capitale (`CapitalLedger`)

| Parametro | Default | Descrizione |
| :--- | :---: | :--- |
| `bot_capital_base_eur` | `1000.0` | Capitale iniziale per bot |
| `capital_cap_eur` | `100000.0` | Tetto aggregato di capitale allocato per pool |
| `bot_capital_min_eur` (`C_min`) | `500.0` | Sotto questa soglia il bot passa in `QUARANTINED` (D7) |
| `bot_capital_max_eur` (`C_max`) | `3000.0` | Tetto del capitale compounding di un singolo bot (D7) |
| `ccy_dir_cap_pct` | `15.0` | Cap esposizione per valuta G8 e direzione, in % di `capital_cap_eur` (D5) |
| `max_bots_per_symbol` | `unlimited` | Nessun limite per simbolo (D4) |
| `risk_per_trade_pct` | `1.0` | Rischio per trade in % di `C_i` (`10 EUR` a `C_i = 1000`) |
| `max_margin_usage_pct` | `15.0` | Margine massimo in % di `C_i` per bot (`150 EUR` a `C_i = 1000`) |

**Regole del `CapitalLedger`:**

1. **Capitale bot**: `C_i = clamp(bot_capital_base_eur + net_pnl_cum_i, ., C_max)`, con `net_pnl_cum_i = sum(profit + commission + swap + fee)` dei deal chiusi del bot `i` (da `magic32`).
2. **Aggiornamento**: `C_i` si aggiorna solo alla chiusura netta del trade, a lease rilasciato e prima della successiva ammissione. Il P&L floating NON entra mai in `C_i` (determinismo replay).
3. **Capitale allocato**: `allocated_capital = sum(C_i)` sui bot in `SLOT_RESERVED`, `ACTIVE_IN_TRADE`, `LOCKED_UNKNOWN`.
4. **Sforamento post-aggiornamento**: se dopo un aggiornamento `allocated_capital + C_new > capital_cap_eur`, nessuna chiusura forzata; sono bloccate solo le nuove ammissioni finché il totale rientra.
5. **Pavimento**: `C_i < C_min` -> `QUARANTINED` (motivo `CAPITAL_FLOOR`), ripristino solo da operatore con reset di `C_i`.
6. **Sizing**: `lots = floor_to_step(risk_money / loss_per_lot_at_SL)` con `risk_money = risk_per_trade_pct * C_i`; se `lots < 0.01` il segnale è scartato (`ERR_SCHED_NO_SLOT_OR_BUDGET`, causa `LOT_BELOW_MIN`).
7. **Persistenza**: `agent_capital` in `journal.db` (Sez. 6.1), ricostruzione al riavvio da deal storici per verifica di coerenza.

### 2.2 Profili Finanziari di Riferimento

| Pool | Conto | Capitale | Regole |
| :--- | :--- | :--- | :--- |
| **`POOL_DEMO`** | `TickmillEU-Demo`, equity reale `> 100.000 EUR` (D2) | `C_i` per bot, tetto `100.000 EUR` | Scheduler attivo (D3), `K_max` nominale `100`, margine reale come controllo secondario |
| **`POOL_LIVE`** | `TickmillEU-Live`, conto RAW in `EUR`, capitale base `~1.200 EUR` | Regole proprie e separate | `K_max_live = 3`, `max_margin_usage_pct = 15%` su equity conto, `min_margin_level_pct >= 250%`, rischio `1%` dell'equity (`~12 EUR`), `R02_LIVE_LOCK` |

Leva regolamentare ESMA: `1:30` su coppie tra valute principali `USD/EUR/JPY/GBP/CAD/CHF`, `1:20` sui cross con `AUD/NZD`. Lotto minimo `0.01` lotti (`1.000` unità valuta base).

### 2.3 `UniverseSelector`: Criteri di Ammissibilità

Validazione periodica su `SymbolSpecCache` + `CALC_MARGIN`, riferita al capitale del singolo bot `C_i` (a `C_i = 1000 EUR`):

1. **Sostenibilità Margine (`0.01` lotti)**: `margin_min_lot <= 5.5% * C_i` (`<= 55 EUR` a `C_i = 1000`).
2. **Sostenibilità Stop Loss**: perdita stimata via `CALC_PROFIT` per `0.01` lotti allo SL minimo `<= risk_per_trade_pct * C_i` (`<= 10 EUR`).
3. **Efficienza Costi RAW**: costo round-trip `(spread_medio_sessione_money + commission_raw_rt) <= 20%` del TP atteso.
4. **Liquidità G8 & Esclusioni**: solo cross tra `EUR, USD, GBP, JPY, CHF, CAD, AUD, NZD`. Esotiche, crypto e CFD ad alto margine (`XAUUSD` `~120 EUR`, `DE40`, `USTEC`) esclusi dal paniere FX-20; eventuale pool separato con budget dedicato.
5. **Distribuzione Oraria 24h**: copertura di Asia (`00:00-07:00 GMT`), Londra (`07:00-15:00 GMT`), New York (`13:00-21:00 GMT`).

> [!NOTE]
> `GBPAUD` (`~59 EUR`) supera il criterio 1 a `C_i = 1000` (`55 EUR`): ammesso in modo **condizionato** solo per bot con `C_i >= ~1075 EUR` (`59 / 5.5%`). `EURAUD` (`~50 EUR`) rientra. Il `UniverseSelector` rivaluta il criterio a ogni aggiornamento di `C_i`.

### 2.4 Paniere Canonico delle 20 Coppie Valutarie FX-G8

| # | Simbolo | Leva ESMA | Margine Stima `0.01` Lotti | Sessione Primaria | Archetipo Bot Consigliato (`StrategyFactory`) |
| :---: | :--- | :---: | :---: | :--- | :--- |
| `01` | `EURUSD` | `1:30` | `~33 EUR` | Asiatica / Londra-NY | `night_owl_mr` + `micro_scalper` |
| `02` | `GBPUSD` | `1:30` | `~39 EUR` | Asiatica / Londra-NY | `night_owl_mr` + `micro_scalper` |
| `03` | `USDJPY` | `1:30` | `~31 EUR` | Tokyo / NY | `micro_scalper` / `ema_atr_breakout` |
| `04` | `USDCHF` | `1:30` | `~31 EUR` | Londra / NY | `night_owl_mr` / `micro_scalper` |
| `05` | `USDCAD` | `1:30` | `~31 EUR` | NY | `night_owl_mr` / `micro_scalper` |
| `06` | `EURGBP` | `1:30` | `~33 EUR` | Asiatica / Londra | `night_owl_mr` |
| `07` | `EURJPY` | `1:30` | `~33 EUR` | Tokyo / Londra | `micro_scalper` / `ema_atr_breakout` |
| `08` | `GBPJPY` | `1:30` | `~39 EUR` | Tokyo / Londra | `micro_scalper` |
| `09` | `EURCHF` | `1:30` | `~33 EUR` | Asiatica / Londra | `night_owl_mr` |
| `10` | `EURCAD` | `1:30` | `~33 EUR` | Londra / NY | `micro_scalper` |
| `11` | `CADJPY` | `1:30` | `~21 EUR` | Tokyo / NY | `micro_scalper` |
| `12` | `CHFJPY` | `1:30` | `~35 EUR` | Tokyo / Londra | `night_owl_mr` |
| `13` | `AUDUSD` | `1:20` | `~30 EUR` | Sydney-Tokyo / NY | `night_owl_mr` / `micro_scalper` |
| `14` | `NZDUSD` | `1:20` | `~27 EUR` | Sydney-Tokyo / NY | `night_owl_mr` |
| `15` | `AUDJPY` | `1:20` | `~30 EUR` | Sydney-Tokyo | `micro_scalper` |
| `16` | `NZDJPY` | `1:20` | `~27 EUR` | Sydney-Tokyo | `micro_scalper` |
| `17` | `AUDCAD` | `1:20` | `~30 EUR` | Asiatica / NY | `night_owl_mr` |
| `18` | `AUDNZD` | `1:20` | `~30 EUR` | Sydney-Tokyo | `night_owl_mr` |
| `19` | `EURAUD` | `1:20` | `~50 EUR` | Asiatica / Londra | `micro_scalper` |
| `20` | `GBPAUD` | `1:20` | `~59 EUR` (condizionato) | Londra / Asiatica | `micro_scalper` |

### 2.5 Capacità Slot Derivata e Impatti sul Bridge MT5

* **`POOL_DEMO`**: `K_max` nominale `= floor(capital_cap_eur / bot_capital_base_eur) = 100`. Il numero effettivo di slot occupabili è `max n : sum(C_i dei primi n) <= capital_cap_eur`, quindi varia con il compounding.
* **`POOL_LIVE`**: `K_max_live = 3` (impegno margine tipico `95-165 EUR`, Margin Level `> 700%`), scalabile con l'equity: `floor(equity * max_margin_usage_pct / ref_margin_per_slot)`.
* **Impatti sul Bridge MQL5 (`INT-01`, `INT-02`, `ALG-01`)**:
  * `BridgeGatewayEA.mq5` (`MODE_DATA`) DEVE sottoscrivere tutti i `20` simboli su `MarketWatch` (`SymbolSelect(..., true)`), negoziando **Binary v2 LE** (`TickV2` `50 B`, `~1,70M fps`).
  * `SequentialBackfillJob`: backfill dei 20 simboli uno alla volta sul canale `DATA`; ogni bot resta in `WARMING_UP` fino a `on_warmup_bar` completato.
  * `managed_strategy_ids` DEVE includere il range `101..399` (D8), contenuto nel limite `1..1023` della codifica `magic32` `0x40000000`.
  * Fino a `100` posizioni simultanee: verifica del throughput `EXEC` (Sez. 7, test 5) e del rate limit broker su ordini/modifiche.
  * Il conto Demo DEVE essere in modalità **hedging** (più posizioni per simbolo e direzione, uno per `magic32`); in modalità netting il modello per-bot non è realizzabile.

### 2.6 Espansione Portafoglio Strategie (>= 20 Archetipi Post-Motore)

I 3 archetipi attualmente presenti in `StrategyFactory` (`night_owl_mr`, `micro_scalper`, `ema_atr_breakout`) fungono da baseline per il collaudo del motore `ARC-02`. Una volta qualificato `SW_VERIFIED` il motore multi-agent, il catalogo DEVE essere esteso con **almeno 20 nuovi archetipi `IStrategy` C++20** (`BOT-01..BOT-20`) ripartiti su 6 famiglie decorrelate (Mean Reversion, Breakout, Trend Following, Price Action/SMC, Voting Ensemble, Cross-Symbol/Regime), selezionati da documentazione ufficiale MQL5 (`CExpertSignal`/CodeBase), MQL5 Market (esclusivamente strategie non-martingale/non-grid con Hard SL `R13`) e repository Git open-source secondo [PLAN-02](../08_piani_e_manuali/PLAN-02_catalogo_20_bot_e_piano_sviluppo.md).

Ogni istanza `(archetipo, simbolo, TF)` DEVE superare il gate offline `app_optimizer.exe --mode auto` ([PROC-02](../06_procedure_operative/PROC-02_ottimizzazione_autonoma.md)) su storici `.hcc` Tickmill reali prima dell'ingresso in `POOL_DEMO`.

---

## 3. Architettura Core Qt-Free: `MultiAgentScheduler` e Slot Lease FSM

### 3.1 Collocazione nella Pipeline Core

```text
MarketDataStore (20 simboli)
  │
  ▼ on_bar / on_tick (SEMPRE attivo anche se sospeso -> indicatori caldi)
StrategyHost (N bot, fino a 100 attivi)
  │
  ├─► Azioni su posizione aperta (Modify SL/TP, BE, Trailing, Close) ──► Bypass Scheduler ──► OrderManager
  │
  └─► Nuovi intenti di ingresso (OpenIntent)
        │
        ▼
  MultiAgentScheduler (POOL_DEMO e POOL_LIVE, ciascuno con le proprie regole)
        ├─ Capital-Cap Gate (capitale allocato + cap valuta/direzione + margine reale)
        ├─ Arbitraggio Deterministico Anti-Starvation (se candidati > capienza)
        ├─ Slot Lease 2-Fasi (RESERVED -> ACTIVE_IN_TRADE / LOCKED_UNKNOWN), C_i congelato
        └─ Transizione atomica altri bot -> SUSPENDED_NO_SLOT (se capitale saturo)
        │
        ▼ (solo intenti ammessi)
  RiskManager (R00..R19) ──► OrderManager (PLACE_ORDER, magic32)
```

### 3.2 Macchina a Stati del Singolo Bot (`AgentScheduleState`)

| Stato Canonico | Indicatori Aggiornati | Può Aprire Nuovi Trade | Gestisce Posizione Aperta | Occupa Capitale (`C_i`) | Condizione d'Ingresso / Uscita |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **`WARMING_UP`** | Sì (warmup) | No | N/A | No | Attende backfill e `min_warmup_bars`; poi `ARMED_WAITING`. |
| **`ARMED_WAITING`** | Sì | Sì (se gate OK) | N/A | No | Pronto ad emettere segnale; se il capitale satura -> `SUSPENDED_NO_SLOT`. |
| **`SLOT_RESERVED`** | Sì | In volo | Sì | **Sì** | Lease acquisito con `C_i` congelato, `PLACE_ORDER` inviato. `FILLED` -> `ACTIVE_IN_TRADE`; `REJECTED`/`CANCELED` -> rilascio; `UNKNOWN` -> `LOCKED_UNKNOWN`. |
| **`ACTIVE_IN_TRADE`** | Sì | No (1 pos/bot) | **Sì** | **Sì** | Posizione confermata su `magic32`. Alla chiusura netta: rilascio lease, aggiornamento `C_i`, `COOLDOWN`. |
| **`LOCKED_UNKNOWN`** | Sì | No | Sì (reconcile) | **Sì** | Stato `10012` / timeout post-ACK: capitale trattenuto finché `Reconciler` non conferma flat o posizione aperta. |
| **`SUSPENDED_NO_SLOT`** | **Sì** | **No** | **Sì** | No | Capitale saturo o cap valuta/direzione raggiunto; ripristino automatico ad `ARMED_WAITING` al rilascio di capitale. |
| **`COOLDOWN`** | Sì | No | N/A | No | Pausa post-chiusura (`cooldown_bars` / `cooldown_sec`). |
| **`PAUSED_MANUAL`** | Sì | No | Sì | No | Pausa esplicita operatore. |
| **`QUARANTINED`** | Sì (shadow) | No | Sì (chiusura) | No | Auto-demotion (Sez. 4.3) o `CAPITAL_FLOOR` (`C_i < C_min`). |

### 3.3 Capital-Cap Gate, Policy di Sospensione e Arbitraggio Deterministico

1. **Capital-Cap Gate**: un `OpenIntent` di un bot in `ARMED_WAITING` acquisisce un lease solo se TUTTE le condizioni sono vere (per `POOL_DEMO`):
   * **Tetto capitale**: `allocated_capital + C_i <= capital_cap_eur`.
   * **Cap valuta/direzione (D5)**: per ciascuna valuta G8 coinvolta (base e quota, con direzione opposta) e direzione netta: `ccy_dir_allocated(ccy, dir) + C_i <= ccy_dir_cap_pct * capital_cap_eur / 100` (`15.000 EUR`).
   * **Margine reale (controllo secondario)**: `current_used_margin + est_margin_bot <= account_equity * max_margin_usage_pct / 100` e `projected_margin_level >= min_margin_level_pct`.
   * **Rischio**: `lots >= 0.01` dopo sizing su `C_i` (Sez. 2.1, regola 6).
   * Per `POOL_LIVE` valgono le regole di Sez. 4.1 (slot `K_max_live`, margine su equity conto, `R16_CCY_EXPOSURE`, `max_same_ccy_dir_bots` come conteggio).
2. **Calcolo esposizione per valuta**: un trade `BUY EURUSD` con capitale `C_i` somma `C_i` a (`EUR`, `LONG`) e a (`USD`, `SHORT`). Un trade `SELL` inverte le direzioni.
3. **Policy di Sospensione Configurabile**:
   * **`STRICT_GLOBAL_SUSPEND` (Default)**: quando `allocated_capital + min_C_among_waiting > capital_cap_eur`, tutti gli altri bot `ARMED_WAITING` passano atomicamente in `SUSPENDED_NO_SLOT` fino al rilascio di capitale.
   * **`PER_BOT_CAPITAL_ADMISSION` (Alternativa)**: sospende selettivamente solo i bot non finanziabili (`SUSPENDED_CAPITAL_CAP`) o bloccati dal cap valuta/direzione (`SUSPENDED_CCY_CAP`).
4. **Arbitraggio Deterministico Anti-Starvation**: quando `M` candidati eccedono la capienza nello stesso ciclo, lo scheduler scarta quelli bloccati dai cap e ordina per punteggio decrescente:
   $$\text{Score}_i = w_1 \cdot Q_{\text{rolling},i} + w_2 \cdot \text{RR}_{\text{norm},i} + w_3 \cdot \text{Aging}_i - w_4 \cdot \text{Overlap}_i$$
   con $Q_{\text{rolling},i}$ qualità statistica recente (Sharpe/PF normalizzato), $\text{RR}_{\text{norm},i}$ rapporto rendimento/rischio, $\text{Aging}_i$ attesa dall'ultimo slot, $\text{Overlap}_i$ penalità di correlazione con le posizioni attive. Tie-breaker deterministico `(last_trade_ts_asc, strategy_id_asc)`.
   Con 100 slot la contesa è rara; l'arbitraggio resta attivo solo a capitale prossimo al tetto.
5. **Resilienza al Riavvio**: `MultiAgentScheduler` attende `Reconciler` ([ALG-03](../03_algoritmi_core/ALG-03_execution_engine_reconciler_e_replicatore.md)), ricostruisce lease da `magic32` attivi e da `journal.db` (`scheduler_leases`, `agent_capital`), verifica `C_i` contro i deal storici, poi abilita nuove ammissioni.

---

## 4. Ciclo di Vita Bot e Pipeline di Promozione `Demo -> Live`

### 4.1 Pool Demo con Scheduler e Pool Live con Regole Proprie

> [!IMPORTANT]
> **Lo `MultiAgentScheduler` opera su entrambi i pool, con modelli distinti (D3).** `POOL_DEMO` usa il modello capitale per bot (tetto `100.000 EUR`, `K_max` nominale `100`). `POOL_LIVE` usa regole proprie e separate (sotto). La separazione è netta: nessun parametro di capitale Demo si applica a Live.

| Aspetto | `POOL_DEMO` | `POOL_LIVE` |
| :--- | :--- | :--- |
| Conto | `TickmillEU-Demo`, equity `> 100.000 EUR` | `TickmillEU-Live`, `~1.200 EUR` |
| Modello capitale | `C_i = 1000 + P&L` (compounding), tetto allocato `100.000 EUR` | Equity conto; sizing `1%` dell'equity |
| Slot | `K_max` derivato dal capitale (nominale `100`) | `K_max_live = 3` (configurabile) |
| Cap esposizione | `15%` del tetto per valuta/direzione (in EUR) | `R16_CCY_EXPOSURE` + `max_same_ccy_dir_bots = 2` |
| Bot per simbolo | Nessun limite | Governato da `K_max_live` e dai cap |
| Blocco `R02_LIVE_LOCK` | No | Sì |
| Margine reale | Controllo secondario | Vincolo primario (`15%` equity, Margin Level `>= 250%`) |

* **Conseguenza sul Promotion Gate**: in Demo i bot contendono capitale raramente (100 slot), in Live molto più spesso (3 slot). Le metriche di promozione sono per-bot e indipendenti dagli slot; dopo il passaggio si valutano le prestazioni effettive sotto lo scheduler Live. Nota: solo un sottoinsieme dei bot promossi potrà operare contemporaneamente in Live (D16).
* **Normalizzazione metriche**: DD% e rendimento di un bot Demo sono calcolati su `C_i` corrente (compounding) e riportati anche su base `1000 EUR` per confronto omogeneo tra bot.

### 4.2 FSM di Maturità e Promotion Gate Oggettivo

```text
[CANDIDATE (Offline)] ──(Plateau + WF + Stress L2)──► [DEMO_PROBATION (POOL_DEMO)]
                                                             │
       ┌◄───────(Ri-ottimizzazione / Reset)───────┐          │ (Promotion Gate PASS)
       ▼                                          │          ▼
[QUARANTINED] ◄──(Auto-Demotion Trigger)── [LIVE_ACTIVE] ◄──(Conferma Operatore)── [PROMOTION_READY]
       │
       └──(Archiviazione manuale)──► [RETIRED]
```

`PromotionEvaluator` valuta il passaggio `DEMO_PROBATION -> PROMOTION_READY` sui deal netti reali in `telemetry.db` (`profit + commission + swap + fee`):

| Metrica di Promozione | Soglia Default | Scopo / Protezione |
| :--- | :---: | :--- |
| **Operazioni chiuse minime (`min_closed_trades`)** | `>= 30` | Significatività statistica minima |
| **Giorni operativi minimi (`min_active_days`)** | `>= 20` | Esposizione a regimi di mercato e rollover |
| **Profit Factor netto (`min_profit_factor`)** | `>= 1.30` | Margine oltre costi RAW e slippage |
| **Profitto netto cumulativo (`min_net_pnl`)** | `> 0.0 EUR` | Positività netta |
| **Drawdown massimo bot (`max_bot_dd_pct`)** | `<= 3.0%` (su `C_i` di picco, `30 EUR` a `C = 1000`) | Contenimento rischio locale |
| **System Quality Number (`min_sqn`)** | `>= 1.20` | Consistenza R-multipli |
| **Drift vs Replay L2 (`max_replay_drift_pct`)** | `<= 30%` | Coerenza forward vs simulatore deterministico |
| **Anomalie esecuzione (`max_critical_errors`)** | `0` | Affidabilità operativa su Bridge MT5 |
| **Capitale (`min_capital_ratio`)** | `C_i >= bot_capital_base_eur` | Il bot non è in perdita netta sul capitale iniziale |

> [!IMPORTANT]
> **Promozione Human-in-the-Loop**: `auto_promote_to_live = false`. Al superamento il bot passa in `PROMOTION_READY`, invia alert via `AlertService` ([ALG-05](../03_algoritmi_core/ALG-05_persistenza_dual_db_ops_e_hardening.md)) e richiede conferma esplicita dell'operatore (nel rispetto di `R02_LIVE_LOCK`) per creare/migrare l'istanza su `POOL_LIVE`. Il capitale in Live NON eredita `C_i` Demo.

### 4.3 Auto-Demotion e Quarantena

Un bot è trasferito in `QUARANTINED` (nuove aperture bloccate; chiusura posizione opzionale) se si verifica almeno una condizione:

1. `consecutive_sl >= max_consecutive_sl` (default `3` in Live, `5` in Demo);
2. `bot_dd_pct >= max_bot_dd_pct_live` (default `2.5%` in Live) oppure `>= 6.0%` in Demo (su `C_i`);
3. `rolling_20_pf < 0.85` sugli ultimi `>= 20` trade chiusi;
4. **`C_i < C_min`** (`CAPITAL_FLOOR`, solo `POOL_DEMO`).

---

## 5. Specifica Interfaccia Grafica (`UI` Qt 6.8.3): Grafico Temporale Scorrevole Multi-Bot

### 5.1 Pannello `AgentTimelineDock` e Widget OpenGL `AgentTimelineWidget`

Pannello dockabile **`AgentTimelineDock`** (ospitante `AgentTimelineWidget : QOpenGLWidget`, staccabile su monitor secondario, workspace di [UI-01](../04_interfaccia_utente/UI-01_shell_jarvis_chart_opengl_e_blotter.md), tema HUD **J.A.R.V.I.S.** `#020408` / `#00E5FF`). Legge solo proiezioni *read-only* dallo snapshot `TripleBuffer` a `20-30 Hz`.

```text
+---------------------------------------------------------------------------------------------------------------+
| POOL: [DEMO] | SLOT: 37/100 | CAPITALE: 37.420€ / 100.000€ | ATT: 37 WAIT: 45 SOSP: 0 | P&L 4h: +41.12€      |
| ZOOM: [15m][1h][4h*][12h][24h][7d] | [● LIVE FOLLOW] | FILTRO: [Tutti|Live|Demo|Attivi] | ORDINA: [Efficienza*▼] | GRUPPO: [Nessuno▼] |
| CAP VALUTA/DIR: EUR L 11.2k/15k | USD S 14.8k/15k | GBP L 6.1k/15k | ...                                      |
+--------------------+----------------------------------------------------------------------------+-------------+
| BOT (SX FISSA)     | TIMELINE SCORREVOLE OPENGL (Asse X = Tempo Server, scorre <- verso sx) | NOW | P&L FINESTRA|
+--------------------+--------------------------------------------------------------------+-----+-------------+
| [D] #101 EURUSD NO | ------░░░░░░░░░░███████(+2.33€)███████░░░░░░░░░░-------------------| NOW | +2.33€ (1W) |
| [D] #102 EURUSD MS | ------░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░------████(~+0.45€)█| NOW | +0.45€ (1A) |
| [D] #103 USDJPY MS | -█████(-0.82€)█████░░░░░░░░░░░░░░░░░░░░░░░░░░░░--------------------| NOW | -0.82€ (1L) |
| ... (scroll vert. virtualizzato, 100+ righe)  (banda ambra = periodi capitale/cap saturo)           |     |             |
+--------------------+--------------------------------------------------------------------+-----+-------------+
```

### 5.2 Regole di Rendering Multi-Linea, Evidenziazione e Etichette P&L

| Elemento Visivo | Specifica Grafica e Comportamento |
| :--- | :--- |
| **Colonna Fissa Sinistra (`~230 px`)** | Rank efficienza (`#1..#N`), badge `[L]`/`[D]`, `#ID`, simbolo, sigla strategia (`NO`/`MS`/`EA`), pill stato (`ACTIVE`, `WAIT`, `SUSP`, `COOL`, `QUAR`, `PROMO`), `C_i` corrente (es. `1.084€`) e micro-indicatore efficienza. |
| **Virtualizzazione Righe** | Solo le righe visibili (+ buffer di 5) sono renderizzate; scroll verticale fluido con `100+` bot; raggruppamento opzionale per simbolo o per stato. |
| **Ordinamento per Efficienza (Default — D14)** | Le righe sono ordinate di default per `efficiency_score` decrescente calcolato nel Core (`SQN`, `PF` netto, rendimento normalizzato su `1000 EUR` penalizzato per `DD%`; tie-breaker `net_pnl_norm_desc, strategy_id_asc`): bot più efficienti in alto, meno efficienti in basso, bot senza trade chiusi / `QUARANTINED` in coda. **Anti-jitter**: il riordino avviene solo a chiusura trade (mai su P&L floating a `25 Hz`). Selettore opzionale `Efficienza* | P&L | Simbolo | Stato | ID`. |
| **Asse Temporale (OpenGL)** | Ancorato a `server_time_msc` (`ClockSync`). Con `LIVE FOLLOW` il bordo destro `NOW` avanza continuamente. |
| **Linea Bot `ARMED_WAITING`** | Linea continua `1 px` blu elettrico attenuato (`rgba(0,136,255,0.35)`). |
| **Linea Bot `SUSPENDED_NO_SLOT`** | Linea tratteggiata `1 px` ambra tenue (`rgba(255,176,0,0.35)`) + banda di sfondo (`rgba(255,176,0,0.05)`) negli intervalli di capitale saturo o cap valuta/direzione attivo. |
| **Linea Bot `ACTIVE_IN_TRADE`** | Segmento spesso **`5 px`** con *glow* lungo `[open_ts_msc .. close_ts_msc]` (o fino a `NOW`): **`#00FFAA`** se `net_pnl >= 0`, **`#FF2244`** se `< 0`; bordo pulsante se aperta; marker `▲`/`▼` all'ingresso. |
| **Etichetta P&L Sopra la Linea** | Monospace tabellare (`+2.33 €`, `-0.82 €`; trade aperto prefisso `~`). **Anti-collisione**: se segmento `< 48 px`, micro-badge o nascosta; con densità alta (>60 righe) l'etichetta è mostrata solo per segmenti `>= 64 px` e a hover. Il tooltip mostra sempre il dettaglio. |
| **Colonna Fissa Destra (`~125 px`)** | P&L netto cumulativo finestra, trade / Win Rate, micro-barra verso soglia promozione per bot `DEMO_PROBATION` (`22/30`). |
| **Barra Cap Valuta/Direzione** | Per ciascuna (valuta G8, direzione): capitale allocato / `15.000 EUR`, colore ambra oltre `80%`, rosso al `100%`. |

### 5.3 Interazioni Operatore

* **Pan & Zoom**: rotella e selettori `15m | 1h | 4h | 12h | 24h | 7d`; il trascinamento orizzontale disattiva `LIVE FOLLOW`.
* **Crosshair & Tooltip Completo**: `Bot, Simbolo, Direzione, Lotti, Open/Close Time, Entry/Exit, Durata, Lordo, Comm+Swap, Netto EUR, C_i all'apertura, Motivo Chiusura (TP/SL/BE/TS/TimeStop/Manual)` o motivazione sospensione (`Capitale 99.4k/100k`, `Cap USD SHORT 15k/15k`).
* **Click-to-Inspect & Azioni Rapide**: click su segmento/riga sincronizza `FinancialChartWidget` ([UI-01](../04_interfaccia_utente/UI-01_shell_jarvis_chart_opengl_e_blotter.md)); menu contestuale: `Pausa/Riprendi`, `Promuovi a Live` (se `PROMOTION_READY`), `Chiudi Posizione`, `Reset Capitale Bot`.

---

## 6. Persistenza Dual-DB WAL e Estensione Contratto `CTR-01`

### 6.1 Estensioni Schema SQLite Dual-DB ([ALG-05](../03_algoritmi_core/ALG-05_persistenza_dual_db_ops_e_hardening.md))

1. **`journal.db` (`synchronous=FULL`, scrittura sincrona Core Thread)**:
   * `scheduler_leases(pool_id TEXT, strategy_id INTEGER, slot_index INTEGER, state TEXT, client_order_id INTEGER, position_id INTEGER, reserved_margin_est REAL, allocated_capital_eur REAL, updated_ts_msc INTEGER, PRIMARY KEY(pool_id, strategy_id))`
   * `agent_capital(pool_id TEXT, strategy_id INTEGER, capital_eur REAL, net_pnl_cum REAL, last_update_ts_msc INTEGER, last_deal_id INTEGER, PRIMARY KEY(pool_id, strategy_id))`
   * `agent_lifecycle(strategy_id INTEGER PK, pool_mode TEXT, maturity_state TEXT, promoted_at_msc INTEGER, quarantine_reason TEXT, params_hash TEXT)`
2. **`telemetry.db` (`synchronous=NORMAL`, scrittura asincrona `PersistenceWriter`)**:
   * `bot_activity_segments(segment_id INTEGER PK, pool_id TEXT, strategy_id INTEGER, account_id INTEGER, symbol TEXT, side TEXT, open_ts_msc INTEGER, close_ts_msc INTEGER, volume REAL, entry_price REAL, exit_price REAL, gross_pnl REAL, commission REAL, swap REAL, net_pnl REAL, capital_at_open_eur REAL, close_reason TEXT, is_open INTEGER)` con indice su `(open_ts_msc, close_ts_msc)` per ripristino timeline fino a `7d`.
   * `scheduler_events(id INTEGER PK, ts_msc INTEGER, pool_id TEXT, strategy_id INTEGER, from_state TEXT, to_state TEXT, allocated_capital_eur REAL, capital_cap_eur REAL, active_slots INTEGER, detail TEXT)`.
   * `ccy_exposure_samples(ts_msc INTEGER, pool_id TEXT, ccy TEXT, direction TEXT, allocated_eur REAL)`.

### 6.2 Snapshot `TripleBuffer` e Estensione Contratto `CTR-01` (ID promossi in `CTR-01` v2.4)

Il `UiSnapshot` a `25 Hz` è esteso con `SchedulerTimelineSnapshot` (stato dei pool, capitale allocato/tetto, esposizione per valuta/direzione, stato, `C_i`, `efficiency_score` ed `efficiency_rank` per agent, segmenti aperti live, ring delta chiusure). Con 100 bot lo snapshot usa codifica compatta (array di struct fisse, nessuna allocazione dinamica nel Core).

| Asse `CTR-01` | ID Riservati | Descrizione Sintetica |
| :--- | :--- | :--- |
| **Comandi (`CMD`)** | `CTR-01-CMD-26..31` | `CMD-26` Aggiorna parametri Scheduler (capitale, policy); `CMD-27` Promuovi Bot `DEMO->LIVE` (con conferma); `CMD-28` Pausa/Quarantena Agent; `CMD-29` Forza Rilascio/Riconciliazione Lease; `CMD-30` Query storico segmenti (`15m..7d`); `CMD-31` Sincronizza Chart su Bot/Segmento. |
| **Parametri (`PRM`)** | `CTR-01-PRM-15..20`, `PRM-23` | `PRM-15` `capital_model` (`bot_capital_base_eur`, `capital_cap_eur`, `C_min`, `C_max`); `PRM-16` `suspension_policy`; `PRM-17` `arbitration_weights`; `PRM-18` `promotion_gate_thresholds`; `PRM-19` `auto_demotion_thresholds`; `PRM-20` `timeline_window_and_filters` (include `sort_mode`, default `EFFICIENCY_DESC`); `PRM-23` `ccy_dir_cap_pct` e `max_bots_per_symbol`. |
| **Output (`OUT`)** | `CTR-01-OUT-11..12` | `OUT-11` `SchedulerPoolSnapshot` (`25 Hz`, *latest-only*, include capitale e cap valuta); `OUT-12` `BotActivitySegment[]` live + delta. |
| **Stati (`STA`)** | `CTR-01-STA-07..08` | `STA-07` `SCHEDULER_CAPITAL_FULL` (pool al tetto); `STA-08` `AGENT_PROMOTION_PENDING`. |
| **Errori (`ERR`)** | `CTR-01-ERR-09..11`, `ERR-14..15` | `ERR-09` `ERR_SCHED_NO_SLOT_OR_BUDGET`; `ERR-10` `ERR_AGENT_AUTO_QUARANTINED` (`ALARM`); `ERR-11` `ERR_PROMOTION_GATE_FAILED` (`WARN`); `ERR-14` `ERR_SCHED_CCY_DIR_CAP` (`INFO`); `ERR-15` `ERR_AGENT_CAPITAL_FLOOR` (`ALARM`). |

---

## 7. Criteri di Verifica (`VER`) e Scomposizione Pre-Implementazione

Prima di qualificare la funzionalità (`SW_VERIFIED`):

1. **Determinismo & Contesa Multi-Slot (`ReplayAdapter L2`)**: `100` bot su `20` simboli con collisione nello stesso millisecondo; verifica `allocated_capital <= capital_cap_eur` in ogni istante, zero violazioni cap valuta/direzione e hash `FNV-1a` bit-identico su due run.
2. **Invariante Capitale e Compounding**: sequenza di trade vincenti/perdenti su un bot; verifica `C_i = clamp(1000 + net_pnl_cum, ., C_max)`, aggiornamento solo a lease rilasciato, nessun effetto del P&L floating, quarantena a `C_i < C_min`.
3. **Cap Valuta/Direzione**: scenario con più bot `BUY EURUSD`, `BUY EURJPY`, `BUY EURGBP`; verifica che l'ammissione si fermi a `15.000 EUR` per (`EUR`, `LONG`) e che `SUSPENDED_CCY_CAP` sia reversibile.
4. **Continuità Indicatori in `SUSPENDED_NO_SLOT`**: `EMA200`, `BB`, `RSI`, `ATR` di un bot sospeso per 100 barre vs gemello mai sospeso (differenza `0.0`).
5. **Fault-Injection Slot Lease & Recovery**: rilascio su `REJECTED`, blocco `LOCKED_UNKNOWN` su `10012` fino a `Reconciler`, ricostruzione esatta di lease e `C_i` dopo riavvio con posizioni aperte.
6. **Promotion Gate & Auto-Demotion**: blocco promozione con `< 30` trade o `PF < 1.30`, transizione `DEMO_PROBATION -> PROMOTION_READY -> LIVE_ACTIVE` con conferma, trigger `QUARANTINED` su DD/SL consecutivi.
7. **Stress Test Bridge 20 Simboli e 100 Bot**: RTT `p99` canale `EXEC` con `Binary v2` su 20 simboli e `100` posizioni aperte; `>= 60 FPS` su `AgentTimelineWidget` con `100` bot e `20.000` segmenti in finestra `7d` (`--capture-ui` senza clipping).
8. **Modalità Conto**: verifica che il conto Demo sia in hedging e che ogni bot operi con un proprio `magic32` senza interferenze di netting.
9. **Scomposizione Documentale `GOV-01`** (completata in `S0`): dettaglio algoritmico in [ALG-06](../03_algoritmi_core/ALG-06_multi_scheduled_agent_scheduler.md), interfaccia in [UI-03](../04_interfaccia_utente/UI-03_agent_timeline_dock.md), ID promossi in [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md) v2.4 (incluso nuovo `ERR-16 ERR_SCHED_ACCOUNT_NOT_HEDGING`), [GLOSSARIO.md](../GLOSSARIO.md) aggiornato; esecuzione secondo [PLAN-03](../08_piani_e_manuali/PLAN-03_piano_sviluppo_scheduler_arc02.md). In caso di conflitto di dettaglio prevalgono `ALG-06`, `UI-03` e `CTR-01` (`GOV-01` Sez. 6.3).

---

## 8. Cluster Multi-PC, Nodo AI `AA-LT` e Sentiment Analysis

### 8.1 Topologia e Ruoli dei Nodi

| Nodo | Ruolo | Host / IP / Porta | Componenti | Può inviare ordini |
| :--- | :--- | :--- | :--- | :---: |
| **MASTER** | Unico host di trading | `DESKTOP-I2FAQVI` (`192.168.1.74`) | `app_gui`/`app_headless`, `Mt5TcpServer` (solo `127.0.0.1:26500`), MT5, `MultiAgentScheduler`, `CapitalLedger`, `journal.db`, `telemetry.db` | **Sì** |
| **`PC-109`** (GPU) | Servizio AI & Sentiment | `PC-109` (`192.168.1.109`, porta `11434`) | Ollama LLM (`qwen3.8:27b`), servizio REST Ollama + worker/inferenza C++20 (`ONNX Runtime` C++, zero Python) | No |
| **WORKER-CPU** (altri PC) | Calcolo distribuito | LAN privata whitelisted | `app_optimizer` (Replay L2, Walk-Forward, Plateau), job batch | No |

> [!IMPORTANT]
> **Invarianti Cluster**: (1) solo il MASTER detiene `epoch`/lease e può emettere `PLACE_ORDER`; (2) i worker NON DEVONO accedere a MT5 né a `journal.db`; (3) il Bridge MT5 resta su `127.0.0.1`; (4) l'indisponibilità di un worker NON DEVE fermare né alterare il trading; (5) nessun ordine può originare dal solo sentiment o da output AI: `RiskManager` resta autoritativo.

### 8.2 Protocollo LAN `AI-Link`

* Riusa framing `16 B` e handshake HMAC-SHA256 + DPAPI di [INT-01](../02_hardware_interfacce/INT-01_protocollo_wire_e_sicurezza_bridge.md) con nuovo canale logico `WORKER`; messaggi `SENTIMENT_QUERY`, `INFER_REQUEST`, `JOB_SUBMIT`, `JOB_RESULT`, `PING/PONG`.
* Bind solo su interfaccia LAN privata (vietato `0.0.0.0`, nessuna esposizione Internet); allowlist host (`AA-LT` e nodi in `cluster_nodes`); timeout e backoff esponenziale.
* Stati nodo: `NODE_ONLINE`, `NODE_DEGRADED`, `NODE_OFFLINE` da heartbeat.

### 8.3 Sentiment Analysis come Feature di Bridge

* `SentimentService` (client Qt-free) mantiene una cache read-only di `SentimentSnapshot { scope (simbolo | valuta G8), score [-1,+1], confidence [0,1], ts_msc, model_version, source, ttl_ms }`, prodotta tramite il servizio Ollama attivo su `PC-109` (`http://192.168.1.109:11434/api/generate` con modello `qwen3.8:27b`) tramite client REST nativo C++20 `WinHTTP` + `nlohmann/json` (zero Python).
* Uso consentito: filtro di ingresso, feature per modelli ONNX, peso `w_sent` nello `Score` di Sez. 3.3. Uso vietato: generare ingressi autonomi.
* **Fallback**: snapshot scaduto o nodo offline -> `SENTIMENT_STALE`, score neutro `0`, nessun filtro.
* **Determinismo**: in `ReplayAdapter` il sentiment è letto da dataset storico timestampato (nessun lookahead); in Live/Demo ogni snapshot è registrato in `telemetry.db.sentiment_snapshots`.

### 8.4 Intelligenza Artificiale (ONNX/ML)

* Inferenza su `AA-LT` o locale come **solo filtro**; modello ammesso solo se `ROC AUC > 0.50` out-of-sample (regola `AGENTS.md`), con `model_version`, hash e Model Card; fallback locale o disattivazione se `AA-LT` è offline.
* Con 100 bot il carico di inferenza è mediato per simbolo (una inferenza per simbolo e barra, condivisa tra i bot dello stesso simbolo).

### 8.5 Estensioni Persistenza e Contratto `CTR-01` (ID promossi in `CTR-01` v2.4)

* `telemetry.db`: `sentiment_snapshots(ts_msc, scope, score, confidence, model_version, source)` e `cluster_events(ts_msc, node, from_state, to_state, detail)`.
* ID riservati: `CTR-01-CMD-32` (abilita/disabilita sentiment per bot/pool), `CMD-33` (sottometti job a nodo), `PRM-21` (`cluster_nodes`, allowlist, `ttl`), `PRM-22` (`sentiment_weights`), `OUT-13` (`ClusterNodeStatus[]`, `SentimentSnapshot[]`), `STA-09` (`AI_NODE_DEGRADED`), `ERR-12` (`ERR_AI_NODE_UNREACHABLE`, `WARN`), `ERR-13` (`ERR_SENTIMENT_STALE`, `INFO`).
* UI: badge stato nodi e sentiment nella barra superiore di `AgentTimelineDock`.

### 8.6 Verifiche Aggiuntive (`VER`)

`AA-LT` offline -> trading invariato; sentiment scaduto -> fallback neutro; replay con sentiment storico bit-identico; host fuori allowlist rifiutato in HMAC; nessun ordine originato da worker.

---

## 9. Questioni Aperte e Decisioni Rinviate

Le decisioni D1..D21 sono chiuse e confermate (Sez. 0). Nessuna questione aperta bloccante; la taratura post-Demo dei pesi di arbitraggio e di `efficiency_score` è tracciata in [ALG-06](../03_algoritmi_core/ALG-06_multi_scheduled_agent_scheduler.md) Sez. 11.
