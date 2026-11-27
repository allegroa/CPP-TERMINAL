---
document_id: CTR-01
tipo: CTR
titolo: Contratto di Interfaccia Core-UI N:M su 5 Assi (CPP-TERMINAL)
descrizione: Fonte unica di verità sui 5 assi (CMD, PRM, OUT, STA, ERR) tra moduli Core Qt-free (ALG-01..06) e interfacce desktop Qt 6.8.3 (UI-01..03)
versione: "2.5"
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: N/A
owner: Architettura Software
ultimo_aggiornamento: 2026-11-27
supersedes: "CTR-01 v2.4"
dipendenze:
  - ARC-01
  - ARC-02
  - INT-01
  - INT-02
relazioni_core_ui:
  - ALG-01
  - ALG-02
  - ALG-03
  - ALG-04
  - ALG-05
  - ALG-06
  - UI-01
  - UI-02
  - UI-03
src_reference:
  - src/core/config.hpp
  - src/core/ui_snapshot.hpp
  - src/core/triple_buffer.hpp
  - src/core/snapshot_publisher.hpp
  - src/core/snapshot_publisher.cpp
  - src/strategy/strategy_factory.hpp
  - src/strategy/params_loader.hpp
  - src/ui/main_window.hpp
  - src/ui/accounts_manager_dialog.hpp
  - src/ui/blotter_ticket_widget.hpp
  - src/ui/financial_chart_widget.hpp
  - src/ui/strategy_dock_widget.hpp
  - src/ui/launch_bot_dialog.hpp
  - src/ui/ops_hardening_widget.hpp
  - src/scheduler/scheduler_types.hpp
  - src/scheduler/multi_agent_scheduler.hpp
  - src/ui/agent_timeline_dock.hpp
---

# Contratto di Interfaccia Core ↔ UI (`CTR-01`)

## 1. Partecipanti e Fonte di Verità

Questo documento formalizza in modalità estesa (`N:M`) la comunicazione bidirezionale tra i 5 moduli Core Qt-free e le viste Qt 6.8.3. Nessuna vista grafica può bypassare questi assi per mutare stato critico o eseguire calcoli di business.

| Ruolo | `document_id` | Documento | Responsabilità nel Contratto |
| :--- | :---: | :--- | :--- |
| Core Market Data | `ALG-01` | [ALG-01](../03_algoritmi_core/ALG-01_market_data_bar_builder_e_indicatori.md) | Serie OHLCV, `SymbolSpec`, indicatori C++, backfill on-demand |
| Core Risk & Sizing | `ALG-02` | [ALG-02](../03_algoritmi_core/ALG-02_risk_manager_e_position_sizer.md) | Gate `R00..R19`, `NewsCalendar R19`, `PositionSizer` |
| Core Execution & Reconcile | `ALG-03` | [ALG-03](../03_algoritmi_core/ALG-03_execution_engine_reconciler_e_replicatore.md) | `OrderManager`, `Reconciler 5s`, `KillSwitch HARD`, pausa, toggle account |
| Core Strategy & Replay | `ALG-04` | [ALG-04](../03_algoritmi_core/ALG-04_strategy_sdk_replay_e_analytics.md) | `StrategyHost`, hot-reload JSON, `ReplayAdapter L0-L2`, HTML+SVG |
| Core Storage & Ops M6 | `ALG-05` | [ALG-05](../03_algoritmi_core/ALG-05_persistenza_dual_db_ops_e_hardening.md) | Dual-DB WAL, `TripleBuffer`, `SnapshotPublisher`, `AlertService`, `StandbyLease`, `.dmp` |
| Core Scheduler & Capital | `ALG-06` | [ALG-06](../03_algoritmi_core/ALG-06_multi_scheduled_agent_scheduler.md) | `MultiAgentScheduler`, `CapitalLedger`, `UniverseSelector`, `PromotionEvaluator`, `SentimentService`, `AiLinkClient` |
| UI Shell, Chart & Blotter | `UI-01` | [UI-01](../04_interfaccia_utente/UI-01_shell_jarvis_chart_opengl_e_blotter.md) | Top Bar, `AccountsModel`, `MarketWatch`, `FinancialChart`, `BlotterTicket`, `LogModel` |
| UI Control Hub M5/M6 | `UI-02` | [UI-02](../04_interfaccia_utente/UI-02_control_hub_strategy_e_ops_m6.md) | Tab `STRATEGY / REPLAY`, `OPS / HARDENING M6`, `TELEMETRIA ENGINE` |
| UI Agent Timeline | `UI-03` | [UI-03](../04_interfaccia_utente/UI-03_agent_timeline_dock.md) | `AgentTimelineDock`, `AgentTimelineWidget` OpenGL ordinato per efficienza, barra cap valuta G8, badge `AA-LT` |

---

## 2. Asse 1 — Comandi / Trigger (`CMD`: `UI → Core`)

