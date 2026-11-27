#pragma once

#include "market/indicators.hpp"
#include "strategy/strategy.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>

namespace cpp_terminal::strategy {

// Porting deterministico C++20 di NightOwl_MR v1.52 (Mean Reversion Asiatica BB + RSI + Protezione Londra)
class NightOwlMrStrategy final : public IStrategy {
public:
    explicit NightOwlMrStrategy(core::StrategyId id = 2u);

    [[nodiscard]] core::StrategyId strategy_id() const noexcept override { return id_; }
    [[nodiscard]] std::string type_key() const override { return "night_owl_mr"; }
    [[nodiscard]] std::string name() const override { return "NightOwl MR v1.52"; }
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
        int bb_period = 30;
        double bb_dev = 2.50;
        int rsi_period = 18;
        int rsi_extreme = 22;
        int atr_period = 14;
        double max_atr_pts = 80.0;
        double sl_pts = 110.0;
        double tp_pts = 50.0;
        double be_trigger_pts = 0.0;
        double be_buffer_pts = 10.0;
        double trailing_stop_pts = 0.0;
        int start_hour = 3;
        int end_hour = 8;
        bool close_at_session_end = false;
        int london_protection_hour = 8;
        bool friday_rollover_filter = true;
        double max_spread_pts = 20.0;
        double fixed_lot = 0.01;
        double risk_pct = 1.0;
        double max_lots = 0.10;
        double max_daily_loss_money = 25.0;
        int max_consecutive_sl = 2;
    };

    struct UtcClockFields {
        std::int64_t day_id = 0;
        int day_of_week = 0;  // 0=Domenica .. 6=Sabato
        int hour = 0;
        int minute = 0;
    };

    static bool parse_params(const nlohmann::json& j, ConfigParams& out, std::string& err_out);
    [[nodiscard]] static UtcClockFields decompose_utc(core::TimestampMs time_msc) noexcept;
    [[nodiscard]] bool is_in_session(const UtcClockFields& dt) const noexcept;
    [[nodiscard]] bool is_trading_allowed(const UtcClockFields& dt) const noexcept;
    void update_daily_roll(std::int64_t day_id) noexcept;
    void rebuild_indicators();
    void feed_indicator_bar(const market::Bar& bar);
    void manage_open_positions(StrategyContext& ctx, const protocol::TickMsg& tick, const UtcClockFields& dt);

    core::StrategyId id_ = 2u;
    ConfigParams cfg_{};
    std::unique_ptr<market::BollingerBandsIndicator> bb_;
    std::unique_ptr<market::RsiIndicator> rsi_;
    std::unique_ptr<market::AtrIndicator> atr_;

    std::optional<double> prev_close_;
    std::optional<market::BollingerValue> prev_bb_;
    std::optional<double> prev_rsi_;
    std::optional<double> cur_atr_;

    std::int64_t last_day_id_ = -1;
    double daily_loss_ = 0.0;
    int consecutive_sl_ = 0;
    std::map<std::int64_t, double> last_sent_sl_by_pos_;
};

}  // namespace cpp_terminal::strategy
