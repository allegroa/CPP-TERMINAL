---
document_id: VER-01
tipo: VER
titolo: Verbale e Piano di Collaudo Integrale M0-M7 e Benchmark Release
descrizione: Risultati verificati su debug-x64, release-x64 e asan-x64 (suite Catch2 M0-M7), parità bit-identica FNV-1a, benchmark throughput Binary v2 / Replay L2 e verifica visiva GUI Bot Launcher
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: SW_VERIFIED
owner: Qualità e Collaudo
ultimo_aggiornamento: 2026-11-26
supersedes: null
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
  - PROC-01
relazioni_core_ui: []
src_reference:
  - tests/unit/test_m0_core.cpp
  - tests/unit/test_m1_protocol_bridge.cpp
  - tests/unit/test_m2_market_storage.cpp
  - tests/unit/test_m3_execution_risk.cpp
  - tests/unit/test_m4_ui_core.cpp
  - tests/unit/test_m5_strategy_replay.cpp
  - tests/unit/test_m6_hardening_ops.cpp
  - tests/unit/test_m7_bot_launcher.cpp
---

# Verbale di Collaudo Integrale M0–M6 e Benchmark (`VER-01`)

## 1. Stato di Qualifica Raggiunto

Il sistema `CPP-TERMINAL` (M0–M6 + Restyling Control Hub GUI) ha raggiunto lo stato di qualifica **`SW_VERIFIED`** il **2026-11-24** sui tre preset `debug-x64`, `release-x64` e `asan-x64`. Il passaggio a **`RELEASED`** per operatività reale su denaro live richiede esclusivamente il completamento della sessione di collaudo end-to-end su conto **Demo** (Sezione 5).

---

## 2. Riepilogo Suite Build, CTest e Compilazione MQL5 (`2026-11-24`)

| Suite / Verifica | Comando / Target | Esito | Tempi & Metriche Osservate |
| :--- | :--- | :---: | :--- |
| **Build & CTest Debug x64** | `cmake --build/ctest --preset debug-x64` | **PASS (`44/44`)** | `0` errori, `0` warning `/W4`, durata `7.84 s` |
| **Build & CTest Release x64** | `cmake --build/ctest --preset release-x64` | **PASS (`44/44`)** | `0` errori, `0` warning `/W4`, `178` target + `windeployqt`, `5.84 s` |
| **Build & CTest ASan x64** | `cmake --build/ctest --preset asan-x64` | **PASS (`44/44`)** | `0` errori, `0` warning, `23.76 s`, `0` leak/use-after-free (`5k` fuzz + `20k` soak) |
| **Compilazione EA MQL5** | `MetaEditor64.exe BridgeGatewayEA.mq5` | **PASS** | `0 errors, 0 warnings`, `.ex5` deployato in MT5 |
| **Smoke Test Headless & GUI** | `--smoke-test` (Debug & Release) | **PASS (`exit 0`)** | WAL `journal(FULL)` + `telemetry(NORMAL)`, `EmaAtrStrategy(1) enabled=false` |
| **Cattura Visiva GUI M5/M6** | `app_gui.exe --capture-ui --hub-tab 0/1` | **PASS (`exit 0`)** | `1640x960` OpenGL su Tab 0 e Tab 1, zero clipping orizzontale |

---

## 3. Copertura Funzionale per Milestone (`test_m0` .. `test_m6`)

