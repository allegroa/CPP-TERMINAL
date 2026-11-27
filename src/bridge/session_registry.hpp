#pragma once

#include "core/clock_sync.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "protocol/frame.hpp"
#include "protocol/messages.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::bridge {

enum class SessionHealth : std::uint8_t {
    Connecting = 0,
    Ready = 1,
    Degraded = 2,
    Disconnected = 3
};

[[nodiscard]] inline const char* session_health_to_string(SessionHealth h) noexcept {
    switch (h) {
        case SessionHealth::Connecting: return "CONNECTING";
        case SessionHealth::Ready: return "READY";
        case SessionHealth::Degraded: return "DEGRADED";
        case SessionHealth::Disconnected:
        default: return "DISCONNECTED";
    }
}

// Snapshot thread-safe dello stato di un account MT5 (aggregato su canali DATA + EXEC)
struct AccountSessionSnapshot {
    core::AccountKey key;
    std::string label;
    core::TradeMode trade_mode = core::TradeMode::Demo;
    core::MarginMode margin_mode = core::MarginMode::Hedging;
    std::string currency = "EUR";
    std::int32_t leverage = 30;
    bool trading_allowed = false;

    bool data_connected = false;
    bool exec_connected = false;
    std::uint64_t data_session_id = 0u;
    std::uint64_t exec_session_id = 0u;

    SessionHealth health = SessionHealth::Connecting;
    bool terminal_connected = false;
    protocol::TradeAllowedFlags trade_allowed_flags;

    double balance = 0.0;
    double equity = 0.0;
    double margin = 0.0;
    double free_margin = 0.0;
    double margin_level = 0.0;

    core::TimestampUs rtt_p50_us = 0;
    core::TimestampUs rtt_p99_us = 0;
    std::array<std::uint32_t, core::ClockSync::kRttHistogramBuckets> rtt_histogram{};
    std::uint64_t rtt_samples = 0u;
    std::int64_t clock_offset_ms = 0;
    double daily_equity_high = 0.0;
    double daily_dd_pct = 0.0;
    std::uint64_t ticks_received = 0u;
    core::TimestampMs last_tick_time_msc = 0;
    std::map<std::string, protocol::TickMsg> latest_ticks;
    core::TimestampUs last_seen_mono_us = 0;
};

// Registro centralizzato degli account e canali MT5 connessi al server
class SessionRegistry {
public:
    void on_channel_authenticated(
        std::uint64_t session_id,
        const protocol::HelloMsg& hello,
        std::string label,
        bool trading_allowed,
        core::TimestampUs now_mono_us);

    void on_channel_disconnected(
        const core::AccountKey& key,
        protocol::Channel channel,
        std::uint64_t session_id,
        core::TimestampUs now_mono_us);

    void on_ping_pong(
        const core::AccountKey& key,
        protocol::Channel channel,
        const protocol::PingPongMsg& msg,
        core::TimestampUs now_mono_us);

    void on_tick(
        const core::AccountKey& key,
        const protocol::TickMsg& tick,
        core::TimestampUs now_mono_us);

    void on_account_snapshot(
        const core::AccountKey& key,
        const protocol::AccountSnapshotMsg& snapshot,
        core::TimestampUs now_mono_us);

    // Riallinea a caldo label e trading_allowed delle sessioni attive alle policy di AppConfig
    void apply_config_policies(const core::AppConfig& cfg);

    // Valuta timeout silenziosi e restituisce le chiavi passate oltre timeout_ms
    std::vector<core::AccountKey> evaluate_timeouts(
        core::TimestampUs now_mono_us,
        std::int64_t degraded_ms,
        std::int64_t timeout_ms);

    [[nodiscard]] std::vector<AccountSessionSnapshot> snapshot_accounts() const;
    [[nodiscard]] std::optional<AccountSessionSnapshot> find_account(const core::AccountKey& key) const;

private:
    struct AccountEntry {
        AccountSessionSnapshot snap;
        core::ClockSync clock_sync;
        std::int64_t daily_anchor_day = -1;
    };

    mutable std::mutex mutex_;
    std::map<core::AccountKey, AccountEntry> entries_;
};

}  // namespace cpp_terminal::bridge
