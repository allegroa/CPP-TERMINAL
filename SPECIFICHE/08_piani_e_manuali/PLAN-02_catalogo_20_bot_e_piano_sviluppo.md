---
document_id: PLAN-02
tipo: PLAN
titolo: Catalogo 20+ Archetipi Bot IStrategy e Piano di Sviluppo Post-Motore ARC-02
descrizione: Selezione multi-fonte (MQL5 Docs/CodeBase, MQL5 Market non-martingale, Git open-source) di 20 nuovi archetipi C++20 decorrelati (+ 3 esistenti), backlog indicatori ALG-01 e rollout a 4 ondate con validazione PROC-02 e Promotion Gate ARC-02.
versione: "1.0"
stato_doc: DRAFT
stato_implementazione: N/A
stato_qualifica: N/A
owner: Core Strategy & Quant Research
ultimo_aggiornamento: 2026-11-27
supersedes: null
dipendenze:
  - ARC-02
  - ALG-01
  - ALG-02
  - ALG-04
  - PLAN-01
relazioni_core_ui: []
src_reference:
  - src/market/indicators.hpp
  - src/strategy/strategy_factory.cpp
---

# Catalogo 20+ Archetipi Bot `IStrategy` e Piano di Sviluppo (`PLAN-02`)

## 1. Scopo, Prerequisito Bloccante e Vincoli di Ammissibilità

Questo piano definisce l'espansione del catalogo `StrategyFactory` di `CPP-TERMINAL` da `3` archetipi baseline ad almeno **20 nuovi archetipi bot C++20 (`IStrategy`)**, distribuiti su **6 famiglie decorrelate** e selezionati da documentazione ufficiale MetaTrader 5 (`CExpertSignal` / CodeBase), MQL5 Market (esclusivamente strategie non-martingale/non-grid) e repository Git open-source (`QuantConnect/Lean`, `Backtrader`, `mql5-strategy`).

**Prerequisito bloccante (Gate 0)**: l'implementazione dei 20 nuovi archetipi inizia solo dopo il completamento e la qualifica `SW_VERIFIED` del motore [ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) (`MultiAgentScheduler`, `CapitalLedger`, `AgentTimelineDock`, Bridge Binary v2 su 20 simboli, range `strategy_id` `101..399`).

> [!IMPORTANT]
> **Invarianti Obbligatori per Tutti i Bot (`BOT-01..BOT-20`)**:
> 1. **Core C++20 `IStrategy` Qt-free e Deterministico**: compilazione `/fp:precise`, divieto di iterare `std::unordered_*`, tempo letto unicamente da `IClock`, parità hash `FNV-1a` bit-identica tra Live/Demo e `ReplayAdapter L2`.
> 2. **Zero Martingale, Zero Grid / Averaging Down, Zero Latency Arbitrage**: al massimo `1` posizione aperta per bot (`magic32`), **Hard Stop Loss obbligatorio** alla creazione (`R13`, [ALG-02](../03_algoritmi_core/ALG-02_risk_manager_e_position_sizer.md)).
> 3. **Compatibilità ESMA e Capitale `C_i = 1000 EUR`**: leva `1:30` major / `1:20` cross `AUD/NZD`, rischio `1%` di `C_i`, `lots >= 0.01`, margine stimato `<= 5.5% * C_i` (`GBPAUD` ammesso solo con `C_i >= ~1075 EUR`).
> 4. **Continuità Indicatori in `SUSPENDED_NO_SLOT`**: `on_warmup_bar`/`on_bar`/`on_tick` devono aggiornare gli indicatori anche quando il bot è sospeso dal `MultiAgentScheduler` (differenza `0.0` rispetto a un gemello mai sospeso).
> 5. **AI & Sentiment Subordinati**: `SentimentSnapshot` ([ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) Sez. 8.3) è ammesso solo come filtro/feature con fallback neutro `0`; eventuali filtri ML/ONNX richiedono `ROC AUC > 0.50` out-of-sample (regola `AGENTS.md`).

---

## 2. Baseline Esistente (`StrategyFactory`, 3 Archetipi)

