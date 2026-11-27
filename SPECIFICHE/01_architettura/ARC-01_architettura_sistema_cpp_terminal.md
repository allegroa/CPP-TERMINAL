---
document_id: ARC-01
tipo: ARC
titolo: Architettura di Sistema, Stack C++20 e Topologia CPP-TERMINAL
descrizione: Architettura generale, modello di concorrenza a 5 domini, build MSVC/Ninja/Qt6, configurazione e alberatura reale M0-M6
versione: "2.2"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Architettura Software
ultimo_aggiornamento: 2026-11-27
supersedes: null
dipendenze:
  - GOV-01
relazioni_core_ui: []
src_reference:
  - CMakeLists.txt
  - CMakePresets.json
  - config/app.json
  - src/core/types.hpp
  - src/core/clock.hpp
  - src/core/config.hpp
  - src/core/config.cpp
  - src/bridge/runtime_m2_wiring.hpp
  - src/bridge/runtime_m2_wiring.cpp
  - src/app/main_headless.cpp
  - src/app/main_gui.cpp
---

# Architettura di Sistema e Stack Tecnologico (`ARC-01`)

## 1. Obiettivo e Principi Architetturali

**CPP-TERMINAL** è un terminale e motore di trading nativo in **C++20** disaccoppiato da MetaTrader 5, progettato per orchestrare **N login simultanei** (Demo e Live, multi-broker) con bridge TCP binario zero-DLL, gestione del rischio deterministica a 19 controlli, esecuzione idempotente a 2 fasi, Strategy SDK condiviso con simulatore storico bit-identico e interfaccia desktop **Qt 6.8.3 OpenGL** in tema HUD **J.A.R.V.I.S.**

| Riferimento di Progetto | Scelta Architetturale Adottata | Alternativa Scartata |
| :--- | :--- | :--- |
| **Bridge TCP Loopback** | Socket nativo MQL5 (`SocketConnect`) su `127.0.0.1:26500` verso server `Asio` IOCP | Nessuna DLL esterna nel processo `terminal64.exe` |
| **Dual-Chart Fisico** | Separazione su 2 chart (`DATA` vs `EXEC`) dello stesso binario `BridgeGatewayEA.ex5` | Scartato ZMQ (`libzmq.dll`) e canale unico bloccante |
| **Multi-Login Locale** | `SessionRegistry` + cursori `RESYNC` + riconciliazione FNV-1a locale | Scartati proxy cloud e custodia credenziali su terzi |
| **Core Headless Pure C++** | Target `cpp_terminal_core` e `app_headless.exe` 100% **Qt-free** + `IBrokerAdapter` unica | Vietato accoppiare logica di trading al ciclo eventi GUI |
| **UI OpenGL Custom** | `QtWidgets` + `QOpenGLWidget` (`FinancialChartWidget`) + modelli virtualizzati | Scartati QML/JS e librerie grafiche GPL |
| **Version Control & Repository** | Repository Git ufficiale `https://github.com/allegroa/CPP-TERMINAL.git` su branch `main`, codebase `E:\Software\CPP-TERMINAL` | Directory untracked o storage cloud non versionato |

> [!IMPORTANT]
> **Invarianti Architetturali Non Negoziabili**:
> 1. **Separazione Qt-free (`cpp_terminal_core`)**: `cpp_terminal_core`, `app_headless.exe` e `cpp_terminal_tests.exe` NON DEVONO contenere alcun `#include <Q...>` né dipendere da Qt.
> 2. **Live Guardrail**: `security.allow_live_trading` vale `false` di default; nessun conto `TradeMode::Live` può inviare ordini reali senza sblocco esplicito in `config/app.json`.
> 3. **Namespace Isolato `0x40000000`**: ogni posizione/ordine gestito porta `magic32` con bit 30 attivo; chiusure, modifiche e Kill Switch NON DEVONO mai toccare posizioni manuali o di altri EA.

---

## 2. Topologia Multi-Login e Modello di Concorrenza

### 2.1 Topologia Bridge MT5 → Core Engine

```text
+--------------------------------------------+    TCP 127.0.0.1:26500 (DATA + EXEC)
| MT5 Portable #1 - Login Demo / Broker A    |
|  ├─ Chart 1: BridgeGatewayEA (MODE_DATA)   | ----+
|  └─ Chart 2: BridgeGatewayEA (MODE_EXEC)   | ----+
+--------------------------------------------+     |    +-------------------------------------------+
                                                   +--> |        CPP-TERMINAL (Processo C++20)      |
+--------------------------------------------+     |    |  Mt5TcpServer (Asio IOCP, EXCLUSIVE,      |
| MT5 Portable #2 - Login Live / Broker B    |     |    |  TCP_NODELAY) -> Auth HMAC/DPAPI          |
|  ├─ Chart 1: BridgeGatewayEA (MODE_DATA)   | ----+    |  -> Core Engine Qt-free (lib + CLI/GUI)   |
|  └─ Chart 2: BridgeGatewayEA (MODE_EXEC)   | ----+    |  -> Dual-DB WAL + TripleBuffer -> Qt6 HUD |
+--------------------------------------------+          +-------------------------------------------+
```