| ID | Comando | Produttore UI | Destinatario Core | Payload / Metodo | Precondizione (`STA`) | Semantica & Idempotenza | Esito Atteso |
| :--- | :--- | :---: | :---: | :--- | :--- | :--- | :--- |
| `CTR-01-CMD-01` | `Kill Switch HARD` | `UI-01` | `ALG-03`, `ALG-05` | `trigger_kill_switch_hard(reason)` | Sempre disponibile (conferma utente) | Sincrono su `journal.db` + async close `0x40000000` | Stato `CTR-01-STA-06` latched |
| `CTR-01-CMD-02` | `Reset Kill Switch` | `UI-01` | `ALG-03`, `ALG-02` | `reset_kill_switch()` | `STA-06` (conferma esplicita) | Ripristina `kill_switch_latched=false` su `journal.db` | Sblocca `R00_KILL_SWITCH` |
| `CTR-01-CMD-03` | `Pausa Globale` | `UI-01` | `ALG-03` | `set_global_paused(bool)` | Non `STA-06` | Atomico, idempotente | Blocca/sblocca nuovi ingressi |
| `CTR-01-CMD-04` | `Toggle Trading Account` | `UI-01` | `ALG-03` | `set_account_manual_trading(key, bool)` | Sessione censita | Idempotente per `AccountKey` | Aggiorna `UiSnapshot::account_manual_trading` |
| `CTR-01-CMD-05` | `Copia HMAC` & `Reset Layout` | `UI-01` | — (`UI`/`SecretStore`) | `hmac_secret_` / `restoreState(kLayoutVersion)` | Sempre abilitato | Locale UI/clipboard | Copia segreto DPAPI o ripristina dock v6 |
| `CTR-01-CMD-06` | `Sync / Backfill TF On-Demand` | `UI-01` | `ALG-01` (`INT-02`) | `request_history_bars_async(key, sym, tf, 250)` | Canale `DATA` connesso | Asincrono non bloccante (timeout `15 s`) | Popola candele e riallinea chart |
| `CTR-01-CMD-07` | `Cambio Simbolo / Timeframe` | `UI-01` | `ALG-01` | `(AccountKey, symbol, Timeframe)` | `MarketDataStore` pronto | Selezione vista + trigger `CMD-06` se necessario | Aggiorna viewport OpenGL |
| `CTR-01-CMD-08` | `Pre-Check Ordine Broker` | `UI-01` | `ALG-03` (`INT-02`) | `request_order_precheck(OrderIntent, cb)` | `EXEC` connesso (`STA-03..04`) | Asincrono `CHECK_ORDER`/`CALC_MARGIN`/`CALC_PROFIT` | Rientro GUI via `Qt::QueuedConnection` |
| `CTR-01-CMD-09` | `Submit Ordine Manuale` | `UI-01` | `ALG-02`, `ALG-03` | `submit_order(intent, precheck, manual_ok)` | Ticket `ARMED` + `STA-04` | Gate `R00..R19` + allocazione COID + 2-fasi | `SubmitResult` + `orderSubmitted()` pulse |
| `CTR-01-CMD-10` | `Modify / Close / Cancel Gestito` | `UI-01` | `ALG-03` | `modify_position` / `close_position` / `cancel_order` | `is_managed_magic(magic)` (`0x40000000`) | Asincrono con callback via `QueuedConnection` | Esito broker o rifiuto sicurezza |
| `CTR-01-CMD-11` | `Riconciliazione Immediata` | `UI-01` | `ALG-03` | `reconciler->reconcile_now()` | `EXEC` connesso | Scansione posizioni/pendenti vs MT5 | Aggiorna cache e hash FNV-1a |
| `CTR-01-CMD-12` | `Abilita / Disabilita Strategia` | `UI-02` | `ALG-04` | `strategy_host->set_enabled(id, bool)` | Strategia registrata | Thread-safe (`recursive_mutex`) | Aggiorna `StrategyInfo::enabled` |
| `CTR-01-CMD-13` | `Hot-Reload JSON Strategia` | `UI-02` | `ALG-04` | `strategy_host->reload_params(id, json)` | JSON valido + schema pass | Atomico, rifiuta senza alterare stato se invalido | Nuovi parametri attivi a caldo o `ERR-06` |
| `CTR-01-CMD-14` | `Esegui Replay L0/L1/L2` | `UI-02` | `ALG-04` | `ReplayAdapter::run_ticks(sym, tf, ticks, host)` | Moduli Core pronti | Deterministico in memoria su cloni/dati isolati | Popola 8 KPI Card + equity curve |
| `CTR-01-CMD-15` | `Esporta & Apri Report HTML+SVG` | `UI-02` | `ALG-04` | `write_html_report` + `QDesktopServices::openUrl` | `last_report_` disponibile | Scrittura HTML5+SVG autonoma su disco | Apre report nel browser OS |
| `CTR-01-CMD-16` | `Hardening M6 (Backup/Dmp/Lease/Bench)` | `UI-02` | `ALG-05`, `ALG-04` | `backup_to` / `write_minidump_now` / `StandbyLease` / Bench | DB aperti / percorsi validi | `Online Backup WAL` verificato `integrity_check` | Stato operazione e 4 KPI Card bench |
| `CTR-01-CMD-17` | `News R19 (Import/Test/Clear)` | `UI-02` | `ALG-02` | `NewsCalendar` CSV/JSON -> `risk_manager->set_news_calendar` | File valido o test event | Hot-swap atomico puntatore `shared_ptr<const>` | Signal `newsCountChanged(N)` verso Top Bar |
| `CTR-01-CMD-18` | `AlertService (Enqueue & Invia)` | `UI-02` | `ALG-05` | `AlertService::enqueue_alert` + `process_pending_once` | `telemetry.db` aperto | Outbox SQLite + TLS `WinHttpTransport` | Aggiorna contatori `PENDING/SENT/FAILED` |
| `CTR-01-CMD-19` | `Registra / Lancia Nuovo Bot` | `UI-02` | `ALG-04`, `ALG-01` | `StrategyFactory::create` + `StrategyHost::register_strategy` + `ensure_and_backfill_strategy_stream` | `strategy_id` libero (`1..1023`), JSON valido | Registrazione atomica + backfill & warm-up storico | Nuovo bot in tabella `StrategyDockWidget` |
| `CTR-01-CMD-20` | `Rimuovi Bot` | `UI-02` | `ALG-04`, `ALG-03` | `StrategyHost::unregister_strategy(id, close_open_positions)` | Bot registrato (conferma utente) | Rimozione slot + eventuale chiusura posizioni `0x40000000` | Rimuove bot da `StrategyHost` |
| `CTR-01-CMD-21` | `Chiudi Posizioni Bot` | `UI-02` | `ALG-04`, `ALG-03` | `StrategyHost::close_strategy_positions(id, fallback_account)` | Bot registrato (conferma utente) | Isolamento stretto su `extract_strategy_id(magic) == id` | Invia `CLOSE_POSITION` per le sole posizioni del bot |
| `CTR-01-CMD-22` | `Salva Configurazione Bot` | `UI-02` | `ALG-04` | `save_strategies_to_config_file(config_path, export_configs())` | `config_path` scrivibile (`!smoke_mode`) | Scrittura atomica `.tmp` preservando altre sezioni JSON (invocata manualmente e in auto-persistenza su `Launch/Remove/Toggle/HotReload/LoadParams`) | Persistenza `strategies[]` su `config/app.json` |
| `CTR-01-CMD-23` | `Carica / Esporta Parametri Bot` | `UI-02` | `ALG-04` | `load_strategy_params_from_file(.set/.json)` + `reload_strategy_params` / `save_strategy_params_to_json_file` | File `.set` (UTF-8/UTF-16) o `.json` valido | Merge su `base_params` + validazione `IStrategy::validate_params()` | Aggiorna editor JSON e applica hot-reload (o popola `LaunchBotDialog`) |
| `CTR-01-CMD-24` | `Modifica Bot Esistente (Doppio Click)` | `UI-02` | `ALG-04`, `ALG-01` | `StrategyHost::update_strategy(...)` + `ensure_and_backfill_strategy_stream` | Bot selezionato con doppio click in tabella | Atomico sotto `recursive_mutex`; se cambia tipo/stream resetta indicatori e riavvia backfill; auto-persistenza `app.json` | Aggiorna bot in tabella ed editor JSON |
| `CTR-01-CMD-25` | `Gestisci Account MT5 (Aggiungi / Modifica / Elimina)` | `UI-01` | `INT-01`, `ALG-02`, `ALG-04` | `AccountsManagerDialog` + `save_accounts_to_config_file` + `update_config` | Dialog confermato con dati validi (`validate_account_config`) | Scrittura atomica `accounts[]` su `config/app.json` + hot-update su `Mt5TcpServer`, `SessionRegistry`, `RiskManager` e `StrategyDockWidget` | Aggiorna lista conti MT5 e policy senza riavvio |
| `CTR-01-CMD-26` | `Aggiorna Parametri Scheduler` | `UI-03` | `ALG-06` | `MultiAgentScheduler::update_params(PRM-15..19, PRM-21..23)` | Nessun `recovering` in corso | Validazione completa prima dell'applicazione; applicato al ciclo successivo; lease attivi invariati | Nuovi parametri attivi o `ERR-06` con parametri precedenti preservati |
| `CTR-01-CMD-27` | `Promuovi Bot DEMO -> LIVE` | `UI-03` | `ALG-06`, `ALG-02` | `PromotionEvaluator::promote(strategy_id, live_account)` | `STA-08` sul bot, `R02_LIVE_LOCK` sbloccato, doppia conferma | Idempotente per `strategy_id`; crea istanza `POOL_LIVE` senza ereditare `C_i` | Maturità `LIVE_ACTIVE` o rifiuto motivato |
| `CTR-01-CMD-28` | `Azione Agent (Pausa / Riprendi / Quarantena / Reset Capitale)` | `UI-03` | `ALG-06` | `MultiAgentScheduler::agent_action(strategy_id, PAUSE\|RESUME\|QUARANTINE\|RESET_CAPITAL)` | Bot registrato; `RESET_CAPITAL` solo se `Quarantined` | Idempotente per azione; posizione aperta gestita normalmente | Nuovo stato FSM + ricalcolo `rank_epoch` |
| `CTR-01-CMD-29` | `Forza Riconciliazione Lease` | `UI-03` | `ALG-06`, `ALG-03` | `MultiAgentScheduler::reconcile_lease(strategy_id)` + `Reconciler::reconcile_now()` | Bot in `LockedUnknown` o `SlotReserved` | Asincrono; nessun rilascio senza conferma `Reconciler` | Lease ripristinato o rilasciato |
| `CTR-01-CMD-30` | `Query Storico Segmenti` | `UI-03` | `ALG-06`, `ALG-05` | `query_segments(pool, from_msc, to_msc)` su `telemetry.db` | `telemetry.db` aperto | Asincrono read-only, finestra max `7d` | Risposta `OUT-12` (on-demand) |
| `CTR-01-CMD-31` | `Sincronizza Chart su Bot/Segmento` | `UI-03` | `ALG-01` | `(AccountKey, symbol, Timeframe, from_msc, to_msc)` | Bot/segmento selezionato | Equivale a `CMD-07` + viewport; idempotente | `FinancialChartWidget` allineato |
| `CTR-01-CMD-32` | `Abilita / Disabilita Sentiment` | `UI-03` | `ALG-06` | `SentimentService::set_enabled(scope = strategy_id\|pool, bool)` | Sempre disponibile | Idempotente; OFF equivale a `S_i = 0` | Badge `SENT` aggiornato |
| `CTR-01-CMD-33` | `Sottometti Job a Nodo Cluster` | `UI-02`, `UI-03` | `ALG-06` | `AiLinkClient::submit_job(node_id, JobSpec)` | Nodo in allowlist e `Online` | Asincrono; il risultato non può generare ordini | `JOB_RESULT` nel log o `ERR-12` |

