---
document_id: ALG-06
tipo: ALG
titolo: MultiAgentScheduler, CapitalLedger, UniverseSelector, PromotionEvaluator e SentimentService (Core Qt-Free)
descrizione: Specifica algoritmica dello scheduler multi-bot ARC-02 (FSM 9 stati, Slot Lease 2-fasi, Capital-Cap Gate, arbitraggio deterministico), modello capitale per bot con compounding, universo FX-20, promozione Demo->Live con efficiency_score, sentiment WinHTTP verso AA-LT e client AI-Link, 100% C++20 zero Python.
versione: "1.1"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Core Scheduler & Capital
ultimo_aggiornamento: 2026-11-27
supersedes: "ALG-06 v1.0"
dipendenze:
  - ARC-01
  - ARC-02
  - INT-01
  - ALG-01
  - ALG-02
  - ALG-03
  - ALG-04
  - ALG-05
  - CTR-01
relazioni_core_ui:
  - CTR-01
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
  - src/strategy/strategy_host.cpp
  - src/bridge/replay_adapter.cpp
---

# MultiAgentScheduler, CapitalLedger e PromotionEvaluator (`ALG-06`)

## 1. Scopo e Confini di Responsabilità

Questo modulo implementa nel **Core Domain** (Dominio 2 di [ARC-01](../01_architettura/ARC-01_architettura_sistema_cpp_terminal.md)) l'orchestrazione multi-bot definita in [ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md):

| Componente | Responsabilità | Fuori Perimetro |
| :--- | :--- | :--- |
| `CapitalLedger` | Capitale virtuale `C_i` per bot, compounding, cap valuta/direzione, sizing | Calcolo margine broker (delegato a `CALC_MARGIN` / `SymbolSpecCache`) |
| `UniverseSelector` | Ammissibilità delle 20 coppie FX-G8 per bot in funzione di `C_i` | Sottoscrizione simboli MT5 (`INT-02`) |
| `MultiAgentScheduler` | FSM per bot, Capital-Cap Gate, Slot Lease 2-fasi, arbitraggio, sospensione, recovery | Controlli pre-trade `R00..R19` (`ALG-02`), invio ordini (`ALG-03`) |
| `PromotionEvaluator` | Promotion Gate, `efficiency_score` / `efficiency_rank`, Auto-Demotion | Attivazione Live automatica (vietata) |
| `SentimentService` | Client REST `WinHTTP` verso Ollama `AA-LT`, cache `SentimentSnapshot`, fallback | Generazione di ingressi autonomi (vietata) |
| `AiLinkClient` | Canale LAN `WORKER` HMAC/DPAPI verso nodi cluster | Accesso worker a MT5 / `journal.db` (vietato) |

> [!IMPORTANT]
> **Vincoli Tassativi**:
> 1. **Zero Python (D13)**: 100% C++20 (`/std:c++20 /W4 /permissive- /fp:precise`), nessun processo, script o bridge Python in alcun componente di questo modulo né sui nodi da esso interrogati.
> 2. **Qt-Free & Headless**: `src/scheduler/` e `src/ai/` NON DEVONO includere header Qt; DEVONO compilare in `cpp_terminal_core` ed eseguire in `app_headless.exe` e `cpp_terminal_tests.exe`.
> 3. **Determinismo**: vietato iterare `std::unordered_*` nel percorso decisionale; tempo letto solo da `IClock`; ordinamenti con chiavi intere quantizzate; hash `FNV-1a` bit-identico tra `LiveBrokerAdapter` e `ReplayAdapter L2`.
> 4. **Autorità `RiskManager`**: un lease ammesso NON bypassa `R00..R19`; un rifiuto `RiskManager` rilascia il lease nello stesso ciclo.
> 5. **Incolumità Posizioni Aperte**: `Modify`, `Break-Even`, `Trailing`, `Time-Stop`, chiusura venerdì e `CLOSE_POSITION` non transitano mai dallo scheduler.
> 6. **Invariante di Capitale**: in ogni istante di ammissione `sum(C_i dei lease attivi) <= capital_cap_eur` per `POOL_DEMO`; `C_i` è immutabile durante un lease.

