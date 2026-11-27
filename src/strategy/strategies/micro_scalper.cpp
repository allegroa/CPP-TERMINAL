#include "strategy/strategies/micro_scalper.hpp"

#include "risk/position_sizer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace cpp_terminal::strategy {

namespace {

[[nodiscard]] double round_to_digits(double px, std::int32_t digits) noexcept {
    const int d = std::clamp(static_cast<int>(digits), 0, 8);
    const double scale = std::pow(10.0, static_cast<double>(d));
    return std::round(px * scale) / scale;
}

}  // namespace

MicroScalperStrategy::MicroScalperStrategy(core::StrategyId id)
    : id_(id) {
    rebuild_indicators();
}

nlohmann::json MicroScalperStrategy::default_params() const {
    return nlohmann::json{
        {"ema_trend_period", 200},
        {"ema_fast_period", 21},
        {"min_ema_slope_pts", 3.0},
        {"slope_lookback_bars", 5},
        {"bb_period", 20},
        {"bb_dev", 2.0},
        {"stoch_k", 5},
        {"stoch_d", 3},
        {"stoch_slowing", 3},
        {"stoch_buy_level", 20.0},
        {"stoch_sell_level", 80.0},
        {"atr_period", 14},
        {"max_atr_pts", 80.0},
        {"max_spread_pts", 10.0},
        {"sl_pts", 80.0},
        {"tp_pts", 50.0},
        {"be_trigger_pts", 30.0},
        {"be_buffer_pts", 8.0},
        {"max_bars_open", 30},
        {"start_hour", 8},
        {"end_hour", 20},
        {"friday_entry_cutoff_hour", 16},
        {"close_friday_eod", true},
        {"fixed_lot", 0.01},
        {"risk_pct", 1.0},
        {"max_lots", 0.10},
        {"max_daily_loss_money", 25.0},
        {"max_consecutive_sl", 2}};
}

