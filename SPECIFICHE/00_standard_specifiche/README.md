# Kit Standard di Governance delle Specifiche (`GOV-01`)

Pacchetto autonomo, portabile e indipendente dallo stack tecnologico per avviare e mantenere le specifiche tecniche di qualsiasi progetto, separando moduli algoritmici/core (`ALG`) e interfacce grafiche (`UI`) tramite contratti formali sui 5 assi (`CMD`, `PRM`, `OUT`, `STA`, `ERR`).

---

## 1. Contenuti del Pacchetto

| File / Cartella | Scopo |
| :--- | :--- |
| [SPEC_GOVERNANCE_STANDARD.md](./SPEC_GOVERNANCE_STANDARD.md) | Regolamento normativo completo (`GOV-01` v1.1): tassonomia, directory obbligatoria `SPECIFICHE/`, confini `ALG ↔ UI`, contratto 5-assi, schema YAML, ciclo di vita, profilo AI e regole `LINT-01..11` |
| [init_specs_project.py](./tools/init_specs_project.py) | Script Python 3 (stdlib) per inizializzare in un comando la directory obbligatoria `SPECIFICHE/` e i file di governo di un nuovo progetto |
| [lint_specs.py](./tools/lint_specs.py) | Validatore Python 3 (stdlib) per verificare conformità directory `SPECIFICHE/` (`LINT-11`), YAML, link relativi, simmetria `ALG ↔ UI`, assenza path assoluti e copertura indice |
| [TEMPLATE_ALG.md](./templates/TEMPLATE_ALG.md) | Modello per specifiche algoritmiche/core con contratto inline sui 5 assi (`IF-ALG-XX-*`) |
| [TEMPLATE_UI.md](./templates/TEMPLATE_UI.md) | Modello per specifiche di interfaccia grafica con `Binding verso Core/Algoritmo` |
| [TEMPLATE_CTR.md](./templates/TEMPLATE_CTR.md) | Modello contratto dedicato `CTR-XX` per relazioni complesse N:M |
| [TEMPLATE_INDEX.md](./templates/TEMPLATE_INDEX.md) | Modello per `INDEX.md` con catalogo e matrice di tracciabilità `ALG ↔ CTR ↔ UI ↔ VER ↔ SRC` |
| [TEMPLATE_GLOSSARIO.md](./templates/TEMPLATE_GLOSSARIO.md) | Modello per `GLOSSARIO.md` (termini dominio ↔ specifica ↔ codice) |
| [TEMPLATE_REVISIONE_CRITICITA.md](./templates/TEMPLATE_REVISIONE_CRITICITA.md) | Modello per `REVISIONE_CRITICITA.md` (`CRIT-NNN`) |

---

## 2. Bootstrap di un Nuovo Progetto

### Opzione A — Automatica con `init_specs_project.py` (Consigliata)

Eseguendo lo script direttamente dal kit sorgente, esso normalizza automaticamente la destinazione in `<Progetto>\SPECIFICHE` (qualora non si passi già una directory chiamata `SPECIFICHE`), copia `00_standard_specifiche/` (se mancante), crea le sottocartelle standard e genera `INDEX.md`, `GLOSSARIO.md` e `REVISIONE_CRITICITA.md`:

```powershell
# Esecuzione diretta verso un nuovo repository (crea <NuovoProgetto>\SPECIFICHE)
python "<PATH_KIT>\00_standard_specifiche\tools\init_specs_project.py" "<NuovoProgetto>" --project "NomeProgetto"

# Progetti pure-software (omette 02_hardware_interfacce/)
python "<PATH_KIT>\00_standard_specifiche\tools\init_specs_project.py" "<NuovoProgetto>\SPECIFICHE" --project "NomeProgetto" --no-hw

# Verifica immediata di conformità (include LINT-11 su nome directory SPECIFICHE)
cd "<NuovoProgetto>\SPECIFICHE"
python 00_standard_specifiche/tools/lint_specs.py . --strict --check-index
```

Su Linux / macOS:

```bash
python3 "<PATH_KIT>/00_standard_specifiche/tools/init_specs_project.py" "<NuovoProgetto>/SPECIFICHE" --project "NomeProgetto"
```

> Nota: `init_specs_project.py` non sovrascrive file di sistema già presenti a meno di specificare `--force`.

### Opzione B — Manuale (PowerShell o Bash)

PowerShell:

