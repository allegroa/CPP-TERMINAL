#include "bridge/live_broker_adapter.hpp"

#include <utility>

namespace cpp_terminal::bridge {

LiveBrokerAdapter::LiveBrokerAdapter(
    execution::OrderManager& orders,
    const execution::Reconciler& reconciler,
    std::shared_ptr<SessionRegistry> registry,
    std::shared_ptr<market::SymbolSpecCache> spec_cache,
    std::shared_ptr<market::MarketDataStore> market_data)
    : orders_(orders),
      reconciler_(reconciler),
      registry_(std::move(registry)),
      spec_cache_(std::move(spec_cache)),
      market_data_(std::move(market_data)) {}

execution::SubmitResult LiveBrokerAdapter::submit_order(const risk::OrderIntent& intent) {
    return orders_.submit_order(intent);
}

bool LiveBrokerAdapter::modify_position(
    const core::AccountKey& key,
    std::int64_t position_id,
    const std::string& symbol,
    std::int64_t magic,
    double new_sl,
    double new_tp) {
    return orders_.modify_position(key, position_id, symbol, magic, new_sl, new_tp);
}

bool LiveBrokerAdapter::close_position(
    const core::AccountKey& key,
    std::int64_t position_id,
    const std::string& symbol,
    std::int64_t magic,
    double volume) {
    return orders_.close_position(key, position_id, symbol, magic, volume);
}

bool LiveBrokerAdapter::cancel_order(
    const core::AccountKey& key,
    std::int64_t order_ticket,
    std::int64_t magic) {
    return orders_.cancel_order(key, order_ticket, magic);
}

std::vector<protocol::OpenPositionInfo> LiveBrokerAdapter::open_positions(
    const core::AccountKey& key) const {
    return reconciler_.cached_positions(key);
}

std::vector<protocol::PendingOrderInfo> LiveBrokerAdapter::pending_orders(
    const core::AccountKey& key) const {
    return reconciler_.cached_pendings(key);
}

std::optional<AccountSessionSnapshot> LiveBrokerAdapter::account_snapshot(
    const core::AccountKey& key) const {
    if (!registry_) {
        return std::nullopt;
    }
    return registry_->find_account(key);
}

std::optional<market::SymbolSpec> LiveBrokerAdapter::symbol_spec(
    const core::AccountKey& key,
    const std::string& symbol) const {
    if (!spec_cache_) {
        return std::nullopt;
    }
    return spec_cache_->get(key, symbol);
}

std::optional<protocol::TickMsg> LiveBrokerAdapter::latest_tick(
    const core::AccountKey& key,
    const std::string& symbol) const {
    if (market_data_) {
        if (auto tk = market_data_->latest_tick(key, symbol); tk.has_value()) {
            return tk;
        }
    }
    if (registry_) {
        if (const auto snap = registry_->find_account(key); snap.has_value()) {
            if (const auto it = snap->latest_ticks.find(symbol); it != snap->latest_ticks.end()) {
                return it->second;
            }
        }
    }
    return std::nullopt;
}

std::vector<market::Bar> LiveBrokerAdapter::bars(
    const core::AccountKey& key,
    const std::string& symbol,
    market::Timeframe tf) const {
    if (!market_data_) {
        return {};
    }
    return market_data_->bars(key, symbol, tf, true);
}

}  // namespace cpp_terminal::bridge