bool MicroScalperStrategy::parse_params(
    const nlohmann::json& j,
    ConfigParams& out,
    std::string& err_out) {
    if (!j.is_object()) {
        err_out = "I parametri MicroScalper devono essere un oggetto JSON";
        return false;
    }
    try {
        out.ema_trend_period = j.value("ema_trend_period", 200);
        out.ema_fast_period = j.value("ema_fast_period", 21);
        out.min_ema_slope_pts = j.value("min_ema_slope_pts", 3.0);
        out.slope_lookback_bars = j.value("slope_lookback_bars", 5);
        out.bb_period = j.value("bb_period", 20);
        out.bb_dev = j.value("bb_dev", 2.0);
        out.stoch_k = j.value("stoch_k", 5);
        out.stoch_d = j.value("stoch_d", 3);
        out.stoch_slowing = j.value("stoch_slowing", 3);
        out.stoch_buy_level = j.value("stoch_buy_level", 20.0);
        out.stoch_sell_level = j.value("stoch_sell_level", 80.0);
        out.atr_period = j.value("atr_period", 14);
        out.max_atr_pts = j.value("max_atr_pts", 80.0);
        out.max_spread_pts = j.value("max_spread_pts", 10.0);
        out.sl_pts = j.value("sl_pts", 80.0);
        out.tp_pts = j.value("tp_pts", 50.0);
        out.be_trigger_pts = j.value("be_trigger_pts", 30.0);
        out.be_buffer_pts = j.value("be_buffer_pts", 8.0);
        out.max_bars_open = j.value("max_bars_open", 30);
        out.start_hour = j.value("start_hour", 8);
        out.morning_end_hour = j.value("morning_end_hour", -1);
        out.afternoon_start_hour = j.value("afternoon_start_hour", -1);
        out.end_hour = j.value("end_hour", 20);
        out.friday_entry_cutoff_hour = j.value("friday_entry_cutoff_hour", 16);
        out.close_friday_eod = j.value("close_friday_eod", true);
        out.fixed_lot = j.value("fixed_lot", 0.01);
        out.risk_pct = j.value("risk_pct", 1.0);
        out.max_lots = j.value("max_lots", 0.10);
        out.max_daily_loss_money = j.value("max_daily_loss_money", 25.0);
        out.max_consecutive_sl = j.value("max_consecutive_sl", 2);
    } catch (const std::exception& ex) {
        err_out = std::string("Tipo parametro JSON MicroScalper non valido: ") + ex.what();
        return false;
    }

    if (out.ema_trend_period < 20 || out.ema_trend_period > 400) {
        err_out = "ema_trend_period fuori intervallo [20..400]";
        return false;
    }
    if (out.ema_fast_period < 5 || out.ema_fast_period > 100 || out.ema_fast_period >= out.ema_trend_period) {
        err_out = "ema_fast_period non valido (richiesto [5..100] e < ema_trend_period)";
        return false;
    }
    if (!std::isfinite(out.min_ema_slope_pts) || out.min_ema_slope_pts < 0.0 || out.min_ema_slope_pts > 500.0) {
        err_out = "min_ema_slope_pts fuori intervallo [0..500]";
        return false;
    }
    if (out.slope_lookback_bars < 2 || out.slope_lookback_bars > 20) {
        err_out = "slope_lookback_bars fuori intervallo [2..20]";
        return false;
    }
    if (out.bb_period < 5 || out.bb_period > 100) {
        err_out = "bb_period fuori intervallo [5..100]";
        return false;
    }
    if (!std::isfinite(out.bb_dev) || out.bb_dev < 0.5 || out.bb_dev > 5.0) {
        err_out = "bb_dev fuori intervallo [0.5..5.0]";
        return false;
    }
    if (out.stoch_k < 2 || out.stoch_k > 50 || out.stoch_d < 1 || out.stoch_d > 20 || out.stoch_slowing < 1 || out.stoch_slowing > 20) {
        err_out = "parametri stochastic fuori intervallo";
        return false;
    }
    if (!std::isfinite(out.stoch_buy_level) || out.stoch_buy_level < 5.0 || out.stoch_buy_level > 45.0) {
        err_out = "stoch_buy_level fuori intervallo [5..45]";
        return false;
    }
    if (!std::isfinite(out.stoch_sell_level) || out.stoch_sell_level < 55.0 || out.stoch_sell_level > 95.0) {
        err_out = "stoch_sell_level fuori intervallo [55..95]";
        return false;
    }
    if (out.atr_period < 2 || out.atr_period > 100) {
        err_out = "atr_period fuori intervallo [2..100]";
        return false;
    }
    if (!std::isfinite(out.max_atr_pts) || out.max_atr_pts < 0.0 || out.max_atr_pts > 5000.0) {
        err_out = "max_atr_pts fuori intervallo [0..5000]";
        return false;
    }
    if (!std::isfinite(out.max_spread_pts) || out.max_spread_pts < 1.0 || out.max_spread_pts > 500.0) {
        err_out = "max_spread_pts fuori intervallo [1..500]";
        return false;
    }
    if (!std::isfinite(out.sl_pts) || out.sl_pts < 5.0 || out.sl_pts > 5000.0) {
        err_out = "sl_pts fuori intervallo [5..5000]";
        return false;
    }
    if (!std::isfinite(out.tp_pts) || out.tp_pts < 5.0 || out.tp_pts > 10000.0) {
        err_out = "tp_pts fuori intervallo [5..10000]";
        return false;
    }
    if (!std::isfinite(out.be_trigger_pts) || out.be_trigger_pts < 0.0 || out.be_trigger_pts > 5000.0) {
        err_out = "be_trigger_pts fuori intervallo [0..5000]";
        return false;
    }
    if (!std::isfinite(out.be_buffer_pts) || out.be_buffer_pts < 0.0 || out.be_buffer_pts > 500.0) {
        err_out = "be_buffer_pts fuori intervallo [0..500]";
        return false;
    }
    if (out.max_bars_open < 0 || out.max_bars_open > 500) {
        err_out = "max_bars_open fuori intervallo [0..500]";
        return false;
    }
    if (out.start_hour < 0 || out.start_hour > 23 || out.end_hour < 0 || out.end_hour > 24 ||
        out.friday_entry_cutoff_hour < 0 || out.friday_entry_cutoff_hour > 23) {
        err_out = "ore sessione non valide";
        return false;
    }
    if (out.morning_end_hour < -1 || out.morning_end_hour > 24 ||
        out.afternoon_start_hour < -1 || out.afternoon_start_hour > 24) {
        err_out = "ore doppia sessione fuori intervallo [-1..24]";
        return false;
    }
    if (!std::isfinite(out.fixed_lot) || out.fixed_lot < 0.0 || out.fixed_lot > 10.0) {
        err_out = "fixed_lot fuori intervallo [0.0..10.0]";
        return false;
    }
    if (!std::isfinite(out.risk_pct) || out.risk_pct < 0.05 || out.risk_pct > 2.0) {
        err_out = "risk_pct fuori intervallo [0.05..2.0]";
        return false;
    }
    if (!std::isfinite(out.max_lots) || out.max_lots < 0.01 || out.max_lots > 100.0) {
        err_out = "max_lots fuori intervallo [0.01..100.0]";
        return false;
    }
    if (!std::isfinite(out.max_daily_loss_money) || out.max_daily_loss_money < 0.0 || out.max_daily_loss_money > 10000.0) {
        err_out = "max_daily_loss_money fuori intervallo [0..10000]";
        return false;
    }
    if (out.max_consecutive_sl < 0 || out.max_consecutive_sl > 20) {
        err_out = "max_consecutive_sl fuori intervallo [0..20]";
        return false;
    }
    return true;
}

