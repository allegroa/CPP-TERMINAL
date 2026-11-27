---
document_id: CTR-XX
tipo: CTR
titolo: <Nome Contratto Core-UI N:M>
descrizione: Contratto di interfaccia condiviso sui 5 assi tra moduli Core/Algoritmo e componenti UI
versione: "1.0"
stato_doc: DRAFT
stato_implementazione: N/A
stato_qualifica: N/A
owner: Architettura Software
ultimo_aggiornamento: YYYY-MM-DD
supersedes: null
dipendenze: []
relazioni_core_ui: [ALG-XX, UI-XX]
src_reference: []
---

# Contratto di Interfaccia: <Nome Dominio>

## 1. Partecipanti e Fonte di Verità

Questo documento è l'unica fonte di verità per la comunicazione tra i moduli Core e le viste UI elencati:

| Ruolo | `document_id` | Documento | Responsabilità nel Contratto |
| :--- | :---: | :--- | :--- |
| Core / Produttore | `ALG-XX` | `[ALG-XX](../03_algoritmi_core/ALG-XX_<slug>.md)` | Esecuzione comandi, calcolo, emissione snapshot e stati |
| UI / Consumatore | `UI-XX` | `[UI-XX](../04_interfaccia_utente/UI-XX_<slug>.md)` | Invio comandi, presentazione snapshot *read-only*, feedback stato |

---

## 2. Asse 1 — Comandi / Trigger (`CMD`: `UI → Core`)

| ID | Comando | Produttore UI | Destinatario Core | Payload | Precondizione (`STA`) | Semantica & Idempotenza | Esito |
| :--- | :--- | :---: | :---: | :--- | :--- | :--- | :--- |
| `CTR-XX-CMD-01` | `<nome_comando>` | `UI-XX` | `ALG-XX` | `<schema>` | `CTR-XX-STA-01` | Asincrono, idempotente | Evento stato / errore |

---

## 3. Asse 2 — Parametri Configurabili (`PRM`: `UI ↔ Core`)

| ID | Chiave Canonica | Tipo | Unità | Range / Enum | Default | Validazione Core | Applicazione |
| :--- | :--- | :---: | :---: | :--- | :---: | :--- | :--- |
| `CTR-XX-PRM-01` | `<chiave.parametro>` | `int` | `<unità>` | `[1 .. 100]` | `10` | Autoritativa su `ALG-XX` | Runtime |

---

## 4. Asse 3 — Output / Snapshot Visualizzabili (`OUT`: `Core → UI`)

| ID | DTO *Read-Only* | Produttore Core | Viste UI Destinatarie | Semantica & Policy | Unità / Riferimento | Trasformazioni UI Ammesse |
| :--- | :--- | :---: | :--- | :--- | :--- | :--- |
| `CTR-XX-OUT-01` | `<SnapshotDTO>` | `ALG-XX` | `UI-XX` | *Latest-only* senza backpressure | `<riferimento>` | Solo scaling e rendering visivo |

---

## 5. Asse 4 — Stati FSM e Matrice Abilitazioni (`STA`: `Core → UI`)

| ID | Stato | Transizioni Ammesse | Controlli Abilitati | Controlli Disabilitati | Avanzamento |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `CTR-XX-STA-01` | `IDLE` | `-> RUNNING` | Comandi avvio e configurazione | Comandi arresto | `0%` |
| `CTR-XX-STA-02` | `RUNNING` | `-> DRAINING, ERROR` | Arresto e navigazione viste | Modifica configurazione attiva | `<% / contatori>` |

---

## 6. Asse 5 — Errori, Allarmi e Audit (`ERR`: `Core → UI`)

| ID | Codice & Severità | Origine | Azione Operatore | Politica Notifica | Persistenza Audit |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `CTR-XX-ERR-01` | `<ERR_CODE>` (`ALARM`) | `ALG-XX` | `<azione>` | Immediata / Post-audit | Log + Report |

---

## 7. Semantica di Sincronizzazione e Versioning

* **Non-interferenza**: la coda o il frame-rate della UI NON DEVONO propagare backpressure verso `ALG-XX`.
* **Compatibilità**: modifiche incompatibili a payload o ID `CTR-XX-*` richiedono l'incremento di versione `major` del contratto e l'aggiornamento congiunto di `ALG-XX` e `UI-XX`.

---

## 8. Questioni Aperte e Decisioni Rinviate

* <Nessuna questione aperta / elenco punti da consolidare.>
