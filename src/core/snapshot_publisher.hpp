#pragma once

#include "bridge/session_registry.hpp"
#include "core/clock.hpp"
#include "core/triple_buffer.hpp"
#include "core/ui_snapshot.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/symbol_spec_cache.hpp"
#include "storage/persistence_writer.hpp"
#include "strategy/strategy_host.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace cpp_terminal::core {

// Pubblica snapshot atomici verso la GUI su TripleBuffer<UiSnapshot> a 20-30 Hz senza blocchi
class SnapshotPublisher final {
public:
    SnapshotPublisher(
        const IClock& clock,
        std::shared_ptr<bridge::SessionRegistry> registry,
        std::shared_ptr<market::SymbolSpecCache> spec_cache,
        std::shared_ptr<market::MarketDataStore> market_data,
        const storage::PersistenceWriter& persistence,
        const execution::OrderManager& orders,
        const execution::Reconciler& reconciler,
        std::uint64_t journal_epoch,
        const strategy::StrategyHost* strategy_host = nullptr);
    ~SnapshotPublisher();

    SnapshotPublisher(const SnapshotPublisher&) = delete;
    SnapshotPublisher& operator=(const SnapshotPublisher&) = delete;

    void start(int target_hz = 25);
    void stop();

    void publish_once();

    [[nodiscard]] const UiSnapshot& consume_latest() noexcept;
    [[nodiscard]] std::uint64_t published_count() const noexcept;
    [[nodiscard]] int target_hz() const noexcept;

private:
    void worker_loop(int interval_ms);

    const IClock& clock_;
    std::shared_ptr<bridge::SessionRegistry> registry_;
    std::shared_ptr<market::SymbolSpecCache> spec_cache_;
    std::shared_ptr<market::MarketDataStore> market_data_;
    const storage::PersistenceWriter& persistence_;
    const execution::OrderManager& orders_;
    const execution::Reconciler& reconciler_;
    std::uint64_t journal_epoch_ = 1u;
    const strategy::StrategyHost* strategy_host_ = nullptr;

    TripleBuffer<UiSnapshot> buffer_;
    std::atomic<std::uint64_t> published_count_{0u};
    std::atomic<int> target_hz_{25};

    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_requested_ = false;
    bool running_ = false;
    std::thread worker_;
};

}  // namespace cpp_terminal::core