I seguenti archetipi già implementati in [ALG-04](../03_algoritmi_core/ALG-04_strategy_sdk_replay_e_analytics.md) costituiscono il nucleo di collaudo del motore `ARC-02`:

| `type_key` | Classe C++20 | Logica Sintetica | Ruolo in `ARC-02` |
| :--- | :--- | :--- | :--- |
| `ema_atr_breakout` | `EmaAtrStrategy` | Crossover `EMA(9)/EMA(21)` + SL/TP `ATR(14)` + reversal | Smoke test & collaudo `M5` |
| `night_owl_mr` | `NightOwlMrStrategy` | Mean reversion notturna `BB + RSI` M5 (`v1.52`) | Baseline asiatica `101..110` |
| `micro_scalper` | `MicroScalperStrategy` | Trend pullback `EMA200` slope + `EMA21/BB` + `Stoch` (`v1.20`) | Baseline intraday `111..120` |

---

## 3. Catalogo dei 20 Nuovi Archetipi Bot (`BOT-01..BOT-20`)

### 3.1 Famiglie Decorrelate e Tabella Archetipi

| ID | `type_key` | Famiglia | Logica Core & Exit | Fonte (MQL5 / Market / Git) | Indicatori Nuovi | TF / Coppie Target FX-G8 | Wave |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :---: |
| `BOT-01` | `keltner_rsi_mr` | Mean Reversion | Rientro Keltner (`EMA ± k*ATR`) + RSI estremo + filtro `ADX < 25`, SL/TP ATR | Git (`QuantConnect/Lean`, `Backtrader`) | Nessuno | M5/M15: `EURGBP`, `AUDNZD`, `EURCHF` | `W1` |
| `BOT-02` | `zscore_vwap_mr` | Mean Reversion | Deviazione `Z-Score` da VWAP di sessione con rientro e chiusura EOD | Git (`QuantConnect` intraday stat-arb) | `RollingStdDev` | M5/M15: `EURUSD`, `USDCHF`, `USDCAD` | `W3` |
| `BOT-03` | `envelopes_wpr_night` | Mean Reversion | Night scalper `Envelopes(SMA, dev%)` + `Williams %R`, filtro spread e anti-rollover | MQL5 Docs (`CSignalEnvelopes`, `CSignalWPR`) + MQL5 Market (*Night Scalper*) | `WPR` | M5 Asia: `EURCHF`, `AUDCAD`, `CHFJPY`, `EURGBP` | `W3` |
| `BOT-04` | `cci_demarker_exhaustion` | Mean Reversion | Reversal su estremi congiunti `CCI` + `DeMarker` con `ADX < 22` + Time-Stop | MQL5 Docs (`CSignalCCI`, `CSignalDeM`) | `CCI`, `DeMarker` | M15 Asia/NY: `NZDUSD`, `AUDUSD`, `USDCAD` | `W3` |
| `BOT-05` | `london_box_breakout` | Breakout | Breakout box pre-Londra (`02:00-07:00 GMT`), filtro range ATR + `ADX`, one-shot/day, SL box + Trailing | MQL5 Market (*London Breakout*) & porting `LondonBreakout.mq5` | `SessionRange` | M5/M15 Londra: `GBPUSD`, `EURUSD`, `GBPJPY`, `EURJPY` | `W1` |
| `BOT-06` | `donchian_turtle_breakout` | Breakout | Breakout `Donchian(N_in)` / uscita `Donchian(N_out)`, SL `2*ATR` | Git (`QuantConnect/Lean`, `Backtrader` Turtle) | `DonchianChannel` | M30/H1: `USDJPY`, `EURJPY`, `CADJPY`, `GBPAUD` | `W2` |
| `BOT-07` | `bb_kc_squeeze_breakout` | Breakout | Compressione BB dentro Keltner (`>=N` barre), ingresso al rilascio con direzione `MACD` hist | Git (TTM Squeeze) & MQL5 CodeBase | `MACD` | M15/H1: `GBPUSD`, `EURAUD`, `GBPJPY`, `AUDJPY` | `W2` |
| `BOT-08` | `dual_thrust_intraday` | Breakout | Soglie dinamiche `Open_D1 ± k*Range(N_d)`, breakout intraday + chiusura EOD/venerdì | Git (`QuantConnect/Lean` *Dual Thrust*) | `DailyRange` | M15/M30: `EURUSD`, `USDJPY`, `EURCAD`, `USDCAD` | `W1` |
| `BOT-09` | `kama_trend_rider` | Trend Following | `Kaufman AMA (KAMA)` con Efficiency Ratio, filtro pendenza + SL/Trailing ATR | MQL5 Docs (`CSignalAMA`) & Git (`QuantConnect`) | `KAMA` | M30/H1: `USDJPY`, `EURJPY`, `AUDJPY`, `NZDJPY` | `W3` |
| `BOT-10` | `supertrend_adx_trend` | Trend Following | `SuperTrend(ATR, mult)` filtrato da `EMA200` e `ADX > soglia` | Git (`Backtrader`/`MQL5` SuperTrend) & MQL5 Market (*Prop Trend*) | `SuperTrend` | M15/H1: `EURUSD`, `GBPUSD`, `EURAUD`, `GBPAUD` | `W2` |
| `BOT-11` | `macd_zero_impulse` | Trend Following | Incrocio `MACD` filtrato da zero-line, derivata istogramma e `EMA200` | MQL5 Docs (`CSignalMACD`) | `MACD` | M15/H1: `EURCAD`, `USDCAD`, `CADJPY`, `USDCHF` | `W2` |
| `BOT-12` | `psar_tema_momentum` | Trend Following | Direzione `TEMA` + trigger/trailing dinamico su flip `Parabolic SAR` | MQL5 Docs (`CSignalSAR`, `CSignalTEMA`) | `TEMA`, `ParabolicSAR` | M15/M30: `USDJPY`, `CHFJPY`, `AUDJPY`, `EURJPY` | `W3` |
| `BOT-13` | `smc_bos_fvg_pullback` | Price Action / SMC | Break of Structure (swing H/L) + retest Fair Value Gap 3-candele, SL oltre swing | Git (`mql5-strategy` SMC/BOS/FVG) | `SwingDetector`, `FVG` | M5/M15 Londra/NY: `EURUSD`, `GBPUSD`, `USDJPY`, `GBPJPY` | `W4` |
| `BOT-14` | `liquidity_sweep_reversal` | Price Action / SMC | Wick sweep su High/Low sessione precedente con chiusura di rientro + filtro `RSI` | Git (SMC Sweep) & MQL5 Market (*False Breakout*) | `SessionRange` | M5/M15 Londra/NY: `EURUSD`, `GBPUSD`, `AUDUSD`, `NZDUSD` | `W4` |
| `BOT-15` | `inside_bar_nr7_breakout` | Price Action / SMC | Pattern `Inside Bar` / `NR7` allineato a `EMA50/200`, ingresso su breakout mother-bar (`RR >= 1.5`) | MQL5 CodeBase (*Inside Bar / NR7*) & Git | Nessuno (OHLC puro) | M15/H1: `EURGBP`, `USDCHF`, `AUDCAD`, `EURCAD` | `W1` |
| `BOT-16` | `ichimoku_kumo_pullback` | Price Action / SMC | Prezzo fuori `Kumo` + `Tenkan/Kijun` allineati + ingresso su pullback `Kijun-sen` | MQL5 CodeBase (*Ichimoku EA*) & Git | `Ichimoku` | M30/H1 Tokyo/Londra: `USDJPY`, `EURJPY`, `GBPJPY`, `CHFJPY` | `W4` |
| `BOT-17` | `mql5_wizard_voting_ensemble` | Ensemble | Motore a votazione pesata `[-100..+100]` su 4 moduli (`MA`, `MACD`, `RSI`, `Stoch`) + filtro orario `ITF` | MQL5 Docs (`CExpertSignal` + `CSignalITF`) | `MACD` | M15/M30: Multi-pair FX-G8 | `W2` |
| `BOT-18` | `ao_ac_chaos_momentum` | Ensemble / Momentum | Accelerazione `Awesome Oscillator (AO)` + `Accelerator Oscillator (AC)` + filtro `ADX`/`EMA200` | MQL5 Docs (`CSignalAO`, `CSignalAC`) | `AO`, `AC` | M15/H1: `GBPUSD`, `EURAUD`, `NZDJPY`, `CADJPY` | `W4` |
| `BOT-19` | `fx_pair_coint_spread_mr` | Cross-Symbol Stat-Arb | Mean reversion su `Z-Score` dello spread/ratio tra coppie cointegrate via `MarketDataStore` multi-simbolo | Git (`QuantConnect/Lean` Pairs/OU) | `RollingZScore` cross-symbol | M15/H1: `AUDUSD/NZDUSD`, `AUDNZD`, `EURCHF` | `W4` |
| `BOT-20` | `regime_switch_adaptive` | Regime Adaptive | Meta-bot a cambio regime (`ADX` + `ATR Ratio` + `SentimentSnapshot` opzionale): MR in range, Breakout/Pullback in trend | Git (Regime-Switching) + `ARC-02` Sez. 8.3 | Nessuno | M15: `EURUSD`, `GBPUSD`, `USDJPY`, `AUDUSD` | `W1` |

