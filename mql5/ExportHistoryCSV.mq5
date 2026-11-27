//+------------------------------------------------------------------+
//|                                            ExportHistoryCSV.mq5  |
//|        Esporta barre M1 (OHLCV + Spread reale) in FILE_COMMON    |
//|        Modalita' automatica cold-start + on-demand unattended    |
//+------------------------------------------------------------------+
#property copyright "CPP-TERMINAL / Bot26"
#property version   "1.10"

input string InpSymbols   = "EURUSD,XAUUSD,GBPUSD"; // Simboli separati da virgola
input int    InpDaysBack  = 730;                    // Giorni di storico M1 da esportare
input string InpSubfolder = "cpp_history";          // Sottocartella dentro FILE_COMMON

bool WaitForBrokerConnection(const int max_wait_ms)
{
   int waited = 0;
   while(waited < max_wait_ms && !IsStopped())
   {
      if(TerminalInfoInteger(TERMINAL_CONNECTED) != 0 && TimeCurrent() > 0)
         return true;
      Sleep(250);
      waited += 250;
   }
   return (TerminalInfoInteger(TERMINAL_CONNECTED) != 0 && TimeCurrent() > 0);
}

int ExportSymbolM1(const string symbol, const int days_back, const string subfolder)
{
   string sym = symbol;
   StringTrimLeft(sym);
   StringTrimRight(sym);
   if(sym == "")
      return 0;

   if(!SymbolSelect(sym, true))
   {
      PrintFormat("[ExportHistoryCSV] Simbolo non trovato nel MarketWatch: %s", sym);
      return 0;
   }

   const datetime to_dt   = TimeCurrent();
   const datetime from_dt = to_dt - (datetime)((long)days_back * 86400);

   MqlRates rates[];
   ArraySetAsSeries(rates, false);
   int copied = 0;
   int prev_copied = -1;
   int stable_hits = 0;

   // Attesa sincronizzazione fino a 20s finche' il conteggio barre si stabilizza
   for(int attempt = 0; attempt < 40 && !IsStopped(); ++attempt)
   {
      copied = CopyRates(sym, PERIOD_M1, from_dt, to_dt, rates);
      const bool synced = (SeriesInfoInteger(sym, PERIOD_M1, SERIES_SYNCHRONIZED) != 0);
      if(copied > 0 && synced)
      {
         if(copied == prev_copied)
         {
            ++stable_hits;
            if(stable_hits >= 1)
               break;
         }
         else
         {
            stable_hits = 0;
         }
         prev_copied = copied;
      }
      Sleep(500);
   }

   if(copied <= 0)
   {
      copied = CopyRates(sym, PERIOD_M1, from_dt, to_dt, rates);
   }
   if(copied <= 0)
   {
      PrintFormat("[ExportHistoryCSV] CopyRates fallita per %s (err=%d)", sym, GetLastError());
      return 0;
   }

   const string rel_path = subfolder + "\\" + sym + "_M1.csv";
   const int handle = FileOpen(rel_path, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(handle == INVALID_HANDLE)
   {
      PrintFormat("[ExportHistoryCSV] Impossibile aprire FILE_COMMON\\%s (err=%d)", rel_path, GetLastError());
      return 0;
   }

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

   PrintFormat("[ExportHistoryCSV] Esportate %d barre M1 di %s in FILE_COMMON\\%s",
               copied, sym, rel_path);
   return copied;
}

void OnStart()
{
   WaitForBrokerConnection(15000);

   string syms_str = InpSymbols;
   int    days_req = InpDaysBack;

   const string req_rel = InpSubfolder + "\\export_request.txt";
   if(FileIsExist(req_rel, FILE_COMMON))
   {
      const int rh = FileOpen(req_rel, FILE_COMMON | FILE_READ | FILE_TXT | FILE_ANSI);
      if(rh != INVALID_HANDLE)
      {
         const string req_line = FileReadString(rh);
         FileClose(rh);
         string tok[];
         const int cnt = StringSplit(req_line, ';', tok);
         if(cnt >= 1 && tok[0] != "")
            syms_str = tok[0];
         if(cnt >= 2)
         {
            const int d = (int)StringToInteger(tok[1]);
            if(d > 0)
               days_req = d;
         }
      }
      FileDelete(req_rel, FILE_COMMON);
   }

   string parts[];
   const int n = StringSplit(syms_str, ',', parts);
   int ok_count = 0;
   long total_bars = 0;
   for(int i = 0; i < n && !IsStopped(); ++i)
   {
      const int bars = ExportSymbolM1(parts[i], days_req, InpSubfolder);
      if(bars > 0)
      {
         ++ok_count;
         total_bars += bars;
      }
   }

   const string done_rel = InpSubfolder + "\\export_done.txt";
   const int dh = FileOpen(done_rel, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(dh != INVALID_HANDLE)
   {
      FileWriteString(dh, StringFormat("OK;%d/%d;%I64d;%s\r\n",
                                       ok_count, n, total_bars, syms_str));
      FileClose(dh);
   }
   PrintFormat("[ExportHistoryCSV] Completato: %d/%d simboli (%I64d barre).", ok_count, n, total_bars);
}
//+------------------------------------------------------------------+
