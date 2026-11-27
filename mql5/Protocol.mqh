#ifndef CPP_TERMINAL_PROTOCOL_MQH
#define CPP_TERMINAL_PROTOCOL_MQH

// Costanti framing binario 16 byte identiche a src/protocol/frame.hpp
#define CT_FRAME_MAGIC       0x5443
#define CT_PROTO_VERSION     1
#define CT_HEADER_BYTES      16
#define CT_MAX_FRAME_DEFAULT 65536

#define CT_FLAG_BINARY       1
#define CT_FLAG_CHUNK_CONT   2
#define CT_FLAG_CHUNK_LAST   4
#define CT_FLAG_PRIORITY     8

enum ENUM_CT_CHANNEL
{
   CT_CH_CTRL = 0,
   CT_CH_DATA = 1,
   CT_CH_EXEC = 2
};

enum ENUM_CT_MSG_TYPE
{
   CT_MSG_AUTH_CHALLENGE     = 1,
   CT_MSG_HELLO              = 2,
   CT_MSG_HELLO_ACK          = 3,
   CT_MSG_PING               = 4,
   CT_MSG_PONG               = 5,
   CT_MSG_TICK               = 6,
   CT_MSG_BAR_CLOSE          = 7,
   CT_MSG_ACCOUNT_SNAPSHOT   = 8,
   CT_MSG_TRADE_EVENT        = 9,
   CT_MSG_SUBSCRIBE_SYMBOLS  = 10,
   CT_MSG_RESYNC             = 11,
   CT_MSG_GET_SYMBOL_SPECS   = 12,
   CT_MSG_CHECK_ORDER        = 13,
   CT_MSG_CALC_MARGIN        = 14,
   CT_MSG_CALC_PROFIT        = 15,
   CT_MSG_GET_HISTORY_BARS   = 16,
   CT_MSG_GET_OPEN_POSITIONS = 17,
   CT_MSG_GET_PENDING_ORDERS = 18,
   CT_MSG_GET_DEALS_HISTORY  = 19,
   CT_MSG_GET_CMD_STATUS     = 20,
   CT_MSG_PLACE_ORDER        = 21,
   CT_MSG_MODIFY_POSITION    = 22,
   CT_MSG_CLOSE_POSITION     = 23,
   CT_MSG_CANCEL_ORDER       = 24,
   CT_MSG_CMD_ACK            = 25,
   CT_MSG_CMD_REPLY          = 26
};

struct CTFrameHeader
{
   ushort magic;
   uchar  version;
   uchar  msg_type;
   ushort flags;
   uchar  channel;
   uchar  epoch_lo;
   uint   seq_or_req_id;
   uint   payload_len;
};

struct CTDecodedFrame
{
   CTFrameHeader header;
   string        payload_utf8;
};

string CT_ChannelToString(const int ch)
{
   if(ch == CT_CH_DATA) return "DATA";
   if(ch == CT_CH_EXEC) return "EXEC";
   return "CTRL";
}

void CT_WriteU16LE(uchar &dst[], const int off, const ushort v)
{
   dst[off]     = (uchar)(v & 0xFF);
   dst[off + 1] = (uchar)((v >> 8) & 0xFF);
}

void CT_WriteU32LE(uchar &dst[], const int off, const uint v)
{
   dst[off]     = (uchar)(v & 0xFF);
   dst[off + 1] = (uchar)((v >> 8) & 0xFF);
   dst[off + 2] = (uchar)((v >> 16) & 0xFF);
   dst[off + 3] = (uchar)((v >> 24) & 0xFF);
}

ushort CT_ReadU16LE(const uchar &src[], const int off)
{
   return (ushort)((ushort)src[off] | ((ushort)src[off + 1] << 8));
}

uint CT_ReadU32LE(const uchar &src[], const int off)
{
   return (uint)src[off]
        | ((uint)src[off + 1] << 8)
        | ((uint)src[off + 2] << 16)
        | ((uint)src[off + 3] << 24);
}

union CTDoubleToUlong
{
   double d;
   ulong  u;
};

void CT_WriteU64LE(uchar &dst[], const int off, const ulong v)
{
   for(int i = 0; i < 8; ++i)
      dst[off + i] = (uchar)((v >> (i * 8)) & 0xFF);
}

void CT_WriteI64LE(uchar &dst[], const int off, const long v)
{
   CT_WriteU64LE(dst, off, (ulong)v);
}

void CT_WriteF64LE(uchar &dst[], const int off, const double v)
{
   CTDoubleToUlong conv;
   conv.d = v;
   CT_WriteU64LE(dst, off, conv.u);
}

