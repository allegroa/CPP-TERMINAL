#include "scheduler/universe_selector.hpp"
#include <algorithm>

namespace bot26::scheduler {

bool UniverseSelector::is_fx_g8_pair(std::string_view symbol) noexcept {
    for (const auto& pair : kFxG8Pairs) {
        if (pair == symbol) {
            return true;
        }
    }
    return false;
}

PairAdmissibility UniverseSelector::evaluate_pair(
    std::string_view symbol,
    double C_i,
    const SymbolSpecStub& spec,
    double expected_tp_pts
) noexcept {
    if (!is_fx_g8_pair(symbol)) {
        return PairAdmissibility::RejectedUnknownPair;
    }

    // Regola U1: Filtro speciale GBPAUD (C_i >= 1.075 EUR)
    if (symbol == "GBPAUD" && C_i < kGbpAudMinCapitalEur) {
        return PairAdmissibility::RejectedGbpAudCondition;
    }

    // Regola U2: Margine per 0.01 lotti <= 5.5% * C_i
    const double max_allowed_margin = 0.055 * C_i;
    if (spec.margin_initial_001 > max_allowed_margin) {
        return PairAdmissibility::RejectedMarginExceeded;
    }

    // Regola U3: Perdita per SL minimo con 0.01 lotti <= 1.0% * C_i
    const double max_allowed_sl_loss = 0.010 * C_i;
    if (spec.min_sl_loss_001 > max_allowed_sl_loss) {
        return PairAdmissibility::RejectedMinSlExceeded;
    }

    // Regola U4: Costo RAW (spread + comm) <= 20% del TP atteso
    if (expected_tp_pts > 0.0) {
        const double cost_ratio = spec.raw_cost_pts / expected_tp_pts;
        if (cost_ratio > 0.20) {
            return PairAdmissibility::RejectedRawCostRatio;
        }
    }

    return PairAdmissibility::Admissible;
}

std::string_view UniverseSelector::to_string(PairAdmissibility res) noexcept {
    switch (res) {
        case PairAdmissibility::Admissible:              return "ADMISSIBLE";
        case PairAdmissibility::RejectedMarginExceeded:   return "REJECTED_MARGIN_EXCEEDED";
        case PairAdmissibility::RejectedMinSlExceeded:    return "REJECTED_MIN_SL_EXCEEDED";
        case PairAdmissibility::RejectedRawCostRatio:     return "REJECTED_RAW_COST_RATIO";
        case PairAdmissibility::RejectedGbpAudCondition:  return "REJECTED_GBPAUD_CAPITAL_FLOOR";
        case PairAdmissibility::RejectedUnknownPair:      return "REJECTED_UNKNOWN_PAIR";
    }
    return "UNKNOWN";
}

} // namespace bot26::scheduler
