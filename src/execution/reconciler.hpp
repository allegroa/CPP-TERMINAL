#pragma once

#include "bridge/tcp_server.hpp"
#include "core/types.hpp"
#include "execution/order_manager.hpp"
#include "protocol/messages.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace cpp_terminal::execution {

struct ReconcileReport {
    core::AccountKey account;
    bool ok = false;
    bool hash_changed = false;
    std::uint64_t positions_hash = 0u;
    std::size_t managed_positions = 0u;
    std::size_t managed_pendings = 0u;
    std::size_t unknown_resolved = 0u;
};

// Riconciliatore periodico (5s hash) e on-demand per drift posizioni e ordini UNKNOWN
class Reconciler final {
public:
    Reconciler(bridge::Mt5TcpServer& server, OrderManager& orders);
    ~Reconciler();

    Reconciler(const Reconciler&) = delete;
    Reconciler& operator=(const Reconciler&) = delete;

    // Calcola hash deterministico FNV-1a 64-bit sulle sole posizioni/pendenti gestiti (0x40000000)
    [[nodiscard]] static std::uint64_t compute_positions_hash(
        const std::vector<protocol::OpenPositionInfo>& positions,
        const std::vector<protocol::PendingOrderInfo>& pendings);

    // Avvia / arresta scansione periodica ogni interval_ms (default 5000 ms)
    void start_periodic(std::chrono::milliseconds interval = std::chrono::milliseconds(5000));
    void stop_periodic();

    void reconcile_account(
        const core::AccountKey& key,
        std::function<void(const ReconcileReport&)> on_done = nullptr);

    void reconcile_all_connected();

    [[nodiscard]] std::uint64_t drift_count() const noexcept {
        return drift_count_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t reconcile_runs() const noexcept {
        return reconcile_runs_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::vector<protocol::OpenPositionInfo> cached_positions(
        const core::AccountKey& key) const;
    [[nodiscard]] std::vector<protocol::PendingOrderInfo> cached_pendings(
        const core::AccountKey& key) const;
    [[nodiscard]] std::map<core::AccountKey, std::vector<protocol::OpenPositionInfo>> all_cached_positions() const;
    [[nodiscard]] std::map<core::AccountKey, std::vector<protocol::PendingOrderInfo>> all_cached_pendings() const;

private:
    void finalize_reconcile(
        const core::AccountKey& key,
        const std::vector<protocol::OpenPositionInfo>& positions,
        const std::vector<protocol::PendingOrderInfo>& pendings,
        const std::function<void(const ReconcileReport&)>& on_done);

    bridge::Mt5TcpServer& server_;
    OrderManager& orders_;

    std::atomic<bool> periodic_running_{false};
    std::atomic<std::uint64_t> drift_count_{0u};
    std::atomic<std::uint64_t> reconcile_runs_{0u};

    mutable std::mutex state_mutex_;
    std::map<core::AccountKey, std::uint64_t> last_hashes_;
    std::map<core::AccountKey, std::vector<protocol::OpenPositionInfo>> cached_positions_;
    std::map<core::AccountKey, std::vector<protocol::PendingOrderInfo>> cached_pendings_;

    std::mutex timer_mutex_;
    std::condition_variable timer_cv_;
    bool stop_requested_ = false;
    std::thread timer_thread_;
};

}  // namespace cpp_terminal::execution