---

## 3. Asse 2 — Parametri Configurabili (`PRM`: `UI ↔ Core`)

| ID | Chiave Canonica | Tipo | Unità | Range / Enum | Default | Validazione Core / UI | Applicazione |
| :--- | :--- | :---: | :---: | :--- | :---: | :--- | :--- |
| `CTR-01-PRM-01` | `ui.snapshot_hz` | `int` | `Hz` | `[1 .. 60]` (`20..30` consigliato) | `25` | Clamp `AppConfig` (`main_window` min `20 ms`) | Riavvio / Config |
| `CTR-01-PRM-02` | `ui.jarvis_fps` & `jarvis_backdrop_opacity` | `int` / `double` | `FPS` / rapporto | `15..60` / `[0.10 .. 1.00]` | `30` / `0.22` | Clamp in `FinancialChartWidget` / Slider Top Bar | Runtime immediato |
| `CTR-01-PRM-03` | `status_selector_` (HUD Override) | `enum` | — | `AUTO \| READY \| PULSE \| DEGRADED \| KILL` | `AUTO` | Switch locale visivo o sincrono da `UiSnapshot` | Runtime immediato |
| `CTR-01-PRM-04` | Indicatori Chart & Subchart | `bool` / `enum` | — | `SMA20`, `EMA20`, `EMA50`, `BB`, `VWAP`, `RSI14\|ATR14\|OFF` | `EMA20/50 + RSI14` | Parametri fissi algoritmici in `indicators.hpp` | Runtime immediato |
| `CTR-01-PRM-05` | `fidelity` (`ReplayFidelity`) | `enum` | — | `L0_BasicBidAsk \| L1_LatencyAndSlippage \| L2_BrokerConstraints` | `L2` | Enum validato in `ReplayAdapter` | Prossimo Replay |
| `CTR-01-PRM-06` | `num_bars_m1` (Barre Replay) | `int` | barre | `120 \| 250 \| 500` | `250` | Combo box discreta -> generatore/CSV | Prossimo Replay |
| `CTR-01-PRM-07` | `strategy.params_json` | `JSON` | vario | `{ ema_fast, ema_slow, atr_period, risk_pct, max_lots, ... }` | Da `default_params()` | `IStrategy::validate_params()` prima di applicare | Hot-reload runtime |
| `CTR-01-PRM-08` | `ticket.risk_pct` & `auto_size` | `double` / `bool` | `%` | `[0.05 .. 10.0]` / `bool` | `1.0` / `true` | `PositionSizer` + bloccato su `R07` se oltre `max_risk_per_trade_pct` | Immediato su Ticket |
| `CTR-01-PRM-09` | Filtri Blotter (`only_managed`, `account`, `search`) | `bool` / `string` | — | `0x40000000` / qualsiasi account / testo | `false` / `Tutti` | Solo filtro proxy vista (`BlotterFilterProxyModel`) | Runtime UI |
| `CTR-01-PRM-10` | Filtri Log (`level`, `regex`, `autoscroll`) | `enum` / `string` | — | `ALL..ERROR`, regex, `bool` | `ALL`, `autoscroll=true` | `LogFilterProxyModel` client-side su 20k righe | Runtime UI |
| `CTR-01-PRM-11` | News R19 (`pre_minutes`, `post_minutes`) | `int` | `min` | `[0 .. 120]` | `15` / `15` | `RiskManager::set_news_calendar` | Runtime immediato |
| `CTR-01-PRM-12` | `alert_config` (`enabled`, `webhook_url`) | `bool` / `string` | — | HTTPS URL valido se `enabled` | `false` / `""` | Validazione `WinHttpTransport` | Prossimo invio Alert |
| `CTR-01-PRM-13` | `strategy_launch_spec` | `struct` | — | `{ type_key, preset, account, symbol, tf, id, label, params_json, enabled }` | Da `StrategyFactory::catalog()` | `IStrategy::validate_params()` + `id in [1..1023]` | Dialog `+ NUOVO BOT` (`CMD-19`) |
| `CTR-01-PRM-14` | `replay_source` | `enum` / `path` | — | `SYNTHETIC \| CSV_FILE` | `SYNTHETIC` | File CSV leggibile da `ReplayAdapter` | Prossimo Replay polimorfico (`CMD-14`) |
| `CTR-01-PRM-15` | `capital_model` | `struct` | `EUR` / `%` | `base_eur [100..10000]`, `cap_eur [1000..1e6]`, `C_min < base <= C_max`, `risk_per_trade_pct [0.1..5]`, `max_margin_usage_pct [1..50]`; blocco `pool_live { k_max_live [1..10], max_same_ccy_dir_bots [1..5], min_margin_level_pct [150..1000] }` | `1000`, `100000`, `500`, `3000`, `1.0`, `15`; Live `3`, `2`, `250` | `ALG-06` (`CMD-26`) | Ciclo successivo |
| `CTR-01-PRM-16` | `suspension_policy` | `enum` | — | `STRICT_GLOBAL_SUSPEND \| PER_BOT_CAPITAL_ADMISSION` | `STRICT_GLOBAL_SUSPEND` | Enum chiuso | Ciclo successivo |
| `CTR-01-PRM-17` | `arbitration_weights` | `struct` | — | `w1..w4` in `[0..1]` | `0.40`, `0.25`, `0.20`, `0.15` | Rifiuta `NaN`/negativi | Ciclo successivo |
| `CTR-01-PRM-18` | `promotion_gate_thresholds` | `struct` | vario | `min_closed_trades`, `min_active_days`, `min_profit_factor`, `max_bot_dd_pct`, `min_sqn`, `max_replay_drift_pct`, `auto_promote_to_live` | `30`, `20`, `1.30`, `3.0`, `1.20`, `30`, `false` (`auto_promote_to_live` non modificabile a `true`) | `ALG-06` | Prossima valutazione |
| `CTR-01-PRM-19` | `auto_demotion_thresholds` | `struct` | vario | `max_consecutive_sl {live, demo}`, `max_bot_dd_pct {live, demo}`, `rolling_pf_min`, `rolling_window` | `{3, 5}`, `{2.5, 6.0}`, `0.85`, `20` | `ALG-06` | Immediata |
| `CTR-01-PRM-20` | `timeline_window_and_filters` | `struct` | — | `window 15m\|1h\|4h\|12h\|24h\|7d`, `live_follow`, `filter ALL\|LIVE\|DEMO\|ACTIVE`, `sort_mode EFFICIENCY_DESC\|PNL_DESC\|SYMBOL\|STATE\|ID`, `group NONE\|SYMBOL\|STATE` | `4h`, `true`, `ALL`, `EFFICIENCY_DESC`, `NONE` | Solo vista (`UI-03`) | Runtime UI |
| `CTR-01-PRM-21` | `cluster_nodes` | `array` | `ms` | `{ node_id, host IPv4 LAN privata, port, role }`, `heartbeat_ms`, `degraded_after`, `offline_after` | `PC-109 192.168.1.109:11434`, `1000`, `3`, `10` | Rifiuta `0.0.0.0` e IP pubblici | Riavvio client `AI-Link` |
| `CTR-01-PRM-22` | `sentiment_weights` | `struct` | — | `enabled`, `w_sent [0..1]`, `ttl_ms [60000..3600000]`, `model`, `r20_blackout` | `true`, `0.15`, `900000`, `qwen3.8:27b`, `false` | `ALG-06` | Ciclo successivo |
| `CTR-01-PRM-23` | `ccy_dir_cap_pct` & `max_bots_per_symbol` | `double` / `int` | `%` / bot | `[1..100]` / `0 = unlimited` | `15.0` / `0` | `ALG-06` | Ciclo successivo |

