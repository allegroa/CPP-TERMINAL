#pragma once

#include "scheduler/scheduler_types.hpp"
#include "core/config.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace bot26::scheduler {

/// Singola transazione chiusa registrata per la valutazione statistica
struct ClosedTradeRecord {
    std::int32_t  strategy_id{0};
    double        net_pnl{0.0};
    double        gross_pnl{0.0};
    double        commission{0.0};
    double        swap{0.0};
    double        capital_at_open{1000.0};
    std::int64_t  open_ts_msc{0};
    std::int64_t  close_ts_msc{0};
    bool          is_sl{false};
};

/// Metriche calcolate e stato del gate di promozione per singolo bot
struct BotPromotionMetrics {
    std::int32_t  strategy_id{0};
    std::int32_t  closed_trades{0};
    std::int32_t  active_days{0};
    double        net_profit_factor{0.0};
    double        net_pnl_cum{0.0};
    double        net_pnl_norm_1000{0.0};
    double        peak_capital{1000.0};
    double        max_drawdown_pct{0.0};
    double        sqn{0.0};
    double        replay_drift_pct{0.0};
    std::int32_t  critical_errors{0};
    double        current_capital{1000.0};
    std::int32_t  consecutive_sl{0};
    double        rolling_20_pf{0.0};

    double        efficiency_score{0.0};
    std::int32_t  efficiency_rank{0};
    std::uint8_t  bucket{1}; // 0 = RANKED, 1 = NO_DATA, 2 = QUARANTINED/RETIRED
    bool          gate_passed{false};
};

/// Valutatore oggettivo per Promotion Gate, Ranking anti-jitter e Auto-Demotion
class PromotionEvaluator {
public:
    PromotionEvaluator(
        const bot26::core::PromotionGateConfig& gate_cfg,
        const bot26::core::AutoDemotionConfig& demotion_cfg,
        const bot26::core::CapitalModelConfig& cap_cfg);

    // -------------------------------------------------------------------------
    // Registrazione Eventi Deal & Errori
    // -------------------------------------------------------------------------
    void record_trade(
        std::int32_t strategy_id,
        double net_pnl,
        double gross_pnl,
        double commission,
        double swap,
        double capital_at_open,
        std::int64_t open_ts_msc,
        std::int64_t close_ts_msc,
        bool is_sl = false);

    void record_critical_error(std::int32_t strategy_id) noexcept;
    void reset_bot(std::int32_t strategy_id) noexcept;
    void set_replay_drift(std::int32_t strategy_id, double drift_pct) noexcept;

    // -------------------------------------------------------------------------
    // Ricalcolo Metriche, Punteggio ed Efficienza (Anti-Jitter)
    // -------------------------------------------------------------------------
    void recalculate_metrics(
        std::int32_t strategy_id,
        double current_Ci,
        AgentMaturityState maturity);

    void recalculate_all_ranks();

    [[nodiscard]] std::uint64_t rank_epoch() const noexcept { return rank_epoch_; }
    [[nodiscard]] BotPromotionMetrics get_metrics(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] std::vector<BotPromotionMetrics> get_all_metrics() const;

    // -------------------------------------------------------------------------
    // Valutazione Promotion Gate (ALG-06 Sez. 5.1)
    // -------------------------------------------------------------------------
    [[nodiscard]] bool evaluate_promotion_gate(
        std::int32_t strategy_id,
        std::string& out_reason) const;

    // -------------------------------------------------------------------------
    // Valutazione Auto-Demotion (ALG-06 Sez. 5.3)
    // -------------------------------------------------------------------------
    [[nodiscard]] std::optional<QuarantineReason> evaluate_auto_demotion(
        PoolId pool,
        std::int32_t strategy_id,
        double current_Ci) const noexcept;

    // -------------------------------------------------------------------------
    // Promozione Manuale Demo -> Live (CMD-27, R02_LIVE_LOCK)
    // -------------------------------------------------------------------------
    bool promote_to_live(
        std::int32_t strategy_id,
        bool live_lock_unlocked,
        AgentMaturityState& out_maturity,
        std::string& err_out);

    // Helper statici per formule matematiche pure
    [[nodiscard]] static double compute_sqn(const std::vector<double>& pnls) noexcept;
    [[nodiscard]] static double compute_efficiency_score(
        double sqn,
        double net_pf,
        double net_pnl_norm_1000,
        double max_dd_pct,
        std::int32_t closed_trades) noexcept;

private:
    [[nodiscard]] static std::size_t agent_index(std::int32_t strategy_id) noexcept {
        return static_cast<std::size_t>(strategy_id - kMinStrategyId);
    }

    bot26::core::PromotionGateConfig gate_cfg_;
    bot26::core::AutoDemotionConfig  demotion_cfg_;
    bot26::core::CapitalModelConfig  cap_cfg_;

    mutable std::mutex               mutex_;
    std::uint64_t                    rank_epoch_{1};

    struct BotTradeHistory {
        std::vector<double>             pnls{};
        std::deque<double>              recent_20_pnls{};
        std::set<std::int64_t>          active_calendar_days{};
        std::int32_t                    consecutive_sl{0};
        double                          running_capital{1000.0};
        double                          peak_capital{1000.0};
        double                          max_drawdown_pct{0.0};
        double                          gross_profit{0.0};
        double                          gross_loss{0.0};
        double                          net_pnl_cum{0.0};
        std::int32_t                    critical_errors{0};
        double                          replay_drift_pct{0.0};
        AgentMaturityState              maturity{AgentMaturityState::DemoProbation};
    };

    std::array<BotTradeHistory, kMaxAgents>     histories_{};
    std::array<BotPromotionMetrics, kMaxAgents> cached_metrics_{};
};

} // namespace bot26::scheduler

namespace cpp_terminal::scheduler {
using PromotionEvaluator = bot26::scheduler::PromotionEvaluator;
using BotPromotionMetrics = bot26::scheduler::BotPromotionMetrics;
using ClosedTradeRecord = bot26::scheduler::ClosedTradeRecord;
}
