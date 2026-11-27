---
document_id: INT-01
tipo: INT
titolo: Protocollo Wire v1/v2, Sicurezza HMAC-DPAPI e ClockSync
descrizione: Framing binario 16 byte, handshake HMAC-SHA256 con Windows DPAPI, catalogo messaggi JSON v1, codec Binary v2 LE e sincronizzazione NTP ClockSync
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Protocollo e Sicurezza
ultimo_aggiornamento: 2026-11-27
supersedes: "INT-01 v2.2"
dipendenze:
  - ARC-01
relazioni_core_ui: []
src_reference:
  - src/protocol/frame.hpp
  - src/protocol/messages.hpp
  - src/protocol/codec.hpp
  - src/protocol/codec.cpp
  - src/protocol/binary_v2.hpp
  - src/protocol/binary_v2.cpp
  - src/protocol/hmac_auth.hpp
  - src/protocol/hmac_auth.cpp
  - src/core/secret_store.hpp
  - src/core/secret_store.cpp
  - src/core/clock_sync.hpp
  - src/core/clock_sync.cpp
  - src/ai/ai_link_client.hpp
  - src/ai/ai_link_client.cpp
---

# Protocollo Wire, Sicurezza HMAC/DPAPI e ClockSync (`INT-01`)

## 1. Scopo e Modello di Trasporto

Questa specifica definisce il contratto binario wire tra il processo C++20 `CPP-TERMINAL` e l'Expert Advisor `BridgeGatewayEA.mq5` su loopback TCP. Il protocollo unisce un **framing binario fisso da 16 byte**, autenticazione **HMAC-SHA256 challenge-response**, payload **JSON UTF-8 v1** con chunking automatico e payload compatti **Binary v2 little-endian** per tick e ordini ad alta frequenza.

> [!IMPORTANT]
> **Vincoli Tassativi di Sicurezza Wire**:
> 1. Il server TCP DEVE effettuare il bind esclusivamente su `127.0.0.1` (default porta `26500`) con `asio::ip::tcp::no_delay(true)` e flag Windows `SO_EXCLUSIVEADDRUSE` (vietato `SO_REUSEADDR` per impedire hijacking o istanze duplicate in ascolto).
> 2. Il segreto condiviso HMAC DEVE risiedere cifrato via Windows DPAPI in `` `data/secrets/<alias>.dpapi` `` (`SecretStore`) e non DEVE mai apparire nei file di log o in chiaro nei `.set` persistenti su disco.
> 3. Qualsiasi frame con `payload_len > max_frame_bytes` (default `65536` byte) DEVE essere respinto dal parser per prevenire allocazioni anomale / DoS.

---

## 2. Framing Binario Fisso (`16 byte`, Little-Endian)

Ogni messaggio è incapsulato in un header fisso `FrameHeader` (`static_assert(sizeof(FrameHeader) == 16u)`):

| Offset | Campo | Tipo | Descrizione |
| :--- | :--- | :--- | :--- |
| `0..1` | `magic` | `uint16_t` | Costante `0x5443` (`"TC"`). Su desincronizzazione `InvalidMagic`, `FrameStreamParser` scansiona byte-by-byte il prossimo `0x5443` e scarta il prefisso corrotto. |
| `2` | `version` | `uint8_t` | Versione protocollo (`kProtocolVersion = 1`). |
| `3` | `msg_type` | `uint8_t` | Codice enumerato `MsgType` (`1..30`). |
| `4..5` | `flags` | `uint16_t` | Bitmask: `bit0` `kFlagBinary` (`0x0001`), `bit1` `kFlagChunkCont` (`0x0002`), `bit2` `kFlagChunkLast` (`0x0004`), `bit3` `kFlagPriority` (`0x0008`). |
| `6` | `channel` | `uint8_t` | `0 = Ctrl`, `1 = Data`, `2 = Exec`, `3 = Worker` (`AI-Link`). |
| `7` | `epoch_lo` | `uint8_t` | Byte basso dell'`epoch` di fencing anti split-brain. |
| `8..11` | `seq_or_req_id` | `uint32_t` | `stream_seq` per flussi `DATA`/`TRADE_EVENT`; `req_id` per comandi/risposte sincrone-asincrone. |
| `12..15` | `payload_len` | `uint32_t` | Lunghezza payload in byte (default max `64 KiB`, elevabile solo previa negoziazione `HELLO`). |

### 2.1 Chunking Multi-Frame (`> 64 KiB`)