ulong CT_ReadU64LE(const uchar &src[], const int off)
{
   ulong v = 0;
   for(int i = 0; i < 8; ++i)
      v |= ((ulong)src[off + i] << (i * 8));
   return v;
}

double CT_ReadF64LE(const uchar &src[], const int off)
{
   CTDoubleToUlong conv;
   conv.u = CT_ReadU64LE(src, off);
   return conv.d;
}

// Costruisce un frame TickV2 binario da 66 byte (16B header + 50B payload con CT_FLAG_BINARY)
bool CT_BuildBinaryTickPacket(const ushort sym_id,
                              const long time_msc,
                              const double bid,
                              const double ask,
                              const double last,
                              const long vol,
                              const uint flags,
                              const uint stream_seq,
                              const uchar channel,
                              const uchar epoch_lo,
                              uchar &packet[])
{
   ArrayResize(packet, CT_HEADER_BYTES + 50);
   CT_WriteU16LE(packet, 0, CT_FRAME_MAGIC);
   packet[2] = (uchar)CT_PROTO_VERSION;
   packet[3] = (uchar)CT_MSG_TICK;
   CT_WriteU16LE(packet, 4, (ushort)(CT_FLAG_BINARY | CT_FLAG_PRIORITY));
   packet[6] = channel;
   packet[7] = epoch_lo;
   CT_WriteU32LE(packet, 8, stream_seq);
   CT_WriteU32LE(packet, 12, 50);

   CT_WriteU16LE(packet, 16 + 0, sym_id);
   CT_WriteI64LE(packet, 16 + 2, time_msc);
   CT_WriteF64LE(packet, 16 + 10, bid);
   CT_WriteF64LE(packet, 16 + 18, ask);
   CT_WriteF64LE(packet, 16 + 26, last);
   CT_WriteI64LE(packet, 16 + 34, vol);
   CT_WriteU32LE(packet, 16 + 42, flags);
   CT_WriteU32LE(packet, 16 + 46, stream_seq);
   return true;
}

int CT_ExtractStrategyId(const long magic)
{
   if(magic <= 0 || (magic & 0x80000000) != 0 || (magic & 0x40000000) == 0)
      return 0;
   return (int)((magic >> 20) & 0x3FF);
}

bool CT_IsManagedStrategyId(const int sid, const int min_id = 101, const int max_id = 399)
{
   return (sid >= min_id && sid <= max_id);
}

// Converte stringa UTF-8 senza terminatore null finale
void CT_StringToUtf8Bytes(const string text, uchar &out[])
{
   ArrayResize(out, 0);
   if(StringLen(text) <= 0)
      return;
   const int n = StringToCharArray(text, out, 0, WHOLE_ARRAY, CP_UTF8);
   if(n > 0 && out[n - 1] == 0)
      ArrayResize(out, n - 1);
}

// Costruisce un pacchetto contiguo da slice di byte payload gia' codificati UTF-8
bool CT_BuildFramePacketFromBytes(const uchar msg_type,
                                  const ushort flags,
                                  const uchar channel,
                                  const uchar epoch_lo,
                                  const uint seq_or_req_id,
                                  const uchar &payload_bytes[],
                                  const int offset,
                                  const int plen,
                                  uchar &packet[])
{
   ArrayResize(packet, CT_HEADER_BYTES + plen);
   CT_WriteU16LE(packet, 0, (ushort)CT_FRAME_MAGIC);
   packet[2] = (uchar)CT_PROTO_VERSION;
   packet[3] = msg_type;
   CT_WriteU16LE(packet, 4, flags);
   packet[6] = channel;
   packet[7] = epoch_lo;
   CT_WriteU32LE(packet, 8, seq_or_req_id);
   CT_WriteU32LE(packet, 12, (uint)plen);

   for(int i = 0; i < plen; ++i)
      packet[CT_HEADER_BYTES + i] = payload_bytes[offset + i];

   return true;
}

// Costruisce un pacchetto contiguo (16B header + payload) per invio in un unico SocketSend
bool CT_BuildFramePacket(const uchar msg_type,
                         const ushort flags,
                         const uchar channel,
                         const uchar epoch_lo,
                         const uint seq_or_req_id,
                         const string payload_utf8,
                         uchar &packet[])
{
   uchar payload_bytes[];
   CT_StringToUtf8Bytes(payload_utf8, payload_bytes);
   const int plen = ArraySize(payload_bytes);
   return CT_BuildFramePacketFromBytes(msg_type, flags, channel, epoch_lo, seq_or_req_id, payload_bytes, 0, plen, packet);
}

