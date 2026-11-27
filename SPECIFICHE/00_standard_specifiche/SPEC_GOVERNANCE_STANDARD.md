---
document_id: GOV-01
tipo: GOV
titolo: Standard di Governance e Organizzazione delle Specifiche Tecniche
descrizione: Regolamento riutilizzabile per strutturare specifiche modulari con separazione Core/Algoritmo e Interfaccia Grafica e contratto di relazione esplicito
versione: 1.1
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: N/A
owner: Architettura Software
ultimo_aggiornamento: 2026-11-24
supersedes: null
dipendenze: []
relazioni_core_ui: []
src_reference: []
---

# Standard di Governance e Organizzazione delle Specifiche Tecniche

## 1. Scopo, Ambito e Principi Fondamentali

Questo standard definisce le regole normative per strutturare, redigere, collegare e validare le specifiche tecniche di un progetto software o hardware/software, indipendentemente dal linguaggio, dal framework grafico o dal dominio applicativo.

I principi cardine sono quattro:

1. **Organizzazione per tipologia funzionale**: ogni documento appartiene a una sola categoria funzionale primaria (`ARC`, `INT`, `ALG`, `UI`, `CTR`, `PROC`, `VER`, `PLAN`, `MAN`, `GOV`).
2. **Separazione netta `ALG` ↔ `UI`**: la logica algoritmica, di dominio, I/O e concorrenza (`ALG`) è rigorosamente disaccoppiata dalla presentazione, dal layout e dall'interazione operatore (`UI`).
3. **Contratto di relazione essenziale esplicito**: la dipendenza tra `ALG` e `UI` non è implicita né lasciata all'interpretazione del codice; è formalizzata su 5 assi obbligatori (`CMD`, `PRM`, `OUT`, `STA`, `ERR`) con tracciabilità bidirezionale.
4. **Distinzione tra stato documentale, implementazione e qualifica**: un documento approvato non implica codice implementato, e codice implementato non implica sistema verificato o qualificato.

---

## 2. Linguaggio Normativo e Regole di Redazione

### 2.1 Parole chiave normative

| Termine | Significato vincolante |
| :--- | :--- |
| **DEVE / DEVONO** | Requisito obbligatorio assoluto. La violazione invalida la conformità. |
| **NON DEVE / NON DEVONO** | Comportamento o accoppiamento esplicitamente vietato. |
| **DOVREBBE / DOVREBBERO** | Scelta fortemente raccomandata; eventuali deroghe DEVONO essere motivate nel documento. |
| **PUÒ / POSSONO** | Comportamento opzionale o variante ammessa. |

### 2.2 Isolamento dei vincoli, questioni aperte e link

* **Vincoli Tassativi (Invarianti)**: le regole non negoziabili (sicurezza, tolleranze critiche, invarianti di thread-safety o di persistenza) DEVONO essere evidenziate in blocchi dedicati `> [!IMPORTANT]`.
* **Questioni Aperte e Decisioni Rinviate**: ogni punto non ancora definito DEVE essere confinato nella sezione finale `## Questioni Aperte e Decisioni Rinviate`. I requisiti normativi NON DEVONO contenere valori ipotetici, esempi spacciati per vincoli o diciture ambigue ("da definire", "TBD") senza tracciamento in tale sezione.
* **Divieto di checklist `ToDo` nelle normative**: nei documenti con `stato_doc: APPROVED` (eccetto i tipi `PLAN` e `VER`), le liste di attività aperte `- [ ]` NON DEVONO apparire al di fuori di sezioni esplicitamente intitolate `Questioni Aperte`, `Decisioni Rinviate`, `Checklist` o `ToDo`.
* **Link esclusivamente relativi**: ogni riferimento a file o risorse del progetto DEVE usare percorsi relativi (es. `[Contratto](./05_contratti/CTR-01_pipeline_dashboard.md)`). L'uso di URI locali o path assoluti (`file:///`, `C:\`, `/Users/`, `/home/`) è vietato fuori dai blocchi di codice illustrativi.

---

## 3. Tassonomia Funzionale, Struttura Directory e Naming Convention

### 3.1 Struttura directory standard