---

## 4. Backlog Indicatori C++20 (`src/market/indicators.hpp`, `ALG-01`)

Tutti gli indicatori elencati DEVONO rispettare i vincoli [ALG-01](../03_algoritmi_core/ALG-01_market_data_bar_builder_e_indicatori.md) (`/fp:precise`, zero Qt, aggiornamento deterministico su barre chiuse `on_warmup_bar`/`on_bar`):

| Wave | Indicatori da Aggiungere | Bot Sbloccati | Note Implementative |
| :---: | :--- | :--- | :--- |
| `W1` | `SessionRange`, `DailyRange` | `BOT-05`, `BOT-08`, `BOT-14` | Allineati a `server_time_msc` UTC civile (no `localtime`) |
| `W2` | `MACD(fast, slow, signal)`, `DonchianChannel(N)`, `SuperTrend(ATR, mult)` | `BOT-06`, `BOT-07`, `BOT-10`, `BOT-11`, `BOT-17` | `MACD` con linea, segnale e istogramma |
| `W3` | `RollingStdDev`, `WPR(N)`, `CCI(N)`, `DeMarker(N)`, `KAMA(N, fast, slow)`, `TEMA(N)`, `ParabolicSAR(step, max)` | `BOT-02`, `BOT-03`, `BOT-04`, `BOT-09`, `BOT-12` | Parità numerica verificata vs serie MT5 standard |
| `W4` | `SwingDetector` / `FVG`, `Ichimoku(9,26,52)`, `AO`, `AC`, `CrossSymbolZScore` | `BOT-13`, `BOT-16`, `BOT-18`, `BOT-19` | `BOT-19` legge serie secondaria read-only da `MarketDataStore` |

