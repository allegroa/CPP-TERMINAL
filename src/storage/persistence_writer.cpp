#include "storage/persistence_writer.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cpp_terminal::storage {

namespace {

std::int64_t now_wall_ms() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

}  // namespace

PersistenceWriter::PersistenceWriter(std::size_t max_queue_size)
    : max_queue_size_(max_queue_size > 0u ? max_queue_size : 1u) {}

PersistenceWriter::~PersistenceWriter() {
    stop();
}

void PersistenceWriter::start(const std::filesystem::path& db_path) {
    stop();

    {
        std::lock_guard<std::mutex> db_lock(db_mutex_);
        db_.open(db_path, false);  // synchronous=NORMAL secondo specifica
        run_migrations_locked();
    }

    {
        std::lock_guard<std::mutex> q_lock(queue_mutex_);
        queue_.clear();
        stop_requested_ = false;
        writing_batch_ = false;
    }

    written_count_.store(0u, std::memory_order_release);
    dropped_count_.store(0u, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    worker_ = std::thread([this]() { worker_loop(); });
}

void PersistenceWriter::stop() {
    if (!running_.load(std::memory_order_acquire) && !worker_.joinable()) {
        std::lock_guard<std::mutex> db_lock(db_mutex_);
        db_.close();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        stop_requested_ = true;
    }
    queue_cv_.notify_all();

    if (worker_.joinable()) {
        worker_.join();
    }

    running_.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> db_lock(db_mutex_);
    db_.close();
}

void PersistenceWriter::flush() {
    if (!running_.load(std::memory_order_acquire)) {
        return;
    }
    std::unique_lock<std::mutex> lock(queue_mutex_);
    queue_cv_.notify_all();
    flush_cv_.wait(lock, [this]() {
        return (queue_.empty() && !writing_batch_) || !running_.load(std::memory_order_acquire);
    });
}

bool PersistenceWriter::enqueue_item(TelemetryTask item) {
    if (!running_.load(std::memory_order_acquire)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        if (stop_requested_) {
            return false;
        }
        if (queue_.size() >= max_queue_size_) {
            dropped_count_.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        queue_.push_back(std::move(item));
    }
    queue_cv_.notify_one();
    return true;
}

bool PersistenceWriter::enqueue_deal(DealRecord rec) { return enqueue_item(std::move(rec)); }
bool PersistenceWriter::enqueue_position_snapshot(PositionSnapshotRecord rec) { return enqueue_item(std::move(rec)); }
bool PersistenceWriter::enqueue_risk_event(RiskEventRecord rec) { return enqueue_item(std::move(rec)); }
bool PersistenceWriter::enqueue_symbol_spec(SymbolSpecRecord rec) { return enqueue_item(std::move(rec)); }
bool PersistenceWriter::enqueue_clock_sync(ClockSyncRecord rec) { return enqueue_item(std::move(rec)); }
bool PersistenceWriter::enqueue_latency_metric(LatencyMetricRecord rec) { return enqueue_item(std::move(rec)); }
bool PersistenceWriter::enqueue_alert_outbox(AlertOutboxRecord rec) { return enqueue_item(std::move(rec)); }

void PersistenceWriter::run_migrations_locked() {
    if (db_.user_version() >= 1) {
        return;
    }

    db_.exec("BEGIN IMMEDIATE;");
    try {
        db_.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS schema_migrations (
                version INTEGER PRIMARY KEY,
                applied_at_ms INTEGER NOT NULL,
                description TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS deals (
                ticket INTEGER PRIMARY KEY,
                account_id INTEGER NOT NULL,
                order_ticket INTEGER NOT NULL,
                position_id INTEGER NOT NULL,
                entry TEXT NOT NULL,
                reason TEXT NOT NULL,
                volume REAL NOT NULL,
                price REAL NOT NULL,
                profit REAL NOT NULL,
                commission REAL NOT NULL,
                swap REAL NOT NULL,
                fee REAL NOT NULL,
                time_msc INTEGER NOT NULL,
                magic INTEGER NOT NULL,
                comment TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS positions_snapshot (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                ts_mono_us INTEGER NOT NULL,
                account_key TEXT NOT NULL,
                position_id INTEGER NOT NULL,
                symbol TEXT NOT NULL,
                side TEXT NOT NULL,
                volume REAL NOT NULL,
                price_open REAL NOT NULL,
                sl REAL NOT NULL,
                tp REAL NOT NULL,
                profit REAL NOT NULL,
                swap REAL NOT NULL,
                balance REAL NOT NULL,
                equity REAL NOT NULL,
                margin REAL NOT NULL,
                free_margin REAL NOT NULL,
                margin_level REAL NOT NULL
            );

            CREATE TABLE IF NOT EXISTS risk_events (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                ts_mono_us INTEGER NOT NULL,
                account_key TEXT NOT NULL,
                strategy_id INTEGER NOT NULL,
                symbol TEXT NOT NULL,
                rule TEXT NOT NULL,
                reason TEXT NOT NULL,
                severity TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS symbol_specs (
                account_key TEXT NOT NULL,
                symbol TEXT NOT NULL,
                digits INTEGER NOT NULL,
                point REAL NOT NULL,
                tick_size REAL NOT NULL,
                tick_value REAL NOT NULL,
                contract_size REAL NOT NULL,
                volume_min REAL NOT NULL,
                volume_max REAL NOT NULL,
                volume_step REAL NOT NULL,
                stops_level INTEGER NOT NULL,
                freeze_level INTEGER NOT NULL,
                filling_mode INTEGER NOT NULL,
                trade_mode INTEGER NOT NULL,
                updated_at_msc INTEGER NOT NULL,
                PRIMARY KEY(account_key, symbol)
            );

            CREATE TABLE IF NOT EXISTS clock_sync (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                ts_mono_us INTEGER NOT NULL,
                account_key TEXT NOT NULL,
                rtt_p50_us INTEGER NOT NULL,
                rtt_p99_us INTEGER NOT NULL,
                offset_ms INTEGER NOT NULL,
                ping_last_us INTEGER NOT NULL,
                terminal_connected INTEGER NOT NULL
            );

            CREATE TABLE IF NOT EXISTS latency_metrics (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                ts_mono_us INTEGER NOT NULL,
                account_key TEXT NOT NULL,
                stage TEXT NOT NULL,
                value_us INTEGER NOT NULL,
                p50_us INTEGER NOT NULL,
                p99_us INTEGER NOT NULL
            );

            CREATE TABLE IF NOT EXISTS alerts_outbox (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                created_ms INTEGER NOT NULL,
                alert_key TEXT NOT NULL,
                severity TEXT NOT NULL,
                payload_json TEXT NOT NULL,
                status TEXT NOT NULL,
                retry_count INTEGER NOT NULL,
                last_error TEXT NOT NULL
            );
        )SQL");

        auto st = db_.prepare(
            "INSERT OR IGNORE INTO schema_migrations(version, applied_at_ms, description) "
            "VALUES(1, ?1, ?2);");
        st.bind_int64(1, now_wall_ms());
        st.bind_text(2, "Schema iniziale M2 telemetry.db");
        (void)st.step_row();

        db_.set_user_version(1);
        db_.exec("COMMIT;");
    } catch (...) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
        throw;
    }
}

void PersistenceWriter::worker_loop() {
    std::vector<TelemetryTask> batch;
    batch.reserve(256u);

    for (;;) {
        batch.clear();
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait_for(lock, std::chrono::milliseconds(100), [this]() {
                return !queue_.empty() || stop_requested_;
            });

            if (queue_.empty() && stop_requested_) {
                writing_batch_ = false;
                flush_cv_.notify_all();
                break;
            }

            while (!queue_.empty() && batch.size() < 256u) {
                batch.push_back(std::move(queue_.front()));
                queue_.pop_front();
            }
            if (!batch.empty()) {
                writing_batch_ = true;
            }
        }

        if (!batch.empty()) {
            try {
                std::lock_guard<std::mutex> db_lock(db_mutex_);
                if (db_.is_open()) {
                    write_batch_locked(batch);
                    written_count_.fetch_add(batch.size(), std::memory_order_release);
                }
            } catch (const std::exception& ex) {
                spdlog::warn("PersistenceWriter batch fallito ({} record): {}", batch.size(), ex.what());
            }

            {
                std::lock_guard<std::mutex> lock(queue_mutex_);
                writing_batch_ = false;
                if (queue_.empty()) {
                    flush_cv_.notify_all();
                }
            }
        }
    }
}

void PersistenceWriter::write_batch_locked(const std::vector<TelemetryTask>& batch) {
    db_.exec("BEGIN IMMEDIATE;");
    try {
        for (const auto& item : batch) {
            std::visit(
                [this](const auto& rec) {
                    using T = std::decay_t<decltype(rec)>;
                    if constexpr (std::is_same_v<T, DealRecord>) {
                        auto st = db_.prepare(
                            "INSERT OR REPLACE INTO deals("
                            "ticket, account_id, order_ticket, position_id, entry, reason, "
                            "volume, price, profit, commission, swap, fee, time_msc, magic, comment) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15);");
                        st.bind_int64(1, rec.ticket);
                        st.bind_int64(2, rec.account_id);
                        st.bind_int64(3, rec.order_ticket);
                        st.bind_int64(4, rec.position_id);
                        st.bind_text(5, rec.entry);
                        st.bind_text(6, rec.reason);
                        st.bind_double(7, rec.volume);
                        st.bind_double(8, rec.price);
                        st.bind_double(9, rec.profit);
                        st.bind_double(10, rec.commission);
                        st.bind_double(11, rec.swap);
                        st.bind_double(12, rec.fee);
                        st.bind_int64(13, rec.time_msc);
                        st.bind_int64(14, rec.magic);
                        st.bind_text(15, rec.comment);
                        (void)st.step_row();
                    } else if constexpr (std::is_same_v<T, PositionSnapshotRecord>) {
                        auto st = db_.prepare(
                            "INSERT INTO positions_snapshot("
                            "ts_mono_us, account_key, position_id, symbol, side, volume, "
                            "price_open, sl, tp, profit, swap, balance, equity, margin, "
                            "free_margin, margin_level) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16);");
                        st.bind_int64(1, rec.ts_mono_us);
                        st.bind_text(2, rec.account_key);
                        st.bind_int64(3, rec.position_id);
                        st.bind_text(4, rec.symbol);
                        st.bind_text(5, rec.side);
                        st.bind_double(6, rec.volume);
                        st.bind_double(7, rec.price_open);
                        st.bind_double(8, rec.sl);
                        st.bind_double(9, rec.tp);
                        st.bind_double(10, rec.profit);
                        st.bind_double(11, rec.swap);
                        st.bind_double(12, rec.balance);
                        st.bind_double(13, rec.equity);
                        st.bind_double(14, rec.margin);
                        st.bind_double(15, rec.free_margin);
                        st.bind_double(16, rec.margin_level);
                        (void)st.step_row();
                    } else if constexpr (std::is_same_v<T, RiskEventRecord>) {
                        auto st = db_.prepare(
                            "INSERT INTO risk_events("
                            "ts_mono_us, account_key, strategy_id, symbol, rule, reason, severity) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7);");
                        st.bind_int64(1, rec.ts_mono_us);
                        st.bind_text(2, rec.account_key);
                        st.bind_int(3, static_cast<int>(rec.strategy_id));
                        st.bind_text(4, rec.symbol);
                        st.bind_text(5, rec.rule);
                        st.bind_text(6, rec.reason);
                        st.bind_text(7, rec.severity);
                        (void)st.step_row();
                    } else if constexpr (std::is_same_v<T, SymbolSpecRecord>) {
                        auto st = db_.prepare(
                            "INSERT OR REPLACE INTO symbol_specs("
                            "account_key, symbol, digits, point, tick_size, tick_value, contract_size, "
                            "volume_min, volume_max, volume_step, stops_level, freeze_level, "
                            "filling_mode, trade_mode, updated_at_msc) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15);");
                        st.bind_text(1, rec.account_key);
                        st.bind_text(2, rec.spec.symbol);
                        st.bind_int(3, rec.spec.digits);
                        st.bind_double(4, rec.spec.point);
                        st.bind_double(5, rec.spec.tick_size);
                        st.bind_double(6, rec.spec.tick_value);
                        st.bind_double(7, rec.spec.contract_size);
                        st.bind_double(8, rec.spec.volume_min);
                        st.bind_double(9, rec.spec.volume_max);
                        st.bind_double(10, rec.spec.volume_step);
                        st.bind_int(11, rec.spec.stops_level);
                        st.bind_int(12, rec.spec.freeze_level);
                        st.bind_int(13, rec.spec.filling_mode);
                        st.bind_int(14, rec.spec.trade_mode);
                        st.bind_int64(15, rec.spec.updated_at_msc);
                        (void)st.step_row();
                    } else if constexpr (std::is_same_v<T, ClockSyncRecord>) {
                        auto st = db_.prepare(
                            "INSERT INTO clock_sync("
                            "ts_mono_us, account_key, rtt_p50_us, rtt_p99_us, offset_ms, "
                            "ping_last_us, terminal_connected) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7);");
                        st.bind_int64(1, rec.ts_mono_us);
                        st.bind_text(2, rec.account_key);
                        st.bind_int64(3, rec.rtt_p50_us);
                        st.bind_int64(4, rec.rtt_p99_us);
                        st.bind_int64(5, rec.offset_ms);
                        st.bind_int64(6, rec.ping_last_us);
                        st.bind_int(7, rec.terminal_connected ? 1 : 0);
                        (void)st.step_row();
                    } else if constexpr (std::is_same_v<T, LatencyMetricRecord>) {
                        auto st = db_.prepare(
                            "INSERT INTO latency_metrics("
                            "ts_mono_us, account_key, stage, value_us, p50_us, p99_us) "
                            "VALUES(?1,?2,?3,?4,?5,?6);");
                        st.bind_int64(1, rec.ts_mono_us);
                        st.bind_text(2, rec.account_key);
                        st.bind_text(3, rec.stage);
                        st.bind_int64(4, rec.value_us);
                        st.bind_int64(5, rec.p50_us);
                        st.bind_int64(6, rec.p99_us);
                        (void)st.step_row();
                    } else if constexpr (std::is_same_v<T, AlertOutboxRecord>) {
                        auto st = db_.prepare(
                            "INSERT INTO alerts_outbox("
                            "created_ms, alert_key, severity, payload_json, status, retry_count, last_error) "
                            "VALUES(?1,?2,?3,?4,?5,?6,?7);");
                        st.bind_int64(1, rec.created_ms);
                        st.bind_text(2, rec.alert_key);
                        st.bind_text(3, rec.severity);
                        st.bind_text(4, rec.payload_json);
                        st.bind_text(5, rec.status);
                        st.bind_int(6, rec.retry_count);
                        st.bind_text(7, rec.last_error);
                        (void)st.step_row();
                    }
                },
                item);
        }
        db_.exec("COMMIT;");
    } catch (...) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
        throw;
    }
}

void PersistenceWriter::backup_to(const std::filesystem::path& dest_path) {
    flush();
    std::lock_guard<std::mutex> db_lock(db_mutex_);
    db_.backup_to(dest_path);
}

std::string PersistenceWriter::synchronous_mode() {
    std::lock_guard<std::mutex> db_lock(db_mutex_);
    return db_.synchronous_mode();
}

std::string PersistenceWriter::journal_mode() {
    std::lock_guard<std::mutex> db_lock(db_mutex_);
    return db_.journal_mode();
}

std::int64_t PersistenceWriter::count_rows(const std::string& table_name) {
    flush();
    std::lock_guard<std::mutex> db_lock(db_mutex_);
    auto st = db_.prepare("SELECT COUNT(*) FROM " + table_name + ";");
    if (st.step_row()) {
        return st.col_int64(0);
    }
    return 0;
}

}  // namespace cpp_terminal::storage
