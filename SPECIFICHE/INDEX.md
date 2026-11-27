---
modulo: CPP-TERMINAL-BRIDGE-Specifiche-Index
descrizione: Indice centrale, catalogo per categoria e matrice di tracciabilità delle specifiche CPP-TERMINAL Bridge MT5 (M0-M8 + ARC-02 S0-S7) secondo standard GOV-01
ultimo_aggiornamento: 2026-11-27
---

# Indice Generale delle Specifiche — CPP-TERMINAL Bridge MT5

Entry-point unico della documentazione tecnica di progetto per **CPP-TERMINAL (M0–M6 + Restyling GUI Control Hub)**. Ogni specifica normativa segue rigorosamente lo standard [SPEC_GOVERNANCE_STANDARD.md](./00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md) (`GOV-01`).

* Glossario dominio ↔ codice sorgente: [GLOSSARIO.md](./GLOSSARIO.md)
* Registro criticità e decisioni trasversali: [REVISIONE_CRITICITA.md](./REVISIONE_CRITICITA.md)
* Documento dedicato valore aggiunto vs MT5 e capacità future: [MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md](./08_piani_e_manuali/MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md)
* Log cronologico agentico di progetto: `.agent_specs_log.md` (workspace locale `P2606 - Bot26`)
* **Localizzazione sorgenti di riferimento**: `E:\Software\CPP-TERMINAL` (`src/`, `mql5/`, `config/`, `build/`) — Target repo: `https://github.com/allegroa/CPP-TERMINAL.git`

---

## 0. Governance Documentale (`00_standard_specifiche/`)

| ID | Documento | Stato Doc | Scopo |
| :--- | :--- | :---: | :--- |
| `GOV-01` | [SPEC_GOVERNANCE_STANDARD.md](./00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md) | `APPROVED` | Standard di governance v1.1 (`SPECIFICHE/` obbligatoria), separazione `ALG ↔ UI`, contratto 5 assi e validazione `LINT-01..11` |

---

## 1. Architettura (`01_architettura/`)

