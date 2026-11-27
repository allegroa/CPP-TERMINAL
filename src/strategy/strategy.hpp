#pragma once

#include "bridge/broker_adapter.hpp"
#include "core/clock.hpp"
#include "core/types.hpp"
#include "execution/order_types.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"
#include "risk/risk_manager.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace cpp_terminal::strategy {

// Metriche live/replay per singola strategia (gross_loss espresso come grandezza positiva >= 0)
struct StrategyMetrics {
    std::uint64_t trades_total = 0u;
    std::uint64_t wins = 0u;
    std::uint64_t losses = 0u;
    double gross_profit = 0.0;
    double gross_loss = 0.0;
    double net_pnl = 0.0;
    double peak_pnl = 0.0;
    double max_drawdown_pct = 0.0;

    [[nodiscard]] double win_rate_pct() const noexcept {
        return (trades_total > 0u)
                   ? (static_cast<double>(wins) * 100.0) / static_cast<double>(trades_total)
                   : 0.0;
    }

    [[nodiscard]] double profit_factor() const noexcept {
        if (gross_loss > 1e-12) {
            return gross_profit / gross_loss;
        }
        return (gross_profit > 1e-12) ? 99.99 : 0.0;
    }
};

struct StrategyInfo {
    core::StrategyId strategy_id = 1u;
    std::string type_key;
    std::string name;
    std::string label;
    core::AccountKey account;
    std::string symbol;
    market::Timeframe timeframe = market::Timeframe::M1;
    bool enabled = false;
    std::size_t warmup_bars_fed = 0u;
    nlohmann::json params_json = nlohmann::json::object();
    StrategyMetrics metrics;
    std::string last_error;
};

struct StrategyOrderUpdate {
    core::ClientOrderId client_order_id = 0u;
    core::StrategyId strategy_id = 1u;
    std::string symbol;
    std::string side;
    execution::OrderState state = execution::OrderState::Unknown;
    std::int64_t order_ticket = 0;
    std::int64_t position_id = 0;
    double volume_filled = 0.0;
    double price_fill = 0.0;
    bool has_realized_pnl = false;
    double realized_net_pnl = 0.0;
    std::string detail;
};

// Contesto runtime isolato per singolo strategy_id, identico in Live e Replay
struct StrategyContext {
    const core::IClock& clock;
    bridge::IBrokerAdapter& broker;
    core::AccountKey account;
    core::StrategyId strategy_id = 1u;
    std::string symbol;
    market::Timeframe timeframe = market::Timeframe::M1;

    [[nodiscard]] execution::SubmitResult submit_market_order(
        const std::string& sym,
        const std::string& side,
        double volume,
        double sl,
        double tp = 0.0,
        std::int32_t deviation_pts = 20,
        std::int32_t ttl_ms = 5000) {
        risk::OrderIntent intent;
        intent.account = account;
        intent.strategy_id = strategy_id;
        intent.symbol = sym.empty() ? symbol : sym;
        intent.side = side;
        intent.type = "MARKET";
        intent.volume = volume;
        intent.sl = sl;
        intent.tp = tp;
        intent.deviation_pts = deviation_pts;
        intent.ttl_ms = ttl_ms;
        return broker.submit_order(intent);
    }

    [[nodiscard]] std::vector<protocol::OpenPositionInfo> own_open_positions(
        const std::string& sym = {}) const {
        const std::string filter_sym = sym.empty() ? symbol : sym;
        std::vector<protocol::OpenPositionInfo> out;
        for (const auto& pos : broker.open_positions(account)) {
            if (core::extract_strategy_id(pos.magic) != strategy_id) {
                continue;
            }
            if (!filter_sym.empty() && pos.symbol != filter_sym) {
                continue;
            }
            out.push_back(pos);
        }
        return out;
    }

    std::size_t close_strategy_positions(
        const std::string& sym = {},
        const std::string& only_side = {}) {
        std::size_t closed_reqs = 0u;
        for (const auto& pos : own_open_positions(sym)) {
            if (!only_side.empty() && pos.side != only_side) {
                continue;
            }
            const std::int64_t pid = (pos.position_id > 0) ? pos.position_id : pos.ticket;
            if (broker.close_position(account, pid, pos.symbol, pos.magic, pos.volume)) {
                ++closed_reqs;
            }
        }
        return closed_reqs;
    }

    // Modifica SL/TP di una posizione appartenente esclusivamente a questo strategy_id
    bool modify_position(
        const protocol::OpenPositionInfo& pos,
        double new_sl,
        double new_tp) {
        if (core::extract_strategy_id(pos.magic) != strategy_id) {
            return false;
        }
        const std::int64_t pid = (pos.position_id > 0) ? pos.position_id : pos.ticket;
        return broker.modify_position(account, pid, pos.symbol, pos.magic, new_sl, new_tp);
    }
};

// Interfaccia base astratta per strategie algoritmiche C++20 condivise tra Live e Replay
class IStrategy {
public:
    virtual ~IStrategy() = default;

    [[nodiscard]] virtual core::StrategyId strategy_id() const noexcept = 0;
    [[nodiscard]] virtual std::string type_key() const { return name(); }
    [[nodiscard]] virtual std::string name() const = 0;
    [[nodiscard]] virtual nlohmann::json default_params() const = 0;
    [[nodiscard]] virtual bool validate_params(const nlohmann::json& params, std::string& err_out) const = 0;

    virtual void on_init(StrategyContext& ctx, const nlohmann::json& params) = 0;
    virtual void on_warmup_bar(market::Timeframe tf, const market::Bar& hist_bar) {
        (void)tf;
        (void)hist_bar;
    }
    virtual void on_tick(StrategyContext& ctx, const protocol::TickMsg& tick) = 0;
    virtual void on_bar(StrategyContext& ctx, market::Timeframe tf, const market::Bar& closed_bar) = 0;
    virtual void on_order_update(StrategyContext& ctx, const StrategyOrderUpdate& upd) = 0;
    virtual void on_timer(StrategyContext& ctx, core::TimestampMs server_time_msc) = 0;
    virtual bool on_config_reload(
        StrategyContext& ctx,
        const nlohmann::json& new_params,
        std::string& err_out) = 0;
};

}  // namespace cpp_terminal::strategy
