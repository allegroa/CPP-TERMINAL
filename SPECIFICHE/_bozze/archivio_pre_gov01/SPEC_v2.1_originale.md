# SPEC — CPP-TERMINAL (Terminale & Engine di Trading C++20 su Bridge MT5 / Tickmill)

- **Versione:** `2.1` *(Directory NTFS Dedicata + GUI Qt 6.8.3 Tema J.A.R.V.I.S.)*
- **Data:** `2026-11-23`
- **Linguaggio Target:** `C++20` (100% logica, UI, persistenza, risk, alert e backtest; zero QML/JS)
- **Directory Progetto (NTFS Locale):** `E:\Software\CPP-TERMINAL\` *(sorgenti, build, SQLite WAL e log — `1494,9 GB` liberi)*
- **Mirror Specifica Drive:** `G:\Il mio Drive\GESTIONE TITS\99_PROGETTI\P2606 - Bot26\CPP-TERMINAL\SPEC.md`
- **IDE Target:** Microsoft Visual Studio Code (`C:\Users\alleg\AppData\Local\Programs\Microsoft VS Code`)
- **Toolchain:** `MSVC 14.44` (VS 2022 Community) + `CMake >= 3.25` + `Ninja` (`x64`) + `Qt 6.8.3` (`C:\Qt\6.8.3\msvc2022_64`)

---

## 1. Obiettivo e Sintesi delle Ispirazioni Architetturali

Realizzare un terminale e trading engine nativo in **C++20**, disaccoppiato da MetaTrader 5, capace di gestire **N login simultanei** (Demo/Live, anche multi-broker), con grafici custom ad alte prestazioni, logging strutturato, dual-DB SQLite WAL, gestione del rischio deterministica, backtester sullo stesso codice di produzione e interfaccia desktop **Qt 6** in stile HUD olografico **J.A.R.V.I.S.** (sfondo nero con sfumature blu elettrico/ciano e nucleo animato).

| Riferimento | Elemento Adottato | Elemento Scartato / Motivo |
| :--- | :--- | :--- |
| **`huy-bui-tech/mt5_api`** & **`hafezmehr/trading_bot_socket`** | Socket TCP nativo MQL5 (`SocketConnect`) verso server TCP C++ su loopback `127.0.0.1`. | **Zero DLL lato MT5**: nessuna importazione binaria nel processo terminale, isolamento totale da crash o aggiornamenti MT5. |
| **`DWX ZeroMQ`** & **`jmscraig/MQL-ZeroMQ`** | Separazione fisica e logica **Data Plane (`DATA`)** vs **Execution/Control Plane (`EXEC`)** su 2 chart/thread dedicati per istanza MT5. | Scartate `libzmq.dll` / `libsodium.dll` esterne per eliminare dipendenze fragili e permessi DLL su MT5. |
| **`MetaApi`** | Gestione **Multi-Account / Multi-Login** simultanea tramite `SessionRegistry`, cursori di ripresa (`resume_cursor`) e riconciliazione periodica. | Scartato proxy cloud, canoni mensili, latenza WAN e custodia credenziali su server terzi. |
| **`Zorro Trader`** | Core C++ **100% disaccoppiato dalla GUI** (build `libcore` + `app_headless.exe` Qt-free) + `IBrokerAdapter` unica tra Live e Replay a livelli di fedeltà. | Scartato linguaggio proprietario `Lite-C`; adottato C++20 standard con determinismo numerico rigoroso. |
| **`Quantower` / `MultiCharts`** + **`Qt 6.8.3 OpenGL/Widgets`** | Workspace dockabile multi-monitor persistente, `FinancialChartWidget` OpenGL custom, order-entry visivo drag-and-drop, tabelle virtualizzate e tema HUD **J.A.R.V.I.S.** | Scartato QML/JS e wrapper GPL esterni; 100% C++20 con `QtWidgets` + `QOpenGLWidget`. |

---

## 2. Stack Tecnologico, Build & Ambiente VS Code (Rigorosamente C++20)

### 2.1 Compilatore, Flag Obbligatori e Preset CMake

| Componente | Configurazione Obbligatoria |
| :--- | :--- |
| **Compilatore** | `MSVC 14.44` (`cl.exe` `x64`) |
| **Flag C++** | `/std:c++20 /W4 /permissive- /utf-8 /EHsc /fp:precise /Zc:__cplusplus /external:anglebrackets /external:W0` |
| **Macro Globali** | `ASIO_STANDALONE`, `_WIN32_WINNT=0x0A00`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN` |
| **Build & Preset** | `CMake >= 3.25` + `Ninja` + `CMakePresets.json`: `debug-x64`, `release-x64`, `asan-x64` (`/fsanitize=address`), `CMAKE_EXPORT_COMPILE_COMMANDS=ON`, `CMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64`, analisi statica `clang-tidy` |
| **Regole Qt CMake** | `CMAKE_AUTOMOC=ON`, `CMAKE_AUTORCC=ON`, `CMAKE_AUTOUIC=ON` solo su target GUI; step post-build con `C:/Qt/6.8.3/msvc2022_64/bin/windeployqt.exe` |
| **Separazione `libcore` / UI** | **`libcore` e `app_headless.exe` sono 100% Qt-free** (nessun `#include <Q...>` consentito). Solo `app_gui.exe` linka Qt 6. |
| **IDE VS Code** | `.vscode/settings.json` (IntelliSense di `cpptools` **disattivato** quando `clangd` è attivo su `compile_commands.json`), `.vscode/tasks.json`, `.vscode/launch.json` (`cppvsdbg` con `F5`) |
| **Unico componente non C++** | `mql5/BridgeGatewayEA.mq5` — **stesso binario `.ex5` caricato su 2 chart per istanza MT5** tramite parametro `InpMode = DATA \| EXEC` (**zero DLL**, **zero logica strategica**) |

### 2.2 Dipendenze C/C++ (`Qt 6.8.3` Locale + `FetchContent` Pinnato su SHA)

- **Regola di riproducibilità**: ogni `FetchContent_Declare` usa obbligatoriamente **`GIT_TAG` su SHA commit esatto** (vietati branch mobili). I warning di terze parti vengono soppressi con `SYSTEM` / `/external:W0`.

