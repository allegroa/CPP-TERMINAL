---
document_id: MAN-02
tipo: MAN
titolo: Valore Aggiunto rispetto a MetaTrader 5 e Capacità Evolutive Sbloccate
descrizione: Analisi comparativa approfondita tra MetaTrader 5 nativo e CPP-TERMINAL M0-M6 e catalogo tecnico delle estensioni strategiche, ML, multi-broker e di esecuzione realizzabili
versione: "1.0"
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: N/A
owner: Architettura Software
ultimo_aggiornamento: 2026-11-24
supersedes: null
dipendenze:
  - ARC-01
  - ALG-02
  - ALG-03
  - ALG-04
  - ALG-05
  - VER-01
relazioni_core_ui: []
src_reference:
  - src/bridge/broker_adapter.hpp
  - src/bridge/replay_adapter.hpp
  - src/risk/risk_manager.hpp
  - src/execution/order_manager.hpp
  - src/execution/multi_account_replicator.hpp
  - src/ops/alert_service.hpp
  - src/ops/standby_lease.hpp
---

# Valore Aggiunto rispetto a MetaTrader 5 e Capacità Evolutive (`MAN-02`)

## 1. Premessa Strategica: Perché Disaccoppiare il Motore da MetaTrader 5

MetaTrader 5 nasce come piattaforma terminale *single-account* e *single-chart* chiusa attorno alla VM MQL5: eccellente per l'esecuzione verso il broker retail, ma strutturalmente rigida quando si vogliono gestire più conti in parallelo, garantire idempotenza transazionale sugli ordini, imporre regole di rischio trasversali non aggirabili, o riutilizzare identico codice strategico tra ricerca storica e produzione.

Con il completamento di **M0–M6**, **MT5 viene ridotto al ruolo di puro gateway di connettività passivo** (`BridgeGatewayEA.mq5`), privo di DLL esterne e privo di intelligenza propria, mentre tutto il controllo decisionale, analitico e operativo risiede in **`CPP-TERMINAL` (C++20 nativo)**.

---

## 2. Valore Aggiunto Concreto Oggi (Sistema M0–M6 Verificato)