### 2.2 Domini di Concorrenza Isolati (5 Thread / Domini)

1. **Network I/O Thread (`asio::io_context`)**: accetta connessioni loopback (`SO_EXCLUSIVEADDRUSE`, `TCP_NODELAY`), gestisce challenge HMAC-SHA256, chunking `> 64 KiB` e code prioritarie `DATA`/`EXEC`.
2. **Core Domain (Qt-free)**: coordina `ClockSync`, `MarketDataStore`, `SymbolSpecCache`, `StrategyHost`, `RiskManager`, `OrderManager` e `IntentJournal` (`journal.db` `synchronous=FULL` sulle transizioni critiche).
3. **PersistenceWriter Thread**: thread dedicato asincrono per batch non bloccanti su `telemetry.db` (`WAL`, `synchronous=NORMAL`) di deal, snapshot, metriche latenza, eventi risk e outbox alert.
4. **Qt GUI Thread (`app_gui.exe`)**: legge a `25 Hz` (configurabile `20–30 Hz`) gli snapshot immutabili dal `TripleBuffer<UiSnapshot>` alimentato da `SnapshotPublisher`; rientra sempre da callback Asio tramite `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.
5. **Async Logger Thread (`spdlog`)**: scrittura disco rotante giornaliera e JSONL con overflow policy **`overrun_oldest`**.

---

## 3. Stack Tecnologico, Build e Dipendenze

### 3.1 Toolchain e Preset CMake

* **Workspace NTFS locale**: `` `E:\Software\CPP-TERMINAL\` `` (sorgenti, build, DB SQLite WAL, secret DPAPI e log).
* **Compilatore e Flag**: `MSVC 14.44` x64 (`Ninja` + `CMake >= 3.25`), flag `/std:c++20 /W4 /permissive- /utf-8 /EHsc /fp:precise /Zc:__cplusplus /external:anglebrackets /external:W0`.
* **Macro globali**: `ASIO_STANDALONE`, `_WIN32_WINNT=0x0A00`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`.
* **Preset in `CMakePresets.json`**:
  * `debug-x64`: Core + Headless + `app_gui.exe` (Qt 6.8.3) + `cpp_terminal_tests.exe` + `windeployqt`.
  * `release-x64`: `RelWithDebInfo` ottimizzato + PDB + `app_gui.exe` + `windeployqt`.
  * `asan-x64`: `CPP_TERMINAL_ENABLE_ASAN=ON` (`CPP_TERMINAL_BUILD_GUI=OFF`), rimozione `/RTC1`/`/RTCs`/`/RTCu` e propagazione globale `/fsanitize=address` **prima** di `FetchContent_MakeAvailable` per prevenire mismatch STL `LNK2038`.

### 3.2 Dipendenze Pinnate e Librerie OS

| Libreria / API | Versione / Pin | Provenienza | Ruolo Principale |
| :--- | :--- | :--- | :--- |
| **Qt 6** | `6.8.3` (`msvc2022_64`) | Kit locale `` `C:/Qt/6.8.3/msvc2022_64` `` | `Core`, `Gui`, `Widgets`, `OpenGL`, `OpenGLWidgets`, `Svg`, `windeployqt` |
| **Standalone Asio** | `asio-1-34-2` (`ed6aa8a13d51dfc6c00ae453fc9fb7df5d6ea963`) | `FetchContent` GitHub | Server TCP asincrono su IOCP + `ws2_32` / `mswsock` |
| **nlohmann/json** | `v3.12.0` (`json.tar.xz`) | `FetchContent` Release | Serializzazione/parsing JSON v1 e hot-reload parametri strategie |
| **spdlog** | `v1.15.3` (`6fa36017cfd5731d617e1a934f0e5ea9c4445b13`) | `FetchContent` GitHub | Logging asincrono multi-sink con `overrun_oldest` |
| **SQLite3** | `3.54.1` (`sqlite-amalgamation-3540100.zip`, `SHA3_256` verificato) | `FetchContent` sqlite.org | Dual-DB WAL in-tree (`SQLITE_THREADSAFE=1`, `FTS5`, `DQS=0`) |
| **Catch2 v3** | `v3.8.1` (`2b60af89e23d28eefc081bc930831ee9d45ea58b`) | `FetchContent` GitHub | Suite unit, fault-injection TCP, golden vector e soak test (`CTest`) |
| **Windows Native API** | `crypt32`, `winhttp`, `bcrypt`, `DbgHelp.dll` | Windows SDK | DPAPI segreti, WinHTTP TLS alert, RNG crittografico, Minidump `.dmp` |

