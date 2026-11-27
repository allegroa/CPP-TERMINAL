Agisci come **Principal Systems Architect & Quantitative Trading C++ Engineer**.
Devi analizzare la specifica di progetto descritta di seguito (**`CPP-TERMINAL`**) e produrre una revisione tecnica rigorosa volta ad **aggiornare, migliorare ed integrare** l'architettura, individuando lacune, rischi operativi, colli di bottiglia ed edge case reali.

---

### 1. Obiettivo del Software
Realizzare un **terminale di trading desktop + trading engine proprietario** scritto **rigorosamente in C++20**, utilizzando **MetaTrader 5 (MT5)** esclusivamente come bridge passivo di esecuzione e feed di mercato verso il broker **Tickmill** (e opzionalmente altri broker MT5).
Il sistema deve sostituire il terminale operativo quotidiano offrendo all'utente:
- controllo completo e personalizzabile di **grafici**, **log**, **risk management** e **strategie** interamente fuori da MT5;
- supporto simultaneo a **più login / conti MT5** (Demo e Live, anche multi-broker) aggregati in un'unica applicazione C++;
- stesso codice C++ tra esecuzione **Live/Demo** e **Backtest/Replay** deterministico (aggirando il blocco dei socket nello Strategy Tester MT5).

---

### 2. Vincoli Non Negoziabili
1. **Linguaggio 100% C++20**: core engine, networking, charting, GUI, persistenza, indicatori, strategie e backtester devono essere sviluppati esclusivamente in **C++20** (zero Python, Node.js, Electron o runtime interpretati).
2. **Unico componente non C++**: un thin-client MQL5 (`BridgeGatewayEA.mq5`, ~350 righe) su MT5 con **zero logica di trading** e **zero DLL esterne** (vietate `libzmq.dll`, pipe DLL o importazioni binarie per evitare crash del terminale MT5).
3. **IDE & Toolchain fissa (Windows x64)**:
   - **IDE**: Microsoft Visual Studio Code (`CMakePresets.json`, `.vscode/{settings,tasks,launch}.json`, debug nativo `cppvsdbg` con `F5`, gestione coesistenza `clangd` / `cpptools`).
   - **Compilatore & Build**: `MSVC 14.44` (`/std:c++20 /W4 /permissive- /utf-8 /EHsc`) + `CMake >= 3.25` + `Ninja` (`CMAKE_EXPORT_COMPILE_COMMANDS=ON`).
4. **Dipendenze gestite via CMake `FetchContent`** (nessuna installazione globale manuale):
   - Networking: `Standalone Asio` (IOCP nativo Windows, zero Boost).
   - Serializzazione: `nlohmann/json` (v1 LP-JSON) con framing predisposto a payload binario v2.
   - Logging: `spdlog` (asincrono multi-sink).
   - Persistenza: `SQLite3` (amalgamation statica, `PRAGMA journal_mode=WAL; synchronous=NORMAL;`).
   - GUI & Grafici: `GLFW` + `DirectX 11` (o `OpenGL 3.3`) + `Dear ImGui (docking)` + `ImPlot`.
   - Test: `Catch2 v3` integrato in `CTest`.
5. **Contesto Broker Tickmill (EU)**: conti RAW (commissioni per lotto + swap reali), leve ESMA (`1:30` FX, `1:20` Indici, `1:2` Crypto), vincoli `SYMBOL_TRADE_STOPS_LEVEL` e `FREEZE_LEVEL`, possibile coesistenza sul conto MT5 di altri EA nativi che **non devono mai essere interferiti**.

---

### 3. Tutte le Funzionalità Richieste (`A–I`)

#### A. Multi-Login / Multi-Account Simultaneo
- Un processo MT5 gestisce 1 solo login; si avviano **N istanze MT5 portabili** (`terminal64.exe /portable`), ciascuna su 1 grafico pulito con `BridgeGatewayEA.mq5` connesso via TCP loopback (`127.0.0.1:26500`, estendibile in LAN sicura) verso un **unico `Mt5TcpServer` C++**.
- Whitelist MT5: `127.0.0.1` (senza porta) in *Consenti WebRequest per gli URL elencati*, *Algo Trading* abilitato, *DLL* disabilitato.
- Identificazione univoca sessione: `AccountKey = { broker_server, login }`, `trade_mode` (`DEMO` | `LIVE`), `session_token`, stato (`CONNECTING` | `READY` | `DEGRADED` | `DISCONNECTED`).
- Vista aggregata e per singolo login di balance, equity, margine, posizioni e ordini; routing ordini su conto singolo o replicato su più conti.

#### B. Protocollo Wire & Bridge TCP
- **Framing binario fisso `16 byte` little-endian** + payload (max `4 MiB`):
  `magic (uint16_t = 0x5443)`, `version (uint8_t = 1)`, `msg_type (uint8_t)`, `flags (uint16_t: 0=JSON_UTF8 v1, 1=BINARY v2)`, `reserved (uint16_t)`, `seq_or_req_id (uint32_t)`, `payload_len (uint32_t)`.