---

## 4. Asse 3 — Output / Snapshot Visualizzabili (`OUT`: `Core → UI`)

| ID | DTO / Segnale (*Read-Only*) | Produttore Core | Viste Destinatarie | Semantica & Frequenza | Unità / Riferimento | Trasformazioni UI Ammesse |
| :--- | :--- | :---: | :---: | :--- | :--- | :--- |
| `CTR-01-OUT-01` | `UiSnapshot` (stato globale & account) | `ALG-05`, `ALG-03` | `UI-01`, `UI-02` | *Latest-only* lock-free via `TripleBuffer` a `25 Hz` | `epoch`, `DD %`, `AccountSessionSnapshot` | Badge colore, formattazione `AccountsModel` |
| `CTR-01-OUT-02` | `latest_ticks` (`MarketWatch`) | `ALG-01` (`INT-02`) | `UI-01` | Aggiornato a `25 Hz` su simboli whitelisted | `Bid`, `Ask`, `Spread pts`, `Ticks` | Colorazione uptick/downtick e selezione |
| `CTR-01-OUT-03` | Serie `bars` + `SymbolSpec` + posizioni | `ALG-01`, `ALG-03` | `UI-01` | Viste read-only OHLCV + overlay `[CT]/[EXT]` | `time_msc` server, prezzo quote | Culling/decimazione min-max OpenGL, linee indicatori |
| `CTR-01-OUT-04` | `positions`, `pendings`, `managed_orders` | `ALG-03` | `UI-01` | Via `UiSnapshot` `25 Hz` -> `BlotterModel` | Ticket, volume, prezzo, PnL netto | Ordinamento, filtro proxy `0x40000000` |
| `CTR-01-OUT-05` | `LogEntry` incrementali (`seq`) | `ALG-05` | `UI-01` | `GuiLogRingBuffer::snapshot_since(last_seq)` max 20k righe | Timestamp locale, severità, modulo | Colori severità ed export file |
| `CTR-01-OUT-06` | `aggregated_rtt_histogram`, `p50/p99` | `INT-01`, `ALG-05` | `UI-01` | 8 bucket RTT da `ClockSync` (`Channel::Exec`) | Microsecondi (`us`) | Rendering barre istogramma HUD |
| `CTR-01-OUT-07` | `StrategyInfo` & `ReplayReport` KPI | `ALG-04` | `UI-02` | Lista strategie a `25 Hz`; 8 KPI Card su comando Replay | `%`, valuta conto, Sharpe, SQN, hash hex | Formattazione 8 `#KpiCard` 2x4 e equity chart |
| `CTR-01-OUT-08` | Contatori `Telemetria Engine` (15 righe) | `ALG-01..05` | `UI-02` | `epoch`, `specs`, `ticks/bars`, `written`, `drifts`, `hz/seq` | Unità intere / booleani stato | Popolamento celle tab `TELEMETRIA ENGINE` |
| `CTR-01-OUT-09` | Esito Benchmark Release/Live (`Ops`) | `INT-01`, `ALG-04` | `UI-02` | On-demand su `CMD-16` | `fps`, `p50/p99 us`, `tps`, `hash` | 4 KPI Card compatte in `OPS / HARDENING M6` |
| `CTR-01-OUT-10` | Stato `NewsCalendar` & `AlertsOutbox` | `ALG-02`, `ALG-05` | `UI-02`, `UI-01` | Eventi R19 + conteggio `PENDING/SENT/FAILED` | UTC timestamp, valute, impatto | Tabella eventi R19 e badge `NEWS R19: N` |
| `CTR-01-OUT-11` | `SchedulerPoolSnapshot` (pool + righe agent) | `ALG-06` | `UI-03`, `UI-02` | *Latest-only* `25 Hz`, array fissi `kMaxAgents = 320` | `EUR`, `%`; per agent: `state`, `maturity`, `C_i`, `efficiency_score`, `efficiency_rank`, `bucket`, contatori gate; per pool: capitale allocato/tetto, slot, `ccy_dir_alloc`, `recovering`, `rank_epoch` | Ordinamento/raggruppamento visivo, colori, formattazione |
| `CTR-01-OUT-12` | `BotActivitySegment[]` | `ALG-06` | `UI-03` | Delta live (aperture/chiusure) + risposta on-demand `CMD-30` | `ms` server, `EUR` netti | Rendering segmenti ed etichette P&L |
| `CTR-01-OUT-13` | `ClusterNodeStatus[]` + `SentimentSnapshot[]` | `ALG-06` | `UI-03` | *Latest-only* | `score [-1,1]`, `confidence [0,1]`, `rtt us` | Badge e colori |

