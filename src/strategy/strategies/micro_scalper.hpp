#pragma once

#include "market/indicators.hpp"
#include "strategy/strategy.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>

namespace cpp_terminal::strategy {

// Porting deterministico C++20 di MicroScalper v1.20 (Trend Pullback EMA200 Slope + BB/EMA21 + Stochastic)
class MicroScalperStrategy final : public IStrategy {
public:
    explicit MicroScalperStrategy(core::StrategyId id = 4u);

    [[nodiscard]] core::StrategyId strategy_id() const noexcept override { return id_; }
    [[nodiscard]] std::string type_key() const override { return "micro_scalper"; }
    [[nodiscard]] std::string name() const override { return "MicroScalper v1.20"; }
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
        int ema_trend_period = 200;
        int ema_fast_period = 21;
        double min_ema_slope_pts = 3.0;
        int slope_lookback_bars = 5;
        int bb_period = 20;
        double bb_dev = 2.0;
        int stoch_k = 5;
        int stoch_d = 3;
        int stoch_slowing = 3;
        double stoch_buy_level = 20.0;
        double stoch_sell_level = 80.0;
        int atr_period = 14;
        double max_atr_pts = 80.0;
        double max_spread_pts = 10.0;
        double sl_pts = 80.0;
        double tp_pts = 50.0;
        double be_trigger_pts = 30.0;
        double be_buffer_pts = 8.0;
        int max_bars_open = 30;
        int start_hour = 8;
        int morning_end_hour = -1;
        int afternoon_start_hour = -1;
        int end_hour = 20;
        int friday_entry_cutoff_hour = 16;
        bool close_friday_eod = true;
        double fixed_lot = 0.01;
        double risk_pct = 1.0;
        double max_lots = 0.10;
        double max_daily_loss_money = 25.0;
        int max_consecutive_sl = 2;
    };

    struct UtcClockFields {
        std::int64_t day_id = 0;
        int day_of_week = 0;
        int hour = 0;
        int minute = 0;
    };

    static bool parse_params(const nlohmann::json& j, ConfigParams& out, std::string& err_out);
    [[nodiscard]] static UtcClockFields decompose_utc(core::TimestampMs time_msc) noexcept;
    [[nodiscard]] bool is_entry_time_allowed(const UtcClockFields& dt) const noexcept;
    [[nodiscard]] static bool is_friday_eod_close(const UtcClockFields& dt) noexcept;
    void update_daily_roll(std::int64_t day_id) noexcept;
    void rebuild_indicators();
    void feed_indicator_bar(const market::Bar& bar);
    void manage_open_positions_tick(StrategyContext& ctx, const protocol::TickMsg& tick, const UtcClockFields& dt);

    core::StrategyId id_ = 4u;
    ConfigParams cfg_{};

    std::unique_ptr<market::EmaIndicator> ema_trend_;
    std::unique_ptr<market::EmaIndicator> ema_fast_;
    std::unique_ptr<market::BollingerBandsIndicator> bb_;
    std::unique_ptr<market::StochasticIndicator> stoch_;
    std::unique_ptr<market::AtrIndicator> atr_;

    std::deque<double> ema_trend_hist_;
    std::optional<market::Bar> prev_bar_;
    std::optional<double> prev_stoch_k_;
    std::optional<double> cur_atr_;

    std::int64_t last_day_id_ = -1;
    double daily_loss_ = 0.0;
    int consecutive_sl_ = 0;
    double last_expected_sl_money_ = 0.0;
    std::map<std::int64_t, double> last_sent_sl_by_pos_;
};

}  // namespace cpp_terminal::strategy