* Messaggi voluminosi (es. `GET_HISTORY_BARS`, `GET_OPEN_POSITIONS`, `GET_DEALS_HISTORY`) vengono frammentati dal mittente tramite `build_chunked_json_frames()` (C++) e `CT_SendChunkedJsonPacket()` (MQL5).
* I frame intermedi portano `kFlagChunkCont`, l'ultimo frame porta `kFlagChunkLast` con lo stesso `(channel, msg_type, seq_or_req_id)` finché `ChunkAssembler` ricostruisce il JSON completo entro `kDefaultMaxFrameBytes` o il limite negoziato.

---

## 3. Sicurezza, DPAPI e Handshake HMAC-SHA256

### 3.1 `SecretStore` (Windows DPAPI) e `hmac_auth`

1. Al primo avvio con `use_dpapi_secrets: true`, se `` `data/secrets/<alias>.dpapi` `` è assente, `SecretStore` genera `32 byte` casuali via `BCryptGenRandom`, codifica in esadecimale (64 caratteri) e cifra tramite `CryptProtectData` (scope utente corrente Windows).
2. La CLI headless espone `--print-secret` e `--set-secret <valore>` per provisioning e rotazione guidata.
3. `hmac_auth` implementa `SHA-256` e `HMAC-SHA256` conformi a **RFC 2104** con confronto **constant-time** del digest a 32 byte (`64 hex`).

### 3.2 Sequenza di Autenticazione Canale (`DATA` / `EXEC`)

1. Subito dopo `accept()` TCP, il server invia `AUTH_CHALLENGE` con `nonce_16b` casuale (`BCryptGenRandom`) e `proto_max`. Timeout lato server: **`2000 ms`** (scaduto il timer la socket viene chiusa).
2. L'EA calcola in MQL5 nativo `HMAC-SHA256(secret, nonce_16b || "|" || login || "|" || server || "|" || channel_str)` usando `CryptEncode(CRYPT_HASH_SHA256)` e risponde con `HELLO`.
3. Il server verifica l'HMAC in constant-time: se valido, registra la sessione in `SessionRegistry` ed emette `HELLO_ACK` (con `epoch`, `subscribe_symbols`, `heartbeat_ms`, `failsafe`, `resume_cursor`, `clock_sync_t0`); altrimenti chiude la connessione e logga l'evento di sicurezza.

---

## 4. Catalogo Messaggi (`MsgType 1..30`)

