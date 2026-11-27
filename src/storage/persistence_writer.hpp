#pragma once

#include "core/types.hpp"
#include "market/market_types.hpp"
#include "storage/sqlite_db.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <variant>

namespace cpp_terminal::storage {

struct DealRecord {
    std::int64_t ticket = 0;
    core::AccountId account_id = 0;
    std::int64_t order_ticket = 0;
    std::int64_t position_id = 0;
    std::string entry;   // IN | OUT | INOUT | OUT_BY
    std::string reason;
    double volume = 0.0;
    double price = 0.0;
    double profit = 0.0;
    double commission = 0.0;
    double swap = 0.0;
    double fee = 0.0;
    core::TimestampMs time_msc = 0;
    std::int64_t magic = 0;
    std::string comment;
};

struct PositionSnapshotRecord {
    core::TimestampUs ts_mono_us = 0;
    std::string account_key;
    std::int64_t position_id = 0;
    std::string symbol;
    std::string side;
    double volume = 0.0;
    double price_open = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    double profit = 0.0;
    double swap = 0.0;
    double balance = 0.0;
    double equity = 0.0;
    double margin = 0.0;
    double free_margin = 0.0;
    double margin_level = 0.0;
};

struct RiskEventRecord {
    core::TimestampUs ts_mono_us = 0;
    std::string account_key;
    core::StrategyId strategy_id = 0u;
    std::string symbol;
    std::string rule;
    std::string reason;
    std::string severity = "WARN";
};

struct SymbolSpecRecord {
    std::string account_key;
    market::SymbolSpec spec;
};

struct ClockSyncRecord {
    core::TimestampUs ts_mono_us = 0;
    std::string account_key;
    core::TimestampUs rtt_p50_us = 0;
    core::TimestampUs rtt_p99_us = 0;
    std::int64_t offset_ms = 0;
    std::int64_t ping_last_us = 0;
    bool terminal_connected = false;
};

struct LatencyMetricRecord {
    core::TimestampUs ts_mono_us = 0;
    std::string account_key;
    std::string stage;
    core::TimestampUs value_us = 0;
    core::TimestampUs p50_us = 0;
    core::TimestampUs p99_us = 0;
};

struct AlertOutboxRecord {
    core::TimestampMs created_ms = 0;
    std::string alert_key;
    std::string severity = "WARN";
    std::string payload_json = "{}";
    std::string status = "PENDING";
    std::int32_t retry_count = 0;
    std::string last_error;
};

// Writer asincrono su thread dedicato per telemetry.db (WAL, synchronous=NORMAL, batch non bloccanti)
class PersistenceWriter final {
public:
    explicit PersistenceWriter(std::size_t max_queue_size = 16384u);
    ~PersistenceWriter();

    PersistenceWriter(const PersistenceWriter&) = delete;
    PersistenceWriter& operator=(const PersistenceWriter&) = delete;

    void start(const std::filesystem::path& db_path);
    void stop();
    void flush();

