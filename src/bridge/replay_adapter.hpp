#pragma once

#include "bridge/broker_adapter.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "market/bar_builder.hpp"
#include "market/market_data_store.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"
#include "risk/risk_manager.hpp"
#include "storage/persistence_writer.hpp"
#include "strategy/strategy_host.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace bot26::scheduler {
class MultiAgentScheduler;
}

namespace cpp_terminal::bridge {

enum class ReplayFidelity : std::uint8_t {
    L0_BasicBidAsk = 0,
    L1_LatencyAndSlippage = 1,
    L2_BrokerConstraints = 2
};

struct ReplayConfig {
    ReplayFidelity fidelity = ReplayFidelity::L2_BrokerConstraints;
    std::uint64_t seed = 42u;
    core::AccountKey account{"TickmillEU-Replay", 100001};
    std::string currency = "EUR";
    double initial_balance = 10000.0;
    std::int32_t leverage = 30;
    core::MarginMode margin_mode = core::MarginMode::Hedging;
    std::int32_t simulated_latency_ms = 25;
    double extra_spread_pts = 2.0;
    double max_slippage_pts = 3.0;
    double commission_per_lot_roundtrip = 4.0;
    double swap_per_lot_per_day = 0.0;
    core::RolloverBlackoutConfig rollover_blackout{"23:55", "00:10"};
    bool enable_risk_manager = true;
    bool collect_deals = true;
    bool fast_mode = false;
    core::TimestampMs from_msc = 0;
    core::TimestampMs to_msc = 0;
};

struct ReplayReport {
    ReplayFidelity fidelity = ReplayFidelity::L2_BrokerConstraints;
    std::uint64_t seed = 42u;
    std::uint64_t ticks_processed = 0u;
    std::uint64_t bars_closed = 0u;
    std::uint64_t orders_submitted = 0u;
    std::uint64_t orders_filled = 0u;
    std::uint64_t orders_rejected = 0u;
    std::uint64_t closed_trades = 0u;
    std::uint64_t winning_trades = 0u;

    double initial_balance = 10000.0;
    double final_balance = 10000.0;
    double final_equity = 10000.0;
    double net_pnl = 0.0;
    double gross_profit = 0.0;
    double gross_loss = 0.0;
    double total_commission = 0.0;
    double total_swap = 0.0;
    double max_drawdown_pct = 0.0;
    double win_rate_pct = 0.0;
    double profit_factor = 0.0;
    std::uint64_t deterministic_hash = 0u;

    std::vector<storage::DealRecord> deals;
    std::vector<double> equity_curve;
    std::vector<double> closed_trade_pnls;
};

// Simulatore storico deterministico multi-livello (L0/L1/L2) sullo stesso contratto di LiveBrokerAdapter
class ReplayAdapter final : public IBrokerAdapter {
public:
    ReplayAdapter(ReplayConfig replay_cfg, core::AppConfig risk_app_cfg);

    void register_symbol_spec(const market::SymbolSpec& spec);
    void set_order_update_callback(
        std::function<void(const core::AccountKey&, const strategy::StrategyOrderUpdate&)> cb);
    void set_scheduler(bot26::scheduler::MultiAgentScheduler* scheduler) noexcept { scheduler_ = scheduler; }
    [[nodiscard]] bot26::scheduler::MultiAgentScheduler* scheduler() const noexcept { return scheduler_; }

    [[nodiscard]] const core::SimulatedClock& clock() const noexcept { return clock_; }

    // Esegue il replay cronologico zero-lookahead su una serie ordinata di tick
    [[nodiscard]] ReplayReport run_ticks(
        const std::string& symbol,
        market::Timeframe tf,
        const std::vector<protocol::TickMsg>& ticks,
        strategy::StrategyHost& host);

    // Fast path senza copia/ordinamento per serie gia' ordinate per time_msc crescente
    [[nodiscard]] ReplayReport run_ticks_presorted(
        const std::string& symbol,
        market::Timeframe tf,
        const std::vector<protocol::TickMsg>& presorted_ticks,
        strategy::StrategyHost& host);

