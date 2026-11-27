#pragma once

#include "core/types.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::core {

struct ServerConfig {
    std::string bind_address = "127.0.0.1";
    std::uint16_t port = 26500;
    std::int32_t heartbeat_interval_ms = 1000;
    std::int32_t degraded_threshold_ms = 2000;
    std::int32_t heartbeat_timeout_ms = 3000;
    std::uint32_t default_max_frame_bytes = 65536;
};

struct SecurityConfig {
    bool use_dpapi_secrets = true;
    std::string secret_key_alias = "cpp_terminal_bridge_hmac";
    bool allow_live_trading = false;  // Default rigorosamente in sola lettura sui conti Live
};

struct DatabaseConfig {
    std::string journal_path = "E:/Software/CPP-TERMINAL/data/journal.db";
    std::string telemetry_path = "E:/Software/CPP-TERMINAL/data/telemetry.db";
};

struct FailsafeConfig {
    std::int32_t ping_timeout_ms = 5000;
    std::string action = "FREEZE";  // NONE | FREEZE | CLOSE_OWN
};

struct AccountConfig {
    std::string server;
    std::int64_t login = 0;
    std::string label;
    bool enabled = true;
    bool trading_enabled = false;
    std::vector<std::uint16_t> managed_strategy_ids;
    std::vector<std::string> symbol_whitelist;
    FailsafeConfig failsafe;
};

struct RolloverBlackoutConfig {
    std::string start = "23:55";
    std::string end = "00:10";
};

struct RiskConfig {
    double max_risk_per_trade_pct = 1.0;
    double max_margin_usage_pct = 15.0;
    double min_margin_level_pct = 250.0;
    double max_daily_dd_pct = 3.0;
    std::int32_t max_consecutive_sl = 3;
    std::int32_t max_orders_per_minute = 10;
    std::int32_t max_inflight_per_account = 4;
    std::int32_t max_tick_age_ms = 3000;
    double max_ccy_exposure_lots = 0.20;
    RolloverBlackoutConfig rollover_blackout_server;
    std::string kill_switch_mode = "HARD";
};

struct LoggingConfig {
    std::string level = "info";
    std::string directory = "E:/Software/CPP-TERMINAL/logs";
    std::string async_policy = "overrun_oldest";
    std::size_t gui_ring_buffer_lines = 20000;
};

struct UiConfig {
    std::string framework = "qt6";
    std::string theme = "jarvis_electric_blue";
    bool jarvis_backdrop_enabled = true;
    double jarvis_backdrop_opacity = 0.22;
    int jarvis_fps = 60;
    int snapshot_hz = 25;
    std::string layout_file = "E:/Software/CPP-TERMINAL/data/layout.bin";
};

struct StrategyInstanceConfig {
    StrategyId strategy_id = 1u;
    std::string type = "ema_atr_breakout";
    std::string label;
    std::string account_server;
    std::int64_t account_login = 0;
    std::string symbol = "EURUSD";
    std::string timeframe = "M5";
    bool enabled = false;
    nlohmann::json params = nlohmann::json::object();
};

struct AppConfig {
    ServerConfig server;
    SecurityConfig security;
    DatabaseConfig databases;
    std::vector<AccountConfig> accounts;
    RiskConfig risk;
    LoggingConfig logging;
    UiConfig ui;
    std::vector<StrategyInstanceConfig> strategies;
};

// Carica e valida la configurazione da stringa JSON (lancia std::runtime_error se invalida)
[[nodiscard]] AppConfig load_config_from_string(std::string_view json_text);

// Carica e valida la configurazione da file su disco
[[nodiscard]] AppConfig load_config_from_file(const std::filesystem::path& file_path);

// Valida una singola voce AccountConfig (restituisce false con motivazione in err_out se invalida)
[[nodiscard]] bool validate_account_config(const AccountConfig& acc, std::string& err_out);

// Aggiorna atomicamente la sola sezione "strategies" in config/app.json preservando le altre sezioni
void save_strategies_to_config_file(
    const std::filesystem::path& file_path,
    const std::vector<StrategyInstanceConfig>& strategies);

// Aggiorna atomicamente la sola sezione "accounts" in config/app.json preservando le altre sezioni
void save_accounts_to_config_file(
    const std::filesystem::path& file_path,
    const std::vector<AccountConfig>& accounts);

}  // namespace cpp_terminal::core