```powershell
Copy-Item -Recurse "<PATH_KIT>\00_standard_specifiche" "<NuovoProgetto>\SPECIFICHE\00_standard_specifiche"
Set-Location "<NuovoProgetto>\SPECIFICHE"
Copy-Item "00_standard_specifiche\templates\TEMPLATE_INDEX.md" "INDEX.md"
Copy-Item "00_standard_specifiche\templates\TEMPLATE_GLOSSARIO.md" "GLOSSARIO.md"
Copy-Item "00_standard_specifiche\templates\TEMPLATE_REVISIONE_CRITICITA.md" "REVISIONE_CRITICITA.md"
New-Item -ItemType Directory -Force 01_architettura, 02_hardware_interfacce, 03_algoritmi_core, 04_interfaccia_utente, 05_contratti, 06_procedure_operative, 07_verifica_qualifica, 08_piani_e_manuali, _bozze, _allegati
```

Bash:

```bash
cp -r "<PATH_KIT>/00_standard_specifiche" "<NuovoProgetto>/SPECIFICHE/00_standard_specifiche"
cd "<NuovoProgetto>/SPECIFICHE"
cp 00_standard_specifiche/templates/TEMPLATE_INDEX.md INDEX.md
cp 00_standard_specifiche/templates/TEMPLATE_GLOSSARIO.md GLOSSARIO.md
cp 00_standard_specifiche/templates/TEMPLATE_REVISIONE_CRITICITA.md REVISIONE_CRITICITA.md
mkdir -p 01_architettura 02_hardware_interfacce 03_algoritmi_core 04_interfaccia_utente 05_contratti 06_procedure_operative 07_verifica_qualifica 08_piani_e_manuali _bozze _allegati
```

---

## 3. Flusso Operativo per Ogni Nuova Funzionalità (`ALG ↔ UI`)

### 3.1 Relazione semplice 1:1 o 1:N (Contratto Inline)

1. **Crea la specifica Core/Algoritmo**: copia [TEMPLATE_ALG.md](./templates/TEMPLATE_ALG.md) in `03_algoritmi_core/ALG-01_<slug>.md`.
   * Imposta `document_id: ALG-01`, `tipo: ALG`, `relazioni_core_ui: [UI-01]`.
   * Compila la Sezione 5 (`Contratto di Interfaccia verso UI`) su tutti i 5 assi (`CMD`, `PRM`, `OUT`, `STA`, `ERR`) assegnando ID stabili `IF-ALG-01-<ASSE>-<NN>`.
2. **Crea la specifica Grafica/Interfaccia**: copia [TEMPLATE_UI.md](./templates/TEMPLATE_UI.md) in `04_interfaccia_utente/UI-01_<slug>.md`.
   * Imposta `document_id: UI-01`, `tipo: UI`, `relazioni_core_ui: [ALG-01]` (simmetria obbligatoria).
   * Compila la Sezione 3 (`Binding verso Core/Algoritmo`) collegando ogni widget/evento esclusivamente agli ID `IF-ALG-01-*`, senza duplicare formule o validazioni di business.
3. **Aggiorna i file di sistema**: registra entrambi i documenti in `INDEX.md` (elenco categoria + **Matrice di Tracciabilità `ALG ↔ CTR ↔ UI ↔ VER ↔ SRC`**) e aggiungi i termini chiave/file sorgente in `GLOSSARIO.md`.

### 3.2 Relazione complessa N:M (Contratto Dedicato `CTR-NN`)

1. Copia [TEMPLATE_CTR.md](./templates/TEMPLATE_CTR.md) in `05_contratti/CTR-01_<slug>.md` con `document_id: CTR-01`, `tipo: CTR` e `relazioni_core_ui: [ALG-01, ALG-02, UI-01, UI-02]`.
2. Compila tutti i 5 assi nel file `CTR-01` come unica fonte di verità.
3. Nei singoli file `ALG-*` e `UI-*` partecipanti imposta `relazioni_core_ui: [CTR-01]` e referenzia `CTR-01` senza duplicarne le tabelle.

### 3.3 Bozze, Conflitti e Avanzamento degli Stati

