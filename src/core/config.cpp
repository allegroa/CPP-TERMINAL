#include "core/config.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace cpp_terminal::core {

namespace {

template <typename T>
void read_opt(const nlohmann::json& j, const char* key, T& target) {
    if (j.contains(key) && !j.at(key).is_null()) {
        target = j.at(key).get<T>();
    }
}

nlohmann::json read_or_init_config_root(const std::filesystem::path& file_path) {
    nlohmann::json root = nlohmann::json::object();
    if (std::filesystem::exists(file_path)) {
        std::ifstream ifs(file_path, std::ios::in | std::ios::binary);
        if (!ifs.is_open()) {
            throw std::runtime_error("Impossibile leggere il file di configurazione: " + file_path.string());
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        const std::string existing = oss.str();
        if (!existing.empty()) {
            root = nlohmann::json::parse(existing);
            if (!root.is_object()) {
                throw std::runtime_error("Radice config JSON non valida (atteso object)");
            }
        }
    }
    return root;
}

void write_config_root_atomic(const std::filesystem::path& file_path, const nlohmann::json& root) {
    if (file_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }

    std::filesystem::path tmp_path = file_path;
    tmp_path += ".tmp";
    {
        std::ofstream ofs(tmp_path, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            throw std::runtime_error("Impossibile creare file temporaneo config: " + tmp_path.string());
        }
        ofs << root.dump(2) << "\n";
        ofs.flush();
        if (!ofs.good()) {
            throw std::runtime_error("Errore scrittura file temporaneo config: " + tmp_path.string());
        }
    }

    std::error_code ec;
    std::filesystem::rename(tmp_path, file_path, ec);
    if (ec) {
        std::filesystem::remove(file_path, ec);
        ec.clear();
        std::filesystem::rename(tmp_path, file_path, ec);
        if (ec) {
            throw std::runtime_error("Impossibile sostituire atomico config JSON: " + ec.message());
        }
    }
}

void validate_config(const AppConfig& cfg) {
    if (cfg.server.port == 0) {
        throw std::runtime_error("Configurazione non valida: server.port deve essere > 0");
    }
    if (cfg.server.default_max_frame_bytes == 0) {
        throw std::runtime_error("Configurazione non valida: server.default_max_frame_bytes deve essere > 0");
    }
    if (cfg.logging.gui_ring_buffer_lines == 0) {
        throw std::runtime_error("Configurazione non valida: logging.gui_ring_buffer_lines deve essere > 0");
    }
    if (cfg.ui.jarvis_backdrop_opacity < 0.0 || cfg.ui.jarvis_backdrop_opacity > 1.0) {
        throw std::runtime_error("Configurazione non valida: ui.jarvis_backdrop_opacity deve essere in [0.0, 1.0]");
    }
    if (cfg.ui.jarvis_fps <= 0 || cfg.ui.snapshot_hz <= 0) {
        throw std::runtime_error("Configurazione non valida: jarvis_fps e snapshot_hz devono essere > 0");
    }
    for (const auto& st : cfg.strategies) {
        if (st.strategy_id < kMinStrategyId || st.strategy_id > kMaxStrategyId) {
            throw std::runtime_error("Configurazione non valida: strategy_id fuori intervallo 1..1023");
        }
        if (st.type.empty()) {
            throw std::runtime_error("Configurazione non valida: strategies[].type vuoto");
        }
    }
}

}  // namespace

AppConfig load_config_from_string(std::string_view json_text) {
    const auto root = nlohmann::json::parse(json_text);
    if (!root.is_object()) {
        throw std::runtime_error("Configurazione JSON non valida: attesa root di tipo object");
    }

    AppConfig cfg;

    if (root.contains("server")) {
        const auto& s = root.at("server");
        read_opt(s, "bind_address", cfg.server.bind_address);
        read_opt(s, "port", cfg.server.port);
        read_opt(s, "heartbeat_interval_ms", cfg.server.heartbeat_interval_ms);
        read_opt(s, "degraded_threshold_ms", cfg.server.degraded_threshold_ms);
        read_opt(s, "heartbeat_timeout_ms", cfg.server.heartbeat_timeout_ms);
        read_opt(s, "default_max_frame_bytes", cfg.server.default_max_frame_bytes);
    }

    if (root.contains("security")) {
        const auto& sec = root.at("security");
        read_opt(sec, "use_dpapi_secrets", cfg.security.use_dpapi_secrets);
        read_opt(sec, "secret_key_alias", cfg.security.secret_key_alias);
        read_opt(sec, "allow_live_trading", cfg.security.allow_live_trading);
    }

    if (root.contains("databases")) {
        const auto& db = root.at("databases");
        read_opt(db, "journal_path", cfg.databases.journal_path);
        read_opt(db, "telemetry_path", cfg.databases.telemetry_path);
    }

    if (root.contains("accounts") && root.at("accounts").is_array()) {
        for (const auto& item : root.at("accounts")) {
            AccountConfig acc;
            read_opt(item, "server", acc.server);
            read_opt(item, "login", acc.login);
            read_opt(item, "label", acc.label);
            read_opt(item, "enabled", acc.enabled);
            read_opt(item, "trading_enabled", acc.trading_enabled);
            read_opt(item, "managed_strategy_ids", acc.managed_strategy_ids);
            read_opt(item, "symbol_whitelist", acc.symbol_whitelist);
            if (item.contains("failsafe")) {
                const auto& fs = item.at("failsafe");
                read_opt(fs, "ping_timeout_ms", acc.failsafe.ping_timeout_ms);
                read_opt(fs, "action", acc.failsafe.action);
            }
            cfg.accounts.push_back(std::move(acc));
        }
    }

    if (root.contains("risk")) {
        const auto& r = root.at("risk");
        read_opt(r, "max_risk_per_trade_pct", cfg.risk.max_risk_per_trade_pct);
        read_opt(r, "max_margin_usage_pct", cfg.risk.max_margin_usage_pct);
        read_opt(r, "min_margin_level_pct", cfg.risk.min_margin_level_pct);
        read_opt(r, "max_daily_dd_pct", cfg.risk.max_daily_dd_pct);
        read_opt(r, "max_consecutive_sl", cfg.risk.max_consecutive_sl);
        read_opt(r, "max_orders_per_minute", cfg.risk.max_orders_per_minute);
        read_opt(r, "max_inflight_per_account", cfg.risk.max_inflight_per_account);
        read_opt(r, "max_tick_age_ms", cfg.risk.max_tick_age_ms);
        read_opt(r, "max_ccy_exposure_lots", cfg.risk.max_ccy_exposure_lots);
        read_opt(r, "kill_switch_mode", cfg.risk.kill_switch_mode);
        if (r.contains("rollover_blackout_server")) {
            const auto& rb = r.at("rollover_blackout_server");
            read_opt(rb, "start", cfg.risk.rollover_blackout_server.start);
            read_opt(rb, "end", cfg.risk.rollover_blackout_server.end);
        }
    }

    if (root.contains("logging")) {
        const auto& l = root.at("logging");
        read_opt(l, "level", cfg.logging.level);
        read_opt(l, "directory", cfg.logging.directory);
        read_opt(l, "async_policy", cfg.logging.async_policy);
        read_opt(l, "gui_ring_buffer_lines", cfg.logging.gui_ring_buffer_lines);
    }

    if (root.contains("ui")) {
        const auto& u = root.at("ui");
        read_opt(u, "framework", cfg.ui.framework);
        read_opt(u, "theme", cfg.ui.theme);
        read_opt(u, "jarvis_backdrop_enabled", cfg.ui.jarvis_backdrop_enabled);
        read_opt(u, "jarvis_backdrop_opacity", cfg.ui.jarvis_backdrop_opacity);
        read_opt(u, "jarvis_fps", cfg.ui.jarvis_fps);
        read_opt(u, "snapshot_hz", cfg.ui.snapshot_hz);
        read_opt(u, "layout_file", cfg.ui.layout_file);
    }

    if (root.contains("strategies") && root.at("strategies").is_array()) {
        for (const auto& item : root.at("strategies")) {
            if (!item.is_object()) {
                continue;
            }
            StrategyInstanceConfig sc;
            read_opt(item, "strategy_id", sc.strategy_id);
            read_opt(item, "type", sc.type);
            read_opt(item, "label", sc.label);
            read_opt(item, "account_server", sc.account_server);
            read_opt(item, "account_login", sc.account_login);
            read_opt(item, "symbol", sc.symbol);
            read_opt(item, "timeframe", sc.timeframe);
            read_opt(item, "enabled", sc.enabled);
            if (item.contains("params") && item.at("params").is_object()) {
                sc.params = item.at("params");
            }
            cfg.strategies.push_back(std::move(sc));
        }
    }

    if (root.contains("scheduler")) {
        const auto& s = root.at("scheduler");
        if (s.contains("default_policy")) {
            const auto pol = s.at("default_policy").get<std::string>();
            if (pol == "PER_BOT_CAPITAL_ADMISSION") {
                cfg.scheduler.default_policy = bot26::scheduler::SuspensionPolicy::PerBotCapitalAdmission;
            } else {
                cfg.scheduler.default_policy = bot26::scheduler::SuspensionPolicy::StrictGlobalSuspend;
            }
        }
        read_opt(s, "max_active_slots_demo", cfg.scheduler.max_active_slots_demo);
        read_opt(s, "k_max_live", cfg.scheduler.k_max_live);
        read_opt(s, "max_bots_per_symbol", cfg.scheduler.max_bots_per_symbol);
        read_opt(s, "lease_timeout_sec", cfg.scheduler.lease_timeout_sec);
        if (s.contains("arbitration_weights")) {
            const auto& w = s.at("arbitration_weights");
            read_opt(w, "w_distance", cfg.scheduler.arbitration_weights.w_distance);
            read_opt(w, "w_rr", cfg.scheduler.arbitration_weights.w_rr);
            read_opt(w, "w_efficiency", cfg.scheduler.arbitration_weights.w_efficiency);
            read_opt(w, "w_sentiment", cfg.scheduler.arbitration_weights.w_sentiment);
        }
    }

    if (root.contains("capital_model")) {
        const auto& c = root.at("capital_model");
        read_opt(c, "bot_capital_base_eur", cfg.capital_model.bot_capital_base_eur);
        read_opt(c, "capital_cap_eur", cfg.capital_model.capital_cap_eur);
        read_opt(c, "capital_min_eur", cfg.capital_model.capital_min_eur);
        read_opt(c, "capital_max_eur", cfg.capital_model.capital_max_eur);
        read_opt(c, "risk_per_trade_pct", cfg.capital_model.risk_per_trade_pct);
        read_opt(c, "ccy_dir_cap_pct", cfg.capital_model.ccy_dir_cap_pct);
    }

    if (root.contains("promotion_gate")) {
        const auto& p = root.at("promotion_gate");
        read_opt(p, "min_closed_trades", cfg.promotion_gate.min_closed_trades);
        read_opt(p, "min_active_days", cfg.promotion_gate.min_active_days);
        read_opt(p, "min_profit_factor", cfg.promotion_gate.min_profit_factor);
        read_opt(p, "max_drawdown_pct", cfg.promotion_gate.max_drawdown_pct);
        read_opt(p, "min_sqn", cfg.promotion_gate.min_sqn);
        read_opt(p, "max_drift_vs_replay_pct", cfg.promotion_gate.max_drift_vs_replay_pct);
        read_opt(p, "max_critical_errors", cfg.promotion_gate.max_critical_errors);
        read_opt(p, "min_capital_eur", cfg.promotion_gate.min_capital_eur);
        read_opt(p, "auto_promote_to_live", cfg.promotion_gate.auto_promote_to_live);
    }

    if (root.contains("auto_demotion")) {
        const auto& d = root.at("auto_demotion");
        read_opt(d, "consecutive_sl_limit", cfg.auto_demotion.consecutive_sl_limit);
        read_opt(d, "max_bot_drawdown_pct", cfg.auto_demotion.max_bot_drawdown_pct);
        read_opt(d, "rolling_20_pf_floor", cfg.auto_demotion.rolling_20_pf_floor);
    }

    if (root.contains("cluster")) {
        const auto& cl = root.at("cluster");
        read_opt(cl, "primary_node_id", cfg.cluster.primary_node_id);
        read_opt(cl, "primary_url", cfg.cluster.primary_url);
        read_opt(cl, "model", cfg.cluster.model);
        read_opt(cl, "temperature", cfg.cluster.temperature);
        read_opt(cl, "format", cfg.cluster.format);
        read_opt(cl, "ttl_ms", cfg.cluster.ttl_ms);
        read_opt(cl, "heartbeat_ms", cfg.cluster.heartbeat_ms);
        read_opt(cl, "degraded_threshold", cfg.cluster.degraded_threshold);
        read_opt(cl, "offline_threshold", cfg.cluster.offline_threshold);
        read_opt(cl, "allowlist", cfg.cluster.allowlist);
    }

    if (root.contains("managed_strategy_ids")) {
        const auto& m = root.at("managed_strategy_ids");
        read_opt(m, "min", cfg.managed_strategy_ids.min);
        read_opt(m, "max", cfg.managed_strategy_ids.max);
    }

    validate_config(cfg);
    return cfg;
}

AppConfig load_config_from_file(const std::filesystem::path& file_path) {
    std::ifstream ifs(file_path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        throw std::runtime_error("Impossibile aprire il file di configurazione: " + file_path.string());
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return load_config_from_string(oss.str());
}

bool validate_account_config(const AccountConfig& acc, std::string& err_out) {
    if (acc.server.empty()) {
        err_out = "Server MT5 obbligatorio";
        return false;
    }
    if (acc.login < 0) {
        err_out = "Login MT5 deve essere >= 0 (0 = wildcard)";
        return false;
    }
    if (acc.failsafe.action != "NONE" &&
        acc.failsafe.action != "FREEZE" &&
        acc.failsafe.action != "CLOSE_OWN") {
        err_out = "Fail-safe non valido (atteso NONE, FREEZE o CLOSE_OWN)";
        return false;
    }
    if (acc.failsafe.ping_timeout_ms < 1000) {
        err_out = "ping_timeout_ms deve essere >= 1000";
        return false;
    }
    for (const auto id : acc.managed_strategy_ids) {
        if (id < kMinStrategyId || id > kMaxStrategyId) {
            err_out = "managed_strategy_ids contiene ID fuori intervallo 1..1023";
            return false;
        }
    }
    err_out.clear();
    return true;
}

void save_strategies_to_config_file(
    const std::filesystem::path& file_path,
    const std::vector<StrategyInstanceConfig>& strategies) {
    nlohmann::json root = read_or_init_config_root(file_path);

    nlohmann::json arr = nlohmann::json::array();
    for (const auto& sc : strategies) {
        arr.push_back(nlohmann::json{
            {"strategy_id", sc.strategy_id},
            {"type", sc.type},
            {"label", sc.label},
            {"account_server", sc.account_server},
            {"account_login", sc.account_login},
            {"symbol", sc.symbol},
            {"timeframe", sc.timeframe},
            {"enabled", sc.enabled},
            {"params", sc.params.is_object() ? sc.params : nlohmann::json::object()}});
    }
    root["strategies"] = std::move(arr);
    write_config_root_atomic(file_path, root);
}

void save_accounts_to_config_file(
    const std::filesystem::path& file_path,
    const std::vector<AccountConfig>& accounts) {
    for (const auto& acc : accounts) {
        std::string err;
        if (!validate_account_config(acc, err)) {
            throw std::runtime_error("AccountConfig non valido: " + err);
        }
    }

    nlohmann::json root = read_or_init_config_root(file_path);
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& acc : accounts) {
        arr.push_back(nlohmann::json{
            {"server", acc.server},
            {"login", acc.login},
            {"label", acc.label},
            {"enabled", acc.enabled},
            {"trading_enabled", acc.trading_enabled},
            {"managed_strategy_ids", acc.managed_strategy_ids},
            {"symbol_whitelist", acc.symbol_whitelist},
            {"failsafe", nlohmann::json{
                             {"action", acc.failsafe.action},
                             {"ping_timeout_ms", acc.failsafe.ping_timeout_ms}}}});
    }
    root["accounts"] = std::move(arr);
    write_config_root_atomic(file_path, root);
}

bool AppConfig::validate() const noexcept {
    bot26::core::AppConfig helper{
        scheduler,
        capital_model,
        promotion_gate,
        auto_demotion,
        cluster,
        managed_strategy_ids
    };
    return helper.validate();
}

}  // namespace cpp_terminal::core

