---
modulo: <PROGETTO>-RevisioneCriticita
descrizione: Registro commentabile dei conflitti, ambiguità tecniche e decisioni trasversali aperte nelle specifiche
ultimo_aggiornamento: YYYY-MM-DD
---

# Registro delle Criticità e Incongruenze nelle Specifiche

Questo registro raccoglie le incongruenze rilevate dal confronto trasversale delle specifiche. Non sostituisce i documenti normativi: traccia le decisioni finché non vengono recepite nei file `APPROVED` interessati.

---

## 1. Riepilogo Criticità

| ID | Priorità | Ambito (`ALG` / `UI` / `INT` / `GOV`) | Argomento | Stato |
| :--- | :---: | :---: | :--- | :--- |
| `CRIT-001` | Alta | `ALG ↔ UI` | `<Titolo sintetico incongruenza>` | `Aperta` |

Valori ammessi per **Stato**: `Aperta`, `Da verificare`, `Decisione presa`, `Recepita`, `Non applicabile`.

---

## 2. Schede di Dettaglio

### `CRIT-001` — `<Titolo sintetico incongruenza>`

* **Priorità**: `Alta` (`Critica` | `Alta` | `Media` | `Bassa`)
* **Stato**: `Aperta`
* **Responsabile**: `<Ruolo / Disciplina>`

#### Problema
<Descrizione oggettiva del conflitto tra documenti o tra specifica e vincolo tecnico.>

#### Evidenze e File Coinvolti
* `<Specifica A (sezione X)>`
* `<Specifica B (sezione Y)>`

#### Impatto
<Conseguenza tecnica su sicurezza, correttezza algoritmica, interfaccia UI o qualifica.>

#### Proposta di Risoluzione
<Opzioni tecniche e documento candidato a diventare fonte normativa prevalente.>

#### Decisione e Documento Normativo Risultante
_Da compilare a valle dell'approvazione._