---

## 5. Asse 4 — Stati FSM e Matrice Abilitazioni (`STA`: `Core → UI`)

| ID | Stato Canonico | Condizione & Transizioni | Controlli Abilitati | Controlli Disabilitati / Vincolati | Effetto `JarvisBackdrop` / Badge |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `CTR-01-STA-01` | `DISCONNECTED` | Nessun account con entrambi i canali `Ready` | Config/HUD, Replay offline `L0-L2`, Ops offline, `Copy HMAC` | Submit ordini reali, `SYNC` grafico, Blotter azioni | Badge `BRIDGE ATTESA`, anelli ciano/ambra stand-by |
| `CTR-01-STA-02` | `DEGRADED` | Almeno 1 account connesso ma `RTT > 2000 ms` o perdita singolo canale | Lettura chart/log, `PAUSA`, `Kill Switch` se `EXEC` vivo | Nuovi ingressi automatici/manuali bloccati da `R01` | Impulso **Ambra** (`#FFB000`) + badge degradato |
| `CTR-01-STA-03` | `READY_LIVE_LOCKED` | Sessione `Ready` su conto `LIVE` con `allow_live_trading: false` | Tutto il monitoraggio, grafico, Replay, Pre-Check | Ordini Live bloccati da `R02_LIVE_LOCK`; solo Demo tradabile | Stato **Blu/Ciano**, riga telemetria `SOLA LETTURA (Sicuro)` |
| `CTR-01-STA-04` | `READY_ACTIVE` | Almeno 1 sessione `Ready` tradabile e nessuna pausa/KS | Tutti i controlli operativi, `ARMED` Ticket, Strategy `Enable` | Azioni su righe Blotter con `!managed` (`magic` esterno) | Rotazione fluida **Blu Elettrico / Ciano** (`#00E5FF`) + Order Pulse |
| `CTR-01-STA-05` | `GLOBAL_PAUSED` | `order_manager->is_global_paused() == true` | Gestione posizioni aperte (`Modify/Close`), sblocco `PAUSA` | Nuovi ingressi ordini | Pulsante `PAUSA` evidenziato, blocco nuovi ingressi |
| `CTR-01-STA-06` | `KILL_SWITCH_LATCHED` | `journal` latched `true` (`R00` attivo) -> esce solo con `CMD-02` | `RESET KS` (visibile), lettura log/blotter/ops | Ogni nuovo `submit_order` bloccato in `R00` | Anelli esterni **Rosso** (`#FF2244`), badge allarme |
| `CTR-01-STA-07` | `SCHEDULER_CAPITAL_FULL` | `allocated_capital + min(C_j waiting) > capital_cap_eur` (pool `DEMO`) o `K_max_live` raggiunto; esce al rilascio di capitale | Tutti i controlli timeline | Nessuno (informativo; nuovi ingressi sospesi dal Core) | Contatore `CAPITALE` ambra + bande ambra in `UI-03` |
| `CTR-01-STA-08` | `AGENT_PROMOTION_PENDING` | Almeno un bot in `PROMOTION_READY`; esce con `CMD-27` o nuova valutazione negativa | `Promuovi a Live` sui bot interessati | `Promuovi a Live` se `R02_LIVE_LOCK` attivo | Pill `PRO` pulsante |
| `CTR-01-STA-09` | `AI_NODE_DEGRADED` | Almeno un nodo AI in allowlist `Degraded`/`Offline`; esce con heartbeat regolari | Trading invariato, `Sentiment ON/OFF` | Nessuno | Badge `AA-LT` ambra/rosso |

