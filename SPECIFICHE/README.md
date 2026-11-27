# Specifiche di Progetto — CPP-TERMINAL Bridge MT5 (`GOV-01`)

Directory ufficiale (`BRIDGE/SPECIFICHE/`) delle specifiche tecniche del progetto **CPP-TERMINAL (M0–M6 + Control Hub GUI Qt 6.8.3)** organizzate secondo lo standard aziendale [GOV-01](./00_standard_specifiche/SPEC_GOVERNANCE_STANDARD.md) (`v1.1`).

## Localizzazione Codice Sorgente e Repository
* **Codice Sorgente C++20 / MQL5**: `E:\Software\CPP-TERMINAL`
  * Cartella C++ Core & UI: `E:\Software\CPP-TERMINAL\src\`
  * Cartella Gateway MQL5: `E:\Software\CPP-TERMINAL\mql5\`
  * Cartella Configurazioni: `E:\Software\CPP-TERMINAL\config\`
  * Build directory: `E:\Software\CPP-TERMINAL\build\release-x64\` e `build\debug-x64\`
* **Specifiche e Governance di Progetto**: `g:\Il mio Drive\GESTIONE TITS\99_PROGETTI\P2606 - Bot26\BRIDGE\SPECIFICHE\`
* **Target Git Remoto**: account GitHub `allegroa` (repo: `https://github.com/allegroa/CPP-TERMINAL.git`)

* **Entry-Point Indice & Matrice di Tracciabilità**: [INDEX.md](./INDEX.md)
* **Glossario Dominio ↔ Codice**: [GLOSSARIO.md](./GLOSSARIO.md)
* **Registro Criticità**: [REVISIONE_CRITICITA.md](./REVISIONE_CRITICITA.md)
* **Valore Aggiunto vs MetaTrader 5 & Evoluzioni Future**: [MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md](./08_piani_e_manuali/MAN-02_valore_aggiunto_vs_mt5_e_capacita_future.md)
* **Manuale Operativo Quotidiano**: [MAN-01_manuale_operativo_terminale.md](./08_piani_e_manuali/MAN-01_manuale_operativo_terminale.md)

## Validazione Automatica delle Specifiche (`LINT-01..11`)

```powershell
python "00_standard_specifiche/tools/lint_specs.py" . --strict --check-index --check-src "E:\Software\CPP-TERMINAL"
```
