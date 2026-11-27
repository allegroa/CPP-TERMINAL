#pragma once

#include "scheduler/scheduler_types.hpp"
#include "core/config.hpp"
#include <array>
#include <string_view>
#include <cmath>

namespace bot26::scheduler {

enum class AllocationResult : std::uint8_t {
    Success = 0,
    RejectedCapitalCap,
    RejectedCcyDirCap,
    RejectedLotBelowMin,
    RejectedInvalidAgent,
    RejectedAgentNotArmed,
    RejectedQuarantined,
    RejectedKMaxLive
};

struct SizingResult {
    double lots{0.0};
    double risk_money{0.0};
    bool valid{false};
};

class CapitalLedger {
public:
    explicit CapitalLedger(const bot26::core::CapitalModelConfig& cfg,
                           const bot26::core::SchedulerConfig& sched_cfg);

    [[nodiscard]] double get_capital(PoolId pool, std::int32_t strategy_id) const noexcept;
    [[nodiscard]] AgentCapital get_agent_capital(PoolId pool, std::int32_t strategy_id) const noexcept;
    [[nodiscard]] double get_total_allocated(PoolId pool) const noexcept;
    [[nodiscard]] double get_ccy_exposure(std::uint8_t ccy_idx, std::uint8_t dir_idx) const noexcept;
    [[nodiscard]] double get_ccy_dir_cap() const noexcept;
    [[nodiscard]] std::int32_t get_active_slots(PoolId pool) const noexcept;

    void reset_capital(PoolId pool, std::int32_t strategy_id) noexcept;

    [[nodiscard]] SizingResult calculate_sizing(double C_i, double loss_per_lot_at_sl,
                                                double vol_min, double vol_step, double vol_max) const noexcept;

    [[nodiscard]] AllocationResult can_allocate(PoolId pool, std::int32_t strategy_id,
                                                std::string_view symbol, std::uint8_t side,
                                                double C_i) const noexcept;

    [[nodiscard]] bool allocate_lease(SlotLease& lease, std::string_view symbol, std::uint8_t side,
                                      std::int64_t client_order_id, std::int64_t position_id,
                                      double reserved_margin, std::int64_t now_msc) noexcept;

    [[nodiscard]] bool release_lease(SlotLease& lease, std::string_view symbol, std::uint8_t side,
                                     double net_pnl, std::int64_t deal_id, std::int64_t now_msc,
                                     QuarantineReason& out_quarantine_reason) noexcept;

    static int parse_currency(std::string_view ccy) noexcept;
    static bool extract_pair_currencies(std::string_view symbol, int& out_base, int& out_quote) noexcept;

private:
    [[nodiscard]] static std::size_t agent_index(std::int32_t strategy_id) noexcept {
        return static_cast<std::size_t>(strategy_id - kMinStrategyId);
    }

    bot26::core::CapitalModelConfig cfg_;
    bot26::core::SchedulerConfig sched_cfg_;

    std::array<AgentCapital, kMaxAgents> demo_capitals_{};
    std::array<std::array<double, 2>, 8> ccy_exposure_{}; // 8 valute G8 x 2 direzioni (0: LONG, 1: SHORT)
    double total_allocated_demo_{0.0};
    std::int32_t active_slots_demo_{0};
    std::int32_t active_slots_live_{0};
};

} // namespace bot26::scheduler