---

## 2. Modello Dati Canonico (`scheduler_types.hpp`)

| Entità / Tipo | Campi Chiave | Unità | Vincoli e Invarianti |
| :--- | :--- | :--- | :--- |
| `PoolId : uint8_t` | `Demo = 0`, `Live = 1` | — | Nessun parametro di capitale Demo si applica a Live |
| `AgentScheduleState : uint8_t` | `WarmingUp`, `ArmedWaiting`, `SlotReserved`, `ActiveInTrade`, `LockedUnknown`, `SuspendedNoSlot`, `Cooldown`, `PausedManual`, `Quarantined` | — | 9 stati canonici di [ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) Sez. 3.2 |
| `AgentMaturityState : uint8_t` | `Candidate`, `DemoProbation`, `PromotionReady`, `LiveActive`, `Quarantined`, `Retired` | — | Transizione `PromotionReady -> LiveActive` solo via `CMD-27` |
| `SuspendReason : uint8_t` | `None`, `CapitalCap`, `CcyDirCap`, `MarginReal`, `KMaxLive`, `AccountNotHedging` | — | Valorizzato solo in `SuspendedNoSlot` |
| `QuarantineReason : uint8_t` | `None`, `ConsecutiveSl`, `BotDrawdown`, `RollingPf`, `CapitalFloor`, `Manual` | — | Persistito in `agent_lifecycle.quarantine_reason` |
| `OpenIntent` | `strategy_id`, `pool`, `symbol`, `side`, `sl_price`, `tp_price`, `rr_ratio`, `signal_ts_msc` | prezzo quota, `ms` | `sl_price` obbligatorio (`R13`) |
| `SlotLease` | `pool`, `strategy_id`, `state`, `capital_frozen_eur`, `client_order_id`, `position_id`, `reserved_margin_est`, `updated_ts_msc` | `EUR`, `ms` | `capital_frozen_eur == C_i` all'acquisizione, immutabile |
| `AgentCapital` | `pool`, `strategy_id`, `capital_eur`, `net_pnl_cum`, `last_deal_id`, `last_update_ts_msc` | `EUR` | `capital_eur in [C_min, C_max]` salvo `Quarantined` |
| `AgentEfficiency` | `strategy_id`, `closed_trades`, `pf_net`, `sqn`, `net_pnl_norm_1000`, `max_dd_pct`, `efficiency_score`, `efficiency_rank`, `bucket` | `EUR`, `%` | Ricalcolato solo su chiusura deal o cambio maturità |
| `BotActivitySegment` | `segment_id`, `pool`, `strategy_id`, `symbol`, `side`, `open_ts_msc`, `close_ts_msc`, `volume`, `gross_pnl`, `commission`, `swap`, `net_pnl`, `capital_at_open_eur`, `close_reason`, `is_open` | `ms`, `EUR` | Persistito in `telemetry.db.bot_activity_segments` |
| `SentimentSnapshot` | `scope`, `score`, `confidence`, `ts_msc`, `model_version`, `source`, `ttl_ms` | `[-1,+1]`, `[0,1]` | `score = 0` se `Stale` |
| `ClusterNodeStatus` | `node_id`, `host`, `state` (`Online`/`Degraded`/`Offline`), `last_heartbeat_ms`, `rtt_us` | `ms`, `us` | Solo nodi in allowlist |

* **Capienza Fissa**: tutte le strutture per-agent nel Core e nello snapshot usano array a dimensione fissa `kMaxAgents = 320` (copre il range `strategy_id 101..399`), indicizzati da `strategy_id - 100`; zero allocazioni dinamiche nel percorso a `25 Hz`.

---

## 3. `CapitalLedger` e `UniverseSelector`

### 3.1 Regole del Capitale per Bot (`POOL_DEMO`)