namespace bot26::core {

bool AppConfig::validate() const noexcept {
    // 1. Scheduler validation
    if (scheduler.max_active_slots_demo < 1 || scheduler.max_active_slots_demo > 200) {
        return false;
    }
    if (scheduler.k_max_live < 1 || scheduler.k_max_live > 10) {
        return false;
    }
    if (scheduler.max_bots_per_symbol < 1 || scheduler.max_bots_per_symbol > 50) {
        return false;
    }
    if (scheduler.lease_timeout_sec < 1 || scheduler.lease_timeout_sec > 60) {
        return false;
    }

    // Arbitration weights check
    const auto& w = scheduler.arbitration_weights;
    if (w.w_distance < 0.0 || w.w_rr < 0.0 || w.w_efficiency < 0.0 || w.w_sentiment < 0.0) {
        return false;
    }

    // 2. Capital Model validation
    if (capital_model.bot_capital_base_eur <= 0.0 || capital_model.capital_cap_eur <= 0.0) {
        return false;
    }
    if (capital_model.capital_min_eur <= 0.0 || capital_model.capital_min_eur > capital_model.bot_capital_base_eur) {
        return false;
    }
    if (capital_model.capital_max_eur < capital_model.bot_capital_base_eur) {
        return false;
    }
    if (capital_model.risk_per_trade_pct <= 0.0 || capital_model.risk_per_trade_pct > 5.0) {
        return false;
    }
    if (capital_model.ccy_dir_cap_pct <= 0.0 || capital_model.ccy_dir_cap_pct > 50.0) {
        return false;
    }

    // 3. Promotion Gate validation
    if (promotion_gate.min_closed_trades < 1 || promotion_gate.min_active_days < 1) {
        return false;
    }
    if (promotion_gate.min_profit_factor < 1.0 || promotion_gate.max_drawdown_pct <= 0.0 || promotion_gate.max_drawdown_pct > 50.0) {
        return false;
    }
    if (promotion_gate.min_sqn <= 0.0 || promotion_gate.min_capital_eur < capital_model.capital_min_eur) {
        return false;
    }

    // 4. Auto Demotion validation
    if (auto_demotion.consecutive_sl_limit < 1 || auto_demotion.max_bot_drawdown_pct <= 0.0) {
        return false;
    }
    if (auto_demotion.rolling_20_pf_floor <= 0.0) {
        return false;
    }

    // 5. Cluster & Allowlist
    if (cluster.primary_url.empty() || cluster.model.empty()) {
        return false;
    }
    if (cluster.allowlist.empty()) {
        return false;
    }
    for (const auto& ip : cluster.allowlist) {
        if (ip == "0.0.0.0") {
            return false;
        }
    }

    // 6. Strategy IDs
    if (managed_strategy_ids.min < 101 || managed_strategy_ids.max > 399 || managed_strategy_ids.min > managed_strategy_ids.max) {
        return false;
    }

    return true;
}

} // namespace bot26::core
