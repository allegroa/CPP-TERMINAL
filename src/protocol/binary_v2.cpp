#include "protocol/binary_v2.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace cpp_terminal::protocol {

namespace {

void write_u64_le(std::uint8_t* dst, std::uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu);
    }
}

void write_i64_le(std::uint8_t* dst, std::int64_t v) noexcept {
    write_u64_le(dst, std::bit_cast<std::uint64_t>(v));
}

void write_i32_le(std::uint8_t* dst, std::int32_t v) noexcept {
    detail::write_u32_le(dst, std::bit_cast<std::uint32_t>(v));
}

void write_f64_le(std::uint8_t* dst, double v) noexcept {
    write_u64_le(dst, std::bit_cast<std::uint64_t>(v));
}

std::uint64_t read_u64_le(const std::uint8_t* src) noexcept {
    std::uint64_t v = 0u;
    for (int i = 0; i < 8; ++i) {
        v |= (static_cast<std::uint64_t>(src[i]) << (i * 8));
    }
    return v;
}

std::int64_t read_i64_le(const std::uint8_t* src) noexcept {
    return std::bit_cast<std::int64_t>(read_u64_le(src));
}

std::int32_t read_i32_le(const std::uint8_t* src) noexcept {
    return std::bit_cast<std::int32_t>(detail::read_u32_le(src));
}

double read_f64_le(const std::uint8_t* src) noexcept {
    return std::bit_cast<double>(read_u64_le(src));
}

}  // namespace

std::array<std::uint8_t, kTickV2Bytes> encode_tick_v2(const TickMsg& tick) noexcept {
    std::array<std::uint8_t, kTickV2Bytes> out{};
    detail::write_u16_le(&out[0], tick.sym_id);
    write_i64_le(&out[2], tick.time_msc);
    write_f64_le(&out[10], tick.bid);
    write_f64_le(&out[18], tick.ask);
    write_f64_le(&out[26], tick.last);
    write_i64_le(&out[34], tick.vol);
    detail::write_u32_le(&out[42], tick.flags);
    detail::write_u32_le(&out[46], tick.stream_seq);
    return out;
}

bool decode_tick_v2(std::span<const std::uint8_t> bytes, TickMsg& out) noexcept {
    if (bytes.size() != kTickV2Bytes) {
        return false;
    }
    TickMsg tmp;
    tmp.sym_id = detail::read_u16_le(&bytes[0]);
    tmp.time_msc = read_i64_le(&bytes[2]);
    tmp.bid = read_f64_le(&bytes[10]);
    tmp.ask = read_f64_le(&bytes[18]);
    tmp.last = read_f64_le(&bytes[26]);
    tmp.vol = read_i64_le(&bytes[34]);
    tmp.flags = detail::read_u32_le(&bytes[42]);
    tmp.stream_seq = detail::read_u32_le(&bytes[46]);

    if (!std::isfinite(tmp.bid) || !std::isfinite(tmp.ask) || !std::isfinite(tmp.last)) {
        return false;
    }
    out = std::move(tmp);
    return true;
}

std::vector<std::uint8_t> build_binary_tick_frame(
    Channel ch,
    std::uint8_t epoch_lo,
    const TickMsg& tick) {
    const auto payload = encode_tick_v2(tick);
    FrameHeader hdr;
    hdr.magic = kFrameMagic;
    hdr.version = kProtocolVersion;
    hdr.msg_type = static_cast<std::uint8_t>(MsgType::Tick);
    hdr.flags = static_cast<std::uint16_t>(kFlagBinary | kFlagPriority);
    hdr.channel = static_cast<std::uint8_t>(ch);
    hdr.epoch_lo = epoch_lo;
    hdr.seq_or_req_id = tick.stream_seq;
    hdr.payload_len = static_cast<std::uint32_t>(payload.size());

    std::vector<std::uint8_t> frame(kHeaderSizeBytes + payload.size());
    encode_header(hdr, std::span<std::uint8_t, kHeaderSizeBytes>(frame.data(), kHeaderSizeBytes));
    std::memcpy(frame.data() + kHeaderSizeBytes, payload.data(), payload.size());
    return frame;
}

