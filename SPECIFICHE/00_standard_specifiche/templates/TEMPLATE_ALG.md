---
document_id: ALG-XX
tipo: ALG
titolo: <Nome Modulo Algoritmico / Core>
descrizione: <Sintesi tecnica dell'algoritmo, modello dati, pipeline e contratto verso la UI>
versione: "1.0"
stato_doc: DRAFT
stato_implementazione: NOT_STARTED
stato_qualifica: NOT_STARTED
owner: <Responsabile Dominio Core>
ultimo_aggiornamento: YYYY-MM-DD
supersedes: null
dipendenze: []
relazioni_core_ui: [UI-XX]
src_reference: []
---

# <Titolo Modulo Algoritmico / Core>

## 1. Scopo e Confini di Responsabilità

<Descrivere l'obiettivo computazionale o di dominio del modulo, i dati in ingresso, i risultati canonici prodotti e il perimetro escluso.>

> [!IMPORTANT]
> **Vincolo Tassativo (Headless & Non-Interferenza)**: Questo modulo DEVE poter essere compilato, eseguito e testato in modalità *headless* senza alcuna dipendenza dalla UI. Nessun dettaglio di layout, rendering o ciclo eventi grafico può influenzare il risultato numerico.

---

## 2. Modello Dati Canonico

| Entità / Tipo | Campi Chiave | Unità / Sistema Riferimento | Vincoli e Invarianti |
| :--- | :--- | :--- | :--- |
| `<InputDTO>` | `<id, timestamp, payload>` | `<es. ms, mm>` | `<Immutabile, validato all'ingresso>` |
| `<OutputDTO>` | `<id, esito, metriche>` | `<es. unità canoniche>` | `<Serializzabile, deterministico>` |

---

## 3. Logica Algoritmica e Macchina a Stati (FSM)

1. **Pre-elaborazione e Validazione**: <regole di validazione autoritative sugli input>.
2. **Elaborazione Principale**: <formule, sequenza step, gestione casi limite / degeneri / valori non finiti>.
3. **Post-elaborazione e Persistenza**: <criteri di validità del risultato e salvataggio atomico>.

```text
IDLE -> RUNNING -> DRAINING -> COMPLETED
                 \-> ERROR / ABORTED
```

---

## 4. Concorrenza, Determinismo e Prestazioni

* **Modello di esecuzione**: <worker dedicato / pool / asincrono>.
* **Determinismo**: a parità di input e configurazione, l'output DEVE essere identico.
* **Budget temporale e memoria**: <latenza target P95/P99, throughput sostenuto, politica di backpressure/coda>.

---

## 5. Contratto di Interfaccia verso UI

> Nota: se questo modulo partecipa a una relazione N:M complessa governata da un file `CTR-XX`, sostituire le tabelle seguenti con il riferimento normativo al `CTR-XX` e mantenere in `relazioni_core_ui` l'ID `CTR-XX`.

### 5.1 Comandi / Trigger (`CMD`: `UI → ALG`)

| ID | Comando | Payload | Precondizione (`STA`) | Semantica & Idempotenza | Esito / Evento |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `IF-ALG-XX-CMD-01` | `<startProcess>` | `<sessionConfig>` | `STA-01 (IDLE)` | Asincrono, non idempotente durante `RUNNING` | Transizione a `RUNNING` o `ERR-01` |
| `IF-ALG-XX-CMD-02` | `<stopProcess>` | `—` | `STA-02 (RUNNING)` | Asincrono, idempotente; avvia drenaggio | Transizione `DRAINING -> IDLE` |

### 5.2 Parametri Configurabili (`PRM`: `UI ↔ ALG`)

| ID | Chiave Canonica | Tipo | Unità | Range / Enum | Default | Validazione Core | Effetto |
| :--- | :--- | :---: | :---: | :--- | :---: | :--- | :--- |
| `IF-ALG-XX-PRM-01` | `<soglia_filtro>` | `float` | `<unità>` | `[0.0 .. 100.0]` | `10.0` | Rifiuta NaN/Inf e fuori range | Runtime / Nuova sessione |

### 5.3 Output / Snapshot Visualizzabili (`OUT`: `ALG → UI`)

| ID | Snapshot / DTO (*Read-Only*) | Semantica Trasferimento | Frequenza / Policy | Unità / Riferimento | Trasformazioni UI Ammesse |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `IF-ALG-XX-OUT-01` | `<ResultSnapshot>` | Copia immutabile *latest-only* | Max `<N> Hz` | `<coordinate canoniche>` | Decimazione e palette solo visive; nessun ricalcolo |

### 5.4 Stati FSM e Regole di Abilitazione (`STA`: `ALG → UI`)

| ID | Stato | Transizioni Ammesse | Controlli UI Abilitati | Controlli UI Disabilitati | Indicatore Avanzamento |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `IF-ALG-XX-STA-01` | `IDLE` | `-> RUNNING` | Avvio, modifica parametri | Arresto, export sessione | `0%` / Pronto |
| `IF-ALG-XX-STA-02` | `RUNNING` | `-> DRAINING, ERROR` | Arresto, cambio vista | Modifica parametri critici | Conteggio elaborati / coda |

### 5.5 Errori, Allarmi e Audit (`ERR`: `ALG → UI`)

| ID | Codice & Severità | Origine | Azione Operatore | Politica Notifica | Persistenza Audit |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `IF-ALG-XX-ERR-01` | `<E_INPUT_INVALID>` (`WARN`) | Validazione ingresso | Correggere parametro/dati | Immediata via segnale stato | Log evento |
| `IF-ALG-XX-ERR-02` | `<E_AUDIT_MISMATCH>` (`ALARM`) | Verifica chiusura | Ispezionare report | Solo dopo completamento audit | Report sessione + log |

---

## 6. Criteri di Verifica (`VER`)

* Test unitari *headless* sui casi nominali, limiti e degeneri (indipendenti dalla UI).
* Test di concorrenza, drenaggio allo stop e integrità persistenza.
* Riferimento piano di verifica: `<VER-XX>`.

---

## 7. Questioni Aperte e Decisioni Rinviate

* <Nessuna questione aperta al momento / elenco punti rinviati.>