    bool enqueue_deal(DealRecord rec);
    bool enqueue_position_snapshot(PositionSnapshotRecord rec);
    bool enqueue_risk_event(RiskEventRecord rec);
    bool enqueue_symbol_spec(SymbolSpecRecord rec);
    bool enqueue_clock_sync(ClockSyncRecord rec);
    bool enqueue_latency_metric(LatencyMetricRecord rec);
    bool enqueue_alert_outbox(AlertOutboxRecord rec);

    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t written_count() const noexcept { return written_count_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t dropped_count() const noexcept { return dropped_count_.load(std::memory_order_acquire); }

    void backup_to(const std::filesystem::path& dest_path);

    // Diagnostica per verifiche unit test M2
    [[nodiscard]] std::string synchronous_mode();
    [[nodiscard]] std::string journal_mode();
    [[nodiscard]] std::int64_t count_rows(const std::string& table_name);

private:
    using TelemetryTask = std::variant<
        DealRecord,
        PositionSnapshotRecord,
        RiskEventRecord,
        SymbolSpecRecord,
        ClockSyncRecord,
        LatencyMetricRecord,
        AlertOutboxRecord>;

    bool enqueue_item(TelemetryTask item);
    void run_migrations_locked();
    void worker_loop();
    void write_batch_locked(const std::vector<TelemetryTask>& batch);

    std::size_t max_queue_size_ = 16384u;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> written_count_{0u};
    std::atomic<std::uint64_t> dropped_count_{0u};

    mutable std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::condition_variable flush_cv_;
    std::deque<TelemetryTask> queue_;
    bool stop_requested_ = false;
    bool writing_batch_ = false;

    mutable std::mutex db_mutex_;
    SqliteDb db_;
    std::thread worker_;
};

}  // namespace cpp_terminal::storage

namespace bot26::storage {

class PersistenceWriterMigrations {
public:
    static constexpr std::string_view kCreateBotActivitySegmentsSql =
        "CREATE TABLE IF NOT EXISTS bot_activity_segments ("
        "  segment_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  pool_id TEXT NOT NULL,"
        "  strategy_id INTEGER NOT NULL,"
        "  account_id INTEGER NOT NULL,"
        "  symbol TEXT NOT NULL,"
        "  side TEXT NOT NULL,"
        "  open_ts_msc INTEGER NOT NULL,"
        "  close_ts_msc INTEGER NOT NULL,"
        "  volume REAL NOT NULL,"
        "  entry_price REAL NOT NULL,"
        "  exit_price REAL NOT NULL,"
        "  gross_pnl REAL NOT NULL,"
        "  commission REAL NOT NULL,"
        "  swap REAL NOT NULL,"
        "  net_pnl REAL NOT NULL,"
        "  capital_at_open_eur REAL NOT NULL,"
        "  close_reason TEXT NOT NULL,"
        "  is_open INTEGER NOT NULL"
        ");";

    static constexpr std::string_view kCreateSegmentsTimeIndexSql =
        "CREATE INDEX IF NOT EXISTS idx_segments_time ON bot_activity_segments(open_ts_msc, close_ts_msc);";

    static constexpr std::string_view kCreateSchedulerEventsSql =
        "CREATE TABLE IF NOT EXISTS scheduler_events ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  ts_msc INTEGER NOT NULL,"
        "  pool_id TEXT NOT NULL,"
        "  strategy_id INTEGER NOT NULL,"
        "  from_state TEXT NOT NULL,"
        "  to_state TEXT NOT NULL,"
        "  allocated_capital_eur REAL NOT NULL,"
        "  capital_cap_eur REAL NOT NULL,"
        "  active_slots INTEGER NOT NULL,"
        "  detail TEXT NOT NULL"
        ");";

    static constexpr std::string_view kCreateCcyExposureSamplesSql =
        "CREATE TABLE IF NOT EXISTS ccy_exposure_samples ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  ts_msc INTEGER NOT NULL,"
        "  pool_id TEXT NOT NULL,"
        "  ccy TEXT NOT NULL,"
        "  direction TEXT NOT NULL,"
        "  allocated_eur REAL NOT NULL"
        ");";

    static constexpr std::string_view kCreateSentimentSnapshotsSql =
        "CREATE TABLE IF NOT EXISTS sentiment_snapshots ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  scope TEXT NOT NULL,"
        "  score REAL NOT NULL,"
        "  confidence REAL NOT NULL,"
        "  ts_msc INTEGER NOT NULL,"
        "  model_version TEXT NOT NULL,"
        "  source TEXT NOT NULL,"
        "  ttl_ms INTEGER NOT NULL"
        ");";

    static constexpr std::string_view kCreateClusterEventsSql =
        "CREATE TABLE IF NOT EXISTS cluster_events ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  ts_msc INTEGER NOT NULL,"
        "  node_id TEXT NOT NULL,"
        "  event_type TEXT NOT NULL,"
        "  latency_us INTEGER NOT NULL,"
        "  detail TEXT NOT NULL"
        ");";

    [[nodiscard]] static std::vector<std::string_view> get_all_s1_migration_statements() noexcept {
        return {
            kCreateBotActivitySegmentsSql,
            kCreateSegmentsTimeIndexSql,
            kCreateSchedulerEventsSql,
            kCreateCcyExposureSamplesSql,
            kCreateSentimentSnapshotsSql,
            kCreateClusterEventsSql
        };
    }
};

} // namespace bot26::storage

namespace cpp_terminal::storage {
using PersistenceWriterMigrations = bot26::storage::PersistenceWriterMigrations;
}
