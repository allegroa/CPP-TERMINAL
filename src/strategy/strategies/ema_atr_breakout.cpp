#include "strategy/strategies/ema_atr_breakout.hpp"

#include "risk/position_sizer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace cpp_terminal::strategy {

EmaAtrStrategy::EmaAtrStrategy(core::StrategyId id)
    : id_(id) {
    rebuild_indicators();
}

nlohmann::json EmaAtrStrategy::default_params() const {
    return nlohmann::json{
        {"ema_fast", 9},
        {"ema_slow", 21},
        {"atr_period", 14},
        {"sl_atr_mult", 1.5},
        {"tp_atr_mult", 2.5},
        {"risk_pct", 0.50},
        {"max_open_positions", 1},
        {"max_lots", 0.08},
        {"min_atr_pts", 0.0}};
}

bool EmaAtrStrategy::parse_params(const nlohmann::json& j, ConfigParams& out, std::string& err_out) {
    if (!j.is_object()) {
        err_out = "I parametri devono essere un oggetto JSON";
        return false;
    }
    try {
        out.ema_fast = j.value("ema_fast", 9);
        out.ema_slow = j.value("ema_slow", 21);
        out.atr_period = j.value("atr_period", 14);
        out.sl_atr_mult = j.value("sl_atr_mult", 1.5);
        out.tp_atr_mult = j.value("tp_atr_mult", 2.5);
        out.risk_pct = j.value("risk_pct", 0.50);
        out.max_open_positions = j.value("max_open_positions", 1);
        out.max_lots = j.value("max_lots", 0.08);
        out.min_atr_pts = j.value("min_atr_pts", 0.0);
    } catch (const std::exception& ex) {
        err_out = std::string("Tipo parametro JSON non valido: ") + ex.what();
        return false;
    }

    if (out.ema_fast < 2 || out.ema_fast > 100) {
        err_out = "ema_fast fuori intervallo [2..100]";
        return false;
    }
    if (out.ema_slow < 5 || out.ema_slow > 400 || out.ema_fast >= out.ema_slow) {
        err_out = "ema_slow non valido (richiesto [5..400] e ema_fast < ema_slow)";
        return false;
    }
    if (out.atr_period < 2 || out.atr_period > 100) {
        err_out = "atr_period fuori intervallo [2..100]";
        return false;
    }
    if (!std::isfinite(out.sl_atr_mult) || out.sl_atr_mult < 0.5 || out.sl_atr_mult > 10.0) {
        err_out = "sl_atr_mult fuori intervallo [0.5..10.0]";
        return false;
    }
    if (!std::isfinite(out.tp_atr_mult) || out.tp_atr_mult < 0.5 || out.tp_atr_mult > 20.0) {
        err_out = "tp_atr_mult fuori intervallo [0.5..20.0]";
        return false;
    }
    if (!std::isfinite(out.risk_pct) || out.risk_pct < 0.05 || out.risk_pct > 2.0) {
        err_out = "risk_pct fuori intervallo [0.05..2.0]";
        return false;
    }
    if (out.max_open_positions < 1 || out.max_open_positions > 5) {
        err_out = "max_open_positions fuori intervallo [1..5]";
        return false;
    }
    if (!std::isfinite(out.max_lots) || out.max_lots < 0.01 || out.max_lots > 100.0) {
        err_out = "max_lots fuori intervallo [0.01..100.0]";
        return false;
    }
    if (!std::isfinite(out.min_atr_pts) || out.min_atr_pts < 0.0 || out.min_atr_pts > 500.0) {
        err_out = "min_atr_pts fuori intervallo [0.0..500.0]";
        return false;
    }
    return true;
}

bool EmaAtrStrategy::validate_params(const nlohmann::json& params, std::string& err_out) const {
    ConfigParams tmp;
    return parse_params(params, tmp, err_out);
}

void EmaAtrStrategy::rebuild_indicators() {
    ema_fast_ = std::make_unique<market::EmaIndicator>(static_cast<std::size_t>(cfg_.ema_fast));
    ema_slow_ = std::make_unique<market::EmaIndicator>(static_cast<std::size_t>(cfg_.ema_slow));
    atr_ = std::make_unique<market::AtrIndicator>(static_cast<std::size_t>(cfg_.atr_period));
    prev_fast_.reset();
    prev_slow_.reset();
}

void EmaAtrStrategy::on_init(StrategyContext& /*ctx*/, const nlohmann::json& params) {
    std::string err;
    ConfigParams parsed;
    if (parse_params(params, parsed, err)) {
        cfg_ = parsed;
    }
    rebuild_indicators();
}

