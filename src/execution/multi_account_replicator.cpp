#include "execution/multi_account_replicator.hpp"

#include <algorithm>
#include <utility>

namespace cpp_terminal::execution {

namespace {

std::string resolve_mapped_symbol(
    const FollowerRoute& route,
    const std::string& master_symbol) {
    if (const auto it = route.symbol_map.find(master_symbol); it != route.symbol_map.end()) {
        return it->second;
    }
    return master_symbol;
}

}  // namespace

MultiAccountReplicator::MultiAccountReplicator(bridge::IBrokerAdapter& broker)
    : broker_(broker) {}

void MultiAccountReplicator::add_route(FollowerRoute route) {
    std::lock_guard<std::mutex> lock(mutex_);
    routes_.push_back(std::move(route));
}

void MultiAccountReplicator::clear_routes() {
    std::lock_guard<std::mutex> lock(mutex_);
    routes_.clear();
}

std::vector<FollowerRoute> MultiAccountReplicator::routes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return routes_;
}

std::vector<ReplicationOutcome> MultiAccountReplicator::replicate_open(
    const core::AccountKey& master_account,
    const risk::OrderIntent& master_intent) {
    const auto snapshot_routes = routes();
    std::vector<ReplicationOutcome> outcomes;
    outcomes.reserve(snapshot_routes.size());

    double master_equity = 10000.0;
    if (const auto m_snap = broker_.account_snapshot(master_account);
        m_snap.has_value() && m_snap->equity > 0.0) {
        master_equity = m_snap->equity;
    }

    for (const auto& route : snapshot_routes) {
        ReplicationOutcome res;
        res.follower_account = route.follower_account;
        res.mapped_symbol = resolve_mapped_symbol(route, master_intent.symbol);

        if (!route.enabled) {
            res.detail = "Rotta disabilitata";
            outcomes.push_back(std::move(res));
            continue;
        }
        if (route.follower_account == master_account) {
            res.detail = "Skip auto-replica su account master";
            outcomes.push_back(std::move(res));
            continue;
        }

        const auto f_snap = broker_.account_snapshot(route.follower_account);
        const auto f_spec = broker_.symbol_spec(route.follower_account, res.mapped_symbol);
        if (!f_snap.has_value() || !f_spec.has_value() || f_snap->equity <= 0.0) {
            res.detail = "Snapshot account follower o SymbolSpec assente";
            outcomes.push_back(std::move(res));
            continue;
        }

        const double equity_ratio = f_snap->equity / master_equity;
        const double raw_vol = master_intent.volume * equity_ratio * std::max(0.0, route.risk_scale);
        const double norm_vol = f_spec->normalize_volume(raw_vol);
        res.target_volume = norm_vol;

        if (norm_vol <= 0.0) {
            res.detail = "Volume follower normalizzato nullo";
            outcomes.push_back(std::move(res));
            continue;
        }

        risk::OrderIntent follower_intent = master_intent;
        follower_intent.account = route.follower_account;
        follower_intent.symbol = res.mapped_symbol;
        follower_intent.volume = norm_vol;

        const auto sub = broker_.submit_order(follower_intent);
        res.accepted = sub.accepted;
        res.detail = sub.accepted ? "OK" : (sub.risk_decision.rule_id + ": " + sub.risk_decision.reason);
        outcomes.push_back(std::move(res));
    }
    return outcomes;
}

std::vector<ReplicationOutcome> MultiAccountReplicator::replicate_close(
    const core::AccountKey& master_account,
    core::StrategyId strategy_id,
    const std::string& master_symbol,
    double master_close_ratio) {
    const auto snapshot_routes = routes();
    std::vector<ReplicationOutcome> outcomes;

    const double ratio = std::clamp(master_close_ratio, 0.0, 1.0);
    for (const auto& route : snapshot_routes) {
        if (!route.enabled || route.follower_account == master_account) {
            continue;
        }
        const std::string mapped_sym = resolve_mapped_symbol(route, master_symbol);
        const auto f_spec = broker_.symbol_spec(route.follower_account, mapped_sym);
        const auto open_pos = broker_.open_positions(route.follower_account);

        for (const auto& pos : open_pos) {
            if (pos.symbol != mapped_sym || !core::is_managed_magic(pos.magic)) {
                continue;
            }
            if (core::extract_strategy_id(pos.magic) != strategy_id) {
                continue;
            }

            double close_vol = 0.0;
            if (route.unwind_policy == UnwindPolicy::Proportional && ratio < 0.999) {
                const double target = pos.volume * ratio;
                close_vol = f_spec.has_value() ? f_spec->normalize_volume(target) : target;
                if (close_vol <= 0.0 && f_spec.has_value()) {
                    close_vol = std::min(pos.volume, f_spec->volume_min);
                }
            }

            const std::int64_t pid = (pos.position_id > 0) ? pos.position_id : pos.ticket;
            const bool ok = broker_.close_position(
                route.follower_account, pid, pos.symbol, pos.magic, close_vol);

            ReplicationOutcome out;
            out.follower_account = route.follower_account;
            out.mapped_symbol = mapped_sym;
            out.target_volume = (close_vol <= 0.0) ? pos.volume : close_vol;
            out.accepted = ok;
            out.detail = ok ? "UNWIND_OK" : "UNWIND_FAILED";
            outcomes.push_back(std::move(out));
        }
    }
    return outcomes;
}

}  // namespace cpp_terminal::execution