---

## 5. Allocazione `strategy_id` (`101..399`) e Piano di Rollout a 4 Ondate

### 5.1 Mappatura `strategy_id` (D8 di `ARC-02`)

| Intervallo ID | Destinazione | Capienza |
| :---: | :--- | :---: |
| `101..120` | Istanze baseline (`night_owl_mr`, `micro_scalper`, `ema_atr_breakout`) | `20` |
| `121..399` | Istanze multi-simbolo dei 20 nuovi archetipi `BOT-01..BOT-20` (~10–14 slot ID per archetipo) | `279` |

### 5.2 Sequenza Esecutiva Atomica (Post-Motore `ARC-02`)

- [ ] **Gate 0 — Completamento Motore `ARC-02`**: implementare e qualificare `SW_VERIFIED` `MultiAgentScheduler`, `CapitalLedger`, `AgentTimelineDock` e Bridge 20 simboli ([ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) Sez. 7).
- [ ] **Wave 1 — Core Sbloccato Immediatamente** (`BOT-01`, `BOT-05`, `BOT-08`, `BOT-15`, `BOT-20`): implementare `SessionRange`/`DailyRange` in `indicators.hpp`, registrare i 5 archetipi in `StrategyFactory`, eseguire Factory Gate `PROC-02`.
- [ ] **Wave 2 — Breakout & Trend Classico** (`BOT-06`, `BOT-07`, `BOT-10`, `BOT-11`, `BOT-17`): aggiungere `MACD`, `DonchianChannel`, `SuperTrend` in `ALG-01`, implementare i 5 archetipi + votazione `CExpertSignal`, eseguire Factory Gate `PROC-02`.
- [ ] **Wave 3 — Oscillatori MQL5 & Stat-Arb Intraday** (`BOT-02`, `BOT-03`, `BOT-04`, `BOT-09`, `BOT-12`): aggiungere `RollingStdDev`, `WPR`, `CCI`, `DeMarker`, `KAMA`, `TEMA`, `ParabolicSAR`, implementare i 5 archetipi, eseguire Factory Gate `PROC-02`.
- [ ] **Wave 4 — SMC, Chaos & Cross-Symbol** (`BOT-13`, `BOT-14`, `BOT-16`, `BOT-18`, `BOT-19`): aggiungere `SwingDetector`/`FVG`, `Ichimoku`, `AO`/`AC`, `CrossSymbolZScore`, implementare i 5 archetipi, eseguire Factory Gate `PROC-02`.