1. **Capitale**: `C_i = clamp(bot_capital_base_eur + net_pnl_cum_i, -inf, C_max)` con `net_pnl_cum_i = sum(profit + commission + swap + fee)` dei deal chiusi con `extract_strategy_id(magic) == i` (`ALG-03`, `compute_position_net_pnl`).
2. **Aggiornamento**: solo alla chiusura netta del trade, dopo il rilascio del lease e prima della successiva ammissione dello stesso bot; il P&L floating NON DEVE mai entrare in `C_i`.
3. **Pavimento**: `C_i < C_min` -> `Quarantined` (`CapitalFloor`, `ERR-15`); ripristino solo via `CMD-28` (`RESET_CAPITAL`, riporta `C_i = bot_capital_base_eur` e azzera `net_pnl_cum`).
4. **Sforamento post-aggiornamento**: nessuna chiusura forzata; sono bloccate solo le nuove ammissioni finché `allocated_capital + C_i <= capital_cap_eur`.
5. **Sizing**: `lots = floor_to_step(risk_money / loss_per_lot_at_SL)` con `risk_money = risk_per_trade_pct / 100 * C_i`; `loss_per_lot_at_SL` da `CALC_PROFIT` cache per simbolo; `lots < volume_min` -> scarto con `ERR-09` causa `LOT_BELOW_MIN`.
6. **Esposizione Valuta/Direzione**: un `BUY BASEQUOTE` con capitale `C_i` somma `C_i` a `(BASE, LONG)` e a `(QUOTE, SHORT)`; un `SELL` inverte. Cap per coppia `(ccy, dir)`: `ccy_dir_cap_pct / 100 * capital_cap_eur` (`15.000 EUR`).
7. **Live (D15)**: in `POOL_LIVE` `C_i` NON è usato né ereditato; il sizing usa `risk_per_trade_pct` dell'equity del conto Live.

### 3.2 Criteri `UniverseSelector` (rivalutati a ogni aggiornamento `C_i` e ogni `60 s`)

| # | Criterio | Formula | Esito se Fallito |
| :-: | :--- | :--- | :--- |
| `U1` | Sostenibilità margine | `margin_min_lot <= 0.055 * C_i` | Simbolo non ammesso per il bot |
| `U2` | Sostenibilità SL | `loss(volume_min, sl_min) <= risk_per_trade_pct / 100 * C_i` | Simbolo non ammesso |
| `U3` | Efficienza costi RAW | `spread_medio_sessione_money + commission_rt <= 0.20 * tp_atteso_money` | Simbolo non ammesso |
| `U4` | Paniere FX-G8 | Base e quota in `{EUR, USD, GBP, JPY, CHF, CAD, AUD, NZD}` | Escluso (`XAUUSD`, indici, crypto esclusi dal pool FX-20 — D17) |

* `GBPAUD` risulta ammesso solo per `C_i >= ~1075 EUR` come conseguenza diretta di `U1` (nessuna eccezione hard-coded).

---

## 4. `MultiAgentScheduler`: FSM, Capital-Cap Gate e Arbitraggio

### 4.1 Transizioni FSM per Bot

| Da | Evento | A | Azione |
| :--- | :--- | :--- | :--- |
| `WarmingUp` | `on_warmup_bar` completato e `bars >= min_warmup_bars` | `ArmedWaiting` | — |
| `ArmedWaiting` | `OpenIntent` + gate OK + vincitore arbitraggio | `SlotReserved` | Congela `C_i`, alloca lease, inoltra a `RiskManager` |
| `ArmedWaiting` | Gate saturo (policy Sez. 4.3) | `SuspendedNoSlot` | Imposta `SuspendReason`, `ERR-09`/`ERR-14` (`INFO`, deduplicato) |
| `SlotReserved` | `RiskManager` reject / broker `Rejected` / `Canceled` | `ArmedWaiting` | Rilascio lease nello stesso ciclo |
| `SlotReserved` | `Filled` | `ActiveInTrade` | Apre `BotActivitySegment` |
| `SlotReserved` / `ActiveInTrade` | `10012` o timeout post-`CMD_ACK` | `LockedUnknown` | Capitale trattenuto fino a esito `Reconciler` |
| `LockedUnknown` | `Reconciler`: posizione aperta / flat | `ActiveInTrade` / `ArmedWaiting` | Ripristino o rilascio lease |
| `ActiveInTrade` | Chiusura netta posizione | `Cooldown` | Chiude segmento, rilascia lease, aggiorna `C_i`, ricalcola `AgentEfficiency` |
| `Cooldown` | `cooldown_bars` / `cooldown_sec` trascorsi | `ArmedWaiting` | — |
| `SuspendedNoSlot` | Rilascio capitale / cap rientrato | `ArmedWaiting` | — |
| qualsiasi (salvo `LockedUnknown`) | `CMD-28 PAUSE` / `RESUME` | `PausedManual` / `ArmedWaiting` | Posizione aperta gestita normalmente |
| qualsiasi | Trigger Auto-Demotion o `CMD-28 QUARANTINE` | `Quarantined` | Nuove aperture bloccate; chiusura opzionale via `CTR-01-CMD-21` |

