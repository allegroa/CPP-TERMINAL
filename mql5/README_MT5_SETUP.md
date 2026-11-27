# Setup Gateway MT5 (`BridgeGatewayEA.mq5`) — Zero DLL

## 1. Configurazione Obbligatoria su Ogni Terminale MT5
1. **Whitelist TCP**: *Strumenti -> Opzioni -> Consiglieri Esperti*:
   - Spuntare **Consenti WebRequest per gli URL elencati**
   - Aggiungere **`127.0.0.1`** *(senza numero di porta)*
   - Spuntare **Consenti trading algoritmico**
   - Lasciare **DISABILITATO** *Consenti importazioni DLL*
2. **Copia File**: copiare `BridgeGatewayEA.mq5` e `Protocol.mqh` nella stessa cartella `MQL5\Experts\CPP-TERMINAL\` (oppure aprire e compilare con `F7` in MetaEditor).

## 2. Configurazione Dual-Chart (1 Istanza MT5 = 1 Login)
Aprire **2 grafici puliti** sul terminale MT5 (es. entrambi `EURUSD M1`):
1. **Chart 1**: caricare `BridgeGatewayEA` con `InpMode = MODE_DATA`, `InpHost = 127.0.0.1`, `InpPort = 26500`.
2. **Chart 2**: caricare `BridgeGatewayEA` con `InpMode = MODE_EXEC`, `InpHost = 127.0.0.1`, `InpPort = 26500`.
3. Incollare in **`InpSecret`** su entrambi i chart il segreto HMAC generato dal bottone **`COPIA HMAC`** nella barra superiore di `app_gui.exe` (oppure `app_headless.exe --print-secret`).

## 3. Multi-Login Simultaneo
Avviare un'altra installazione portabile (`terminal64.exe /portable`) loggata su un secondo conto Demo/Live e ripetere il punto 2 sullo stesso `127.0.0.1:26500` con lo stesso `InpSecret`. L'engine C++ distingue automaticamente le sessioni tramite `{ server, login }`.
