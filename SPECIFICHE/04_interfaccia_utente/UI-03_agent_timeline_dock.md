---
document_id: UI-03
tipo: UI
titolo: AgentTimelineDock e AgentTimelineWidget OpenGL (Timeline Multi-Bot Ordinata per Efficienza)
descrizione: Pannello dockabile Qt 6.8.3 con timeline scorrevole OpenGL multi-corsia per 100+ bot, ordinamento di default per efficienza decrescente, segmenti P&L, barra cap valuta G8, badge nodi AI e azioni operatore vincolate a CTR-01.
versione: "1.1"
stato_doc: APPROVED
stato_implementazione: IMPLEMENTED
stato_qualifica: SW_VERIFIED
owner: UI Desktop Qt6
ultimo_aggiornamento: 2026-11-27
supersedes: "UI-03 v1.0"
dipendenze:
  - ARC-02
  - UI-01
  - UI-02
  - CTR-01
relazioni_core_ui:
  - CTR-01
src_reference:
  - src/ui/agent_timeline_widget.hpp
  - src/ui/agent_timeline_widget.cpp
  - src/ui/agent_timeline_dock.hpp
  - src/ui/agent_timeline_dock.cpp
  - src/ui/main_window.cpp
  - src/core/ui_snapshot.hpp
  - resources/jarvis_theme.qss
---

# AgentTimelineDock e AgentTimelineWidget OpenGL (`UI-03`)

## 1. Scopo e Confine Architetturale

`AgentTimelineDock` visualizza l'operatività storica e live di tutti i bot orchestrati da `MultiAgentScheduler` ([ALG-06](../03_algoritmi_core/ALG-06_multi_scheduled_agent_scheduler.md)): una corsia per bot, segmenti di trade con P&L netto, stati di attesa/sospensione, capitale `C_i`, rank di efficienza e saturazione del capitale per valuta G8.

> [!IMPORTANT]
> **Vincoli Tassativi**:
> 1. **Zero Logica Core nella UI**: la vista NON DEVE calcolare `efficiency_score`, `efficiency_rank`, `C_i`, esposizioni o esiti del Promotion Gate; legge esclusivamente `CTR-01-OUT-11..13` e invia solo `CTR-01-CMD-*`.
> 2. **Ordinamento di Default per Efficienza (D14)**: le righe DEVONO essere ordinate per `efficiency_rank` fornito dal Core (bot più efficienti in alto, meno efficienti in basso; `NO_DATA` e `QUARANTINED/RETIRED` in coda).
> 3. **Thread GUI Mai Bloccato**: rendering a `20-30 Hz` da snapshot *latest-only*; query storiche (`CMD-30`) asincrone con rientro tramite `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.
> 4. **Titoli Dock/Tab** senza carattere `&` singolo (vincolo [UI-01](./UI-01_shell_jarvis_chart_opengl_e_blotter.md)).

---

## 2. Architettura Visiva e Layout

* **Posizionamento (D21)**: `QDockWidget` `AgentTimelineDock` (titolo `"AGENT TIMELINE — SCHEDULER"`) in area inferiore/centrale di `MainWindow`, ridimensionabile, staccabile (`floating`) su monitor secondario; layout salvato con `kLayoutVersion = 7`.
* **Tema**: HUD J.A.R.V.I.S. (`#020408` sfondo, `#00E5FF` accento, `#00FFAA` profitto, `#FF2244` perdita, `#FFB000` ambra).
* **Risoluzione minima**: `1640x960` (finestra), dock minimo `900x260 px`.

```text
+------------------------------------------------------------------------------------------------------------+
| A. HEADER: POOL [DEMO|LIVE] | SLOT 37/100 | CAPITALE 37.420€/100.000€ | ATT 37 WAIT 45 SOSP 0 | P&L 4h     |
|    ZOOM [15m][1h][4h*][12h][24h][7d] | ● LIVE FOLLOW | FILTRO [Tutti|Live|Demo|Attivi]                    |
|    ORDINA [Efficienza*|P&L|Simbolo|Stato|ID] | GRUPPO [Nessuno*|Simbolo|Stato] | AA-LT ● | SENT EUR +0.32  |
+------------------------------------------------------------------------------------------------------------+
| B. BARRA CAP VALUTA G8: EUR L 11.2k/15k | USD S 14.8k/15k | GBP L 6.1k/15k | ... (ambra >80%, rosso 100%)  |
+--------------------------+---------------------------------------------------------------+-----+------------+
| C. COLONNA SX (~230 px)  | D. TIMELINE OPENGL (asse X = tempo server, scorre <- sx)      | NOW | E. DX      |
| #1 [D] #104 EURGBP KR ACT|  ----░░░░░███████(+2.33€)███████░░░░░-----------------------   |     | +2.33€ 1W  |
| #2 [D] #101 EURUSD NO WAI|  ------░░░░░░░░░░░░░░░░░░░░░░░░------████(~+0.45€)█         |     | +0.45€ 22/30|
| ...                      |  (virtualizzazione righe, banda ambra = capitale/cap saturo) |     |            |
| -- [D] #131 USDJPY MS QUA|  -█████(-0.82€)█████░░░░░░░░░░░░░░░░░░░░░░░░░░░░-----------  |     | -0.82€ 1L  |
+--------------------------+---------------------------------------------------------------+-----+------------+
```