* **Bozze e appunti grezzi**: colloca ogni nota non consolidata in `_bozze/` (escluso dal linter e privo di valore normativo).
* **Conflitti trasversali**: apri una voce `CRIT-NNN` in `REVISIONE_CRITICITA.md` e mantienila tracciata fino al recepimento nei file `APPROVED`.
* **Aggiornamento dei tre assi di ciclo di vita** (mai confonderli):
  * `stato_doc`: `DRAFT` → `REVIEW` → `APPROVED` (solo dopo aver chiuso o confinato in `Questioni Aperte` eventuali `- [ ]`).
  * `stato_implementazione`: `NOT_STARTED` → `IN_PROGRESS` → `IMPLEMENTED`.
  * `stato_qualifica`: `NOT_STARTED` → `SW_VERIFIED` → `HW_QUALIFIED` → `RELEASED` (avanza solo con verbale tracciato in `07_verifica_qualifica/`).

---

## 4. Validazione Automatica (`lint_specs.py`)

Esegui dalla cartella `SPECIFICHE/` prima di ogni commit o nella pipeline CI (verifica inclusa la regola `LINT-11` sul nome directory `SPECIFICHE`):

```bash
# Controllo standard con verifica di copertura INDEX.md
python 00_standard_specifiche/tools/lint_specs.py . --check-index

# Controllo rigoroso per CI (fallisce anche su WARNING LINT-10 > 600 righe)
python 00_standard_specifiche/tools/lint_specs.py . --strict --check-index

# Controllo completo con verifica file sorgente in src_reference e output JSON
python 00_standard_specifiche/tools/lint_specs.py . --strict --check-index --check-src ../src --json

# Esclusione temporanea di sottocartelle legacy durante la migrazione
python 00_standard_specifiche/tools/lint_specs.py . --ignore-dirs "_bozze,_allegati,templates,tools,legacy"
```

---

## 5. Integrazione con Agenti AI

### 5.1 Blocco pronto da inserire in `AGENTS.md` (o regole di progetto)

```markdown
## Governance Documentale delle Specifiche (`GOV-01`)
- Tutte le specifiche tecniche DEVONO essere collocate all'interno della directory `SPECIFICHE/`.
- Segui rigorosamente lo standard in `SPECIFICHE/00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md`.
- Usa `SPECIFICHE/INDEX.md` e `SPECIFICHE/GLOSSARIO.md` come entry-point prima di modificare codice o documenti.
- Per ogni nuova funzionalità separa logica/algoritmo (`03_algoritmi_core/ALG-NN_*.md`) e interfaccia grafica (`04_interfaccia_utente/UI-NN_*.md`) usando i template in `00_standard_specifiche/templates/` e formalizzando il contratto sui 5 assi (`CMD`, `PRM`, `OUT`, `STA`, `ERR`).
- Usa esclusivamente link relativi; mantieni separati `stato_doc`, `stato_implementazione` e `stato_qualifica`.
- Al termine di ogni modifica documentale aggiorna `INDEX.md`, registra la variazione in `.agent_specs_log.md` ed esegui `python SPECIFICHE/00_standard_specifiche/tools/lint_specs.py SPECIFICHE --strict --check-index`.
```

### 5.2 Prompt rapido per generare una coppia `ALG ↔ UI`

```text
Progetta la specifica per la funzionalità "<NomeFunzionalità>" secondo GOV-01:
1. Crea ALG-NN in 03_algoritmi_core/ da TEMPLATE_ALG.md (headless, zero dipendenze grafiche, contratto sui 5 assi IF-ALG-NN-*).
2. Crea UI-NN in 04_interfaccia_utente/ da TEMPLATE_UI.md (zero logica matematica/I/O, Binding verso Core sugli stessi ID IF-ALG-NN-*).
3. Aggiorna INDEX.md (catalogo + Matrice di Tracciabilità) e GLOSSARIO.md.
4. Esegui `python 00_standard_specifiche/tools/lint_specs.py . --strict --check-index` e verifica 0 errori.
```

---

## 6. Adozione Incrementale su Progetti Esistenti (Legacy)

1. **Bootstrap non invasivo**: inserisci `00_standard_specifiche/` nel repository senza riscrivere i file storici; applica il nuovo standard a tutte le nuove specifiche.
2. **Validazione mirata**: usa `--ignore-dirs` sui documenti legacy non ancora convertiti, oppure valida solo le nuove cartelle (`03_algoritmi_core/`, `04_interfaccia_utente/`).
3. **Normalizzazione graduale**: quando modifichi una specifica storica, aggiungi il frontmatter YAML completo, rimuovi eventuali path assoluti (`LINT-05`) e separa la parte algoritmica da quella grafica.
4. **Chiusura tecnica**: sposta le bozze storiche in `_bozze/` e allinea `INDEX.md` alla Matrice di Tracciabilità.
