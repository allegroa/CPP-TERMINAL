#include "core/snapshot_publisher.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace cpp_terminal::core {

SnapshotPublisher::SnapshotPublisher(
    const IClock& clock,
    std::shared_ptr<bridge::SessionRegistry> registry,
    std::shared_ptr<market::SymbolSpecCache> spec_cache,
    std::shared_ptr<market::MarketDataStore> market_data,
    const storage::PersistenceWriter& persistence,
    const execution::OrderManager& orders,
    const execution::Reconciler& reconciler,
    std::uint64_t journal_epoch,
    const strategy::StrategyHost* strategy_host)
    : clock_(clock),
      registry_(std::move(registry)),
      spec_cache_(std::move(spec_cache)),
      market_data_(std::move(market_data)),
      persistence_(persistence),
      orders_(orders),
      reconciler_(reconciler),
      journal_epoch_(journal_epoch),
      strategy_host_(strategy_host) {}

SnapshotPublisher::~SnapshotPublisher() {
    stop();
}

void SnapshotPublisher::start(int target_hz) {
    stop();
    const int clamped_hz = std::clamp(target_hz, 5, 60);
    target_hz_.store(clamped_hz, std::memory_order_release);
    const int interval_ms = std::max(16, 1000 / clamped_hz);

    publish_once();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_requested_ = false;
        running_ = true;
    }
    worker_ = std::thread([this, interval_ms]() { worker_loop(interval_ms); });
}

void SnapshotPublisher::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ && !worker_.joinable()) {
            return;
        }
        stop_requested_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
}

void SnapshotPublisher::worker_loop(int interval_ms) {
    for (;;) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (cv_.wait_for(
                lock,
                std::chrono::milliseconds(interval_ms),
                [this]() { return stop_requested_; })) {
            break;
        }
        lock.unlock();
        publish_once();
    }
}

void SnapshotPublisher::publish_once() {
    auto& dst = buffer_.write_buffer();
    const std::uint64_t next_seq = published_count_.fetch_add(1u, std::memory_order_acq_rel) + 1u;

    dst.seq = next_seq;
    dst.published_mono_us = clock_.monotonic_us();
    dst.journal_epoch = journal_epoch_;
    dst.target_hz = target_hz_.load(std::memory_order_acquire);
    dst.kill_switch_latched = orders_.is_kill_switch_latched();
    dst.global_paused = orders_.is_global_paused();
    dst.specs_count = spec_cache_ ? spec_cache_->size() : 0u;
    dst.total_ticks = market_data_ ? market_data_->total_ticks_ingested() : 0u;
    dst.total_bars = market_data_ ? market_data_->total_bars_closed() : 0u;
    dst.telemetry_written = persistence_.written_count();
    dst.reconciler_drifts = reconciler_.drift_count();
    dst.reconciler_runs = reconciler_.reconcile_runs();

    dst.accounts = registry_ ? registry_->snapshot_accounts() : std::vector<bridge::AccountSessionSnapshot>{};
    dst.account_manual_trading = orders_.account_manual_trading_map();

    dst.global_daily_dd_pct = 0.0;
    dst.aggregated_rtt_histogram.fill(0u);
    dst.aggregated_rtt_p50_us = 0;
    dst.aggregated_rtt_p99_us = 0;
    dst.aggregated_rtt_samples = 0u;

    for (const auto& acc : dst.accounts) {
        dst.global_daily_dd_pct = std::max(dst.global_daily_dd_pct, acc.daily_dd_pct);
        for (std::size_t b = 0u; b < ClockSync::kRttHistogramBuckets; ++b) {
            dst.aggregated_rtt_histogram[b] += acc.rtt_histogram[b];
        }
        dst.aggregated_rtt_samples += acc.rtt_samples;
        dst.aggregated_rtt_p50_us = std::max(dst.aggregated_rtt_p50_us, acc.rtt_p50_us);
        dst.aggregated_rtt_p99_us = std::max(dst.aggregated_rtt_p99_us, acc.rtt_p99_us);
    }

    dst.positions.clear();
    const auto all_pos = reconciler_.all_cached_positions();
    for (const auto& [acc_key, vec] : all_pos) {
        for (const auto& p : vec) {
            UiPositionRow row;
            row.account = acc_key;
            row.ticket = p.ticket;
            row.position_id = p.position_id;
            row.magic = p.magic;
            row.managed = is_managed_magic(p.magic);
            row.symbol = p.symbol;
            row.side = p.side;
            row.volume = p.volume;
            row.price_open = p.price_open;
            row.sl = p.sl;
            row.tp = p.tp;
            row.profit = p.profit;
            row.swap = p.swap;
            row.time_msc = p.time_msc;
            row.comment = p.comment;
            dst.positions.push_back(std::move(row));
        }
    }

    dst.pendings.clear();
    const auto all_pend = reconciler_.all_cached_pendings();
    for (const auto& [acc_key, vec] : all_pend) {
        for (const auto& o : vec) {
            UiPendingRow row;
            row.account = acc_key;
            row.ticket = o.ticket;
            row.magic = o.magic;
            row.managed = is_managed_magic(o.magic);
            row.symbol = o.symbol;
            row.type = o.type;
            row.volume = o.volume;
            row.price_open = o.price_open;
            row.sl = o.sl;
            row.tp = o.tp;
            row.time_msc = o.time_msc;
            row.comment = o.comment;
            dst.pendings.push_back(std::move(row));
        }
    }

    dst.managed_orders = orders_.all_orders();
    if (strategy_host_ != nullptr) {
        dst.strategies = strategy_host_->list_strategies();
    } else {
        dst.strategies.clear();
    }
    buffer_.publish();
}

const UiSnapshot& SnapshotPublisher::consume_latest() noexcept {
    return buffer_.read_latest();
}

std::uint64_t SnapshotPublisher::published_count() const noexcept {
    return published_count_.load(std::memory_order_acquire);
}

int SnapshotPublisher::target_hz() const noexcept {
    return target_hz_.load(std::memory_order_acquire);
}

}  // namespace cpp_terminal::core