* In **tutti** gli stati, `StrategyHost` DEVE continuare a invocare `on_bar` / `on_tick` del bot: solo l'emissione di nuovi `OpenIntent` è filtrata dallo scheduler.

### 4.2 Capital-Cap Gate (valutato in sezione critica single-thread del Core)

```text
admit(intent, agent):
  if pool == DEMO:
    require account.margin_mode == HEDGING                      else SUSPEND(AccountNotHedging), ERR-16
    require allocated_capital + C_i <= capital_cap_eur           else SUSPEND(CapitalCap), ERR-09
    for leg in {(base, dir), (quote, opposite(dir))}:
      require ccy_dir_alloc[leg] + C_i <= ccy_dir_cap_eur        else SUSPEND(CcyDirCap), ERR-14
    require used_margin + est_margin <= equity * max_margin_usage_pct / 100
        and projected_margin_level >= min_margin_level_pct      else SUSPEND(MarginReal), ERR-09
    lots = size_on(C_i)                                          ; LOT_BELOW_MIN -> ERR-09, resta ArmedWaiting
  if pool == LIVE:
    require active_live_leases < k_max_live (3)                  else SUSPEND(KMaxLive), ERR-09
    require same_ccy_dir_live_bots(leg) < max_same_ccy_dir_bots (2)
    require margin <= 15% equity, margin_level >= 250%, R02_LIVE_LOCK sbloccato
    lots = size_on(account_equity)
  -> acquire SlotLease(SlotReserved, capital_frozen = C_i) ; forward to RiskManager
```

### 4.3 Policy di Sospensione (`PRM-16`, default `STRICT_GLOBAL_SUSPEND` — D19)

* **`STRICT_GLOBAL_SUSPEND`**: se `allocated_capital + min(C_j tra ArmedWaiting) > capital_cap_eur`, tutti i bot `ArmedWaiting` passano atomicamente in `SuspendedNoSlot (CapitalCap)` e lo stato pool espone `CTR-01-STA-07`.
* **`PER_BOT_CAPITAL_ADMISSION`**: sospende solo i bot non finanziabili o bloccati da cap valuta/direzione; gli altri restano `ArmedWaiting`.
* Il cambio policy (`CMD-26`) è applicato al ciclo successivo, senza effetti sui lease attivi.

### 4.4 Arbitraggio Deterministico Anti-Starvation

Quando nello stesso ciclo di valutazione `M` intenti superano la capienza residua, lo scheduler scarta quelli bloccati dai cap e ordina gli altri per punteggio:

$$\text{Score}_i = w_1 Q_i + w_2 RR_i + w_3 A_i - w_4 O_i + w_{sent} S_i$$

| Termine | Definizione | Default Peso (`PRM-17` / `PRM-22`) |
| :--- | :--- | :---: |
| `Q_i` | `(efficiency_score_i + 125) / 225`, in `[0, 1]`; `0.5` se bucket `NO_DATA` | `w1 = 0.40` |
| `RR_i` | `clamp(rr_ratio / 3.0, 0, 1)` | `w2 = 0.25` |
| `A_i` | `clamp((now_msc - last_lease_release_msc) / 86_400_000, 0, 1)` | `w3 = 0.20` |
| `O_i` | `max` sulle due gambe di `ccy_dir_alloc[leg] / ccy_dir_cap_eur` | `w4 = 0.15` |
| `S_i` | `score * confidence * dir_sign` del `SentimentSnapshot` della coppia (o della valuta base); `0` se `Stale`/disabilitato | `w_sent = 0.15` (D20) |