- **Separazione logica Data Plane / Control Plane**:
  - *Handshake & Liveness*: `HELLO` (MT5->C++: login, server, currency, leverage, trade_mode, token, capabilities, ea_version), `HELLO_ACK`, `PING`/`PONG` ogni `1000 ms` (`DEGRADED > 2000 ms`, `DISCONNECTED > 3000 ms`).
  - *Stream (MT5->C++ )*: `TICK`, `BAR_CLOSE`, `ACCOUNT_SNAPSHOT`, `TRADE_EVENT` (da `OnTradeTransaction`, con `profit`, `commission`, `swap`, `fee`, `retcode`).
  - *Control & Execution (C++->MT5 con `CMD_REPLY` abbinato a `req_id`)*: `SUBSCRIBE_SYMBOLS`, `GET_SYMBOL_SPECS`, `GET_HISTORY_BARS`, `GET_OPEN_POSITIONS`, `GET_PENDING_ORDERS`, `GET_DEALS_HISTORY`, `PLACE_ORDER`, `MODIFY_POSITION`, `CLOSE_POSITION`, `CANCEL_ORDER`.
- **Idempotenza**: ogni `PLACE_ORDER` persiste in SQLite un `client_order_id` univoco prima dell'invio, propagandolo su `magic` + `comment` (`CT:<id>`).

#### C. Concorrenza & Dual-Mode (`GUI` / `Headless`)
- Core engine 100% disaccoppiato dalla UI (due eseguibili: `app_gui` desktop e `app_headless` daemon/VPS).
- **4 domini isolati**:
  1. `Network I/O Thread` (`asio::io_context`): socket, framing, heartbeat, code outbound.
  2. `Core Engine Thread` (Single-Thread Event Loop deterministico): unico proprietario mutabile di market data, strategie, risk, execution e SQLite; zero mutex sul percorso critico; pubblica uno `std::shared_ptr<const UiSnapshot>` atomico immutabile verso la UI.
  3. `UI Render Thread` (`main`, `60+ FPS`): legge solo `UiSnapshot` + ring-buffer log e invia comandi utente in coda MPSC.
  4. `Async Logger Thread` (`spdlog`): scrive su disco fuori dai thread critici.

#### D. Market Data, Timeframe Custom & Indicatori C++
- Ring buffer preallocati per-simbolo (`65.536` tick, `10.000` barre/TF) senza allocazioni a regime.
- `BarBuilder` real-time da tick su timeframe standard (`M1..D1`) e **custom** (`10s`, `3m`, `N-tick`, `Range-bar`) con backfill storico iniziale via `GET_HISTORY_BARS`.
- Indicatori C++ puri (`SMA`, `EMA`, `Bollinger Bands`, `RSI`, `ATR Wilder`, `ADX`, `VWAP`) con aggiornamento incrementale.

#### E. Execution Engine, Risk Management & Safety
- **Demo-First obbligatorio**: `allow_live_trading = false` di default; i conti `LIVE` partono in sola lettura finché non sbloccati esplicitamente.
- **9 controlli pre-trade bloccanti**: sessione `READY`, whitelist `(account, symbol)`, `spread <= max_spread_pts`, `STOPS_LEVEL`/`FREEZE_LEVEL`, margine post-trade `<= max_margin_pct` (es. `15%` con leve ESMA), rischio/trade `<= max_risk_pct`, `daily_dd < max_daily_dd_pct`, circuit breaker `consecutive_sl < max_consecutive_sl`, rate-limiter ordini/minuto.
- **Isolamento rigoroso `magic_number`**: l'engine tocca solo posizioni/ordini dei propri `magic` configurati.
- **Macchina a stati ordine**: `CREATED -> VALIDATED -> SENT -> ACKED -> (OPEN | PARTIAL) -> (FILLED | CANCELED | REJECTED | EXPIRED | UNKNOWN)`.
- **Classificazione retcode**: retry controllato solo su errori transitori (`REQUOTE`, `PRICE_CHANGED`); **zero retry ciechi** su timeout TCP (`UNKNOWN` -> `Reconciler` contro `GET_OPEN_POSITIONS`/`GET_PENDING_ORDERS`/`GET_DEALS_HISTORY`).
- **Contabilità netta reale**: `net_pnl = profit + commission + swap + fee`.
- **Global Kill Switch**: modalità `SOFT` (blocco nuovi ingressi + cancel pendenti propri) o `HARD` (+ chiusura a mercato posizioni dei propri `magic`).