    // IBrokerAdapter
    [[nodiscard]] execution::SubmitResult submit_order(const risk::OrderIntent& intent) override;
    bool modify_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double new_sl,
        double new_tp) override;
    bool close_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double volume) override;
    bool cancel_order(
        const core::AccountKey& key,
        std::int64_t order_ticket,
        std::int64_t magic) override;

    [[nodiscard]] std::vector<protocol::OpenPositionInfo> open_positions(
        const core::AccountKey& key) const override;
    [[nodiscard]] std::vector<protocol::PendingOrderInfo> pending_orders(
        const core::AccountKey& key) const override;
    [[nodiscard]] std::optional<AccountSessionSnapshot> account_snapshot(
        const core::AccountKey& key) const override;
    [[nodiscard]] std::optional<market::SymbolSpec> symbol_spec(
        const core::AccountKey& key,
        const std::string& symbol) const override;
    [[nodiscard]] std::optional<protocol::TickMsg> latest_tick(
        const core::AccountKey& key,
        const std::string& symbol) const override;
    [[nodiscard]] std::vector<market::Bar> bars(
        const core::AccountKey& key,
        const std::string& symbol,
        market::Timeframe tf) const override;

    // Loader CSV e generatore deterministico per backtest senza file esterni
    [[nodiscard]] static std::vector<protocol::TickMsg> load_ticks_csv(
        const std::filesystem::path& path,
        const std::string& symbol);
    [[nodiscard]] static std::vector<protocol::TickMsg> load_bars_m1_csv_as_ticks(
        const std::filesystem::path& path,
        const std::string& symbol,
        double spread_price = 0.00010,
        double point = 0.0);
    [[nodiscard]] static std::vector<protocol::TickMsg> load_ticks_or_bars_auto(
        const std::filesystem::path& path,
        const std::string& symbol,
        double point = 0.00001,
        double default_spread_price = 0.00010);
    [[nodiscard]] static std::vector<protocol::TickMsg> load_mt5_hcc_file_as_ticks(
        const std::filesystem::path& path,
        const std::string& symbol,
        double point = 0.00001,
        core::TimestampMs from_msc = 0,
        core::TimestampMs to_msc = 0);
    [[nodiscard]] static std::vector<protocol::TickMsg> load_mt5_hcc_files_as_ticks(
        const std::vector<std::filesystem::path>& paths,
        const std::string& symbol,
        double point = 0.00001,
        core::TimestampMs from_msc = 0,
        core::TimestampMs to_msc = 0);
    [[nodiscard]] static std::vector<protocol::TickMsg> generate_synthetic_trend_ticks(
        const std::string& symbol,
        core::TimestampMs start_msc,
        int num_bars_m1,
        double start_price,
        double point);

private:
    enum class DelayedCmdKind : std::uint8_t {
        Place = 0,
        Close = 1,
        Modify = 2
    };

    struct DelayedCmd {
        DelayedCmdKind kind = DelayedCmdKind::Place;
        core::TimestampMs execute_at_msc = 0;
        core::ClientOrderId coid = 0u;
        risk::OrderIntent intent;
        std::int64_t position_id = 0;
        std::int64_t magic = 0;
        double volume = 0.0;
        double new_sl = 0.0;
        double new_tp = 0.0;
    };

    void reset_simulation_state();
    void process_delayed_commands(core::TimestampMs current_msc);
    void execute_place_now(const risk::OrderIntent& intent, core::ClientOrderId coid);
    void execute_close_now(std::int64_t position_id, double volume, const char* reason_str);
    void execute_modify_now(std::int64_t position_id, double new_sl, double new_tp);
    void evaluate_stops_and_equity(const protocol::TickMsg& tick);
    void close_position_internal(
        std::size_t idx,
        double volume_to_close,
        double close_px,
        const char* reason_str);
    [[nodiscard]] double sample_slippage_price(double point);
    [[nodiscard]] std::uint64_t compute_report_hash(const ReplayReport& rep) const noexcept;
    [[nodiscard]] std::optional<market::SymbolSpec> find_spec(const std::string& symbol) const;

    ReplayConfig replay_cfg_;
    core::AppConfig risk_app_cfg_;
    core::SimulatedClock clock_;
    std::mt19937_64 rng_;

    std::map<std::string, market::SymbolSpec> specs_;
    std::unique_ptr<market::MarketDataStore> market_data_;
    std::unique_ptr<risk::RiskManager> risk_;
    std::function<void(const core::AccountKey&, const strategy::StrategyOrderUpdate&)> order_update_cb_;

    std::map<std::string, protocol::TickMsg> last_ticks_;
    std::vector<protocol::OpenPositionInfo> positions_;
    std::vector<protocol::PendingOrderInfo> pendings_;
    std::map<std::int64_t, double> entry_commission_by_pos_;
    std::vector<DelayedCmd> delayed_cmds_;
    std::vector<storage::DealRecord> deals_;
    std::vector<double> equity_curve_;
    std::vector<double> closed_trade_pnls_;
    std::uint64_t closed_trades_ = 0u;
    std::uint64_t winning_trades_ = 0u;

    std::string fast_symbol_;
    bool fast_active_ = false;
    bool has_fast_last_tick_ = false;
    protocol::TickMsg fast_last_tick_{};
    const market::SymbolSpec* fast_spec_ptr_ = nullptr;
    const market::BarBuilder* fast_builder_ptr_ = nullptr;

    core::ClientOrderId coid_seq_ = 0u;
    std::int64_t ticket_seq_ = 1000;
    std::int64_t position_seq_ = 5000;
    std::int64_t deal_seq_ = 8000;

    double balance_ = 10000.0;
    double equity_ = 10000.0;
    double margin_ = 0.0;
    double peak_equity_ = 10000.0;
    double max_dd_pct_ = 0.0;
    double gross_profit_ = 0.0;
    double gross_loss_ = 0.0;
    double total_commission_ = 0.0;
    double total_swap_ = 0.0;
    std::uint64_t orders_submitted_ = 0u;
    std::uint64_t orders_filled_ = 0u;
    std::uint64_t orders_rejected_ = 0u;
    bot26::scheduler::MultiAgentScheduler* scheduler_{nullptr};
};

}  // namespace cpp_terminal::bridge