> [!IMPORTANT]
> **Directory Radice Obbligatoria (`SPECIFICHE/`)**: Tutte le specifiche di progetto DEVONO essere scritte e organizzate esclusivamente all'interno di una directory denominata esattamente **`SPECIFICHE/`** (es. `<Progetto>/SPECIFICHE/`). È vietato collocare l'albero delle specifiche direttamente nella root del progetto o usare nomi alternativi (`Specifiche/`, `docs/specs/`, ecc.).

La directory `SPECIFICHE/` DEVE adottare la seguente struttura modulare:

| Percorso | Prefisso `tipo` | Scopo | Obbligatorietà |
| :--- | :---: | :--- | :--- |
| `00_standard_specifiche/` | `GOV` | Regolamento, template e strumenti di validazione (`lint_specs.py`) | Obbligatoria |
| `01_architettura/` | `ARC` | Architettura generale, topologia, rete, configurazione di sistema | Obbligatoria |
| `02_hardware_interfacce/` | `INT` | Schede, sensori, driver, protocolli esterni, API di integrazione | Opzionale (sistemi HW/esterni) |
| `03_algoritmi_core/` | `ALG` | Algoritmi, modelli matematici, pipeline, business logic, storage | Obbligatoria |
| `04_interfaccia_utente/` | `UI` | Schermate, widget, flussi UX, rendering, i18n, accessibilità | Obbligatoria (se presente UI) |
| `05_contratti/` | `CTR` | Contratti ponte dedicati `ALG ↔ UI` per relazioni complesse N:M | Opzionale (vedi Sez. 5) |
| `06_procedure_operative/` | `PROC` | Procedure sequenziali, setup, calibrazioni, commissioning | Consigliata |
| `07_verifica_qualifica/` | `VER` | Piani di verifica, criteri PASS/FAIL, validazione log, verbali | Obbligatoria |
| `08_piani_e_manuali/` | `PLAN`, `MAN` | Piani implementativi atomici e manuali operatore/manutenzione | Consigliata |
| `_bozze/` | — | Appunti grezzi, bozze e materiale di lavoro privo di valore normativo | Isolamento obbligatorio |
| `_allegati/` | — | Immagini, schemi, PDF, datasheet e sorgenti di riferimento esterni | Opzionale |

File di sistema collocati nella radice delle specifiche: `INDEX.md`, `GLOSSARIO.md`, `REVISIONE_CRITICITA.md`.

### 3.2 Naming convention, unicità e dimensione modulare

* **Formato nome file**: `<TIPO>-<NN>_<slug_snake_case>.md` (es. `ALG-01_calcolo_metriche.md`, `UI-01_vista_metriche.md`, `CTR-01_pipeline_dashboard.md`).
* **Identificatore univoco (`document_id`)**: DEVE rispettare il pattern `^[A-Z]{2,4}-\d{2,3}$` ed essere globalmente unico nell'intero repository delle specifiche. Il prefisso di `document_id` DEVE coincidere con il campo `tipo` (es. `ALG-01` → `tipo: ALG`).
* **Divieto di collisioni e riciclo**: un `document_id` deprecato o sostituito (`SUPERSEDED`, `OBSOLETE`) NON DEVE mai essere riutilizzato per un documento diverso.
* **Traduzioni**: eventuali versioni in altre lingue DEVONO usare il suffisso `_<lang>` nel nome file (es. `INT-02_protocollo_en.md`), dichiarare il campo `translation_of: <ID_MASTER>` e designare un unico master normativo prevalente.
* **Dimensione modulare**: ogni specifica DOVREBBE restare tra **100 e 500 righe**. Oltre le **600 righe** è raccomandata la scomposizione in moduli più piccoli.

---

## 4. Separazione Algoritmo/Core (`ALG`) ↔ Interfaccia Grafica (`UI`)

La divisione tra elaborazione e presentazione DEVE garantire che il core applicativo sia compilabile, eseguibile e testabile in modalità *headless* (CLI o test automatizzati) senza alcuna dipendenza dalla libreria grafica.