| Dominio | Libreria / API | Provenienza & Ruolo Architetturale |
| :--- | :--- | :--- |
| **GUI, Docking & OpenGL** | **Qt 6.8.3** (`Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets`, `Qt6::OpenGL`, `Qt6::OpenGLWidgets`, `Qt6::Svg`) | Kit locale `C:\Qt\6.8.3\msvc2022_64` già installato; 100% C++20 (zero QML/JS), `QDockWidget`, `QOpenGLWidget`, QSS e `QAbstractTableModel`. |
| **Networking** | `Standalone Asio` (header-only) | `FetchContent` SHA fisso; server TCP asincrono multi-sessione su IOCP Windows (`TCP_NODELAY` attivo, zero Boost). |
| **Serializzazione** | `nlohmann/json` | `FetchContent` SHA fisso; payload v1 LP-JSON compatto con framing pronto al binario v2. |
| **Logging** | `spdlog` | `FetchContent` SHA fisso; logger asincrono multi-sink con overflow policy **`overrun_oldest`**. |
| **Persistenza** | `SQLite3` (amalgamation C) | `FetchContent` SHA fisso; compilazione statica in-tree, architettura **Dual-DB WAL** (`journal.db` + `telemetry.db`) su `E:\Software\CPP-TERMINAL\data\`. |
| **Sicurezza & Rete OS** | **WinHTTP** + **DPAPI** (Windows SDK) | Alert esterni HTTPS (Telegram/Webhook) e cifratura segreti/credenziali locali **senza dipendenze OpenSSL**. |
| **Testing** | `Catch2 v3` | `FetchContent` SHA fisso; suite unit/integration/fault-injection + golden vector protocollo in `CTest`. |

---

## 3. Alberatura del Progetto (`E:\Software\CPP-TERMINAL\`)

```text
E:\Software\CPP-TERMINAL\
├── CMakeLists.txt
├── CMakePresets.json              # debug-x64, release-x64, asan-x64 + CMAKE_PREFIX_PATH Qt 6.8.3
├── SPEC.md
├── .vscode/
│   ├── settings.json              # clangd attivo, cpptools IntelliSense disattivato
│   ├── tasks.json                 # Configure / Build / CTest / Deploy Qt
│   └── launch.json                # Debug cppvsdbg (F5) su app_gui, app_headless, tests
├── config/
│   └── app.json
├── resources/
│   ├── resources.qrc              # Embed QSS, icone SVG HUD e font monospace
│   └── jarvis_theme.qss           # Foglio di stile nero/blu elettrico con sfumature e bordi HUD
├── mql5/
│   ├── BridgeGatewayEA.mq5        # Unico EA parametrizzato InpMode = DATA | EXEC
│   ├── Protocol.mqh               # Framing 16B, HMAC-SHA256, ring dedup binario, I/O non bloccante
│   └── README_MT5_SETUP.md
├── src/
│   ├── core/                      # [Qt-free]
│   │   ├── types.hpp              # AccountKey, AccountId, Price, Volume, Magic32, TimestampUs/Ms
│   │   ├── clock.hpp              # IClock (SystemClock / SimulatedClock) + monotonic_us()
│   │   ├── clock_sync.hpp         # Stima NTP 4-timestamp offset server-PC + tick_age_ms
│   │   ├── event_bus.hpp          # Tipi evento interni + code MPSC
│   │   ├── config.hpp             # Loader & validatore JSON configurazione
│   │   ├── logger.hpp             # Setup spdlog async (overrun_oldest) + GUI ring-buffer sink
│   │   └── secret_store.hpp       # Cifratura/decifratura segreti locali via Windows DPAPI
│   ├── protocol/                  # [Qt-free]
│   │   ├── frame.hpp              # Header binario 16B little-endian + chunking + resync magic
│   │   ├── messages.hpp           # Struct tipizzate v1/v2 (AUTH_CHALLENGE, HELLO, TICK, ...)
│   │   ├── codec.hpp              # Serializzazione/deserializzazione + controllo limiti per tipo
│   │   └── hmac_auth.hpp          # Generazione nonce & verifica HMAC-SHA256 constant-time
│   ├── bridge/                    # [Qt-free]
│   │   ├── broker_adapter.hpp     # Interfaccia astratta IBrokerAdapter
│   │   ├── tcp_server.hpp         # Mt5TcpServer (Asio IOCP, bind 127.0.0.1, TCP_NODELAY)
│   │   ├── mt5_session.hpp        # State machine sessione DATA/EXEC, auth, chunking, timeout
│   │   ├── session_registry.hpp   # Mappa AccountKey -> coppia canali (DATA, EXEC)
│   │   ├── symbol_spec_cache.hpp  # Cache specifiche tick/volume/stops/filling/sessioni/swap
│   │   ├── supervisor.hpp         # [M6] Spawn terminal64 /portable /config, startup.ini, watchdog
│   │   └── replay_adapter.hpp     # Adattatore storico deterministico (livelli L0/L1/L2)
│   ├── market/                    # [Qt-free]
│   │   ├── tick_ring_buffer.hpp   # Ring preallocato O(1) + viste read-only / seqlock
│   │   ├── bar_builder.hpp        # Bucketing su time_msc server (M1..D1 + custom) + backfill stitch
│   │   ├── market_data_store.hpp  # Store centrale quotazioni, candele e buffer backfill
│   │   └── indicators.hpp         # SMA, EMA, BB, RSI, ATR Wilder, ADX, VWAP in C++ puro
│   ├── risk/                      # [Qt-free]
│   │   ├── risk_rules.hpp         # 17 controlli pre-trade puri e deterministici
│   │   ├── position_sizer.hpp     # Normalizzazione step/limit + sizing con CALC_PROFIT/MARGIN
│   │   ├── risk_manager.hpp       # Gate pre-trade + policy Netting/Hedging + circuit breaker
│   │   └── kill_switch.hpp        # Stato latched su journal.db + loop chiusura HARD con timeout
│   ├── execution/                 # [Qt-free]
│   │   ├── order_state.hpp        # Macchina a stati OrderState + retcode Tickmill/MT5
│   │   ├── intent_journal.hpp     # Persistenza sincrona su journal.db (synchronous=FULL)
│   │   ├── order_manager.hpp      # OrderSendAsync, CMD_ACK 2-fasi, TTL/retry, magic32
│   │   ├── reconciler.hpp         # Riconciliazione on-connect, su UNKNOWN e periodica ogni 5s
│   │   └── lease_manager.hpp      # [M6] Gestione epoch monotono e lease anti split-brain
│   ├── storage/                   # [Qt-free]
│   │   ├── sqlite_store.hpp       # Wrapper RAII SQLite3 WAL + Online Backup + migrations
│   │   ├── persistence_writer.hpp # Thread writer asincrono per telemetry.db (synchronous=NORMAL)
│   │   ├── schema_journal.sql     # DDL accounts, orders, order_events, engine_state
│   │   └── schema_telemetry.sql   # DDL deals, positions_snapshot, risk_events, specs, clock, alerts
│   ├── alerts/                    # [Qt-free]
│   │   └── alert_service.hpp      # [M6/P1] WinHTTP HTTPS + alerts_outbox SQLite + backoff/dedup
│   ├── strategy/                  # [Qt-free]
│   │   ├── strategy.hpp           # Classe base astratta IStrategy (strategy_id 1..1023)
│   │   ├── strategy_host.hpp      # Dispatch deterministico + hot-reload config
│   │   └── strategies/            # Implementazioni strategie C++20
│   ├── ui/                        # [Qt 6.8.3 Widgets + OpenGL]
│   │   ├── snapshot_publisher.hpp # Triple-buffer con indice atomico (20-30 Hz) + viste serie
│   │   ├── main_window.hpp        # QMainWindow dockabile + saveState/restoreState + layout HUD
│   │   ├── jarvis_backdrop_widget.hpp # Sfondo olografico animato 6 anelli reattivo allo stato
│   │   ├── hud_frame.hpp          # Contenitore pannello glassmorfico + corner brackets luminosi
│   │   ├── financial_chart_widget.hpp # QOpenGLWidget OHLC + culling/decimazione + DragLineY
│   │   ├── models/
│   │   │   ├── accounts_model.hpp # QAbstractTableModel multi-login
│   │   │   ├── blotter_model.hpp  # QAbstractTableModel posizioni & ordini pendenti
│   │   │   └── log_model.hpp      # QAbstractTableModel ring 20k righe + QSortFilterProxyModel
│   │   └── docks/
│   │       ├── risk_toolbar.hpp
│   │       ├── accounts_dock.hpp
│   │       ├── chart_dock.hpp
│   │       ├── blotter_dock.hpp
│   │       ├── log_dock.hpp
│   │       └── strategy_dock.hpp
│   └── app/
│       ├── main_gui.cpp           # Entry point desktop Qt 6 (app_gui.exe) + Core engine
│       └── main_headless.cpp      # Entry point daemon CLI/VPS Qt-free (app_headless.exe)
├── build\                         # Artifact build MSVC + Ninja (locale NTFS)
├── data\                          # journal.db + telemetry.db + layout.bin (locale NTFS)
├── logs\                          # terminal_YYYYMMDD.log + execution_YYYYMMDD.jsonl
└── tests\
    ├── unit/                      # Inclusi golden vector hex protocollo C++/MQL5
    └── integration/               # Fault injection: drop ACK, delay reply, dup frame, mid-order drop
