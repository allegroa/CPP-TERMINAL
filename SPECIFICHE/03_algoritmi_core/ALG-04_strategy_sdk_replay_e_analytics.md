---
document_id: ALG-04
tipo: ALG
titolo: Strategy SDK C++20, Bot Launcher, ReplayAdapter Deterministico e Performance Report
descrizione: Astrazione IBrokerAdapter condivisa Live/Replay, StrategyHost con hot-reload JSON e warm-up storico, StrategyFactory e catalogo bot (EmaAtrBreakout, NightOwl MR v1.52, MicroScalper v1.20), simulatore L0-L2 bit-identico e reportistica HTML+SVG
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Core Strategy & Backtest
ultimo_aggiornamento: 2026-11-26
supersedes: null
dipendenze:
  - ARC-01
  - ALG-01
  - ALG-02
  - ALG-03
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - src/core/config.hpp
  - src/core/config.cpp
  - src/bridge/broker_adapter.hpp
  - src/bridge/live_broker_adapter.hpp
  - src/bridge/live_broker_adapter.cpp
  - src/bridge/replay_adapter.hpp
  - src/bridge/replay_adapter.cpp
  - src/strategy/strategy.hpp
  - src/strategy/strategy_host.hpp
  - src/strategy/strategy_host.cpp
  - src/strategy/strategy_factory.hpp
  - src/strategy/strategy_factory.cpp
  - src/strategy/params_loader.hpp
  - src/strategy/params_loader.cpp
  - src/strategy/strategies/ema_atr_breakout.hpp
  - src/strategy/strategies/ema_atr_breakout.cpp
  - src/strategy/strategies/night_owl_mr.hpp
  - src/strategy/strategies/night_owl_mr.cpp
  - src/strategy/strategies/micro_scalper.hpp
  - src/strategy/strategies/micro_scalper.cpp
  - src/analytics/performance_report.hpp
  - src/analytics/performance_report.cpp
---

# Strategy SDK C++20, Replay Deterministico e Analytics (`ALG-04`)

## 1. Scopo e Confini di Responsabilità

Questo modulo garantisce che le strategie algoritmiche scritte in **C++20 (`IStrategy`)** eseguano esattamente lo **stesso codice di produzione** sia su conti broker reali (`LiveBrokerAdapter`) sia sul simulatore storico deterministico (`ReplayAdapter`), producendo statistiche istituzionali e report autonomi HTML5+SVG.

> [!IMPORTANT]
> **Vincoli Tassativi di Determinismo e Parità Live ↔ Replay**:
> 1. **Zero Lookahead**: `ReplayAdapter` avanza cronologicamente `SimulatedClock` tick per tick; la strategia può leggere solo serie già chiuse fino all'istante corrente.
> 2. **Determinismo Numerico Bit-Identico**: compilazione `/fp:precise`, divieto assoluto di iterare `std::unordered_*` nel percorso decisionale (usare solo `std::map`/vettori ordinati), PRNG `std::mt19937_64(seed)` fisso e tempo letto unicamente da `IClock` (aritmetica UTC civile pura senza `localtime`).
> 3. **Safe Default Live**: tutti i bot caricati da `config/app.json` (`strategies[]`) partono con `enabled = false` finché non abilitati esplicitamente dall'operatore.

---

## 2. Astrazione Unica `IBrokerAdapter`, `StrategyHost` e `StrategyFactory`

### 2.1 Contratto `IBrokerAdapter` & `IStrategy`

* **`IBrokerAdapter`** espone verso il codice strategico un'unica interfaccia astratta implementata simmetricamente da `LiveBrokerAdapter` e `ReplayAdapter`: `submit_order`, `modify_position`, `close_position`, `cancel_order`, `open_positions`, `pending_orders`, `account_snapshot`, `symbol_spec`, `latest_tick`, `bars`.
* **`IStrategy`**: espone `strategy_id()` (`1..1023`), `type_key()`, `name()`, `default_params()`, `validate_params()`, i callback di ciclo di vita `on_init`, `on_warmup_bar`, `on_tick`, `on_bar`, `on_order_update`, `on_timer`, `on_config_reload`.
* **`StrategyContext`**: isola per `strategy_id` invii (`submit_market_order` con SL obbligatorio), modifica protetta (`modify_position` vincolata a `extract_strategy_id(pos.magic) == strategy_id`), lettura posizioni (`own_open_positions` filtrate su `magic32`) e chiusura selettiva (`close_strategy_positions`).

### 2.2 `StrategyHost`, Warm-Up Storico & Persistenza Configurazione