bool MicroScalperStrategy::validate_params(const nlohmann::json& params, std::string& err_out) const {
    ConfigParams tmp;
    return parse_params(params, tmp, err_out);
}

MicroScalperStrategy::UtcClockFields MicroScalperStrategy::decompose_utc(
    core::TimestampMs time_msc) noexcept {
    const std::int64_t total_sec = (time_msc >= 0) ? (time_msc / 1000LL) : ((time_msc - 999LL) / 1000LL);
    std::int64_t day_id = total_sec / 86400LL;
    std::int64_t sec_of_day = total_sec % 86400LL;
    if (sec_of_day < 0) {
        sec_of_day += 86400LL;
        --day_id;
    }
    int dow = static_cast<int>((day_id + 4LL) % 7LL);
    if (dow < 0) {
        dow += 7;
    }
    const int hour = static_cast<int>(sec_of_day / 3600LL);
    const int minute = static_cast<int>((sec_of_day % 3600LL) / 60LL);
    return UtcClockFields{day_id, dow, hour, minute};
}

bool MicroScalperStrategy::is_entry_time_allowed(const UtcClockFields& dt) const noexcept {
    if (dt.day_of_week == 0 || dt.day_of_week == 6) {
        return false;
    }
    if (dt.day_of_week == 5 && dt.hour >= cfg_.friday_entry_cutoff_hour) {
        return false;
    }
    if (cfg_.morning_end_hour >= 0 && cfg_.afternoon_start_hour >= 0) {
        const bool in_morning = (dt.hour >= cfg_.start_hour && dt.hour < cfg_.morning_end_hour);
        const bool in_afternoon = (dt.hour >= cfg_.afternoon_start_hour && dt.hour < cfg_.end_hour);
        return in_morning || in_afternoon;
    }
    if (cfg_.start_hour == cfg_.end_hour) {
        return true;
    }
    if (cfg_.start_hour < cfg_.end_hour) {
        return (dt.hour >= cfg_.start_hour && dt.hour < cfg_.end_hour);
    }
    return (dt.hour >= cfg_.start_hour || dt.hour < cfg_.end_hour);
}

bool MicroScalperStrategy::is_friday_eod_close(const UtcClockFields& dt) noexcept {
    return (dt.day_of_week == 5) && (dt.hour > 20 || (dt.hour == 20 && dt.minute >= 30));
}

