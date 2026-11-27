#include "storage/intent_journal.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace cpp_terminal::storage {

namespace {

std::int64_t now_wall_ms() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

std::uint64_t parse_u64_safe(const std::string& s) noexcept {
    try {
        if (s.empty()) {
            return 0u;
        }
        return std::stoull(s);
    } catch (...) {
        return 0u;
    }
}

OrderRecord read_order_row(const SqliteStmt& st) {
    OrderRecord r;
    r.client_order_id = static_cast<core::ClientOrderId>(st.col_int64(0));
    r.account_id = st.col_int64(1);
    r.strategy_id = static_cast<core::StrategyId>(st.col_int(2));
    r.magic = st.col_int64(3);
    r.symbol = st.col_text(4);
    r.side = st.col_text(5);
    r.type = st.col_text(6);
    r.volume_req = st.col_double(7);
    r.volume_filled = st.col_double(8);
    r.price_req = st.col_double(9);
    r.price_fill = st.col_double(10);
    r.sl = st.col_double(11);
    r.tp = st.col_double(12);
    r.state = st.col_text(13);
    r.retcode = st.col_int(14);
    r.order_ticket = st.col_int64(15);
    r.position_id = st.col_int64(16);
    r.epoch = static_cast<std::uint64_t>(st.col_int64(17));
    r.last_req_id = static_cast<std::uint32_t>(st.col_int64(18));
    r.t_signal_us = st.col_int64(19);
    r.t_risk_ok_us = st.col_int64(20);
    r.t_tcp_send_us = st.col_int64(21);
    r.t_cmd_ack_us = st.col_int64(22);
    r.t_mt5_ack_us = st.col_int64(23);
    r.t_fill_us = st.col_int64(24);
    r.ts_srv_msc = st.col_int64(25);
    r.slippage_pts = st.col_double(26);
    r.spread_at_entry_pts = st.col_double(27);
    return r;
}

}  // namespace

void IntentJournal::open(const std::filesystem::path& db_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.open(db_path, true);
    run_migrations_locked();
    init_coid_high_water_locked();
}

void IntentJournal::close() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.close();
    next_coid_ = 1u;
}

bool IntentJournal::is_open() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_.is_open();
}

void IntentJournal::run_migrations_locked() {
    const int ver = db_.user_version();
    if (ver >= 1) {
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

            CREATE TABLE IF NOT EXISTS accounts (
                account_id INTEGER PRIMARY KEY AUTOINCREMENT,
                server TEXT NOT NULL,
                login INTEGER NOT NULL,
                currency TEXT NOT NULL,
                trade_mode TEXT NOT NULL,
                margin_mode TEXT NOT NULL,
                UNIQUE(server, login)
            );

            CREATE TABLE IF NOT EXISTS orders (
                client_order_id INTEGER PRIMARY KEY,
                account_id INTEGER NOT NULL REFERENCES accounts(account_id) ON DELETE RESTRICT,
                strategy_id INTEGER NOT NULL,
                magic INTEGER NOT NULL,
                symbol TEXT NOT NULL,
                side TEXT NOT NULL,
                type TEXT NOT NULL,
                volume_req REAL NOT NULL,
                volume_filled REAL NOT NULL,
                price_req REAL NOT NULL,
                price_fill REAL NOT NULL,
                sl REAL NOT NULL,
                tp REAL NOT NULL,
                state TEXT NOT NULL,
                retcode INTEGER NOT NULL,
                order_ticket INTEGER NOT NULL,
                position_id INTEGER NOT NULL,
                epoch INTEGER NOT NULL,
                last_req_id INTEGER NOT NULL,
                t_signal_us INTEGER NOT NULL,
                t_risk_ok_us INTEGER NOT NULL,
                t_tcp_send_us INTEGER NOT NULL,
                t_cmd_ack_us INTEGER NOT NULL,
                t_mt5_ack_us INTEGER NOT NULL,
                t_fill_us INTEGER NOT NULL,
                ts_srv_msc INTEGER NOT NULL,
                slippage_pts REAL NOT NULL,
                spread_at_entry_pts REAL NOT NULL
            );

            CREATE INDEX IF NOT EXISTS idx_orders_state ON orders(state);
            CREATE INDEX IF NOT EXISTS idx_orders_acc_pos ON orders(account_id, position_id);

            CREATE TABLE IF NOT EXISTS order_events (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                client_order_id INTEGER NOT NULL REFERENCES orders(client_order_id) ON DELETE CASCADE,
                ts_mono_us INTEGER NOT NULL,
                ts_srv_msc INTEGER NOT NULL,
                from_state TEXT NOT NULL,
                to_state TEXT NOT NULL,
                detail TEXT NOT NULL
            );

            CREATE INDEX IF NOT EXISTS idx_order_events_coid ON order_events(client_order_id);

            CREATE TABLE IF NOT EXISTS engine_state (
                key TEXT PRIMARY KEY,
                value TEXT NOT NULL
            );
        )SQL");

        auto st = db_.prepare(
            "INSERT OR IGNORE INTO schema_migrations(version, applied_at_ms, description) "
            "VALUES(1, ?1, ?2);");
        st.bind_int64(1, now_wall_ms());
        st.bind_text(2, "Schema iniziale M2 IntentJournal");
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

void IntentJournal::init_coid_high_water_locked() {
    std::uint64_t orders_max = 0u;
    {
        auto st = db_.prepare("SELECT COALESCE(MAX(client_order_id), 0) FROM orders;");
        if (st.step_row()) {
            orders_max = static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.col_int64(0)));
        }
    }

    const auto state_raw = get_engine_state_locked("coid_high_water");
    const std::uint64_t state_max = state_raw.has_value() ? parse_u64_safe(*state_raw) : 0u;
    const std::uint64_t max_seen = std::max(orders_max, state_max);

    if (max_seen > 0u) {
        // Salto di sicurezza +1000 al riavvio per evitare collisioni dopo crash senza commit
        next_coid_ = max_seen + 1000u;
        set_engine_state_locked("coid_high_water", std::to_string(next_coid_));
    } else {
        next_coid_ = 1u;
        set_engine_state_locked("coid_high_water", "0");
    }
}

