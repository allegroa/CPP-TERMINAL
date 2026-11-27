#pragma once

#include "protocol/frame.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace cpp_terminal::protocol {

inline constexpr std::size_t kSha256DigestSize = 32u;

// Calcola il digest SHA-256 (RFC 6234) in C++20 puro
[[nodiscard]] std::array<std::uint8_t, kSha256DigestSize> sha256_bytes(std::span<const std::uint8_t> data);

// Calcola HMAC-SHA256 (RFC 2104) e restituisce i 32 byte grezzi
[[nodiscard]] std::array<std::uint8_t, kSha256DigestSize> hmac_sha256_bytes(
    std::string_view key,
    std::string_view message);

// Calcola HMAC-SHA256 e formatta come stringa hex minuscola (64 caratteri)
[[nodiscard]] std::string hmac_sha256_hex(std::string_view key, std::string_view message);

// Genera un nonce crittograficamente sicuro in esadecimale minuscolo
[[nodiscard]] std::string generate_nonce_hex(std::size_t num_bytes = 16u);

// Confronto a tempo costante resistente a timing side-channel
[[nodiscard]] bool constant_time_equals(std::string_view a, std::string_view b) noexcept;

// Converte Channel in stringa canonica ("CTRL", "DATA", "EXEC")
[[nodiscard]] std::string_view channel_to_string(Channel ch) noexcept;

// Costruisce la stringa canonica firmata da EA e verificata da C++:
// "<nonce_hex>|<login>|<server>|<channel>"
[[nodiscard]] std::string build_hello_hmac_input(
    std::string_view nonce_hex,
    std::int64_t login,
    std::string_view server,
    Channel ch);

// Verifica l'HMAC inviato nel messaggio HELLO (case-insensitive sull'hex, constant-time sui 32 byte)
[[nodiscard]] bool verify_hello_hmac(
    std::string_view secret,
    std::string_view nonce_hex,
    std::int64_t login,
    std::string_view server,
    Channel ch,
    std::string_view provided_hmac_hex);

}  // namespace cpp_terminal::protocol
