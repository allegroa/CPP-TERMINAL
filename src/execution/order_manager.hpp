#pragma once

#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/types.hpp"
#include "execution/order_types.hpp"
#include "market/market_data_store.hpp"
#include "market/symbol_spec_cache.hpp"
#include "protocol/messages.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::execution {

struct ManagedOrder {
    core::AccountKey account_key;
    core::AccountId account_id = 0;
    core::ClientOrderId client_order_id = 0u;
    core::StrategyId strategy_id = 1u;
    std::int64_t magic = 0;
    std::string symbol;
    std::string side;
    std::string type;
    std::string filling = "IOC";
    std::string comment;
    double volume_req = 0.0;
    double volume_filled = 0.0;
    double price_req = 0.0;
    double price_fill = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    double spread_at_entry_pts = 0.0;
    std::int32_t deviation_pts = 20;
    std::int32_t ttl_ms = 5000;
    std::uint64_t epoch = 1u;
    std::uint32_t last_req_id = 0u;
    std::int32_t retcode = 0;
    std::int64_t order_ticket = 0;
    std::int64_t deal_ticket = 0;
    std::int64_t position_id = 0;
    std::int64_t mt5_request_id = 0;
    bool cmd_acked = false;
    std::int32_t transport_retries = 0;
    std::int32_t transient_retries = 0;
    OrderState state = OrderState::Created;
    core::TimestampUs t_signal_us = 0;
    core::TimestampUs t_risk_ok_us = 0;
    core::TimestampUs t_tcp_send_us = 0;
    core::TimestampUs t_cmd_ack_us = 0;
    core::TimestampUs t_mt5_ack_us = 0;
    core::TimestampUs t_fill_us = 0;
    core::TimestampMs ts_srv_msc = 0;
    std::string err_msg;
};

struct SubmitResult {
    bool accepted = false;
    core::ClientOrderId client_order_id = 0u;
    risk::RiskDecision risk_decision;
    OrderState initial_state = OrderState::Rejected;
};

// Gestore esecuzione idempotente 2-fasi, retry anti-duplicato e Kill Switch HARD latched
class OrderManager final {
public:
    OrderManager(
        const core::IClock& clock,
        bridge::Mt5TcpServer& server,
        risk::RiskManager& risk,
        storage::IntentJournal& journal,
        storage::PersistenceWriter& persistence,
        std::shared_ptr<market::SymbolSpecCache> spec_cache,
        std::shared_ptr<market::MarketDataStore> market_data);

    // Ripristina stato latched ed eventuali ordini aperti da journal.db al bootstrap
    void load_state_from_journal();

    void set_command_timeout_ms(std::int32_t timeout_ms) noexcept { command_timeout_ms_ = timeout_ms; }

    // Valuta RiskManager 17-check, alloca COID su journal(FULL) e invia PLACE_ORDER asincrono
    [[nodiscard]] SubmitResult submit_order(
        const risk::OrderIntent& intent,
        const risk::BrokerPrecheckData& precheck = {},
        bool manual_trading_allowed = true);

    // Gestori eventi asincroni provenienti dal bridge MT5
    void on_cmd_ack(const core::AccountKey& account, const protocol::CmdAckMsg& ack);
    void on_trade_event(const core::AccountKey& account, const protocol::TradeEventMsg& ev);

    // Interrogazione stato puntuale per ordini UNKNOWN sul ring dedup binario dell'EA
    void query_cmd_status(core::ClientOrderId coid);

    // Aggiornamento stato comandato dal Reconciler (match diretto o fuzzy)
    void reconcile_order_from_broker(
        core::ClientOrderId coid,
        OrderState resolved_state,
        std::int64_t order_ticket,
        std::int64_t position_id,
        double volume_filled,
        double price_fill,
        const std::string& detail);

    // Kill Switch HARD latched su journal.db: chiude solo posizioni/ordini con namespace 0x40000000
    void trigger_kill_switch_hard(const std::string& reason);
    void reset_kill_switch();

    // Pausa globale e toggle trading manuale per singolo account (GUI M4)
    void set_global_paused(bool paused) noexcept;
    [[nodiscard]] bool is_global_paused() const noexcept;
    void set_account_manual_trading(const core::AccountKey& key, bool allowed);
    [[nodiscard]] bool is_account_manual_trading_allowed(const core::AccountKey& key) const;
    [[nodiscard]] std::map<core::AccountKey, bool> account_manual_trading_map() const;

    // Gestione sicura posizioni/ordini gestiti (rifiuta magic esterni a 0x40000000) + Pre-Check broker
    bool modify_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double new_sl,
        double new_tp,
        std::function<void(const protocol::CmdReplyMsg&)> on_reply = nullptr);

    bool close_position(
        const core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double volume,
        std::function<void(const protocol::CmdReplyMsg&)> on_reply = nullptr);

    bool cancel_order(
        const core::AccountKey& key,
        std::int64_t order_ticket,
        std::int64_t magic,
        std::function<void(const protocol::CmdReplyMsg&)> on_reply = nullptr);

    void request_order_precheck(
        const risk::OrderIntent& intent,
        std::function<void(const risk::BrokerPrecheckData&)> on_done);

    [[nodiscard]] bool is_kill_switch_latched() const noexcept;
    [[nodiscard]] std::optional<ManagedOrder> get_order(core::ClientOrderId coid) const;
    [[nodiscard]] std::vector<ManagedOrder> all_orders() const;
    [[nodiscard]] std::vector<ManagedOrder> unknown_orders_for(const core::AccountKey& key) const;
    [[nodiscard]] std::int32_t inflight_count(const core::AccountKey& key) const;

private:
    void dispatch_place_order(core::ClientOrderId coid, bool is_retry);
    void on_cmd_reply(core::ClientOrderId coid, std::uint32_t req_id, const protocol::CmdReplyMsg& reply);
    void persist_transition_locked(ManagedOrder& order, OrderState new_state, const std::string& detail);
    void emit_execution_jsonl(const ManagedOrder& order, const char* event_name, const std::string& detail) const;
    [[nodiscard]] std::string resolve_filling_str(const std::optional<market::SymbolSpec>& spec) const;

    const core::IClock& clock_;
    bridge::Mt5TcpServer& server_;
    risk::RiskManager& risk_;
    storage::IntentJournal& journal_;
    storage::PersistenceWriter& persistence_;
    std::shared_ptr<market::SymbolSpecCache> spec_cache_;
    std::shared_ptr<market::MarketDataStore> market_data_;
    std::int32_t command_timeout_ms_ = 3000;
    std::atomic<bool> global_paused_{false};

    mutable std::mutex mutex_;
    std::map<core::ClientOrderId, ManagedOrder> orders_;
    std::map<core::AccountKey, bool> account_manual_trading_;
    std::map<std::int64_t, core::ClientOrderId> magic_to_coid_;
    std::map<std::int64_t, core::ClientOrderId> mt5_req_to_coid_;
    std::map<std::int64_t, core::ClientOrderId> ticket_to_coid_;
    std::map<std::int64_t, core::ClientOrderId> pos_to_coid_;
};

}  // namespace cpp_terminal::execution
