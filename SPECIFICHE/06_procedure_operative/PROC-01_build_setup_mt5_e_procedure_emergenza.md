---
document_id: PROC-01
tipo: PROC
titolo: Procedure Operative Build, Setup MT5 Dual-Chart e Gestione Emergenze
descrizione: Sequenza obbligatoria di compilazione dei preset MSVC, configurazione sicura MetaTrader 5 zero-DLL, provisioning DPAPI e procedure di emergenza
versione: "2.2"
stato_doc: APPROVED
stato_implementazione: N/A
stato_qualifica: SW_VERIFIED
owner: Ops & Commissioning
ultimo_aggiornamento: 2026-11-27
supersedes: null
dipendenze:
  - ARC-01
  - INT-02
  - ALG-05
relazioni_core_ui: []
src_reference:
  - CMakePresets.json
  - config/app.json
  - mql5/README_MT5_SETUP.md
  - README.md
---

# Procedure Build, Setup MT5 e Gestione Emergenze (`PROC-01`)

## 1. Compilazione Sequenziale e Test (`debug-x64`, `release-x64`, `asan-x64`)

> [!IMPORTANT]
> **Vincolo Tassativo Compilazione MSVC**: non lanciare mai preset MSVC in parallelo nella stessa directory di lavoro; processi `cl.exe` concorrenti generano errori `LNK1104` / contese su `mspdbsrv.exe` o lock su `app_gui.exe` in esecuzione.

Eseguire in sequenza da PowerShell nella root locale `` `E:\Software\CPP-TERMINAL` ``:

```powershell
# 1. Debug x64 (Core Qt-free + Headless + GUI Qt 6.8.3 + 44 test Catch2 + windeployqt)
cmake --preset debug-x64
cmake --build --preset debug-x64
ctest --preset debug-x64 --output-on-failure

# 2. Release RelWithDebInfo x64 + windeployqt
cmake --preset release-x64
cmake --build --preset release-x64
ctest --preset release-x64 --output-on-failure

# 3. AddressSanitizer x64 (solo target Qt-free: libcore + headless + test)
cmake --preset asan-x64
cmake --build --preset asan-x64
ctest --preset asan-x64 --output-on-failure
```

* Compilazione dell'EA MQL5 con `MetaEditor64.exe` su `mql5/BridgeGatewayEA.mq5` (`0 errors, 0 warnings`) e copia di `BridgeGatewayEA.ex5` (oltre ai sorgenti `.mq5` e `Protocol.mqh`) nella cartella `` `MQL5\Experts\` `` di ciascuna istanza MT5 portabile.

---

## 2. Configurazione Obbligatoria su Ogni Istanza MetaTrader 5

1. **Opzioni Terminale MT5** (*Strumenti -> Opzioni -> Consiglieri Esperti*):
   * Abilitare **Consenti WebRequest per gli URL elencati** e inserire **`http://127.0.0.1:26500`** e **`127.0.0.1`** (indispensabile per autorizzare la connessione TCP loopback dell'EA ed evitare l'errore MT5 4014).
   * Abilitare **Consenti trading algoritmico**.
   * Lasciare **DISABILITATO** *Consenti importazioni DLL*.
2. **Setup Dual-Chart per Login (1 Istanza `/portable` = 1 Conto)**:
   * Aprire **2 grafici puliti** (es. entrambi `EURUSD M1`).
   * **Chart 1**: caricare `BridgeGatewayEA` con `InpMode = MODE_DATA`, `InpHost = 127.0.0.1`, `InpPort = 26500`.
   * **Chart 2**: caricare `BridgeGatewayEA` con `InpMode = MODE_EXEC`, `InpHost = 127.0.0.1`, `InpPort = 26500`.
   * Incollare su entrambi in **`InpSecret`** la chiave esadecimale generata tramite **`COPIA HMAC`** dalla barra superiore di `app_gui.exe` oppure `app_headless.exe --print-secret --config config/app.json`.
3. **Aggiornamento Bytecode `.ex5`**: dopo ogni ricompilazione di `BridgeGatewayEA.ex5` su disco, ricaricare l'EA sui due chart (cambio timeframe o re-applicazione) perché `terminal64.exe` rilasci l'immagine precedente.

---

## 3. Provisioning Segreti DPAPI e Operatività CLI

| Operazione | Comando in `E:\Software\CPP-TERMINAL` |
| :--- | :--- |
| Stampa segreto HMAC DPAPI | `build\release-x64\bin\app_headless.exe --print-secret --config config/app.json` |
| Imposta / ruota segreto DPAPI | `build\release-x64\bin\app_headless.exe --set-secret <valore> --config config/app.json` |
| Smoke test DB + bind TCP porta `0` | `build\release-x64\bin\app_headless.exe --smoke-test --config config/app.json` |
| Replay deterministico `L2` + HTML | `build\release-x64\bin\app_headless.exe --replay-demo --report-html logs\report.html` |
| Replay da CSV tick/M1 | `build\release-x64\bin\app_headless.exe --replay-csv <file.csv> --symbol EURUSD --report-html logs\csv_report.html` |
| Backup consistente DB a caldo | `build\release-x64\bin\app_headless.exe --backup-db <dir_dest> --config config/app.json` |
| Benchmark Binary v2 + Replay L2 | `build\release-x64\bin\app_headless.exe --benchmark` |

---

## 4. Procedure di Emergenza e Sblocco Controllato Live

1. **Arresto di Emergenza (`Kill Switch HARD`)**:
   * Premere **`KILL SWITCH`** nella Top Bar GUI: il Core registra `kill_switch_latched = true` su `journal.db`, blocca tutti i nuovi ordini (`R00`) e chiude esclusivamente posizioni/pendenti con bit 30 (`0x40000000`).
   * Verifica obbligatoria su blotter MT5 prima di premere **`RESET KS`** per riabilitare nuovi ingressi.
2. **Errore Porta `26500` Occupata (`SO_EXCLUSIVEADDRUSE`)**:
   * Verificare processi residui (`app_gui.exe` / `app_headless.exe`) in esecuzione sulla porta locale `26500` e terminare l'istanza duplicata; non eseguire mai due engine in ascolto sulla medesima porta.
3. **Crash Diagnostico Nativo**:
   * Consultare il file `` `.dmp` `` generato automaticamente in `` `logs/` `` tramite `DbgHelp.dll` e gli ultimi eventi in `` `logs/execution_YYYY-MM-DD.jsonl` ``.
4. **Promozione Controllata verso Conto `LIVE`**:
   * Mantenere `allow_live_trading: false` durante test UI e strategici (`TickmillEU-Live` resta in **sola lettura**).
   * Abilitare `allow_live_trading: true` in `config/app.json` solo dopo aver superato le verifiche live su Demo elencate in [VER-01](../07_verifica_qualifica/VER-01_collaudo_integrale_m0_m6_e_benchmark.md) e [PLAN-01](../08_piani_e_manuali/PLAN-01_stato_milestone_m0_m6_e_roadmap_fase2.md).

---

## 5. Questioni Aperte e Decisioni Rinviate

* Redazione di uno script PowerShell opzionale per l'automazione del deploy periodico verso VPS Windows Server dotate di servizio `Mt5Supervisor` + `app_headless.exe`.
