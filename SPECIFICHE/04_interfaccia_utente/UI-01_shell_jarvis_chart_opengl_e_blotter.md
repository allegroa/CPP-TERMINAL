---
document_id: UI-01
tipo: UI
titolo: Shell J.A.R.V.I.S., FinancialChart OpenGL, Accounts, Blotter e Log
descrizione: Interfaccia desktop principale Qt 6.8.3 in tema olografico nero/blu elettrico, backdrop 6 anelli animato, grafico GPU OpenGL con order-entry drag-and-drop e modelli virtualizzati
versione: "2.3"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: UI Desktop Qt6
ultimo_aggiornamento: 2026-11-27
supersedes: "UI-01 v2.2"
dipendenze:
  - ARC-01
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - resources/jarvis_theme.qss
  - resources/resources.qrc
  - src/ui/main_window.hpp
  - src/ui/main_window.cpp
  - src/ui/jarvis_backdrop_widget.hpp
  - src/ui/jarvis_backdrop_widget.cpp
  - src/ui/hud_frame.hpp
  - src/ui/hud_frame.cpp
  - src/ui/financial_chart_widget.hpp
  - src/ui/financial_chart_widget.cpp
  - src/ui/blotter_ticket_widget.hpp
  - src/ui/blotter_ticket_widget.cpp
  - src/ui/latency_histogram_widget.hpp
  - src/ui/latency_histogram_widget.cpp
  - src/ui/models/accounts_model.hpp
  - src/ui/models/accounts_model.cpp
  - src/ui/accounts_manager_dialog.hpp
  - src/ui/accounts_manager_dialog.cpp
  - src/ui/models/blotter_model.hpp
  - src/ui/models/blotter_model.cpp
  - src/ui/models/log_model.hpp
  - src/ui/models/log_model.cpp
---

# Shell J.A.R.V.I.S., Grafico OpenGL, Blotter e Log (`UI-01`)

## 1. Scopo e Confine Architetturale

Questa specifica definisce l'ambiente grafico primario di `app_gui.exe` (100% C++20 su `Qt 6.8.3` Widgets + `QOpenGLWidget`), inclusi il design system HUD **J.A.R.V.I.S.**, il workspace dockabile persistente e il binding stretto verso il contratto [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md).

> [!IMPORTANT]
> **Vincolo Tassativo (Zero Logica Core nella UI)**:
> 1. La UI NON DEVE mai eseguire calcoli autoritativi di rischio, allocare `client_order_id`, scrivere direttamente su `journal.db`/`telemetry.db` o toccare posizioni esterne a `0x40000000`.
> 2. Ogni callback asincrona proveniente da thread di rete DEVE rientrare sul main thread Qt tramite `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.
> 3. Nei titoli di `QDockWidget` e `QTabWidget` è vietato usare `&` singolo non escapato (Qt lo interpreta come scorciatoia mnemonica sopprimendone la visualizzazione).

---

## 2. Design System HUD "J.A.R.V.I.S." e Layout Workspace

### 2.1 Palette Cromatica e Stile (`resources/jarvis_theme.qss`)

| Elemento Visivo | Specifica Grafica Implementata |
| :--- | :--- |
| **Sfondo Base (`QMainWindow`)** | Nero/Ossidiana (`#020408`) con gradiente radiale blu notte profondo (`#050E1E -> #091E3A`) |
| **Accenti Primari** | Blu elettrico `#0088FF`, Ciano primario `#00E5FF`, Highlight `#33F6FF` |
| **Pannelli (`HudFrame`)** | Vetro scuro traslucido `rgba(4, 12, 24, 205)`, bordo HUD e **corner brackets luminescenti** |
| **Stati Operativi** | `READY` `#00E5FF` · `PROFIT` `#00FFAA` · `DEGRADED` Ambra `#FFB000` · `LOSS / KILL` Rosso `#FF2244` |
| **Finestra & Layout** | Dimensione iniziale `1640x960`, `DockNestingEnabled`, persistenza `` `data/layout.bin` `` con **`kLayoutVersion = 7`** (con `AgentTimelineDock` in area inferiore tabbed con blotter, vedere [UI-03](./UI-03_agent_timeline_dock.md)) |

