---
document_id: ALG-01
tipo: ALG
titolo: Market Data Store, BarBuilder, Backfill Stitching e Indicatori C++
descrizione: Pipeline dati di mercato multi-simbolo e multi-timeframe su tempo server broker, backfill sequenziale con stitching lossless e indicatori incrementali Qt-free
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Core Market Data
ultimo_aggiornamento: 2026-11-25
supersedes: null
dipendenze:
  - ARC-01
  - INT-01
  - INT-02
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - src/market/market_types.hpp
  - src/market/symbol_spec_cache.hpp
  - src/market/symbol_spec_cache.cpp
  - src/market/bar_builder.hpp
  - src/market/bar_builder.cpp
  - src/market/market_data_store.hpp
  - src/market/market_data_store.cpp
  - src/market/indicators.hpp
  - src/bridge/runtime_m2_wiring.hpp
  - src/bridge/runtime_m2_wiring.cpp
---

# Market Data Store, BarBuilder e Indicatori C++ (`ALG-01`)

## 1. Scopo e Confini di Responsabilità

Questo modulo gestisce acquisizione, normalizzazione, storicizzazione in memoria, ricostruzione OHLCV e calcolo degli indicatori tecnici a partire dal flusso tick e dalle barre storiche MT5. È il fornitore unico di serie storiche e specifiche contrattuali per `RiskManager`, `StrategyHost`, `ReplayAdapter` e `UiSnapshot`.