```

---

## 4. Architettura Multi-Login, Dual-Chart per Istanza MT5 & Sicurezza

```text
+--------------------------------------------+    TCP 127.0.0.1:26500 (DATA + EXEC)
| MT5 Istanza #1 (/portable) - Login A       |
|  ├─ Chart 1: BridgeGatewayEA (InpMode=DATA)| ----+
|  └─ Chart 2: BridgeGatewayEA (InpMode=EXEC)| ----+
+--------------------------------------------+     |    +---------------------------------------+
                                                   +--> |      CPP-TERMINAL (Processo C++20)    |
+--------------------------------------------+     |    |  Mt5TcpServer (Asio IOCP, NODELAY)    |
| MT5 Istanza #2 (/portable) - Login B       |     |    |  -> HMAC Auth + SessionRegistry       |
|  ├─ Chart 1: BridgeGatewayEA (InpMode=DATA)| ----+    |  -> Core Loop (Single-Thread, Qt-free)|
|  └─ Chart 2: BridgeGatewayEA (InpMode=EXEC)| ----+    |  -> journal.db + PersistenceWriter    |
+--------------------------------------------+          |  -> Triple-Buffer -> Qt 6 JARVIS UI   |
                                                        +---------------------------------------+
```

### 4.1 Separazione Fisica su 2 Chart per Istanza MT5
Un singolo chart MT5 esegue un unico thread MQL5: aprire due socket dallo stesso EA non dà parallelismo. Ogni istanza portabile (`terminal64.exe /portable`) esegue quindi **lo stesso `BridgeGatewayEA.ex5` su 2 chart puliti**:

| Piano / Chart | `InpMode` | Responsabilità Esclusive | Meccanismo MQL5 |
| :--- | :--- | :--- | :--- |
| **Chart 1 — Data Plane** | `DATA` | Stream tick multi-simbolo, chiusure candele, `ACCOUNT_SNAPSHOT`, risposta a `GET_HISTORY_BARS` (paginato), `RESYNC` | `EventSetMillisecondTimer(10..15ms)` + `CopyTicksRange(COPY_TICKS_ALL, last_time_msc)` con dedup `(time_msc, bid, ask, vol)`. **Non dipende** da `OnTick` singolo né da `MarketBookAdd`/DOM (spesso assente su CFD FX). |
| **Chart 2 — Exec Plane** | `EXEC` | Ricezione ed esecuzione ordini, `OrderSendAsync`, `TRADE_EVENT` (`OnTradeTransaction`), `CHECK_ORDER`/`CALC_MARGIN`/`CALC_PROFIT`, `PING/PONG` + stato terminale, `failsafe` su perdita ping | `OrderSendAsync` correlato tramite `request_id` (`TRADE_TRANSACTION_REQUEST`), evitando blocchi del thread da `OrderSend` sincrono e tollerando eventi in arrivo prima del return. |

- **Ordinamento cross-plane**: eventi su `DATA` ed `EXEC` vengono correlati lato C++ tramite `time_msc` server (e `sequence` locale per singolo piano).

### 4.2 I/O Socket Non-Bloccante in MQL5 & Mitigazione Nagle
- **Zero blocchi sul thread del chart**:
  - Lettura: verificare sempre `SocketIsReadable(sock) > 0` prima di invocare `SocketRead(..., timeout = 0..1ms)`.
  - Scrittura: verificare `SocketIsWritable(sock)`, eseguire **un unico `SocketSend` per frame** (header `16B` + payload concatenati in un solo buffer) con loop su offset parziali e tetto massimo di coda in uscita.
  - **Conflation sotto pressione**: se `SocketIsWritable` è falso o la coda `DATA` è satura, i frame `TICK` vengono conflati mantenendo solo l'ultimo tick per simbolo; i frame `EXEC`/`CTRL` hanno flag `PRIORITY`.
- **Mitigazione Nagle/Delayed ACK**: MQL5 non espone `TCP_NODELAY`; il server C++ abilita `asio::ip::tcp::no_delay(true)` e invia frame completi in singola `async_write`. In **M1** l'RTT `p99` su loopback è gate di accettazione misurato.

### 4.3 Regole Multi-Istanza, Sicurezza & Autenticazione
- **Whitelist MT5**: `127.0.0.1` (senza porta) in *Strumenti -> Opzioni -> Consiglieri Esperti -> Consenti WebRequest per gli URL elencati*; *Consenti trading algoritmico* abilitato; *Consenti importazioni DLL* **disabilitato**.
- **Limitazione Strategy Tester MT5**: le funzioni `Socket*` sono bloccate nello Strategy Tester. Tutto il backtest gira nativamente in C++ tramite `ReplayAdapter`.
- **Bind e Accesso Remoto**: il server C++ ascolta **solo su `127.0.0.1`**. Eventuale controllo da altra macchina avviene solo tramite tunnel cifrato esterno (WireGuard/SSH), poiché MQL5 non supporta mTLS.
- **Handshake Challenge-Response HMAC-SHA256 (Zero DLL)**:
  1. Alla connessione TCP, il server C++ invia `AUTH_CHALLENGE(nonce_16B)` (timeout `2000 ms`, altrimenti chiude).
  2. L'EA calcola `HMAC-SHA256(secret, nonce || login || server || channel)` in MQL5 puro usando `CryptEncode(CRYPT_HASH_SHA256)` e invia `HELLO`.
  3. Il server C++ verifica l'HMAC in constant-time con il segreto decifrato da **DPAPI** (`SecretStore`), evitando segreti in chiaro nei `.set` o protocollo vulnerabile a replay locale.

---

## 5. Protocollo Wire v2.0 (Frame, Messaggi, Namespace Magic32 & Idempotenza)

### 5.1 Framing Binario Fisso (`16 byte`, Little-Endian)

| Offset | Campo | Tipo | Descrizione |
| :--- | :--- | :--- | :--- |
| `0..1` | `magic` | `uint16_t` | Costante `0x5443` (`"TC"`). Su desincronizzazione/corruzione: scan byte-by-byte su `magic` + reset sessione o scarto frame. |
| `2` | `version` | `uint8_t` | Versione protocollo (`1`). |
| `3` | `msg_type` | `uint8_t` | Codice enumerato tipo messaggio. |
| `4..5` | `flags` | `uint16_t` | `bit0`: `BINARY` (`0=JSON_UTF8` v1, `1=BINARY` v2); `bit1`: `CHUNK_CONT`; `bit2`: `CHUNK_LAST`; `bit3`: `PRIORITY`. |
| `6` | `channel` | `uint8_t` | `0=CTRL`, `1=DATA`, `2=EXEC`. |
| `7` | `epoch_lo` | `uint8_t` | Byte basso dell'`epoch` di fencing anti split-brain. |
| `8..11` | `seq_or_req_id` | `uint32_t` | `stream_seq` (confronto wrap-safe) per stream `DATA`/`TRADE_EVENT`; `req_id` per comandi/risposte. |
| `12..15` | `payload_len` | `uint32_t` | Lunghezza payload in byte. **Limite di sicurezza default: `64 KiB`** per prevenire DoS/allocazioni anomale (`4 MiB` solo se negoziato in `HELLO`). |

- **Chunking**: messaggi voluminosi (es. `GET_HISTORY_BARS` a pagine da `1000` barre) vengono spezzati in frame `<= 64 KiB` con `CHUNK_CONT` e `CHUNK_LAST`.

### 5.2 Catalogo Messaggi

| Direzione | `msg_type` | Semantica & Campi Chiave |
| :--- | :--- | :--- |
| C++ -> EA | `AUTH_CHALLENGE` | `nonce_16b`, `proto_max` |
| EA -> C++ | `HELLO` | `login`, `server`, `currency`, `leverage`, `trade_mode` (`DEMO\|LIVE`), `margin_mode` (`HEDGING\|NETTING\|EXCHANGE`), `channel` (`DATA\|EXEC`), `hmac`, `proto_max`, `features` (bitmap), `terminal_build`, `ea_version`, `symbol_suffix`, `dom_supported` |
| C++ -> EA | `HELLO_ACK` | `accepted`, `reason`, `epoch (u64)`, `subscribe_symbols[]`, `heartbeat_ms (1000)`, `failsafe { ping_timeout_ms, action: NONE\|FREEZE\|CLOSE_OWN }`, `resume_cursor { last_tick_time_msc, last_deal_ticket }`, `clock_sync_t0` |
| Entrambi | `PING` / `PONG` | **ClockSync NTP 4-timestamp**: `t_pc_send`, `t_srv`, `t_pc_recv`. Il `PING` EA trasporta anche: `terminal_connected`, `trade_allowed { terminal, mql, account, expert }`, `ping_last_us`. Soglie: `DEGRADED > 2000 ms`, `DISCONNECTED > 3000 ms` o `terminal_connected=false` / `trade_allowed=false`. |
| EA -> C++ | `TICK` | `sym_id (u16)`, `time_msc (i64)`, `bid`, `ask`, `last`, `vol`, `flags`, `stream_seq` |
| EA -> C++ | `BAR_CLOSE` | `sym_id`, `tf`, `open_ts_ms`, `o`, `h`, `l`, `c`, `tick_vol`, `spread_pts`, `stream_seq` |
| EA -> C++ | `ACCOUNT_SNAPSHOT` | `balance`, `equity`, `margin`, `free_margin`, `margin_level`, `srv_time_msc`, `stream_seq` |
| EA -> C++ | `TRADE_EVENT` | Da `OnTradeTransaction`: `event`, `position_id`, `deal_entry`, `deal_reason`, `order_ticket`, `deal_ticket`, `request_id`, `time_msc`, `symbol`, `magic`, `comment`, `price`, `vol`, `profit`, `commission`, `swap`, `fee`, `retcode`, `stream_seq` |
| C++ -> EA | `SUBSCRIBE_SYMBOLS` | `symbols[]` -> `CMD_REPLY`: mappa `symbol -> sym_id (u16)` + supporto DOM per simbolo |
| C++ -> EA | `RESYNC` | `from_tick_time_msc`, `from_deal_ticket` (recupero gap dopo riconnessione via `CopyTicksRange` / `HistoryDeals`) |
| C++ -> EA | `GET_SYMBOL_SPECS` | `digits`, `point`, `tick_size`, `tick_value_profit`, `tick_value_loss`, `contract_size`, `volume_min/max/step/limit`, `stops_level`, `freeze_level`, `filling_mode`, `exe_mode`, `trade_mode`, `order_mode`, `expiration_mode`, `swap_mode`, `swap_long`, `swap_short`, `swap_rollover3days`, `margin_currency`, `profit_currency`, `sessions` |
| C++ -> EA | `CHECK_ORDER` / `CALC_MARGIN` / `CALC_PROFIT` | Wrapper data-only di `OrderCheck`, `OrderCalcMargin`, `OrderCalcProfit` per sizing e verifica pre-trade esatta lato broker |
| C++ -> EA | `GET_HISTORY_BARS` / `GET_OPEN_POSITIONS` / `GET_PENDING_ORDERS` / `GET_DEALS_HISTORY` / `GET_CMD_STATUS` | Lettura stato e storico paginato (include interrogazione puntuale per `client_order_id` su ring dedup/history) |
| C++ -> EA | `PLACE_ORDER` | `client_order_id (u64 <= 2^53-1)`, `epoch (u64)`, `strategy_id (1..1023)`, `symbol`, `side`, `type`, `filling`, `deviation_pts`, `volume`, `price`, `sl` (**OBBLIGATORIO**), `tp`, `expiration`, `magic32`, `comment` (`"CT" + base36(coid)`), `ttl_ms` |
| C++ -> EA | `MODIFY_POSITION` / `CLOSE_POSITION` / `CANCEL_ORDER` | Gestione posizioni/ordini filtrata per `magic32` / `position_id` / `order_ticket` |
| EA -> C++ | `CMD_ACK` | **Fase 1 ricezione**: `req_id`, `client_order_id`, `recv_time_msc` (inviato **prima** di `OrderSendAsync`) |
| EA -> C++ | `CMD_REPLY` | **Fase 2 esito**: `req_id`, `ok`, `dedup_hit`, `retcode`, `order_ticket`, `deal_ticket`, `position_id`, `request_id`, `err_msg`, `data{}` |

### 5.3 Schema `magic32` Isolato, Ring Dedup Binario & Semantica Timeout/Retry
1. **Namespace `magic32` senza collisioni con altri EA**:
   - Il campo `comment` (max `31` char, alterato dai broker con `[sl ...]`, `[tp ...]`, partial close) **non è mai chiave primaria**.
   - Ogni ordine gestito usa un `magic` 31-bit positivo riservato:
     `magic32 = 0x40000000u | ((strategy_id & 0x3FFu) << 20) | (coid & 0xFFFFFu)`
     - Bit 30 = `1` (`>= 1.073.741.824`): separa nettamente gli ordini di `CPP-TERMINAL` da qualsiasi EA esterno sul conto (`< 1 miliardo`).
     - Bit 29..20 (`strategy_id`, `1..1023`) + Bit 19..0 (`coid` low 20 bit) + commento secondario `CT<base36(coid)>` (max 14 char).
     - `Reconciler` identifica univocamente gli ordini tramite `is_managed_magic(m)`, `position_id` / `order_ticket` e match fuzzy (`magic32 + symbol + side + volume + time_msc`).
2. **Ring Dedup EA Persistito su File Binario (NO `GlobalVariable`)**:
   - L'EA mantiene in RAM un ring buffer di `256` record fissi `{ coid_u64, retcode, order_ticket, position_id, deal_ticket, ts_srv }` salvato su file binario locale per login (`Files\cpp_term_dedup_<login>.bin`, `FILE_BIN` — esente da troncamento `double` a 53 bit di `GlobalVariable`).
   - Un comando duplicato con stesso `client_order_id` restituisce immediatamente l'esito cached (`dedup_hit=true`) senza reinviare al broker.
3. **Regola Inequivocabile Timeout & Retry**:
   - **Timeout trasporto TCP prima di `CMD_ACK`**: è ammesso un reinvio con lo **stesso `client_order_id` solo finché `now - t_signal <= ttl_ms`** (se l'EA l'aveva già ricevuto risponde dal ring dedup). Scaduto `ttl_ms`, stato -> `UNKNOWN` e intervento `Reconciler`.
   - **Timeout trasporto TCP dopo `CMD_ACK` oppure retcode broker `TRADE_RETCODE_TIMEOUT (10012)`**: **divieto assoluto di retry cieco**. Lo stato passa a `UNKNOWN` -> interrogazione `GET_CMD_STATUS(coid)` + `Reconciler`. Solo a conferma di mancata esecuzione e TTL ancora valido è ammesso un nuovo tentativo.
   - **Retry transitori con backoff** (solo su mancata esecuzione certa): `REQUOTE`, `PRICE_CHANGED`, `PRICE_OFF`/`OFF_QUOTES`, `TOO_MANY_REQUESTS`, `CONNECTION` breve. **Nessun retry** su `MARKET_CLOSED`, `NO_MONEY`, `INVALID_STOPS`, `INVALID_VOLUME`, `TRADE_DISABLED`.

### 5.4 Evoluzione a Payload Binario v2
- Negoziazione `proto_max` / `features` in `HELLO`; abilitazione per-frame tramite `flags.bit0 = 1`.
- Passaggio prioritario di `TICK` e `BAR_CLOSE` in struct packed little-endian (`int64` mantissa prezzi scalati con `digits` delle specs, `uint16 sym_id`, `int64 time_msc`).
- Validazione obbligatoria con **golden vector in hex** condivisi nei test `Catch2` + fuzzing del parser.

---

## 6. Modello di Concorrenza e Dataflow (5 Domini Isolati)

```text
+-----------------------+    MPSC Queue    +-----------------------------------+
| 1. Network I/O Thread | ---------------> | 2. Core Engine Thread             |
|   (Asio IOCP, NODELAY)| <--------------- |   (Single-Thread Event Loop)      |
+-----------------------+  Outbound Queue  |   - ClockSync & MarketDataStore   |
                                           |   - StrategyHost & RiskManager    |
                                           |   - OrderManager + journal.db(FULL)|
                                           +-----------------------------------+
                                              |          |               |
                         Batch Async Queue    |          | Triple-Buffer | Async Queue
                         (telemetry)          v          v (20-30 Hz)    v
                         +------------------------+  +----------------+  +--------------------+
                         | 3. PersistenceWriter   |  | 4. Qt GUI      |  | 5. Async Logger    |
                         |   telemetry.db(NORMAL) |  |   QTimer+QPaint|  |   spdlog (overrun) |
                         +------------------------+  +----------------+  +--------------------+