| Dimensione | MetaTrader 5 Nativo | `CPP-TERMINAL` (M0–M6 Implementato) | Impatto Operativo Reale |
| :--- | :--- | :--- | :--- |
| **Multi-Login & Multi-Conto** | 1 processo MT5 = 1 solo login attivo; nessuna vista o gestione aggregata nativa tra più conti o broker. | Console unica su **N istanze MT5** (Demo + Live) tramite `SessionRegistry`, replica **Master -> Follower** (`MultiAccountReplicator` con `symbol_map`, scaling proporzionale su equity, unwind `Proportional`/`FullClose`) e avvio/watchdog tramite `Mt5Supervisor`. | Controllo centralizzato dell'esposizione reale complessiva e copia istantanea tra conti con lotti/suffissi differenti senza servizi cloud esterni né canoni mensili. |
| **Idempotenza & Sicurezza Ordini** | Su disconnessioni o `TRADE_RETCODE_TIMEOUT (10012)` l'EA rischia doppi invii; il `comment` testuale viene alterato dal broker su SL/TP/parziali; riavvii MT5 perdono stato locale se non salvato ad hoc. | Protocollo **2-fasi (`CMD_ACK` prima di `OrderSendAsync`)** + **ring dedup binario 256 slot su file** lato EA (zero `GlobalVariable` a 53 bit) + **divieto assoluto di retry cieco su `10012`** -> risoluzione automatica via `GET_CMD_STATUS` e `Reconciler` 5s **FNV-1a** (match diretto + fuzzy). | Eliminazione strutturale delle posizioni duplicate silenziose in caso di freeze rete o crash del terminale broker durante l'invio ordine. |
| **Governance del Rischio & Isolamento** | Ogni EA gestisce (se li ha) i propri controlli sparsi; un bug in uno script può aprire senza SL, eccedere il margine globale o interferire con ordini di altri bot sullo stesso conto. | Gate centralizzato **`RiskManager` (19 controlli bloccanti `R00..R19`)** prima di toccare il broker (`R13` SL obbligatorio, `R06/R11` margine, `R08` DD giornaliero ancorato all'orario server, `R09` circuit breaker SL consecutivi, `R10` rate limit, `R16` esposizione per valuta, `R17` blackout rollover, **`R19_NEWS_BLACKOUT`**), **`R02` Live Lock** default, **`KillSwitch HARD` latched su DB** e namespace **`magic32` (`0x40000000`)**. | Nessuna strategia o operatore può inviare un ordine privo di SL o fuori parametri; coesistenza pacifica sullo stesso conto MT5 con altri EA storici (impossibile chiudere o alterare ordini non marchiati `0x40000000`). |
| **Parità Strategia & Replay Deterministico** | Strategy Tester MT5 gira in ambiente isolato (dove le API `Socket*` sono bloccate) con frequenti discrepanze di spread/latenza/vincoli rispetto al Live; modificare parametri richiede riavvio dell'EA sul grafico. | **Stesso identico codice C++20 (`IStrategy`)** eseguito sia su `LiveBrokerAdapter` sia su **`ReplayAdapter` (`L0` Bid/Ask, `L1` Latenza+Slippage+Commissioni, `L2` Vincoli completi Broker+Risk)** bit-identico tra Debug e Release (hash `FNV-1a` verificato), **hot-reload JSON a caldo** e **Report HTML5+SVG** con `Sharpe`, `Sortino`, `SQN`, `MFE/MAE`. | Zero discrepanze logiche tra backtest e live (*what you test is what runs*); taratura rapida di parametri direttamente a caldo con feedback quantitativo immediato. |
| **Prestazioni, Threading & UI** | Interfaccia MT5 e thread MQL5 condividono il medesimo processo; chiamate `CopyRates`, disegni complessi o logging pesante rallentano i tick su grafico. | **Core C++20 Qt-free** con separazione fisica **Data Plane (`DATA`)** vs **Execution Plane (`EXEC`)** (`TCP_NODELAY`, `SO_EXCLUSIVEADDRUSE`), codec **Binary v2 LE** (`1,70M fps`, `p50=0.40 us`, `p99=1.20 us`), **`Replay L2` a `~649k tick/s`**, UI OpenGL disaccoppiata a `25 Hz` tramite **`TripleBuffer` lock-free** e `LogModel` virtualizzato a `20k` righe. | Interfaccia HUD reattiva e drag-and-drop ordini su grafico GPU (`Entry/SL/TP` + `Auto-Sizing %`) senza introdurre un solo microsecondo di blocco sul loop esecutivo. |
| **Persistenza, Audit & Continuità Ops** | Log MT5 limitati e testuali, storico deals accessibile solo finché il broker mantiene la finestra conto, nessun meccanismo di failover o dump automatico nativo personalizzato. | **Dual-DB SQLite WAL** (`journal.db synchronous=FULL` + `telemetry.db synchronous=NORMAL` async), audit **`execution_YYYY-MM-DD.jsonl`**, **Online Backup API a caldo**, **`AlertService` WinHTTP** con outbox persistente/retry, **`StandbyLease` con fencing `epoch`**, **`crash_handler` `.dmp`**. | Audit forense completo per ogni transizione ordine (`t_signal -> t_risk_ok -> t_tcp_send -> t_cmd_ack -> t_mt5_ack -> t_fill`), backup consistente senza arresto e protezione anti split-brain. |

---

## 3. Cosa Può Fare di Più Questa Base Architetturale (Estensioni Sbloccate)

Avendo già astratto broker (`IBrokerAdapter`), clock (`IClock`), dati (`MarketDataStore`), rischio (`RiskManager`), execution (`OrderManager`), replicazione (`MultiAccountReplicator`) e UI (`TripleBuffer`), il sistema permette sviluppi impossibili o estremamente fragili all'interno di MT5:

### 3.1 Strategie Multi-Asset, Cross-Symbol e Cross-Account
* Un EA MQL5 opera in modo naturale su un singolo grafico/simbolo e ha visibilità scomoda su flussi eterogenei di altri broker.
* In `CPP-TERMINAL`, una strategia `IStrategy` può leggere simultaneamente tick sincronizzati a `time_msc` da **`N` simboli e `M` broker/login diversi** dentro `MarketDataStore`:
  * Spread trading / cointegrazione / pairs trading (es. `EURUSD` vs `GBPUSD`, `USTEC` vs `DE40`).
  * Filtri di regime macro o cross-market (es. correlazione dollar index / rendimenti / asset rifugio).
  * Arbitraggio di prezzo o latenza tra feed di broker diversi.

### 3.2 Connettori Multi-Broker Nativi (Oltre MetaTrader 5)
* Poiché le strategie, il `RiskManager` e la GUI dialogano esclusivamente tramite **`IBrokerAdapter`** (`LiveBrokerAdapter` ne è una implementazione), è possibile affiancare o sostituire MT5 scrivendo nuovi adapter C++20 per:
  * **FIX 4.4 / SBE** verso Liquidity Provider o broker istituzionali.
  * **cTrader Open API**, **Interactive Brokers (TWS API)** o API REST/WebSocket di **Exchange Crypto** (Binance, Bybit, Kraken) e **Futures** (Rithmic, CQG).
* Il vantaggio chiave è **riutilizzare al 100% senza riscritture**: strategia, gestione rischio `R00..R19`, Blotter, Chart OpenGL, DB audit e AlertService.

### 3.3 Ottimizzazione Quantitativa & Validazione Anti-Overfitting Multi-Core
* Lo Strategy Tester MT5 fatica su sweep parametrici complessi e su logiche personalizzate (Plateau / Walk-Forward / Monte Carlo).
* Con **`ReplayAdapter L2` già misurato a `648.933 tick/s` su singolo core**, parallelizzando istanze indipendenti di `ReplayAdapter` sui core della CPU (es. 16–32 thread) il sistema può eseguire:
  * **Ottimizzazione Walk-Forward ancorata / rolling** automatica (In-Sample -> Out-of-Sample).
  * **Ricerca di Plateau di stabilità** (evitando picchi isolati e scegliendo zone parametriche robuste già adottate nelle linee guida di progetto `Bot26`).
  * **Simulazione Monte Carlo** su permutazione dei trade e iniezione stocastica di slippage/spread/disconnessioni.

### 3.4 Integrazione Nativa Machine Learning / ONNX Runtime C++
* Rispetto all'uso limitato in MQL5 o a ponti Python lenti/asincroni, `libcore` C++20 può integrare direttamente **`ONNX Runtime` C++ / `LightGBM` C-API** con inferenza in poche decine di microsecondi sullo stesso thread della strategia.
* Nel pieno rispetto delle lezioni operative del progetto (`Bot26`):
  * Calcolo in C++ di **feature complesse multi-timeframe** già supportate dall'architettura (`BarBuilder` + `indicators.hpp`): pendenza/derivata delle Bande di Bollinger negli ultimi N minuti, ATR contestualizzato, distanza percentuale da EMA lungo periodo (es. EMA 200), derivata incrociata del MACD e statistiche di microstruttura/spread tick.
  * **Gate quantitativo anti-rumore**: promozione di un filtro ML/ONNX solo se `ROC AUC` out-of-sample risulta rigorosamente superiore a `0.50` e batte il baseline algoritmico puro su `ReplayAdapter L2` (`SQN`, `Sharpe`, `MaxDD`); in caso contrario fallback automatico sul modello parametrico puro.

### 3.5 Portfolio Risk Management & Algoritmi di Esecuzione (Algo Execution)
* **Portfolio Risk**: allocazione dinamica tra strategie attive (Volatility Targeting, Fractional Kelly, blocco su correlazione di portafoglio o limite drawdown cumulato cross-account).
* **Execution Algoritmica lato Core**: scomposizione automatica di ordini grandi in **`TWAP`**, **`VWAP`**, **`Iceberg`** o logica **OCO / Bracket dinamico** gestiti deterministicamente da `OrderManager` senza esporre intenzioni premature nel book del broker.

### 3.6 Esercizio VPS Headless 24/7 con Failover Attivo-Passivo
* Poiché `app_headless.exe` compila e gira **senza Qt e senza finestra grafica**, è pronto per girare in background su VPS Windows dedicate con footprint minimo di RAM/CPU:
  * **`Mt5Supervisor`** mantiene vive e autenticate via DPAPI le istanze `terminal64.exe /portable`.
  * **`StandbyLease`** coordina una seconda istanza di backup tramite `epoch` monotono su SQLite condiviso evitando ordini duplicati (split-brain) al subentro.
  * **`AlertService`** invia notifiche critiche su Telegram/Webhook HTTPS via WinHTTP in caso di scostamenti `Reconciler`, `KillSwitch` o perdita connettività.

---

## 4. Matrice Priorità Consigliata per Evoluzione Progetto `Bot26`

| Priorità | Iniziativa | Sforzo Stimato | Ritorno Atteso |
| :---: | :--- | :---: | :--- |
| **P1** | **Sessione qualifica Demo E2E + migrazione prima strategia reale `Bot26` in `IStrategy`** | Basso | Verifica operativa live completa su `BridgeGatewayEA` e abbandono del codice strategico duplicato MQL5 |
| **P2** | **Modulo `Walk-Forward + Plateau + Monte Carlo` multi-thread sopra `ReplayAdapter L2`** | Medio | Sostituzione definitiva dello Strategy Tester MT5 con ottimizzazione scientifica bit-identica 10x–50x più veloce |
| **P3** | **Adapter ONNX Runtime C++ + feature evolute (EMA200/slope/ATR)** | Medio | Filtro adattivo a bassa latenza validabile direttamente contro `L2` senza riscrivere pipeline |
| **P4** | **Secondo connettore `IBrokerAdapter` (cTrader / IBKR / Crypto)** | Medio-Alto | Diversificazione multi-broker mantenendo invariati GUI HUD, Risk `R00..R19` e contabilità Dual-DB |
