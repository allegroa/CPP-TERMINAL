#pragma once

#include "bridge/session_registry.hpp"
#include "core/clock_sync.hpp"
#include "core/types.hpp"
#include "execution/order_manager.hpp"
#include "scheduler/scheduler_types.hpp"
#include "strategy/strategy.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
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

/// Bucket di classificazione statistica per ordinamento
enum class RankingBucket : std::uint8_t {
    Ranked      = 0, // In classifica oggettiva 1..N
    NoData      = 1, // Senza trade completati (coda intermedia)
    Quarantined = 2  // In quarantena o ritirato (coda finale)
};

/// Riga per la corsia di un agent nella timeline scheduler
struct UiAgentRow {
    std::int32_t                        strategy_id{0};
    bot26::scheduler::PoolId            pool{bot26::scheduler::PoolId::Demo};
    std::string                         symbol{};
    std::string                         strategy_name{};
    bot26::scheduler::AgentScheduleState state{bot26::scheduler::AgentScheduleState::ArmedWaiting};
    bot26::scheduler::AgentMaturityState maturity{bot26::scheduler::AgentMaturityState::DemoProbation};
    double                              capital_ci_eur{1000.0};
    double                              efficiency_score{0.0};
    std::int32_t                        efficiency_rank{0}; // 1..N se Ranked, 0 se NoData o Quarantined
    RankingBucket                       bucket{RankingBucket::NoData};
    double                              net_pnl_eur{0.0};
    std::int32_t                        trade_count{0};
    std::int32_t                        win_count{0};
    std::int32_t                        loss_count{0};
    double                              pf_net{0.0};
    double                              sqn{0.0};
    double                              max_dd_pct{0.0};
    bool                                has_active_lease{false};
    std::int64_t                        lease_expiry_msc{0};
    double                              open_trade_floating_pnl{0.0};
};

/// Esposizione aggregata per singola valuta G8 verso il limite 15k€ (ARC-02)
struct UiCcyExposure {
    std::string currency{}; // es. "EUR", "USD"
    double      long_eur{0.0};
    double      short_eur{0.0};
    double      cap_eur{15000.0};
};

/// Modalità di ordinamento corsie timeline
using TimelineSortMode = bot26::scheduler::TimelineSortMode;

/// Filtro visivo pool/stato
enum class TimelineFilterMode : std::uint8_t {
    All        = 0,
    LiveOnly   = 1,
    DemoOnly   = 2,
    ActiveOnly = 3
};

/// Raggruppamento visivo
enum class TimelineGroupMode : std::uint8_t {
    None   = 0,
    Symbol = 1,
    State  = 2
};

// Funzioni pure di ordinamento e virtualizzazione UI (testabili e 100% Qt-free)
inline void sort_agent_rows(std::vector<UiAgentRow>& rows, TimelineSortMode mode) {
    std::sort(rows.begin(), rows.end(), [mode](const UiAgentRow& a, const UiAgentRow& b) {
        if (mode == TimelineSortMode::EfficiencyDesc) {
            // 1. Bucket prioritario: Ranked (0) prima di NoData (1) prima di Quarantined (2)
            if (static_cast<std::uint8_t>(a.bucket) != static_cast<std::uint8_t>(b.bucket)) {
                return static_cast<std::uint8_t>(a.bucket) < static_cast<std::uint8_t>(b.bucket);
            }
            if (a.bucket == RankingBucket::Ranked) {
                // Nel bucket Ranked: rank 1..N crescente (rank 1 è migliore di rank 2)
                if (a.efficiency_rank != b.efficiency_rank) {
                    return a.efficiency_rank < b.efficiency_rank;
                }
                if (a.efficiency_score != b.efficiency_score) {
                    return a.efficiency_score > b.efficiency_score;
                }
            }
            // Tie-break su PnL netto DESC poi ID ASC
            if (a.net_pnl_eur != b.net_pnl_eur) {
                return a.net_pnl_eur > b.net_pnl_eur;
            }
            return a.strategy_id < b.strategy_id;
        }
        if (mode == TimelineSortMode::PnlDesc) {
            if (a.net_pnl_eur != b.net_pnl_eur) {
                return a.net_pnl_eur > b.net_pnl_eur;
            }
            return a.strategy_id < b.strategy_id;
        }
        if (mode == TimelineSortMode::SymbolAsc) {
            if (a.symbol != b.symbol) {
                return a.symbol < b.symbol;
            }
            return a.strategy_id < b.strategy_id;
        }
        if (mode == TimelineSortMode::StateAsc) {
            if (static_cast<std::uint8_t>(a.state) != static_cast<std::uint8_t>(b.state)) {
                return static_cast<std::uint8_t>(a.state) < static_cast<std::uint8_t>(b.state);
            }
            return a.strategy_id < b.strategy_id;
        }
        // TimelineSortMode::IdAsc
        return a.strategy_id < b.strategy_id;
    });
}

[[nodiscard]] inline std::vector<UiAgentRow> filter_agent_rows(
    const std::vector<UiAgentRow>& rows,
    TimelineFilterMode filter) {
    if (filter == TimelineFilterMode::All) return rows;
    std::vector<UiAgentRow> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        if (filter == TimelineFilterMode::LiveOnly && r.pool == bot26::scheduler::PoolId::Live) {
            out.push_back(r);
        } else if (filter == TimelineFilterMode::DemoOnly && r.pool == bot26::scheduler::PoolId::Demo) {
            out.push_back(r);
        } else if (filter == TimelineFilterMode::ActiveOnly &&
                   (r.state == bot26::scheduler::AgentScheduleState::ActiveInTrade ||
                    r.state == bot26::scheduler::AgentScheduleState::ArmedWaiting)) {
            out.push_back(r);
        }
    }
    return out;
}

[[nodiscard]] inline std::pair<int, int> calculate_visible_row_range(
    int scroll_y,
    int viewport_height,
    int total_rows,
    int row_height = 22,
    int buffer_rows = 5) noexcept {
    if (total_rows <= 0 || row_height <= 0 || viewport_height <= 0) {
        return {0, 0};
    }
    const int first = std::max(0, (scroll_y / row_height) - buffer_rows);
    const int count = (viewport_height / row_height) + (2 * buffer_rows) + 2;
    const int last = std::min(total_rows - 1, first + count);
    return {first, last};
}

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

    // =========================================================================
    // MultiAgentScheduler & Cluster S7 Extensions (CTR-01-OUT-11..13)
    // =========================================================================
    std::uint64_t                                  rank_epoch{0u};
    bot26::scheduler::SchedulerPoolSnapshot        demo_pool{};
    bot26::scheduler::SchedulerPoolSnapshot        live_pool{};
    std::vector<UiAgentRow>                        agents{};
    std::vector<bot26::scheduler::BotActivitySegment> activity_segments{};
    std::vector<UiCcyExposure>                     ccy_exposures{};
    bot26::scheduler::ClusterNodeStatus            cluster_node{};
    bot26::scheduler::SentimentSnapshot            latest_sentiment{};
};

}  // namespace cpp_terminal::core