---

## 6. Asse 5 — Errori, Allarmi e Audit (`ERR`: `Core → UI`)

| ID | Codice & Severità | Origine | Messaggio / Presentazione UI | Azione Operatore | Persistenza Audit |
| :--- | :--- | :---: | :--- | :--- | :--- |
| `CTR-01-ERR-01` | `ERR_PORT_IN_USE` (`FATAL`) | `INT-02` | `QMessageBox::warning` all'avvio su `SO_EXCLUSIVEADDRUSE` porta occupata | Chiudere l'istanza duplicata su `26500` | Log `spdlog` locale |
| `CTR-01-ERR-02` | `ERR_AUTH_OR_HEARTBEAT` (`ALARM`) | `INT-01`, `INT-02` | Cambio stato `DISCONNECTED`, riga rossa in `LogModel` | Verificare `InpSecret` HMAC o connessione MT5 | `terminal_*.log` + `telemetry.clock_sync` |
| `CTR-01-ERR-03` | `ERR_RISK_REJECT_R00_R19` (`WARN`) | `ALG-02` | Esito rifiuto su Ticket (`rule_id + reason`) + riga `WARN` | Correggere SL/rischio o attendere fine blackout | `telemetry.db.risk_events` + JSONL |
| `CTR-01-ERR-04` | `ERR_ORDER_UNKNOWN_10012` (`ALARM`) | `ALG-03` | Stato `UNKNOWN` evidenziato in Blotter + trigger `Reconciler` | Attendere `GET_CMD_STATUS` / cliccare `Riconcilia` | `journal.db.orders` + `order_events` |
| `CTR-01-ERR-05` | `ERR_UNMANAGED_MAGIC` (`WARN`) | `ALG-03`, `UI-01` | Azioni `Modify/Close/Cancel` disabilitate/rifiutate su righe `[EXT]` | Gestire manualmente da MT5 (isolamento `0x40000000`) | Log sicurezza locale |
| `CTR-01-ERR-06` | `ERR_STRATEGY_JSON_INVALID` (`WARN`) | `ALG-04` | Banner errore in `StrategyDockWidget` (`last_error`), vecchi parametri preservati | Correggere sintassi o range JSON e riapplicare | Log applicativo |
| `CTR-01-ERR-07` | `ERR_OPS_IO_OR_BACKUP` (`ERROR`) | `ALG-05` | Stato errore su `OpsHardeningWidget` (path invalido / CSV malformato / `.dmp` fallito) | Verificare permessi disco o formato CSV/JSON | Log applicativo + JSONL |
| `CTR-01-ERR-08` | `ERR_ALERT_DELIVERY_FAILED` (`WARN`) | `ALG-05` | Contatore `FAILED` in `AlertsOutbox` dopo `max_retries` | Verificare URL webhook / connettività WinHTTP | `telemetry.db.alerts_outbox` |
| `CTR-01-ERR-09` | `ERR_SCHED_NO_SLOT_OR_BUDGET` (`INFO`) | `ALG-06` | Tooltip motivo sulla corsia (`CAPITAL_CAP`, `MARGIN_REAL`, `K_MAX_LIVE`, `LOT_BELOW_MIN`), deduplicato per bot | Nessuna | `telemetry.db.scheduler_events` |
| `CTR-01-ERR-10` | `ERR_AGENT_AUTO_QUARANTINED` (`ALARM`) | `ALG-06` | Riga in coda con pill `QUA` + log + alert | Analisi bot, `CMD-28 RESUME` | `journal.db.agent_lifecycle` + `scheduler_events` |
| `CTR-01-ERR-11` | `ERR_PROMOTION_GATE_FAILED` (`WARN`) | `ALG-06` | Toast con metrica non soddisfatta | Attendere nuovi trade | `scheduler_events` |
| `CTR-01-ERR-12` | `ERR_AI_NODE_UNREACHABLE` (`WARN`) | `ALG-06` | Badge `AA-LT` rosso | Verificare nodo/rete LAN | `telemetry.db.cluster_events` |
| `CTR-01-ERR-13` | `ERR_SENTIMENT_STALE` (`INFO`) | `ALG-06` | Badge `SENT` grigio `STALE` | Nessuna (fallback neutro automatico) | `cluster_events` |
| `CTR-01-ERR-14` | `ERR_SCHED_CCY_DIR_CAP` (`INFO`) | `ALG-06` | Tooltip `Cap <CCY> <DIR> 15k/15k` | Nessuna | `scheduler_events` + `ccy_exposure_samples` |
| `CTR-01-ERR-15` | `ERR_AGENT_CAPITAL_FLOOR` (`ALARM`) | `ALG-06` | Riga `QUA` con motivo `CAPITAL_FLOOR` | `CMD-28 RESET_CAPITAL` o ritiro | `journal.db.agent_capital` + `agent_lifecycle` |
| `CTR-01-ERR-16` | `ERR_SCHED_ACCOUNT_NOT_HEDGING` (`ALARM`) | `ALG-06`, `INT-02` | Banner rosso `CONTO DEMO NON HEDGING`; ammissioni `POOL_DEMO` bloccate | Usare conto Demo in modalità hedging | Log + `scheduler_events` |

---

## 7. Semantica di Sincronizzazione e Non-Interferenza

* **Nessun backpressure UI -> Core**: `SnapshotPublisher` sovrascrive l'ultimo buffer non letto nel `TripleBuffer<UiSnapshot>`; un eventuale rallentamento di Qt/OpenGL scarta solo frame intermedi visivi.
* **Thread Affinity Qt**: ogni callback proveniente da `Mt5TcpServer` / `OrderManager` viene marshallata sul thread GUI esclusivamente tramite `QMetaObject::invokeMethod(target, ..., Qt::QueuedConnection)`.

---

## 8. Questioni Aperte e Decisioni Rinviate

* Estensione futura di `CTR-01` per controllo visuale di `MultiAccountReplicator` (`FollowerRoute`) direttamente da un pannello dedicato.
