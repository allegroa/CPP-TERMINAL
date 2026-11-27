---
document_id: UI-XX
tipo: UI
titolo: <Nome Schermata / Componente Interfaccia>
descrizione: <Sintesi di layout, interazione operatore, rendering e binding verso il core>
versione: "1.0"
stato_doc: DRAFT
stato_implementazione: NOT_STARTED
stato_qualifica: NOT_STARTED
owner: <Responsabile UI/UX>
ultimo_aggiornamento: YYYY-MM-DD
supersedes: null
dipendenze: []
relazioni_core_ui: [ALG-XX]
src_reference: []
---

# <Titolo Schermata / Componente Interfaccia>

## 1. Scopo e Confine Architetturale

<Descrivere il ruolo della vista nel flusso operatore e le modalità d'uso.>

> [!IMPORTANT]
> **Vincolo Tassativo (Zero Logica Core nella UI)**: Questa interfaccia NON DEVE implementare algoritmi di calcolo, accesso diretto a file binari/hardware di acquisizione o logiche di validazione autoritative. Ogni operazione di dominio transita esclusivamente tramite gli ID di contratto esposti da `ALG-XX` (o `CTR-XX`). Il thread GUI NON DEVE mai essere bloccato.

---

## 2. Architettura Visiva e Layout

* **Risoluzione minima e scaling**: <es. 1920x1080, scaling 100%-200%>.
* **Aree funzionali**:
  1. **Header**: identificazione contesto, badge stato, comandi principali.
  2. **Viewport / Area Centrale**: visualizzazione dati/grafici.
  3. **Pannello Controlli / Parametri**: input configurazione e stato.
  4. **Barra Telemetria / Log**: feedback operativo sintetico.

```text
+-------------------------------------------------------+
| A. HEADER: Stato | Azioni Principali                  |
+-----------------------------------+-------------------+
| B. VIEWPORT / CONTENUTO           | C. PANNELLO       |
|    (elastica, latest-only)        |    PARAMETRI      |
+-----------------------------------+-------------------+
| D. LOG / STATO / PROGRESSO                            |
+-------------------------------------------------------+
```

---

## 3. Binding verso Core/Algoritmo

### 3.1 Mappatura Comandi (`CMD`)

| Controllo UI | Etichetta (i18n) | ID Contratto | Payload Inviato | Feedback Immediato |
| :--- | :--- | :--- | :--- | :--- |
| `<btn_Start>` | `<Avvia>` | `IF-ALG-XX-CMD-01` | `<ConfigDTO>` | Disabilita input, mostra spinner/stato |
| `<btn_Stop>` | `<Arresta>` | `IF-ALG-XX-CMD-02` | `—` | Stato visivo "Arresto / Drenaggio" |

### 3.2 Mappatura Parametri (`PRM`)

| Controllo UI | ID Contratto | Validazione Preventiva UI | Sincronizzazione con Core |
| :--- | :--- | :--- | :--- |
| `<spin_Soglia>` | `IF-ALG-XX-PRM-01` | Limiti widget `[0.0 .. 100.0]`, step `0.5` | Invio su conferma; stato rosso se rifiutato da Core |

### 3.3 Rendering Output / Snapshot (`OUT`)

| Componente Grafico | ID Contratto | Politica Consumo UI | Trasformazione Visiva Ammessa |
| :--- | :--- | :--- | :--- |
| `<ViewportCanvas>` | `IF-ALG-XX-OUT-01` | *Latest-only* con throttling a `<30 fps>` | Zoom, pan, LUT/colormap senza alterare il buffer numerico |

### 3.4 Stati e Matrice Abilitazioni (`STA`)

| Stato Core (`ID`) | Badge / Colore UI | Controlli Abilitati | Controlli Disabilitati / Sola Lettura |
| :--- | :--- | :--- | :--- |
| `IF-ALG-XX-STA-01` (`IDLE`) | Neutro / Pronto | `<btn_Start>`, `<spin_Soglia>` | `<btn_Stop>` |
| `IF-ALG-XX-STA-02` (`RUNNING`) | Attivo / Verde | `<btn_Stop>`, controlli zoom/vista | `<btn_Start>`, `<spin_Soglia>` |

### 3.5 Gestione Errori e Notifiche (`ERR`)

| ID Contratto | Presentazione Visiva | Azione Consentita all'Operatore |
| :--- | :--- | :--- |
| `IF-ALG-XX-ERR-01` | Banner inline / evidenziazione campo | Modifica parametro e nuovo invio |
| `IF-ALG-XX-ERR-02` | Dialogo / pannello allarme post-audit | Riconoscimento allarme e apertura log |

---

## 4. Interazione, Ergonomia e Internazionalizzazione

* **Scorciatoie / Accessibilità**: <elenco shortcut tastiera e navigazione focus>.
* **Internazionalizzazione (i18n)**: tutte le stringhe visibili DEVONO passare per il meccanismo di traduzione del framework adottato ed essere aggiornabili in base alla lingua attiva.
* **Resilienza visiva**: il cambio vista, il ridimensionamento o la chiusura temporanea del pannello non interrompono il processo sottostante.

---

## 5. Criteri di Verifica UI (`VER`)

* Verifica matrice abilitazioni su tutte le transizioni di stato simulate.
* Verifica reattività thread GUI sotto carico massimo di snapshot `OUT` (*latest-only*).
* Verifica completezza traduzioni e leggibilità alla risoluzione minima.
* Riferimento piano di verifica: `<VER-XX>`.

---

## 6. Questioni Aperte e Decisioni Rinviate

* <Nessuna questione aperta al momento / elenco punti rinviati.>