std::vector<std::uint8_t> encode_place_order_v2(const PlaceOrderMsg& msg) {
    const auto sym_len = static_cast<std::uint8_t>(std::min<std::size_t>(255u, msg.symbol.size()));
    const auto cmt_len = static_cast<std::uint8_t>(std::min<std::size_t>(255u, msg.comment.size()));

    std::uint8_t side_code = 0u;
    if (msg.side == "SELL") {
        side_code = 1u;
    }
    std::uint8_t type_code = 0u;
    if (msg.type == "LIMIT") {
        type_code = 1u;
    } else if (msg.type == "STOP") {
        type_code = 2u;
    }
    std::uint8_t filling_code = 0u;
    if (msg.filling == "FOK") {
        filling_code = 1u;
    } else if (msg.filling == "RETURN") {
        filling_code = 2u;
    }

    std::vector<std::uint8_t> out(kPlaceOrderV2HeaderBytes + sym_len + cmt_len, 0u);
    write_u64_le(&out[0], msg.client_order_id);
    write_u64_le(&out[8], msg.epoch);
    detail::write_u16_le(&out[16], msg.strategy_id);
    out[18] = side_code;
    out[19] = type_code;
    out[20] = filling_code;
    out[21] = sym_len;
    out[22] = cmt_len;
    out[23] = 0u;
    write_i32_le(&out[24], msg.deviation_pts);
    write_i32_le(&out[28], msg.ttl_ms);
    write_f64_le(&out[32], msg.volume);
    write_f64_le(&out[40], msg.price);
    write_f64_le(&out[48], msg.sl);
    write_f64_le(&out[56], msg.tp);
    write_i64_le(&out[64], msg.expiration_msc);
    write_i64_le(&out[72], msg.magic);

    if (sym_len > 0u) {
        std::memcpy(out.data() + kPlaceOrderV2HeaderBytes, msg.symbol.data(), sym_len);
    }
    if (cmt_len > 0u) {
        std::memcpy(out.data() + kPlaceOrderV2HeaderBytes + sym_len, msg.comment.data(), cmt_len);
    }
    return out;
}

bool decode_place_order_v2(std::span<const std::uint8_t> bytes, PlaceOrderMsg& out) {
    if (bytes.size() < kPlaceOrderV2HeaderBytes) {
        return false;
    }
    const std::uint8_t side_code = bytes[18];
    const std::uint8_t type_code = bytes[19];
    const std::uint8_t filling_code = bytes[20];
    const std::size_t sym_len = bytes[21];
    const std::size_t cmt_len = bytes[22];

    if (side_code > 1u || type_code > 2u || filling_code > 2u || sym_len == 0u) {
        return false;
    }
    if (bytes.size() != kPlaceOrderV2HeaderBytes + sym_len + cmt_len) {
        return false;
    }

    PlaceOrderMsg tmp;
    tmp.client_order_id = read_u64_le(&bytes[0]);
    tmp.epoch = read_u64_le(&bytes[8]);
    tmp.strategy_id = detail::read_u16_le(&bytes[16]);
    tmp.side = (side_code == 0u) ? "BUY" : "SELL";
    tmp.type = (type_code == 0u) ? "MARKET" : ((type_code == 1u) ? "LIMIT" : "STOP");
    tmp.filling = (filling_code == 0u) ? "IOC" : ((filling_code == 1u) ? "FOK" : "RETURN");
    tmp.deviation_pts = read_i32_le(&bytes[24]);
    tmp.ttl_ms = read_i32_le(&bytes[28]);
    tmp.volume = read_f64_le(&bytes[32]);
    tmp.price = read_f64_le(&bytes[40]);
    tmp.sl = read_f64_le(&bytes[48]);
    tmp.tp = read_f64_le(&bytes[56]);
    tmp.expiration_msc = read_i64_le(&bytes[64]);
    tmp.magic = read_i64_le(&bytes[72]);

    if (!std::isfinite(tmp.volume) || !std::isfinite(tmp.price) ||
        !std::isfinite(tmp.sl) || !std::isfinite(tmp.tp)) {
        return false;
    }

    tmp.symbol.assign(
        reinterpret_cast<const char*>(bytes.data() + kPlaceOrderV2HeaderBytes),
        sym_len);
    if (cmt_len > 0u) {
        tmp.comment.assign(
            reinterpret_cast<const char*>(bytes.data() + kPlaceOrderV2HeaderBytes + sym_len),
            cmt_len);
    }
    out = std::move(tmp);
    return true;
}

}  // namespace cpp_terminal::protocol
