#pragma once

#include "bridge/broker_adapter.hpp"
#include "bridge/session_registry.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/symbol_spec_cache.hpp"

#include <memory>

namespace cpp_terminal::bridge {

// Adattatore Live/Demo che inoltra i comandi delle strategie a OrderManager/Reconciler/MarketDataStore
class LiveBrokerAdapter final : public IBrokerAdapter {
public:
    LiveBrokerAdapter(
        execution::OrderManager& orders,
        const execution::Reconciler& reconciler,
        std::shared_ptr<SessionRegistry> registry,
        std::shared_ptr<market::SymbolSpecCache> spec_cache,
        std::shared_ptr<market::MarketDataStore> market_data);

    [[nodiscard]] execution::SubmitResult submit_order(const risk::OrderIntent& intent) override;

    bool modify_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double new_sl,
        double new_tp) override;

    bool close_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double volume) override;

    bool cancel_order(
        const core::AccountKey& key,
        std::int64_t order_ticket,
        std::int64_t magic) override;

    [[nodiscard]] std::vector<protocol::OpenPositionInfo> open_positions(
        const core::AccountKey& key) const override;

    [[nodiscard]] std::vector<protocol::PendingOrderInfo> pending_orders(
        const core::AccountKey& key) const override;

    [[nodiscard]] std::optional<AccountSessionSnapshot> account_snapshot(
        const core::AccountKey& key) const override;

    [[nodiscard]] std::optional<market::SymbolSpec> symbol_spec(
        const core::AccountKey& key,
        const std::string& symbol) const override;

    [[nodiscard]] std::optional<protocol::TickMsg> latest_tick(
        const core::AccountKey& key,
        const std::string& symbol) const override;

    [[nodiscard]] std::vector<market::Bar> bars(
        const core::AccountKey& key,
        const std::string& symbol,
        market::Timeframe tf) const override;

private:
    execution::OrderManager& orders_;
    const execution::Reconciler& reconciler_;
    std::shared_ptr<SessionRegistry> registry_;
    std::shared_ptr<market::SymbolSpecCache> spec_cache_;
    std::shared_ptr<market::MarketDataStore> market_data_;
};

}  // namespace cpp_terminal::bridge
