#pragma once

#include "bridge/session_registry.hpp"
#include "core/types.hpp"
#include "execution/order_manager.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"
#include "risk/risk_manager.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::bridge {

// Interfaccia unificata tra esecuzione Live/Demo e Replay deterministico L0-L2 (100% Qt-free)
class IBrokerAdapter {
public:
    virtual ~IBrokerAdapter() = default;

    [[nodiscard]] virtual execution::SubmitResult submit_order(const risk::OrderIntent& intent) = 0;

    virtual bool modify_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double new_sl,
        double new_tp) = 0;

    virtual bool close_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double volume) = 0;

    virtual bool cancel_order(
        const core::AccountKey& key,
        std::int64_t order_ticket,
        std::int64_t magic) = 0;

    [[nodiscard]] virtual std::vector<protocol::OpenPositionInfo> open_positions(
        const core::AccountKey& key) const = 0;

    [[nodiscard]] virtual std::vector<protocol::PendingOrderInfo> pending_orders(
        const core::AccountKey& key) const = 0;

    [[nodiscard]] virtual std::optional<AccountSessionSnapshot> account_snapshot(
        const core::AccountKey& key) const = 0;

    [[nodiscard]] virtual std::optional<market::SymbolSpec> symbol_spec(
        const core::AccountKey& key,
        const std::string& symbol) const = 0;

    [[nodiscard]] virtual std::optional<protocol::TickMsg> latest_tick(
        const core::AccountKey& key,
        const std::string& symbol) const = 0;

    [[nodiscard]] virtual std::vector<market::Bar> bars(
        const core::AccountKey& key,
        const std::string& symbol,
        market::Timeframe tf) const = 0;
};

}  // namespace cpp_terminal::bridge
