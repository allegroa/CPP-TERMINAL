#pragma once

#include "core/types.hpp"
#include "storage/sqlite_db.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::storage {

struct OrderRecord {
    core::ClientOrderId client_order_id = 0u;
    core::AccountId account_id = 0;
    core::StrategyId strategy_id = 1u;
    std::int64_t magic = 0;
    std::string symbol;
    std::string side;
    std::string type;
    double volume_req = 0.0;
    double volume_filled = 0.0;
    double price_req = 0.0;
    double price_fill = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    std::string state = "CREATED";
    std::int32_t retcode = 0;
    std::int64_t order_ticket = 0;
    std::int64_t position_id = 0;
    std::uint64_t epoch = 1u;
    std::uint32_t last_req_id = 0u;
    core::TimestampUs t_signal_us = 0;
    core::TimestampUs t_risk_ok_us = 0;
    core::TimestampUs t_tcp_send_us = 0;
    core::TimestampUs t_cmd_ack_us = 0;
    core::TimestampUs t_mt5_ack_us = 0;
    core::TimestampUs t_fill_us = 0;
    core::TimestampMs ts_srv_msc = 0;
    double slippage_pts = 0.0;
    double spread_at_entry_pts = 0.0;
};

struct OrderEventRecord {
    std::int64_t id = 0;
    core::ClientOrderId client_order_id = 0u;
    core::TimestampUs ts_mono_us = 0;
    core::TimestampMs ts_srv_msc = 0;
    std::string from_state;
    std::string to_state;
    std::string detail;
};

// Journal critico su journal.db (WAL, foreign_keys=ON, synchronous=FULL)
class IntentJournal final {
public:
    void open(const std::filesystem::path& db_path);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept;

    // Allocatore client_order_id persistente con salto +1000 al riavvio
    core::ClientOrderId allocate_coid();

    // Epoch monotonica incrementata a ogni avvio dell'engine
    std::uint64_t next_epoch();
    [[nodiscard]] std::uint64_t current_epoch();

    // Stato Kill Switch persistente tra riavvii (latched)
    [[nodiscard]] bool is_kill_switch_latched();
    void set_kill_switch_latched(bool latched);

    // Gestione anagrafica account (FK per tabella orders)
    core::AccountId upsert_account(
        const core::AccountKey& key,
        const std::string& currency,
        core::TradeMode trade_mode,
        core::MarginMode margin_mode);

    // Transizioni durevoli ordini ed eventi
    void insert_order_intent(const OrderRecord& order);
    void update_order_state(
        core::ClientOrderId coid,
        const std::string& new_state,
        std::int32_t retcode,
        std::int64_t order_ticket,
        std::int64_t position_id,
        double volume_filled,
        double price_fill,
        core::TimestampUs ts_mono_us,
        core::TimestampMs ts_srv_msc,
        const std::string& detail);
    void append_order_event(
        core::ClientOrderId coid,
        core::TimestampUs ts_mono_us,
        core::TimestampMs ts_srv_msc,
        const std::string& from_state,
        const std::string& to_state,
        const std::string& detail);

    [[nodiscard]] std::optional<OrderRecord> load_order(core::ClientOrderId coid);
    [[nodiscard]] std::vector<OrderEventRecord> load_order_events(core::ClientOrderId coid);
    [[nodiscard]] std::vector<OrderRecord> load_open_orders();

    void backup_to(const std::filesystem::path& dest_path);

    // Accessori diagnostici per verifiche PRAGMA nei test M2
    [[nodiscard]] std::string synchronous_mode();
    [[nodiscard]] std::string journal_mode();
    [[nodiscard]] bool foreign_keys_enabled();
    [[nodiscard]] int schema_version();

private:
    void run_migrations_locked();
    void init_coid_high_water_locked();
    [[nodiscard]] std::optional<std::string> get_engine_state_locked(const std::string& key);
    void set_engine_state_locked(const std::string& key, const std::string& value);

    mutable std::mutex mutex_;
    SqliteDb db_;
    core::ClientOrderId next_coid_ = 1u;
};

}  // namespace cpp_terminal::storage

namespace bot26::storage {

class IntentJournalMigrations {
public:
    static constexpr std::string_view kCreateSchedulerLeasesSql =
        "CREATE TABLE IF NOT EXISTS scheduler_leases ("
        "  pool_id TEXT NOT NULL,"
        "  strategy_id INTEGER NOT NULL,"
        "  slot_index INTEGER NOT NULL,"
        "  state TEXT NOT NULL,"
        "  client_order_id INTEGER NOT NULL,"
        "  position_id INTEGER NOT NULL,"
        "  reserved_margin_est REAL NOT NULL,"
        "  allocated_capital_eur REAL NOT NULL,"
        "  updated_ts_msc INTEGER NOT NULL,"
        "  PRIMARY KEY(pool_id, strategy_id)"
        ");";

    static constexpr std::string_view kCreateAgentCapitalSql =
        "CREATE TABLE IF NOT EXISTS agent_capital ("
        "  pool_id TEXT NOT NULL,"
        "  strategy_id INTEGER NOT NULL,"
        "  capital_eur REAL NOT NULL,"
        "  net_pnl_cum REAL NOT NULL,"
        "  last_update_ts_msc INTEGER NOT NULL,"
        "  last_deal_id INTEGER NOT NULL,"
        "  PRIMARY KEY(pool_id, strategy_id)"
        ");";

    static constexpr std::string_view kCreateAgentLifecycleSql =
        "CREATE TABLE IF NOT EXISTS agent_lifecycle ("
        "  strategy_id INTEGER PRIMARY KEY,"
        "  pool_mode TEXT NOT NULL,"
        "  maturity_state TEXT NOT NULL,"
        "  promoted_at_msc INTEGER NOT NULL,"
        "  quarantine_reason TEXT NOT NULL,"
        "  params_hash TEXT NOT NULL"
        ");";

    [[nodiscard]] static std::vector<std::string_view> get_all_s1_migration_statements() noexcept {
        return {
            kCreateSchedulerLeasesSql,
            kCreateAgentCapitalSql,
            kCreateAgentLifecycleSql
        };
    }
};

} // namespace bot26::storage

namespace cpp_terminal::storage {
using IntentJournalMigrations = bot26::storage::IntentJournalMigrations;
}
