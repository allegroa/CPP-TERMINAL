#include "bridge/session_registry.hpp"

#include <algorithm>
#include <utility>

namespace cpp_terminal::bridge {

void SessionRegistry::on_channel_authenticated(
    std::uint64_t session_id,
    const protocol::HelloMsg& hello,
    std::string label,
    bool trading_allowed,
    core::TimestampUs now_mono_us) {
    std::lock_guard<std::mutex> lock(mutex_);
    const core::AccountKey key{hello.server, hello.login};
    auto& entry = entries_[key];
    auto& s = entry.snap;

    s.key = key;
    s.label = std::move(label);
    s.trade_mode = hello.trade_mode;
    s.margin_mode = hello.margin_mode;
    s.currency = hello.currency;
    s.leverage = hello.leverage;
    s.trading_allowed = trading_allowed;
    s.last_seen_mono_us = now_mono_us;

    if (hello.channel == protocol::Channel::Data) {
        s.data_connected = true;
        s.data_session_id = session_id;
    } else if (hello.channel == protocol::Channel::Exec) {
        s.exec_connected = true;
        s.exec_session_id = session_id;
    }

    s.health = SessionHealth::Ready;
}

void SessionRegistry::on_channel_disconnected(
    const core::AccountKey& key,
    protocol::Channel channel,
    std::uint64_t session_id,
    core::TimestampUs now_mono_us) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return;
    }

    auto& s = it->second.snap;
    if (channel == protocol::Channel::Data && s.data_session_id == session_id) {
        s.data_connected = false;
        s.data_session_id = 0u;
    } else if (channel == protocol::Channel::Exec && s.exec_session_id == session_id) {
        s.exec_connected = false;
        s.exec_session_id = 0u;
    }

    s.last_seen_mono_us = now_mono_us;
    if (!s.data_connected && !s.exec_connected) {
        s.health = SessionHealth::Disconnected;
        s.terminal_connected = false;
    } else {
        s.health = SessionHealth::Degraded;
    }
}

void SessionRegistry::on_ping_pong(
    const core::AccountKey& key,
    protocol::Channel channel,
    const protocol::PingPongMsg& msg,
    core::TimestampUs now_mono_us) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return;
    }

    auto& entry = it->second;
    auto& s = entry.snap;

    const core::TimestampUs t_recv = (msg.t_pc_recv_us > 0) ? msg.t_pc_recv_us : now_mono_us;
    // Misura RTT prioritariamente su EXEC per evitare code dovute a backfill pesanti su DATA
    const bool allow_rtt_sample = (channel == protocol::Channel::Exec) || !s.exec_connected;
    if (allow_rtt_sample && msg.t_pc_send_us > 0 && t_recv >= msg.t_pc_send_us) {
        entry.clock_sync.on_pong(msg.t_pc_send_us, msg.t_srv_msc, t_recv);
        s.rtt_p50_us = entry.clock_sync.rtt_p50_us();
        s.rtt_p99_us = entry.clock_sync.rtt_p99_us();
        s.clock_offset_ms = entry.clock_sync.offset_ms();
        s.rtt_histogram = entry.clock_sync.rtt_histogram();
        s.rtt_samples = static_cast<std::uint64_t>(entry.clock_sync.sample_count());
    }

    s.terminal_connected = msg.terminal_connected;
    s.trade_allowed_flags = msg.trade_allowed;
    s.last_seen_mono_us = now_mono_us;

    if (!s.data_connected && !s.exec_connected) {
        s.health = SessionHealth::Disconnected;
    } else if (!msg.terminal_connected) {
        s.health = SessionHealth::Degraded;
    } else {
        s.health = SessionHealth::Ready;
    }
}

void SessionRegistry::on_tick(
    const core::AccountKey& key,
    const protocol::TickMsg& tick,
    core::TimestampUs now_mono_us) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return;
    }

    auto& s = it->second.snap;
    ++s.ticks_received;
    s.last_tick_time_msc = tick.time_msc;
    s.last_seen_mono_us = now_mono_us;
    if (!tick.symbol.empty()) {
        s.latest_ticks[tick.symbol] = tick;
    }
}

void SessionRegistry::on_account_snapshot(
    const core::AccountKey& key,
    const protocol::AccountSnapshotMsg& snapshot,
    core::TimestampUs now_mono_us) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return;
    }

    auto& entry = it->second;
    auto& s = entry.snap;
    s.balance = snapshot.balance;
    s.equity = snapshot.equity;
    s.margin = snapshot.margin;
    s.free_margin = snapshot.free_margin;
    s.margin_level = snapshot.margin_level;
    s.last_seen_mono_us = now_mono_us;

    const double ref_eq = std::max(snapshot.balance, snapshot.equity);
    if (ref_eq > 0.0) {
        if (snapshot.srv_time_msc > 0) {
            const std::int64_t srv_day = snapshot.srv_time_msc / 86400000LL;
            if (entry.daily_anchor_day != srv_day) {
                entry.daily_anchor_day = srv_day;
                s.daily_equity_high = ref_eq;
            } else {
                s.daily_equity_high = std::max(s.daily_equity_high, ref_eq);
            }
        } else {
            s.daily_equity_high = std::max(s.daily_equity_high, ref_eq);
        }
    }
    if (s.daily_equity_high > 0.0 && snapshot.equity < s.daily_equity_high) {
        s.daily_dd_pct = ((s.daily_equity_high - snapshot.equity) / s.daily_equity_high) * 100.0;
    } else {
        s.daily_dd_pct = 0.0;
    }
}

void SessionRegistry::apply_config_policies(const core::AppConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [key, entry] : entries_) {
        auto& s = entry.snap;
        bool matched = false;
        for (const auto& acc : cfg.accounts) {
            const bool srv_ok = (acc.server == key.server);
            const bool login_ok = (acc.login == key.login || acc.login == 0);
            if (srv_ok && login_ok) {
                matched = true;
                s.label = acc.label.empty() ? key.server : acc.label;
                const bool live_ok =
                    (s.trade_mode != core::TradeMode::Live) || cfg.security.allow_live_trading;
                s.trading_allowed = acc.enabled && acc.trading_enabled && live_ok;
                break;
            }
        }
        if (!matched) {
            s.trading_allowed = false;
        }
    }
}

std::vector<core::AccountKey> SessionRegistry::evaluate_timeouts(
    core::TimestampUs now_mono_us,
    std::int64_t degraded_ms,
    std::int64_t timeout_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<core::AccountKey> timed_out;

    for (auto& [key, entry] : entries_) {
        auto& s = entry.snap;
        if (!s.data_connected && !s.exec_connected) {
            continue;
        }
        const auto elapsed_ms = (now_mono_us - s.last_seen_mono_us) / 1000;
        if (elapsed_ms >= timeout_ms) {
            s.health = SessionHealth::Degraded;
            timed_out.push_back(key);
        } else if (elapsed_ms >= degraded_ms && s.health == SessionHealth::Ready) {
            s.health = SessionHealth::Degraded;
        }
    }
    return timed_out;
}

std::vector<AccountSessionSnapshot> SessionRegistry::snapshot_accounts() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<AccountSessionSnapshot> out;
    out.reserve(entries_.size());
    for (const auto& [key, entry] : entries_) {
        (void)key;
        out.push_back(entry.snap);
    }
    return out;
}

std::optional<AccountSessionSnapshot> SessionRegistry::find_account(const core::AccountKey& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(key);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return it->second.snap;
}

}  // namespace cpp_terminal::bridge
