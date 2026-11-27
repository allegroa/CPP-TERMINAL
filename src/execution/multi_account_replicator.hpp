#pragma once

#include "bridge/broker_adapter.hpp"
#include "core/types.hpp"
#include "risk/risk_manager.hpp"

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace cpp_terminal::execution {

enum class UnwindPolicy : std::uint8_t {
    Proportional = 0,
    FullClose = 1
};

struct FollowerRoute {
    core::AccountKey follower_account;
    std::map<std::string, std::string> symbol_map;
    double risk_scale = 1.0;
    bool enabled = true;
    UnwindPolicy unwind_policy = UnwindPolicy::Proportional;
};

struct ReplicationOutcome {
    core::AccountKey follower_account;
    std::string mapped_symbol;
    bool accepted = false;
    double target_volume = 0.0;
    std::string detail;
};

// Replicatore multi-conto master->follower con mapping simboli, equity scaling e unwind selettivo
class MultiAccountReplicator final {
public:
    explicit MultiAccountReplicator(bridge::IBrokerAdapter& broker);

    void add_route(FollowerRoute route);
    void clear_routes();
    [[nodiscard]] std::vector<FollowerRoute> routes() const;

    [[nodiscard]] std::vector<ReplicationOutcome> replicate_open(
        const core::AccountKey& master_account,
        const risk::OrderIntent& master_intent);

    [[nodiscard]] std::vector<ReplicationOutcome> replicate_close(
        const core::AccountKey& master_account,
        core::StrategyId strategy_id,
        const std::string& master_symbol,
        double master_close_ratio = 1.0);

private:
    bridge::IBrokerAdapter& broker_;
    mutable std::mutex mutex_;
    std::vector<FollowerRoute> routes_;
};

}  // namespace cpp_terminal::execution