```

1. **Network I/O Thread (`asio::io_context`)**: gestione socket multi-istanza (`DATA` + `EXEC`), HMAC auth, chunking, heartbeat.
2. **Core Engine Thread (Single-Thread Event Loop deterministico, 100% Qt-free)**: unico proprietario mutabile di `MarketDataStore`, `ClockSync`, `StrategyHost`, `RiskManager`, `OrderManager` e `IntentJournal` (`journal.db` con `synchronous=FULL` solo su transizioni ordine). Zero mutex nel loop critico.
3. **PersistenceWriter Thread**: thread dedicato per scrittura batch asincrona su `telemetry.db` (`WAL`, `synchronous=NORMAL`) di deal, snapshot posizioni, metriche latenza, eventi risk e outbox alert — zero stalli sul Core Thread.
4. **UI Render Thread (`QApplication` main thread)**: guidato da `QTimer` a `20–30 Hz`, legge **`SnapshotPublisher` a triple-buffer con indice atomico** e viste read-only / delta sulle serie OHLC (zero flood di signal/slot cross-thread dal Core durante burst di tick). Invia azioni utente al Core tramite coda MPSC.
5. **Async Logger Thread (`spdlog`)**: scrittura disco rotante + JSONL con policy `overrun_oldest` per non bloccare mai il Core Thread.

---

## 7. Sottosistemi Core (Contratti e Responsabilità)

### 7.1 `MarketDataStore`, `ClockSync`, `BarBuilder` & Backfill Stitching
- **ClockSync (NTP 4-timestamp)**: calcola l'offset `server_time - pc_steady_time` tramite `PING/PONG`, isola la telemetria dal clock skew di Windows e alimenta il controllo `tick_age_ms`.
- **Backfill & Stitching**: durante `GET_HISTORY_BARS`, i tick live in arrivo vengono bufferizzati e cuciti (*stitching*) per `time_msc` server; l'ultima barra storica incompleta viene sempre ricostruita dai tick live senza buchi né duplicati.
- **Bucketing Temporale Server**: ogni candela (`M1..D1`, `10s`, `3m`, `N-tick`, `Range-bar`) usa esclusivamente `time_msc` del server broker.
- **Indicatori C++ (`indicators.hpp`)**: `SMA`, `EMA`, `Bollinger Bands`, `RSI`, `ATR Wilder`, `ADX`, `VWAP` con aggiornamento incrementale.

### 7.2 `RiskManager` (17 Controlli Pre-Trade Bloccanti + Fail-Safe)
- **Default di sicurezza**: `allow_live_trading = false` (`LIVE` in sola lettura finché non sbloccato esplicitamente).
- **Controlli Pre-Trade Bloccanti**:
  1. Stato sessione `READY` (`terminal_connected == true` e tutti i flag `trade_allowed == true`) + trading abilitato sul conto.
  2. Flag `allow_live_trading` attivo se `trade_mode == LIVE`.
  3. Coppia `(account, symbol)` presente in `symbol_whitelist`.
  4. `spread_pts <= max_spread_pts`.
  5. Rispetto `SYMBOL_TRADE_STOPS_LEVEL` e `FREEZE_LEVEL`.
  6. Margine post-trade `<= max_margin_usage_pct` verificato via `CALC_MARGIN` (leve ESMA: `1:30` FX, `1:20` Indici, `1:2` Crypto).
  7. Rischio monetario per trade `<= max_risk_per_trade_pct` con volume normalizzato su `volume_min/max/step/limit` e sizing verificato via `CALC_PROFIT`.
  8. `daily_dd < max_daily_dd_pct` calcolato su **equity**, con reset giornaliero ancorato all'orario server.
  9. Circuit breaker: `consecutive_sl < max_consecutive_sl`.
  10. Rate-limiter anti-loop: `<= max_orders_per_minute` per `(account, strategy)`.
  11. `margin_level >= min_margin_level_pct` (buffer esplicito sopra lo stop-out broker).
  12. `CHECK_ORDER` (`OrderCheck`) superato con esito positivo lato MT5.
  13. **SL obbligatorio presente** su ogni `PLACE_ORDER` e conforme a `STOPS_LEVEL`.
  14. `tick_age_ms <= max_tick_age_ms` (blocco su feed stale anche a socket TCP vivo).
  15. Simbolo tradabile e mercato aperto (`trade_mode`, `sessions` da `SymbolSpecCache`).
  16. Esposizione netta per valuta `<= max_ccy_exposure`.
  17. Fuori da finestra blackout rollover/news (orario server, es. `23:55–00:10`), `epoch` valido e `inflight_orders <= max_inflight_per_account`.
- **Policy `ACCOUNT_MARGIN_MODE`**: sui conti `NETTING`, è ammessa **una sola `strategy_id` per simbolo** (rifiuto su conflitto); il `Reconciler` gestisce lo stato per `position_id`.
- **Kill Switch & Fail-Safe Lato EA**:
  - Stato **latched** su `journal.db` (`engine_state.kill_switch_latched`), persistente tra riavvii fino a reset esplicito utente.
  - Modalità `HARD`: loop di chiusura fino a flat su tutti i `magic32` gestiti, rispettando `FREEZE_LEVEL`, con timeout ed escalation `AlertService`.
  - **Protezione perdita bridge**: in `HELLO_ACK`, il Core invia `failsafe { ping_timeout_ms, action: NONE | FREEZE | CLOSE_OWN }`; l'EA `EXEC` applica la policy come puro dato in assenza di `PING`, senza alcuna logica autonoma.

### 7.3 `Execution Engine`, `Reconciler` & Contabilità Netta Reale
- **Macchina a Stati (`OrderState`)**: `CREATED -> VALIDATED -> SENT -> CMD_ACKED -> MT5_ACKED -> (OPEN | PARTIAL) -> (FILLED | CANCELED | REJECTED | EXPIRED | UNKNOWN)` — tollerante ad arrivo fuori ordine tra `OrderSendAsync` e `OnTradeTransaction`.
- **Riconciliazione Multi-Trigger (`Reconciler`)**:
  1. A ogni riconnessione (`HELLO_ACK` + `RESYNC` da `resume_cursor`).
  2. Su qualsiasi ordine in stato `UNKNOWN`.
  3. **Periodica ogni `5s`**: confronto hash di posizioni aperte e ordini pendenti contro MT5 per rilevare drift silenziosi.
- **Contabilità Netta Reale**: `net_pnl` aggregato **per `position_id`** su tutti i deal associati (`DEAL_ENTRY_IN / OUT / INOUT / OUT_BY`), includendo `profit + commission + swap + fee`.

### 7.4 `Strategy SDK` & `ReplayAdapter` Deterministico
- **Interfaccia `IStrategy`**: `on_init`, `on_tick`, `on_bar`, `on_order_update`, `on_timer`, `on_config_reload`.
- **Livelli di Fedeltà Replay** (espliciti e dichiarati, senza assunzioni irrealistiche di parità totale):
  - **`L0`**: fill bid/ask su storico tick/M1 esportato da MT5.
  - **`L1`**: `L0` + latenza di rete/broker simulata + spread/slippage stress.
  - **`L2`**: `L1` + vincoli `SymbolSpecs` (`STOPS_LEVEL`, `FREEZE_LEVEL`, `filling_mode`, sessioni/rollover).
- **Regole di Determinismo**: compilazione `/fp:precise`, divieto di iterare `std::unordered_*` nel percorso decisionale, PRNG con seed fisso, tempo letto esclusivamente da `IClock`.

---

## 8. Design System GUI — Qt 6.8.3 Tema Olografico "J.A.R.V.I.S." (100% C++20)

### 8.1 Palette Cromatica, Sfumature & Materiali HUD
Interfaccia dark ad altissimo contrasto ispirata a console tattica **J.A.R.V.I.S.** (`resources/jarvis_theme.qss` + custom `paintEvent`):

| Elemento Visivo | Specifiche Colore / Sfumatura |
| :--- | :--- |
| **Sfondo Base (`QMainWindow`)** | Nero/Ossidiana (`#020408`) con gradiente radiale blu notte profondo (`#050E1E` -> `#091E3A`) centrato sul nucleo posteriore. |
| **Accenti Primari (Blu Elettrico / Ciano)** | Blu elettrico `#0088FF`, Ciano primario `#00E5FF`, Highlight `#33F6FF`. |
| **Pannelli & Dock (`HudFrame` + `QDockWidget`)** | Vetro scuro traslucido `rgba(4, 12, 24, 205)`, bordo sottile `1px solid rgba(0, 200, 255, 0.40)` e **corner brackets HUD** (`┌ ┐ └ ┘`) luminescenti agli angoli. |
| **Stati Operativi & Risk** | `READY / DEMO` = Blu elettrico/Ciano `#00E5FF` · `PROFIT` = `#00FFAA` · `DEGRADED / LIVE LOCKED` = Ambra `#FFB000` · `LOSS / KILL SWITCH` = Rosso `#FF2244`. |
| **Tipografia** | Titoli HUD maiuscoli con tracking esteso; valori numerici/prezzi/latenze con font **monospace tabellare** (`Consolas` / `JetBrains Mono`) per evitare sfarfallii sui tick. |
| **Layout Multi-Monitor** | `QMainWindow` con `DockNestingEnabled`, salvataggio/ripristino binario su `data/layout.bin` (`saveState`/`restoreState`). |

