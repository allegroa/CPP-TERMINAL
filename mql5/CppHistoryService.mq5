//+------------------------------------------------------------------+
//|                                           CppHistoryService.mq5  |
//| Servizio MT5 in background per export M1 in FILE_COMMON senza    |
//| toccare i chart live di BridgeGatewayEA                          |
//+------------------------------------------------------------------+
#property service
#property copyright "CPP-TERMINAL / Bot26"
#property version   "1.00"

input string InpSymbols          = "EURUSD,XAUUSD,GBPUSD"; // Simboli di default
input int    InpDaysBack         = 730;                    // Giorni storici di default
input int    InpRefreshMinutes   = 360;                    // Aggiornamento periodico (minuti)
input string InpSubfolder        = "cpp_history";          // Cartella in FILE_COMMON

bool ExportRatesToCommon(const string sym_raw, const int days_back)
{
   string sym = sym_raw;
   StringTrimLeft(sym);
   StringTrimRight(sym);
   if(sym == "" || !SymbolSelect(sym, true))
      return false;

   const datetime to_dt   = TimeCurrent();
   const datetime from_dt = to_dt - (datetime)((long)days_back * 86400);
   MqlRates rates[];
   ArraySetAsSeries(rates, false);
   int copied = -1;
   for(int attempt = 0; attempt < 4 && !IsStopped(); ++attempt)
   {
      copied = CopyRates(sym, PERIOD_M1, from_dt, to_dt, rates);
      if(copied > 0)
         break;
      Sleep(500);
   }
   if(copied <= 0)
      return false;

   const string rel_path = InpSubfolder + "\\" + sym + "_M1.csv";
   const int handle = FileOpen(rel_path, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(handle == INVALID_HANDLE)
      return false;

   const int digits = (int)SymbolInfoInteger(sym, SYMBOL_DIGITS);
   FileWriteString(handle, "time_msc,open,high,low,close,tick_volume,spread_pts\r\n");
   for(int i = 0; i < copied; ++i)
   {
      const long tm_msc = (long)rates[i].time * 1000;
      const string line = StringFormat("%I64d,%.*f,%.*f,%.*f,%.*f,%I64d,%d\r\n",
                                       tm_msc,
                                       digits, rates[i].open,
                                       digits, rates[i].high,
                                       digits, rates[i].low,
                                       digits, rates[i].close,
                                       (long)rates[i].tick_volume,
                                       rates[i].spread);
      FileWriteString(handle, line);
   }
   FileClose(handle);
   PrintFormat("[CppHistoryService] Esportate %d barre M1 %s -> FILE_COMMON\\%s",
               copied, sym, rel_path);
   return true;
}

void ExportBatch(const string symbols_csv, const int days_back)
{
   string parts[];
   const int n = StringSplit(symbols_csv, ',', parts);
   for(int i = 0; i < n && !IsStopped(); ++i)
      ExportRatesToCommon(parts[i], days_back);
}

void ProcessOnDemandRequest()
{
   const string req_path = InpSubfolder + "\\export_request.txt";
   if(!FileIsExist(req_path, FILE_COMMON))
      return;

   int h = FileOpen(req_path, FILE_COMMON | FILE_READ | FILE_TXT | FILE_ANSI);
   if(h == INVALID_HANDLE)
      return;
   const string req_line = FileReadString(h);
   FileClose(h);
   FileDelete(req_path, FILE_COMMON);

   string syms = InpSymbols;
   int days = InpDaysBack;
   string tokens[];
   const int cnt = StringSplit(req_line, ';', tokens);
   if(cnt >= 1 && tokens[0] != "")
      syms = tokens[0];
   if(cnt >= 2)
   {
      const int parsed = (int)StringToInteger(tokens[1]);
      if(parsed > 0)
         days = parsed;
   }

   ExportBatch(syms, days);

   const string done_path = InpSubfolder + "\\export_done.txt";
   int dh = FileOpen(done_path, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(dh != INVALID_HANDLE)
   {
      FileWriteString(dh, TimeToString(TimeCurrent(), TIME_DATE | TIME_SECONDS) + " | " + syms + "\r\n");
      FileClose(dh);
   }
}

void OnStart()
{
   Print("[CppHistoryService] Avviato.");
   ExportBatch(InpSymbols, InpDaysBack);
   ulong last_refresh_ms = GetTickCount64();
   const ulong refresh_interval_ms = (ulong)MathMax(5, InpRefreshMinutes) * 60000ULL;

   while(!IsStopped())
   {
      ProcessOnDemandRequest();
      const ulong now_ms = GetTickCount64();
      if((now_ms - last_refresh_ms) >= refresh_interval_ms)
      {
         last_refresh_ms = now_ms;
         ExportBatch(InpSymbols, InpDaysBack);
      }
      Sleep(5000);
   }
   Print("[CppHistoryService] Arrestato.");
}
//+------------------------------------------------------------------+
