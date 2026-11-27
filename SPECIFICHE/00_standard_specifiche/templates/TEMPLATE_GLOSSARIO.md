---
modulo: <PROGETTO>-Glossario
descrizione: Mappatura univoca tra termini di dominio, identificatori di specifica e simboli del codice sorgente
ultimo_aggiornamento: YYYY-MM-DD
---

# Glossario Tecnico di Dominio ↔ Codice Sorgente

Mappatura bidirezionale obbligatoria per mantenere coerenza terminologica tra requisiti, specifiche funzionali, componenti UI e implementazione.

---

## 1. Mappatura Termini e Componenti

| Termine di Dominio | `document_id` Specifica | Entità / File Sorgente | Ruolo / Responsabilità |
| :--- | :---: | :--- | :--- |
| `<Concetto Dominio 1>` | `ALG-01` | `<CoreProcessor>` | `<Calcolo / elaborazione canonica>` |
| `<Vista Operatore 1>` | `UI-01` | `<MainWorkspaceView>` | `<Presentazione snapshot read-only e invio comandi>` |
| `<Contratto Stato>` | `CTR-01` | `<SessionSnapshotDTO>` | `<DTO immutabile scambiato tra Core e UI>` |

---

## 2. Convenzioni di Naming del Codice

* **Moduli Core (`ALG`)**: `<convenzioni namespace/classi per modelli e servizi headless>`.
* **Moduli UI (`UI`)**: `<convenzioni widget/view/presenter e i18n>`.
* **Identificatori Contratto (`CMD`/`PRM`/`OUT`/`STA`/`ERR`)**: `<regola di corrispondenza con metodi, chiavi config e segnali/eventi>`.
