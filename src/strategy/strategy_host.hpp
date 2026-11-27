#pragma once

#include "bridge/broker_adapter.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"
#include "strategy/strategy.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cpp_terminal::strategy {

// Ospita e orchestra le strategie C++ in ordine deterministico (zero unordered_*)
class StrategyHost final {
public:
    StrategyHost(const core::IClock& clock, bridge::IBrokerAdapter& broker);

    bool register_strategy(
        std::unique_ptr<IStrategy> strat,
        core::AccountKey account,
        std::string symbol,
        market::Timeframe tf,
        const nlohmann::json& params,
        bool enabled,
        std::string& err_out,
        std::string label = {});

    bool update_strategy(
        core::StrategyId id,
        std::unique_ptr<IStrategy> replacement_if_type_changed,
        core::AccountKey new_account,
        std::string new_symbol,
        market::Timeframe new_tf,
        const nlohmann::json& new_params,
        bool new_enabled,
        std::string new_label,
        bool& stream_changed_out,
        std::string& err_out);

    bool unregister_strategy(
        core::StrategyId id,
        bool close_open_positions,
        std::string& err_out);

    std::size_t close_strategy_positions(
        core::StrategyId id,
        const std::optional<core::AccountKey>& fallback_account = std::nullopt);

    [[nodiscard]] std::optional<core::StrategyId> next_available_strategy_id() const;

    bool set_strategy_enabled(core::StrategyId id, bool enabled);
    bool reload_strategy_params(
        core::StrategyId id,
        const nlohmann::json& new_params,
        std::string& err_out);

    void reset_all_for_run();

    // Alimenta deterministicamente gli indicatori con le barre storiche chiuse senza inviare ordini
    std::size_t warmup_strategy(
        core::StrategyId id,
        const std::vector<market::Bar>& historical_bars);

    void on_backfill_completed(
        const core::AccountKey& acc,
        const std::string& symbol,
        market::Timeframe tf,
        const std::vector<market::Bar>& all_bars);

    [[nodiscard]] std::vector<std::pair<std::string, market::Timeframe>> list_required_streams(
        const core::AccountKey& acc) const;

    [[nodiscard]] std::vector<core::StrategyInstanceConfig> export_configs() const;

    void on_tick(const core::AccountKey& acc, const protocol::TickMsg& tick);
    void on_bar_closed(
        const core::AccountKey& acc,
        const std::string& symbol,
        market::Timeframe tf,
        const market::Bar& closed_bar);
    void on_order_update(const core::AccountKey& acc, const StrategyOrderUpdate& upd);
    void on_timer(core::TimestampMs server_time_msc);

    [[nodiscard]] std::vector<StrategyInfo> list_strategies() const;
    [[nodiscard]] std::optional<StrategyInfo> find_strategy(core::StrategyId id) const;

private:
    struct StrategySlot {
        std::unique_ptr<IStrategy> impl;
        core::AccountKey account;
        std::optional<core::AccountKey> last_active_account;
        std::string symbol;
        market::Timeframe timeframe = market::Timeframe::M1;
        bool enabled = false;
        std::string label;
        std::size_t warmup_bars_fed = 0u;
        core::TimestampMs last_closed_bar_open_msc = 0;
        nlohmann::json params_json = nlohmann::json::object();
        StrategyMetrics metrics;
        std::string last_error;
    };

    [[nodiscard]] static bool account_matches(
        const core::AccountKey& slot_acc,
        const core::AccountKey& event_acc) noexcept;
    [[nodiscard]] StrategyContext make_context(const StrategySlot& slot) const noexcept;
    [[nodiscard]] static StrategyInfo to_info(core::StrategyId id, const StrategySlot& slot);
    std::size_t warmup_slot_locked(StrategySlot& slot, const std::vector<market::Bar>& historical_bars);

    const core::IClock& clock_;
    bridge::IBrokerAdapter& broker_;
    mutable std::recursive_mutex mutex_;
    std::map<core::StrategyId, StrategySlot> slots_;
};

}  // namespace cpp_terminal::strategy
