#include "market/bar_builder.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace cpp_terminal::market {

BarBuilder::BarBuilder(
    Timeframe tf,
    double point,
    std::size_t max_bars,
    BarAggregation agg,
    std::int64_t agg_param)
    : tf_(tf),
      point_(point),
      max_bars_(max_bars > 0u ? max_bars : 1u),
      agg_(agg),
      agg_param_(agg_param) {}

bool BarBuilder::is_duplicate_tick(
    const protocol::TickMsg& a,
    const protocol::TickMsg& b) noexcept {
    return a.time_msc == b.time_msc &&
           a.bid == b.bid &&
           a.ask == b.ask &&
           a.vol == b.vol;
}

double BarBuilder::tick_price(const protocol::TickMsg& tick) const noexcept {
    return (tick.bid > 0.0) ? tick.bid : tick.last;
}

double BarBuilder::tick_spread_pts(const protocol::TickMsg& tick) const noexcept {
    if (point_ <= 0.0 || tick.ask < tick.bid) {
        return 0.0;
    }
    return (tick.ask - tick.bid) / point_;
}

void BarBuilder::push_closed_bar(Bar bar) {
    bar.is_closed = true;
    bars_.push_back(std::move(bar));
    while (bars_.size() > max_bars_) {
        bars_.pop_front();
    }
}

std::optional<Bar> BarBuilder::on_tick(const protocol::TickMsg& tick) {
    if (backfilling_) {
        if (!staged_live_ticks_.empty() && is_duplicate_tick(staged_live_ticks_.back(), tick)) {
            return std::nullopt;
        }
        staged_live_ticks_.push_back(tick);
        return std::nullopt;
    }
    return apply_tick_internal(tick);
}

std::optional<Bar> BarBuilder::apply_tick_internal(const protocol::TickMsg& tick) {
    if (has_last_tick_ && is_duplicate_tick(last_tick_, tick)) {
        return std::nullopt;
    }
    last_tick_ = tick;
    has_last_tick_ = true;

    const double px = tick_price(tick);
    const double spr = tick_spread_pts(tick);
    const std::int64_t real_vol = (tick.vol > 0) ? tick.vol : 0;

    if (agg_ == BarAggregation::Time) {
        const core::TimestampMs bucket = align_bar_open_msc(tick.time_msc, tf_);
        if (!has_current_) {
            current_bar_ = Bar{bucket, px, px, px, px, 1, real_vol, spr, false};
            has_current_ = true;
            return std::nullopt;
        }

        if (bucket < current_bar_.open_time_msc) {
            return std::nullopt;
        }

        if (bucket > current_bar_.open_time_msc) {
            Bar closed = current_bar_;
            closed.is_closed = true;
            push_closed_bar(closed);
            current_bar_ = Bar{bucket, px, px, px, px, 1, real_vol, spr, false};
            return closed;
        }

        current_bar_.high = std::max(current_bar_.high, px);
        current_bar_.low = std::min(current_bar_.low, px);
        current_bar_.close = px;
        ++current_bar_.tick_volume;
        current_bar_.real_volume += real_vol;
        current_bar_.spread_pts = spr;
        return std::nullopt;
    }

    // Aggregazioni TickCount e RangePts
    if (!has_current_) {
        current_bar_ = Bar{tick.time_msc, px, px, px, px, 1, real_vol, spr, false};
        has_current_ = true;
    } else {
        current_bar_.high = std::max(current_bar_.high, px);
        current_bar_.low = std::min(current_bar_.low, px);
        current_bar_.close = px;
        ++current_bar_.tick_volume;
        current_bar_.real_volume += real_vol;
        current_bar_.spread_pts = spr;
    }

    if (agg_ == BarAggregation::TickCount && agg_param_ > 0 && current_bar_.tick_volume >= agg_param_) {
        Bar closed = current_bar_;
        closed.is_closed = true;
        push_closed_bar(closed);
        has_current_ = false;
        return closed;
    }

    if (agg_ == BarAggregation::RangePts && agg_param_ > 0 && point_ > 0.0) {
        const double threshold = static_cast<double>(agg_param_) * point_ - 1e-12;
        if ((current_bar_.high - current_bar_.low) >= threshold) {
            Bar closed = current_bar_;
            closed.is_closed = true;
            push_closed_bar(closed);
            has_current_ = false;
            return closed;
        }
    }

    return std::nullopt;
}

void BarBuilder::begin_backfill() {
    backfilling_ = true;
    staged_live_ticks_.clear();
}

std::vector<Bar> BarBuilder::complete_backfill(std::vector<Bar> historical_bars) {
    backfilling_ = false;
    std::vector<Bar> stitched_closed;

    // Ordina cronologicamente e deduplica per open_time_msc mantenendo l'ultima occorrenza
    std::stable_sort(
        historical_bars.begin(),
        historical_bars.end(),
        [](const Bar& a, const Bar& b) { return a.open_time_msc < b.open_time_msc; });

    std::vector<Bar> unique_bars;
    unique_bars.reserve(historical_bars.size());
    for (auto& bar : historical_bars) {
        if (!unique_bars.empty() && unique_bars.back().open_time_msc == bar.open_time_msc) {
            unique_bars.back() = std::move(bar);
        } else {
            unique_bars.push_back(std::move(bar));
        }
    }

    bars_.clear();
    has_current_ = false;
    has_last_tick_ = false;

    core::TimestampMs active_open_msc = 0;
    bool has_hist_tail = false;

    if (!unique_bars.empty()) {
        for (std::size_t i = 0u; i + 1u < unique_bars.size(); ++i) {
            push_closed_bar(unique_bars[i]);
        }
        // L'ultima barra storica viene mantenuta aperta e ricostruita con i tick live
        current_bar_ = unique_bars.back();
        current_bar_.is_closed = false;
        has_current_ = true;
        active_open_msc = current_bar_.open_time_msc;
        has_hist_tail = true;
    }

    std::stable_sort(
        staged_live_ticks_.begin(),
        staged_live_ticks_.end(),
        [](const protocol::TickMsg& a, const protocol::TickMsg& b) {
            return a.time_msc < b.time_msc;
        });

    for (const auto& tick : staged_live_ticks_) {
        if (has_hist_tail) {
            const core::TimestampMs tick_ref =
                (agg_ == BarAggregation::Time) ? align_bar_open_msc(tick.time_msc, tf_) : tick.time_msc;
            if (tick_ref < active_open_msc) {
                continue;
            }
        }
        if (auto closed = apply_tick_internal(tick); closed.has_value()) {
            stitched_closed.push_back(*closed);
        }
    }

    staged_live_ticks_.clear();
    return stitched_closed;
}

std::optional<Bar> BarBuilder::current_bar() const noexcept {
    if (!has_current_) {
        return std::nullopt;
    }
    return current_bar_;
}

std::vector<Bar> BarBuilder::closed_bars() const {
    return std::vector<Bar>(bars_.begin(), bars_.end());
}

std::vector<Bar> BarBuilder::all_bars(bool include_building) const {
    std::vector<Bar> out;
    out.reserve(bars_.size() + (has_current_ && include_building ? 1u : 0u));
    out.insert(out.end(), bars_.begin(), bars_.end());
    if (include_building && has_current_) {
        out.push_back(current_bar_);
    }
    return out;
}

}  // namespace cpp_terminal::market