// Invia l'intero pacchetto sul socket senza blocchi prolungati (loop offset parziale)
bool CT_SocketSendPacket(const int sock, const uchar &packet[])
{
   if(sock == INVALID_HANDLE)
      return false;

   const int total = ArraySize(packet);
   if(total <= 0)
      return true;

   int sent_total = 0;
   int attempts = 0;
   while(sent_total < total && attempts < 20)
   {
      if(SocketIsWritable(sock) <= 0)
      {
         ++attempts;
         Sleep(1);
         continue;
      }

      int chunk_len = total - sent_total;
      uchar slice[];
      if(sent_total == 0)
      {
         const int n = SocketSend(sock, packet, total);
         if(n <= 0)
            return false;
         sent_total += n;
      }
      else
      {
         ArrayResize(slice, chunk_len);
         for(int i = 0; i < chunk_len; ++i)
            slice[i] = packet[sent_total + i];
         const int n = SocketSend(sock, slice, chunk_len);
         if(n <= 0)
            return false;
         sent_total += n;
      }
   }
   return (sent_total == total);
}

// Invia payload JSON anche oltre max_frame_bytes suddividendolo in chunk sicuri
bool CT_SendChunkedJsonPacket(const int sock,
                              const uchar msg_type,
                              const ushort flags,
                              const uchar channel,
                              const uchar epoch_lo,
                              const uint seq_or_req_id,
                              const string json_payload,
                              const uint max_frame_bytes = CT_MAX_FRAME_DEFAULT)
{
   if(sock == INVALID_HANDLE)
      return false;

   uchar payload_bytes[];
   CT_StringToUtf8Bytes(json_payload, payload_bytes);
   const int plen = ArraySize(payload_bytes);
   const int frame_cap = (max_frame_bytes > 0) ? (int)max_frame_bytes : CT_MAX_FRAME_DEFAULT;
   const ushort base_flags = (ushort)(flags & ~(CT_FLAG_BINARY | CT_FLAG_CHUNK_CONT | CT_FLAG_CHUNK_LAST));

   if(plen <= frame_cap)
   {
      uchar single_pkt[];
      CT_BuildFramePacketFromBytes(msg_type, base_flags, channel, epoch_lo, seq_or_req_id, payload_bytes, 0, plen, single_pkt);
      return CT_SocketSendPacket(sock, single_pkt);
   }

   const int chunk_limit = (frame_cap > 2048) ? (frame_cap - 1024) : frame_cap;
   int offset = 0;
   while(offset < plen)
   {
      const int take = MathMin(chunk_limit, plen - offset);
      const bool is_last = (offset + take >= plen);
      const ushort chunk_flags = (ushort)(base_flags | (is_last ? CT_FLAG_CHUNK_LAST : CT_FLAG_CHUNK_CONT));
      uchar pkt[];
      CT_BuildFramePacketFromBytes(msg_type, chunk_flags, channel, epoch_lo, seq_or_req_id, payload_bytes, offset, take, pkt);
      if(!CT_SocketSendPacket(sock, pkt))
         return false;
      offset += take;
   }
   return true;
}

// HMAC-SHA256 RFC 2104 puro MQL5 basato su CryptEncode (zero DLL)
string CT_HmacSha256Hex(const string key, const string message)
{
   uchar empty_key[];
   ArrayResize(empty_key, 0);

   uchar key_raw[];
   CT_StringToUtf8Bytes(key, key_raw);

   uchar key_block[64];
   ArrayInitialize(key_block, 0);

   if(ArraySize(key_raw) > 64)
   {
      uchar key_hash[];
      if(CryptEncode(CRYPT_HASH_SHA256, key_raw, empty_key, key_hash) <= 0)
         return "";
      const int kh_len = MathMin(ArraySize(key_hash), 64);
      for(int i = 0; i < kh_len; ++i)
         key_block[i] = key_hash[i];
   }
   else
   {
      const int kr_len = ArraySize(key_raw);
      for(int i = 0; i < kr_len; ++i)
         key_block[i] = key_raw[i];
   }

   uchar msg_raw[];
   CT_StringToUtf8Bytes(message, msg_raw);
   const int m_len = ArraySize(msg_raw);

   uchar inner[];
   ArrayResize(inner, 64 + m_len);
   for(int i = 0; i < 64; ++i)
      inner[i] = (uchar)(key_block[i] ^ 0x36);
   for(int i = 0; i < m_len; ++i)
      inner[64 + i] = msg_raw[i];

   uchar inner_hash[];
   if(CryptEncode(CRYPT_HASH_SHA256, inner, empty_key, inner_hash) <= 0)
      return "";
   if(ArraySize(inner_hash) != 32)
      return "";

   uchar outer[96];
   for(int i = 0; i < 64; ++i)
      outer[i] = (uchar)(key_block[i] ^ 0x5C);
   for(int i = 0; i < 32; ++i)
      outer[64 + i] = inner_hash[i];

   uchar final_hash[];
   if(CryptEncode(CRYPT_HASH_SHA256, outer, empty_key, final_hash) <= 0)
      return "";

   string hex = "";
   const int fh_len = ArraySize(final_hash);
   for(int i = 0; i < fh_len; ++i)
      hex += StringFormat("%02x", final_hash[i]);
   return hex;
}