void EmaAtrStrategy::on_warmup_bar(market::Timeframe /*tf*/, const market::Bar& hist_bar) {
    if (!hist_bar.is_closed) {
        return;
    }
    const auto f_opt = ema_fast_->update(hist_bar.close);
    const auto s_opt = ema_slow_->update(hist_bar.close);
    (void)atr_->update(hist_bar.high, hist_bar.low, hist_bar.close);
    if (f_opt.has_value()) {
        prev_fast_ = f_opt;
    }
    if (s_opt.has_value()) {
        prev_slow_ = s_opt;
    }
}

void EmaAtrStrategy::on_tick(StrategyContext& /*ctx*/, const protocol::TickMsg& /*tick*/) {
    // Segnali deterministici generati alla chiusura candela in on_bar()
}

void EmaAtrStrategy::on_bar(StrategyContext& ctx, market::Timeframe tf, const market::Bar& closed_bar) {
    if (tf != ctx.timeframe || !closed_bar.is_closed) {
        return;
    }
    const auto f_opt = ema_fast_->update(closed_bar.close);
    const auto s_opt = ema_slow_->update(closed_bar.close);
    const auto a_opt = atr_->update(closed_bar.high, closed_bar.low, closed_bar.close);

    if (!f_opt.has_value() || !s_opt.has_value() || !a_opt.has_value()) {
        if (f_opt.has_value()) {
            prev_fast_ = f_opt;
        }
        if (s_opt.has_value()) {
            prev_slow_ = s_opt;
        }
        return;
    }

    const double cur_fast = *f_opt;
    const double cur_slow = *s_opt;
    const double cur_atr = *a_opt;

    const bool had_prev = prev_fast_.has_value() && prev_slow_.has_value();
    const bool bull_cross = had_prev && (*prev_fast_ <= *prev_slow_) && (cur_fast > cur_slow);
    const bool bear_cross = had_prev && (*prev_fast_ >= *prev_slow_) && (cur_fast < cur_slow);

    prev_fast_ = cur_fast;
    prev_slow_ = cur_slow;

    if (!bull_cross && !bear_cross) {
        return;
    }

    const auto spec_opt = ctx.broker.symbol_spec(ctx.account, ctx.symbol);
    if (!spec_opt.has_value()) {
        return;
    }
    const auto& spec = *spec_opt;
    const double point = (spec.point > 0.0) ? spec.point : 0.00001;
    const double atr_pts = cur_atr / point;
    if (atr_pts < cfg_.min_atr_pts) {
        return;
    }

    const std::string side = bull_cross ? "BUY" : "SELL";
    const std::string opp_side = bull_cross ? "SELL" : "BUY";
    (void)ctx.close_strategy_positions(ctx.symbol, opp_side);

    int same_side_open = 0;
    for (const auto& pos : ctx.own_open_positions(ctx.symbol)) {
        if (pos.side == side) {
            ++same_side_open;
        }
    }
    if (same_side_open >= cfg_.max_open_positions) {
        return;
    }

    const auto tk = ctx.broker.latest_tick(ctx.account, ctx.symbol);
    double entry_px = closed_bar.close;
    if (tk.has_value()) {
        entry_px = bull_cross ? tk->ask : tk->bid;
    }
    if (entry_px <= 0.0) {
        return;
    }

    const double min_stop_dist = static_cast<double>(std::max(1, spec.stops_level + 2)) * point;
    const double sl_dist = std::max(cur_atr * cfg_.sl_atr_mult, min_stop_dist);
    const double tp_dist = std::max(cur_atr * cfg_.tp_atr_mult, min_stop_dist);
    const double sl_px = bull_cross ? (entry_px - sl_dist) : (entry_px + sl_dist);
    const double tp_px = bull_cross ? (entry_px + tp_dist) : (entry_px - tp_dist);

    double equity = 10000.0;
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
    double vol = est.valid ? est.normalized_volume : spec.volume_min;
    vol = spec.normalize_volume(std::min(vol, cfg_.max_lots));
    if (vol <= 0.0) {
        return;
    }

    (void)ctx.submit_market_order(ctx.symbol, side, vol, sl_px, tp_px);
}

void EmaAtrStrategy::on_order_update(StrategyContext& /*ctx*/, const StrategyOrderUpdate& /*upd*/) {
}

void EmaAtrStrategy::on_timer(StrategyContext& /*ctx*/, core::TimestampMs /*server_time_msc*/) {
}

bool EmaAtrStrategy::on_config_reload(
    StrategyContext& /*ctx*/,
    const nlohmann::json& new_params,
    std::string& err_out) {
    ConfigParams parsed;
    if (!parse_params(new_params, parsed, err_out)) {
        return false;
    }
    const bool periods_changed =
        (parsed.ema_fast != cfg_.ema_fast) ||
        (parsed.ema_slow != cfg_.ema_slow) ||
        (parsed.atr_period != cfg_.atr_period);
    cfg_ = parsed;
    if (periods_changed) {
        rebuild_indicators();
    }
    return true;
}

}  // namespace cpp_terminal::strategy