| ID | Documento | Stato Doc | Impl. | Qualifica | Descrizione |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `ARC-01` | [ARC-01_architettura_sistema_cpp_terminal.md](./01_architettura/ARC-01_architettura_sistema_cpp_terminal.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | Architettura generale, concorrenza a 5 domini, build MSVC/Qt6/ASan e alberatura sorgenti |
| `ARC-02` | [ARC-02_multi_scheduled_agent.md](./01_architettura/ARC-02_multi_scheduled_agent.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | Multi-Scheduled Agent su 20 valute, slot capitale 100k, catalogo >= 20 bot (`PLAN-02`), promozione Demo->Live, cluster `PC-109` (`qwen3.8:27b`), stack 100% C++20/MQL5 (zero Python) e timeline scorrevole |

---

## 2. Interfacce Bridge, Protocollo & MT5 (`02_hardware_interfacce/`)

| ID | Documento | Stato Doc | Impl. | Qualifica | Descrizione |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `INT-01` | [INT-01_protocollo_wire_e_sicurezza_bridge.md](./02_hardware_interfacce/INT-01_protocollo_wire_e_sicurezza_bridge.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | Framing 16B `"TC"`, HMAC-SHA256 + DPAPI, messaggi v1, Binary v2 LE (`TickV2` 50B) e `ClockSync` |
| `INT-02` | [INT-02_gateway_mql5_dual_chart.md](./02_hardware_interfacce/INT-02_gateway_mql5_dual_chart.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `BridgeGatewayEA.mq5` Dual-Chart (`DATA`/`EXEC`), I/O non bloccante, ring dedup binario e `Mt5TcpServer` |

---

## 3. Algoritmi Core Qt-Free (`03_algoritmi_core/`) e Interfaccia Utente Qt6 (`04_interfaccia_utente/`)

| ID | Tipo | Documento | Stato Doc | Impl. | Qualifica | Relazione `ALG ↔ UI` |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `ALG-01` | `ALG` | [ALG-01_market_data_bar_builder_e_indicatori.md](./03_algoritmi_core/ALG-01_market_data_bar_builder_e_indicatori.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `ALG-02` | `ALG` | [ALG-02_risk_manager_e_position_sizer.md](./03_algoritmi_core/ALG-02_risk_manager_e_position_sizer.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `ALG-03` | `ALG` | [ALG-03_execution_engine_reconciler_e_replicatore.md](./03_algoritmi_core/ALG-03_execution_engine_reconciler_e_replicatore.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `ALG-04` | `ALG` | [ALG-04_strategy_sdk_replay_e_analytics.md](./03_algoritmi_core/ALG-04_strategy_sdk_replay_e_analytics.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `ALG-05` | `ALG` | [ALG-05_persistenza_dual_db_ops_e_hardening.md](./03_algoritmi_core/ALG-05_persistenza_dual_db_ops_e_hardening.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `ALG-06` | `ALG` | [ALG-06_multi_scheduled_agent_scheduler.md](./03_algoritmi_core/ALG-06_multi_scheduled_agent_scheduler.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `UI-01` | `UI` | [UI-01_shell_jarvis_chart_opengl_e_blotter.md](./04_interfaccia_utente/UI-01_shell_jarvis_chart_opengl_e_blotter.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `UI-02` | `UI` | [UI-02_control_hub_strategy_e_ops_m6.md](./04_interfaccia_utente/UI-02_control_hub_strategy_e_ops_m6.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |
| `UI-03` | `UI` | [UI-03_agent_timeline_dock.md](./04_interfaccia_utente/UI-03_agent_timeline_dock.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | `CTR-01` |

---

## 4. Contratti (`05_contratti/`), Procedure (`06_procedure_operative/`), Verifica (`07_verifica_qualifica/`), Piani e Manuali (`08_piani_e_manuali/`)

| ID | Tipo | Documento | Stato Doc | Impl. | Qualifica | Descrizione |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `CTR-01` | `CTR` | [CTR-01_contratto_core_ui.md](./05_contratti/CTR-01_contratto_core_ui.md) | `APPROVED` | `N/A` | `N/A` | Contratto condiviso N:M sui 5 assi (`CMD`, `PRM`, `OUT`, `STA`, `ERR`) |
| `PROC-01` | `PROC` | [PROC-01_build_setup_mt5_e_procedure_emergenza.md](./06_procedure_operative/PROC-01_build_setup_mt5_e_procedure_emergenza.md) | `APPROVED` | `N/A` | `SW_VERIFIED` | Compilazione sequenziale 3 preset MSVC, setup MT5 Dual-Chart e emergenza |
| `PROC-02` | `PROC` | [PROC-02_ottimizzazione_autonoma.md](./06_procedure_operative/PROC-02_ottimizzazione_autonoma.md) | `APPROVED` | `IMPLEMENTED` | `SW_VERIFIED` | Pipeline ottimizzazione genetica C++20, decodifica `.hcc`, OOS e stress test |
| `VER-01` | `VER` | [VER-01_collaudo_integrale_m0_m6_e_benchmark.md](./07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md) | `APPROVED` | `N/A` | `SW_VERIFIED` | Collaudo `97/97` test (`M0-M8 + S1-S7`) Release x64, baseline Debug/ASan, hash bit-identico e benchmark |
| `PLAN-01` | `PLAN` | [PLAN-01_stato_milestone_m0_m6_e_roadmap_fase2.md](./08_piani_e_manuali/PLAN-01_stato_milestone_m0_m6_e_roadmap_fase2.md) | `APPROVED` | `N/A` | `N/A` | Avanzamento M0–M6, piano promozione Demo -> Live e roadmap Fase 2+ |
| `PLAN-02` | `PLAN` | [PLAN-02_catalogo_20_bot_e_piano_sviluppo.md](./08_piani_e_manuali/PLAN-02_catalogo_20_bot_e_piano_sviluppo.md) | `DRAFT` | `N/A` | `N/A` | Catalogo 20 nuovi archetipi bot `IStrategy` (MQL5 Docs, Market non-martingale, Git) e rollout Wave 1–4 post-`ARC-02` |
| `PLAN-03` | `PLAN` | [PLAN-03_piano_sviluppo_scheduler_arc02.md](./08_piani_e_manuali/PLAN-03_piano_sviluppo_scheduler_arc02.md) | `APPROVED` | `N/A` | `N/A` | Piano atomico a 8 milestone (`S0..S7`) completato per lo scheduler `ARC-02` (100% C++20/MQL5, zero Python) |
| `MAN-01` | `MAN` | [MAN-01_manuale_operativo_terminale.md](./08_piani_e_manuali/MAN-01_manuale_operativo_terminale.md) | `APPROVED` | `N/A` | `N/A` | Manuale operativo quotidiano GUI OpenGL e daemon CLI `app_headless.exe` |
| `MAN-02` | `MAN` | [MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md](./08_piani_e_manuali/MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md) | `APPROVED` | `N/A` | `N/A` | Confronto tecnico MetaTrader 5 vs `CPP-TERMINAL` e analisi estensioni sbloccate |

---

## 5. Matrice di Tracciabilità `ALG ↔ CTR ↔ UI ↔ VER ↔ SRC`

| Funzionalità / Dominio | Core / Int (`ALG`/`INT`) | Contratto (`CTR`) | Interfaccia (`UI`) | Verifica / Proc | Moduli Sorgente (`SRC`) |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **Bridge Wire, HMAC & Dual-Chart** | `INT-01`, `INT-02` | `CTR-01` (`CMD-05`, `OUT-06`, `ERR-01..02`) | `UI-01`, `UI-02` | `VER-01`, `PROC-01` | `frame.hpp`, `codec.cpp`, `binary_v2.cpp`, `hmac_auth.cpp`, `tcp_server.cpp`, `BridgeGatewayEA.mq5` |
| **Market Data, Backfill & Indicatori** | `ALG-01` | `CTR-01` (`CMD-06..07`, `PRM-04`, `OUT-02..03`) | `UI-01` | `VER-01` | `market_types.hpp`, `bar_builder.cpp`, `market_data_store.cpp`, `indicators.hpp`, `financial_chart_widget.cpp` |
| **Risk 19-Check, News R19 & Sizing** | `ALG-02` | `CTR-01` (`CMD-01..04/17`, `PRM-08/11`, `ERR-03`) | `UI-01`, `UI-02` | `VER-01` | `risk_manager.cpp`, `news_calendar.cpp`, `position_sizer.hpp`, `ops_hardening_widget.cpp` |
| **Execution 2-Fasi, Reconciler & Replicatore** | `ALG-03` | `CTR-01` (`CMD-08..11`, `OUT-04`, `ERR-04..05`) | `UI-01` | `VER-01` | `order_manager.cpp`, `reconciler.cpp`, `multi_account_replicator.cpp`, `blotter_ticket_widget.cpp` |
| **Strategy SDK, Bot Launcher, Replay L2 e HTML+SVG** | `ALG-04` | `CTR-01` (`CMD-12..15/19..24`, `PRM-05..07/13..14`, `OUT-07`) | `UI-02` | `VER-01` | `strategy_host.cpp`, `strategy_factory.cpp`, `params_loader.cpp`, `ema_atr_breakout.cpp`, `night_owl_mr.cpp`, `micro_scalper.cpp`, `replay_adapter.cpp`, `performance_report.cpp`, `strategy_dock_widget.cpp`, `launch_bot_dialog.cpp` |
| **Dual-DB WAL, Snapshot & Hardening M6** | `ALG-05` | `CTR-01` (`CMD-16/18`, `OUT-01/05/08..10`, `ERR-07..08`) | `UI-01`, `UI-02` | `VER-01`, `PROC-01` | `intent_journal.cpp`, `persistence_writer.cpp`, `snapshot_publisher.cpp`, `alert_service.cpp`, `standby_lease.cpp`, `mt5_supervisor.cpp`, `crash_handler.cpp` |
| **Multi-Agent Scheduler, Capitale & Timeline** | `ARC-02`, `ALG-06` | `CTR-01` (`CMD-26..33`, `PRM-15..23`, `OUT-11..13`, `STA-07..09`, `ERR-09..16`) | `UI-03`, `UI-02` | `VER-01`, `PLAN-03` (`test_s1..s7`) | `scheduler_types.hpp`, `capital_ledger.cpp`, `universe_selector.cpp`, `multi_agent_scheduler.cpp`, `promotion_evaluator.cpp`, `sentiment_service.cpp`, `ai_link_client.cpp`, `agent_timeline_widget.cpp`, `agent_timeline_dock.cpp` |

---

## 6. Precedenza Documentale e Materiale Non Normativo

* La gerarchia di precedenza segue la Sezione 6.3 di [SPEC_GOVERNANCE_STANDARD.md](./00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md): `CTR-01` prevale sui dettagli di confine tra `ALG-*` e `UI-*`; le specifiche di dominio `APPROVED` prevalgono sui documenti di sintesi.
* La specifica monolitica storica pre-migrazione v2.1 è archiviata in [SPEC_v2.1_originale.md](./_bozze/archivio_pre_gov01/SPEC_v2.1_originale.md) e **non ha valore normativo prevalente**.
* I file in `_bozze/` e `_allegati/` non hanno valore normativo.