> [!IMPORTANT]
> **Vincolo Tassativo (Headless & Tempo Server)**:
> 1. `src/market/` e `runtime_m2_wiring` DEVONO compilare ed eseguire senza alcuna dipendenza da Qt o dalla GPU.
> 2. Ogni candela OHLCV DEVE essere allineata esclusivamente a `time_msc` del server broker (mai all'orologio locale Windows).
> 3. `Timeframe` DEVE avere tipo sottostante `std::uint32_t` per evitare troncamenti a 16-bit su `D1 = 86400`.

---

## 2. Modello Dati Canonico

### 2.1 Timeframe Supportati (`market::Timeframe : std::uint32_t`)

| Enumerato | Secondi | Modalità Bucketing |
| :--- | :---: | :--- |
| `S10` | `10` | Temporale server-aligned (`10s`) |
| `M1` / `M3` / `M5` / `M15` / `M30` | `60..1800` | Temporale server-aligned (`align_bar_open_msc`) |
| `H1` / `H4` / `D1` | `3600..86400` | Temporale server-aligned |
| Custom (`TickCount`, `RangePts`) | — | Aggregazione tick fissi o ampiezza prezzo in punti |

### 2.2 Specifiche Contrattuali (`SymbolSpec` & `SymbolSpecCache`)

* `SymbolSpec` contiene: `digits`, `point`, `tick_size`, `tick_value`, `contract_size`, `volume_min/max/step/limit`, `stops_level`, `freeze_level`, `filling_mode`, `trade_mode`, `currency_base/profit/margin`, `swap_long`, `swap_short`, `updated_at_msc`.
* Espone i metodi puri e deterministici `normalize_volume(raw)` (floor allo `step`, clamp `[min, max]`, pulizia residui IEEE-754 a `1e-8`) e `spread_points(bid, ask)`.
* `SymbolSpecCache` mantiene una `std::map` thread-safe per coppia `(AccountKey, symbol)` alimentata all'autenticazione `DATA` tramite `GET_SYMBOL_SPECS` e persistita asincronamente su `telemetry.db`.

---

## 3. Pipeline `BarBuilder`, Backfill Sequenziale e Stitching

### 3.1 Bucketing e Deduplica Tick

* `BarBuilder` mantiene per ogni `(symbol, tf)` l'indice dell'ultimo tick elaborato: scarta duplicati esatti `(time_msc, bid, ask, vol)` o regressioni temporali spurie e costruisce candele `Bar { open_ts_ms, o, h, l, c, tick_vol, spread_pts, closed }`.
* Quando un tick supera la chiusura della candela corrente, emette l'evento `on_bar_closed` verso `StrategyHost`.

### 3.2 Backfill Sequenziale e Stitching Lossless (`SequentialBackfillJob`)

```text
Auth DATA -> GET_SYMBOL_SPECS -> SequentialBackfillJob (1 simbolo alla volta, timeout 10s/15s)
  │
  ├── begin_backfill(account, sym, M1): bufferizza i tick live in ingresso in coda temporanea
  ├── GET_HISTORY_BARS(page <= 1000 barre): riceve chunk storici via Channel::Data
  └── complete_backfill(history_bars):
        ├─ Unisce history + tick bufferizzati ordinati per time_msc server
        ├─ Ricostruisce l'ultima candela storica incompleta con i tick live (zero buchi/duplicati)
        └─ Sblocca sempre il BarBuilder anche su timeout o errore TCP (complete_backfill({}))
```

* Il backfill sequenziale serializza 1 simbolo/timeframe alla volta all'avvio su `Channel::Data`, evitando congestioni TCP/MT5: scarica prima `M1` (`250` barre) per i simboli in whitelist e accoda in automatico gli stream `(symbol, timeframe)` richiesti dai bot registrati tramite `StrategyHost::list_required_streams()` (`300` barre per warm-up indicatori). Richieste su timeframe superiori (`M5..D1`, `S10`) sono servite anche on-demand via `request_history_bars_async()` con timeout `15 s`.
* Al termine di ogni `complete_backfill()`, `runtime_m2_wiring` notifica `StrategyHost::on_backfill_completed()` per il warm-up deterministico degli indicatori senza emissione di ordini.

---

## 4. Indicatori Tecnici C++20 Puri (`indicators.hpp`)

* Tutti gli indicatori operano su `std::vector<market::Bar>` / serie prezzi in virgola mobile `/fp:precise`, identici tra esecuzione Live, Replay `L0–L2` e overlay GUI:
  * **Trend / Medie**: `SMA(N)`, `EMA(N)` con inizializzazione canonica su SMA.
  * **Volatilità**: `Bollinger Bands(N, k_stddev)`, `ATR(N)` con smoothing **Wilder**.
  * **Momentum / Forza Trend**: `RSI(N)` con medie Wilder, `ADX(N)` (`+DI`, `-DI`, `ADX`), **`StochasticIndicator(K, D, Slowing)`** (`MODE_SMA`, `STO_LOWHIGH` conforme a `iStochastic` MT5 con fallback `50.0` su range piatto).
  * **Volumetria Intraday**: `VWAP` ancorato su sessione / serie visibile.

---

## 5. Concorrenza, Determinismo e Prestazioni

* **Accesso Thread-Safe**: `MarketDataStore` e `SymbolSpecCache` proteggono le strutture interne con `std::mutex` dedicati ed espongono copie snapshot ordinate (`std::map`, zero iterazioni non deterministiche).
* **Throughput Sostenuto**: progettato e verificato con soak test a `20.000` tick senza degrado di memoria né blocco del Core (`648k+` tick/s in replay CPU).

---

## 6. Contratto di Interfaccia verso UI

Questo modulo comunica con l'interfaccia grafica esclusivamente tramite il contratto unificato [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md):

| Asse `CTR-01` | ID Pertinenti | Descrizione Sintetica |
| :--- | :--- | :--- |
| Comandi (`CMD`) | `CTR-01-CMD-06` (`SYNC` / on-demand TF), `CTR-01-CMD-07` (`S10..D1`) | Richiesta backfill asincrono `request_history_bars_async` sul cambio simbolo/TF |
| Output (`OUT`) | `CTR-01-OUT-02` (`MarketWatch`), `CTR-01-OUT-03` (`OHLCV + Bid/Ask + Indicatori`), `CTR-01-OUT-08` (`Specs Cache / Ticks / Barre`) | Dati read-only esposti a `25 Hz` o su lettura diretta serie per chart OpenGL |

---

## 7. Criteri di Verifica (`VER`)

* Test unitari headless `test_m2_market_storage.cpp` e `test_m4_ui_core.cpp`: allineamento `time_msc`, deduplica tick, stitching backfill con tick sovrapposti, sblocco su backfill vuoto, correttezza numerica `SMA`/`EMA`/`BB`/`RSI`/`ATR`/`ADX`/`VWAP`, richiesta backfill on-demand `H1` e backfill sequenziale (vedere [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md)).

---

## 8. Questioni Aperte e Decisioni Rinviate

* Estensione di `MarketDataStore` con cache persistente delle barre M1 storiche su file binario locale indicizzato per accelerare campagne walk-forward multi-anno.