string CT_BuildHelloHmacInput(const string nonce_hex, const long login, const string server, const int channel)
{
   return nonce_hex + "|" + IntegerToString(login) + "|" + server + "|" + CT_ChannelToString(channel);
}

// Escape minimo JSON UTF-8
string CT_JsonEscape(const string s)
{
   string out = "";
   const int len = StringLen(s);
   for(int i = 0; i < len; ++i)
   {
      const ushort ch = StringGetCharacter(s, i);
      if(ch == '\\') out += "\\\\";
      else if(ch == '"') out += "\\\"";
      else if(ch == '\n') out += "\\n";
      else if(ch == '\r') out += "\\r";
      else if(ch == '\t') out += "\\t";
      else out += ShortToString(ch);
   }
   return out;
}

int CT_JsonFindKeyValuePos(const string json, const string key)
{
   const string pattern = "\"" + key + "\"";
   int pos = StringFind(json, pattern, 0);
   if(pos < 0)
      return -1;
   pos = StringFind(json, ":", pos + StringLen(pattern));
   if(pos < 0)
      return -1;
   ++pos;
   const int len = StringLen(json);
   while(pos < len)
   {
      const ushort c = StringGetCharacter(json, pos);
      if(c != ' ' && c != '\t' && c != '\r' && c != '\n')
         break;
      ++pos;
   }
   return (pos < len) ? pos : -1;
}

string CT_JsonGetString(const string json, const string key, const string fallback = "")
{
   int pos = CT_JsonFindKeyValuePos(json, key);
   if(pos < 0)
      return fallback;
   if(StringGetCharacter(json, pos) != '"')
      return fallback;
   ++pos;
   string res = "";
   const int len = StringLen(json);
   while(pos < len)
   {
      const ushort ch = StringGetCharacter(json, pos);
      if(ch == '\\' && pos + 1 < len)
      {
         const ushort nxt = StringGetCharacter(json, pos + 1);
         res += ShortToString(nxt);
         pos += 2;
         continue;
      }
      if(ch == '"')
         return res;
      res += ShortToString(ch);
      ++pos;
   }
   return fallback;
}

long CT_JsonGetLong(const string json, const string key, const long fallback = 0)
{
   int pos = CT_JsonFindKeyValuePos(json, key);
   if(pos < 0)
      return fallback;
   const int len = StringLen(json);
   int end = pos;
   while(end < len)
   {
      const ushort ch = StringGetCharacter(json, end);
      if((ch >= '0' && ch <= '9') || ch == '-')
      {
         ++end;
         continue;
      }
      break;
   }
   if(end == pos)
      return fallback;
   return StringToInteger(StringSubstr(json, pos, end - pos));
}

