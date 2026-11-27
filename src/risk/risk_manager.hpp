#pragma once

#include "bridge/session_registry.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"
#include "risk/news_calendar.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cpp_terminal::risk {

struct OrderIntent {
    core::AccountKey account;
    core::StrategyId strategy_id = 1u;
    std::string symbol;
    std::string side = "BUY";     // BUY | SELL
    std::string type = "MARKET";  // MARKET | LIMIT | STOP
    double volume = 0.01;
    double price = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    std::int32_t deviation_pts = 20;
    std::int32_t ttl_ms = 5000;
};

struct BrokerPrecheckData {
    bool has_order_check = false;
    bool order_check_ok = false;
    std::int32_t order_check_retcode = 0;
    std::string order_check_err;
    std::optional<double> exact_margin_req;
    std::optional<double> exact_sl_loss_ccy;
};

struct PreTradeContext {
    bridge::AccountSessionSnapshot session;
    std::optional<market::SymbolSpec> spec;
    std::optional<protocol::TickMsg> latest_tick;
    std::vector<protocol::OpenPositionInfo> open_positions;
    BrokerPrecheckData broker_check;
    std::uint64_t current_epoch = 1u;
    core::TimestampUs now_mono_us = 0;
    core::TimestampMs server_time_msc = 0;
    std::int32_t inflight_orders = 0;
    double max_spread_pts = 40.0;
    bool market_open = true;
    bool manual_trading_allowed = true;
    bool require_broker_order_check = false;
};

struct RiskDecision {
    bool allowed = false;
    std::string rule_id = "OK";
    std::string reason;
    double normalized_volume = 0.0;
    double estimated_risk_pct = 0.0;
    double estimated_margin_usage_pct = 0.0;
    double spread_pts = 0.0;
};

// Gestore rischio pre-trade con 17 controlli bloccanti, policy Netting/Hedging e Kill Switch
class RiskManager final {
public:
    explicit RiskManager(core::AppConfig config);

    void update_config(core::AppConfig config);
    void set_news_calendar(
        std::shared_ptr<const NewsCalendar> calendar,
        std::int32_t pre_minutes = 15,
        std::int32_t post_minutes = 15);

    void set_kill_switch_latched(bool latched) noexcept;
    [[nodiscard]] bool is_kill_switch_latched() const noexcept;

    // Valuta in ordine deterministico tutti i controlli pre-trade bloccanti
    [[nodiscard]] RiskDecision evaluate(
        const OrderIntent& intent,
        const PreTradeContext& ctx);

    // Registra l'invio effettivo di un ordine per rate-limiter
    void record_order_dispatched(
        const core::AccountKey& account,
        core::StrategyId strategy_id,
        core::TimestampUs now_mono_us);

    // Registra l'esito netto di un trade chiuso per il circuit breaker SL consecutivi
    void record_trade_closed_pnl(
        const core::AccountKey& account,
        core::StrategyId strategy_id,
        double net_pnl);

    [[nodiscard]] std::int32_t consecutive_losses(
        const core::AccountKey& account,
        core::StrategyId strategy_id) const;

    // Verifica se time_msc (orario server broker) ricade nella finestra di blackout rollover
    [[nodiscard]] static bool is_in_rollover_blackout(
        core::TimestampMs server_time_msc,
        const core::RolloverBlackoutConfig& blackout) noexcept;

private:
    using StrategyKey = std::pair<core::AccountKey, core::StrategyId>;

    struct DailyEquityAnchor {
        std::int64_t server_day = -1;
        double equity_high_water = 0.0;
    };

    const core::AccountConfig* find_account_config_locked(const core::AccountKey& key) const;

    mutable std::mutex mutex_;
    core::AppConfig config_;
    std::shared_ptr<const NewsCalendar> news_calendar_;
    std::int32_t news_pre_minutes_ = 15;
    std::int32_t news_post_minutes_ = 15;
    std::atomic<bool> kill_switch_latched_{false};
    std::map<core::AccountKey, DailyEquityAnchor> daily_anchors_;
    std::map<StrategyKey, std::int32_t> consecutive_sl_;
    std::map<StrategyKey, std::deque<core::TimestampUs>> recent_orders_;
};

}  // namespace cpp_terminal::risk