* **Quantizzazione**: `key_i = llround(Score_i * 1e6)` (intero `int64`); ordinamento per `(key desc, last_trade_ts_msc asc, strategy_id asc)` su `std::vector` con `std::stable_sort`.
* Gli intenti perdenti tornano `ArmedWaiting` (o `SuspendedNoSlot` se il pool risulta saturo) e conservano il segnale solo se la strategia lo riemette alla barra successiva (nessuna coda di intenti differiti).

### 4.5 Recovery al Riavvio

1. Lo scheduler parte in modalità `recovering = true` (nessuna ammissione) ed espone il flag in `CTR-01-OUT-11`.
2. Attende il primo ciclo completo di `Reconciler` (`ALG-03`) su ogni conto `EXEC` del pool.
3. Ricostruisce i lease da posizioni gestite `magic32` (`extract_strategy_id`) e li confronta con `journal.db.scheduler_leases`: posizione senza lease -> lease `ActiveInTrade` con `capital_frozen = agent_capital.capital_eur`; lease senza posizione né ordine -> rilascio; ordini `Unknown` -> `LockedUnknown`.
4. Ricalcola `C_i` dai deal storici in `telemetry.db.deals`; se `|C_i(deal) - C_i(journal)| > 0.01 EUR` i deal sono autoritativi, `agent_capital` viene corretto e si emette un log `WARN` di audit.
5. Imposta `recovering = false` e abilita le ammissioni.

---

## 5. `PromotionEvaluator`, `efficiency_score` e Auto-Demotion

### 5.1 Promotion Gate (`PRM-18`, default confermati — D18)

| Metrica | Soglia | Metrica | Soglia |
| :--- | :---: | :--- | :---: |
| `min_closed_trades` | `>= 30` | `max_bot_dd_pct` (su `C_i` di picco) | `<= 3.0%` |
| `min_active_days` | `>= 20` | `min_sqn` | `>= 1.20` |
| `min_profit_factor` (netto) | `>= 1.30` | `max_replay_drift_pct` | `<= 30%` |
| `min_net_pnl` | `> 0.0 EUR` | `max_critical_errors` | `0` |
| `min_capital_ratio` | `C_i >= bot_capital_base_eur` | `auto_promote_to_live` | `false` |

* Nessun fattore correttivo Demo -> Live sulle soglie (D16). Al superamento: `DemoProbation -> PromotionReady`, stato `CTR-01-STA-08`, alert `AlertService` (`ALG-05`). Al fallimento di una rivalutazione richiesta: `ERR-11`.

### 5.2 `efficiency_score` ed `efficiency_rank` (D14)

Calcolati su deal netti chiusi, normalizzati su base `1000 EUR`:

```text
s_sqn  = clamp(SQN / 3.0, -1, 1)
s_pf   = clamp(PF_net - 1.0, -1, 1)              ; PF_net = +inf se zero perdite -> s_pf = 1
s_ret  = clamp(net_pnl_norm_1000 / 100.0, -1, 1) ; +100 EUR su base 1000 = +1
p_dd   = clamp(max_dd_pct / 6.0, 0, 1)
conf   = min(1, closed_trades / 30)
efficiency_score = conf * (100 * (0.40*s_sqn + 0.30*s_pf + 0.30*s_ret)) - 25 * p_dd     ; range [-125, 100]
```

* **Bucket**: `0 = RANKED` (`closed_trades >= 1`, non `Quarantined`/`Retired`), `1 = NO_DATA` (`closed_trades = 0`), `2 = QUARANTINED / RETIRED`.
* **Ordinamento**: `(bucket asc, llround(efficiency_score * 1e6) desc, llround(net_pnl_norm_1000 * 100) desc, strategy_id asc)`; `efficiency_rank = 1..N` nel bucket `RANKED`, `0` negli altri bucket.
* **Anti-Jitter**: ricalcolo esclusivamente su evento di chiusura deal, cambio di maturità o `CMD-28`; il P&L floating non modifica mai score né rank. Ogni ricalcolo incrementa il contatore monotono `rank_epoch` esposto in `CTR-01-OUT-11`.