### 2.2 Disposizione dei Pannelli (`MainWindow`)

```text
+---------------------------------------------------------------------------------------------------+
| TOP BAR: CPP-TERMINAL // J.A.R.V.I.S. | BRIDGE | 127.0.0.1:26500 | DD% | M6 READY | NEWS R19: N   |
|          HUD Combo | SFONDO Slider | RESET LAYOUT | COPIA HMAC | LIVE TOGGLE | PAUSA | KILL SWITCH|
+---------------------+---------------------------------------------------+-------------------------+
| ACCOUNT MANAGER     | CHART TOOLBAR (2 micro-righe: SIMBOLO, S10..D1,   | CONTROL HUB M5/M6 (UI-02)|
| (AccountsModel)     | SYNC, SOLO JARVIS | SMA20 EMA20 EMA50 BB VWAP |   | Tab 0: STRATEGY / REPLAY|
+---------------------+ RSI/ATR | PREVIEW BUY / PREVIEW SELL / CLEAR)     | Tab 1: OPS / HARDENING  |
| MARKET WATCH        | FINANCIAL CHART WIDGET (QOpenGLWidget +           | Tab 2: TELEMETRIA ENGINE|
| (Live Ticks)        | Backdrop J.A.R.V.I.S. 6 Anelli + Drag Order-Entry)| (Width 445px no-clip)   |
+---------------------+-----------------------------+---------------------+-------------------------+
| BLOTTER / TICKET ORDINI (BlotterModel +           | LOG CONSOLE (LogModel 20k virtualizzato +      |
| Auto-Sizing % + PreCheck + ARMED Submit)          | Filtro Regex + Export) | ISTOGRAMMA RTT p50/p99|
+---------------------------------------------------+-----------------------------------------------+
```

---

## 3. Componenti Principali (`FinancialChartWidget`, Modelli & Dock)

### 3.1 `JarvisBackdropWidget` & `FinancialChartWidget` (`QOpenGLWidget`)

* **Sfondo Olografico 6 Anelli (`paint_jarvis_scene`)**: 6 anelli concentrici rotanti CW/CCW con tacche `360°`, auto-fit del testo `"J.A.R.V.I.S."` via `QFontMetricsF` sul raggio interno `r1` e opacità regolabile dallo slider Top Bar. Integrato nello stesso `QOpenGLWidget` del grafico per evitare conflitti di stacking OpenGL, saltando il redraw se `!isVisible()`.
* **Rendering OHLCV & Culling GPU**: decimazione min/max per pixel-colonna sull'intervallo visibile, candele, linee `Bid`/`Ask` + badge `SPREAD`, pan/zoom/crosshair e bottone `SOLO J.A.R.V.I.S.` per nascondere temporaneamente i prezzi.
* **Indicatori & Overlay**: `SMA20`, `EMA20`, `EMA50`, `BB`, `VWAP`, sub-chart selettivo `RSI(14) / ATR(14) / SUB OFF`, overlay posizioni con tag `[CT]` (gestite) vs `[EXT]` (esterne).
* **Order-Entry Visivo Drag-and-Drop**: linee trascinabili `Entry / SL / TP` sincronizzate bidirezionalmente (`previewLevelsChanged` <-> `set_order_preview`) con `BlotterTicketWidget` + scorciatoie `Shift+B` (Preview Buy), `Shift+S` (Preview Sell), `Esc` (Clear).

### 3.2 `AccountsModel`, `MarketWatch`, `BlotterTicketWidget`, `LogModel` e Istogramma RTT

