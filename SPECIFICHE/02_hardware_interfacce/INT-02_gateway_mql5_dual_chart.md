---
document_id: INT-02
tipo: INT
titolo: Gateway MQL5 Dual-Chart e Gestione Sessioni TCP
descrizione: Specifiche dell'EA passivo BridgeGatewayEA.mq5 su doppio chart (DATA e EXEC), I/O socket non bloccante, ring dedup binario e session registry lato C++
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Bridge MQL5 e Networking
ultimo_aggiornamento: 2026-11-27
supersedes: "INT-02 v2.2"
dipendenze:
  - ARC-01
  - INT-01
relazioni_core_ui: []
src_reference:
  - mql5/BridgeGatewayEA.mq5
  - mql5/Protocol.mqh
  - mql5/README_MT5_SETUP.md
  - src/bridge/tcp_server.hpp
  - src/bridge/tcp_server.cpp
  - src/bridge/mt5_session.hpp
  - src/bridge/mt5_session.cpp
  - src/bridge/session_registry.hpp
  - src/bridge/session_registry.cpp
---

# Gateway MQL5 Dual-Chart e Gestione Sessioni TCP (`INT-02`)

## 1. Principio Architetturale Zero-DLL & Zero-Logica

In MetaTrader 5 ogni grafico esegue un singolo thread MQL5: l'uso di due socket sullo stesso chart non produce parallelismo reale. Ogni istanza portabile (`terminal64.exe /portable`) esegue pertanto **lo stesso binario `BridgeGatewayEA.ex5` su 2 chart puliti**, configurati esclusivamente tramite `InpMode`:

| Chart | Parametro `InpMode` | Responsabilità Esclusive | Primitive MQL5 Impiegate |
| :--- | :---: | :--- | :--- |
| **Chart 1** | `MODE_DATA` | Stream tick multi-simbolo, barre chiuse, `ACCOUNT_SNAPSHOT`, `GET_SYMBOL_SPECS`, `GET_HISTORY_BARS`, `RESYNC` | `EventSetMillisecondTimer` (`10–15 ms`) + `CopyTicksRange(COPY_TICKS_ALL, last_time_msc)` con dedup `(time_msc, bid, ask, vol)`. Nessuna dipendenza da `MarketBookAdd`/DOM. |
| **Chart 2** | `MODE_EXEC` | `OrderSendAsync`, `TRADE_EVENT`, `CHECK_ORDER` / `CALC_MARGIN` / `CALC_PROFIT`, `GET_OPEN_POSITIONS` / `PENDING` / `DEALS` / `CMD_STATUS`, `PING/PONG`, `failsafe` | `OrderSendAsync` correlato con pool `CTAsyncSlot` + `OnTradeTransaction`, ring dedup binario su file, nessuna libreria `<Trade\Trade.mqh>` esterna. |

> [!IMPORTANT]
> **Vincoli Tassativi Lato MT5**:
> 1. **Zero DLL**: *Consenti importazioni DLL* DEVE rimanere **disabilitato** in MT5; le socket native richiedono solo `127.0.0.1` nella whitelist *Consenti WebRequest per gli URL elencati*.
> 2. **Zero logica strategica su MT5**: l'EA è un gateway passivo (I/O + dedup + failsafe guidato da parametri `HELLO_ACK`). Tutto il backtest gira in C++ (`ReplayAdapter`) perché le API `Socket*` sono bloccate nello Strategy Tester MT5.
> 3. **Isolamento distruttivo `0x40000000`**: `ClosePosition`, `CancelOrder` e `ExecuteFailsafeCloseOwn` verificano sempre `IsManagedMagic(magic)` e rifiutano qualsiasi ordine/posizione con bit 30 nullo.
> 4. **Identificabilità e Tracciamento Versione EA**: `BridgeGatewayEA` espone la versione `#property version "1.00"` e trasmette `"ea_version": "1.00"` nel payload JSON `HELLO`. Lato C++, `Mt5Session` effettua il parsing e registra `ea_version` nella riga di log di autenticazione.

---

## 2. I/O Socket Non-Bloccante e Stabilità MQL5 (`Protocol.mqh`, `BridgeGatewayEA.mq5`)

### 2.1 Meccanismo I/O e Mitigazione Backpressure

