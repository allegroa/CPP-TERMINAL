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

}  // namespace cpp_terminal::core
