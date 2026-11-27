---
document_id: ALG-03
tipo: ALG
titolo: Execution Engine Idempotente, Reconciler e Replicatore Multi-Conto
descrizione: Ciclo di vita ordini 2-fasi CMD_ACK/CMD_REPLY, namespace magic32 0x40000000, divieto retry cieco su 10012, Reconciler 5s FNV-1a, Kill Switch HARD e MultiAccountReplicator
versione: "2.2"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Core Execution
ultimo_aggiornamento: 2026-11-24
supersedes: null
dipendenze:
  - ARC-01
  - INT-01
  - INT-02
  - ALG-02
  - ALG-05
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - src/execution/order_types.hpp
  - src/execution/order_manager.hpp
  - src/execution/order_manager.cpp
  - src/execution/reconciler.hpp
  - src/execution/reconciler.cpp
  - src/execution/multi_account_replicator.hpp
  - src/execution/multi_account_replicator.cpp
---

# Execution Engine, Reconciler e Replicatore Multi-Conto (`ALG-03`)

## 1. Scopo e Confini di Responsabilità

Questo modulo trasforma gli intenti approvati da `RiskManager` in ordini idempotenti verso MT5 (`OrderManager`), mantiene allineato lo stato reale lato broker contro drift o cadute di rete (`Reconciler`) e replica opzionalmente l'operatività tra conto Master e conti Follower (`MultiAccountReplicator`).

> [!IMPORTANT]
> **Vincoli Tassativi di Esecuzione e Sicurezza**:
> 1. **Divieto Assoluto di Retry Cieco**: su timeout dopo `CMD_ACK` oppure su retcode `TRADE_RETCODE_TIMEOUT (10012)`, l'ordine DEVE transitare in `OrderState::Unknown` ed essere risolto via `GET_CMD_STATUS(coid)` e `Reconciler`; è vietato rigenerare un secondo invio alla cieca.
> 2. **Isolamento Esclusivo `0x40000000`**: `modify_position`, `close_position`, `cancel_order`, `trigger_kill_switch_hard` e `MultiAccountReplicator` DEVONO rifiutare qualunque oggetto il cui `magic` non soddisfi `is_managed_magic(magic)`.
> 3. **Prevenzione Deadlock Asio**: `OrderManager` DEVE sempre rilasciare `mutex_` prima di invocare `Mt5TcpServer::send_command()`, poiché callback sincrone di errore socket possono rientrare sul chiamante.

---

## 2. Schema `magic32`, Macchina a Stati e Semantica Retry

### 2.1 Encoding `magic32` e Commento Secondario

```text
Bit:  31   30   29........20   19...................0
     [ 0 | 1  | strategy_id |      coid_low_20      ]
```

* Formula canonica: `magic32 = 0x40000000u | ((strategy_id & 0x3FFu) << 20) | (coid & 0xFFFFFu)`.
* Il bit 30 attivo garantisce separazione netta (`>= 1.073.741.824`) rispetto ad altri EA o posizioni manuali sul conto.
* Il commento secondario `format_coid_comment(coid)` genera `"CT" + base36(coid)` (`<= 14` caratteri), mai usato come chiave primaria per tollerare alterazioni lato broker (`[sl ...]`, `[tp ...]`, chiusure parziali).

### 2.2 Macchina a Stati `OrderState` e Classificazione Retcode

* **Stati**: `Created -> Validated -> Sent -> CmdAcked -> Mt5Acked -> (Open | Partial) -> (Filled | Canceled | Rejected | Expired | Unknown)`.
* Tollerante a consegna fuori ordine: un `TradeEvent` (`OnTradeTransaction`) arrivato prima di `CmdReply` promuove correttamente lo stato senza regressioni.
* **`classify_mt5_retcode(retcode)`**:
  * `Success`: `10008 (PLACED)`, `10009 (DONE)`, `10010 (DONE_PARTIAL)`.
  * `UncertainTimeout`: `10012 (TRADE_RETCODE_TIMEOUT)` -> passaggio immediato a `Unknown` + query `GET_CMD_STATUS`.
  * `TransientRetryable` (solo previa certezza di mancata esecuzione ed entro `ttl_ms`): `10004 (REQUOTE)`, `10020 (PRICE_CHANGED)`, `10021 (PRICE_OFF)`, `10024 (TOO_MANY_REQUESTS)`, `10031 (CONNECTION)`.
  * `FatalNoRetry`: tutti gli altri (es. `MARKET_CLOSED`, `NO_MONEY`, `INVALID_STOPS`, `INVALID_VOLUME`, `TRADE_DISABLED`).
