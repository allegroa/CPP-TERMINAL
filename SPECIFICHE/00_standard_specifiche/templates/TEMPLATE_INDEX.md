---
modulo: <PROGETTO>-Specifiche-Index
descrizione: Indice centrale, catalogo per categoria e matrice di tracciabilità delle specifiche di progetto
ultimo_aggiornamento: YYYY-MM-DD
---

# Indice Generale delle Specifiche — <Nome Progetto>

Entry-point unico della documentazione tecnica di progetto. Ogni specifica normativa è governata secondo [SPEC_GOVERNANCE_STANDARD.md](./00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md).

* Glossario dominio ↔ codice: [GLOSSARIO.md](./GLOSSARIO.md)
* Registro criticità aperte: [REVISIONE_CRITICITA.md](./REVISIONE_CRITICITA.md)

---

## 0. Governance Documentale

| ID | Documento | Stato Doc | Scopo |
| :--- | :--- | :---: | :--- |
| `GOV-01` | [SPEC_GOVERNANCE_STANDARD.md](./00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md) | `APPROVED` | Standard di governance, separazione `ALG ↔ UI` e validazione |

---

## 1. Architettura (`01_architettura/`)

| ID | Documento | Stato Doc | Impl. | Qualifica | Descrizione |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `ARC-01` | `<link relativo>` | `DRAFT` | `NOT_STARTED` | `N/A` | `<descrizione>` |

---

## 2. Hardware e Interfacce Esterne (`02_hardware_interfacce/`)

| ID | Documento | Stato Doc | Impl. | Qualifica | Descrizione |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `INT-01` | `<link relativo>` | `DRAFT` | `NOT_STARTED` | `NOT_STARTED` | `<descrizione>` |

---

## 3. Algoritmi e Core (`03_algoritmi_core/`) e Interfaccia Utente (`04_interfaccia_utente/`)

| ID | Tipo | Documento | Stato Doc | Impl. | Qualifica | Relazione `ALG ↔ UI` |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `ALG-01` | `ALG` | `<link relativo>` | `DRAFT` | `NOT_STARTED` | `NOT_STARTED` | `UI-01` / `CTR-01` |
| `UI-01` | `UI` | `<link relativo>` | `DRAFT` | `NOT_STARTED` | `NOT_STARTED` | `ALG-01` / `CTR-01` |

---

## 4. Contratti Dedicati (`05_contratti/`), Procedure (`06_procedure_operative/`), Verifica (`07_verifica_qualifica/`), Piani e Manuali (`08_piani_e_manuali/`)

| ID | Tipo | Documento | Stato Doc | Impl. | Qualifica | Descrizione |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `CTR-01` | `CTR` | `<link relativo>` | `DRAFT` | `N/A` | `N/A` | `<descrizione>` |
| `PROC-01` | `PROC` | `<link relativo>` | `DRAFT` | `N/A` | `NOT_STARTED` | `<descrizione>` |
| `VER-01` | `VER` | `<link relativo>` | `DRAFT` | `N/A` | `NOT_STARTED` | `<descrizione>` |
| `PLAN-01` | `PLAN` | `<link relativo>` | `DRAFT` | `N/A` | `N/A` | `<descrizione>` |
| `MAN-01` | `MAN` | `<link relativo>` | `DRAFT` | `N/A` | `N/A` | `<descrizione>` |

---

## 5. Matrice di Tracciabilità `ALG ↔ CTR ↔ UI ↔ VER ↔ SRC`

| Funzionalità / Dominio | Core (`ALG`) | Contratto (`CTR` / Inline) | Interfaccia (`UI`) | Verifica (`VER`) | Moduli Sorgente (`SRC`) |
| :--- | :---: | :---: | :---: | :---: | :--- |
| `<Funzionalità 1>` | `ALG-01` | Inline (`IF-ALG-01-*`) / `CTR-01` | `UI-01` | `VER-01` | `<CoreModule, ViewModule>` |

---

## 6. Precedenza Documentale e Materiale Non Normativo

* La gerarchia di precedenza segue la Sezione 6.3 di [SPEC_GOVERNANCE_STANDARD.md](./00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md).
* I file in `_bozze/` sono appunti di lavoro **privi di valore normativo**.
* I file in `_allegati/` sono riferimenti esterni o media di supporto.