| Confine | Appartiene a `ALG` (Core / Algoritmo) | Vietato in `ALG` | Appartiene a `UI` (Interfaccia Grafica) | Vietato in `UI` |
| :--- | :--- | :--- | :--- | :--- |
| **Logica e Calcolo** | Formule, modelli matematici, filtri, tolleranze, validazioni autoritative | Concetti di layout, pixel, colori, coordinate schermo, font | Rendering grafico, zoom/pan, mappe colore, formattazione visuale | Ricalcolo formule di dominio, duplicazione regole di validazione di business |
| **Concorrenza e Thread** | Thread worker, code, scheduling, backpressure, retry, sincronizzazione | Chiamate a widget, `repaint`, finestre modali, dipendenza dal ciclo eventi UI | Gestione ciclo eventi grafico, throttling visivo, animazioni | Esecuzione di I/O bloccante, polling hardware o solver sul thread GUI |
| **Dati e Stato** | Modelli dati canonici, FSM di processo, persistenza atomica, audit | Dettagli di selezione viste o stato puramente cosmetico dei controlli | Stato di navigazione, selettori di vista, filtri visuali locali | Modifica diretta di archivi/stato di sessione bypassando i comandi `CMD` |
| **Flusso Real-Time** | Garanzie lossless, code persistenti, chiusura con drenaggio e audit | Scartare dati numerici per lentezza del rendering | Consumo asincrono di snapshot *read-only* / politica *latest-only* | Introdurre backpressure che rallenti o blocchi la pipeline `ALG` |

> [!IMPORTANT]
> **Invariante di Non-Interferenza**: La chiusura o il rallentamento di una vista `UI` NON DEVE mai alterare la correttezza numerica, la persistenza dei dati o l'esito dell'audit prodotti da `ALG`. La `UI` osserva esclusivamente proiezioni *read-only* dello stato e dei risultati.

---

## 5. Contratto di Relazione Essenziale (`ALG ↔ UI`)

Separare i documenti non significa isolarli: la relazione essenziale tra `ALG` e `UI` DEVE essere esplicitata tramite un contratto strutturato su **5 assi obbligatori**.

### 5.1 Scelta della modalità di contratto

1. **Modalità Standard (Inline — Relazioni 1:1 o 1:N semplici)**:
   * Il documento `ALG` DEVE includere la sezione `## Contratto di Interfaccia verso UI` esponendo i 5 assi con identificatori stabili `IF-<ID_ALG>-<NN>` (es. `IF-ALG-01-CMD-01`).
   * Ogni documento `UI` collegato DEVE includere la sezione `## Binding verso Core/Algoritmo` che mappa ogni controllo visivo o vista esclusivamente agli ID definiti dal rispettivo `ALG`.
   * Nel frontmatter di entrambi i file, `relazioni_core_ui` DEVE dichiarare la relazione in modo **simmetrico** (`ALG-01` cita `UI-01` ⇔ `UI-01` cita `ALG-01`).
2. **Modalità Estesa (File Dedicato `CTR-NN` — Relazioni N:M complesse o team separati)**:
   * Quando più moduli `ALG` alimentano più viste `UI` (o esistono contratti trasversali di pipeline/telemetria), i 5 assi DEVONO essere estratti in un documento `05_contratti/CTR-NN_<slug>.md` (`tipo: CTR`).
   * Tutti i documenti `ALG` e `UI` partecipanti DEVONO citare `CTR-NN` in `relazioni_core_ui`, e `CTR-NN` DEVE citare simmetricamente tutti i partecipanti. Il `CTR-NN` diventa l'unica fonte di verità dell'interfaccia.

### 5.2 I 5 Assi Obbligatori del Contratto

Ogni contratto (inline o `CTR-NN`) DEVE specificare tutti i 5 assi seguenti:

| Asse | Prefisso ID | Direzione | Campi Minimi Obbligatori |
| :--- | :---: | :---: | :--- |
| **1. Comandi / Trigger** | `CMD` | `UI → ALG` | `ID`, Nome comando, Payload, Precondizioni di stato (`STA`), Semantica (asincrona/sincrona), Idempotenza, Risposta/Evento atteso |
| **2. Parametri Configurabili** | `PRM` | `UI ↔ ALG` | `ID`, Chiave canonica, Tipo dato, Unità di misura, Range/Enum ammesso, Valore default, Regola validazione, Applicazione (runtime vs riavvio) |
| **3. Output / Snapshot** | `OUT` | `ALG → UI` | `ID`, DTO *read-only*, Frequenza/Semantica (*latest-only*, *on-demand*, *event*), Unità/Sistema di riferimento, Trasformazioni UI ammesse (solo visuali) |
| **4. Stati FSM e Abilitazioni** | `STA` | `ALG → UI` | `ID`, Stato canonico, Transizioni ammesse, Matrice controlli UI abilitati/disabilitati/sola-lettura, Indicatori di avanzamento |
| **5. Errori, Allarmi e Audit** | `ERR` | `ALG → UI` | `ID`, Codice/Severità (`INFO`/`WARN`/`ALARM`/`FATAL`), Origine, Messaggio/Azione operatore, Politica notifica (immediata vs post-audit), Persistenza log |

---

## 6. Schema Frontmatter YAML, Ciclo di Vita e Precedenza Documentale

### 6.1 Schema Frontmatter YAML obbligatorio

Ogni file di specifica normativo (tutti i file `.md` fuori da `_bozze/`, `_allegati/`, `templates/`, `tools/` e dai file di sistema radice) DEVE iniziare con un blocco frontmatter YAML valido contenente i campi seguenti:

```yaml
---
document_id: ALG-01                 # Univoco, pattern ^[A-Z]{2,4}-\d{2,3}$
tipo: ALG                           # GOV|ARC|INT|ALG|UI|CTR|PROC|VER|PLAN|MAN
titolo: Titolo Descrittivo Modulo
descrizione: Sintesi in una riga dello scopo del documento
versione: "1.0"
stato_doc: DRAFT                    # DRAFT|REVIEW|APPROVED|SUPERSEDED|OBSOLETE
stato_implementazione: NOT_STARTED  # N/A|NOT_STARTED|IN_PROGRESS|IMPLEMENTED
stato_qualifica: NOT_STARTED        # N/A|NOT_STARTED|SW_VERIFIED|HW_QUALIFIED|RELEASED
owner: Disciplina o Ruolo
ultimo_aggiornamento: 2026-11-19    # YYYY-MM-DD
supersedes: null                    # ID documento sostituito o null
dipendenze: []                      # Lista di document_id o link relativi
relazioni_core_ui: []               # Lista di document_id (o link) simmetrici ALG<->UI/CTR
src_reference: []                   # Lista di file o simboli sorgente collegati
---
```

Campi opzionali ammessi: `translation_of` (obbligatorio per file tradotti non master), `ver_reference` (collegamento esplicito ai documenti `VER-NN`).

### 6.2 Separazione dei tre assi di ciclo di vita

* **Stato Documentale (`stato_doc`)**: `DRAFT` → `REVIEW` → `APPROVED` → (`SUPERSEDED` | `OBSOLETE`). Solo i documenti `APPROVED` hanno valore normativo vincolante.
* **Stato Implementativo (`stato_implementazione`)**: `N/A` (per `GOV`, `MAN`, `PLAN`), `NOT_STARTED`, `IN_PROGRESS`, `IMPLEMENTED`.
* **Stato di Qualifica (`stato_qualifica`)**: `N/A`, `NOT_STARTED`, `SW_VERIFIED`, `HW_QUALIFIED`, `RELEASED`.

> [!IMPORTANT]
> **Vincolo di Qualifica**: `stato_implementazione: IMPLEMENTED` NON autorizza l'impostazione di `stato_qualifica: SW_VERIFIED`, `HW_QUALIFIED` o `RELEASED`. Ogni passaggio di `stato_qualifica` DEVE essere supportato da un verbale tracciato in `07_verifica_qualifica/`.

### 6.3 Gerarchia di precedenza

In caso di apparente conflitto tra documenti, la precedenza è determinata nell'ordine seguente:
1. Documento con `stato_doc: APPROVED` prevale su `DRAFT` o `REVIEW`; documenti `SUPERSEDED`, `OBSOLETE` o in `_bozze/` non hanno mai valore normativo.
2. Documento che dichiara `supersedes: <ID>` prevale sul documento sostituito.
3. Sull'interfaccia tra moduli, `CTR-NN` prevale sia su `ALG` sia su `UI`.
4. La specifica di dominio specialistica (`ALG`, `UI`, `INT`, `VER`) prevale sulle descrizioni sintetiche presenti in `ARC` o nei manuali (`MAN`).
5. Le incongruenze irrisolte tra documenti di pari rango DEVONO essere registrate in `REVISIONE_CRITICITA.md` (`CRIT-NNN`) fino alla decisione formale.

