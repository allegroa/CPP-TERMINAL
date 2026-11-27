#include "protocol/hmac_auth.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace cpp_terminal::protocol {

namespace {

inline constexpr std::array<std::uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

constexpr std::uint32_t rotr32(std::uint32_t v, std::uint32_t n) noexcept {
    return (v >> n) | (v << (32u - n));
}

void process_sha256_block(std::array<std::uint32_t, 8>& state, const std::uint8_t* block) noexcept {
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16u; ++i) {
        const std::size_t off = i * 4u;
        w[i] = (static_cast<std::uint32_t>(block[off]) << 24u) |
               (static_cast<std::uint32_t>(block[off + 1u]) << 16u) |
               (static_cast<std::uint32_t>(block[off + 2u]) << 8u) |
               static_cast<std::uint32_t>(block[off + 3u]);
    }
    for (std::size_t i = 16u; i < 64u; ++i) {
        const std::uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
        const std::uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    auto [a, b, c, d, e, f, g, h] = state;
    for (std::size_t i = 0; i < 64u; ++i) {
        const std::uint32_t S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        const std::uint32_t ch = (e & f) ^ ((~e) & g);
        const std::uint32_t temp1 = h + S1 + ch + kSha256K[i] + w[i];
        const std::uint32_t S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

std::string bytes_to_hex_lower(std::span<const std::uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(bytes.size() * 2u);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const std::uint8_t b = bytes[i];
        out[i * 2u] = kHex[(b >> 4u) & 0x0Fu];
        out[i * 2u + 1u] = kHex[b & 0x0Fu];
    }
    return out;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

}  // namespace

std::array<std::uint8_t, kSha256DigestSize> sha256_bytes(std::span<const std::uint8_t> data) {
    std::array<std::uint32_t, 8> state = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

    const std::size_t full_blocks = data.size() / 64u;
    for (std::size_t i = 0; i < full_blocks; ++i) {
        process_sha256_block(state, data.data() + i * 64u);
    }

    std::array<std::uint8_t, 128> tail{};
    const std::size_t rem = data.size() % 64u;
    if (rem > 0u) {
        std::memcpy(tail.data(), data.data() + full_blocks * 64u, rem);
    }
    tail[rem] = 0x80u;

    const std::size_t pad_blocks = (rem + 1u + 8u <= 64u) ? 1u : 2u;
    const std::uint64_t bit_len = static_cast<std::uint64_t>(data.size()) * 8ULL;
    const std::size_t len_off = pad_blocks * 64u - 8u;
    for (std::size_t i = 0; i < 8u; ++i) {
        tail[len_off + i] = static_cast<std::uint8_t>((bit_len >> ((7u - i) * 8u)) & 0xFFULL);
    }

    for (std::size_t b = 0; b < pad_blocks; ++b) {
        process_sha256_block(state, tail.data() + b * 64u);
    }

    std::array<std::uint8_t, kSha256DigestSize> digest{};
    for (std::size_t i = 0; i < 8u; ++i) {
        digest[i * 4u] = static_cast<std::uint8_t>((state[i] >> 24u) & 0xFFu);
        digest[i * 4u + 1u] = static_cast<std::uint8_t>((state[i] >> 16u) & 0xFFu);
        digest[i * 4u + 2u] = static_cast<std::uint8_t>((state[i] >> 8u) & 0xFFu);
        digest[i * 4u + 3u] = static_cast<std::uint8_t>(state[i] & 0xFFu);
    }
    return digest;
}

std::array<std::uint8_t, kSha256DigestSize> hmac_sha256_bytes(
    std::string_view key,
    std::string_view message) {
    constexpr std::size_t kBlockSize = 64u;
    std::array<std::uint8_t, kBlockSize> key_block{};

    if (key.size() > kBlockSize) {
        const auto hashed = sha256_bytes(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(key.data()), key.size()));
        std::memcpy(key_block.data(), hashed.data(), hashed.size());
    } else if (!key.empty()) {
        std::memcpy(key_block.data(), key.data(), key.size());
    }

    std::vector<std::uint8_t> inner;
    inner.reserve(kBlockSize + message.size());
    for (std::size_t i = 0; i < kBlockSize; ++i) {
        inner.push_back(static_cast<std::uint8_t>(key_block[i] ^ 0x36u));
    }
    inner.insert(
        inner.end(),
        reinterpret_cast<const std::uint8_t*>(message.data()),
        reinterpret_cast<const std::uint8_t*>(message.data()) + message.size());

    const auto inner_hash = sha256_bytes(inner);

    std::array<std::uint8_t, kBlockSize + kSha256DigestSize> outer{};
    for (std::size_t i = 0; i < kBlockSize; ++i) {
        outer[i] = static_cast<std::uint8_t>(key_block[i] ^ 0x5Cu);
    }
    std::memcpy(outer.data() + kBlockSize, inner_hash.data(), inner_hash.size());

    return sha256_bytes(outer);
}

std::string hmac_sha256_hex(std::string_view key, std::string_view message) {
    const auto digest = hmac_sha256_bytes(key, message);
    return bytes_to_hex_lower(digest);
}

std::string generate_nonce_hex(std::size_t num_bytes) {
    if (num_bytes == 0u) {
        return {};
    }
    std::vector<std::uint8_t> buf(num_bytes, 0u);
    const NTSTATUS status = BCryptGenRandom(
        nullptr,
        buf.data(),
        static_cast<ULONG>(buf.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status < 0) {
        throw std::runtime_error("BCryptGenRandom fallita durante generazione nonce");
    }
    return bytes_to_hex_lower(buf);
}

bool constant_time_equals(std::string_view a, std::string_view b) noexcept {
    const std::size_t max_len = std::max(a.size(), b.size());
    volatile std::uint8_t diff = static_cast<std::uint8_t>(a.size() != b.size());
    for (std::size_t i = 0; i < max_len; ++i) {
        const std::uint8_t ca = (i < a.size()) ? static_cast<std::uint8_t>(a[i]) : 0u;
        const std::uint8_t cb = (i < b.size()) ? static_cast<std::uint8_t>(b[i]) : 0u;
        diff = static_cast<std::uint8_t>(diff | static_cast<std::uint8_t>(ca ^ cb));
    }
    return diff == 0u;
}

std::string_view channel_to_string(Channel ch) noexcept {
    switch (ch) {
        case Channel::Data: return "DATA";
        case Channel::Exec: return "EXEC";
        case Channel::Worker: return "WORKER";
        case Channel::Ctrl:
        default: return "CTRL";
    }
}

std::string build_hello_hmac_input(
    std::string_view nonce_hex,
    std::int64_t login,
    std::string_view server,
    Channel ch) {
    return std::string(nonce_hex) + "|" + std::to_string(login) + "|" +
           std::string(server) + "|" + std::string(channel_to_string(ch));
}

bool verify_hello_hmac(
    std::string_view secret,
    std::string_view nonce_hex,
    std::int64_t login,
    std::string_view server,
    Channel ch,
    std::string_view provided_hmac_hex) {
    if (secret.empty() || nonce_hex.empty() || provided_hmac_hex.size() != kSha256DigestSize * 2u) {
        return false;
    }
    const auto input = build_hello_hmac_input(nonce_hex, login, server, ch);
    const auto expected = hmac_sha256_hex(secret, input);
    const auto normalized_provided = to_lower_ascii(provided_hmac_hex);
    return constant_time_equals(expected, normalized_provided);
}

}  // namespace cpp_terminal::protocol
