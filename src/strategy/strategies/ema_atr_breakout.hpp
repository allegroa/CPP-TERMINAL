#pragma once

#include "market/indicators.hpp"
#include "strategy/strategy.hpp"

#include <memory>
#include <optional>

namespace cpp_terminal::strategy {

// Strategia C++20 deterministica di riferimento: EMA Fast/Slow Crossover + ATR Stop/Target
class EmaAtrStrategy final : public IStrategy {
public:
    explicit EmaAtrStrategy(core::StrategyId id = 1u);

    [[nodiscard]] core::StrategyId strategy_id() const noexcept override { return id_; }
    [[nodiscard]] std::string type_key() const override { return "ema_atr_breakout"; }
    [[nodiscard]] std::string name() const override { return "EMA_ATR_BREAKOUT"; }
    [[nodiscard]] nlohmann::json default_params() const override;
    [[nodiscard]] bool validate_params(const nlohmann::json& params, std::string& err_out) const override;

    void on_init(StrategyContext& ctx, const nlohmann::json& params) override;
    void on_warmup_bar(market::Timeframe tf, const market::Bar& hist_bar) override;
    void on_tick(StrategyContext& ctx, const protocol::TickMsg& tick) override;
    void on_bar(StrategyContext& ctx, market::Timeframe tf, const market::Bar& closed_bar) override;
    void on_order_update(StrategyContext& ctx, const StrategyOrderUpdate& upd) override;
    void on_timer(StrategyContext& ctx, core::TimestampMs server_time_msc) override;
    bool on_config_reload(
        StrategyContext& ctx,
        const nlohmann::json& new_params,
        std::string& err_out) override;

private:
    struct ConfigParams {
        int ema_fast = 9;
        int ema_slow = 21;
        int atr_period = 14;
        double sl_atr_mult = 1.5;
        double tp_atr_mult = 2.5;
        double risk_pct = 0.50;
        int max_open_positions = 1;
        double max_lots = 0.08;
        double min_atr_pts = 0.0;
    };

    static bool parse_params(const nlohmann::json& j, ConfigParams& out, std::string& err_out);
    void rebuild_indicators();

    core::StrategyId id_ = 1u;
    ConfigParams cfg_{};
    std::unique_ptr<market::EmaIndicator> ema_fast_;
    std::unique_ptr<market::EmaIndicator> ema_slow_;
    std::unique_ptr<market::AtrIndicator> atr_;
    std::optional<double> prev_fast_;
    std::optional<double> prev_slow_;
};

}  // namespace cpp_terminal::strategy