void MicroScalperStrategy::update_daily_roll(std::int64_t day_id) noexcept {
    if (last_day_id_ == -1) {
        last_day_id_ = day_id;
        return;
    }
    if (day_id != last_day_id_) {
        last_day_id_ = day_id;
        daily_loss_ = 0.0;
        consecutive_sl_ = 0;
    }
}

void MicroScalperStrategy::rebuild_indicators() {
    ema_trend_ = std::make_unique<market::EmaIndicator>(static_cast<std::size_t>(cfg_.ema_trend_period));
    ema_fast_ = std::make_unique<market::EmaIndicator>(static_cast<std::size_t>(cfg_.ema_fast_period));
    bb_ = std::make_unique<market::BollingerBandsIndicator>(
        static_cast<std::size_t>(cfg_.bb_period),
        cfg_.bb_dev);
    stoch_ = std::make_unique<market::StochasticIndicator>(
        static_cast<std::size_t>(cfg_.stoch_k),
        static_cast<std::size_t>(cfg_.stoch_d),
        static_cast<std::size_t>(cfg_.stoch_slowing));
    atr_ = std::make_unique<market::AtrIndicator>(static_cast<std::size_t>(cfg_.atr_period));
    ema_trend_hist_.clear();
    prev_bar_.reset();
    prev_stoch_k_.reset();
    cur_atr_.reset();
}

void MicroScalperStrategy::feed_indicator_bar(const market::Bar& bar) {
    const auto trend_opt = ema_trend_->update(bar.close);
    (void)ema_fast_->update(bar.close);
    (void)bb_->update(bar.close);
    const auto stoch_opt = stoch_->update(bar.high, bar.low, bar.close);
    const auto atr_opt = atr_->update(bar.high, bar.low, bar.close);

    if (trend_opt.has_value()) {
        ema_trend_hist_.push_back(*trend_opt);
        while (ema_trend_hist_.size() > static_cast<std::size_t>(cfg_.slope_lookback_bars)) {
            ema_trend_hist_.pop_front();
        }
    }
    if (stoch_opt.has_value()) {
        prev_stoch_k_ = stoch_opt->k;
    }
    if (atr_opt.has_value()) {
        cur_atr_ = atr_opt;
    }
    prev_bar_ = bar;
}

void MicroScalperStrategy::on_init(StrategyContext& /*ctx*/, const nlohmann::json& params) {
    std::string err;
    ConfigParams parsed;
    if (parse_params(params, parsed, err)) {
        cfg_ = parsed;
    }
    rebuild_indicators();
    last_day_id_ = -1;
    daily_loss_ = 0.0;
    consecutive_sl_ = 0;
    last_expected_sl_money_ = 0.0;
    last_sent_sl_by_pos_.clear();
}

void MicroScalperStrategy::on_warmup_bar(market::Timeframe /*tf*/, const market::Bar& hist_bar) {
    if (!hist_bar.is_closed) {
        return;
    }
    feed_indicator_bar(hist_bar);
}

