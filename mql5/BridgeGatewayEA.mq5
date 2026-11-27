//+------------------------------------------------------------------+
//| BridgeGatewayEA.mq5 — Thin Client Gateway MQL5 (Zero DLL)        |
//| Caricare su 2 chart per istanza MT5: InpMode=DATA e InpMode=EXEC |
//+------------------------------------------------------------------+
#property copyright "CPP-TERMINAL"
#property version   "1.00"
#property strict

#include "Protocol.mqh"

enum ENUM_GATEWAY_MODE
{
   MODE_DATA = 0, // Stream tick multi-simbolo, snapshot account, history
   MODE_EXEC = 1  // Liveness PING/PONG, comandi, gestione fail-safe
};

input ENUM_GATEWAY_MODE InpMode        = MODE_DATA;     // Modalita' canale (DATA oppure EXEC)
input string            InpHost        = "127.0.0.1";   // Host server C++ (aggiungere in WebRequest URL)
input int               InpPort        = 26500;         // Porta TCP server C++
input string            InpSecret      = "";            // Segreto HMAC (copiare da GUI 'COPIA HMAC')
input int               InpTimerMs     = 15;            // Frequenza timer ms (10-20ms consigliato)
input int               InpSnapshotMs  = 1000;          // Intervallo snapshot conto in ms
input string            InpSymbolsCsv  = "EURUSD,GBPUSD,USDJPY,USDCHF,AUDUSD,NZDUSD,USDCAD,EURGBP,EURJPY,EURCHF,EURAUD,EURNZD,EURCAD,GBPJPY,GBPCHF,GBPAUD,GBPCAD,AUDJPY,AUDCAD,NZDJPY"; // 20 coppie FX-G8 (ARC-02/ALG-06)
input bool              InpBinaryTicks = true;          // Negoziazione forzata Binary v2 LE (TickV2 50B)

// Stato connessione e protocollo
int           g_sock             = INVALID_HANDLE;
bool          g_authenticated    = false;
uint          g_epoch            = 1;
uint          g_stream_seq       = 0;
int           g_heartbeat_ms     = 1000;
int           g_snapshot_ms      = 1000;
int           g_failsafe_ms      = 5000;
string        g_failsafe_action  = "FREEZE"; // NONE | FREEZE | CLOSE_OWN
uint          g_max_frame_bytes  = CT_MAX_FRAME_DEFAULT;
ulong         g_last_rx_ms       = 0;
ulong         g_last_snapshot_ms = 0;
ulong         g_next_retry_ms    = 0;
int           g_backoff_ms       = 500;
bool          g_failsafe_fired   = false;
CTFrameReader g_reader;

// Stato multi-simbolo DATA con dedup su (time_msc, bid, ask, vol)
string g_symbols[];
long   g_last_tick_msc[];
double g_last_bid[];
double g_last_ask[];
ulong  g_last_vol[];

void ResetSymbolCursors();
void SendAccountSnapshot();

ulong g_last_hist_req_poll_ms = 0;