#### F. Interfaccia Grafica Custom (6 Pannelli Dockabili `Dear ImGui + ImPlot`)
1. **Risk & Kill-Switch Bar** (toolbar fissa): DD globale, sessioni connesse, `KILL SWITCH` protetto, pausa globale.
2. **Account Manager (Multi-Login)**: tabella live conti con badge `DEMO`/`LIVE`, RTT ms, Balance, Equity, Free Margin, Margin %, P/L netto giorno, toggle trading per conto.
3. **Chart Panel (Multi-Istanza)**: candele OHLC via `ImPlot`, selettore `(Account, Simbolo, Timeframe)` inclusi TF custom, Bid/Ask + spread live, linee interattive Entry/SL/TP/Pendenti, toggle indicatori e sub-chart (`RSI`, `ATR`, `Equity`).
4. **Positions & Orders Blotter + Ticket**: vista aggregata/filtrata per login e magic, modifica SL/TP, chiusura parziale/totale, Ticket manuale con calcolatore lotto automatico da `% rischio` e SL.
5. **Log Console Avanzata**: streaming real-time dal ring-buffer `spdlog` (`20.000` righe), colori per severità, filtri live per livello/modulo/account/simbolo/testo-regex, pausa auto-scroll, export su file.
6. **Strategy & Hot-Reload Panel**: stato strategie (`RUNNING`/`PAUSED`/`TRIPPED`), metriche intraday (trade, WR, PF, P/L netto, DD), modifica e validazione schema parametri JSON a caldo.

#### G. Logging, Persistenza SQLite WAL & Telemetria
- `spdlog` multi-sink: file rotante giornaliero (`logs/terminal_YYYYMMDD.log`), audit esecuzioni (`logs/execution_YYYYMMDD.jsonl`), ring-buffer RAM per GUI.
- SQLite WAL (`accounts`, `orders`, `executions`, `positions_snapshot`, `risk_events`).
- Telemetria completa per ordine: `t_signal`, `t_risk_ok`, `t_tcp_send`, `t_mt5_ack`, `t_fill`, slippage (`requested_price` vs `fill_price`), `spread_at_entry`, `retcode`, costi netti.

#### H. Strategy SDK & Replay Backtester
- Interfaccia `IStrategy` (`on_init`, `on_tick`, `on_bar`, `on_order_update`, `on_timer`, `on_config_reload`).
- Astrazione `IClock` (`SystemClock` / `SimulatedClock`) + `IBrokerAdapter` (`Mt5TcpServer` / `ReplayAdapter` su CSV tick/M1 esportati da MT5 con bid/ask, latenza simulata e spread stress).

#### I. Roadmap Prevista (`M0–M5`)
- **M0**: Setup VS Code + CMake/MSVC/Ninja + `FetchContent` + `Catch2` verde (`0 warning /W4`).
- **M1**: Protocollo 16B + `Mt5TcpServer` + `BridgeGatewayEA.mq5` connesso a 2 istanze MT5 portabili.
- **M2**: `MarketDataStore`, `BarBuilder`, indicatori C++, `spdlog`, `SQLite WAL`.
- **M3**: `RiskManager`, `OrderManager`, `Reconciler`, `KillSwitch` validati su Demo + fault-injection.
- **M4**: Terminale GUI `Dear ImGui + ImPlot` completo (`>= 60 FPS`).
- **M5**: `StrategyHost` + `ReplayAdapter` deterministico con parità Demo/Replay.

---

### 4. Output Richiesto (Cosa Devi Fornire)
Analizza criticamente l'intero progetto e rispondi in **italiano**, in modo strutturato e ad alta densità tecnica, coprendo esattamente questi 4 punti:

1. **Audit Critico & Edge Case Tecnici**:
   Individua punti deboli, assunzioni fragili o trappole implementative reali tra C++20, MQL5 e Tickmill (es.: semantica non bloccante/timeout di `SocketRead`/`SocketSend` in MQL5; acquisizione tick multi-simbolo da un singolo grafico EA tramite `OnTimer`/`MarketBookAdd` vs `OnTick`; limite di **31 caratteri** del campo `comment` in MT5 e troncamento da parte dei broker per l'idempotenza `client_order_id`; gestione conti **Hedging vs Netting** e partial fill; rollover di mezzanotte, disconnessioni parziali, clock skew PC/Server Tickmill; sicurezza socket/token; prestazioni rendering ImPlot su decine di migliaia di candele/tick).
2. **Miglioramenti & Nuove Funzionalità Prioritizzate**:
   Proponi integrazioni concrete classificate per priorità (**`P0` Critiche/Bloccanti**, **`P1` Alto Valore**, **`P2` Evolutive**), indicando per ciascuna: problema risolto, design tecnico C++/MQL5, impatto su architettura/file e complessità.
3. **Analisi Protocollo, Affidabilità & UX Avanzata**:
   Valuta se convenga mantenere un singolo socket TCP per istanza MT5 o sdoppiare Data/Control, come strutturare il passaggio al payload binario v2, strategie di disaster recovery/hot-standby, e funzioni ad alto impatto per un terminale pro (es. order-entry visivo click-and-drag su grafico, DOM/tick chart, alert esterni HTTP/Telegram in C++, reportistica e metriche avanzate).
4. **Patch Pronta per la Specifica (`SPEC.md`)**:
   Fornisci in chiusura un blocco organico di **integrazioni e correzioni pronte da applicare** alla specifica tecnica (nuovi campi messaggio, correzioni al protocollo, estensioni SQLite, nuovi check di rischio o modifiche ai moduli), rispettando tassativamente i vincoli **100% C++20** e **zero DLL / zero logica su MT5**.
