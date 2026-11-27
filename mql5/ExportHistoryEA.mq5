//+------------------------------------------------------------------+
//|                                              ExportHistoryEA.mq5 |
//|     EA Read-Only per export storico M1 in sandbox [Tester]       |
//|     Privo di trading: streamma le barre M1 reali in FILE_COMMON  |
//+------------------------------------------------------------------+
#property copyright "CPP-TERMINAL / Bot26"
#property version   "2.00"

input string InpSubfolder = "cpp_history";

int      g_file_handle  = INVALID_HANDLE;
datetime g_last_bar_tm  = 0;
long     g_bars_written = 0;
int      g_digits       = 5;

void WriteDebugLine(const string msg)
{
   const string dbg_rel = InpSubfolder + "\\export_debug.txt";
   const int h = FileOpen(dbg_rel, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(h != INVALID_HANDLE)
   {
      FileWriteString(h, msg + "\r\n");
      FileClose(h);
   }
}

int OnInit()
{
   g_last_bar_tm  = 0;
   g_bars_written = 0;
   g_digits       = (int)SymbolInfoInteger(_Symbol, SYMBOL_DIGITS);
   if(g_digits <= 0)
      g_digits = 5;

   WriteDebugLine(StringFormat("TESTER_INIT;%s;%d", _Symbol, MQLInfoInteger(MQL_TESTER) ? 1 : 0));

   const string rel_path = InpSubfolder + "\\" + _Symbol + "_M1.csv";
   g_file_handle = FileOpen(rel_path, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(g_file_handle == INVALID_HANDLE)
   {
      PrintFormat("[ExportHistoryEA] Errore apertura FILE_COMMON\\%s (err=%d)", rel_path, GetLastError());
      return(INIT_FAILED);
   }

   FileWriteString(g_file_handle, "time_msc,open,high,low,close,tick_volume,spread_pts\r\n");
   return(INIT_SUCCEEDED);
}

void OnTick()
{
   if(g_file_handle == INVALID_HANDLE)
      return;

   MqlRates r[];
   ArraySetAsSeries(r, true);
   if(CopyRates(_Symbol, PERIOD_M1, 1, 1, r) != 1)
      return;

   if(r[0].time <= g_last_bar_tm)
      return;

   g_last_bar_tm = r[0].time;
   const long tm_msc = (long)r[0].time * 1000;
   const string line = StringFormat("%I64d,%.*f,%.*f,%.*f,%.*f,%I64d,%d\r\n",
                                    tm_msc,
                                    g_digits, r[0].open,
                                    g_digits, r[0].high,
                                    g_digits, r[0].low,
                                    g_digits, r[0].close,
                                    (long)r[0].tick_volume,
                                    r[0].spread);
   FileWriteString(g_file_handle, line);
   ++g_bars_written;
}

void OnDeinit(const int reason)
{
   if(g_file_handle != INVALID_HANDLE)
   {
      FileClose(g_file_handle);
      g_file_handle = INVALID_HANDLE;
   }

   const string done_rel = InpSubfolder + "\\export_done.txt";
   const int dh = FileOpen(done_rel, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(dh != INVALID_HANDLE)
   {
      FileWriteString(dh, StringFormat("OK;1/1;%I64d;%s\r\n", g_bars_written, _Symbol));
      FileClose(dh);
   }
   WriteDebugLine(StringFormat("TESTER_DONE;%s;bars=%I64d", _Symbol, g_bars_written));
}
//+------------------------------------------------------------------+