### 5.3 Auto-Demotion (`PRM-19`)

| Trigger | `POOL_LIVE` | `POOL_DEMO` |
| :--- | :---: | :---: |
| `consecutive_sl >= max_consecutive_sl` | `3` | `5` |
| `bot_dd_pct >= soglia` (su `C_i` o equity bot) | `2.5%` | `6.0%` |
| `rolling_20_pf < 0.85` (ultimi `>= 20` trade) | Sì | Sì |
| `C_i < C_min` (`CapitalFloor`) | N/A | Sì |

* Ogni trigger produce `Quarantined` con `QuarantineReason`, `ERR-10` (`ALARM`, oppure `ERR-15` per `CapitalFloor`) e alert `AlertService`.

---

## 6. `SentimentService` (`WinHTTP`) e `AiLinkClient` (Zero Python)

### 6.1 `SentimentService`

* **Trasporto**: `WinHTTP` asincrono (riuso pattern `WinHttpTransport` di `ALG-05`) su thread dedicato `sentiment_worker`; nessuna chiamata bloccante nel Core.
* **Richiesta**: `POST http://192.168.1.109:11434/api/generate` con `{ "model": "qwen3.8:27b", "format": "json", "stream": false, "options": { "temperature": 0, "seed": 42 }, "prompt": <testo news + schema> }`; schema di risposta obbligatorio `{ "scope": "EUR|USD|...|EURUSD", "score": float[-1,1], "confidence": float[0,1] }`.
* **Validazione**: parsing `nlohmann/json`; scarto se campi mancanti, `NaN`/`Inf` o fuori range; `model_version` = nome modello + digest Ollama.
* **Cache**: `std::map<scope, SentimentSnapshot>` pubblicata al Core tramite scambio atomico di `std::shared_ptr<const SentimentMap>`; `ttl_ms = 900000` (D20).
* **Fallback**: snapshot assente, scaduto o nodo `Offline` -> `score = 0`, stato `Stale`, `ERR-13` (`INFO`); nessun filtro applicato.
* **Persistenza & Replay**: ogni snapshot valido è scritto in `telemetry.db.sentiment_snapshots`; in `ReplayAdapter` il servizio è sostituito da `HistoricalSentimentFeed` che restituisce solo snapshot con `ts_msc <= now_msc` (zero lookahead).
* **`R20_SENTIMENT_BLACKOUT`**: disabilitato di default (D20); nessuna modifica a `ALG-02` richiesta in questa versione.

### 6.2 `AiLinkClient`

* Framing `16 B` e handshake HMAC-SHA256 + DPAPI di [INT-01](../02_hardware_interfacce/INT-01_protocollo_wire_e_sicurezza_bridge.md) su canale logico `WORKER`; messaggi `PING/PONG`, `SENTIMENT_QUERY`, `INFER_REQUEST`, `JOB_SUBMIT`, `JOB_RESULT`.
* Connessioni solo verso host in allowlist `PRM-21` su interfaccia LAN privata; vietato bind su `0.0.0.0`.
* Heartbeat `1 s`; `Degraded` dopo `3` heartbeat persi, `Offline` dopo `10`; stato `CTR-01-STA-09` se almeno un nodo AI è non `Online`; `ERR-12` alla transizione `Offline`.
* Nessun messaggio `WORKER` può essere tradotto in `PLACE_ORDER`: il dispatcher del canale non ha accesso a `OrderManager` (vincolo strutturale di compilazione).

---

## 7. Persistenza Dual-DB