| File Test | Milestone | Scenari Verificati |
| :--- | :---: | :--- |
| `test_m0_core.cpp` | `M0` | Tipi base `magic32`, `Clock`, framing header `16B` `"TC"`, `AppConfig`, `spdlog` async, SQLite WAL smoke |
| `test_m1_protocol_bridge.cpp` | `M1` | RFC 2104 `HMAC-SHA256`, `SecretStore` DPAPI, resync `0x5443`, `ClockSync`, multi-login `2x2` socket TCP reali, RTT `p99`, `0` perdita tick |
| `test_m2_market_storage.cpp` | `M2` | `Timeframe uint32_t`, `BarBuilder` server `time_msc`, backfill stitch lossless, indicatori C++, Dual-DB WAL, salto COID `+1000`, `PersistenceWriter` |
| `test_m3_execution_risk.cpp` | `M3` | Tutti i check `R00..R18`, fault-injection Dual-EA (`DropFirstAckAndReply`, `DropReplyAfterAck`, `10012`, `OutOfOrderDealBeforeReply`), `Reconciler` drift/fuzzy, `KillSwitch HARD` latched/isolamento |
| `test_m4_ui_core.cpp` | `M4` | `TripleBuffer` 15k publish, isolamento RTT `Exec` vs `Data`, backfill sequenziale & on-demand `H1`, `GuiLogRingBuffer` > 20k, `PositionSizer`, pausa/isolamento `OrderManager`, `SnapshotPublisher` 30 Hz |
| `test_m5_strategy_replay.cpp` | `M5` | Bit-identità `L0/L1/L2`, zero-lookahead truncation, rollover blackout, `StrategyHost` hot-reload JSON, E2E `EmaAtrStrategy -> LiveBrokerAdapter -> Mt5TcpServer PLACE_ORDER`, loader CSV |
| `test_m6_hardening_ops.cpp` | `M6` | Golden vector Binary v2 (`50B`) + `5.000` iterazioni fuzz `FrameStreamParser`, `AlertService` retry/outbox, `NewsCalendar R19`, report HTML+SVG, `MultiAccountReplicator`, `StandbyLease` + `Mt5Supervisor` + `.dmp`, soak `20.000` tick + Online Backup WAL (`integrity_check=ok`) |
| `test_m7_bot_launcher.cpp` | `M7` | `StochasticIndicator`, `StrategyFactory` e persistenza `config/app.json`, warm-up storico zero-ordini (`on_warmup_bar`), `NightOwlMrStrategy v1.52`, `MicroScalperStrategy v1.20`, integrazione E2E multi-bot / multi-timeframe (`M1 + M5`), parsing/hot-reload file `.set` MT5 (UTF-8/UTF-16LE/ottimizzazione `\|\|`) + `.json` (`M7-TC7`), `StrategyHost::update_strategy()` (`M7-TC8`) e gestione runtime `AccountConfig` (`M7-TC9`) |

---

## 4. Metriche Verificate di Benchmark & Bit-Identità (`release-x64`)

### 4.1 Determinismo Cross-Build (`--replay-demo`)

* **Parità Debug vs Release**: entrambi producono esito rigorosamente bit-identico:
  * `hash = 0xECE24D33F75363D7`
  * `ticks = 720`, `bars = 179`, `orders = 8/14`, `rejected = 6`, `deals = 16`, `net_pnl = -39.34`, `WR = 25.0%`, `PF = 0.57`, `MaxDD = 0.61%`, `SQN = -0.731947`.

### 4.2 Benchmark Prestazionali (`app_headless.exe --benchmark`) e Backup

| Sottosistema Misurato | Risultato Osservato (Release x64) |
| :--- | :--- |
| **Codec Binary v2 (`10.000` frame)** | **`1,700,477.83 fps`**, latenza **`p50 = 0.40 us`**, **`p99 = 1.20 us`** |
| **Replay Deterministico `L2` (`10.000` tick / `2.499` barre)** | **`15.41 ms`** totali (**`648,933.48 tps`**), `hash = 0x6B579FDFA7D1EE73` |
| **Online Backup WAL (`--backup-db`)** | `journal = 49.152 B`, `telemetry = 1.458.176 B`, `PRAGMA integrity_check = ok`, `COID` preservato |

---

## 5. Checklist Residua per Qualifica `RELEASED` (Live Demo → Production)

- [ ] Eseguire sessione operativa continua (>= 2 ore) su `TickmillEU-Demo` con `BridgeGatewayEA` su `DATA` + `EXEC`, verificando invii `OrderSendAsync`, modifica/chiusura drag-and-drop da grafico, `Reconciler` 5s e `KillSwitch HARD`.
- [ ] Validare invio reale HTTPS Telegram/Webhook di `AlertService` con `WinHttpTransport` verso endpoint configurato.
- [ ] Eseguire test di failover reale con restart controllato dell'istanza MT5 da `Mt5Supervisor` e verifica ripresa cursori `RESYNC`.

---

## 6. Questioni Aperte e Decisioni Rinviate

* Lo stato finale di ambiente post-collaudo garantisce `APP_GUI_RUNNING=0`, `PORT_26500_SOCKETS=0` e `terminal64.exe` intatto. Nessun difetto software aperto su M0–M6.