### 8.2 Sfondo Animato `JarvisBackdropWidget`
- Widget sottostante al workspace (`QOpenGLWidget` / `QPainter` antialiased, FPS configurabile `30/60` o disattivabile via config).
- **Geometria Core**:
  - **6 anelli concentrici** rotanti in direzioni alternate (CW/CCW): archi segmentati ad alta luminosità, tacche graduate `360°`, orbite sottili e bagliore radiale ciano/blu elettrico pulsante.
  - Griglia tecnica periferica e micro-particelle a bassissimo contrasto sui bordi schermo.
- **Reattività allo Stato Engine**:
  - `READY`: rotazione fluida blu elettrico/ciano (`#0088FF` / `#00E5FF`).
  - `ORDER / ACTIVE`: breve impulso radiale ciano vivo (`#33F6FF`).
  - `DEGRADED / DISCONNECTED`: transizione ad Ambra (`#FFB000`) pulsante.
  - `KILL SWITCH LATCHED`: anelli esterni in Rosso (`#FF2244`) con blocco visivo evidente.
- **Leggibilità Operativa**: opacità attenuata (`15–25%`, configurabile) sotto i dock di lavoro/grafici attivi; modalità `IDLE / OVERVIEW` a piena visibilità centrale.

### 8.3 `FinancialChartWidget` (Custom `QOpenGLWidget` C++, Zero Dipendenze GPL)
- **Rendering GPU ad alte prestazioni**:
  - **Culling** rigoroso sul solo intervallo visibile e **decimazione min/max per pixel-colonna** su serie storiche grandi (`0` allocazioni per frame).
  - Griglia HUD sottile blu elettrico sfumata ai bordi, candele rialziste/ribassiste coerenti con la palette, linee `Bid`/`Ask` + badge `Spread` live.
