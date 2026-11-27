#pragma once

#include "protocol/frame.hpp"
#include "protocol/messages.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace cpp_terminal::protocol {

// Dimensione fissa payload binario TickV2 (50 byte little-endian)
inline constexpr std::size_t kTickV2Bytes = 50u;
// Dimensione header fisso payload binario PlaceOrderV2 (80 byte + symbol + comment)
inline constexpr std::size_t kPlaceOrderV2HeaderBytes = 80u;

// Codifica/decodifica TickV2 (50B) in formato binario little-endian
[[nodiscard]] std::array<std::uint8_t, kTickV2Bytes> encode_tick_v2(const TickMsg& tick) noexcept;
[[nodiscard]] bool decode_tick_v2(std::span<const std::uint8_t> bytes, TickMsg& out) noexcept;

// Costruisce frame wire completo da 66 byte (16B header + 50B TickV2 con kFlagBinary)
[[nodiscard]] std::vector<std::uint8_t> build_binary_tick_frame(
    Channel ch,
    std::uint8_t epoch_lo,
    const TickMsg& tick);

// Codifica/decodifica PlaceOrderV2 in formato binario compatto con validazione limiti
[[nodiscard]] std::vector<std::uint8_t> encode_place_order_v2(const PlaceOrderMsg& msg);
[[nodiscard]] bool decode_place_order_v2(std::span<const std::uint8_t> bytes, PlaceOrderMsg& out);

}  // namespace cpp_terminal::protocol