double CT_JsonGetDouble(const string json, const string key, const double fallback = 0.0)
{
   int pos = CT_JsonFindKeyValuePos(json, key);
   if(pos < 0)
      return fallback;
   const int len = StringLen(json);
   int end = pos;
   while(end < len)
   {
      const ushort ch = StringGetCharacter(json, end);
      if((ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == '.' || ch == 'e' || ch == 'E')
      {
         ++end;
         continue;
      }
      break;
   }
   if(end == pos)
      return fallback;
   return StringToDouble(StringSubstr(json, pos, end - pos));
}

bool CT_JsonGetBool(const string json, const string key, const bool fallback = false)
{
   const int pos = CT_JsonFindKeyValuePos(json, key);
   if(pos < 0)
      return fallback;
   if(StringSubstr(json, pos, 4) == "true")
      return true;
   if(StringSubstr(json, pos, 5) == "false")
      return false;
   return fallback;
}

int CT_JsonGetStringArray(const string json, const string key, string &out[])
{
   ArrayResize(out, 0);
   int pos = CT_JsonFindKeyValuePos(json, key);
   if(pos < 0 || StringGetCharacter(json, pos) != '[')
      return 0;
   const int end_br = StringFind(json, "]", pos);
   if(end_br <= pos)
      return 0;

   int cur = pos + 1;
   while(cur < end_br)
   {
      const int q1 = StringFind(json, "\"", cur);
      if(q1 < 0 || q1 >= end_br)
         break;
      const int q2 = StringFind(json, "\"", q1 + 1);
      if(q2 < 0 || q2 >= end_br)
         break;
      const string item = StringSubstr(json, q1 + 1, q2 - q1 - 1);
      if(StringLen(item) > 0)
      {
         const int sz = ArraySize(out);
         ArrayResize(out, sz + 1);
         out[sz] = item;
      }
      cur = q2 + 1;
   }
   return ArraySize(out);
}

// Buffer RX persistente lato EA con resync su magic 0x5443 e lettura non bloccante
class CTFrameReader
{
private:
   uchar m_buf[];
   uint  m_max_frame;

public:
   CTFrameReader() : m_max_frame(CT_MAX_FRAME_DEFAULT) { ArrayResize(m_buf, 0); }

   void Reset() { ArrayResize(m_buf, 0); }
   void SetMaxFrameBytes(const uint limit) { m_max_frame = limit; }

   // Legge tutti i byte immediatamente disponibili senza bloccare il thread del chart
   bool PollSocket(const int sock)
   {
      if(sock == INVALID_HANDLE)
         return false;
      if(!SocketIsConnected(sock))
         return false;

      int safety_loops = 0;
      while(SocketIsReadable(sock) > 0 && safety_loops < 64)
      {
         ++safety_loops;
         const uint avail = SocketIsReadable(sock);
         const int to_read = (int)MathMin((uint)16384, avail);
         if(to_read <= 0)
            break;

         uchar tmp[];
         const int got = SocketRead(sock, tmp, to_read, 1);
         if(got < 0)
            return false;
         if(got == 0)
            break;

         const int old_sz = ArraySize(m_buf);
         ArrayResize(m_buf, old_sz + got);
         for(int i = 0; i < got; ++i)
            m_buf[old_sz + i] = tmp[i];
      }
      return true;
   }

   bool NextFrame(CTDecodedFrame &out, bool &fatal_error)
   {
      fatal_error = false;
      while(ArraySize(m_buf) >= CT_HEADER_BYTES)
      {
         const int sz = ArraySize(m_buf);
         if(m_buf[0] != 0x43 || m_buf[1] != 0x54)
         {
            int found = -1;
            for(int i = 1; i + 1 < sz; ++i)
            {
               if(m_buf[i] == 0x43 && m_buf[i + 1] == 0x54)
               {
                  found = i;
                  break;
               }
            }
            if(found < 0)
            {
               const bool keep_last = (m_buf[sz - 1] == 0x43);
               if(keep_last)
               {
                  m_buf[0] = 0x43;
                  ArrayResize(m_buf, 1);
               }
               else
               {
                  ArrayResize(m_buf, 0);
               }
               return false;
            }
            ArrayCopy(m_buf, m_buf, 0, found, sz - found);
            ArrayResize(m_buf, sz - found);
            if(ArraySize(m_buf) < CT_HEADER_BYTES)
               return false;
         }

         out.header.magic         = CT_ReadU16LE(m_buf, 0);
         out.header.version       = m_buf[2];
         out.header.msg_type      = m_buf[3];
         out.header.flags         = CT_ReadU16LE(m_buf, 4);
         out.header.channel       = m_buf[6];
         out.header.epoch_lo      = m_buf[7];
         out.header.seq_or_req_id = CT_ReadU32LE(m_buf, 8);
         out.header.payload_len   = CT_ReadU32LE(m_buf, 12);

         if(out.header.version != CT_PROTO_VERSION || out.header.payload_len > m_max_frame)
         {
            fatal_error = true;
            return false;
         }

         const int total_len = CT_HEADER_BYTES + (int)out.header.payload_len;
         const int cur_sz = ArraySize(m_buf);
         if(cur_sz < total_len)
            return false;

         if(out.header.payload_len > 0)
            out.payload_utf8 = CharArrayToString(m_buf, CT_HEADER_BYTES, (int)out.header.payload_len, CP_UTF8);
         else
            out.payload_utf8 = "";

         if(cur_sz > total_len)
            ArrayCopy(m_buf, m_buf, 0, total_len, cur_sz - total_len);
         ArrayResize(m_buf, cur_sz - total_len);
         return true;
      }
      return false;
   }
};

#endif