void MicroScalperStrategy::manage_open_positions_tick(
    StrategyContext& ctx,
    const protocol::TickMsg& tick,
    const UtcClockFields& dt) {
    const auto open_pos = ctx.own_open_positions(ctx.symbol);
    if (open_pos.empty()) {
        last_sent_sl_by_pos_.clear();
        return;
    }

    if (cfg_.close_friday_eod && is_friday_eod_close(dt)) {
        (void)ctx.close_strategy_positions(ctx.symbol);
        return;
    }

    if (cfg_.be_trigger_pts <= 0.0) {
        return;
    }

    const auto spec_opt = ctx.broker.symbol_spec(ctx.account, ctx.symbol);
    if (!spec_opt.has_value()) {
        return;
    }
    const auto& spec = *spec_opt;
    const double point = (spec.point > 0.0) ? spec.point : 0.00001;
    const double min_stop_pts = static_cast<double>(std::max(1, spec.stops_level + 2));
    const double be_trig = cfg_.be_trigger_pts * point;
    const double be_buf = std::max(cfg_.be_buffer_pts, min_stop_pts) * point;

    for (const auto& pos : open_pos) {
        const std::int64_t pid = (pos.position_id > 0) ? pos.position_id : pos.ticket;
        const bool is_buy = (pos.side == "BUY");
        const double cp = is_buy ? tick.bid : tick.ask;
        if (cp <= 0.0 || pos.price_open <= 0.0) {
            continue;
        }

        double target_sl = 0.0;
        bool should_move = false;
        if (is_buy && (cp - pos.price_open) >= be_trig) {
            target_sl = round_to_digits(pos.price_open + be_buf, spec.digits);
            if (target_sl < (cp - min_stop_pts * point) &&
                (pos.sl <= 0.0 || pos.sl < target_sl - 0.5 * point)) {
                should_move = true;
            }
        } else if (!is_buy && (pos.price_open - cp) >= be_trig) {
            target_sl = round_to_digits(pos.price_open - be_buf, spec.digits);
            if (target_sl > (cp + min_stop_pts * point) &&
                (pos.sl <= 0.0 || pos.sl > target_sl + 0.5 * point)) {
                should_move = true;
            }
        }

        if (should_move && target_sl > 0.0) {
            const auto prev_it = last_sent_sl_by_pos_.find(pid);
            if (prev_it != last_sent_sl_by_pos_.end() &&
                std::abs(target_sl - prev_it->second) < (0.5 * point)) {
                continue;
            }
            if (ctx.modify_position(pos, target_sl, pos.tp)) {
                last_sent_sl_by_pos_[pid] = target_sl;
            }
        }
    }
}

void MicroScalperStrategy::on_tick(StrategyContext& ctx, const protocol::TickMsg& tick) {
    if (tick.time_msc <= 0) {
        return;
    }
    const auto dt = decompose_utc(tick.time_msc);
    update_daily_roll(dt.day_id);
    manage_open_positions_tick(ctx, tick, dt);
}