std::optional<std::string> IntentJournal::get_engine_state_locked(const std::string& key) {
    auto st = db_.prepare("SELECT value FROM engine_state WHERE key = ?1;");
    st.bind_text(1, key);
    if (st.step_row()) {
        return st.col_text(0);
    }
    return std::nullopt;
}

void IntentJournal::set_engine_state_locked(const std::string& key, const std::string& value) {
    auto st = db_.prepare("INSERT OR REPLACE INTO engine_state(key, value) VALUES(?1, ?2);");
    st.bind_text(1, key);
    st.bind_text(2, value);
    (void)st.step_row();
}

core::ClientOrderId IntentJournal::allocate_coid() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_.is_open()) {
        throw std::runtime_error("IntentJournal non aperto per allocate_coid");
    }
    const core::ClientOrderId allocated = next_coid_++;
    const auto state_raw = get_engine_state_locked("coid_high_water");
    const std::uint64_t cur_hw = state_raw.has_value() ? parse_u64_safe(*state_raw) : 0u;
    if (allocated > cur_hw) {
        set_engine_state_locked("coid_high_water", std::to_string(allocated));
    }
    return allocated;
}

std::uint64_t IntentJournal::next_epoch() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cur = get_engine_state_locked("epoch");
    const std::uint64_t next_ep = (cur.has_value() ? parse_u64_safe(*cur) : 0u) + 1u;
    set_engine_state_locked("epoch", std::to_string(next_ep));
    return next_ep;
}

std::uint64_t IntentJournal::current_epoch() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cur = get_engine_state_locked("epoch");
    return cur.has_value() ? parse_u64_safe(*cur) : 0u;
}

bool IntentJournal::is_kill_switch_latched() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto cur = get_engine_state_locked("kill_switch_latched");
    return cur.has_value() && (*cur == "1" || *cur == "true");
}

void IntentJournal::set_kill_switch_latched(bool latched) {
    std::lock_guard<std::mutex> lock(mutex_);
    set_engine_state_locked("kill_switch_latched", latched ? "1" : "0");
}

core::AccountId IntentJournal::upsert_account(
    const core::AccountKey& key,
    const std::string& currency,
    core::TradeMode trade_mode,
    core::MarginMode margin_mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string tm_str = (trade_mode == core::TradeMode::Live) ? "LIVE" : "DEMO";
    const std::string mm_str = (margin_mode == core::MarginMode::Netting)
                                   ? "NETTING"
                                   : (margin_mode == core::MarginMode::Exchange ? "EXCHANGE" : "HEDGING");

    auto up = db_.prepare(
        "INSERT INTO accounts(server, login, currency, trade_mode, margin_mode) "
        "VALUES(?1, ?2, ?3, ?4, ?5) "
        "ON CONFLICT(server, login) DO UPDATE SET "
        "currency=excluded.currency, trade_mode=excluded.trade_mode, margin_mode=excluded.margin_mode;");
    up.bind_text(1, key.server);
    up.bind_int64(2, key.login);
    up.bind_text(3, currency);
    up.bind_text(4, tm_str);
    up.bind_text(5, mm_str);
    (void)up.step_row();

    auto sel = db_.prepare("SELECT account_id FROM accounts WHERE server = ?1 AND login = ?2;");
    sel.bind_text(1, key.server);
    sel.bind_int64(2, key.login);
    if (!sel.step_row()) {
        throw std::runtime_error("Impossibile risolvere account_id dopo upsert");
    }
    return sel.col_int64(0);
}

