# CPP-TERMINAL — Manuale Operativo e Architettura (M0–M6)

Piattaforma di trading multi-login C++20 per MetaTrader 5 con interfaccia Qt 6.8.3 in tema **J.A.R.V.I.S.**, bridge TCP binario ASIO, gestione rischio 19-check, esecuzione idempotente 2-fasi, Strategy SDK + Replay deterministico (`L0–L2`) e moduli operativi M6.

## 1. Prerequisiti
- **Compilatore**: Visual Studio 2022 (`MSVC 14.44+` x64) + **Ninja** + **CMake >= 3.25**.
- **GUI**: **Qt 6.8.3** (`msvc2022_64` in `C:/Qt/6.8.3/msvc2022_64`).
- **Broker**: MetaTrader 5 Portable x64 con `BridgeGatewayEA.mq5` compilato (`mql5/BridgeGatewayEA.mq5` + `mql5/Protocol.mqh`).

## 2. Build, Preset e Test (Sequenziali)
Aprire PowerShell o VS Developer Prompt in `E:\Software\CPP-TERMINAL` (non lanciare preset MSVC in parallelo per evitare contese su `mspdbsrv.exe`):

```powershell
# 1. Debug x64 (Core + Headless + GUI Qt + Test)
cmake --preset debug-x64
cmake --build --preset debug-x64
ctest --preset debug-x64 --output-on-failure

# 2. Release con DebInfo x64 + windeployqt
cmake --preset release-x64
cmake --build --preset release-x64
ctest --preset release-x64 --output-on-failure

# 3. AddressSanitizer x64 (Core + Headless + Test Qt-free)
cmake --preset asan-x64
cmake --build --preset asan-x64
ctest --preset asan-x64 --output-on-failure
```

## 3. Sicurezza e Configurazione (`config/app.json`)
- **Live Guardrail**: `security.allow_live_trading` e' impostato a `false` di default (conti `LIVE` in sola lettura, test completi su `TickmillEU-Demo`).
- **Autenticazione HMAC + DPAPI**: il segreto condiviso tra `CPP-TERMINAL` ed EA viene cifrato localmente tramite **Windows DPAPI** in `data/secrets/<alias>.dpapi`.
  - Stampa segreto per EA: `app_headless.exe --print-secret --config config/app.json`
  - Aggiornamento segreto: `app_headless.exe --set-secret <valore> --config config/app.json`
- **Namespace `magic32` (`0x40000000`)**: bit 30 sempre a `1`; nessuna operazione di modifica, chiusura, replica o `KillSwitch` tocca posizioni manuali o di altri EA.
- **Strategia C++ Live**: `EmaAtrStrategy (ID=1)` viene registrata all'avvio sempre con `enabled = false`.

## 4. Comandi CLI (`app_headless.exe`)
| Comando | Descrizione |
| :--- | :--- |
| `--config <path>` | Specifica file di configurazione JSON (`config/app.json` default). |
| `--smoke-test` | Verifica DB WAL (`journal.db` FULL + `telemetry.db` NORMAL) e bind TCP su porta `0`. |
| `--replay-demo` | Esegue replay deterministico `L2` (`seed=42`) su `EURUSD` M1 con stampa KPI e hash FNV-1a. |
| `--replay-csv <file> --symbol <SYM>` | Carica CSV tick (`ts,bid,ask,vol`) o barre M1 (`ts,o,h,l,c,vol`) ed esegue replay `L2`. |
| `--report-html <file.html>` | Con `--replay-demo` / `--replay-csv`, genera report HTML5 + grafico SVG inline dell'equity. |
| `--backup-db <dir>` | Esegue backup consistente a caldo via SQLite Online Backup API in `<dir>`. |
| `--benchmark` | Misura throughput/latenze `p50/p99 us` su `10.000` frame Binary v2 e replay `L2` 2500 barre. |

## 5. Architettura Moduli M0–M6
- **Core (`src/core/`)**: `AppConfig`, `SystemClock`/`SimulatedClock`, `ClockSync` (`p50/p99` + istogramma RTT), `SecretStore` DPAPI, `TripleBuffer`, `SnapshotPublisher`, `GuiLogRingBuffer` (20.000 righe) + `crash_handler` (`DbgHelp.dll` Minidump).
- **Protocollo (`src/protocol/`)**: framing 16B `TC` (`kFlagBinary`, `kFlagChunkCont/Last`, `kFlagPriority`), auth HMAC-SHA256, codec JSON v1 (`codec.*`) e **Binary v2 LE** (`binary_v2.*`, 50B `TickV2`, `PlaceOrderV2`).
- **Mercato & Strategia (`src/market/`, `src/strategy/`)**: `SymbolSpecCache`, `BarBuilder` server-time + stitch backfill, `SMA`/`EMA`/`BB`/`RSI`/`ATR`/`ADX`/`VWAP`, `IBrokerAdapter` condiviso tra `LiveBrokerAdapter` e `ReplayAdapter` (`L0–L2`), `StrategyHost` (hot-reload JSON) + `EmaAtrStrategy`.
- **Rischio & Esecuzione (`src/risk/`, `src/execution/`)**: `RiskManager` 19 check (`R00..R18` + `R19_NEWS_BLACKOUT` su `NewsCalendar` CSV/JSON), `PositionSizer`, `OrderManager` 2-fasi (`CMD_ACK` + dedup + `KillSwitch HARD` latched), `Reconciler` 5s FNV-1a, `MultiAccountReplicator` (`symbol_map` + equity scaling + unwind proporzionale/integrale).
- **Ops & Analytics (`src/ops/`, `src/analytics/`)**: `AlertService` (WinHTTP TLS + outbox SQLite `alerts_outbox` + deduplica + backoff), `StandbyLease` (epoch fencing su SQLite), `Mt5Supervisor` (`/portable /config` + watchdog backoff), `performance_report` (Sharpe, Sortino, SQN, MFE/MAE, HTML+SVG).
- **Persistenza & UI (`src/storage/`, `src/ui/`)**: Dual-DB SQLite WAL (`journal.db` FULL + `telemetry.db` NORMAL + `PersistenceWriter`), `MainWindow` Qt 6.8.3 OpenGL a 6 dock (`Account Manager`, `Market Watch`, `FinancialChart`, `Telemetria Sistema`, `Blotter & Ticket`, `Strategy SDK & Replay L2`, `Log & Latenze`).

## 6. Procedure Emergenza
1. **Kill Switch HARD**: pulsante rosso `KILL SWITCH` nella toolbar GUI -> latched su `journal.db`, chiude solo posizioni `0x40000000`. Sblocco manuale tramite `RESET KS`.
2. **Crash Dump**: in caso di eccezione nativa non gestita vengono salvati file `.dmp` in `logs/` tramite `MiniDumpWriteDump`.
3. **Porta `26500` occupata**: `Mt5TcpServer` usa `SO_EXCLUSIVEADDRUSE` su Windows e segnala errore esplicito senza duplicare istanze daemon in ascolto.
