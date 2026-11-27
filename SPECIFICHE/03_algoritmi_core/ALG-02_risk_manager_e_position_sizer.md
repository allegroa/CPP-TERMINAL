---
document_id: ALG-02
tipo: ALG
titolo: Risk Manager Pre-Trade (R00-R19), News Blackout e Position Sizer
descrizione: Motore deterministico di valutazione rischio con 19 regole bloccanti (R00-R19), policy Netting/Hedging, calendario economico News R19 e normalizzazione lotti
versione: "2.2"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Core Risk Management
ultimo_aggiornamento: 2026-11-24
supersedes: null
dipendenze:
  - ARC-01
  - ALG-01
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - src/risk/risk_manager.hpp
  - src/risk/risk_manager.cpp
  - src/risk/news_calendar.hpp
  - src/risk/news_calendar.cpp
  - src/risk/position_sizer.hpp
---

# Risk Manager Pre-Trade e Position Sizer (`ALG-02`)

## 1. Scopo e Confini di Responsabilità

`RiskManager` costituisce l'unico gate autoritativo pre-trade di `CPP-TERMINAL`: sia ordini generati da strategie automatiche (`IStrategy`), sia ordini manuali da GUI/Blotter, sia repliche multi-conto devono superare tutte le regole in sequenza deterministica **prima** che venga allocato un `client_order_id` o spedito un frame al broker.

> [!IMPORTANT]
> **Vincoli Tassativi di Sicurezza Risk**:
> 1. **Stop Loss Obbligatorio (`R13`)**: ogni `PLACE_ORDER` con `sl <= 0` o non finito DEVE essere bloccato prima della trasmissione.
> 2. **Live Lock Default (`R02`)**: conti `TradeMode::Live` sono in sola lettura finché `config.security.allow_live_trading` è `false`. Lo sblocco/blocco può essere commutato a runtime sia da file `config/app.json` sia direttamente tramite il pulsante Top Bar GUI (`○ SOLA LETTURA` / `● LIVE ATTIVO`) con popup di conferma utente, propagato atomicamente al `RiskManager` via `update_config()` e sincronizzato su disco.
> 3. **Zero Logica UI**: il calcolo del sizing (`PositionSizer`) e ogni decisione `R00..R19` sono puri C++20; la GUI può solo mostrare stime preventive tramite `PositionSizer` e subire l'esito autoritativo del Core.

---

## 2. Catalogo Completo dei Controlli Pre-Trade (`R00`..`R19`)

Ogni `evaluate(intent, ctx)` valuta le regole nell'ordine fisso seguente e interrompe al primo fallimento registrando `RiskDecision { allowed=false, rule_id, reason }`:

| Codice Regola | Nome / Controllo | Soglia Default (`config/app.json`) | Condizione di Blocco / Verifica |
| :--- | :--- | :--- | :--- |
| **`R00_KILL_SWITCH`** | Kill Switch Latched | `false` (sbloccato) | `kill_switch_latched_.load() == true` |
| **`R01_SESSION_READY`** | Sessione & Permessi | `health == Ready` | Canali `DATA`+`EXEC` attivi, `terminal_connected`, tutti i `trade_allowed_flags`, `trading_enabled`, `manual_trading_allowed`, `strategy_id` autorizzato sull'account |
| **`R02_LIVE_LOCK`** | Guardrail Conto Live | `allow_live_trading: false` | `session.trade_mode == Live && !allow_live_trading` |
| **`R03_SYMBOL_WHITELIST`** | Whitelist Simboli | `["EURUSD","GBPUSD","DE40","USTEC"]` | `(account, symbol)` assente da `symbol_whitelist` |
| **`R15_SYMBOL_TRADABLE`** | Stato Mercato & Trade Mode | `market_open == true` | `SymbolSpec` assente, mercato chiuso, `trade_mode` `DISABLED`/`CLOSEONLY`, o lato incompatibile con `LONG_ONLY`/`SHORT_ONLY` |
| **`R14_TICK_AGE`** | Freschezza Feed Tick | `max_tick_age_ms = 3000` | Quotazione assente/invalida (`ask < bid`) o `server_time_msc - tick.time_msc > max_tick_age_ms` |
| **`R04_MAX_SPREAD`** | Spread Massimo | `max_spread_pts = 40.0` | `spec.spread_points(bid, ask) > ctx.max_spread_pts` |
| **`R13_MANDATORY_SL`** | Stop Loss Obbligatorio | `sl > 0.0` | `!std::isfinite(intent.sl) || intent.sl <= 0.0` |
| **`R05_STOPS_FREEZE_LEVEL`** | Coerenza Direzione, Stops & Freeze | Da `SymbolSpec` broker | Direzione SL/TP errata per BUY/SELL, distanza `< STOPS_LEVEL * point`, o pendente entro `FREEZE_LEVEL * point` |
| **`R06_MAX_MARGIN_USAGE`** | Utilizzo Margine Post-Trade | `max_margin_usage_pct = 15.0%` | `(margin + est_margin) / equity * 100 > max_margin_usage_pct` (priorità a `CALC_MARGIN` broker se disponibile) |
| **`R11_MIN_MARGIN_LEVEL`** | Margin Level Minimo | `min_margin_level_pct = 250.0%` | Margin level attuale o post-trade `< min_margin_level_pct` |
| **`R07_MAX_RISK_PER_TRADE`** | Volume & Rischio % per Trade | `max_risk_per_trade_pct = 1.0%` | Volume normalizzato `<= 0` o `(sl_loss_ccy / equity) * 100 > max_risk_per_trade_pct` (priorità a `CALC_PROFIT`) |
| **`R08_DAILY_DD`** | Drawdown Giornaliero Equity | `max_daily_dd_pct = 3.0%` | `((daily_equity_high - equity) / daily_equity_high) * 100 >= max_daily_dd_pct`, con reset sul giorno server (`server_time_msc / 86400000`) |
| **`R09_CONSECUTIVE_SL`** | Circuit Breaker SL Consecutivi | `max_consecutive_sl = 3` | Perdite consecutive `>= max_consecutive_sl` per `(account, strategy_id)`; resettato al primo trade con `net_pnl > 0` |
| **`R10_RATE_LIMIT`** | Anti-Loop Rate Limiter | `max_orders_per_minute = 10` | Conteggio invii negli ultimi `60 s` per `(account, strategy_id)` `>= max_orders_per_minute` |
| **`R12_BROKER_ORDER_CHECK`** | Pre-Check `OrderCheck` MT5 | Opzionale / su richiesta | Se `require_broker_order_check` o risposta disponibile con `order_check_ok == false` |
| **`R16_CCY_EXPOSURE`** | Esposizione Netta Valutaria | `max_ccy_exposure_lots = 0.20` | Somma lotti esposti su stesso simbolo o valuta base/quota + `norm_vol > max_ccy_exposure_lots` |
| **`R17_BLACKOUT_EPOCH_INFLIGHT`** | Rollover Blackout, Epoch & Inflight | `23:55–00:10`, `max_inflight = 4` | Finestra blackout rollover server attiva (gestito wrap mezzanotte), `epoch == 0`, oppure `inflight_orders >= max_inflight_per_account` |
| **`R19_NEWS_BLACKOUT`** | Calendario Economico Locale | Finestra configurabile (`±15 min` default) | Evento macro ad alto impatto attivo su `target_base` o `target_quote` in `NewsCalendar` all'orario server |
| **`R18_NETTING_STRATEGY_CONFLICT`** | Policy Conti `NETTING` | 1 strategia per simbolo | Su conto non-Hedging, presenza di posizione gestita con stessa coppia ma diversa `strategy_id` |