* **Contabilità Netta Reale**: `compute_position_net_pnl(position_id, deals)` somma `profit + commission + swap + fee` su tutti i deal `IN`/`OUT`/`INOUT`/`OUT_BY`.

---

## 3. Riconciliazione Multi-Trigger (`Reconciler`) e Kill Switch HARD

### 3.1 `Reconciler` (5s Periodico, On-Connect & `UNKNOWN`)

1. **Trigger**: alla connessione/autenticazione del canale `EXEC`, su richiesta esplicita per ordini in `Unknown`, e ogni **`5 s`** tramite scansione periodica su `Channel::Exec`.
2. **Rilevamento Drift FNV-1a**: calcola hash **FNV-1a 64-bit** filtrato sulle posizioni/pendenti con `is_managed_magic(magic)`; se l'hash cambia rispetto allo snapshot precedente, emette evento di drift e aggiorna le cache `cached_pendings`, `all_cached_positions`, `all_cached_pendings`.
3. **Risoluzione `Unknown`**: applica prima match diretto (`coid` via `GET_CMD_STATUS`, `order_ticket`, `position_id`), quindi fallback **match fuzzy** su `(magic32, symbol, side, volume, time_msc)`.

### 3.2 `KillSwitch HARD`, Pausa Globale e Controlli Manuali

* **`trigger_kill_switch_hard(reason)`**: imposta stato **latched** sincrono su `journal.db` (`engine_state.kill_switch_latched`), blocca `RiskManager` (`R00_KILL_SWITCH`), chiude tutte le posizioni gestite (`0x40000000`) e cancella i pendenti gestiti. Persistente attraverso riavvii del processo fino a chiamata esplicita `reset_kill_switch()`.
* **Controllo Pausa & Manual Trading**: `set_global_paused(bool)` sospende nuovi ingressi senza chiudere l'esposizione aperta; `set_account_manual_trading(key, bool)` gestisce l'abilitazione per singolo login.
* **Pre-Check Asincrono**: `request_order_precheck()` interroga `CHECK_ORDER`, `CALC_MARGIN` e `CALC_PROFIT` su `EXEC` restituendo `BrokerPrecheckData` esatti prima dell'invio da Ticket GUI.

---

## 4. `MultiAccountReplicator` (M6)

* Propaga gli ordini di un conto **Master** verso `N` `FollowerRoute` configurate:
  * **Mapping simboli (`symbol_map`)**: traduce eventuali suffissi broker diversi (es. `EURUSD` -> `EURUSD.m`).
  * **Equity Scaling (`risk_scale`)**: riproporziona il volume in funzione del rapporto equity `(follower / master) * risk_scale`, normalizzato con `SymbolSpec::normalize_volume()`.
  * **Gate Risk Indipendente**: ogni ordine follower transita sempre attraverso `RiskManager` e il proprio namespace `0x40000000`.
  * **Unwind Selettivo (`replicate_close`)**: supporta chiusura **`Proportional`** (stessa frazione del master) oppure **`FullClose`** integrale sulla `strategy_id`.

---

## 5. Contratto di Interfaccia verso UI

Rinvio al contratto condiviso [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md):

| Asse `CTR-01` | ID Pertinenti | Descrizione Sintetica |
| :--- | :--- | :--- |
| Comandi (`CMD`) | `CTR-01-CMD-01..04`, `CTR-01-CMD-08..11` | `Kill Switch`, `Reset KS`, `Pausa`, `Toggle Account`, `Pre-Check`, `Submit/Modify/Close/Cancel`, `Reconcile` |
| Output (`OUT`) / Stati (`STA`) / Errori (`ERR`) | `CTR-01-OUT-04`, `CTR-01-OUT-08`, `CTR-01-STA-04..06`, `CTR-01-ERR-03..05` | `BlotterModel`, conteggio `Ordini / Drift M3`, rifiuto `0x40000000` e alert `UNKNOWN`/`10012` |

---

## 6. Criteri di Verifica (`VER`)

* Suite unitaria e fault-injection Dual-EA TCP locale `test_m3_execution_risk.cpp` (`DropFirstAckAndReply`, `DropReplyAfterAck`, `10012`, `OutOfOrderDealBeforeReply`, `Reconciler` drift/fuzzy, `KillSwitch HARD` latched + isolamento), `test_m4_ui_core.cpp` (pausa/isolamento) e `test_m6_hardening_ops.cpp` (`TC5`: `MultiAccountReplicator`). Rif. [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md).

---

## 7. Questioni Aperte e Decisioni Rinviate

* Espansione UI dedicata alla gestione visuale delle rotte `MultiAccountReplicator` (modulo già attivo e testato in `libcore`, configurabile da codice/config in attesa di eventuale tab GUI dedicato).