---

## 4. Alberatura Canonica dei Moduli Sorgente

```text
E:\Software\CPP-TERMINAL\
├── CMakeLists.txt, CMakePresets.json, README.md, SPEC.md
├── .vscode/ (settings.json, tasks.json, launch.json), .clangd, .clang-tidy
├── config/app.json
├── resources/ (resources.qrc, jarvis_theme.qss)
├── mql5/ (BridgeGatewayEA.mq5, BridgeGatewayEA.ex5, Protocol.mqh, README_MT5_SETUP.md)
├── src/
│   ├── core/        (types, clock, clock_sync, config, logger, secret_store, triple_buffer, ui_snapshot, snapshot_publisher, crash_handler)
│   ├── protocol/    (frame, messages, codec, binary_v2, hmac_auth)
│   ├── market/      (market_types, symbol_spec_cache, bar_builder, market_data_store, indicators)
│   ├── risk/        (risk_manager, news_calendar, position_sizer)
│   ├── execution/   (order_types, order_manager, reconciler, multi_account_replicator)
│   ├── strategy/    (strategy, strategy_host, strategies/ema_atr_breakout)
│   ├── analytics/   (performance_report)
│   ├── ops/         (alert_service, standby_lease, mt5_supervisor)
│   ├── storage/     (sqlite_db, intent_journal, persistence_writer, sqlite_smoke)
│   ├── bridge/      (broker_adapter, live_broker_adapter, replay_adapter, tcp_server, mt5_session, session_registry, runtime_m2_wiring)
│   ├── ui/          (main_window, jarvis_backdrop_widget, hud_frame, financial_chart_widget, blotter_ticket_widget, latency_histogram_widget, strategy_dock_widget, ops_hardening_widget, models/*)
│   └── app/         (main_headless.cpp, main_gui.cpp)
└── tests/unit/      (test_m0_core .. test_m6_hardening_ops)
```

---

## 5. Configurazione Runtime e Tipi Fondamentali

* **`AccountKey`**: identificatore composto `{ server, login }` per isolare univocamente sessioni multi-broker.
* **`StrategyId`**: intero `uint16_t` nel range `[1..1023]`; `ClientOrderId` (`uint64_t`) generato in `IntentJournal` con salto `+1000` al riavvio.
* **Struttura `config/app.json`**:
  * `server`: `bind_address` (`127.0.0.1`), `port` (`26500`), `heartbeat_interval_ms` (`1000`), `degraded_threshold_ms` (`2000`), `heartbeat_timeout_ms` (`3000`), `default_max_frame_bytes` (`65536`).
  * `security`: `use_dpapi_secrets` (`true`), `secret_key_alias` (`cpp_terminal_bridge_hmac`), `allow_live_trading` (`false`).
  * `databases`: percorsi `journal.db` e `telemetry.db`.
  * `accounts[]`: `server`, `login`, `label`, `enabled`, `trading_enabled`, `managed_strategy_ids`, `symbol_whitelist`, `failsafe { ping_timeout_ms, action }`.
  * `risk`, `logging`, `ui`: soglie pre-trade, policy log e frequenza `snapshot_hz` (`25`), `jarvis_fps` (`30`), `layout_file`.

---

## 6. Mappa delle Specifiche Collegate

| Dominio | Specifica di Riferimento |
| :--- | :--- |
| Protocollo Wire v1/v2 & Sicurezza HMAC/DPAPI | [INT-01](../02_hardware_interfacce/INT-01_protocollo_wire_e_sicurezza_bridge.md) |
| Gateway MQL5 Dual-Chart & Server Sessioni | [INT-02](../02_hardware_interfacce/INT-02_gateway_mql5_dual_chart.md) |
| Algoritmi Core (`ALG-01..05`) & Contratto `CTR-01` | [INDEX](../INDEX.md) |
| GUI Qt 6.8.3 HUD J.A.R.V.I.S. & Control Hub | [UI-01](../04_interfaccia_utente/UI-01_shell_jarvis_chart_opengl_e_blotter.md), [UI-02](../04_interfaccia_utente/UI-02_control_hub_strategy_e_ops_m6.md) |
| Procedure, Qualifica & Valore Aggiunto vs MT5 | [PROC-01](../06_procedure_operative/PROC-01_build_setup_mt5_e_procedure_emergenza.md), [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md), [MAN-02](../08_piani_e_manuali/MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md) |

---

## 7. Questioni Aperte e Decisioni Rinviate

* L'architettura modulare è pronta per ulteriori implementazioni di `IBrokerAdapter` (connettori FIX 4.4 / cTrader / IBKR / Crypto) descritte nella roadmap di [PLAN-01](../08_piani_e_manuali/PLAN-01_stato_milestone_m0_m6_e_roadmap_fase2.md) e in [MAN-02](../08_piani_e_manuali/MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md).
