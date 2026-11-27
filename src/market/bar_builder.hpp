#pragma once

#include "market/market_types.hpp"
#include "protocol/messages.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace cpp_terminal::market {

// Modalita' di aggregazione candele: temporale su time_msc server, a N-tick o Range-bar
enum class BarAggregation : std::uint8_t {
    Time = 0,
    TickCount = 1,
    RangePts = 2
};

// Costruttore deterministico barre con deduplica tick, backfill buffering e stitching
class BarBuilder {
public:
    BarBuilder(
        Timeframe tf,
        double point = 0.0,
        std::size_t max_bars = 10000u,
        BarAggregation agg = BarAggregation::Time,
        std::int64_t agg_param = 0);

    // Processa un tick live (oppure lo bufferizza se e' attivo un backfill storico)
    std::optional<Bar> on_tick(const protocol::TickMsg& tick);

    // Avvia il buffering temporaneo dei tick live durante GET_HISTORY_BARS
    void begin_backfill();

    // Cuce le barre storiche con i tick live accumulati ricostruendo l'ultima candela senza buchi
    std::vector<Bar> complete_backfill(std::vector<Bar> historical_bars);

    void set_point(double point) noexcept { point_ = point; }

    [[nodiscard]] Timeframe timeframe() const noexcept { return tf_; }
    [[nodiscard]] bool is_backfilling() const noexcept { return backfilling_; }
    [[nodiscard]] std::optional<Bar> current_bar() const noexcept;
    [[nodiscard]] std::vector<Bar> closed_bars() const;
    [[nodiscard]] std::vector<Bar> all_bars(bool include_building = true) const;
    [[nodiscard]] std::size_t closed_count() const noexcept { return bars_.size(); }

private:
    [[nodiscard]] static bool is_duplicate_tick(
        const protocol::TickMsg& a,
        const protocol::TickMsg& b) noexcept;

    [[nodiscard]] double tick_price(const protocol::TickMsg& tick) const noexcept;
    [[nodiscard]] double tick_spread_pts(const protocol::TickMsg& tick) const noexcept;
    void push_closed_bar(Bar bar);
    std::optional<Bar> apply_tick_internal(const protocol::TickMsg& tick);

    Timeframe tf_;
    double point_ = 0.0;
    std::size_t max_bars_ = 10000u;
    BarAggregation agg_ = BarAggregation::Time;
    std::int64_t agg_param_ = 0;

    std::deque<Bar> bars_;
    Bar current_bar_{};
    bool has_current_ = false;

    protocol::TickMsg last_tick_{};
    bool has_last_tick_ = false;

    bool backfilling_ = false;
    std::vector<protocol::TickMsg> staged_live_ticks_;
};

}  // namespace cpp_terminal::market