void MicroScalperStrategy::on_bar(
    StrategyContext& ctx,
    market::Timeframe tf,
    const market::Bar& closed_bar) {
    if (tf != ctx.timeframe || !closed_bar.is_closed) {
        return;
    }

    const auto prev_bar = prev_bar_;
    const auto prev_stoch_k = prev_stoch_k_;

    const auto trend_opt = ema_trend_->update(closed_bar.close);
    const auto fast_opt = ema_fast_->update(closed_bar.close);
    const auto bb_opt = bb_->update(closed_bar.close);
    const auto stoch_opt = stoch_->update(closed_bar.high, closed_bar.low, closed_bar.close);
    const auto atr_opt = atr_->update(closed_bar.high, closed_bar.low, closed_bar.close);

    if (trend_opt.has_value()) {
        ema_trend_hist_.push_back(*trend_opt);
        while (ema_trend_hist_.size() > static_cast<std::size_t>(cfg_.slope_lookback_bars)) {
            ema_trend_hist_.pop_front();
        }
    }
    if (stoch_opt.has_value()) {
        prev_stoch_k_ = stoch_opt->k;
    }
    if (atr_opt.has_value()) {
        cur_atr_ = atr_opt;
    }
    prev_bar_ = closed_bar;

    const core::TimestampMs eval_msc = closed_bar.open_time_msc + market::timeframe_duration_ms(tf);
    const auto dt = decompose_utc(eval_msc);
    update_daily_roll(dt.day_id);

    // Time-Stop deterministico su posizioni aperte
    const auto open_pos = ctx.own_open_positions(ctx.symbol);
    if (!open_pos.empty()) {
        if (cfg_.close_friday_eod && is_friday_eod_close(dt)) {
            (void)ctx.close_strategy_positions(ctx.symbol);
            return;
        }
        if (cfg_.max_bars_open > 0) {
            const std::int64_t tf_ms = std::max<std::int64_t>(1000LL, market::timeframe_duration_ms(tf));
            for (const auto& pos : open_pos) {
                if (pos.time_msc > 0 && closed_bar.open_time_msc >= pos.time_msc) {
                    const std::int64_t bars_open = (closed_bar.open_time_msc - pos.time_msc) / tf_ms;
                    if (bars_open >= static_cast<std::int64_t>(cfg_.max_bars_open)) {
                        (void)ctx.close_strategy_positions(ctx.symbol);
                        break;
                    }
                }
            }
        }
        return;
    }

    if (!trend_opt.has_value() || !fast_opt.has_value() || !bb_opt.has_value() ||
        !stoch_opt.has_value() || !prev_bar.has_value() || !prev_stoch_k.has_value() ||
        ema_trend_hist_.size() < static_cast<std::size_t>(cfg_.slope_lookback_bars)) {
        return;
    }

    if (cfg_.max_daily_loss_money > 0.0 && daily_loss_ >= cfg_.max_daily_loss_money) {
        return;
    }
    if (cfg_.max_consecutive_sl > 0 && consecutive_sl_ >= cfg_.max_consecutive_sl) {
        return;
    }
    if (!is_entry_time_allowed(dt)) {
        return;
    }

    const auto spec_opt = ctx.broker.symbol_spec(ctx.account, ctx.symbol);
    if (!spec_opt.has_value()) {
        return;
    }
    const auto& spec = *spec_opt;
    const double point = (spec.point > 0.0) ? spec.point : 0.00001;

    const auto tk_opt = ctx.broker.latest_tick(ctx.account, ctx.symbol);
    double spread_pts = closed_bar.spread_pts;
    if (tk_opt.has_value() && tk_opt->bid > 0.0 && tk_opt->ask >= tk_opt->bid) {
        spread_pts = spec.spread_points(tk_opt->bid, tk_opt->ask);
    }
    if (spread_pts > cfg_.max_spread_pts) {
        return;
    }

    if (cfg_.max_atr_pts > 0.0 && cur_atr_.has_value()) {
        if ((*cur_atr_ / point) > cfg_.max_atr_pts) {
            return;
        }
    }

    const double ema_trend = *trend_opt;
    const double ema_fast = *fast_opt;
    const double slope_pts = (ema_trend_hist_.back() - ema_trend_hist_.front()) / point;
    const double min_low_2 = std::min(closed_bar.low, prev_bar->low);
    const double max_high_2 = std::max(closed_bar.high, prev_bar->high);

    const bool buy_trend =
        (closed_bar.close > ema_trend) &&
        (ema_fast > ema_trend) &&
        (slope_pts >= cfg_.min_ema_slope_pts);
    const bool buy_pullback =
        (min_low_2 <= bb_opt->lower) || (min_low_2 <= ema_fast);
    const bool buy_stoch =
        (*prev_stoch_k <= cfg_.stoch_buy_level) && (stoch_opt->k > *prev_stoch_k);
    const bool buy_candle = (closed_bar.close > closed_bar.open);

    const bool sell_trend =
        (closed_bar.close < ema_trend) &&
        (ema_fast < ema_trend) &&
        (slope_pts <= -cfg_.min_ema_slope_pts);
    const bool sell_pullback =
        (max_high_2 >= bb_opt->upper) || (max_high_2 >= ema_fast);
    const bool sell_stoch =
        (*prev_stoch_k >= cfg_.stoch_sell_level) && (stoch_opt->k < *prev_stoch_k);
    const bool sell_candle = (closed_bar.close < closed_bar.open);

    const bool buy_sig = buy_trend && buy_pullback && buy_stoch && buy_candle;
    const bool sell_sig = sell_trend && sell_pullback && sell_stoch && sell_candle;
    if (!buy_sig && !sell_sig) {
        return;
    }

    const std::string side = buy_sig ? "BUY" : "SELL";
    double entry_px = closed_bar.close;
    if (tk_opt.has_value()) {
        entry_px = buy_sig ? tk_opt->ask : tk_opt->bid;
    }
    if (entry_px <= 0.0) {
        return;
    }

    const double min_stop_dist = static_cast<double>(std::max(1, spec.stops_level + 2)) * point;
    const double sl_dist = std::max(cfg_.sl_pts * point, min_stop_dist);
    const double tp_dist = std::max(cfg_.tp_pts * point, min_stop_dist);
    const double sl_px = round_to_digits(buy_sig ? (entry_px - sl_dist) : (entry_px + sl_dist), spec.digits);
    const double tp_px = round_to_digits(buy_sig ? (entry_px + tp_dist) : (entry_px - tp_dist), spec.digits);

    double vol = 0.0;
    if (cfg_.fixed_lot > 0.0) {
        vol = spec.normalize_volume(std::min(cfg_.fixed_lot, cfg_.max_lots));
    } else {
        double equity = 1200.0;
        std::int32_t leverage = 30;
        if (const auto snap = ctx.broker.account_snapshot(ctx.account); snap.has_value()) {
            if (snap->equity > 0.0) {
                equity = snap->equity;
            }
            if (snap->leverage > 0) {
                leverage = snap->leverage;
            }
        }
        const auto est = risk::calculate_position_size(spec, equity, leverage, cfg_.risk_pct, entry_px, sl_px);
        vol = est.valid ? est.normalized_volume : spec.volume_min;
        vol = spec.normalize_volume(std::min(vol, cfg_.max_lots));
    }
    if (vol <= 0.0) {
        return;
    }

    const double tick_sz = (spec.tick_size > 0.0) ? spec.tick_size : point;
    const double tick_val = (spec.tick_value > 0.0) ? spec.tick_value : 1.0;
    const double point_val = tick_val * (point / tick_sz);
    last_expected_sl_money_ = cfg_.sl_pts * point_val * vol;

    (void)ctx.submit_market_order(ctx.symbol, side, vol, sl_px, tp_px);
}