---

## 7. Documenti di Sistema e Tracciabilità

Ogni progetto DEVE mantenere nella radice delle specifiche i seguenti file di governo:

1. **`INDEX.md`** (vedi [TEMPLATE_INDEX.md](./templates/TEMPLATE_INDEX.md)):
   * Catalogo completo dei documenti attivi suddiviso per tipologia.
   * **Matrice di Tracciabilità `ALG ↔ CTR ↔ UI ↔ VER ↔ SRC`**: collega ogni modulo algoritmico alle viste grafiche, ai contratti, ai test di verifica e ai moduli sorgente.
   * Dichiarazione esplicita delle regole di precedenza e dello stato delle bozze in `_bozze/`.
2. **`GLOSSARIO.md`** (vedi [TEMPLATE_GLOSSARIO.md](./templates/TEMPLATE_GLOSSARIO.md)):
   * Tabella bidirezionale tra termini di dominio, `document_id` di riferimento ed entità/classi/moduli del codice sorgente.
3. **`REVISIONE_CRITICITA.md`** (vedi [TEMPLATE_REVISIONE_CRITICITA.md](./templates/TEMPLATE_REVISIONE_CRITICITA.md)):
   * Registro strutturato (`CRIT-NNN`) di conflitti trasversali, ambiguità hardware/software e decisioni architetturali pendenti, con tracciamento dello stato fino al recepimento nei documenti normativi.

---

## 8. Profilo Opzionale per AI Agentica

Questo profilo PUÒ essere attivato nei progetti in cui agenti AI partecipano all'analisi, alla stesura delle specifiche o allo sviluppo del codice:

* **Contesto token-friendly**: rispettare il limite modulare (100–500 righe), usare intestazioni `H1`–`H3` autoesplicative (es. `## Protocollo Socket TCP` anziché `## Comunicazione`), preferire tabelle e blocchi tipizzati rispetto a prosa estesa.
* **Invarianti espliciti e anti-allucinazione**: marcare ogni vincolo non negoziabile con `> [!IMPORTANT]` e valorizzare sempre `src_reference` con nomi file/simboli allineati al `GLOSSARIO.md`.
* **Registro cronologico di memoria agentica (`.agent_specs_log.md`)**: in radice repository (o in radice specifiche), mantenere un log append-only in ordine cronologico inverso con i campi fissi: `Timestamp`, `Componente Target`, `Specifica precedente / Stato iniziale`, `Nuova Specifica / Modifica applicata`, `Vincolo logico derivato`.
* **Piani di sviluppo atomici (`PLAN-NN`)**: ogni piano generato dalle specifiche DEVE essere scomposto in passi atomici ordinati per dipendenza (`modelli dati → logica ALG → contratto/API → UI → integrazione/VER`), ciascuno dotato di file target, procedura di verifica eseguibile e gate bloccante prima del passo successivo.

---

## 9. Regole di Validazione Automatica (`LINT-01`..`LINT-11`)

La conformità strutturale dell'albero delle specifiche DEVE essere verificabile automaticamente tramite lo script [lint_specs.py](./tools/lint_specs.py).