- **Timeframe & Indicatori**: TF standard (`M1..D1`) e custom (`10s`, `N-tick`, `Range-bar`); overlay `SMA/EMA/Bollinger/VWAP` e sub-chart (`RSI`, `ATR`, `Equity`).
- **Order-Entry Visivo**: linee trascinabili `Entry / SL / TP` in stato *preview* con calcolo automatico lotti e rischio monetario live; modifica posizioni con debounce + conferma esplicita; modalità *armed* + scorciatoie da tastiera.
- **Alternative DOM su FX**: dove `dom_supported == false`, switch rapido verso tick chart, time & sales (con flag BUY/SELL) e grafico storico spread.

### 8.4 Pannelli Dockabili Qt (`QDockWidget` + Modelli Virtualizzati)

| Pannello / Dock | Componenti Qt & Funzionalità |
| :--- | :--- |
| **1. Risk & Kill-Switch Bar** *(Toolbar fissa superiore)* | Stato engine/lease, DD giornaliero globale, stato canali `(DATA/EXEC)` per login, pulsante **`KILL SWITCH`** protetto con stato latched persistente, pausa globale. |
| **2. Account Manager Dock** | `QTableView` + `AccountsModel`: badge `DEMO`/`LIVE`, `margin_mode`, stato `DATA/EXEC`, RTT `p50/p99`, `terminal_connected` & `trade_allowed`, Balance, Equity, Margin %, P/L netto giorno, toggle trading per conto. |
| **3. Chart Dock** *(Multi-Istanza)* | `FinancialChartWidget` OpenGL con selettore `(Account, Simbolo, TF)`, toolbar indicatori, order-entry visivo e sub-chart. |
| **4. Blotter & Ticket Dock** | `QTableView` + `BlotterModel` aggregato o filtrato per login/`magic32`; modifica SL/TP, chiusura parziale/totale, Ticket manuale con sizing automatico da `% rischio` + `CALC_PROFIT/MARGIN`. |
| **5. Log & Telemetry Dock** | `QTableView` + `LogModel` virtualizzato su ring-buffer `20.000` righe + `QSortFilterProxyModel` (filtri istantanei per livello/modulo/account/simbolo/regex, colori severità, pausa auto-scroll, export) + scheda istogrammi latenza `p50/p99`. |
| **6. Strategy & Hot-Reload Dock** | Lista strategie (`strategy_id`, stato, trade, WR, PF, P/L netto, DD), editor parametri JSON validato con hot-reload. |