* **`AccountsDock` (`AccountsModel` + `AccountsManagerDialog`)**: `QTableView` virtualizzata con colonne `Stretch` + `ResizeToContents` (stato `DATA/EXEC`, `LIVE`/`DEMO`, `margin_mode`, RTT `p50/p99`, Balance, Equity, Margin %, toggle trading manuale per account) + pulsante **`GESTISCI CONTI`** e doppio click su riga per aggiungere, modificare o eliminare conti MT5 (`config/app.json`) con propagazione a caldo su `Mt5TcpServer`, `SessionRegistry` e `RiskManager`.
* **`MarketWatchDock`**: tabella live con colori uptick/downtick e click-to-select su simbolo.
* **`BlotterTicketWidget`**: 2 tab (`Blotter` su `BlotterModel` + `BlotterFilterProxyModel` con checkbox solo `0x40000000`, `Modify`, `Close 50%`, `Close 100%`, `Cancel`, `Riconcilia`; `Ticket Ordine` con `Auto-Sizing %`, `OrderCheck` MT5 e toggle sicurezza `ARMED` obbligatorio prima del submit).
* **`LogModel` + `LatencyHistogramWidget`**: modello virtualizzato fino a `20.000` righe (`snapshot_since`), `LogFilterProxyModel` per livello/testo/regex, checkbox `Auto-scroll`, export CSV/TXT, e istogramma grafico RTT su 8 bucket con indicatori `p50/p99`.

---

## 4. Binding verso Core/Algoritmo

Tutti i controlli di `UI-01` sono vincolati esclusivamente agli ID definiti in [CTR-01](../05_contratti/CTR-01_contratto_core_ui.md):

| Area `UI-01` | Controllo / Vista | ID Contratto (`CTR-01`) |
| :--- | :--- | :--- |
| **Top Bar Risk & Shell** | `KILL SWITCH`, `RESET KS`, `PAUSA`, `LIVE TOGGLE (○ SOLA LETTURA / ● LIVE ATTIVO)`, `COPIA HMAC`, `RESET LAYOUT` | `CTR-01-CMD-01..05`, `CTR-01-OUT-01`, `CTR-01-STA-01..06` |
| **Top Bar Badge & HUD** | `status_badge_`, `dd_badge_`, `news_badge_`, `HUD Combo`, `SFONDO Slider` | `CTR-01-PRM-02..03`, `CTR-01-OUT-01`, `CTR-01-OUT-10` |
| **Account Manager & Market Watch** | `AccountsModel`, checkbox trading account, pulsante `GESTISCI CONTI` (doppio click), `MarketWatch` click | `CTR-01-CMD-04`, `CTR-01-CMD-07`, `CTR-01-CMD-25`, `CTR-01-OUT-01..02` |
| **Chart Toolbar & OpenGL** | `Symbol`, `S10..D1`, `SYNC`, `SMA20/EMA/BB/VWAP`, `RSI/ATR`, `PREVIEW` | `CTR-01-CMD-06..07`, `CTR-01-PRM-04`, `CTR-01-OUT-03` |
| **Blotter & Ticket Ordini** | Filtri proxy, `Modify/Close/Cancel`, `Riconcilia`, `PreCheck`, `ARMED Submit` | `CTR-01-CMD-08..11`, `CTR-01-PRM-08..09`, `CTR-01-OUT-04`, `CTR-01-ERR-03..05` |
| **Log Console & Istogramma RTT** | `LogModel` (`snapshot_since`), `LogFilterProxyModel`, `LatencyHistogramWidget` | `CTR-01-PRM-10`, `CTR-01-OUT-05..06`, `CTR-01-ERR-01..02` |

---

## 5. Criteri di Verifica (`VER`)

* Verifica rendering `--smoke-test` e cattura reale `--capture-ui` (finestra `1640x960` OpenGL, zero clipping, `APP_GUI_RUNNING=0` pulito dopo test).
* Verifica modelli e core thread-safe in `test_m4_ui_core.cpp` (vedi [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md)).

---

## 6. Questioni Aperte e Decisioni Rinviate

* Introduzione eventuale di finestre Chart multi-istanza staccabili su monitor secondari condividenti il medesimo `UiSnapshot` tramite `SnapshotPublisher`.