void MicroScalperStrategy::on_order_update(
    StrategyContext& /*ctx*/,
    const StrategyOrderUpdate& upd) {
    if (!upd.has_realized_pnl) {
        return;
    }
    if (upd.realized_net_pnl < 0.0) {
        daily_loss_ += (-upd.realized_net_pnl);
        const bool true_sl =
            (last_expected_sl_money_ > 1e-6)
                ? ((-upd.realized_net_pnl) >= 0.50 * last_expected_sl_money_)
                : true;
        if (true_sl) {
            ++consecutive_sl_;
        }
    } else {
        consecutive_sl_ = 0;
    }
    if (upd.position_id > 0) {
        last_sent_sl_by_pos_.erase(upd.position_id);
    }
}

void MicroScalperStrategy::on_timer(StrategyContext& ctx, core::TimestampMs server_time_msc) {
    if (server_time_msc <= 0) {
        return;
    }
    const auto dt = decompose_utc(server_time_msc);
    update_daily_roll(dt.day_id);
    if (cfg_.close_friday_eod && is_friday_eod_close(dt) && !ctx.own_open_positions(ctx.symbol).empty()) {
        (void)ctx.close_strategy_positions(ctx.symbol);
    }
}

bool MicroScalperStrategy::on_config_reload(
    StrategyContext& /*ctx*/,
    const nlohmann::json& new_params,
    std::string& err_out) {
    ConfigParams parsed;
    if (!parse_params(new_params, parsed, err_out)) {
        return false;
    }
    const bool ind_changed =
        (parsed.ema_trend_period != cfg_.ema_trend_period) ||
        (parsed.ema_fast_period != cfg_.ema_fast_period) ||
        (parsed.slope_lookback_bars != cfg_.slope_lookback_bars) ||
        (parsed.bb_period != cfg_.bb_period) ||
        (std::abs(parsed.bb_dev - cfg_.bb_dev) > 1e-9) ||
        (parsed.stoch_k != cfg_.stoch_k) ||
        (parsed.stoch_d != cfg_.stoch_d) ||
        (parsed.stoch_slowing != cfg_.stoch_slowing) ||
        (parsed.atr_period != cfg_.atr_period);
    cfg_ = parsed;
    if (ind_changed) {
        rebuild_indicators();
    }
    return true;
}

}  // namespace cpp_terminal::strategy
