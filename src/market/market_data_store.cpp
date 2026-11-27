#include "market/market_data_store.hpp"

#include <algorithm>
#include <utility>

namespace cpp_terminal::market {

MarketDataStore::MarketDataStore(std::size_t max_ticks_per_symbol, std::size_t max_bars_per_tf)
    : max_ticks_per_symbol_(max_ticks_per_symbol > 0u ? max_ticks_per_symbol : 1u),
      max_bars_per_tf_(max_bars_per_tf > 0u ? max_bars_per_tf : 1u) {}

MarketDataStore::SymbolSeries& MarketDataStore::get_or_create_series_locked(
    const core::AccountKey& account,
    const std::string& symbol) {
    SeriesKey key{account, symbol};
    auto it = series_.find(key);
    if (it != series_.end()) {
        return it->second;
    }
    auto [inserted, ok] = series_.emplace(std::move(key), SymbolSeries{});
    (void)ok;
    inserted->second.builders.emplace(
        Timeframe::M1,
        BarBuilder(Timeframe::M1, inserted->second.point, max_bars_per_tf_));
    return inserted->second;
}

void MarketDataStore::ensure_timeframe(
    const core::AccountKey& account,
    const std::string& symbol,
    Timeframe tf) {
    if (symbol.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto& s = get_or_create_series_locked(account, symbol);
    s.builders.try_emplace(tf, BarBuilder(tf, s.point, max_bars_per_tf_));
}

void MarketDataStore::set_symbol_point(
    const core::AccountKey& account,
    const std::string& symbol,
    double point) {
    if (symbol.empty() || point <= 0.0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto& s = get_or_create_series_locked(account, symbol);
    s.point = point;
    for (auto& [tf, builder] : s.builders) {
        (void)tf;
        builder.set_point(point);
    }
}

std::vector<std::pair<Timeframe, Bar>> MarketDataStore::on_tick(
    const core::AccountKey& account,
    const protocol::TickMsg& tick) {
    std::vector<std::pair<Timeframe, Bar>> closed_list;
    if (tick.symbol.empty()) {
        return closed_list;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto& s = get_or_create_series_locked(account, tick.symbol);
    s.ticks.push_back(tick);
    while (s.ticks.size() > max_ticks_per_symbol_) {
        s.ticks.pop_front();
    }
    ++total_ticks_ingested_;

    for (auto& [tf, builder] : s.builders) {
        if (auto closed = builder.on_tick(tick); closed.has_value()) {
            ++total_bars_closed_;
            closed_list.emplace_back(tf, std::move(*closed));
        }
    }
    return closed_list;
}

void MarketDataStore::begin_backfill(
    const core::AccountKey& account,
    const std::string& symbol,
    Timeframe tf) {
    if (symbol.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto& s = get_or_create_series_locked(account, symbol);
    auto [it, inserted] = s.builders.try_emplace(tf, BarBuilder(tf, s.point, max_bars_per_tf_));
    (void)inserted;
    it->second.begin_backfill();
}

std::vector<Bar> MarketDataStore::complete_backfill(
    const core::AccountKey& account,
    const std::string& symbol,
    Timeframe tf,
    std::vector<Bar> historical_bars) {
    if (symbol.empty()) {
        return {};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto& s = get_or_create_series_locked(account, symbol);
    auto [it, inserted] = s.builders.try_emplace(tf, BarBuilder(tf, s.point, max_bars_per_tf_));
    (void)inserted;
    auto closed = it->second.complete_backfill(std::move(historical_bars));
    total_bars_closed_ += closed.size();
    return closed;
}

std::optional<protocol::TickMsg> MarketDataStore::latest_tick(
    const core::AccountKey& account,
    const std::string& symbol) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = series_.find(SeriesKey{account, symbol});
    if (it == series_.end() || it->second.ticks.empty()) {
        return std::nullopt;
    }
    return it->second.ticks.back();
}

std::vector<protocol::TickMsg> MarketDataStore::recent_ticks(
    const core::AccountKey& account,
    const std::string& symbol,
    std::size_t max_count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = series_.find(SeriesKey{account, symbol});
    if (it == series_.end() || it->second.ticks.empty()) {
        return {};
    }
    const auto& dq = it->second.ticks;
    const std::size_t n = std::min(dq.size(), max_count);
    return std::vector<protocol::TickMsg>(
        dq.end() - static_cast<std::ptrdiff_t>(n),
        dq.end());
}

std::vector<Bar> MarketDataStore::bars(
    const core::AccountKey& account,
    const std::string& symbol,
    Timeframe tf,
    bool include_building) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = series_.find(SeriesKey{account, symbol});
    if (it == series_.end()) {
        return {};
    }
    const auto bit = it->second.builders.find(tf);
    if (bit == it->second.builders.end()) {
        return {};
    }
    return bit->second.all_bars(include_building);
}

std::uint64_t MarketDataStore::total_ticks_ingested() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_ticks_ingested_;
}

std::uint64_t MarketDataStore::total_bars_closed() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_bars_closed_;
}

}  // namespace cpp_terminal::market
