#pragma once

#include <compare>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace cpp_terminal::core {

// Identificatori tipizzati del dominio core
using AccountId = std::int64_t;
using StrategyId = std::uint16_t;
using ClientOrderId = std::uint64_t;
using TimestampUs = std::int64_t;
using TimestampMs = std::int64_t;
using Price = double;
using Volume = double;

// Chiave univoca di una sessione account MT5
struct AccountKey {
    std::string server;
    std::int64_t login = 0;

    auto operator<=>(const AccountKey&) const = default;
};

// Modalita' operative e di margine del conto MT5
enum class TradeMode : std::uint8_t {
    Demo = 0,
    Live = 1
};

enum class MarginMode : std::uint8_t {
    Hedging = 0,
    Netting = 1,
    Exchange = 2
};

// Stato globale dell'engine mostrato anche dalla UI reattiva J.A.R.V.I.S.
enum class EngineStatus : std::uint8_t {
    Booting = 0,
    Ready = 1,
    OrderPulse = 2,
    Degraded = 3,
    KillSwitch = 4
};

// Namespace magic32 riservato (bit 30 = 1 => >= 1.073.741.824, positivo su int32/int64)
// Struttura: [bit31=0] [bit30=1] [bit29..20=strategy_id (1..1023)] [bit19..0=coid_low20]
inline constexpr std::uint32_t kMagicNamespaceBit = 0x40000000u;
inline constexpr std::uint32_t kMagicSignBit = 0x80000000u;
inline constexpr std::uint16_t kMinStrategyId = 1u;
inline constexpr std::uint16_t kMaxStrategyId = 1023u;
inline constexpr std::uint32_t kStrategyMask = 0x3FFu;
inline constexpr std::uint32_t kCoidLow20Mask = 0x000FFFFFu;

// Genera un magic number univoco isolato da eventuali altri EA presenti sul conto MT5
[[nodiscard]] constexpr std::uint32_t make_magic32(StrategyId strategy_id, ClientOrderId coid) {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        throw std::invalid_argument("strategy_id fuori dall'intervallo valido 1..1023");
    }
    const auto sid = static_cast<std::uint32_t>(strategy_id) & kStrategyMask;
    const auto coid_low = static_cast<std::uint32_t>(coid & kCoidLow20Mask);
    return kMagicNamespaceBit | (sid << 20u) | coid_low;
}

// Estrae lo strategy_id (1..1023) se il magic appartiene al namespace CPP-TERMINAL, altrimenti 0
[[nodiscard]] constexpr StrategyId extract_strategy_id(std::int64_t magic) noexcept {
    if (magic <= 0 || magic > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max())) {
        return 0u;
    }
    const auto raw = static_cast<std::uint32_t>(magic);
    if ((raw & kMagicSignBit) != 0u || (raw & kMagicNamespaceBit) == 0u) {
        return 0u;
    }
    return static_cast<StrategyId>((raw >> 20u) & kStrategyMask);
}

// Estrae i 20 bit bassi del client_order_id dal magic number
[[nodiscard]] constexpr std::uint32_t extract_coid_low20(std::int64_t magic) noexcept {
    if (magic <= 0 || magic > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max())) {
        return 0u;
    }
    return static_cast<std::uint32_t>(magic) & kCoidLow20Mask;
}

// Verifica se un magic appartiene esclusivamente al namespace gestito da CPP-TERMINAL
[[nodiscard]] constexpr bool is_managed_magic(std::int64_t magic) noexcept {
    return extract_strategy_id(magic) >= kMinStrategyId;
}

}  // namespace cpp_terminal::core
