#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace cpp_terminal::market {

// Timeframe standard e custom supportati dal BarBuilder su timestamp server
enum class Timeframe : std::uint32_t {
    S10 = 10,
    M1 = 60,
    M3 = 180,
    M5 = 300,
    M15 = 900,
    M30 = 1800,
    H1 = 3600,
    H4 = 14400,
    D1 = 86400
};

[[nodiscard]] constexpr std::string_view timeframe_to_string(Timeframe tf) noexcept {
    switch (tf) {
        case Timeframe::S10: return "S10";
        case Timeframe::M1:  return "M1";
        case Timeframe::M3:  return "M3";
        case Timeframe::M5:  return "M5";
        case Timeframe::M15: return "M15";
        case Timeframe::M30: return "M30";
        case Timeframe::H1:  return "H1";
        case Timeframe::H4:  return "H4";
        case Timeframe::D1:  return "D1";
        default:             return "M1";
    }
}

[[nodiscard]] inline Timeframe parse_timeframe(std::string_view s) noexcept {
    if (s == "S10" || s == "s10" || s == "10s") return Timeframe::S10;
    if (s == "M1"  || s == "m1")  return Timeframe::M1;
    if (s == "M3"  || s == "m3"  || s == "3m")  return Timeframe::M3;
    if (s == "M5"  || s == "m5")  return Timeframe::M5;
    if (s == "M15" || s == "m15") return Timeframe::M15;
    if (s == "M30" || s == "m30") return Timeframe::M30;
    if (s == "H1"  || s == "h1")  return Timeframe::H1;
    if (s == "H4"  || s == "h4")  return Timeframe::H4;
    if (s == "D1"  || s == "d1")  return Timeframe::D1;
    return Timeframe::M1;
}

[[nodiscard]] constexpr std::int64_t timeframe_duration_ms(Timeframe tf) noexcept {
    return static_cast<std::int64_t>(tf) * 1000LL;
}

// Allinea un timestamp broker (time_msc server) all'inizio della candela del timeframe
[[nodiscard]] constexpr core::TimestampMs align_bar_open_msc(
    core::TimestampMs server_time_msc,
    Timeframe tf) noexcept {
    const auto dur = timeframe_duration_ms(tf);
    if (dur <= 0) {
        return server_time_msc;
    }
    if (server_time_msc >= 0) {
        return (server_time_msc / dur) * dur;
    }
    const auto rem = server_time_msc % dur;
    return (rem == 0) ? server_time_msc : (server_time_msc - rem - dur);
}

// Specifiche contrattuali e vincoli di trading per singolo simbolo/account
struct SymbolSpec {
    std::string symbol;
    std::int32_t digits = 5;
    double point = 0.00001;
    double tick_size = 0.00001;
    double tick_value = 1.0;
    double contract_size = 100000.0;
    double volume_min = 0.01;
    double volume_max = 100.0;
    double volume_step = 0.01;
    double volume_limit = 0.0;
    std::int32_t stops_level = 0;
    std::int32_t freeze_level = 0;
    std::int32_t filling_mode = 0;
    std::int32_t trade_mode = 4;  // SYMBOL_TRADE_MODE_FULL
    std::string currency_base;
    std::string currency_profit;
    std::string currency_margin;
    double swap_long = 0.0;
    double swap_short = 0.0;
    core::TimestampMs updated_at_msc = 0;

    // Normalizza un volume grezzo per difetto allo step e lo confina in [volume_min, volume_max]
    [[nodiscard]] double normalize_volume(double raw_volume) const noexcept {
        if (!std::isfinite(raw_volume) || raw_volume <= 0.0) {
            return 0.0;
        }
        const double min_v = (volume_min > 0.0) ? volume_min : 0.01;
        const double max_v = (volume_max >= min_v) ? volume_max : min_v;
        const double step = (volume_step > 0.0) ? volume_step : min_v;

        double clamped = std::clamp(raw_volume, min_v, max_v);
        const double steps = std::floor((clamped - min_v) / step + 1e-9);
        double normalized = min_v + std::max(0.0, steps) * step;
        normalized = std::clamp(normalized, min_v, max_v);
        // Rimuove residui binari IEEE-754 oltre l'ottava cifra decimale
        return std::round(normalized * 1e8) / 1e8;
    }

    // Calcola lo spread espresso in punti del simbolo
    [[nodiscard]] double spread_points(double bid, double ask) const noexcept {
        if (point <= 0.0 || !std::isfinite(bid) || !std::isfinite(ask) || ask < bid) {
            return 0.0;
        }
        return (ask - bid) / point;
    }

    [[nodiscard]] bool is_tradable() const noexcept {
        return trade_mode != 0;
    }
};

// Candela OHLCV costruita su timestamp server broker
struct Bar {
    core::TimestampMs open_time_msc = 0;
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    std::int64_t tick_volume = 0;
    std::int64_t real_volume = 0;
    double spread_pts = 0.0;
    bool is_closed = false;
};

}  // namespace cpp_terminal::market
