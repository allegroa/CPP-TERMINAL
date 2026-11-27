#pragma once

#include "bridge/session_registry.hpp"
#include "core/clock_sync.hpp"
#include "core/types.hpp"
#include "execution/order_manager.hpp"
#include "strategy/strategy.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace cpp_terminal::core {

struct UiPositionRow {
    AccountKey account;
    std::int64_t ticket = 0;
    std::int64_t position_id = 0;
    std::int64_t magic = 0;
    bool managed = false;
    std::string symbol;
    std::string side;
    double volume = 0.0;
    double price_open = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    double profit = 0.0;
    double swap = 0.0;
    TimestampMs time_msc = 0;
    std::string comment;
};

struct UiPendingRow {
    AccountKey account;
    std::int64_t ticket = 0;
    std::int64_t magic = 0;
    bool managed = false;
    std::string symbol;
    std::string type;
    double volume = 0.0;
    double price_open = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    TimestampMs time_msc = 0;
    std::string comment;
};

// Snapshot coerente pubblicato lock-free su TripleBuffer verso la GUI a 20-30 Hz
struct UiSnapshot {
    std::uint64_t seq = 0u;
    TimestampUs published_mono_us = 0;
    std::uint64_t journal_epoch = 1u;
    int target_hz = 25;

    bool kill_switch_latched = false;
    bool global_paused = false;
    double global_daily_dd_pct = 0.0;

    std::size_t specs_count = 0u;
    std::uint64_t total_ticks = 0u;
    std::uint64_t total_bars = 0u;
    std::uint64_t telemetry_written = 0u;
    std::uint64_t reconciler_drifts = 0u;
    std::uint64_t reconciler_runs = 0u;

    std::vector<bridge::AccountSessionSnapshot> accounts;
    std::map<AccountKey, bool> account_manual_trading;
    std::vector<UiPositionRow> positions;
    std::vector<UiPendingRow> pendings;
    std::vector<execution::ManagedOrder> managed_orders;
    std::vector<strategy::StrategyInfo> strategies;

    std::array<std::uint32_t, ClockSync::kRttHistogramBuckets> aggregated_rtt_histogram{};
    TimestampUs aggregated_rtt_p50_us = 0;
    TimestampUs aggregated_rtt_p99_us = 0;
    std::uint64_t aggregated_rtt_samples = 0u;
};

}  // namespace cpp_terminal::core