* **`StrategyHost`**: gestisce il registro ordinato (`std::map<StrategyId, StrategySlot>`) protetto da **`std::recursive_mutex`** (necessario perché in modalità `L0` di `ReplayAdapter::submit_order()` il callback `on_order_update` può rientrare sincronamente dentro `on_bar_closed`).
* Supporta ciclo di vita completo runtime:
  * **Registrazione / Modifica / Rimozione Dinamica**: `register_strategy(..., label)`, `update_strategy(...)` (aggiorna tipo, account, simbolo, TF, etichetta, stato e parametri preservando lo stato caldo se lo stream resta invariato o reinizializzando per ri-backfill se cambia), `unregister_strategy(id, close_open_positions)`, `next_available_strategy_id()`, `close_strategy_positions(id, fallback_account)`.
  * **Abilitazione & Hot-Reload**: `set_strategy_enabled(id, bool)` e `reload_strategy_params(id, json)` validato senza riavviare il processo.
  * **Warm-Up Storico (`on_warmup_bar`)**: `warmup_strategy(id, bars)` e `on_backfill_completed(acc, sym, tf, bars)` alimentano gli indicatori (`EMA 200`, `Bollinger`, `RSI`, `Stochastic`, `ATR`) sulle barre storiche chiuse al termine del backfill senza mai inviare ordini al broker (`warmup_bars_fed` visibile in `StrategyInfo`); a riconnessione dopo un gap di rete `on_backfill_completed` riesegue automaticamente il re-warmup anche a parità di numero barre se `latest_closed_open_msc > last_closed_bar_open_msc`, riallineando gli indicatori.
  * **Timer Live (`on_timer`)**: invocato ogni `1 s` sia nel daemon `app_headless.exe` sia nel loop `MainWindow` di `app_gui.exe`.
* **Persistenza `AppConfig::strategies` & Loader `.set`/`.json`**:
  * `config.hpp/.cpp` carica l'array `"strategies"` da `config/app.json` e `save_strategies_to_config_file()` salva atomicamente (via `.tmp`) la lista aggiornata da `StrategyHost::export_configs()` preservando tutte le altre sezioni del file JSON.
  * `params_loader.hpp/.cpp` espone `load_strategy_params_from_file()` (supporto nativo file MT5 `.set` in UTF-8, UTF-16LE/BE con BOM e formato ottimizzazione `val||start||step||stop||Y`, oltre a `.json` con merge sicuro su `base_params`) e `save_strategy_params_to_json_file()` per import/export diretto da `StrategyDockWidget` e `LaunchBotDialog`.

### 2.3 Catalogo Bot Reali `StrategyFactory` (`Bot26`)

| `type_key` | Classe C++20 | Preset Ufficiali Inclusi | Logica Core & Protezioni |
| :--- | :--- | :--- | :--- |
| **`ema_atr_breakout`** | `EmaAtrStrategy` | `Default (EURUSD M1)` | Incrocio `EMA(9)/EMA(21)`, SL/TP `ATR(14)`, sizing `PositionSizer` (`max_lots=0.08`), reversal con chiusura lato opposto |
| **`night_owl_mr`** | `NightOwlMrStrategy` | `EURUSD M5 Plateau v1.52`, `GBPUSD M5 Plateau v1.52` | Mean reversion notturna `BB + RSI` su `M5`, filtro `ATR` max e spread, filtro venerdì/rollover (`23:50-00:15`), Protezione Londra (`08:00 GMT` BE `+2 pt`), Break-Even, Trailing, circuit breaker giornaliero (`max_daily_loss_money`, `max_consecutive_sl`) |
| **`micro_scalper`** | `MicroScalperStrategy` | `EURUSD M5 v1.20`, `XAUUSD M5 v1.20` | Trend pullback `EMA 200` + pendenza minima (`slope_lookback_bars`), `EMA 21`/`BB(20,2)`, `Stochastic(5,3,3)`, conferma candela, Break-Even dinamico (`+8/+25 pt`), Time-Stop (`max_bars_open`), chiusura venerdì `20:30 GMT`, circuit breaker con `IsTrueStopLossClose` |

---

## 3. Simulatore Storico `ReplayAdapter` (`L0` / `L1` / `L2`)

