---
document_id: MAN-01
tipo: MAN
titolo: Manuale Operativo Quotidiano Terminale GUI e Daemon Headless
descrizione: Istruzioni d'uso per operatori di CPP-TERMINAL in modalità desktop Qt 6.8.3 e daemon CLI headless, flusso giornaliero, Replay L2 e Kill Switch
versione: "2.2"
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: N/A
owner: Operazioni Trading
ultimo_aggiornamento: 2026-11-24
supersedes: null
dipendenze:
  - ARC-01
  - UI-01
  - UI-02
  - PROC-01
relazioni_core_ui: []
src_reference:
  - README.md
  - config/app.json
  - src/app/main_headless.cpp
  - src/app/main_gui.cpp
---

# Manuale Operativo Terminale GUI e Headless (`MAN-01`)

## 1. Avvio Rapido in Produzione Locale (`release-x64`)

1. Verificare che almeno un'istanza **MetaTrader 5** esegua `BridgeGatewayEA.ex5` su 2 chart (`MODE_DATA` e `MODE_EXEC`, rif. [PROC-01](../06_procedure_operative/PROC-01_build_setup_mt5_e_procedure_emergenza.md)).
2. Avviare una sola istanza di `` `E:\Software\CPP-TERMINAL\build\release-x64\bin\app_gui.exe` `` (oppure `app_headless.exe` per esercizio daemon CLI senza GUI).
3. Alla prima connessione MT5, usare **`COPIA HMAC`** nella Top Bar per trasferire il segreto DPAPI dentro `InpSecret` sui due chart MT5.
4. Verificare nella Top Bar lo stato dei canali (`DATA` + `EXEC`) e il pulsante **Guardrail Live Trading**:
   - Stato default **`○ SOLA LETTURA`** (Ambra): i bot analizzano i dati ed eseguono i calcoli ma non inviano ordini a mercato reale.
   - Per attivare il trading reale: cliccare su **`○ SOLA LETTURA`** e confermare il popup di sicurezza; il pulsante passa a **`● LIVE ATTIVO`** (Verde smeraldo) e sblocca l'invio ordini sia a runtime su `RiskManager` sia salvando `allow_live_trading: true` su `config/app.json`.
   - Per disattivare: ricliccare in qualsiasi momento su **`● LIVE ATTIVO`** per tornare istantaneamente in sola lettura protetta.

---

## 2. Flusso Operativo da Terminale Desktop (`app_gui.exe`)

### 2.1 Monitoraggio & Grafico OpenGL

* **Selezione Rapida Contesto**: cliccare un conto in `Account Manager` o un simbolo in `Market Watch` per aggiornare congiuntamente grafico centrale, `Ticket Ordine` e `SYNC` storico (`250` candele da MT5).
* **Indicatori & Timeframe**: selezionare `S10`, `M1..D1` e combinare `SMA20`, `EMA20`, `EMA50`, `BB`, `VWAP` con sub-chart `RSI 14` / `ATR 14`.
* **Modalità HUD**: regolare lo slider `SFONDO` o attivare `SOLO J.A.R.V.I.S.` per vista tattica; il bottone `RESET LAYOUT` ripristina istantaneamente la griglia `kLayoutVersion = 6`.

### 2.2 Esecuzione Manuale & Gestione Posizioni

* **Preview Drag-and-Drop**: premere **`PREVIEW BUY`** (`Shift+B`) o **`PREVIEW SELL`** (`Shift+S`), trascinare `Entry / SL / TP` direttamente sul grafico OpenGL (con calcolo automatico lotti via `Auto-Sizing %` in `Ticket Ordine`).
* **Verifica Pre-Trade**: premere `OrderCheck` nel Ticket per interrogare il broker (`CHECK_ORDER`/`CALC_MARGIN`/`CALC_PROFIT`) prima di armare l'invio (`ARMED`).
* **Blotter (`0x40000000` Isolato)**: le righe `[CT]` consentono `Modify SL/TP`, `Close 50%`, `Close 100%` e `Cancel`; le righe `[EXT]` (manuali o di altri EA) restano protette in sola lettura.

### 2.3 Control Hub M5/M6 (`STRATEGY / REPLAY` & `OPS / HARDENING M6`)

* **Strategie C++ (`Tab 0`)**: selezionare `EmaAtrStrategy (ID=1)`, modificare i parametri JSON e applicare **`APPLICA HOT-RELOAD`** a caldo; usare **`ESEGUI REPLAY`** (`L0/L1/L2`, `120..500` barre) e **`REPORT HTML`** per ispezionare KPI (`Sharpe`, `Sortino`, `SQN`, `MFE/MAE`, hash `FNV-1a`) prima di premere `ABILITA`.
* **Hardening M6 (`Tab 1`)**: eseguire **`BACKUP WAL`** periodici, caricare/testare finestre **`News R19`**, verificare **`LEASE EPOCH`** o inviare notifiche di prova tramite **`AlertService WinHTTP`**.

---

## 3. Riferimento Comandi `app_headless.exe` & `app_gui.exe`

| Eseguibile & Flag | Uso Operativo |
| :--- | :--- |
| `app_headless.exe --config config/app.json` | Esecuzione daemon headless 24/7 (Qt-free) su console/VPS |
| `app_headless.exe --smoke-test` | Diagnostica rapida Dual-DB WAL + bind socket efimero |
| `app_headless.exe --replay-demo --report-html logs\rep.html` | Backtest deterministico `L2` con export HTML5+SVG e hash `FNV-1a` |
| `app_headless.exe --replay-csv <file> --symbol EURUSD --report-html logs\r.html` | Replay storico `L2` da esportazione CSV tick o barre M1 |
| `app_headless.exe --backup-db <cartella>` | Copia a caldo di `journal.db` e `telemetry.db` senza interrompere il servizio |
| `app_headless.exe --benchmark` | Misura prestazioni locali codec `Binary v2` e motore `Replay L2` |
| `app_gui.exe --capture-ui <file.png> --hub-tab <0\|1\|2>` | Avvio off-screen / cattura screenshot diagnostica GUI su tab specifico |

---

## 4. Questioni Aperte e Decisioni Rinviate

* Valutazione di profili multi-monitor salvati per nome (es. singolo monitor portatile vs postazione 2–3 schermi) in aggiunta all'unico `data/layout.bin`.