void IntentJournal::insert_order_intent(const OrderRecord& order) {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.exec("BEGIN IMMEDIATE;");
    try {
        auto st = db_.prepare(
            "INSERT INTO orders("
            "client_order_id, account_id, strategy_id, magic, symbol, side, type, "
            "volume_req, volume_filled, price_req, price_fill, sl, tp, state, retcode, "
            "order_ticket, position_id, epoch, last_req_id, t_signal_us, t_risk_ok_us, "
            "t_tcp_send_us, t_cmd_ack_us, t_mt5_ack_us, t_fill_us, ts_srv_msc, "
            "slippage_pts, spread_at_entry_pts) "
            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20,?21,?22,?23,?24,?25,?26,?27,?28);");
        st.bind_int64(1, static_cast<std::int64_t>(order.client_order_id));
        st.bind_int64(2, order.account_id);
        st.bind_int(3, static_cast<int>(order.strategy_id));
        st.bind_int64(4, order.magic);
        st.bind_text(5, order.symbol);
        st.bind_text(6, order.side);
        st.bind_text(7, order.type);
        st.bind_double(8, order.volume_req);
        st.bind_double(9, order.volume_filled);
        st.bind_double(10, order.price_req);
        st.bind_double(11, order.price_fill);
        st.bind_double(12, order.sl);
        st.bind_double(13, order.tp);
        st.bind_text(14, order.state);
        st.bind_int(15, order.retcode);
        st.bind_int64(16, order.order_ticket);
        st.bind_int64(17, order.position_id);
        st.bind_int64(18, static_cast<std::int64_t>(order.epoch));
        st.bind_int64(19, static_cast<std::int64_t>(order.last_req_id));
        st.bind_int64(20, order.t_signal_us);
        st.bind_int64(21, order.t_risk_ok_us);
        st.bind_int64(22, order.t_tcp_send_us);
        st.bind_int64(23, order.t_cmd_ack_us);
        st.bind_int64(24, order.t_mt5_ack_us);
        st.bind_int64(25, order.t_fill_us);
        st.bind_int64(26, order.ts_srv_msc);
        st.bind_double(27, order.slippage_pts);
        st.bind_double(28, order.spread_at_entry_pts);
        (void)st.step_row();

        auto ev = db_.prepare(
            "INSERT INTO order_events(client_order_id, ts_mono_us, ts_srv_msc, from_state, to_state, detail) "
            "VALUES(?1, ?2, ?3, '', ?4, ?5);");
        ev.bind_int64(1, static_cast<std::int64_t>(order.client_order_id));
        ev.bind_int64(2, order.t_signal_us);
        ev.bind_int64(3, order.ts_srv_msc);
        ev.bind_text(4, order.state);
        ev.bind_text(5, "Intent registrato");
        (void)ev.step_row();

        db_.exec("COMMIT;");
    } catch (...) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
        throw;
    }
}

void IntentJournal::update_order_state(
    core::ClientOrderId coid,
    const std::string& new_state,
    std::int32_t retcode,
    std::int64_t order_ticket,
    std::int64_t position_id,
    double volume_filled,
    double price_fill,
    core::TimestampUs ts_mono_us,
    core::TimestampMs ts_srv_msc,
    const std::string& detail) {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.exec("BEGIN IMMEDIATE;");
    try {
        std::string prev_state;
        {
            auto sel = db_.prepare("SELECT state FROM orders WHERE client_order_id = ?1;");
            sel.bind_int64(1, static_cast<std::int64_t>(coid));
            if (sel.step_row()) {
                prev_state = sel.col_text(0);
            }
        }

        auto upd = db_.prepare(
            "UPDATE orders SET state = ?1, retcode = ?2, order_ticket = ?3, position_id = ?4, "
            "volume_filled = ?5, price_fill = ?6, ts_srv_msc = ?7 "
            "WHERE client_order_id = ?8;");
        upd.bind_text(1, new_state);
        upd.bind_int(2, retcode);
        upd.bind_int64(3, order_ticket);
        upd.bind_int64(4, position_id);
        upd.bind_double(5, volume_filled);
        upd.bind_double(6, price_fill);
        upd.bind_int64(7, ts_srv_msc);
        upd.bind_int64(8, static_cast<std::int64_t>(coid));
        (void)upd.step_row();

        auto ev = db_.prepare(
            "INSERT INTO order_events(client_order_id, ts_mono_us, ts_srv_msc, from_state, to_state, detail) "
            "VALUES(?1, ?2, ?3, ?4, ?5, ?6);");
        ev.bind_int64(1, static_cast<std::int64_t>(coid));
        ev.bind_int64(2, ts_mono_us);
        ev.bind_int64(3, ts_srv_msc);
        ev.bind_text(4, prev_state);
        ev.bind_text(5, new_state);
        ev.bind_text(6, detail);
        (void)ev.step_row();

        db_.exec("COMMIT;");
    } catch (...) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
        throw;
    }
}

