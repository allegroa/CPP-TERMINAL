#pragma once

#include "market/market_types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace cpp_terminal::risk {

struct PositionSizeEstimate {
    double normalized_volume = 0.0;
    double sl_distance_pts = 0.0;
    double estimated_risk_ccy = 0.0;
    double estimated_risk_pct = 0.0;
    double estimated_margin_ccy = 0.0;
    bool valid = false;
};

// Calcola il volume normalizzato da percentuale di rischio su equity e distanza Stop Loss
[[nodiscard]] inline PositionSizeEstimate calculate_position_size(
    const market::SymbolSpec& spec,
    double equity,
    std::int32_t leverage,
    double risk_pct,
    double entry_price,
    double sl_price) noexcept {
    PositionSizeEstimate out;
    const double sl_diff = std::abs(entry_price - sl_price);
    if (!std::isfinite(equity) || equity <= 0.0 ||
        !std::isfinite(risk_pct) || risk_pct <= 0.0 ||
        !std::isfinite(entry_price) || entry_price <= 0.0 ||
        !std::isfinite(sl_price) || sl_price <= 0.0 ||
        sl_diff <= 1e-12 ||
        spec.point <= 0.0 || spec.tick_size <= 0.0 || spec.tick_value <= 0.0) {
        return out;
    }

    const double loss_per_lot = (sl_diff / spec.tick_size) * spec.tick_value;
    if (!std::isfinite(loss_per_lot) || loss_per_lot <= 1e-12) {
        return out;
    }

    const double budget_ccy = equity * (risk_pct / 100.0);
    const double raw_lots = budget_ccy / loss_per_lot;
    const double norm = spec.normalize_volume(raw_lots);

    out.normalized_volume = norm;
    out.sl_distance_pts = sl_diff / spec.point;
    out.estimated_risk_ccy = loss_per_lot * norm;
    out.estimated_risk_pct = (out.estimated_risk_ccy / equity) * 100.0;
    out.estimated_margin_ccy =
        (norm * std::max(1.0, spec.contract_size) * entry_price) /
        static_cast<double>(std::max<std::int32_t>(1, leverage));
    out.valid = (norm > 0.0);
    return out;
}

}  // namespace cpp_terminal::risk