---

## 9. Persistenza SQLite Dual-DB, Logging & Alert

### 9.1 Architettura Dual-DB SQLite (`PRAGMA foreign_keys=ON; journal_mode=WAL; user_version` + `schema_migrations`)

1. **`E:\Software\CPP-TERMINAL\data\journal.db` (`synchronous=FULL`, scritto dal Core solo su eventi critici ordine/stato)**:
   - `accounts(account_id INTEGER PK, server TEXT, login INTEGER, currency TEXT, trade_mode TEXT, margin_mode TEXT, UNIQUE(server, login))`
   - `orders(client_order_id INTEGER PK, account_id INTEGER FK, strategy_id INTEGER, magic INTEGER, symbol TEXT, side TEXT, type TEXT, volume_req REAL, volume_filled REAL, price_req REAL, price_fill REAL, sl REAL, tp REAL, state TEXT, retcode INTEGER, order_ticket INTEGER, position_id INTEGER, epoch INTEGER, last_req_id INTEGER, t_signal_us INTEGER, t_risk_ok_us INTEGER, t_tcp_send_us INTEGER, t_cmd_ack_us INTEGER, t_mt5_ack_us INTEGER, t_fill_us INTEGER, ts_srv_msc INTEGER, slippage_pts REAL, spread_at_entry_pts REAL)`
   - `order_events(id INTEGER PK, client_order_id INTEGER FK, ts_mono_us INTEGER, ts_srv_msc INTEGER, from_state TEXT, to_state TEXT, detail TEXT)`
   - `engine_state(key TEXT PK, value TEXT)` *(es. `coid_high_water` con salto `+1000` al riavvio, `kill_switch_latched`, `epoch`)*.

2. **`E:\Software\CPP-TERMINAL\data\telemetry.db` (`synchronous=NORMAL`, scritto in batch dal thread `PersistenceWriter`)**:
   - `deals(ticket INTEGER PK, account_id INTEGER, order_ticket INTEGER, position_id INTEGER, entry TEXT, reason TEXT, volume REAL, price REAL, profit REAL, commission REAL, swap REAL, fee REAL, time_msc INTEGER, magic INTEGER, comment TEXT)`
   - `positions_snapshot`, `risk_events`, `symbol_specs`, `clock_sync`, `latency_metrics`, `alerts_outbox`.
   - Backup a caldo tramite **SQLite Online Backup API**.

### 9.2 Logging (`spdlog` async `overrun_oldest`) & `AlertService`
- `E:\Software\CPP-TERMINAL\logs\terminal_YYYYMMDD.log` + `execution_YYYYMMDD.jsonl` + ring-buffer RAM `20.000` righe GUI.
- **`AlertService`** (`[M6/P1]`): client HTTPS nativo Windows **WinHTTP** (Telegram/Webhook, zero OpenSSL), outbox persistente su `telemetry.db.alerts_outbox`, retry/backoff esponenziale e deduplicazione per alert.

---

## 10. Piano di Sviluppo Incrementale (`M0–M5` Core + `M6` Operatività & Fase 2)