* **Lettura (`CTFrameReader::PollSocket`)**: verifica sempre `!SocketIsConnected(sock)` (uscita pulita immediata su chiusura peer) e `SocketIsReadable(sock) > 0` prima di leggere con timeout minimo; assembla i pacchetti fino a ricostruzione completa di frame `16B + payload`.
* **Scrittura (`CT_SendFrame` / `CT_SendChunkedJsonPacket`)**: verifica `SocketIsWritable(sock)` ed esegue **un solo `SocketSend` per frame completo** (header + payload concatenati) con gestione di invii parziali, evitando frammentazioni Nagle/Delayed ACK.
* **Conflation sotto pressione**: se la coda in uscita satura sul piano `DATA`, i frame `TICK` vengono conflati mantenendo solo l'ultimo tick per simbolo; comandi e risposte `EXEC` conservano priorità.

### 2.2 Correzioni Anti-Underflow e Stabilità Handshake (M1 Live Fix)

* **Differenze temporali unsigned (`ElapsedMs(now_ms, past_ms)`)**: tutte le differenze fra timestamp `GetTickCount64()` (`ulong`) usano `ElapsedMs` che restituisce `0` se `now_ms < past_ms`, prevenendo underflow a `~2^64` ms che causavano false scadenze heartbeat.
* **Campionamento Post-I/O**: `post_rx_ms = GetTickCount64()` è campionato **dopo** `ProcessIncomingFrames()`, impedendo al loop di considerare scaduto un `HELLO_ACK` o `PONG` appena ricevuto nel medesimo ciclo.
* **Guardia Handshake e Failsafe**:
  * Timeout `!g_authenticated` fissato a **`5000 ms`**.
  * `ExecuteFailsafeCloseOwn()` non può mai scattare mentre `!g_authenticated` o durante riconnessione transitoria: è armato esclusivamente dopo autenticazione valida (`g_failsafe_fired = false` in `HandleHelloAck`) e solo al superamento continuo di `g_failsafe_ms` di assenza connessione.

### 2.3 Scalabilità FX-20, Streaming Binary v2 LE e Verifica Hedging (`S5`)

* **Universo 20 coppie FX-G8**: `BridgeGatewayEA.mq5` (`InpSymbolsCsv`) e `Mt5TcpServer::evaluate_policy()` / `resolve_account_symbols()` sottoscrivono di default le 20 coppie FX-G8 canoniche di `UniverseSelector::kFxG8Pairs`.
* **Streaming Binary v2 LE (`InpBinaryTicks = true`)**: `StreamMultiSymbolTicks()` e `CT_BuildBinaryTickPacket()` (`Protocol.mqh`) inviano frame da **`66 byte`** (`16 B` header con `CT_FLAG_BINARY | CT_FLAG_PRIORITY` + `50 B` payload `TickV2` little-endian); lato C++, `Mt5Session::handle_message()` bypassa integralmente `nlohmann::json::parse` su `MsgType::Tick` con `kFlagBinary` e risolve `sym_id -> symbol` via `subscribe_symbols_`.
* **Spazio ID `101..399` & Verifica Hedging `POOL_DEMO`**: gli helper `CT_ExtractStrategyId` / `CT_IsManagedStrategyId` isolano i bot gestiti (`101..399` entro `0x40000000`); `evaluate_policy` e `runtime_m2_wiring` verificano esplicitamente `margin_mode == Hedging` bloccando l'ammissione in `POOL_DEMO` (`ERR-16`) sui conti in Netting.

---

## 3. Esecuzione Asincrona `EXEC`, Ring Dedup Binario e Risposte M2/M3

* **Pool `CTAsyncSlot`**: traccia gli invii `OrderSendAsync` tramite `request_id` di MT5. Poiché `OnTradeTransaction` può arrivare prima del ritorno di `OrderSendAsync`, la correlazione tollera eventi fuori ordine e aggiorna il record corrispondente via `coid` / `request_id` / `order_ticket`.
* **Two-Phase `CMD_ACK`**: alla ricezione di `PLACE_ORDER`, l'EA invia immediatamente `CMD_ACK(req_id, client_order_id, recv_time_msc)` **prima** di invocare `OrderSendAsync`.
* **Ring Dedup Binario Persistente (`256` slot)**:
  * Memorizzato in RAM e scritto su file binario locale per login: `` `Files\cpp_term_dedup_<login>.bin` `` (`FILE_BIN`). Scartato l'uso di `GlobalVariable` MQL5 poiché tronca a `double` 53-bit e introduce perdita di bit su ID 64-bit e timestamp.
  * Un `PLACE_ORDER` duplicato (stesso `client_order_id`) restituisce subito l'esito memorizzato (`dedup_hit = true`) senza inviare un secondo ordine al broker.