---

## 3. `NewsCalendar` Locale (`R19_NEWS_BLACKOUT`, M6)

* `NewsCalendar` carica eventi economici da file **CSV o JSON locale** senza richieste di rete esterne bloccanti.
* `set_news_calendar(calendar, pre_minutes, post_minutes)` collega/sostituisce a caldo il calendario su `RiskManager` (disattivato se `nullptr`).
* Supporta aggiunta interattiva di eventi di test da GUI (`OpsHardeningWidget`) e aggiornamento immediato del contatore Top Bar `NEWS R19: N`.

---

## 4. `PositionSizer` (`position_sizer.hpp`)

* Funzione Qt-free condivisa tra strategie automatiche (`EmaAtrStrategy`) e Ticket manuale UI (`Auto-Sizing %`):
  * Input: `equity`, `risk_pct`, `entry_price`, `sl_price`, `SymbolSpec` (`tick_size`, `tick_value`, `volume_min/max/step`).
  * Calcola il rischio monetario consentito `max_loss_ccy = equity * (risk_pct / 100.0)`, determina la perdita per `1.0` lotto alla distanza `|entry_price - sl_price|` e applica `spec.normalize_volume(...)`.

---

## 5. Contratto di Interfaccia verso UI

Il modulo espone comandi, configurazioni e stati tramite [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md):

| Asse `CTR-01` | ID Pertinenti | Descrizione Sintetica |
| :--- | :--- | :--- |
| Comandi (`CMD`) | `CTR-01-CMD-01..04` (`Kill Switch`, `Reset KS`, `Pausa`, `Toggle Trading`), `CTR-01-CMD-17` (`News R19`) | Gestione blocco trading, reset latched e aggiornamento calendario news locale |
| Parametri (`PRM`) | `CTR-01-PRM-08..12` | Soglie risk runtime e finestra blackout news pre/post evento |
| Output (`OUT`) / Stati (`STA`) / Errori (`ERR`) | `CTR-01-OUT-01`, `CTR-01-STA-03..06`, `CTR-01-ERR-03` | Badge `DD %`, `NEWS R19: N`, motivi rifiuto `R00..R19` |

---

## 6. Criteri di Verifica (`VER`)

* Copertura integrale in `test_m3_execution_risk.cpp` (tutti i codici `R00..R18`), `test_m4_ui_core.cpp` (`PositionSizer`, toggle per account) e `test_m6_hardening_ops.cpp` (`TC3`: blackout `NewsCalendar` CSV/JSON `R19_NEWS_BLACKOUT`), oltre al parser `HH:MM` safe privo di CRT unsafe (`/W4`). Rif. [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md).

---

## 7. Questioni Aperte e Decisioni Rinviate

* In Fase 2 (`PLAN-01`): aggiunta di regole opzionali di correlazione dinamica cross-asset tra strategie simultanee e sizing adattivo Kelly / Volatility Targeting.