---

## 6. Pipeline di Validazione & Qualifica per Singolo Bot (`Factory Gate`)

Ogni coppia `(archetipo, simbolo, timeframe)` DEVE superare tutti i gate prima dell'attivazione in `POOL_DEMO` / `POOL_LIVE`:

1. **Unit Test Determinismo & Sospensione**:
   * Parità hash `FNV-1a` bit-identica tra due run e tra `debug-x64` e `release-x64`.
   * Verifica continuità indicatori con bot in `SUSPENDED_NO_SLOT` per `100` barre (`diff == 0.0`).
   * Verifica presenza Hard SL su ogni ordine (`R13`).
2. **Ottimizzazione Autonoma Offline (`PROC-02`)**:
   * Esecuzione `app_optimizer.exe --mode auto` su dati `.hcc` Tickmill reali ([PROC-02](../06_procedure_operative/PROC-02_ottimizzazione_autonoma.md)): split `70%` IS / `30%` OOS, Plateau Analysis, Walk-Forward rolling a 3 finestre, Stress Test `L2` (`+3 pt` spread/slippage, `100 ms` latenza).
   * **Soglie minime di ammissione a `POOL_DEMO`**: `OOS PF >= 1.25`, `OOS MaxDD <= 12%`, `OOS/IS >= 0.65`, `Stress PF >= 1.10`. Le configurazioni respinte restano offline senza entrare in `POOL_DEMO`.
3. **Valutazione Opzionale Filtro ML/ONNX (`AA-LT`)**:
   * Abilitabile solo se `ROC AUC > 0.50` out-of-sample con Model Card tracciata ([ARC-02](../01_architettura/ARC-02_multi_scheduled_agent.md) Sez. 8.4).
4. **Probation & Promozione `Demo -> Live` (`ARC-02` Sez. 4.2)**:
   * `DEMO_PROBATION` su `POOL_DEMO` (`C_i = 1000 EUR`) fino al superamento di `PromotionEvaluator` (`>= 30` trade, `>= 20` giorni, `PF >= 1.30`, `DD <= 3.0%`, `SQN >= 1.20`, drift Replay `<= 30%`, `0` errori critici), seguito da attivazione manuale operatore in `POOL_LIVE`.

---

## 7. Questioni Aperte e Decisioni Rinviate

- [ ] **Priorità coppie per Wave 1–4**: definire il sottoinsieme iniziale di simboli FX-G8 da sottoporre per primo a `app_optimizer.exe` per ciascun archetipo.
- [ ] **Sostituzione archetipi scartati**: se un archetipo fallisce il Gate OOS `PROC-02` su tutti i simboli candidati della sua famiglia, definire la lista di sostituti (es. *Opening Range Breakout*, *Pivot Reversal*, *Stochastic Divergence*).
- [ ] **Cap correlazione intra-famiglia**: definire la soglia massima di correlazione dei rendimenti ammissibile prima di ammettere più varianti dello stesso archetipo in `POOL_DEMO`.
