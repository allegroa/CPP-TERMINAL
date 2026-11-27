---
document_id: PLAN-01
tipo: PLAN
titolo: Stato Avanzamento Milestone M0-M6 e Roadmap Evolutiva Fase 2
descrizione: Riepilogo stato completato M0-M6 + Restyling Control Hub, passi atomici per promozione Live e roadmap delle estensioni avanzate (Walk-Forward, ONNX C++, Multi-Broker)
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: N/A
owner: Project Governance
ultimo_aggiornamento: 2026-11-25
supersedes: null
dipendenze:
  - ARC-01
  - VER-01
  - MAN-02
relazioni_core_ui: []
src_reference:
  - CMakeLists.txt
  - config/app.json
  - README.md
---

# Stato Milestone M0–M6 e Roadmap Fase 2 (`PLAN-01`)

## 1. Avanzamento Implementazione Core (`M0–M6`)

| Milestone | Deliverable Principali | Stato | Gate Superato |
| :--- | :--- | :---: | :--- |
| **M0** | Scaffolding CMake/Ninja/MSVC, Qt 6.8.3, `.vscode`, `libcore` Qt-free, shell `JarvisBackdropWidget` | **COMPLETATA** | `0` warning `/W4`, smoke test green |
| **M1** | Framing `16B` `"TC"`, auth `HMAC-SHA256` + DPAPI, `ClockSync`, `Mt5TcpServer`, `BridgeGatewayEA` Dual-Chart + fix live post-I/O | **COMPLETATA** | Dual-login TCP reale + `0` perdita tick |
| **M2** | `MarketDataStore`, `BarBuilder` server-time + backfill stitch sequenziale, `SymbolSpecCache`, indicatori C++, Dual-DB WAL | **COMPLETATA** | Stitching lossless + `journal(FULL)`/`telemetry(NORMAL)` |
| **M3** | `OrderManager` 2-fasi + ring dedup binario EA, `magic32 0x40000000`, `RiskManager R00..R18`, `Reconciler 5s`, `KillSwitch HARD` | **COMPLETATA** | Suite fault-injection TCP + Demo E2E |
| **M4** | `SnapshotPublisher` `TripleBuffer` 25–30 Hz, `FinancialChart` OpenGL, `Accounts/Blotter/LogModel`, Ticket `Auto-Sizing` + drag levels | **COMPLETATA** | `>= 60 FPS`, 20k righe log + zero blocchi Core |
| **M5** | `IBrokerAdapter`, `IStrategy`, `StrategyHost` hot-reload JSON, `EmaAtrStrategy`, `ReplayAdapter L0-L2` | **COMPLETATA** | Hash `FNV-1a` bit-identico Debug/Release |
| **M6** | `CrashHandler .dmp`, `NewsCalendar R19`, `Binary v2 LE`, `AlertService WinHTTP`, Report HTML+SVG, `MultiAccountReplicator`, `StandbyLease`, `Mt5Supervisor` + Restyling Control Hub | **COMPLETATA** | `44/44` test Debug/Release/ASan + `1,70M fps` Binary v2 |
| **M7** | **Bot Launcher & Bot Reali `Bot26`**: `StochasticIndicator`, `StrategyFactory`, `NightOwlMrStrategy v1.52`, `MicroScalperStrategy v1.20`, warm-up storico, backfill multi-TF, persistenza `strategies[]` in `app.json`, `LaunchBotDialog` & Replay polimorfico | **COMPLETATA** | `test_m7_bot_launcher` + `--list-strategies` + hash `--replay-demo` preservato |

---

## 2. Piano Atomico di Promozione Demo -> Live Controllato

- [ ] **Passo 1 — Verifica Qualifica Demo (`VER-01`)**: completare sessione Demo continua con ordini reali (`EmaAtrStrategy` e Ticket manuale), controllo drift `Reconciler` e test `AlertService` verso webhook reale.
- [ ] **Passo 2 — Audit Configurazione Live**: verificare in `config/app.json` whitelist ristretta (`symbol_whitelist`), limiti `risk` conservativi (`max_risk_per_trade_pct`, `max_daily_dd_pct`, `max_ccy_exposure_lots`), calendario news `R19` popolato e `failsafe: CLOSE_OWN`.
- [ ] **Passo 3 — Sblocco Guardrail**: impostare `security.allow_live_trading: true` e `trading_enabled: true` per il solo login autorizzato, riavviare e verificare stato Top Bar + backup pre-apertura DB.

---

## 3. Roadmap Evolutiva Fase 2+ (Capacità Sbloccate dall'Architettura)

Per l'analisi strategica dettagliata di ciascuna direttrice si rimanda a [MAN-02](../08_piani_e_manuali/MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md):

- [ ] **Passo F2-1 — Engine Walk-Forward & Plateau Multi-Core**: parallelizzare `ReplayAdapter L2` (`~649k tick/s` per thread) su pool CPU C++20 con ricerca parametrica out-of-sample, analisi Monte Carlo e validazione robustezza **Plateau** anti-overfitting.
- [ ] **Passo F2-2 — Portfolio Strategies Multi-Asset / Cross-Symbol**: implementare strategie `IStrategy` basate su correlazioni simultanee (spread/pairs trading e regimi macro) attingendo a più feed dallo stesso `MarketDataStore`.
- [ ] **Passo F2-3 — Inferenza ML/ONNX Runtime Nativa C++**: integrare sessioni `ONNX Runtime` in `libcore` alimentate da feature avanzate (slope bande, ATR normalizzato, distanza EMA200, derivata MACD) con filtro di accettazione vincolato a `ROC AUC > 0.50` out-of-sample.
- [ ] **Passo F2-4 — Connettori Multi-Broker (`IBrokerAdapter`)**: implementare adapter dedicati per **FIX 4.4**, **cTrader Open API**, **Interactive Brokers** o **Exchange Crypto** mantenendo invariati Risk, Execution e UI.
- [ ] **Passo F2-5 — Execution Algoritmica & Portfolio Risk**: aggiungere algoritmi di esecuzione **TWAP / VWAP / Iceberg / OCO** in `OrderManager`, oltre a limiti di correlazione cross-strategia e allocazione dinamica (Kelly / Volatility Targeting).
- [ ] **Passo F2-6 — Esercizio VPS Headless 24/7 Ridondato**: pacchettizzare servizio Windows con `app_headless.exe` + `Mt5Supervisor` + coppia attivo/standby `StandbyLease`.

---

## 4. Questioni Aperte e Decisioni Rinviate

* L'ordine esecutivo dei passi `F2-1..F2-6` sarà definito in base alle priorità operative sulle strategie di **Bot26**.