* **`HandleGetCmdStatus`**: interroga il ring dedup binario (ed eventualmente lo storico ordini/deal) restituendo i campi nell'ordine canonico `(order_ticket, deal_ticket, position_id)`.
* **Storico e Specifiche (`M2`)**: `HandleGetSymbolSpecs` invia l'intero set contrattuale MT5; `HandleGetHistoryBars` spedisce serie fino a `1000` barre per pagina tramite `CT_SendChunkedJsonPacket`; warning esplicito se un simbolo configurato manca dal Market Watch (`SymbolSelect`).

---

## 4. Server TCP C++ (`Mt5TcpServer`), `Mt5Session` e `SessionRegistry`

### 4.1 `Mt5TcpServer` e `Mt5Session`

* **`Mt5TcpServer`**: basato su `asio::io_context` IOCP (`127.0.0.1:26500`), applica `SO_EXCLUSIVEADDRUSE` su Windows e `asio::ip::tcp::no_delay(true)`. Espone `send_command(AccountKey, Channel, MsgType, payload, timeout_ms, callback)` associando un `req_id` univoco e timer di scadenza.
* **Inserimento prima della callback**: l'inserimento in `routed_sessions_` avviene **prima** dell'invocazione di `on_authenticated`, garantendo che i comandi di bootstrap (`GET_SYMBOL_SPECS`, `GET_HISTORY_BARS`) possano essere spediti immediatamente.
* **`Mt5Session`**: gestisce macchina a stati `ChallengeSent -> Authenticated -> Closed`, parser stream `FrameStreamParser` con resync su `0x5443`, `ChunkAssembler`, code prioritarie in uscita e timeout watchdog (`1000 ms` heartbeat, `2000 ms` `DEGRADED`, `3000 ms` `DISCONNECTED`).

### 4.2 `SessionRegistry` (Aggregazione Multi-Login & Daily DD)

| Campo / Regola | Semantica Implementata |
| :--- | :--- |
| **Chiave `AccountKey`** | `{ server, login }` associa automaticamente i due socket indipendenti (`DATA` + `EXEC`) in un singolo `AccountSessionSnapshot`. |
| **Stati `SessionHealth`** | `Connecting`, `Ready` (entrambi i canali connessi + `terminal_connected` + flag `trade_allowed`), `Degraded` (`RTT` / assenza ping `> 2000 ms`), `Disconnected` (`> 3000 ms` o perdita canale). |
| **Isolamento RTT** | `on_ping_pong()` aggiorna `ClockSync` dal canale `EXEC`; usa `DATA` solo come fallback se `EXEC` è offline. |
| **Anchor Giorno Server** | Calcola `daily_equity_high` per giorno broker (`server_time_msc / 86400000`) e pubblica `daily_dd_pct` coerente verso `RiskManager` e Top Bar GUI. |

---

## 5. Note Operative di Aggiornamento `.ex5`

* Ogni ricompilazione di `BridgeGatewayEA.mq5` con `MetaEditor64.exe` richiede la copia di `BridgeGatewayEA.ex5` (e `.mq5` / `Protocol.mqh`) nella cartella `MQL5\Experts\` dell'istanza MT5 e il ri-aggancio/cambio timeframe dei 2 chart attivi affinché `terminal64.exe` ricarichi il bytecode aggiornato (vedere [PROC-01](../06_procedure_operative/PROC-01_build_setup_mt5_e_procedure_emergenza.md)).

---

## 6. Questioni Aperte e Decisioni Rinviate

* Supporto opzionale a flusso DOM (`MarketBookAdd`) per simboli CFD/Futures su broker che espongono profondità di mercato (attualmente `dom_supported = false` con alternative visive tick/spread su GUI).
