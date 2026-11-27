#pragma once

#include "core/types.hpp"
#include "scheduler/scheduler_types.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace bot26::core {

struct ArbitrationWeightsConfig {
    double w_distance{0.35};
    double w_rr{0.25};
    double w_efficiency{0.25};
    double w_sentiment{0.15};
};

struct SchedulerConfig {
    bot26::scheduler::SuspensionPolicy default_policy{bot26::scheduler::SuspensionPolicy::StrictGlobalSuspend};
    std::int32_t max_active_slots_demo{100};
    std::int32_t k_max_live{3};
    std::int32_t max_bots_per_symbol{5};
    std::int32_t lease_timeout_sec{10};
    ArbitrationWeightsConfig arbitration_weights{};
};

struct CapitalModelConfig {
    double bot_capital_base_eur{1000.0};
    double capital_cap_eur{100000.0};
    double capital_min_eur{500.0};
    double capital_max_eur{3000.0};
    double risk_per_trade_pct{1.0};
    double ccy_dir_cap_pct{15.0};
};

struct PromotionGateConfig {
    std::int32_t min_closed_trades{30};
    std::int32_t min_active_days{20};
    double min_profit_factor{1.30};
    double max_drawdown_pct{3.0};
    double min_sqn{1.20};
    double max_drift_vs_replay_pct{30.0};
    std::int32_t max_critical_errors{0};
    double min_capital_eur{1000.0};
    bool auto_promote_to_live{false};
};

struct AutoDemotionConfig {
    std::int32_t consecutive_sl_limit{4};
    double max_bot_drawdown_pct{5.0};
    double rolling_20_pf_floor{0.85};
};

struct ClusterConfig {
    std::string primary_node_id{"PC-109"};
    std::string primary_url{"http://192.168.1.109:11434/api/generate"};
    std::string model{"qwen3.8:27b"};
    double temperature{0.0};
    std::string format{"json"};
    std::int64_t ttl_ms{900000};
    std::int32_t heartbeat_ms{1000};
    std::int32_t degraded_threshold{3};
    std::int32_t offline_threshold{10};
    std::vector<std::string> allowlist{"192.168.1.109", "127.0.0.1"};
};

struct ManagedStrategyIdsConfig {
    std::int32_t min{101};
    std::int32_t max{399};
};

struct AppConfig {
    SchedulerConfig          scheduler{};
    CapitalModelConfig       capital_model{};
    PromotionGateConfig      promotion_gate{};
    AutoDemotionConfig       auto_demotion{};
    ClusterConfig            cluster{};
    ManagedStrategyIdsConfig managed_strategy_ids{};

    [[nodiscard]] bool validate() const noexcept;
};

} // namespace bot26::core

namespace cpp_terminal::core {

using ArbitrationWeightsConfig = bot26::core::ArbitrationWeightsConfig;
using SchedulerConfig = bot26::core::SchedulerConfig;
using CapitalModelConfig = bot26::core::CapitalModelConfig;
using PromotionGateConfig = bot26::core::PromotionGateConfig;
using AutoDemotionConfig = bot26::core::AutoDemotionConfig;
using ClusterConfig = bot26::core::ClusterConfig;
using ManagedStrategyIdsConfig = bot26::core::ManagedStrategyIdsConfig;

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

    // Scheduler & Cluster extensions
    SchedulerConfig scheduler;
    CapitalModelConfig capital_model;
    PromotionGateConfig promotion_gate;
    AutoDemotionConfig auto_demotion;
    ClusterConfig cluster;
    ManagedStrategyIdsConfig managed_strategy_ids;

    [[nodiscard]] bool validate() const noexcept;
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