| Livello (`ReplayFidelity`) | Modello Simulato | Elementi Inclusi |
| :--- | :--- | :--- |
| **`L0_BasicBidAsk`** | Fill ideale su storico | Fill immediato al prezzo Bid/Ask corrente su tick o barre M1 esportate; SL/TP valutati su tick successivi. |
| **`L1_LatencyAndSlippage`** | `L0` + Frizioni di rete/broker | Coda `DelayedCmd` con latenza (`25 ms` default), stress spread (`+extra_spread_pts`), slippage pseudo-casuale deterministico `mt19937_64(seed)`, commissioni e swap. |
| **`L2_BrokerConstraints`** | `L1` + Vincoli completi MT5/Risk | Enforcement completo di `RiskManager` (`R00..R19`), `STOPS_LEVEL`, `FREEZE_LEVEL`, finestra rollover (`23:55–00:10`), `normalize_volume` e check SL/TP gap-safe. |

* **Loader & Generatori Deterministici**: `load_ticks_csv(path, sym)`, `load_bars_m1_csv_as_ticks(path, sym, spread)`, `generate_synthetic_trend_ticks(...)`.
* **Verifica Bit-Identica (`FNV-1a 64-bit`)**: `ReplayReport::deterministic_hash` hashia `ticks_processed`, `bars_closed`, esiti ordini, equity curve e deal; Debug e Release producono hash identico (`0xECE24D33F75363D7` su dataset demo `seed=42`).

---

## 4. `PerformanceReport` & Analytics (M6)

* **`compute_performance_metrics(rep)`**: calcola **Sharpe Ratio**, **Sortino Ratio**, **SQN (System Quality Number)**, **Expectancy**, **Profit Factor**, **Win Rate %**, **Avg Win / Avg Loss**, **Max Drawdown %**, **MFE (Max Favorable Excursion)** e **MAE (Max Adverse Excursion)**.
* **`render_html_report()` / `write_html_report()`**: genera report HTML5 autonomo (zero CDN/dipendenze esterne) in tema dark J.A.R.V.I.S. con tabella KPI, elenco deal e grafico `<svg>` vettoriale inline dell'equity curve.

---

## 5. Contratto di Interfaccia verso UI

Il modulo comunica esclusivamente attraverso [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md):

| Asse `CTR-01` | ID Pertinenti | Descrizione Sintetica |
| :--- | :--- | :--- |
| Comandi (`CMD`) | `CTR-01-CMD-12` (`Enable/Disable`), `CTR-01-CMD-13` (`Hot-Reload JSON`), `CTR-01-CMD-14` (`Replay L0-L2`), `CTR-01-CMD-15` (`Report HTML`), `CTR-01-CMD-19..24` (`Launch/Remove/ClosePos/SaveConfig/LoadExportParams/UpdateBot`) | Controllo ciclo di vita completo bot, lancio/modifica da factory, import/export `.set`/`.json`, chiusura posizioni isolata, persistenza `app.json`, backtest ed esportazione report |
| Parametri (`PRM`) | `CTR-01-PRM-05..07`, `CTR-01-PRM-13..14` | Livello fedeltà `L0/L1/L2`, numero barre `120..500`, editor JSON parametri, specifica lancio bot (`type_key/preset/account/symbol/tf/id`), sorgente replay (`SYNTHETIC \| CSV_FILE`) |
| Output (`OUT`) / Errori (`ERR`) | `CTR-01-OUT-07`, `CTR-01-ERR-06` | Lista `StrategyInfo` (con `type_key`, `label`, `warmup_bars_fed`), 8 KPI Card Replay (`Net P&L..Hash FNV-1a`), errori validazione JSON |

---

## 6. Criteri di Verifica (`VER`)

* Test `test_m5_strategy_replay.cpp` (`TC1..TC5`): parità bit-identica `L0/L1/L2` tra due run e tra preset `debug-x64` e `release-x64`, fedeltà vincoli `L2`, hot-reload JSON, integrazione E2E `EmaAtrStrategy -> LiveBrokerAdapter -> Mt5TcpServer PLACE_ORDER`.
* Test `test_m7_bot_launcher.cpp` (`TC1..TC6`): `StochasticIndicator`, `StrategyFactory` e persistenza `config/app.json`, warm-up storico zero-ordini, `NightOwlMrStrategy v1.52`, `MicroScalperStrategy v1.20` e integrazione E2E multi-bot / multi-timeframe (`M1 + M5`).
* Test `test_m6_hardening_ops.cpp` (`TC4`): verifica formule `Sharpe`/`Sortino`/`SQN`/`MFE`/`MAE` e validità markup HTML5+SVG. Rif. [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md).

---

## 7. Questioni Aperte e Decisioni Rinviate

* Sviluppo campagne **Walk-Forward / Grid & Plateau Multi-Core** sopra `ReplayAdapter` e runtime inferenza ML/ONNX C++ su feature evolute descritte in [MAN-02](../08_piani_e_manuali/MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md).
