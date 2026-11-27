#pragma once

#include "scheduler/scheduler_types.hpp"
#include <string_view>
#include <array>

namespace bot26::scheduler {

struct SymbolSpecStub {
    double margin_initial_001{0.0};  // Margine richiesto per 0.01 lotto in EUR
    double min_sl_loss_001{0.0};      // Perdita per SL minimo con 0.01 lotto in EUR
    double raw_cost_pts{0.0};         // Costo RAW (spread + comm) in punti
};

enum class PairAdmissibility : std::uint8_t {
    Admissible = 0,
    RejectedMarginExceeded,
    RejectedMinSlExceeded,
    RejectedRawCostRatio,
    RejectedGbpAudCondition,
    RejectedUnknownPair
};

class UniverseSelector {
public:
    static constexpr std::array<std::string_view, 20> kFxG8Pairs = {
        "EURUSD", "GBPUSD", "USDJPY", "USDCHF", "AUDUSD",
        "NZDUSD", "USDCAD", "EURGBP", "EURJPY", "EURCHF",
        "EURAUD", "EURNZD", "EURCAD", "GBPJPY", "GBPCHF",
        "GBPAUD", "GBPCAD", "AUDJPY", "AUDCAD", "NZDJPY"
    };

    inline static constexpr double kGbpAudMinCapitalEur = 1075.0;

    [[nodiscard]] static bool is_fx_g8_pair(std::string_view symbol) noexcept;

    [[nodiscard]] static PairAdmissibility evaluate_pair(
        std::string_view symbol,
        double C_i,
        const SymbolSpecStub& spec,
        double expected_tp_pts
    ) noexcept;

    [[nodiscard]] static std::string_view to_string(PairAdmissibility res) noexcept;
};

} // namespace bot26::scheduler