| Regola | Severità | Controllo Eseguito | Esclusioni / Note |
| :--- | :---: | :--- | :--- |
| `LINT-01` | `ERROR` | Presenza e validità sintattica del frontmatter YAML iniziale | Esclusi `_bozze/`, `_allegati/`, `templates/`, `tools/`, `README.md`, `INDEX.md`, `GLOSSARIO.md`, `REVISIONE_CRITICITA.md` |
| `LINT-02` | `ERROR` | Presenza di tutti i campi obbligatori e rispetto di enum e pattern (`versione`, `ultimo_aggiornamento`, stati) | — |
| `LINT-03` | `ERROR` | Unicità globale di `document_id` e coerenza del prefisso `document_id` con `tipo` | — |
| `LINT-04` | `ERROR` | Integrità dei link Markdown locali (tutti i target puntano a file esistenti) | Ignora URL (`http://`, `https://`, `mailto:`), ancore `#...` interne e contenuti in code block; verifica anche i file di sistema radice |
| `LINT-05` | `ERROR` | Assenza di path assoluti/locali (`file:///`, drive Windows, `/Users/`, `/home/`) | Controllato su target di link Markdown e prosa fuori da code block / backtick inline |
| `LINT-06` | `ERROR` | Simmetria bidirezionale di `relazioni_core_ui` (`ALG ↔ UI`, `ALG ↔ CTR`, `UI ↔ CTR`) | Verifica esistenza del partner e reciprocità della dichiarazione |
| `LINT-07` | `ERROR` | Presenza delle sezioni di contratto richieste (`Contratto di Interfaccia` per `ALG` con binding diretto `UI`, `Binding verso Core` per `UI` con binding diretto `ALG`, 5 assi `CMD`/`PRM`/`OUT`/`STA`/`ERR` in `CTR`) | Se `ALG` o `UI` puntano esclusivamente a un `CTR-NN`, il contratto dettagliato risiede nel `CTR-NN` |
| `LINT-08` | `ERROR` | Assenza di checklist `- [ ]` in documenti `stato_doc: APPROVED` fuori da sezioni consentite | Esclusi `tipo: PLAN` e `VER`; ammesse sezioni `Questioni Aperte`, `Decisioni Rinviate`, `Checklist`, `ToDo` |
| `LINT-09` | `ERROR` | Copertura dell'indice: ogni specifica normativa attiva è censita in `INDEX.md` | Attivo se presente `INDEX.md` (o con flag `--check-index`) |
| `LINT-10` | `WARNING` | Dimensione modulo superiore alla soglia `--max-lines` (default 600) e controllo opzionale esistenza file in `src_reference` (`--check-src`) | Non bloccante salvo esecuzione con `--strict` |
| `LINT-11` | `ERROR` | La directory radice delle specifiche DEVE chiamarsi esattamente `SPECIFICHE` (`specs_root.name == "SPECIFICHE"`) | Disattivabile solo in migrazioni legacy tramite `--allow-nonstandard-root` |

---

## 10. Guida all'Adozione

### 10.1 Avvio in un nuovo progetto

1. Creare la directory `SPECIFICHE/` nella radice del progetto e copiare al suo interno l'intera cartella `00_standard_specifiche/`.
2. Creare `INDEX.md`, `GLOSSARIO.md` e `REVISIONE_CRITICITA.md` in `SPECIFICHE/` partendo dai file in `templates/`.
3. Creare le sottocartelle di dominio necessarie (`01_architettura/`, `03_algoritmi_core/`, `04_interfaccia_utente/`, `07_verifica_qualifica/`, `_bozze/`).
4. Redigere per ogni funzionalità la coppia `ALG-NN` e `UI-NN` (o il ponte `CTR-NN` per relazioni N:M) usando i rispettivi template.
5. Integrare `python SPECIFICHE/00_standard_specifiche/tools/lint_specs.py SPECIFICHE --strict --check-index` nel flusso di verifica / CI.

### 10.2 Adozione incrementale su repository esistenti

Per evitare riscritture massive ad alto rischio su progetti già avviati, l'adozione DEVE procedere in quattro fasi incrementali:

1. **Fase 1 — Congelamento e Bootstrap**: inserire `00_standard_specifiche/` senza alterare i documenti storici; applicare il nuovo standard integralmente a ogni nuova specifica.
2. **Fase 2 — Normalizzazione Metadata e Link**: aggiungere il frontmatter completo, rimuovere i path assoluti (`LINT-05`) e risolvere le collisioni di ID (`LINT-03`) nei documenti esistenti prioritari.
3. **Fase 3 — Separazione e Contratti**: estrarre le logiche di business dai documenti `UI` esistenti verso `ALG`, formalizzando i 5 assi nei documenti modificati.
4. **Fase 4 — Riconoscimento Strutturale**: spostare gradualmente bozze in `_bozze/` e allineare i nomi file e le sottocartelle solo quando i moduli vengono revisionati funzionalmente.
