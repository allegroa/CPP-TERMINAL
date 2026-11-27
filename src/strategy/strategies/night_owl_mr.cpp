#include "strategy/strategies/night_owl_mr.hpp"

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

NightOwlMrStrategy::NightOwlMrStrategy(core::StrategyId id)
    : id_(id) {
    rebuild_indicators();
}

nlohmann::json NightOwlMrStrategy::default_params() const {
    return nlohmann::json{
        {"bb_period", 30},
        {"bb_dev", 2.50},
        {"rsi_period", 18},
        {"rsi_extreme", 22},
        {"atr_period", 14},
        {"max_atr_pts", 80.0},
        {"sl_pts", 110.0},
        {"tp_pts", 50.0},
        {"be_trigger_pts", 0.0},
        {"be_buffer_pts", 10.0},
        {"trailing_stop_pts", 0.0},
        {"start_hour", 3},
        {"end_hour", 8},
        {"close_at_session_end", false},
        {"london_protection_hour", 8},
        {"friday_rollover_filter", true},
        {"max_spread_pts", 20.0},
        {"fixed_lot", 0.01},
        {"risk_pct", 1.0},
        {"max_lots", 0.10},
        {"max_daily_loss_money", 25.0},
        {"max_consecutive_sl", 2}};
}

bool NightOwlMrStrategy::parse_params(
    const nlohmann::json& j,
    ConfigParams& out,
    std::string& err_out) {
    if (!j.is_object()) {
        err_out = "I parametri NightOwl MR devono essere un oggetto JSON";
        return false;
    }
    try {
        out.bb_period = j.value("bb_period", 30);
        out.bb_dev = j.value("bb_dev", 2.50);
        out.rsi_period = j.value("rsi_period", 18);
        out.rsi_extreme = j.value("rsi_extreme", 22);
        out.atr_period = j.value("atr_period", 14);
        out.max_atr_pts = j.value("max_atr_pts", 80.0);
        out.sl_pts = j.value("sl_pts", 110.0);
        out.tp_pts = j.value("tp_pts", 50.0);
        out.be_trigger_pts = j.value("be_trigger_pts", 0.0);
        out.be_buffer_pts = j.value("be_buffer_pts", 10.0);
        out.trailing_stop_pts = j.value("trailing_stop_pts", 0.0);
        out.start_hour = j.value("start_hour", 3);
        out.end_hour = j.value("end_hour", 8);
        out.close_at_session_end = j.value("close_at_session_end", false);
        out.london_protection_hour = j.value("london_protection_hour", 8);
        out.friday_rollover_filter = j.value("friday_rollover_filter", true);
        out.max_spread_pts = j.value("max_spread_pts", 20.0);
        out.fixed_lot = j.value("fixed_lot", 0.01);
        out.risk_pct = j.value("risk_pct", 1.0);
        out.max_lots = j.value("max_lots", 0.10);
        out.max_daily_loss_money = j.value("max_daily_loss_money", 25.0);
        out.max_consecutive_sl = j.value("max_consecutive_sl", 2);
    } catch (const std::exception& ex) {
        err_out = std::string("Tipo parametro JSON NightOwl MR non valido: ") + ex.what();
        return false;
    }

    if (out.bb_period < 5 || out.bb_period > 200) {
        err_out = "bb_period fuori intervallo [5..200]";
        return false;
    }
    if (!std::isfinite(out.bb_dev) || out.bb_dev < 0.5 || out.bb_dev > 5.0) {
        err_out = "bb_dev fuori intervallo [0.5..5.0]";
        return false;
    }
    if (out.rsi_period < 2 || out.rsi_period > 100) {
        err_out = "rsi_period fuori intervallo [2..100]";
        return false;
    }
    if (out.rsi_extreme < 5 || out.rsi_extreme > 49) {
        err_out = "rsi_extreme fuori intervallo [5..49]";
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
    if (!std::isfinite(out.sl_pts) || out.sl_pts < 5.0 || out.sl_pts > 5000.0) {
        err_out = "sl_pts fuori intervallo [5..5000]";
        return false;
    }
    if (!std::isfinite(out.tp_pts) || out.tp_pts < 0.0 || out.tp_pts > 10000.0) {
        err_out = "tp_pts fuori intervallo [0..10000]";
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
    if (!std::isfinite(out.trailing_stop_pts) || out.trailing_stop_pts < 0.0 || out.trailing_stop_pts > 5000.0) {
        err_out = "trailing_stop_pts fuori intervallo [0..5000]";
        return false;
    }
    if (out.start_hour < 0 || out.start_hour > 23 || out.end_hour < 0 || out.end_hour > 24) {
        err_out = "start_hour [0..23] o end_hour [0..24] non valido";
        return false;
    }
    if (out.london_protection_hour < 0 || out.london_protection_hour > 23) {
        err_out = "london_protection_hour fuori intervallo [0..23]";
        return false;
    }
    if (!std::isfinite(out.max_spread_pts) || out.max_spread_pts < 1.0 || out.max_spread_pts > 500.0) {
        err_out = "max_spread_pts fuori intervallo [1..500]";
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

bool NightOwlMrStrategy::validate_params(const nlohmann::json& params, std::string& err_out) const {
    ConfigParams tmp;
    return parse_params(params, tmp, err_out);
}

NightOwlMrStrategy::UtcClockFields NightOwlMrStrategy::decompose_utc(
    core::TimestampMs time_msc) noexcept {
    const std::int64_t total_sec = (time_msc >= 0) ? (time_msc / 1000LL) : ((time_msc - 999LL) / 1000LL);
    std::int64_t day_id = total_sec / 86400LL;
    std::int64_t sec_of_day = total_sec % 86400LL;
    if (sec_of_day < 0) {
        sec_of_day += 86400LL;
        --day_id;
    }
    // 1970-01-01 era Giovedi (4)
    int dow = static_cast<int>((day_id + 4LL) % 7LL);
    if (dow < 0) {
        dow += 7;
    }
    const int hour = static_cast<int>(sec_of_day / 3600LL);
    const int minute = static_cast<int>((sec_of_day % 3600LL) / 60LL);
    return UtcClockFields{day_id, dow, hour, minute};
}

bool NightOwlMrStrategy::is_in_session(const UtcClockFields& dt) const noexcept {
    if (cfg_.end_hour >= 24 && cfg_.start_hour <= 0) {
        return true;
    }
    if (cfg_.start_hour == cfg_.end_hour) {
        return true;
    }
    if (cfg_.start_hour < cfg_.end_hour) {
        return (dt.hour >= cfg_.start_hour && dt.hour < cfg_.end_hour);
    }
    return (dt.hour >= cfg_.start_hour || dt.hour < cfg_.end_hour);
}

bool NightOwlMrStrategy::is_trading_allowed(const UtcClockFields& dt) const noexcept {
    if (cfg_.max_daily_loss_money > 0.0 && daily_loss_ >= cfg_.max_daily_loss_money) {
        return false;
    }
    if (cfg_.max_consecutive_sl > 0 && consecutive_sl_ >= cfg_.max_consecutive_sl) {
        return false;
    }
    if (cfg_.friday_rollover_filter) {
        if (dt.day_of_week == 0 || dt.day_of_week == 6) {
            return false;
        }
        if (dt.day_of_week == 5 && dt.hour >= 20) {
            return false;
        }
        if ((dt.hour == 23 && dt.minute >= 50) || (dt.hour == 0 && dt.minute < 15)) {
            return false;
        }
    }
    return is_in_session(dt);
}

void NightOwlMrStrategy::update_daily_roll(std::int64_t day_id) noexcept {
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

void NightOwlMrStrategy::rebuild_indicators() {
    bb_ = std::make_unique<market::BollingerBandsIndicator>(
        static_cast<std::size_t>(cfg_.bb_period),
        cfg_.bb_dev);
    rsi_ = std::make_unique<market::RsiIndicator>(static_cast<std::size_t>(cfg_.rsi_period));
    atr_ = std::make_unique<market::AtrIndicator>(static_cast<std::size_t>(cfg_.atr_period));
    prev_close_.reset();
    prev_bb_.reset();
    prev_rsi_.reset();
    cur_atr_.reset();
}

void NightOwlMrStrategy::feed_indicator_bar(const market::Bar& bar) {
    const auto bb_opt = bb_->update(bar.close);
    const auto rsi_opt = rsi_->update(bar.close);
    const auto atr_opt = atr_->update(bar.high, bar.low, bar.close);
    if (atr_opt.has_value()) {
        cur_atr_ = atr_opt;
    }
    prev_close_ = bar.close;
    if (bb_opt.has_value()) {
        prev_bb_ = bb_opt;
    }
    if (rsi_opt.has_value()) {
        prev_rsi_ = rsi_opt;
    }
}

void NightOwlMrStrategy::on_init(StrategyContext& /*ctx*/, const nlohmann::json& params) {
    std::string err;
    ConfigParams parsed;
    if (parse_params(params, parsed, err)) {
        cfg_ = parsed;
    }
    rebuild_indicators();
    last_day_id_ = -1;
    daily_loss_ = 0.0;
    consecutive_sl_ = 0;
    last_sent_sl_by_pos_.clear();
}

void NightOwlMrStrategy::on_warmup_bar(market::Timeframe /*tf*/, const market::Bar& hist_bar) {
    if (!hist_bar.is_closed) {
        return;
    }
    feed_indicator_bar(hist_bar);
}

void NightOwlMrStrategy::manage_open_positions(
    StrategyContext& ctx,
    const protocol::TickMsg& tick,
    const UtcClockFields& dt) {
    const auto open_pos = ctx.own_open_positions(ctx.symbol);
    if (open_pos.empty()) {
        last_sent_sl_by_pos_.clear();
        return;
    }

    if (cfg_.close_at_session_end && !is_in_session(dt)) {
        (void)ctx.close_strategy_positions(ctx.symbol);
        return;
    }

    const auto spec_opt = ctx.broker.symbol_spec(ctx.account, ctx.symbol);
    if (!spec_opt.has_value()) {
        return;
    }
    const auto& spec = *spec_opt;
    const double point = (spec.point > 0.0) ? spec.point : 0.00001;
    const std::int32_t digits = spec.digits;
    const double min_stop_pts = static_cast<double>(std::max(1, spec.stops_level + 2));

    for (const auto& pos : open_pos) {
        const std::int64_t pid = (pos.position_id > 0) ? pos.position_id : pos.ticket;
        const bool is_buy = (pos.side == "BUY");
        const double cp = is_buy ? tick.bid : tick.ask;
        if (cp <= 0.0 || pos.price_open <= 0.0) {
            continue;
        }

        double desired_sl = pos.sl;
        bool need_modify = false;

        auto consider_sl = [&](double candidate_sl) {
            const double rounded = round_to_digits(candidate_sl, digits);
            if (rounded <= 0.0) {
                return;
            }
            if (is_buy) {
                if (rounded >= cp - min_stop_pts * point) {
                    return;
                }
                if (desired_sl <= 0.0 || rounded > desired_sl + 0.5 * point) {
                    desired_sl = rounded;
                    need_modify = true;
                }
            } else {
                if (rounded <= cp + min_stop_pts * point) {
                    return;
                }
                if (desired_sl <= 0.0 || rounded < desired_sl - 0.5 * point) {
                    desired_sl = rounded;
                    need_modify = true;
                }
            }
        };

        // 1. Break-Even dinamico
        if (cfg_.be_trigger_pts > 0.0) {
            const double be_trig = cfg_.be_trigger_pts * point;
            const double be_buf = std::max(cfg_.be_buffer_pts, min_stop_pts) * point;
            if (is_buy && (cp - pos.price_open) >= be_trig) {
                consider_sl(pos.price_open + be_buf);
            } else if (!is_buy && (pos.price_open - cp) >= be_trig) {
                consider_sl(pos.price_open - be_buf);
            }
        }

        // 2. Trailing Stop con step minimo anti-flood 5 pt
        if (cfg_.trailing_stop_pts > 0.0) {
            const double trail_dist = std::max(cfg_.trailing_stop_pts, min_stop_pts) * point;
            const double min_step = 5.0 * point;
            if (is_buy && (cp - pos.price_open) > trail_dist) {
                const double cand = cp - trail_dist;
                if (desired_sl <= 0.0 || (cand - desired_sl) >= min_step) {
                    consider_sl(cand);
                }
            } else if (!is_buy && (pos.price_open - cp) > trail_dist) {
                const double cand = cp + trail_dist;
                if (desired_sl <= 0.0 || (desired_sl - cand) >= min_step) {
                    consider_sl(cand);
                }
            }
        }

        // 3. Protezione Londra (>= london_protection_hour e profitto >= 5 pt -> BE protetto +2 pt)
        if (cfg_.london_protection_hour > 0 && dt.hour >= cfg_.london_protection_hour) {
            const double prot_buf = std::max(2.0, min_stop_pts) * point;
            if (is_buy && (cp - pos.price_open) >= (5.0 * point)) {
                consider_sl(pos.price_open + prot_buf);
            } else if (!is_buy && (pos.price_open - cp) >= (5.0 * point)) {
                consider_sl(pos.price_open - prot_buf);
            }
        }

        if (need_modify) {
            const auto prev_it = last_sent_sl_by_pos_.find(pid);
            if (prev_it != last_sent_sl_by_pos_.end() &&
                std::abs(desired_sl - prev_it->second) < (0.5 * point)) {
                continue;
            }
            if (ctx.modify_position(pos, desired_sl, pos.tp)) {
                last_sent_sl_by_pos_[pid] = desired_sl;
            }
        }
    }
}

void NightOwlMrStrategy::on_tick(StrategyContext& ctx, const protocol::TickMsg& tick) {
    if (tick.time_msc <= 0) {
        return;
    }
    const auto dt = decompose_utc(tick.time_msc);
    update_daily_roll(dt.day_id);
    manage_open_positions(ctx, tick, dt);
}

void NightOwlMrStrategy::on_bar(
    StrategyContext& ctx,
    market::Timeframe tf,
    const market::Bar& closed_bar) {
    if (tf != ctx.timeframe || !closed_bar.is_closed) {
        return;
    }

    const auto prev_close = prev_close_;
    const auto prev_bb = prev_bb_;
    const auto prev_rsi = prev_rsi_;

    const auto cur_bb_opt = bb_->update(closed_bar.close);
    const auto cur_rsi_opt = rsi_->update(closed_bar.close);
    const auto cur_atr_opt = atr_->update(closed_bar.high, closed_bar.low, closed_bar.close);
    if (cur_atr_opt.has_value()) {
        cur_atr_ = cur_atr_opt;
    }

    prev_close_ = closed_bar.close;
    if (cur_bb_opt.has_value()) {
        prev_bb_ = cur_bb_opt;
    }
    if (cur_rsi_opt.has_value()) {
        prev_rsi_ = cur_rsi_opt;
    }

    if (!prev_close.has_value() || !prev_bb.has_value() || !prev_rsi.has_value() ||
        !cur_bb_opt.has_value() || !cur_rsi_opt.has_value()) {
        return;
    }

    const core::TimestampMs eval_msc = closed_bar.open_time_msc + market::timeframe_duration_ms(tf);
    const auto dt = decompose_utc(eval_msc);
    update_daily_roll(dt.day_id);

    if (!is_trading_allowed(dt)) {
        return;
    }
    if (!ctx.own_open_positions(ctx.symbol).empty()) {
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

    const double rsi_buy_lvl = static_cast<double>(cfg_.rsi_extreme);
    const double rsi_sell_lvl = 100.0 - rsi_buy_lvl;
    const bool buy_sig = (*prev_close < prev_bb->lower) &&
                         (closed_bar.close > cur_bb_opt->lower) &&
                         (*prev_rsi < rsi_buy_lvl);
    const bool sell_sig = (*prev_close > prev_bb->upper) &&
                          (closed_bar.close < cur_bb_opt->upper) &&
                          (*prev_rsi > rsi_sell_lvl);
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
    const double sl_px = round_to_digits(buy_sig ? (entry_px - sl_dist) : (entry_px + sl_dist), spec.digits);
    double tp_px = 0.0;
    if (cfg_.tp_pts > 0.0) {
        const double tp_dist = std::max(cfg_.tp_pts * point, min_stop_dist);
        tp_px = round_to_digits(buy_sig ? (entry_px + tp_dist) : (entry_px - tp_dist), spec.digits);
    }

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

    (void)ctx.submit_market_order(ctx.symbol, side, vol, sl_px, tp_px);
}

void NightOwlMrStrategy::on_order_update(
    StrategyContext& /*ctx*/,
    const StrategyOrderUpdate& upd) {
    if (!upd.has_realized_pnl) {
        return;
    }
    if (upd.realized_net_pnl < 0.0) {
        daily_loss_ += (-upd.realized_net_pnl);
        ++consecutive_sl_;
    } else {
        consecutive_sl_ = 0;
    }
    if (upd.position_id > 0) {
        last_sent_sl_by_pos_.erase(upd.position_id);
    }
}

void NightOwlMrStrategy::on_timer(StrategyContext& ctx, core::TimestampMs server_time_msc) {
    if (server_time_msc <= 0) {
        return;
    }
    const auto dt = decompose_utc(server_time_msc);
    update_daily_roll(dt.day_id);
    if (cfg_.close_at_session_end && !is_in_session(dt) && !ctx.own_open_positions(ctx.symbol).empty()) {
        (void)ctx.close_strategy_positions(ctx.symbol);
    }
}

bool NightOwlMrStrategy::on_config_reload(
    StrategyContext& /*ctx*/,
    const nlohmann::json& new_params,
    std::string& err_out) {
    ConfigParams parsed;
    if (!parse_params(new_params, parsed, err_out)) {
        return false;
    }
    const bool ind_changed =
        (parsed.bb_period != cfg_.bb_period) ||
        (std::abs(parsed.bb_dev - cfg_.bb_dev) > 1e-9) ||
        (parsed.rsi_period != cfg_.rsi_period) ||
        (parsed.atr_period != cfg_.atr_period);
    cfg_ = parsed;
    if (ind_changed) {
        rebuild_indicators();
    }
    return true;
}

}  // namespace cpp_terminal::strategy