---

## 3. Regole di Rendering e Interazione

### 3.1 Righe, Ordinamento e Colonne Fisse

| Elemento | Specifica |
| :--- | :--- |
| **Ordinamento `Efficienza*` (default)** | Ordine per `(bucket asc, efficiency_rank asc)` letto da `OUT-11`; le righe in bucket `NO_DATA` mostrano rank `--`, quelle `QUARANTINED/RETIRED` sono in coda con testo attenuato. |
| **Anti-Jitter** | La UI riordina solo quando cambia `rank_epoch` in `OUT-11` (incrementato dal Core a ogni ricalcolo); durante hover, drag o menu contestuale aperto il riordino è differito fino al rilascio dell'interazione. |
| **Ordinamenti Alternativi** | `P&L` (P&L netto finestra desc), `Simbolo`, `Stato`, `ID`: puro riordino visivo dei dati `OUT-11/12`, senza nuovi calcoli di dominio. |
| **Raggruppamento** | `Nessuno` (default), `Simbolo`, `Stato`; dentro ogni gruppo vale l'ordinamento selezionato. |
| **Colonna Sinistra (`~230 px`)** | Rank `#N`, badge `[L]/[D]`, `#strategy_id`, simbolo, sigla strategia, pill stato (`ACT`, `WAI`, `SUS`, `COO`, `QUA`, `PRO`, `WUP`, `LCK`, `PAU`), `C_i` e micro-barra `efficiency_score` (`-125..100`). |
| **Colonna Destra (`~125 px`)** | P&L netto finestra, trade / W-L, micro-barra verso Promotion Gate (`22/30`) per bot `DEMO_PROBATION`. |
| **Virtualizzazione** | Rendering delle sole righe visibili + `5` di buffer; altezza riga `22 px`; scroll fluido con `100+` bot. |

### 3.2 Asse Temporale e Segmenti

| Elemento | Specifica |
| :--- | :--- |
| **Asse X** | Tempo server (`server_time_msc` via `ClockSync`); con `LIVE FOLLOW` il bordo `NOW` avanza; drag orizzontale disattiva `LIVE FOLLOW`. |
| **`ArmedWaiting`** | Linea continua `1 px` `rgba(0,136,255,0.35)`. |
| **`SuspendedNoSlot`** | Linea tratteggiata `1 px` `rgba(255,176,0,0.35)` + banda di sfondo `rgba(255,176,0,0.05)`. |
| **`ActiveInTrade`** | Segmento `5 px` con glow, `#00FFAA` se `net_pnl >= 0`, `#FF2244` se `< 0`; bordo pulsante se aperto; marker `▲/▼` all'ingresso. |
| **Etichetta P&L** | Monospace (`+2.33 €`, aperto `~+0.45 €`); nascosta/micro-badge se segmento `< 48 px`; con `> 60` righe visibili solo per segmenti `>= 64 px` o in hover. |
| **Batch GPU** | Un VBO per tipologia (linee attesa, tratteggi, segmenti, glow) ricostruito solo su cambio dati/viewport; testo etichette con cache glifi `QStaticText`. |

### 3.3 Interazioni Operatore

* **Pan & Zoom**: rotella e selettori `15m..7d`; cambio finestra oltre i segmenti in memoria invia `CMD-30` (asincrono).
* **Crosshair & Tooltip**: bot, simbolo, direzione, lotti, open/close, entry/exit, durata, lordo, commissioni+swap, netto, `C_i` all'apertura, motivo chiusura o motivo sospensione (`Capitale 99.4k/100k`, `Cap USD SHORT 15k/15k`, `Conto non hedging`).
* **Click-to-Inspect**: click su segmento/riga invia `CMD-31` (sincronizza `FinancialChartWidget` su simbolo, TF e intervallo).
* **Menu Contestuale**: `Pausa / Riprendi`, `Quarantena`, `Reset Capitale` (`CMD-28`), `Promuovi a Live` (`CMD-27`, solo `PROMOTION_READY`, doppia conferma), `Forza Riconciliazione Lease` (`CMD-29`), `Chiudi Posizione` (`CTR-01-CMD-21`), `Sentiment ON/OFF` (`CMD-32`).

---

## 4. Binding verso Core/Algoritmo

### 4.1 Comandi (`CMD`)