| Database | Tabella | Chiave | Scrittura |
| :--- | :--- | :--- | :--- |
| `journal.db` (`FULL`) | `scheduler_leases` | `(pool_id, strategy_id)` | Sincrona a ogni transizione di lease |
| `journal.db` (`FULL`) | `agent_capital` | `(pool_id, strategy_id)` | Sincrona a ogni aggiornamento `C_i` |
| `journal.db` (`FULL`) | `agent_lifecycle` | `strategy_id` | Sincrona a ogni cambio maturità / quarantena |
| `telemetry.db` (`NORMAL`) | `bot_activity_segments`, `scheduler_events`, `ccy_exposure_samples` (ogni `60 s`), `sentiment_snapshots`, `cluster_events` | `id` autoincrement | Asincrona via `PersistenceWriter` |

* Migrazioni idempotenti registrate in `schema_migrations`; colonne e indici come da [ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) Sez. 6.1 e 8.5.

---

## 8. Concorrenza, Determinismo e Prestazioni

* **Esecuzione**: valutazione di gate, arbitraggio e FSM nel Core Thread, in un'unica sezione critica per ciclo (`on_bar_closed` / `on_tick` batch); `SentimentService` e `AiLinkClient` girano su thread dedicati e pubblicano verso il Core solo strutture immutabili.
* **Budget**: valutazione completa di `100` intenti simultanei `<= 200 us` (`release-x64`); pubblicazione `OUT-11` senza allocazioni; nessun I/O disco sincrono oltre alle transazioni `journal.db` previste.
* **Determinismo**: stesso input tick/deal/sentiment storico e stessa configurazione -> stesso hash `FNV-1a` su `scheduler_events`, lease e segmenti in due run e tra `debug-x64` / `release-x64`.

---

## 9. Contratto di Interfaccia verso UI

Il modulo comunica esclusivamente tramite [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md):

| Asse `CTR-01` | ID Pertinenti | Descrizione Sintetica |
| :--- | :--- | :--- |
| Comandi (`CMD`) | `CTR-01-CMD-26..33` | Parametri scheduler, promozione Live, azioni agent, rilascio lease, storico segmenti, sync chart, sentiment, job cluster |
| Parametri (`PRM`) | `CTR-01-PRM-15..23` | Modello capitale, policy sospensione, pesi arbitraggio, soglie promozione/demotion, filtri timeline, cluster, sentiment, cap valuta |
| Output (`OUT`) | `CTR-01-OUT-11..13` | `SchedulerPoolSnapshot`, `BotActivitySegment[]`, `ClusterNodeStatus[]` + `SentimentSnapshot[]` |
| Stati (`STA`) | `CTR-01-STA-07..09` | Pool al tetto, promozione in attesa, nodo AI degradato |
| Errori (`ERR`) | `CTR-01-ERR-09..16` | Slot/budget, quarantena, gate fallito, nodo AI, sentiment stale, cap valuta, floor capitale, conto non hedging |

---

## 10. Criteri di Verifica (`VER`)

| Test | Copertura |
| :--- | :--- |
| `test_s1_scheduler_storage` | Migrazioni idempotenti, `PRAGMA` Dual-DB, round-trip lease/capitale |
| `test_s2_capital_universe` | `C_i` solo su chiusura, P&L floating ignorato, floor/cap, cap `EUR LONG 15.000 EUR`, `GBPAUD` via `U1` |
| `test_s3_scheduler_fsm` | `100` bot / `20` simboli stesso ms, invariante capitale, `FNV-1a` bit-identico, indicatori sospesi diff `0.0`, `10012 -> LockedUnknown`, recovery |
| `test_s4_promotion_demotion` | Soglie gate, `efficiency_score`/rank e bucket, anti-jitter, trigger quarantena |
| `test_s5_bridge_20sym_100bot` | Hedging obbligatorio (`ERR-16`), `p99 EXEC` con `100` posizioni |
| `test_s6_sentiment_ailink` | Fallback `Stale`, validazione JSON, replay senza lookahead, allowlist HMAC |

---

## 11. Questioni Aperte e Decisioni Rinviate

* Taratura dei pesi di arbitraggio (`w1..w4`, `w_sent`) e dei coefficienti di `efficiency_score` dopo i primi `30` giorni di `POOL_DEMO`, mantenendo i default normativi fino a nuova revisione.