void IntentJournal::append_order_event(
    core::ClientOrderId coid,
    core::TimestampUs ts_mono_us,
    core::TimestampMs ts_srv_msc,
    const std::string& from_state,
    const std::string& to_state,
    const std::string& detail) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto ev = db_.prepare(
        "INSERT INTO order_events(client_order_id, ts_mono_us, ts_srv_msc, from_state, to_state, detail) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6);");
    ev.bind_int64(1, static_cast<std::int64_t>(coid));
    ev.bind_int64(2, ts_mono_us);
    ev.bind_int64(3, ts_srv_msc);
    ev.bind_text(4, from_state);
    ev.bind_text(5, to_state);
    ev.bind_text(6, detail);
    (void)ev.step_row();
}

std::optional<OrderRecord> IntentJournal::load_order(core::ClientOrderId coid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto st = db_.prepare(
        "SELECT client_order_id, account_id, strategy_id, magic, symbol, side, type, "
        "volume_req, volume_filled, price_req, price_fill, sl, tp, state, retcode, "
        "order_ticket, position_id, epoch, last_req_id, t_signal_us, t_risk_ok_us, "
        "t_tcp_send_us, t_cmd_ack_us, t_mt5_ack_us, t_fill_us, ts_srv_msc, "
        "slippage_pts, spread_at_entry_pts "
        "FROM orders WHERE client_order_id = ?1;");
    st.bind_int64(1, static_cast<std::int64_t>(coid));
    if (!st.step_row()) {
        return std::nullopt;
    }
    return read_order_row(st);
}

std::vector<OrderEventRecord> IntentJournal::load_order_events(core::ClientOrderId coid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto st = db_.prepare(
        "SELECT id, client_order_id, ts_mono_us, ts_srv_msc, from_state, to_state, detail "
        "FROM order_events WHERE client_order_id = ?1 ORDER BY id ASC;");
    st.bind_int64(1, static_cast<std::int64_t>(coid));
    std::vector<OrderEventRecord> out;
    while (st.step_row()) {
        OrderEventRecord ev;
        ev.id = st.col_int64(0);
        ev.client_order_id = static_cast<core::ClientOrderId>(st.col_int64(1));
        ev.ts_mono_us = st.col_int64(2);
        ev.ts_srv_msc = st.col_int64(3);
        ev.from_state = st.col_text(4);
        ev.to_state = st.col_text(5);
        ev.detail = st.col_text(6);
        out.push_back(std::move(ev));
    }
    return out;
}

std::vector<OrderRecord> IntentJournal::load_open_orders() {
    std::lock_guard<std::mutex> lock(mutex_);
    auto st = db_.prepare(
        "SELECT client_order_id, account_id, strategy_id, magic, symbol, side, type, "
        "volume_req, volume_filled, price_req, price_fill, sl, tp, state, retcode, "
        "order_ticket, position_id, epoch, last_req_id, t_signal_us, t_risk_ok_us, "
        "t_tcp_send_us, t_cmd_ack_us, t_mt5_ack_us, t_fill_us, ts_srv_msc, "
        "slippage_pts, spread_at_entry_pts "
        "FROM orders WHERE state NOT IN ('FILLED', 'CANCELED', 'REJECTED', 'EXPIRED') "
        "ORDER BY client_order_id ASC;");
    std::vector<OrderRecord> out;
    while (st.step_row()) {
        out.push_back(read_order_row(st));
    }
    return out;
}

void IntentJournal::backup_to(const std::filesystem::path& dest_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.backup_to(dest_path);
}

std::string IntentJournal::synchronous_mode() {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_.synchronous_mode();
}

std::string IntentJournal::journal_mode() {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_.journal_mode();
}

bool IntentJournal::foreign_keys_enabled() {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_.foreign_keys_enabled();
}

int IntentJournal::schema_version() {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_.user_version();
}

}  // namespace cpp_terminal::storage