| Milestone | Deliverable Principali | Gate di Validazione (Criterio Oggettivo) | Dipendenze |
| :--- | :--- | :--- | :--- |
| **M0 — Setup VS Code, Qt 6.8.3 & Shell J.A.R.V.I.S.** | Scaffolding completo in `E:\Software\CPP-TERMINAL\`, `CMakeLists.txt`, `CMakePresets.json` (`CMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64`, `debug`/`release`/`asan`), `FetchContent` pinnato su **SHA**, `/external:W0`, `/fp:precise`, `.vscode/*` (`clangd`), target `libcore` (Qt-free), `app_headless`, `app_gui` con finestra prototipo `JarvisBackdropWidget` blu elettrico/nero animato + `windeployqt`, `tests` | Compilazione pulita `MSVC 14.44 + Ninja` (`0 errori, 0 warning /W4`), debug `F5` in VS Code, finestra Qt J.A.R.V.I.S. avviabile a 60 FPS e `ctest` verde. | — |
| **M1 — Protocollo 16B, Auth HMAC & Dual-Chart Bridge** | `frame.hpp`, `messages.hpp`, `hmac_auth.hpp`, `SecretStore` (DPAPI), `ClockSync`, `Mt5TcpServer` (`NODELAY`), `BridgeGatewayEA.mq5` (`DATA\|EXEC`, I/O non bloccante, `CopyTicksRange`) | Connessione simultanea di **2 istanze MT5 portabili** (`4` socket totali: `DATA`+`EXEC` per login), auth HMAC valida, RTT loopback `p99` misurato, zero perdite tick multi-simbolo. | M0 |
| **M2 — MarketData, Stitch, Dual-DB SQLite & Logging** | `MarketDataStore`, `BarBuilder` su `time_msc` server + backfill stitch, `SymbolSpecCache`, `indicators.hpp`, `journal.db` (`FULL`) + `telemetry.db` (`PersistenceWriter`), `spdlog` async (`overrun_oldest`) | Test unitari verdi su bucketing server, stitching live/history, indicatori C++ e persistenza Dual-DB WAL senza blocchi del Core. | M0, M1 |
| **M3 — Execution Async, 17 Risk Check, Reconciler & Fault Injection** | `OrderSendAsync`, `CMD_ACK` 2-fasi + ring dedup binario EA, `magic32` (`0x40000000`), 17 check + `OrderCheck`/`CALC_*`, `Reconciler` (5s hash + on-demand), `KillSwitch` latched + `failsafe` EA | Test live su conto **Demo** + suite **fault-injection** (`drop ACK`, `delay reply`, `frame duplicato`, `disconnect a metà ordine`, verifica zero ordini duplicati). | M1, M2 |
| **M4 — Terminale GUI Qt 6.8.3 Completo Tema J.A.R.V.I.S.** | `SnapshotPublisher` triple-buffer (`20–30 Hz`), `MainWindow` dockabile con `HudFrame` & `jarvis_theme.qss`, `JarvisBackdropWidget` reattivo allo stato, `FinancialChartWidget` OpenGL (culling/decimazione + order-entry drag), `AccountsModel`/`BlotterModel`/`LogModel` virtualizzati, istogrammi latenza | Rendering fluido `>= 60 FPS` con 2+ login attivi, latenza Core inalterata, esecuzione/modifica da grafico, salvataggio layout multi-monitor e filtri log istantanei su `20k` righe. | M1, M2, M3 |
| **M5 — Strategy SDK & Replay Deterministico (`L0–L2`)** | `IStrategy`, `StrategyHost`, `ReplayAdapter` (`L0`/`L1`/`L2`), prima strategia C++ di riferimento | 2 run consecutivi **bit-identical** su storico Tickmill + verifica operativa su Demo con lo stesso codice strategia. | M2, M3 |
| **M6 — Operatività, Hardening & Fase 2** *(Post-Core)* | `Supervisor` (`terminal64 /portable /config` + watchdog + DPAPI), `AlertService` (WinHTTP + outbox), **Binary v2** (golden vector C++/MQL5 + fuzz parser), replica multi-conto (`symbol_map` + equity scaling + unwind policy), Hot-Standby con fencing `epoch`/lease, reportistica MAE/MFE/SQN/HTML+SVG, blackout calendario news locale | Test integrazione specifici per ciascun modulo abilitato; nessuna regressione sulle suite M0–M5. | M3, M4, M5 |

---

## 11. Configurazione di Riferimento (`config/app.json` v2.1)

```json
{
  "server": {
    "bind_address": "127.0.0.1",
    "port": 26500,
    "heartbeat_interval_ms": 1000,
    "degraded_threshold_ms": 2000,
    "heartbeat_timeout_ms": 3000,
    "default_max_frame_bytes": 65536
  },
  "security": {
    "use_dpapi_secrets": true,
    "secret_key_alias": "cpp_terminal_bridge_hmac",
    "allow_live_trading": false
  },
  "databases": {
    "journal_path": "E:/Software/CPP-TERMINAL/data/journal.db",
    "telemetry_path": "E:/Software/CPP-TERMINAL/data/telemetry.db"
  },
  "accounts": [
    {
      "server": "TickmillEU-Demo",
      "login": 0,
      "label": "Tickmill Demo",
      "enabled": true,
      "trading_enabled": true,
      "managed_strategy_ids": [1, 2],
      "symbol_whitelist": ["EURUSD", "GBPUSD", "DE40", "USTEC"],
      "failsafe": { "ping_timeout_ms": 5000, "action": "FREEZE" }
    },
    {
      "server": "TickmillEU-Live",
      "login": 55740898,
      "label": "Tickmill Live",
      "enabled": true,
      "trading_enabled": false,
      "managed_strategy_ids": [1],
      "symbol_whitelist": ["EURUSD", "GBPUSD"],
      "failsafe": { "ping_timeout_ms": 5000, "action": "CLOSE_OWN" }
    }
  ],
  "risk": {
    "max_risk_per_trade_pct": 1.0,
    "max_margin_usage_pct": 15.0,
    "min_margin_level_pct": 250.0,
    "max_daily_dd_pct": 3.0,
    "max_consecutive_sl": 3,
    "max_orders_per_minute": 10,
    "max_inflight_per_account": 4,
    "max_tick_age_ms": 3000,
    "max_ccy_exposure_lots": 0.20,
    "rollover_blackout_server": { "start": "23:55", "end": "00:10" },
    "kill_switch_mode": "HARD"
  },
  "logging": {
    "level": "info",
    "directory": "E:/Software/CPP-TERMINAL/logs",
    "async_policy": "overrun_oldest",
    "gui_ring_buffer_lines": 20000
  },
  "ui": {
    "framework": "qt6",
    "theme": "jarvis_electric_blue",
    "jarvis_backdrop_enabled": true,
    "jarvis_backdrop_opacity": 0.22,
    "jarvis_fps": 60,
    "snapshot_hz": 25,
    "layout_file": "E:/Software/CPP-TERMINAL/data/layout.bin"
  }
}
```
