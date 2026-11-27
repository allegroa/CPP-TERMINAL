---
document_id: PROC-02
tipo: PROC
titolo: Procedura Operativa di Ottimizzazione Autonoma C++20
descrizione: Pipeline di calibrazione parametri multi-thread con app_optimizer.exe, decodifica nativa .hcc Tickmill, validazione OOS e stress testing anti-overfitting
versione: "1.0"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: Quantitative Research & Core Team
ultimo_aggiornamento: 2026-11-26
supersedes: null
dipendenze:
  - ARC-01
  - ALG-04
relazioni_core_ui: []
src_reference:
  - tools/app_optimizer/main_optimizer.cpp
  - src/core/replay_adapter.cpp
---

# PROC-02: Procedura Operativa di Ottimizzazione Autonoma C++20 (`CPP-TERMINAL`)

## 1. Obiettivo e Architettura (100% C++20, Zero Python)
La pipeline di ottimizzazione sfrutta direttamente `cpp_terminal_core` tramite l'eseguibile multi-thread `app_optimizer.exe` e il simulatore deterministico `ReplayAdapter` (`L2_BrokerConstraints` con Fast Path), garantendo parità 1:1 con l'esecuzione live e prevenzione sistematica dell'overfitting.

---

## 2. Acquisizione Dati Storici Tickmill Reali (100% Autonoma, Zero Spawn MT5)
`app_optimizer.exe` legge direttamente in C++20 i dati storici M1 reali con `spread_pts` per barra senza avviare istanze MT5 né usare Python:
- **Sorgente Primaria — Decoder Nativo `.hcc` (v502)**: `ReplayAdapter::load_mt5_hcc_files_as_ticks` decodifica direttamente i file binari MT5 (`%APPDATA%\MetaQuotes\Terminal\*\bases\*\history\<SYMBOL>\*.hcc`, record non compressi da `60` byte a offset blocco `+189`, `bar_count` a `+84`, `magic=502`), riordina cronologicamente i blocchi e converte ogni M1 in 4 tick sintetici con lo spread reale per barra.
- **Auto-Discovery & Anti-Mix (`main_optimizer.cpp`)**: seleziona per ogni anno nella finestra `--history-days` i file leggibili (saltando silenziosamente eventuali `.hcc` dell'anno corrente bloccati in scrittura da MT5 Live) secondo priorità `TickmillEU-Live` > `TickmillEU-Demo` > `Tickmill*` > altri broker. Se è presente almeno un file Tickmill, i broker non-Tickmill vengono esclusi per prevenire buchi/disallineamenti di quotazione.
- **Fallback CSV / Bridge**: se presente in `E:\Software\CPP-TERMINAL\data\history\<SYMBOL>_M1.csv` o `FILE_COMMON\cpp_history\` un CSV non scaduto (`--max-history-age-hours`, default `24h`), lo utilizza prioritariamente; solo in assenza sia di CSV sia di `.hcc` (e senza `--no-auto-fetch`), invia richiesta `MODE_DATA` via `FILE_COMMON\cpp_history\export_request.txt` a `BridgeGatewayEA` (timeout `5s`). Le `SymbolSpec` reali vengono lette da `E:\Software\CPP-TERMINAL\data\telemetry.db`.

---

## 3. Pipeline di Ottimizzazione e Validazione (`--mode auto`)
L'esecuzione avviene su tutti i core logici della CPU su una copia immutabile in RAM dello storico:

| Fase | Operazione | Criteri / Output |
| :--- | :--- | :--- |
| **Split Temporale** | 70% In-Sample (IS) / 30% Out-Of-Sample (OOS) | Pre-warm indicatori (`350` barre chiuse prima di `from_msc`) |
| **Fase 1 — Coarse** | Algoritmo Genetico (pop 80, gen 15, max 1200 evals) su IS | `phase1_results.csv` + filtro vincoli di dominio (`be < tp`) |
| **Plateau Analysis** | Calcolo stabilità nell'intorno parametrico (`plateau_score`) | Premia cluster robusti su vicini normalizzati; scarta picchi isolati |
| **Fase 2 — Fine** | Raffinamento genetico (`±1` step coarse, passo dimezzato) | `phase2_results.csv` attorno al centroide Plateau |
| **Fase 3A — OOS** | Simulazione completa sul 30% mai visto (`collect_deals=true`) | `oos_report.html` (equity SVG) + `summary.json` |
| **Fase 3B — Stress** | `+3 pt` extra spread, `+3 pt` slippage, `100 ms` latenza (3 seed) | Verifica tenuta in condizioni di mercato degradate |
| **Fase 3C — Walk-Fwd** | Verifica stabilità su 3 finestre temporali rolling | Controllo degrado tra regimi di volatilità |
| **Gate Promozione** | `OOS PF >= 1.25`, `OOS MaxDD <= 12%`, `OOS/IS >= 0.65`, `Stress PF >= 1.10` | Se `PROMOTED`: staging in `config/candidates/` (mai modifica live automatica) |

---

## 4. Comandi Operativi

### Ottimizzazione Rapida (Batch)
```bat
cd /d E:\Software\CPP-TERMINAL
OTTIMIZZA_BOT.bat micro_scalper EURUSD M5
OTTIMIZZA_BOT.bat micro_scalper XAUUSD M5
```

### Ottimizzazione CLI Avanzata
```bat
E:\Software\CPP-TERMINAL\build\release-x64\bin\app_optimizer.exe ^
  --strategy micro_scalper --symbol EURUSD --tf M5 --mode auto ^
  --balance 1200 --leverage 30 --commission 6.0 ^
  --config E:\Software\CPP-TERMINAL\config\app.json
```

### Validazione Singola / Stress Test Puntuale (`app_headless`)
```bat
E:\Software\CPP-TERMINAL\build\release-x64\bin\app_headless.exe ^
  --replay-csv "%APPDATA%\MetaQuotes\Terminal\Common\Files\cpp_history\EURUSD_M1.csv" ^
  --replay-strategy micro_scalper --symbol EURUSD --tf M5 ^
  --params-file E:\Software\CPP-TERMINAL\config\candidates\micro_scalper_EURUSD_candidate.json ^
  --from 2026-06-01 --balance 1200 --commission 6.0 --extra-spread 2.0 --slippage 2.0 ^
  --report-html E:\Software\CPP-TERMINAL\data\optimizations\check_oos.html
```

---

## 5. Artefatti Generati
Ogni run crea una cartella timestamped in `E:\Software\CPP-TERMINAL\data\optimizations\<strategy>_<symbol>_<timestamp>\`:
- `phase1_results.csv`, `phase2_results.csv`: tabelle complete ordinate per `plateau_score`.
- `winner_params.json` e `winner_params.set`: parametri vincitori pronti sia per `CPP-TERMINAL` che per MT5.
- `summary.json`: metriche IS, OOS, Stress, Walk-Forward e confronto Baseline Live.
- `oos_report.html`: report visivo standalone con curva equity SVG.
- Se `PROMOTED`: copia staged in `E:\Software\CPP-TERMINAL\config\candidates\<strategy>_<symbol>_candidate.json` (caricabile in `CPP-TERMINAL` via pulsante **CARICA (.set/.json)** -> **HOT-RELOAD JSON**).
