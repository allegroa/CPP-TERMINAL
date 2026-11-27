#pragma once

#include <cstdint>
#include <span>

namespace cpp_terminal::protocol {

// Costanti framing binario fisso 16 byte (little-endian)
inline constexpr std::uint16_t kFrameMagic = 0x5443u;  // "TC"
inline constexpr std::uint8_t kProtocolVersion = 1u;
inline constexpr std::uint32_t kDefaultMaxFrameBytes = 65536u;
inline constexpr std::size_t kHeaderSizeBytes = 16u;

// Tipi di messaggio supportati dal protocollo wire v2.0/v2.1
enum class MsgType : std::uint8_t {
    AuthChallenge = 1,
    Hello = 2,
    HelloAck = 3,
    Ping = 4,
    Pong = 5,
    Tick = 6,
    BarClose = 7,
    AccountSnapshot = 8,
    TradeEvent = 9,
    SubscribeSymbols = 10,
    Resync = 11,
    GetSymbolSpecs = 12,
    CheckOrder = 13,
    CalcMargin = 14,
    CalcProfit = 15,
    GetHistoryBars = 16,
    GetOpenPositions = 17,
    GetPendingOrders = 18,
    GetDealsHistory = 19,
    GetCmdStatus = 20,
    PlaceOrder = 21,
    ModifyPosition = 22,
    ClosePosition = 23,
    CancelOrder = 24,
    CmdAck = 25,
    CmdReply = 26,
    SentimentQuery = 27,
    InferRequest = 28,
    JobSubmit = 29,
    JobResult = 30
};

// Canali logici/fisici della connessione MT5 e AI-Link
enum class Channel : std::uint8_t {
    Ctrl = 0,
    Data = 1,
    Exec = 2,
    Worker = 3
};

// Bitmask flag del frame header
inline constexpr std::uint16_t kFlagBinary = 1u << 0u;
inline constexpr std::uint16_t kFlagChunkCont = 1u << 1u;
inline constexpr std::uint16_t kFlagChunkLast = 1u << 2u;
inline constexpr std::uint16_t kFlagPriority = 1u << 3u;

// Header binario a lunghezza fissa di 16 byte
struct FrameHeader {
    std::uint16_t magic = kFrameMagic;
    std::uint8_t version = kProtocolVersion;
    std::uint8_t msg_type = 0u;
    std::uint16_t flags = 0u;
    std::uint8_t channel = static_cast<std::uint8_t>(Channel::Ctrl);
    std::uint8_t epoch_lo = 0u;
    std::uint32_t seq_or_req_id = 0u;
    std::uint32_t payload_len = 0u;
};

static_assert(sizeof(FrameHeader) == kHeaderSizeBytes, "FrameHeader deve occupare esattamente 16 byte");

enum class FrameDecodeStatus : std::uint8_t {
    Ok = 0,
    InvalidMagic = 1,
    UnsupportedVersion = 2,
    PayloadTooLarge = 3
};

namespace detail {

constexpr void write_u16_le(std::uint8_t* dst, std::uint16_t value) noexcept {
    dst[0] = static_cast<std::uint8_t>(value & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((value >> 8u) & 0xFFu);
}

constexpr void write_u32_le(std::uint8_t* dst, std::uint32_t value) noexcept {
    dst[0] = static_cast<std::uint8_t>(value & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((value >> 8u) & 0xFFu);
    dst[2] = static_cast<std::uint8_t>((value >> 16u) & 0xFFu);
    dst[3] = static_cast<std::uint8_t>((value >> 24u) & 0xFFu);
}

[[nodiscard]] constexpr std::uint16_t read_u16_le(const std::uint8_t* src) noexcept {
    return static_cast<std::uint16_t>(src[0]) |
           (static_cast<std::uint16_t>(src[1]) << 8u);
}

[[nodiscard]] constexpr std::uint32_t read_u32_le(const std::uint8_t* src) noexcept {
    return static_cast<std::uint32_t>(src[0]) |
           (static_cast<std::uint32_t>(src[1]) << 8u) |
           (static_cast<std::uint32_t>(src[2]) << 16u) |
           (static_cast<std::uint32_t>(src[3]) << 24u);
}

}  // namespace detail

// Serializza l'header in ordine little-endian indipendente dall'architettura host
constexpr void encode_header(const FrameHeader& header, std::span<std::uint8_t, kHeaderSizeBytes> out) noexcept {
    detail::write_u16_le(&out[0], header.magic);
    out[2] = header.version;
    out[3] = header.msg_type;
    detail::write_u16_le(&out[4], header.flags);
    out[6] = header.channel;
    out[7] = header.epoch_lo;
    detail::write_u32_le(&out[8], header.seq_or_req_id);
    detail::write_u32_le(&out[12], header.payload_len);
}

// Decodifica e valida un header di 16 byte controllando magic, versione e limite payload
[[nodiscard]] constexpr FrameDecodeStatus decode_header(
    std::span<const std::uint8_t, kHeaderSizeBytes> in,
    FrameHeader& out,
    std::uint32_t max_payload_bytes = kDefaultMaxFrameBytes) noexcept {
    out.magic = detail::read_u16_le(&in[0]);
    if (out.magic != kFrameMagic) {
        return FrameDecodeStatus::InvalidMagic;
    }

    out.version = in[2];
    if (out.version != kProtocolVersion) {
        return FrameDecodeStatus::UnsupportedVersion;
    }

    out.msg_type = in[3];
    out.flags = detail::read_u16_le(&in[4]);
    out.channel = in[6];
    out.epoch_lo = in[7];
    out.seq_or_req_id = detail::read_u32_le(&in[8]);
    out.payload_len = detail::read_u32_le(&in[12]);

    if (out.payload_len > max_payload_bytes) {
        return FrameDecodeStatus::PayloadTooLarge;
    }

    return FrameDecodeStatus::Ok;
}

}  // namespace cpp_terminal::protocol