| Codice | Nome (`MsgType`) | Direzione | Semantica & Campi Principali |
| :---: | :--- | :---: | :--- |
| `1` | `AuthChallenge` | `C++ → EA` | `nonce_16b`, `proto_max` |
| `2` | `Hello` | `EA → C++` | `login`, `server`, `currency`, `leverage`, `trade_mode`, `margin_mode`, `channel`, `hmac`, `proto_max`, `features`, `terminal_build`, `ea_version`, `symbol_suffix`, `dom_supported` |
| `3` | `HelloAck` | `C++ → EA` | `accepted`, `reason`, `epoch (u64)`, `subscribe_symbols[]`, `heartbeat_ms`, `failsafe { ping_timeout_ms, action }`, `resume_cursor`, `clock_sync_t0` |
| `4` / `5` | `Ping` / `Pong` | Bidirezionale | NTP 4-timestamp (`t_pc_send`, `t_srv`, `t_pc_recv`), `terminal_connected`, `trade_allowed { terminal, mql, account, expert }`, `ping_last_us` |
| `6` | `Tick` | `EA → C++` | `sym_id`, `symbol`, `time_msc`, `bid`, `ask`, `last`, `vol`, `flags`, `stream_seq` |
| `7` | `BarClose` | `EA → C++` | `sym_id`, `symbol`, `tf`, `open_ts_ms`, `o`, `h`, `l`, `c`, `tick_vol`, `spread_pts`, `stream_seq` |
| `8` | `AccountSnapshot` | `EA → C++` | `balance`, `equity`, `margin`, `free_margin`, `margin_level`, `srv_time_msc`, `stream_seq` |
| `9` | `TradeEvent` | `EA → C++` | `event`, `position_id`, `deal_entry`, `deal_reason`, `order_ticket`, `deal_ticket`, `request_id`, `time_msc`, `symbol`, `magic`, `comment`, `price`, `vol`, `profit`, `commission`, `swap`, `fee`, `retcode` |
| `10` | `SubscribeSymbols` | `C++ → EA` | Richiesta iscrizione simboli -> `CmdReply` con mappa `symbol -> sym_id` |
| `11` | `Resync` | `C++ → EA` | `from_tick_time_msc`, `from_deal_ticket` (recupero gap via `CopyTicksRange` / `HistoryDeals`) |
| `12` | `GetSymbolSpecs` | `C++ → EA` | `digits`, `point`, `tick_size`, `tick_value`, `contract_size`, `volume_min/max/step/limit`, `stops_level`, `freeze_level`, `filling_mode`, `trade_mode`, `swap_*`, `currency_*` |
| `13..15` | `CheckOrder` / `CalcMargin` / `CalcProfit` | `C++ → EA` | Wrapper data-only per `OrderCheck`, `OrderCalcMargin`, `OrderCalcProfit` |
| `16..20` | `GetHistoryBars` / `GetOpenPositions` / `GetPendingOrders` / `GetDealsHistory` / `GetCmdStatus` | `C++ → EA` | Storico candele paginato, posizioni, pendenti, deal e stato puntuale `client_order_id` su ring dedup EA |
| `21..24` | `PlaceOrder` / `ModifyPosition` / `ClosePosition` / `CancelOrder` | `C++ → EA` | Comandi operativi isolati su `magic32 0x40000000`, `epoch`, `sl` obbligatorio, `comment = CT<base36(coid)>`, `ttl_ms` |
| `25` | `CmdAck` | `EA → C++` | Fase 1 ricezione (`req_id`, `client_order_id`, `recv_time_msc`) emesso **prima** di `OrderSendAsync` |
| `26` | `CmdReply` | `EA → C++` | Fase 2 esito (`req_id`, `ok`, `dedup_hit`, `retcode`, `order_ticket`, `deal_ticket`, `position_id`, `request_id`, `err_msg`, `data{}`) |
| `27..30` | `SentimentQuery` / `InferRequest` / `JobSubmit` / `JobResult` | Bidirezionale (`Channel::Worker`) | Traffico `AI-Link` su LAN privata (`AiLinkClient`); divieto strutturale di tradurre messaggi `WORKER` in `PlaceOrder`/`ModifyPosition`/`ClosePosition`/`CancelOrder` (`ForbiddenOrderRejected`) |

---

## 5. Payload Compatti Binary v2 Little-Endian (M6)

* Quando `flags & kFlagBinary` è attivo, i payload viaggiano senza overhead JSON né allocazioni dinamiche di parsing:
  * **`TickV2`**: **`50 byte`** fissi (`sym_id u16`, `time_msc i64`, `bid/ask/last/vol f64`, `flags u32`, `stream_seq u32`) -> frame completo **`66 byte`** (`build_binary_tick_frame`).
  * **`PlaceOrderV2`**: **`80 byte` di header fisso + stringhe length-prefixed (`symbol`, `comment`)** con controllo rigoroso dei limiti e finitezza (`std::isfinite`) su prezzi/volumi/SL/TP (`encode_place_order_v2` / `decode_place_order_v2`).
* Validato con **golden vector esadecimali** condivisi, test unitari C++20/Catch2, fuzzing del parser `FrameStreamParser` (`5.000` iterazioni) e benchmark Release sostenuto da `1,70 milioni fps` (`p50 = 0.40 us`, `p99 = 1.20 us`).

---

## 6. `ClockSync` NTP 4-Timestamp & Istogramma RTT

* Stima continua `offset_ms = server_time - pc_steady_ms` tramite pacchetti `PING`/`PONG`:
  * Formula NTP semplificata sui 4 timestamp (`t_pc_send`, `t_srv`, `t_pc_recv`) con finestra mobile per **RTT `p50` e `p99` in microsecondi**.
  * Istogramma a **8 bucket configurati** (`ClockSync::kRttHistogramBuckets`) pubblicato verso `LatencyHistogramWidget`.
* **Regola di isolamento RTT**: in presenza di entrambi i canali, `SessionRegistry::on_ping_pong()` campiona `ClockSync` **prioritariamente dal canale `Channel::Exec`** per evitare che trasferimenti di `GET_HISTORY_BARS` su `Channel::Data` inquinino la latenza esecutiva misurata.

---

## 7. Questioni Aperte e Decisioni Rinviate

* L'abilitazione automatica di `kFlagBinary` sullo stream live di `BridgeGatewayEA.mq5` è pianificata come passo incrementale opzionale una volta completato il primo ciclo di collaudo live su Demo con traffico `TICK` misto; lato C++ codec v2 e `FrameStreamParser` sono già attivi e verificati.
