#pragma once

#include "core/types.hpp"
#include "market/bar_builder.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cpp_terminal::market {

// Archivio thread-safe dei tick e delle serie candele multi-simbolo e multi-timeframe
class MarketDataStore {
public:
    explicit MarketDataStore(
        std::size_t max_ticks_per_symbol = 4096u,
        std::size_t max_bars_per_tf = 10000u);

    void ensure_timeframe(
        const core::AccountKey& account,
        const std::string& symbol,
        Timeframe tf);

    void set_symbol_point(
        const core::AccountKey& account,
        const std::string& symbol,
        double point);

    // Inserisce un tick live e restituisce eventuali candele appena chiuse per timeframe
    std::vector<std::pair<Timeframe, Bar>> on_tick(
        const core::AccountKey& account,
        const protocol::TickMsg& tick);

    void begin_backfill(
        const core::AccountKey& account,
        const std::string& symbol,
        Timeframe tf);

    std::vector<Bar> complete_backfill(
        const core::AccountKey& account,
        const std::string& symbol,
        Timeframe tf,
        std::vector<Bar> historical_bars);

    [[nodiscard]] std::optional<protocol::TickMsg> latest_tick(
        const core::AccountKey& account,
        const std::string& symbol) const;

    [[nodiscard]] std::vector<protocol::TickMsg> recent_ticks(
        const core::AccountKey& account,
        const std::string& symbol,
        std::size_t max_count = 200u) const;

    [[nodiscard]] std::vector<Bar> bars(
        const core::AccountKey& account,
        const std::string& symbol,
        Timeframe tf,
        bool include_building = true) const;

    [[nodiscard]] std::uint64_t total_ticks_ingested() const noexcept;
    [[nodiscard]] std::uint64_t total_bars_closed() const noexcept;

private:
    struct SymbolSeries {
        double point = 0.0;
        std::deque<protocol::TickMsg> ticks;
        std::map<Timeframe, BarBuilder> builders;
    };

    using SeriesKey = std::pair<core::AccountKey, std::string>;

    SymbolSeries& get_or_create_series_locked(const core::AccountKey& account, const std::string& symbol);

    std::size_t max_ticks_per_symbol_ = 4096u;
    std::size_t max_bars_per_tf_ = 10000u;

    mutable std::mutex mutex_;
    std::map<SeriesKey, SymbolSeries> series_;
    std::uint64_t total_ticks_ingested_ = 0u;
    std::uint64_t total_bars_closed_ = 0u;
};

}  // namespace cpp_terminal::market