void ProcessCppHistoryExportRequest(const ulong now_ms)
{
   if(InpMode != MODE_DATA)
      return;
   if(now_ms >= g_last_hist_req_poll_ms && (now_ms - g_last_hist_req_poll_ms) < 1000)
      return;
   g_last_hist_req_poll_ms = now_ms;

   const string req_rel = "cpp_history\\export_request.txt";
   if(!FileIsExist(req_rel, FILE_COMMON))
      return;

   string syms_str = "EURUSD,XAUUSD,GBPUSD";
   int    days_req = 730;
   const int rh = FileOpen(req_rel, FILE_COMMON | FILE_READ | FILE_TXT | FILE_ANSI);
   if(rh != INVALID_HANDLE)
   {
      const string line = FileReadString(rh);
      FileClose(rh);
      string tok[];
      const int cnt = StringSplit(line, ';', tok);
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

   string parts[];
   const int n = StringSplit(syms_str, ',', parts);
   int  ok_count   = 0;
   long total_bars = 0;
   const datetime to_dt   = TimeCurrent();
   const datetime from_dt = to_dt - (datetime)((long)days_req * 86400);
   const int      max_bars = (int)MathMin(1000000, MathMax(50000, days_req * 1440));

   for(int i = 0; i < n; ++i)
   {
      string sym = parts[i];
      StringTrimLeft(sym);
      StringTrimRight(sym);
      if(sym == "" || !SymbolSelect(sym, true))
         continue;

      MqlRates rates[];
      ArraySetAsSeries(rates, false);
      int copied = 0;
      for(int attempt = 0; attempt < 5; ++attempt)
      {
         copied = (to_dt > 0) ? CopyRates(sym, PERIOD_M1, from_dt, to_dt, rates) : 0;
         if(copied > 0)
            break;
         Sleep(200);
      }
      if(copied < 5000)
      {
         MqlRates fb_rates[];
         ArraySetAsSeries(fb_rates, false);
         const int fb = CopyRates(sym, PERIOD_M1, 0, max_bars, fb_rates);
         if(fb > copied)
         {
            ArrayCopy(rates, fb_rates);
            copied = fb;
         }
      }
      if(copied <= 0)
         continue;

      const string csv_rel = "cpp_history\\" + sym + "_M1.csv";
      const int ch = FileOpen(csv_rel, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
      if(ch == INVALID_HANDLE)
         continue;

      const int digits = (int)SymbolInfoInteger(sym, SYMBOL_DIGITS);
      FileWriteString(ch, "time_msc,open,high,low,close,tick_volume,spread_pts\r\n");
      for(int k = 0; k < copied; ++k)
      {
         const long tm_msc = (long)rates[k].time * 1000;
         const string row = StringFormat("%I64d,%.*f,%.*f,%.*f,%.*f,%I64d,%d\r\n",
                                         tm_msc,
                                         digits, rates[k].open,
                                         digits, rates[k].high,
                                         digits, rates[k].low,
                                         digits, rates[k].close,
                                         (long)rates[k].tick_volume,
                                         rates[k].spread);
         FileWriteString(ch, row);
      }
      FileClose(ch);
      ++ok_count;
      total_bars += copied;
      PrintFormat("[BridgeGatewayEA] Export M1 completato: %s (%d barre)", sym, copied);
   }

   const string done_rel = "cpp_history\\export_done.txt";
   const int dh = FileOpen(done_rel, FILE_COMMON | FILE_WRITE | FILE_TXT | FILE_ANSI);
   if(dh != INVALID_HANDLE)
   {
      FileWriteString(dh, StringFormat("OK;%d/%d;%I64d;%s\r\n", ok_count, n, total_bars, syms_str));
      FileClose(dh);
   }
}

// Ring dedup persistente su file binario locale (no GlobalVariable: zero perdita a 53 bit)
#define CT_DEDUP_RING_SIZE 256
#define CT_ASYNC_POOL_SIZE 64

struct CTDedupRecord
{
   ulong coid;
   int   retcode;
   int   reserved;
   ulong order_ticket;
   ulong position_id;
   ulong deal_ticket;
   uint  request_id;
   uint  magic32;
   long  ts_srv;
};

struct CTAsyncSlot
{
   bool  active;
   uint  req_id;
   ulong coid;
   uint  request_id;
   uint  magic32;
   ulong created_ms;
};

CTDedupRecord g_dedup_ring[CT_DEDUP_RING_SIZE];
int           g_dedup_cursor = 0;
CTAsyncSlot   g_async_slots[CT_ASYNC_POOL_SIZE];

string GetDedupFileName()
{
   return "cpp_term_dedup_" + IntegerToString(AccountInfoInteger(ACCOUNT_LOGIN)) + ".bin";
}

void ClearDedupRing()
{
   g_dedup_cursor = 0;
   for(int i = 0; i < CT_DEDUP_RING_SIZE; ++i)
      ZeroMemory(g_dedup_ring[i]);
   for(int i = 0; i < CT_ASYNC_POOL_SIZE; ++i)
      ZeroMemory(g_async_slots[i]);
}

void LoadDedupRing()
{
   ClearDedupRing();
   const int fh = FileOpen(GetDedupFileName(), FILE_READ | FILE_BIN);
   if(fh == INVALID_HANDLE)
      return;
   if(!FileIsEnding(fh))
      g_dedup_cursor = (int)MathMax(0, MathMin(CT_DEDUP_RING_SIZE - 1, FileReadInteger(fh, INT_VALUE)));
   for(int i = 0; i < CT_DEDUP_RING_SIZE && !FileIsEnding(fh); ++i)
      FileReadStruct(fh, g_dedup_ring[i]);
   FileClose(fh);
}

void SaveDedupRing()
{
   const int fh = FileOpen(GetDedupFileName(), FILE_WRITE | FILE_BIN);
   if(fh == INVALID_HANDLE)
      return;
   FileWriteInteger(fh, g_dedup_cursor, INT_VALUE);
   for(int i = 0; i < CT_DEDUP_RING_SIZE; ++i)
      FileWriteStruct(fh, g_dedup_ring[i]);
   FileClose(fh);
}

int FindDedupIndex(const ulong coid)
{
   if(coid == 0)
      return -1;
   for(int i = 0; i < CT_DEDUP_RING_SIZE; ++i)
   {
      if(g_dedup_ring[i].coid == coid)
         return i;
   }
   return -1;
}

void UpsertDedupRecord(const ulong coid,
                       const int retcode,
                       const ulong order_ticket,
                       const ulong position_id,
                       const ulong deal_ticket,
                       const uint request_id,
                       const uint magic32)
{
   if(coid == 0)
      return;
   int idx = FindDedupIndex(coid);
   if(idx < 0)
   {
      idx = g_dedup_cursor;
      g_dedup_cursor = (g_dedup_cursor + 1) % CT_DEDUP_RING_SIZE;
   }
   g_dedup_ring[idx].coid         = coid;
   g_dedup_ring[idx].retcode      = retcode;
   g_dedup_ring[idx].reserved     = 1;
   g_dedup_ring[idx].order_ticket = order_ticket;
   g_dedup_ring[idx].position_id  = position_id;
   g_dedup_ring[idx].deal_ticket  = deal_ticket;
   g_dedup_ring[idx].request_id   = request_id;
   g_dedup_ring[idx].magic32      = magic32;
   g_dedup_ring[idx].ts_srv       = (long)TimeCurrent();
   SaveDedupRing();
}

void RegisterAsyncSlot(const uint req_id, const ulong coid, const uint request_id, const uint magic32)
{
   for(int i = 0; i < CT_ASYNC_POOL_SIZE; ++i)
   {
      if(!g_async_slots[i].active)
      {
         g_async_slots[i].active     = true;
         g_async_slots[i].req_id     = req_id;
         g_async_slots[i].coid       = coid;
         g_async_slots[i].request_id = request_id;
         g_async_slots[i].magic32    = magic32;
         g_async_slots[i].created_ms = GetTickCount64();
         return;
      }
   }
}

bool IsManagedMagicVal(const long magic)
{
   return magic > 0 && (((ulong)magic) & (ulong)0x40000000) != 0;
}

ulong ElapsedMs(const ulong now_ms, const ulong past_ms)
{
   return (now_ms >= past_ms) ? (now_ms - past_ms) : 0;
}

void InitDefaultSymbolsFromCsv(const string csv)
{
   string parts[];
   const int n = StringSplit(csv, ',', parts);
   ArrayResize(g_symbols, 0);
   for(int i = 0; i < n; ++i)
   {
      string sym = parts[i];
      StringTrimLeft(sym);
      StringTrimRight(sym);
      if(StringLen(sym) > 0)
      {
         if(!SymbolSelect(sym, true))
            PrintFormat("[BridgeGatewayEA] Simbolo non trovato sul broker: %s", sym);
         const int sz = ArraySize(g_symbols);
         ArrayResize(g_symbols, sz + 1);
         g_symbols[sz] = sym;
      }
   }
   ResetSymbolCursors();
}

void ResetSymbolCursors()
{
   const int n = ArraySize(g_symbols);
   ArrayResize(g_last_tick_msc, n);
   ArrayResize(g_last_bid, n);
   ArrayResize(g_last_ask, n);
   ArrayResize(g_last_vol, n);
   for(int i = 0; i < n; ++i)
   {
      MqlTick latest;
      if(SymbolInfoTick(g_symbols[i], latest) && latest.time_msc > 0)
         g_last_tick_msc[i] = latest.time_msc;
      else
         g_last_tick_msc[i] = (long)TimeCurrent() * 1000;
      g_last_bid[i] = 0.0;
      g_last_ask[i] = 0.0;
      g_last_vol[i] = 0;
   }
}

void CloseGatewaySocket(const bool schedule_backoff)
{
   if(g_sock != INVALID_HANDLE)
   {
      SocketClose(g_sock);
      g_sock = INVALID_HANDLE;
   }
   g_authenticated = false;
   g_reader.Reset();

   if(schedule_backoff)
   {
      g_next_retry_ms = GetTickCount64() + (ulong)g_backoff_ms;
      g_backoff_ms = MathMin(5000, g_backoff_ms * 2);
   }
}

bool TryConnectSocket()
{
   if(StringLen(InpSecret) == 0)
   {
      Print("[BridgeGatewayEA] InpSecret vuoto: copiare il segreto HMAC dalla GUI C++.");
      g_next_retry_ms = GetTickCount64() + 5000;
      return false;
   }

   g_sock = SocketCreate();
   if(g_sock == INVALID_HANDLE)
   {
      PrintFormat("[BridgeGatewayEA] SocketCreate fallita, err=%d", GetLastError());
      CloseGatewaySocket(true);
      return false;
   }

   if(!SocketConnect(g_sock, InpHost, (uint)InpPort, 1000))
   {
      const int err = GetLastError();
      if(err == 4014)
         Print("[BridgeGatewayEA] ERRORE 4014: aggiungere '127.0.0.1' in Strumenti->Opzioni->Consiglieri Esperti->WebRequest URL.");
      CloseGatewaySocket(true);
      return false;
   }

   g_reader.Reset();
   g_authenticated = false;
   g_last_rx_ms = GetTickCount64();
   g_backoff_ms = 500;
   return true;
}

string GetMarginModeString()
{
   const ENUM_ACCOUNT_MARGIN_MODE mm = (ENUM_ACCOUNT_MARGIN_MODE)AccountInfoInteger(ACCOUNT_MARGIN_MODE);
   if(mm == ACCOUNT_MARGIN_MODE_RETAIL_NETTING) return "NETTING";
   if(mm == ACCOUNT_MARGIN_MODE_EXCHANGE)       return "EXCHANGE";
   return "HEDGING";
}

string GetTradeModeString()
{
   const ENUM_ACCOUNT_TRADE_MODE tm = (ENUM_ACCOUNT_TRADE_MODE)AccountInfoInteger(ACCOUNT_TRADE_MODE);
   if(tm == ACCOUNT_TRADE_MODE_REAL) return "LIVE";
   return "DEMO";
}

bool SendJsonPacket(const uchar msg_type, const ushort flags, const uint seq_or_req, const string json_payload)
{
   if(g_sock == INVALID_HANDLE)
      return false;

   const uchar ch = (InpMode == MODE_DATA) ? (uchar)CT_CH_DATA : (uchar)CT_CH_EXEC;
   uchar packet[];
   CT_BuildFramePacket(msg_type, flags, ch, (uchar)(g_epoch & 0xFF), seq_or_req, json_payload, packet);
   if(!CT_SocketSendPacket(g_sock, packet))
   {
      CloseGatewaySocket(true);
      return false;
   }
   return true;
}

bool SendChunkedJsonPacket(const uchar msg_type, const ushort flags, const uint seq_or_req, const string json_payload)
{
   if(g_sock == INVALID_HANDLE)
      return false;

   const uchar ch = (InpMode == MODE_DATA) ? (uchar)CT_CH_DATA : (uchar)CT_CH_EXEC;
   if(!CT_SendChunkedJsonPacket(g_sock, msg_type, flags, ch, (uchar)(g_epoch & 0xFF), seq_or_req, json_payload, g_max_frame_bytes))
   {
      CloseGatewaySocket(true);
      return false;
   }
   return true;
}

void HandleAuthChallenge(const string payload)
{
   const string nonce = CT_JsonGetString(payload, "nonce_hex", "");
   if(StringLen(nonce) == 0)
   {
      CloseGatewaySocket(true);
      return;
   }

   const long   login       = AccountInfoInteger(ACCOUNT_LOGIN);
   const string server      = AccountInfoString(ACCOUNT_SERVER);
   const string currency    = AccountInfoString(ACCOUNT_CURRENCY);
   const long   leverage    = AccountInfoInteger(ACCOUNT_LEVERAGE);
   const int    ch          = (InpMode == MODE_DATA) ? CT_CH_DATA : CT_CH_EXEC;
   const string hmac_input  = CT_BuildHelloHmacInput(nonce, login, server, ch);
   const string hmac_hex    = CT_HmacSha256Hex(InpSecret, hmac_input);
   const bool   dom_ok      = (ArraySize(g_symbols) > 0) ? MarketBookAdd(g_symbols[0]) : false;
   if(dom_ok && ArraySize(g_symbols) > 0)
      MarketBookRelease(g_symbols[0]);

   string hello = "{";
   hello += "\"login\":" + IntegerToString(login) + ",";
   hello += "\"server\":\"" + CT_JsonEscape(server) + "\",";
   hello += "\"currency\":\"" + CT_JsonEscape(currency) + "\",";
   hello += "\"leverage\":" + IntegerToString(leverage) + ",";
   hello += "\"trade_mode\":\"" + GetTradeModeString() + "\",";
   hello += "\"margin_mode\":\"" + GetMarginModeString() + "\",";
   hello += "\"channel\":\"" + CT_ChannelToString(ch) + "\",";
   hello += "\"hmac\":\"" + hmac_hex + "\",";
   hello += "\"proto_max\":1,";
   hello += "\"features\":0,";
   hello += "\"terminal_build\":" + IntegerToString(TerminalInfoInteger(TERMINAL_BUILD)) + ",";
   hello += "\"ea_version\":\"1.00\",";
   hello += "\"symbol_suffix\":\"\",";
   hello += "\"dom_supported\":" + string(dom_ok ? "true" : "false");
   hello += "}";

   SendJsonPacket((uchar)CT_MSG_HELLO, (ushort)CT_FLAG_PRIORITY, ++g_stream_seq, hello);
}

void HandleHelloAck(const string payload)
{
   const bool accepted = CT_JsonGetBool(payload, "accepted", false);
   if(!accepted)
   {
      const string reason = CT_JsonGetString(payload, "reason", "UNKNOWN");
      PrintFormat("[BridgeGatewayEA] HELLO rifiutato dal server C++: %s", reason);
      CloseGatewaySocket(true);
      return;
   }

   g_authenticated   = true;
   g_failsafe_fired  = false;
   g_epoch           = (uint)CT_JsonGetLong(payload, "epoch", 1);
   g_heartbeat_ms    = (int)MathMax(250, CT_JsonGetLong(payload, "heartbeat_ms", 1000));
   g_snapshot_ms     = (int)MathMax(250, CT_JsonGetLong(payload, "snapshot_ms", 1000));
   g_failsafe_ms     = (int)MathMax(1000, CT_JsonGetLong(payload, "ping_timeout_ms", 5000));
   g_failsafe_action = CT_JsonGetString(payload, "action", "FREEZE");
   const long max_fb = CT_JsonGetLong(payload, "max_frame_bytes", CT_MAX_FRAME_DEFAULT);
   if(max_fb > 0)
   {
      g_max_frame_bytes = (uint)max_fb;
      g_reader.SetMaxFrameBytes(g_max_frame_bytes);
   }

   if(InpMode == MODE_DATA)
   {
      string subs[];
      if(CT_JsonGetStringArray(payload, "subscribe_symbols", subs) > 0)
      {
         ArrayResize(g_symbols, ArraySize(subs));
         for(int i = 0; i < ArraySize(subs); ++i)
         {
            g_symbols[i] = subs[i];
            if(!SymbolSelect(g_symbols[i], true))
               PrintFormat("[BridgeGatewayEA] Simbolo non trovato sul broker: %s", g_symbols[i]);
         }
         ResetSymbolCursors();
      }
      SendAccountSnapshot();
   }

   PrintFormat("[BridgeGatewayEA] Autenticato [%s] su %s:%lld (epoch=%u)",
               CT_ChannelToString(InpMode == MODE_DATA ? CT_CH_DATA : CT_CH_EXEC),
               AccountInfoString(ACCOUNT_SERVER),
               AccountInfoInteger(ACCOUNT_LOGIN),
               g_epoch);
   g_last_rx_ms = GetTickCount64();
   g_last_snapshot_ms = g_last_rx_ms;
}

void HandlePing(const uint req_id, const string payload)
{
   const long t_pc_send = CT_JsonGetLong(payload, "t_pc_send", 0);
   const long t_srv_ms  = (long)TimeCurrent() * 1000;
   const bool term_conn = (TerminalInfoInteger(TERMINAL_CONNECTED) != 0);
   const bool ta_term   = (TerminalInfoInteger(TERMINAL_TRADE_ALLOWED) != 0);
   const bool ta_mql    = (MQLInfoInteger(MQL_TRADE_ALLOWED) != 0);
   const bool ta_acc    = (AccountInfoInteger(ACCOUNT_TRADE_ALLOWED) != 0);
   const bool ta_exp    = (AccountInfoInteger(ACCOUNT_TRADE_EXPERT) != 0);
   const long ping_us   = TerminalInfoInteger(TERMINAL_PING_LAST);

   string pong = "{";
   pong += "\"t_pc_send\":" + IntegerToString(t_pc_send) + ",";
   pong += "\"t_srv\":" + IntegerToString(t_srv_ms) + ",";
   pong += "\"t_pc_recv\":0,";
   pong += "\"terminal_connected\":" + string(term_conn ? "true" : "false") + ",";
   pong += "\"trade_allowed\":{";
   pong += "\"terminal\":" + string(ta_term ? "true" : "false") + ",";
   pong += "\"mql\":" + string(ta_mql ? "true" : "false") + ",";
   pong += "\"account\":" + string(ta_acc ? "true" : "false") + ",";
   pong += "\"expert\":" + string(ta_exp ? "true" : "false") + "},";
   pong += "\"ping_last_us\":" + IntegerToString(ping_us);
   pong += "}";

   SendJsonPacket((uchar)CT_MSG_PONG, (ushort)CT_FLAG_PRIORITY, req_id, pong);
}

void HandleGetOpenPositions(const uint req_id)
{
   string arr = "[";
   const int total = PositionsTotal();
   bool first = true;
   for(int i = 0; i < total; ++i)
   {
      const ulong ticket = PositionGetTicket(i);
      if(ticket == 0)
         continue;
      if(!first)
         arr += ",";
      first = false;

      const long   magic    = PositionGetInteger(POSITION_MAGIC);
      const long   pos_id   = PositionGetInteger(POSITION_IDENTIFIER);
      const string sym      = PositionGetString(POSITION_SYMBOL);
      const long   ptype    = PositionGetInteger(POSITION_TYPE);
      const double vol      = PositionGetDouble(POSITION_VOLUME);
      const double px       = PositionGetDouble(POSITION_PRICE_OPEN);
      const double sl       = PositionGetDouble(POSITION_SL);
      const double tp       = PositionGetDouble(POSITION_TP);
      const double pnl      = PositionGetDouble(POSITION_PROFIT);
      const double swap     = PositionGetDouble(POSITION_SWAP);
      const long   time_msc = PositionGetInteger(POSITION_TIME_MSC);
      const string comment  = PositionGetString(POSITION_COMMENT);

      arr += "{";
      arr += "\"ticket\":" + IntegerToString((long)ticket) + ",";
      arr += "\"position_id\":" + IntegerToString(pos_id) + ",";
      arr += "\"magic\":" + IntegerToString(magic) + ",";
      arr += "\"symbol\":\"" + CT_JsonEscape(sym) + "\",";
      arr += "\"side\":\"" + string(ptype == POSITION_TYPE_BUY ? "BUY" : "SELL") + "\",";
      arr += "\"volume\":" + DoubleToString(vol, 4) + ",";
      arr += "\"price_open\":" + DoubleToString(px, 6) + ",";
      arr += "\"sl\":" + DoubleToString(sl, 6) + ",";
      arr += "\"tp\":" + DoubleToString(tp, 6) + ",";
      arr += "\"profit\":" + DoubleToString(pnl, 2) + ",";
      arr += "\"swap\":" + DoubleToString(swap, 2) + ",";
      arr += "\"time_msc\":" + IntegerToString(time_msc) + ",";
      arr += "\"comment\":\"" + CT_JsonEscape(comment) + "\"";
      arr += "}";
   }
   arr += "]";

   string reply = "{";
   reply += "\"req_id\":" + IntegerToString((long)req_id) + ",";
   reply += "\"ok\":true,";
   reply += "\"dedup_hit\":false,";
   reply += "\"retcode\":0,";
   reply += "\"err_msg\":\"\",";
   reply += "\"data\":{\"positions\":" + arr + "}";
   reply += "}";

   SendChunkedJsonPacket((uchar)CT_MSG_CMD_REPLY, (ushort)CT_FLAG_PRIORITY, req_id, reply);
}

void SendCmdReplyFields(const uint req_id,
                        const bool ok,
                        const bool dedup_hit,
                        const int retcode,
                        const ulong order_ticket,
                        const ulong deal_ticket,
                        const ulong position_id,
                        const uint request_id,
                        const string err_msg,
                        const string data_json = "{}")
{
   string r = "{";
   r += "\"req_id\":" + IntegerToString((long)req_id) + ",";
   r += "\"ok\":" + string(ok ? "true" : "false") + ",";
   r += "\"dedup_hit\":" + string(dedup_hit ? "true" : "false") + ",";
   r += "\"retcode\":" + IntegerToString(retcode) + ",";
   r += "\"order_ticket\":" + IntegerToString((long)order_ticket) + ",";
   r += "\"deal_ticket\":" + IntegerToString((long)deal_ticket) + ",";
   r += "\"position_id\":" + IntegerToString((long)position_id) + ",";
   r += "\"request_id\":" + IntegerToString((long)request_id) + ",";
   r += "\"err_msg\":\"" + CT_JsonEscape(err_msg) + "\",";
   r += "\"data\":" + data_json;
   r += "}";
   SendJsonPacket((uchar)CT_MSG_CMD_REPLY, (ushort)CT_FLAG_PRIORITY, req_id, r);
}

ENUM_ORDER_TYPE_FILLING ParseFillingModeStr(const string f_str, const string sym)
{
   if(f_str == "IOC")    return ORDER_FILLING_IOC;
   if(f_str == "FOK")    return ORDER_FILLING_FOK;
   if(f_str == "RETURN") return ORDER_FILLING_RETURN;
   return ResolveFillingMode(sym);
}

void HandleGetPendingOrders(const uint req_id)
{
   string arr = "[";
   const int total = OrdersTotal();
   bool first = true;
   for(int i = 0; i < total; ++i)
   {
      const ulong ticket = OrderGetTicket(i);
      if(ticket == 0)
         continue;
      if(!first)
         arr += ",";
      first = false;

      const long   magic    = OrderGetInteger(ORDER_MAGIC);
      const string sym      = OrderGetString(ORDER_SYMBOL);
      const long   otype    = OrderGetInteger(ORDER_TYPE);
      const double vol      = OrderGetDouble(ORDER_VOLUME_CURRENT);
      const double px       = OrderGetDouble(ORDER_PRICE_OPEN);
      const double sl       = OrderGetDouble(ORDER_SL);
      const double tp       = OrderGetDouble(ORDER_TP);
      const long   time_msc = OrderGetInteger(ORDER_TIME_SETUP_MSC);
      const string comment  = OrderGetString(ORDER_COMMENT);

      arr += "{";
      arr += "\"ticket\":" + IntegerToString((long)ticket) + ",";
      arr += "\"magic\":" + IntegerToString(magic) + ",";
      arr += "\"symbol\":\"" + CT_JsonEscape(sym) + "\",";
      arr += "\"type\":\"" + EnumToString((ENUM_ORDER_TYPE)otype) + "\",";
      arr += "\"volume\":" + DoubleToString(vol, 4) + ",";
      arr += "\"price_open\":" + DoubleToString(px, 6) + ",";
      arr += "\"sl\":" + DoubleToString(sl, 6) + ",";
      arr += "\"tp\":" + DoubleToString(tp, 6) + ",";
      arr += "\"time_msc\":" + IntegerToString(time_msc) + ",";
      arr += "\"comment\":\"" + CT_JsonEscape(comment) + "\"";
      arr += "}";
   }
   arr += "]";
   const string reply = "{\"req_id\":" + IntegerToString((long)req_id) +
                        ",\"ok\":true,\"dedup_hit\":false,\"retcode\":0,\"err_msg\":\"\",\"data\":{\"orders\":" + arr + "}}";
   SendChunkedJsonPacket((uchar)CT_MSG_CMD_REPLY, (ushort)CT_FLAG_PRIORITY, req_id, reply);
}

void HandleGetDealsHistory(const uint req_id, const string payload)
{
   const long from_msc = CT_JsonGetLong(payload, "from_time_msc", 0);
   const datetime from_dt = (from_msc > 0) ? (datetime)(from_msc / 1000) : (TimeCurrent() - 86400 * 30);
   const datetime to_dt   = TimeCurrent() + 60;

   if(!HistorySelect(from_dt, to_dt))
   {
      SendCmdReplyFields(req_id, false, false, GetLastError(), 0, 0, 0, 0, "HistorySelect fallita");
      return;
   }

   const int total = HistoryDealsTotal();
   const int start_idx = MathMax(0, total - 500);
   string arr = "[";
   if(total > start_idx)
      StringReserve(arr, (total - start_idx) * 220);

   bool first = true;
   for(int i = start_idx; i < total; ++i)
   {
      const ulong ticket = HistoryDealGetTicket(i);
      if(ticket == 0)
         continue;
      if(!first)
         arr += ",";
      first = false;

      const long   order_tk = HistoryDealGetInteger(ticket, DEAL_ORDER);
      const long   pos_id   = HistoryDealGetInteger(ticket, DEAL_POSITION_ID);
      const long   entry    = HistoryDealGetInteger(ticket, DEAL_ENTRY);
      const long   reason   = HistoryDealGetInteger(ticket, DEAL_REASON);
      const double vol      = HistoryDealGetDouble(ticket, DEAL_VOLUME);
      const double px       = HistoryDealGetDouble(ticket, DEAL_PRICE);
      const double profit   = HistoryDealGetDouble(ticket, DEAL_PROFIT);
      const double comm     = HistoryDealGetDouble(ticket, DEAL_COMMISSION);
      const double swap     = HistoryDealGetDouble(ticket, DEAL_SWAP);
      const double fee      = HistoryDealGetDouble(ticket, DEAL_FEE);
      const long   tm_msc   = HistoryDealGetInteger(ticket, DEAL_TIME_MSC);
      const long   magic    = HistoryDealGetInteger(ticket, DEAL_MAGIC);
      const string comment  = HistoryDealGetString(ticket, DEAL_COMMENT);

      string entry_s = "IN";
      if(entry == DEAL_ENTRY_OUT)         entry_s = "OUT";
      else if(entry == DEAL_ENTRY_INOUT)  entry_s = "INOUT";
      else if(entry == DEAL_ENTRY_OUT_BY) entry_s = "OUT_BY";

      arr += "{";
      arr += "\"ticket\":" + IntegerToString((long)ticket) + ",";
      arr += "\"order_ticket\":" + IntegerToString(order_tk) + ",";
      arr += "\"position_id\":" + IntegerToString(pos_id) + ",";
      arr += "\"entry\":\"" + entry_s + "\",";
      arr += "\"reason\":\"" + EnumToString((ENUM_DEAL_REASON)reason) + "\",";
      arr += "\"volume\":" + DoubleToString(vol, 4) + ",";
      arr += "\"price\":" + DoubleToString(px, 6) + ",";
      arr += "\"profit\":" + DoubleToString(profit, 2) + ",";
      arr += "\"commission\":" + DoubleToString(comm, 2) + ",";
      arr += "\"swap\":" + DoubleToString(swap, 2) + ",";
      arr += "\"fee\":" + DoubleToString(fee, 2) + ",";
      arr += "\"time_msc\":" + IntegerToString(tm_msc) + ",";
      arr += "\"magic\":" + IntegerToString(magic) + ",";
      arr += "\"comment\":\"" + CT_JsonEscape(comment) + "\"";
      arr += "}";
   }
   arr += "]";

   const string reply = "{\"req_id\":" + IntegerToString((long)req_id) +
                        ",\"ok\":true,\"dedup_hit\":false,\"retcode\":0,\"err_msg\":\"\",\"data\":{\"deals\":" + arr + "}}";
   SendChunkedJsonPacket((uchar)CT_MSG_CMD_REPLY, (ushort)CT_FLAG_PRIORITY, req_id, reply);
}

void HandleGetCmdStatus(const uint req_id, const string payload)
{
   const ulong coid = (ulong)CT_JsonGetLong(payload, "client_order_id", 0);
   const int idx = FindDedupIndex(coid);
   if(idx < 0)
   {
      SendCmdReplyFields(req_id, true, false, 0, 0, 0, 0, 0, "NOT_FOUND");
      return;
   }
   const bool ok = (g_dedup_ring[idx].retcode == TRADE_RETCODE_DONE ||
                    g_dedup_ring[idx].retcode == TRADE_RETCODE_PLACED ||
                    g_dedup_ring[idx].retcode == TRADE_RETCODE_DONE_PARTIAL ||
                    g_dedup_ring[idx].deal_ticket > 0 ||
                    g_dedup_ring[idx].order_ticket > 0);
   SendCmdReplyFields(req_id,
                      ok,
                      true,
                      g_dedup_ring[idx].retcode,
                      g_dedup_ring[idx].order_ticket,
                      g_dedup_ring[idx].deal_ticket,
                      g_dedup_ring[idx].position_id,
                      g_dedup_ring[idx].request_id,
                      "");
}

bool PopulateOrderRequestFromJson(const string payload, MqlTradeRequest &req, string &err_out)
{
   ZeroMemory(req);
   const string sym  = CT_JsonGetString(payload, "symbol", "");
   const string side = CT_JsonGetString(payload, "side", "BUY");
   const string otype = CT_JsonGetString(payload, "type", "MARKET");
   const string fill_s = CT_JsonGetString(payload, "filling", "IOC");
   const double vol  = CT_JsonGetDouble(payload, "volume", 0.0);
   double       px   = CT_JsonGetDouble(payload, "price", 0.0);
   const double sl   = CT_JsonGetDouble(payload, "sl", 0.0);
   const double tp   = CT_JsonGetDouble(payload, "tp", 0.0);
   const long   dev  = CT_JsonGetLong(payload, "deviation_pts", 20);
   const long   mag  = CT_JsonGetLong(payload, "magic32", 0);
   const string cmt  = CT_JsonGetString(payload, "comment", "CT");

   if(StringLen(sym) == 0 || !SymbolSelect(sym, true))
   {
      err_out = "Simbolo non valido";
      return false;
   }
   if(sl <= 0.0)
   {
      err_out = "SL obbligatorio mancante";
      return false;
   }
   if(!IsManagedMagicVal(mag))
   {
      err_out = "magic32 fuori namespace 0x40000000";
      return false;
   }

   const int digits = (int)SymbolInfoInteger(sym, SYMBOL_DIGITS);
   if(otype == "LIMIT")
   {
      req.action = TRADE_ACTION_PENDING;
      req.type   = (side == "BUY") ? ORDER_TYPE_BUY_LIMIT : ORDER_TYPE_SELL_LIMIT;
   }
   else if(otype == "STOP")
   {
      req.action = TRADE_ACTION_PENDING;
      req.type   = (side == "BUY") ? ORDER_TYPE_BUY_STOP : ORDER_TYPE_SELL_STOP;
   }
   else
   {
      req.action = TRADE_ACTION_DEAL;
      req.type   = (side == "BUY") ? ORDER_TYPE_BUY : ORDER_TYPE_SELL;
      px = (side == "BUY") ? SymbolInfoDouble(sym, SYMBOL_ASK) : SymbolInfoDouble(sym, SYMBOL_BID);
   }

   req.symbol       = sym;
   req.volume       = vol;
   req.price        = NormalizeDouble(px, digits);
   req.sl           = NormalizeDouble(sl, digits);
   req.tp           = (tp > 0.0) ? NormalizeDouble(tp, digits) : 0.0;
   req.deviation    = (ulong)MathMax(0, (int)dev);
   req.magic        = (ulong)mag;
   req.type_filling = ParseFillingModeStr(fill_s, sym);
   req.comment      = cmt;
   return true;
}

void HandleCheckOrder(const uint req_id, const string payload)
{
   MqlTradeRequest req;
   MqlTradeCheckResult chk;
   ZeroMemory(chk);
   string err = "";
   if(!PopulateOrderRequestFromJson(payload, req, err))
   {
      SendCmdReplyFields(req_id, false, false, 4001, 0, 0, 0, 0, err);
      return;
   }
   const bool ok = OrderCheck(req, chk);
   string data = "{";
   data += "\"retcode\":" + IntegerToString((long)chk.retcode) + ",";
   data += "\"balance\":" + DoubleToString(chk.balance, 2) + ",";
   data += "\"equity\":" + DoubleToString(chk.equity, 2) + ",";
   data += "\"margin\":" + DoubleToString(chk.margin, 2) + ",";
   data += "\"free_margin\":" + DoubleToString(chk.margin_free, 2) + ",";
   data += "\"margin_level\":" + DoubleToString(chk.margin_level, 2) + ",";
   data += "\"comment\":\"" + CT_JsonEscape(chk.comment) + "\"";
   data += "}";
   SendCmdReplyFields(req_id, ok, false, (int)chk.retcode, 0, 0, 0, 0, ok ? "" : chk.comment, data);
}

void HandleCalcMargin(const uint req_id, const string payload)
{
   const string sym  = CT_JsonGetString(payload, "symbol", "");
   const string side = CT_JsonGetString(payload, "side", "BUY");
   const double vol  = CT_JsonGetDouble(payload, "volume", 0.0);
   double       px   = CT_JsonGetDouble(payload, "price", 0.0);
   if(px <= 0.0 && StringLen(sym) > 0)
      px = (side == "BUY") ? SymbolInfoDouble(sym, SYMBOL_ASK) : SymbolInfoDouble(sym, SYMBOL_BID);

   double margin_req = 0.0;
   const ENUM_ORDER_TYPE ot = (side == "BUY") ? ORDER_TYPE_BUY : ORDER_TYPE_SELL;
   const bool ok = OrderCalcMargin(ot, sym, vol, px, margin_req);
   const string data = "{\"margin\":" + DoubleToString(margin_req, 2) + "}";
   SendCmdReplyFields(req_id, ok, false, ok ? 0 : GetLastError(), 0, 0, 0, 0, ok ? "" : "OrderCalcMargin fallita", data);
}

void HandleCalcProfit(const uint req_id, const string payload)
{
   const string sym   = CT_JsonGetString(payload, "symbol", "");
   const string side  = CT_JsonGetString(payload, "side", "BUY");
   const double vol   = CT_JsonGetDouble(payload, "volume", 0.0);
   const double p_in  = CT_JsonGetDouble(payload, "price_open", 0.0);
   const double p_out = CT_JsonGetDouble(payload, "price_close", 0.0);

   double profit = 0.0;
   const ENUM_ORDER_TYPE ot = (side == "BUY") ? ORDER_TYPE_BUY : ORDER_TYPE_SELL;
   const bool ok = OrderCalcProfit(ot, sym, vol, p_in, p_out, profit);
   const string data = "{\"profit\":" + DoubleToString(profit, 2) + "}";
   SendCmdReplyFields(req_id, ok, false, ok ? 0 : GetLastError(), 0, 0, 0, 0, ok ? "" : "OrderCalcProfit fallita", data);
}

void HandlePlaceOrder(const uint req_id, const string payload)
{
   const ulong coid = (ulong)CT_JsonGetLong(payload, "client_order_id", 0);
   const long  now_srv_msc = (long)TimeCurrent() * 1000;

   // Fase 1: CMD_ACK immediato prima di OrderSendAsync (distingue trasporto vs esecuzione)
   const string ack = "{\"req_id\":" + IntegerToString((long)req_id) +
                      ",\"client_order_id\":" + IntegerToString((long)coid) +
                      ",\"recv_time_msc\":" + IntegerToString(now_srv_msc) + "}";
   SendJsonPacket((uchar)CT_MSG_CMD_ACK, (ushort)CT_FLAG_PRIORITY, req_id, ack);

   // Dedup check su ring binario 256 slot
   const int dup_idx = FindDedupIndex(coid);
   if(dup_idx >= 0)
   {
      const bool ok = (g_dedup_ring[dup_idx].retcode == TRADE_RETCODE_DONE ||
                       g_dedup_ring[dup_idx].retcode == TRADE_RETCODE_PLACED ||
                       g_dedup_ring[dup_idx].retcode == TRADE_RETCODE_DONE_PARTIAL ||
                       g_dedup_ring[dup_idx].deal_ticket > 0);
      SendCmdReplyFields(req_id,
                         ok,
                         true,
                         g_dedup_ring[dup_idx].retcode,
                         g_dedup_ring[dup_idx].order_ticket,
                         g_dedup_ring[dup_idx].deal_ticket,
                         g_dedup_ring[dup_idx].position_id,
                         g_dedup_ring[dup_idx].request_id,
                         "");
      return;
   }

   MqlTradeRequest req;
   MqlTradeResult  res;
   ZeroMemory(res);
   string err = "";
   if(!PopulateOrderRequestFromJson(payload, req, err))
   {
      UpsertDedupRecord(coid, TRADE_RETCODE_INVALID, 0, 0, 0, 0, (uint)req.magic);
      SendCmdReplyFields(req_id, false, false, TRADE_RETCODE_INVALID, 0, 0, 0, 0, err);
      return;
   }

   if(!OrderSendAsync(req, res))
   {
      const int rc = (res.retcode > 0) ? (int)res.retcode : GetLastError();
      UpsertDedupRecord(coid, rc, res.order, 0, res.deal, res.request_id, (uint)req.magic);
      SendCmdReplyFields(req_id, false, false, rc, res.order, res.deal, 0, res.request_id, res.comment);
      return;
   }

   // Pre-registra richiesta asincrona in attesa di TRADE_TRANSACTION_REQUEST in OnTradeTransaction
   RegisterAsyncSlot(req_id, coid, res.request_id, (uint)req.magic);
}

void HandleModifyPosition(const uint req_id, const string payload)
{
   const ulong  pos_tk = (ulong)CT_JsonGetLong(payload, "position_id", 0);
   const string sym    = CT_JsonGetString(payload, "symbol", "");
   const double sl     = CT_JsonGetDouble(payload, "sl", 0.0);
   const double tp     = CT_JsonGetDouble(payload, "tp", 0.0);

   if(!PositionSelectByTicket(pos_tk))
   {
      SendCmdReplyFields(req_id, false, false, 4753, 0, 0, pos_tk, 0, "Posizione non trovata");
      return;
   }
   const long magic = PositionGetInteger(POSITION_MAGIC);
   if(!IsManagedMagicVal(magic))
   {
      SendCmdReplyFields(req_id, false, false, 4002, 0, 0, pos_tk, 0, "Magic fuori namespace 0x40000000");
      return;
   }

   const string use_sym = (StringLen(sym) > 0) ? sym : PositionGetString(POSITION_SYMBOL);
   const int digits = (int)SymbolInfoInteger(use_sym, SYMBOL_DIGITS);
   MqlTradeRequest req;
   MqlTradeResult  res;
   ZeroMemory(req);
   ZeroMemory(res);
   req.action   = TRADE_ACTION_SLTP;
   req.position = pos_tk;
   req.symbol   = use_sym;
   req.sl       = (sl > 0.0) ? NormalizeDouble(sl, digits) : 0.0;
   req.tp       = (tp > 0.0) ? NormalizeDouble(tp, digits) : 0.0;
   req.magic    = (ulong)magic;

   if(!OrderSendAsync(req, res))
   {
      const int rc = (res.retcode > 0) ? (int)res.retcode : GetLastError();
      SendCmdReplyFields(req_id, false, false, rc, 0, 0, pos_tk, res.request_id, res.comment);
      return;
   }
   RegisterAsyncSlot(req_id, 0, res.request_id, (uint)magic);
}

void HandleClosePosition(const uint req_id, const string payload)
{
   const ulong  pos_tk  = (ulong)CT_JsonGetLong(payload, "position_id", 0);
   const double req_vol = CT_JsonGetDouble(payload, "volume", 0.0);
   const long   dev     = CT_JsonGetLong(payload, "deviation_pts", 25);
   const string cmt     = CT_JsonGetString(payload, "comment", "CT_CLOSE");

   if(!PositionSelectByTicket(pos_tk))
   {
      SendCmdReplyFields(req_id, false, false, 4753, 0, 0, pos_tk, 0, "Posizione non trovata");
      return;
   }
   const long magic = PositionGetInteger(POSITION_MAGIC);
   if(!IsManagedMagicVal(magic))
   {
      SendCmdReplyFields(req_id, false, false, 4002, 0, 0, pos_tk, 0, "Magic fuori namespace 0x40000000");
      return;
   }

   const string sym   = PositionGetString(POSITION_SYMBOL);
   const long   ptype = PositionGetInteger(POSITION_TYPE);
   const double cur_v = PositionGetDouble(POSITION_VOLUME);
   const double vol   = (req_vol > 0.0 && req_vol < cur_v) ? req_vol : cur_v;

   MqlTradeRequest req;
   MqlTradeResult  res;
   ZeroMemory(req);
   ZeroMemory(res);
   req.action       = TRADE_ACTION_DEAL;
   req.position     = pos_tk;
   req.symbol       = sym;
   req.volume       = vol;
   req.magic        = (ulong)magic;
   req.deviation    = (ulong)MathMax(0, (int)dev);
   req.type         = (ptype == POSITION_TYPE_BUY) ? ORDER_TYPE_SELL : ORDER_TYPE_BUY;
   req.price        = (req.type == ORDER_TYPE_SELL) ? SymbolInfoDouble(sym, SYMBOL_BID) : SymbolInfoDouble(sym, SYMBOL_ASK);
   req.type_filling = ResolveFillingMode(sym);
   req.comment      = cmt;

   if(!OrderSendAsync(req, res))
   {
      const int rc = (res.retcode > 0) ? (int)res.retcode : GetLastError();
      SendCmdReplyFields(req_id, false, false, rc, res.order, res.deal, pos_tk, res.request_id, res.comment);
      return;
   }
   RegisterAsyncSlot(req_id, 0, res.request_id, (uint)magic);
}

void HandleCancelOrder(const uint req_id, const string payload)
{
   const ulong ord_tk = (ulong)CT_JsonGetLong(payload, "order_ticket", 0);
   if(!OrderSelect(ord_tk))
   {
      SendCmdReplyFields(req_id, false, false, 4754, ord_tk, 0, 0, 0, "Ordine pendente non trovato");
      return;
   }
   const long magic = OrderGetInteger(ORDER_MAGIC);
   if(!IsManagedMagicVal(magic))
   {
      SendCmdReplyFields(req_id, false, false, 4002, ord_tk, 0, 0, 0, "Magic fuori namespace 0x40000000");
      return;
   }

   MqlTradeRequest req;
   MqlTradeResult  res;
   ZeroMemory(req);
   ZeroMemory(res);
   req.action = TRADE_ACTION_REMOVE;
   req.order  = ord_tk;
   req.magic  = (ulong)magic;

   if(!OrderSendAsync(req, res))
   {
      const int rc = (res.retcode > 0) ? (int)res.retcode : GetLastError();
      SendCmdReplyFields(req_id, false, false, rc, ord_tk, 0, 0, res.request_id, res.comment);
      return;
   }
   RegisterAsyncSlot(req_id, 0, res.request_id, (uint)magic);
}

ENUM_TIMEFRAMES ResolveMt5Timeframe(const string tf_name)
{
   if(tf_name == "M1")  return PERIOD_M1;
   if(tf_name == "M3")  return PERIOD_M3;
   if(tf_name == "M5")  return PERIOD_M5;
   if(tf_name == "M15") return PERIOD_M15;
   if(tf_name == "M30") return PERIOD_M30;
   if(tf_name == "H1")  return PERIOD_H1;
   if(tf_name == "H4")  return PERIOD_H4;
   if(tf_name == "D1")  return PERIOD_D1;
   return PERIOD_M1;
}

void HandleGetSymbolSpecs(const uint req_id, const string payload)
{
   string syms[];
   if(CT_JsonGetStringArray(payload, "symbols", syms) <= 0)
   {
      const int gn = ArraySize(g_symbols);
      ArrayResize(syms, gn);
      for(int i = 0; i < gn; ++i)
         syms[i] = g_symbols[i];
   }

   string arr = "[";
   StringReserve(arr, MathMax(256, ArraySize(syms) * 320));
   bool first = true;
   const long now_srv_msc = (long)TimeCurrent() * 1000;

   for(int i = 0; i < ArraySize(syms); ++i)
   {
      const string sym = syms[i];
      if(StringLen(sym) == 0)
         continue;
      if(!SymbolSelect(sym, true))
      {
         PrintFormat("[BridgeGatewayEA] Spec richieste per simbolo assente sul broker: %s", sym);
         continue;
      }

      if(!first)
         arr += ",";
      first = false;

      const long   digits        = SymbolInfoInteger(sym, SYMBOL_DIGITS);
      const double point         = SymbolInfoDouble(sym, SYMBOL_POINT);
      const double tick_size     = SymbolInfoDouble(sym, SYMBOL_TRADE_TICK_SIZE);
      const double tick_value    = SymbolInfoDouble(sym, SYMBOL_TRADE_TICK_VALUE);
      const double contract_size = SymbolInfoDouble(sym, SYMBOL_TRADE_CONTRACT_SIZE);
      const double vol_min       = SymbolInfoDouble(sym, SYMBOL_VOLUME_MIN);
      const double vol_max       = SymbolInfoDouble(sym, SYMBOL_VOLUME_MAX);
      const double vol_step      = SymbolInfoDouble(sym, SYMBOL_VOLUME_STEP);
      const double vol_limit     = SymbolInfoDouble(sym, SYMBOL_VOLUME_LIMIT);
      const long   stops_level   = SymbolInfoInteger(sym, SYMBOL_TRADE_STOPS_LEVEL);
      const long   freeze_level  = SymbolInfoInteger(sym, SYMBOL_TRADE_FREEZE_LEVEL);
      const long   filling_mode  = SymbolInfoInteger(sym, SYMBOL_FILLING_MODE);
      const long   trade_mode    = SymbolInfoInteger(sym, SYMBOL_TRADE_MODE);
      const string ccy_base      = SymbolInfoString(sym, SYMBOL_CURRENCY_BASE);
      const string ccy_profit    = SymbolInfoString(sym, SYMBOL_CURRENCY_PROFIT);
      const string ccy_margin    = SymbolInfoString(sym, SYMBOL_CURRENCY_MARGIN);
      const double swap_long     = SymbolInfoDouble(sym, SYMBOL_SWAP_LONG);
      const double swap_short    = SymbolInfoDouble(sym, SYMBOL_SWAP_SHORT);

      arr += "{";
      arr += "\"symbol\":\"" + CT_JsonEscape(sym) + "\",";
      arr += "\"digits\":" + IntegerToString(digits) + ",";
      arr += "\"point\":" + DoubleToString(point, 8) + ",";
      arr += "\"tick_size\":" + DoubleToString(tick_size, 8) + ",";
      arr += "\"tick_value\":" + DoubleToString(tick_value, 6) + ",";
      arr += "\"contract_size\":" + DoubleToString(contract_size, 4) + ",";
      arr += "\"volume_min\":" + DoubleToString(vol_min, 4) + ",";
      arr += "\"volume_max\":" + DoubleToString(vol_max, 4) + ",";
      arr += "\"volume_step\":" + DoubleToString(vol_step, 4) + ",";
      arr += "\"volume_limit\":" + DoubleToString(vol_limit, 4) + ",";
      arr += "\"stops_level\":" + IntegerToString(stops_level) + ",";
      arr += "\"freeze_level\":" + IntegerToString(freeze_level) + ",";
      arr += "\"filling_mode\":" + IntegerToString(filling_mode) + ",";
      arr += "\"trade_mode\":" + IntegerToString(trade_mode) + ",";
      arr += "\"currency_base\":\"" + CT_JsonEscape(ccy_base) + "\",";
      arr += "\"currency_profit\":\"" + CT_JsonEscape(ccy_profit) + "\",";
      arr += "\"currency_margin\":\"" + CT_JsonEscape(ccy_margin) + "\",";
      arr += "\"swap_long\":" + DoubleToString(swap_long, 4) + ",";
      arr += "\"swap_short\":" + DoubleToString(swap_short, 4) + ",";
      arr += "\"updated_at_msc\":" + IntegerToString(now_srv_msc);
      arr += "}";
   }
   arr += "]";

   string reply = "{";
   reply += "\"req_id\":" + IntegerToString((long)req_id) + ",";
   reply += "\"ok\":true,";
   reply += "\"dedup_hit\":false,";
   reply += "\"retcode\":0,";
   reply += "\"err_msg\":\"\",";
   reply += "\"data\":{\"specs\":" + arr + "}";
   reply += "}";

   SendChunkedJsonPacket((uchar)CT_MSG_CMD_REPLY, (ushort)CT_FLAG_PRIORITY, req_id, reply);
}

void HandleGetHistoryBars(const uint req_id, const string payload)
{
   const string sym     = CT_JsonGetString(payload, "symbol", "");
   const string tf_name = CT_JsonGetString(payload, "timeframe", "M1");
   const int    count   = (int)MathMax(1, MathMin(1000, CT_JsonGetLong(payload, "count", 200)));

   if(StringLen(sym) == 0 || !SymbolSelect(sym, true))
   {
      string err = "{\"req_id\":" + IntegerToString((long)req_id) +
                   ",\"ok\":false,\"dedup_hit\":false,\"retcode\":4301," +
                   "\"err_msg\":\"Simbolo non disponibile per storico\",\"data\":{\"bars\":[]}}";
      SendChunkedJsonPacket((uchar)CT_MSG_CMD_REPLY, (ushort)CT_FLAG_PRIORITY, req_id, err);
      return;
   }

   const ENUM_TIMEFRAMES mt5_tf = ResolveMt5Timeframe(tf_name);
   MqlRates rates[];
   ArraySetAsSeries(rates, false);
   const int copied = CopyRates(sym, mt5_tf, 0, count, rates);
   const int digits = (int)SymbolInfoInteger(sym, SYMBOL_DIGITS);

   string arr = "[";
   if(copied > 0)
      StringReserve(arr, copied * 160);

   for(int i = 0; i < copied; ++i)
   {
      if(i > 0)
         arr += ",";
      const long open_msc = (long)rates[i].time * 1000;
      const bool closed = (i + 1 < copied);
      arr += "{";
      arr += "\"open_time_msc\":" + IntegerToString(open_msc) + ",";
      arr += "\"open\":" + DoubleToString(rates[i].open, digits) + ",";
      arr += "\"high\":" + DoubleToString(rates[i].high, digits) + ",";
      arr += "\"low\":" + DoubleToString(rates[i].low, digits) + ",";
      arr += "\"close\":" + DoubleToString(rates[i].close, digits) + ",";
      arr += "\"tick_volume\":" + IntegerToString((long)rates[i].tick_volume) + ",";
      arr += "\"real_volume\":" + IntegerToString((long)rates[i].real_volume) + ",";
      arr += "\"spread_pts\":" + IntegerToString((long)rates[i].spread) + ",";
      arr += "\"is_closed\":" + string(closed ? "true" : "false");
      arr += "}";
   }
   arr += "]";

   string reply = "{";
   reply += "\"req_id\":" + IntegerToString((long)req_id) + ",";
   reply += "\"ok\":true,";
   reply += "\"dedup_hit\":false,";
   reply += "\"retcode\":0,";
   reply += "\"err_msg\":\"\",";
   reply += "\"data\":{\"symbol\":\"" + CT_JsonEscape(sym) + "\",\"timeframe\":\"" + CT_JsonEscape(tf_name) + "\",\"bars\":" + arr + "}";
   reply += "}";

   SendChunkedJsonPacket((uchar)CT_MSG_CMD_REPLY, (ushort)CT_FLAG_PRIORITY, req_id, reply);
}

void SendAccountSnapshot()
{
   if(!g_authenticated || g_sock == INVALID_HANDLE)
      return;

   const double bal    = AccountInfoDouble(ACCOUNT_BALANCE);
   const double eq     = AccountInfoDouble(ACCOUNT_EQUITY);
   const double mar    = AccountInfoDouble(ACCOUNT_MARGIN);
   const double free_m = AccountInfoDouble(ACCOUNT_MARGIN_FREE);
   const double mlvl   = AccountInfoDouble(ACCOUNT_MARGIN_LEVEL);
   const long   srv_ms = (long)TimeCurrent() * 1000;

   string snap = "{";
   snap += "\"balance\":" + DoubleToString(bal, 2) + ",";
   snap += "\"equity\":" + DoubleToString(eq, 2) + ",";
   snap += "\"margin\":" + DoubleToString(mar, 2) + ",";
   snap += "\"free_margin\":" + DoubleToString(free_m, 2) + ",";
   snap += "\"margin_level\":" + DoubleToString(mlvl, 2) + ",";
   snap += "\"srv_time_msc\":" + IntegerToString(srv_ms) + ",";
   snap += "\"stream_seq\":" + IntegerToString((long)(++g_stream_seq));
   snap += "}";

   SendJsonPacket((uchar)CT_MSG_ACCOUNT_SNAPSHOT, 0, g_stream_seq, snap);
}

void StreamMultiSymbolTicks()
{
   if(!g_authenticated || g_sock == INVALID_HANDLE)
      return;

   const int n = ArraySize(g_symbols);
   for(int i = 0; i < n; ++i)
   {
      if(SocketIsWritable(g_sock) <= 0)
         break;

      MqlTick ticks[];
      const int count = CopyTicksRange(g_symbols[i], ticks, COPY_TICKS_ALL, (ulong)g_last_tick_msc[i], 0);
      if(count <= 0)
         continue;

      const int digits = (int)SymbolInfoInteger(g_symbols[i], SYMBOL_DIGITS);
      for(int t = 0; t < count; ++t)
      {
         const MqlTick tk = ticks[t];
         if(tk.time_msc < g_last_tick_msc[i])
            continue;
         if(tk.time_msc == g_last_tick_msc[i] &&
            tk.bid == g_last_bid[i] &&
            tk.ask == g_last_ask[i] &&
            tk.volume == g_last_vol[i])
            continue;

         // Se il socket non e' scrivibile durante un burst, salta i tick intermedi (conflation)
         if(SocketIsWritable(g_sock) <= 0 && t + 1 < count)
            continue;

         if(InpBinaryTicks)
         {
            uchar tick_pkt[];
            CT_BuildBinaryTickPacket((ushort)i, tk.time_msc, tk.bid, tk.ask, tk.last, (long)tk.volume, (uint)tk.flags, ++g_stream_seq, (uchar)CT_CH_DATA, (uchar)(g_epoch & 0xFF), tick_pkt);
            if(!CT_SocketSendPacket(g_sock, tick_pkt))
               return;
         }
         else
         {
            string js = "{";
            js += "\"sym_id\":" + IntegerToString(i) + ",";
            js += "\"symbol\":\"" + CT_JsonEscape(g_symbols[i]) + "\",";
            js += "\"time_msc\":" + IntegerToString(tk.time_msc) + ",";
            js += "\"bid\":" + DoubleToString(tk.bid, digits) + ",";
            js += "\"ask\":" + DoubleToString(tk.ask, digits) + ",";
            js += "\"last\":" + DoubleToString(tk.last, digits) + ",";
            js += "\"vol\":" + IntegerToString((long)tk.volume) + ",";
            js += "\"flags\":" + IntegerToString((long)tk.flags) + ",";
            js += "\"stream_seq\":" + IntegerToString((long)(++g_stream_seq));
            js += "}";

            if(!SendJsonPacket((uchar)CT_MSG_TICK, 0, g_stream_seq, js))
               return;
         }

         g_last_tick_msc[i] = tk.time_msc;
         g_last_bid[i]      = tk.bid;
         g_last_ask[i]      = tk.ask;
         g_last_vol[i]      = tk.volume;
      }
   }
}

ENUM_ORDER_TYPE_FILLING ResolveFillingMode(const string sym)
{
   const long fm = SymbolInfoInteger(sym, SYMBOL_FILLING_MODE);
   if((fm & SYMBOL_FILLING_IOC) != 0)
      return ORDER_FILLING_IOC;
   if((fm & SYMBOL_FILLING_FOK) != 0)
      return ORDER_FILLING_FOK;
   return ORDER_FILLING_RETURN;
}

void ExecuteFailsafeCloseOwn()
{
   Print("[BridgeGatewayEA] FAILSAFE ATTIVATO: chiusura posizioni gestite (namespace 0x40000000)");
   for(int i = PositionsTotal() - 1; i >= 0; --i)
   {
      const ulong ticket = PositionGetTicket(i);
      if(ticket == 0)
         continue;
      const long magic = PositionGetInteger(POSITION_MAGIC);
      if(magic <= 0 || (((ulong)magic) & (ulong)0x40000000) == 0)
         continue;

      const string sym = PositionGetString(POSITION_SYMBOL);
      const long ptype = PositionGetInteger(POSITION_TYPE);
      const double vol = PositionGetDouble(POSITION_VOLUME);

      MqlTradeRequest req;
      MqlTradeResult  res;
      ZeroMemory(req);
      ZeroMemory(res);

      req.action       = TRADE_ACTION_DEAL;
      req.position     = ticket;
      req.symbol       = sym;
      req.volume       = vol;
      req.magic        = (ulong)magic;
      req.deviation    = 20;
      req.type         = (ptype == POSITION_TYPE_BUY) ? ORDER_TYPE_SELL : ORDER_TYPE_BUY;
      req.price        = (req.type == ORDER_TYPE_SELL)
                         ? SymbolInfoDouble(sym, SYMBOL_BID)
                         : SymbolInfoDouble(sym, SYMBOL_ASK);
      req.type_filling = ResolveFillingMode(sym);
      req.comment      = "CT_FAILSAFE";

      if(!OrderSend(req, res))
         PrintFormat("[BridgeGatewayEA] Failsafe close ticket=%llu err=%d retcode=%u",
                     ticket, GetLastError(), res.retcode);
   }
}

void ProcessIncomingFrames()
{
   if(g_sock == INVALID_HANDLE)
      return;

   if(!g_reader.PollSocket(g_sock))
   {
      CloseGatewaySocket(true);
      return;
   }

   CTDecodedFrame frame;
   bool fatal = false;
   while(g_reader.NextFrame(frame, fatal))
   {
      g_last_rx_ms = GetTickCount64();
      switch(frame.header.msg_type)
      {
         case CT_MSG_AUTH_CHALLENGE:
            HandleAuthChallenge(frame.payload_utf8);
            break;
         case CT_MSG_HELLO_ACK:
            HandleHelloAck(frame.payload_utf8);
            break;
         case CT_MSG_PING:
            HandlePing(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_SUBSCRIBE_SYMBOLS:
            if(InpMode == MODE_DATA)
            {
               string subs[];
               if(CT_JsonGetStringArray(frame.payload_utf8, "symbols", subs) > 0)
               {
                  ArrayResize(g_symbols, ArraySize(subs));
                  for(int i = 0; i < ArraySize(subs); ++i)
                  {
                     g_symbols[i] = subs[i];
                     if(!SymbolSelect(g_symbols[i], true))
                        PrintFormat("[BridgeGatewayEA] Simbolo non trovato sul broker: %s", g_symbols[i]);
                  }
                  ResetSymbolCursors();
               }
            }
            break;
         case CT_MSG_GET_SYMBOL_SPECS:
            HandleGetSymbolSpecs(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_GET_HISTORY_BARS:
            HandleGetHistoryBars(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_GET_OPEN_POSITIONS:
            HandleGetOpenPositions(frame.header.seq_or_req_id);
            break;
         case CT_MSG_GET_PENDING_ORDERS:
            HandleGetPendingOrders(frame.header.seq_or_req_id);
            break;
         case CT_MSG_GET_DEALS_HISTORY:
            HandleGetDealsHistory(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_GET_CMD_STATUS:
            HandleGetCmdStatus(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_CHECK_ORDER:
            HandleCheckOrder(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_CALC_MARGIN:
            HandleCalcMargin(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_CALC_PROFIT:
            HandleCalcProfit(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_PLACE_ORDER:
            HandlePlaceOrder(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_MODIFY_POSITION:
            HandleModifyPosition(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_CLOSE_POSITION:
            HandleClosePosition(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         case CT_MSG_CANCEL_ORDER:
            HandleCancelOrder(frame.header.seq_or_req_id, frame.payload_utf8);
            break;
         default:
            break;
      }
      if(g_sock == INVALID_HANDLE)
         return;
   }

   if(fatal)
      CloseGatewaySocket(true);
}

void OnTradeTransaction(const MqlTradeTransaction &trans,
                        const MqlTradeRequest &request,
                        const MqlTradeResult &result)
{
   if(InpMode != MODE_EXEC || !g_authenticated || g_sock == INVALID_HANDLE)
      return;

   if(trans.type == TRADE_TRANSACTION_REQUEST && result.request_id > 0)
   {
      for(int i = 0; i < CT_ASYNC_POOL_SIZE; ++i)
      {
         if(g_async_slots[i].active && g_async_slots[i].request_id == result.request_id)
         {
            const uint  orig_req = g_async_slots[i].req_id;
            const ulong orig_coid = g_async_slots[i].coid;
            const uint  orig_magic = g_async_slots[i].magic32;
            g_async_slots[i].active = false;

            ulong pos_id = 0;
            if(result.deal > 0 && HistoryDealSelect(result.deal))
               pos_id = (ulong)HistoryDealGetInteger(result.deal, DEAL_POSITION_ID);

            const bool ok = (result.retcode == TRADE_RETCODE_DONE ||
                             result.retcode == TRADE_RETCODE_PLACED ||
                             result.retcode == TRADE_RETCODE_DONE_PARTIAL);
            if(orig_coid > 0)
            {
               UpsertDedupRecord(orig_coid,
                                 (int)result.retcode,
                                 result.order,
                                 pos_id,
                                 result.deal,
                                 result.request_id,
                                 orig_magic);
            }
            SendCmdReplyFields(orig_req,
                               ok,
                               false,
                               (int)result.retcode,
                               result.order,
                               result.deal,
                               pos_id,
                               result.request_id,
                               result.comment);
            break;
         }
      }
   }

   string ev_name = "";
   if(trans.type == TRADE_TRANSACTION_REQUEST)           ev_name = "REQUEST";
   else if(trans.type == TRADE_TRANSACTION_ORDER_ADD)    ev_name = "ORDER_ADD";
   else if(trans.type == TRADE_TRANSACTION_ORDER_UPDATE) ev_name = "ORDER_UPDATE";
   else if(trans.type == TRADE_TRANSACTION_ORDER_DELETE) ev_name = "ORDER_DELETE";
   else if(trans.type == TRADE_TRANSACTION_DEAL_ADD)     ev_name = "DEAL_ADD";
   else return;

   ulong  pos_id   = trans.position;
   long   magic    = (long)request.magic;
   string sym      = trans.symbol;
   string comment  = "";
   string entry_s  = "";
   string reason_s = "";
   double price    = trans.price;
   double vol      = trans.volume;
   double profit   = 0.0;
   double comm     = 0.0;
   double swap     = 0.0;
   double fee      = 0.0;
   long   tm_msc   = (long)TimeCurrent() * 1000;

   if(trans.type == TRADE_TRANSACTION_DEAL_ADD && trans.deal > 0 && HistoryDealSelect(trans.deal))
   {
      pos_id  = (ulong)HistoryDealGetInteger(trans.deal, DEAL_POSITION_ID);
      magic   = HistoryDealGetInteger(trans.deal, DEAL_MAGIC);
      sym     = HistoryDealGetString(trans.deal, DEAL_SYMBOL);
      comment = HistoryDealGetString(trans.deal, DEAL_COMMENT);
      price   = HistoryDealGetDouble(trans.deal, DEAL_PRICE);
      vol     = HistoryDealGetDouble(trans.deal, DEAL_VOLUME);
      profit  = HistoryDealGetDouble(trans.deal, DEAL_PROFIT);
      comm    = HistoryDealGetDouble(trans.deal, DEAL_COMMISSION);
      swap    = HistoryDealGetDouble(trans.deal, DEAL_SWAP);
      fee     = HistoryDealGetDouble(trans.deal, DEAL_FEE);
      tm_msc  = HistoryDealGetInteger(trans.deal, DEAL_TIME_MSC);

      const long entry_code = HistoryDealGetInteger(trans.deal, DEAL_ENTRY);
      if(entry_code == DEAL_ENTRY_IN)          entry_s = "IN";
      else if(entry_code == DEAL_ENTRY_OUT)    entry_s = "OUT";
      else if(entry_code == DEAL_ENTRY_INOUT)  entry_s = "INOUT";
      else if(entry_code == DEAL_ENTRY_OUT_BY) entry_s = "OUT_BY";
      reason_s = EnumToString((ENUM_DEAL_REASON)HistoryDealGetInteger(trans.deal, DEAL_REASON));

      // Arricchisce il ring dedup binario con il position_id definitivo
      if(IsManagedMagicVal(magic) && pos_id > 0)
      {
         for(int k = 0; k < CT_DEDUP_RING_SIZE; ++k)
         {
            if(g_dedup_ring[k].coid > 0 && g_dedup_ring[k].magic32 == (uint)magic &&
               g_dedup_ring[k].position_id == 0)
            {
               g_dedup_ring[k].position_id = pos_id;
               g_dedup_ring[k].deal_ticket = trans.deal;
               SaveDedupRing();
               break;
            }
         }
      }
   }

   string ev = "{";
   ev += "\"event\":\"" + ev_name + "\",";
   ev += "\"position_id\":" + IntegerToString((long)pos_id) + ",";
   ev += "\"deal_entry\":\"" + entry_s + "\",";
   ev += "\"deal_reason\":\"" + reason_s + "\",";
   ev += "\"order_ticket\":" + IntegerToString((long)(trans.order > 0 ? trans.order : result.order)) + ",";
   ev += "\"deal_ticket\":" + IntegerToString((long)(trans.deal > 0 ? trans.deal : result.deal)) + ",";
   ev += "\"request_id\":" + IntegerToString((long)result.request_id) + ",";
   ev += "\"time_msc\":" + IntegerToString(tm_msc) + ",";
   ev += "\"symbol\":\"" + CT_JsonEscape(sym) + "\",";
   ev += "\"magic\":" + IntegerToString(magic) + ",";
   ev += "\"comment\":\"" + CT_JsonEscape(comment) + "\",";
   ev += "\"price\":" + DoubleToString(price, 6) + ",";
   ev += "\"vol\":" + DoubleToString(vol, 4) + ",";
   ev += "\"profit\":" + DoubleToString(profit, 2) + ",";
   ev += "\"commission\":" + DoubleToString(comm, 2) + ",";
   ev += "\"swap\":" + DoubleToString(swap, 2) + ",";
   ev += "\"fee\":" + DoubleToString(fee, 2) + ",";
   ev += "\"retcode\":" + IntegerToString((int)result.retcode) + ",";
   ev += "\"stream_seq\":" + IntegerToString((long)(++g_stream_seq));
   ev += "}";

   SendJsonPacket((uchar)CT_MSG_TRADE_EVENT, (ushort)CT_FLAG_PRIORITY, g_stream_seq, ev);
}

int OnInit()
{
   LoadDedupRing();
   InitDefaultSymbolsFromCsv(InpSymbolsCsv);
   const int timer_ms = MathMax(10, MathMin(1000, InpTimerMs));
   EventSetMillisecondTimer(timer_ms);
   g_next_retry_ms = 0;
   TryConnectSocket();
   return INIT_SUCCEEDED;
}

void OnDeinit(const int reason)
{
   EventKillTimer();
   CloseGatewaySocket(false);
}

void OnTick()
{
   if(InpMode == MODE_DATA)
      StreamMultiSymbolTicks();
}

void OnTimer()
{
   const ulong now_ms = GetTickCount64();

   if(InpMode == MODE_DATA)
      ProcessCppHistoryExportRequest(now_ms);

   if(g_sock == INVALID_HANDLE)
   {
      if(InpMode == MODE_EXEC && !g_failsafe_fired && g_failsafe_action == "CLOSE_OWN" &&
         g_last_rx_ms > 0 && ElapsedMs(now_ms, g_last_rx_ms) >= (ulong)g_failsafe_ms)
      {
         g_failsafe_fired = true;
         ExecuteFailsafeCloseOwn();
      }
      if(now_ms >= g_next_retry_ms)
         TryConnectSocket();
      return;
   }

   ProcessIncomingFrames();
   if(g_sock == INVALID_HANDLE)
      return;

   const ulong post_rx_ms = GetTickCount64();

   for(int k = 0; k < CT_ASYNC_POOL_SIZE; ++k)
   {
      if(g_async_slots[k].active && ElapsedMs(post_rx_ms, g_async_slots[k].created_ms) > 10000)
         g_async_slots[k].active = false;
   }

   if(!g_authenticated && ElapsedMs(post_rx_ms, g_last_rx_ms) >= 5000)
   {
      Print("[BridgeGatewayEA] Timeout handshake autenticazione: riconnessione...");
      CloseGatewaySocket(true);
      return;
   }

   if(g_authenticated && ElapsedMs(post_rx_ms, g_last_rx_ms) >= (ulong)(g_heartbeat_ms * 3 + 500))
   {
      PrintFormat("[BridgeGatewayEA] Heartbeat server scaduto (%llu ms): riconnessione...",
                  ElapsedMs(post_rx_ms, g_last_rx_ms));
      CloseGatewaySocket(true);
      return;
   }

   if(InpMode == MODE_DATA && g_authenticated)
   {
      StreamMultiSymbolTicks();
      if(ElapsedMs(post_rx_ms, g_last_snapshot_ms) >= (ulong)MathMax(250, InpSnapshotMs))
      {
         g_last_snapshot_ms = post_rx_ms;
         SendAccountSnapshot();
      }
   }
}
//+------------------------------------------------------------------+