| Controllo UI | ID Contratto | Payload | Feedback Immediato |
| :--- | :--- | :--- | :--- |
| Dialog `PARAMETRI SCHEDULER` (header) | `CTR-01-CMD-26` | `PRM-15..19`, `PRM-23` | Banner esito / `ERR-06` se invalido |
| Menu `Promuovi a Live` | `CTR-01-CMD-27` | `strategy_id`, account Live | Doppia conferma; disabilitato se `R02_LIVE_LOCK` |
| Menu `Pausa/Riprendi/Quarantena/Reset Capitale` | `CTR-01-CMD-28` | `strategy_id`, azione | Pill stato aggiornata al frame successivo |
| Menu `Forza Riconciliazione Lease` | `CTR-01-CMD-29` | `strategy_id` | Pill `LCK` fino a esito |
| Zoom/Pan oltre buffer | `CTR-01-CMD-30` | `pool`, `from_msc`, `to_msc` | Spinner sottile in header |
| Click segmento/riga | `CTR-01-CMD-31` | `strategy_id`, `segment_id` | Evidenziazione riga + chart sincronizzato |
| Menu `Sentiment ON/OFF` | `CTR-01-CMD-32` | `strategy_id` o `pool`, `bool` | Badge `SENT` attenuato se OFF |
| Chiudi Posizione | `CTR-01-CMD-21` | `strategy_id` | Conferma utente |

### 4.2 Parametri (`PRM`)

| Controllo UI | ID Contratto | Validazione Preventiva UI | Sincronizzazione |
| :--- | :--- | :--- | :--- |
| `ZOOM`, `LIVE FOLLOW`, `FILTRO`, `ORDINA`, `GRUPPO` | `CTR-01-PRM-20` | Enum chiusi | Locale UI, persistito con layout |
| Dialog parametri scheduler | `CTR-01-PRM-15..19`, `PRM-23` | Range da `CTR-01` | Inviati con `CMD-26`; Core autoritativo |
| Dialog cluster / sentiment | `CTR-01-PRM-21..22` | Host in formato IPv4 LAN privata | Inviati con `CMD-26` |

### 4.3 Output (`OUT`)

| Componente | ID Contratto | Politica di Consumo |
| :--- | :--- | :--- |
| Header pool, colonna sx/dx, ordinamento | `CTR-01-OUT-11` | *Latest-only* `25 Hz`; riordino solo su variazione `rank_epoch` |
| Segmenti timeline | `CTR-01-OUT-12` | Delta live + risposta asincrona `CMD-30` |
| Badge `AA-LT` e `SENT` | `CTR-01-OUT-13` | *Latest-only* |

### 4.4 Stati (`STA`)

| Stato Core | Presentazione | Controlli Vincolati |
| :--- | :--- | :--- |
| `CTR-01-STA-07` (`SCHEDULER_CAPITAL_FULL`) | Contatore `CAPITALE` ambra + bande ambra | Nessun controllo disabilitato (solo informativo) |
| `CTR-01-STA-08` (`AGENT_PROMOTION_PENDING`) | Pill `PRO` pulsante + contatore header | Abilita `Promuovi a Live` sui bot interessati |
| `CTR-01-STA-09` (`AI_NODE_DEGRADED`) | Badge `AA-LT` ambra/rosso | `Sentiment ON/OFF` resta disponibile |
| `CTR-01-STA-05/06` (Pausa / Kill Switch) | Overlay header | `Riprendi`, `Promuovi` disabilitati |

### 4.5 Errori (`ERR`)

| ID Contratto | Presentazione Visiva | Azione Operatore |
| :--- | :--- | :--- |
| `CTR-01-ERR-09`, `ERR-14` | Tooltip motivo sospensione sulla corsia | Nessuna (informativo) |
| `CTR-01-ERR-10`, `ERR-15` | Riga in coda con pill `QUA` rossa + log `ALARM` | Analisi, `Reset Capitale` o `Riprendi` |
| `CTR-01-ERR-11` | Toast `WARN` | Attendere nuovi trade |
| `CTR-01-ERR-12`, `ERR-13` | Badge `AA-LT` rosso / `SENT` grigio `STALE` | Verificare nodo `AA-LT` |
| `CTR-01-ERR-16` | Banner rosso header `CONTO DEMO NON HEDGING` | Cambiare conto Demo in modalità hedging |

---

## 5. Coerenza con `UI-02` e Internazionalizzazione

* La tabella bot di `StrategyDockWidget` ([UI-02](./UI-02_control_hub_strategy_e_ops_m6.md)) DEVE adottare lo stesso ordinamento di default `Efficienza*` per le righe con `strategy_id` nel range `101..399`, leggendo `efficiency_rank` da `OUT-11` (adeguamento implementativo in `S7`).
* Tutte le stringhe visibili passano per `tr()`; formati numerici con locale `it_IT` per separatori migliaia e decimali.

---

## 6. Criteri di Verifica UI (`VER`)

* `test_s7_timeline_ui`: ordinamento coerente con `efficiency_rank` e bucket, assenza di riordino su soli tick floating, riordino differito durante interazione.
* `app_gui.exe --capture-ui`: `>= 60 FPS` con `100` bot e `20.000` segmenti in finestra `7d`, zero clipping a `1640x960`.
* Matrice abilitazioni `STA-05..09` su transizioni simulate.

---

## 7. Questioni Aperte e Decisioni Rinviate

* Nessuna questione aperta bloccante.
