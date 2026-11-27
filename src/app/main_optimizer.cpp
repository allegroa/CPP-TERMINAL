#include "analytics/optimizer.hpp"
#include "analytics/performance_report.hpp"
#include "bridge/replay_adapter.hpp"
#include "core/config.hpp"
#include "core/crash_handler.hpp"
#include "core/logger.hpp"
#include "core/types.hpp"
#include "strategy/params_loader.hpp"
#include "strategy/strategy_factory.hpp"

#include <spdlog/spdlog.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

std::string default_data_root() {
    return "E:/Software/CPP-TERMINAL/data";
}

std::optional<std::filesystem::path> get_common_cpp_history_dir() {
#ifdef _WIN32
    char* appdata_buf = nullptr;
    std::size_t appdata_len = 0u;
    if (_dupenv_s(&appdata_buf, &appdata_len, "APPDATA") == 0 && appdata_buf != nullptr) {
        const std::filesystem::path common_hist =
            std::filesystem::path(appdata_buf) / "MetaQuotes" / "Terminal" / "Common" / "Files" / "cpp_history";
        std::free(appdata_buf);
        return common_hist;
    }
#endif
    return std::nullopt;
}

std::optional<std::filesystem::path> auto_detect_history_csv(const std::string& symbol) {
    std::vector<std::filesystem::path> candidates;
    candidates.emplace_back("E:/Software/CPP-TERMINAL/data/history/" + symbol + "_M1.csv");
    candidates.emplace_back("E:/Software/CPP-TERMINAL/data/history/" + symbol + "_ticks.csv");

    if (const auto common_hist = get_common_cpp_history_dir(); common_hist.has_value()) {
        candidates.push_back(*common_hist / (symbol + "_M1.csv"));
        candidates.push_back(*common_hist / (symbol + "_ticks.csv"));
    }

    std::error_code ec;
    for (const auto& p : candidates) {
        if (std::filesystem::exists(p, ec) && std::filesystem::file_size(p, ec) > 0u) {
            return p;
        }
    }
    return std::nullopt;
}

bool is_file_stale(const std::filesystem::path& p, int max_age_hours) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec) || std::filesystem::file_size(p, ec) <= 100u) {
        return true;
    }
    if (max_age_hours <= 0) {
        return true;
    }
    const auto ftime = std::filesystem::last_write_time(p, ec);
    if (ec) {
        return true;
    }
    const auto now = std::filesystem::file_time_type::clock::now();
    const auto age = std::chrono::duration_cast<std::chrono::hours>(now - ftime).count();
    return age >= static_cast<long long>(max_age_hours);
}

std::optional<std::filesystem::path> auto_fetch_history_via_bridge(
    const std::string& symbol,
    int days_back) {
    std::error_code ec;
    const auto common_hist_opt = get_common_cpp_history_dir();
    if (!common_hist_opt.has_value()) {
        return std::nullopt;
    }
    const auto& common_hist = *common_hist_opt;
    std::filesystem::create_directories(common_hist, ec);

    const std::filesystem::path done_file = common_hist / "export_done.txt";
    const std::filesystem::path req_file = common_hist / "export_request.txt";
    const std::filesystem::path common_csv = common_hist / (symbol + "_M1.csv");
    std::filesystem::remove(done_file, ec);

    {
        std::ofstream rfs(req_file, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!rfs.is_open()) {
            return std::nullopt;
        }
        rfs << symbol << ";" << days_back << "\r\n";
    }

    std::cout << "[AUTO-FETCH] Richiesta export M1 (" << days_back
              << " gg) inviata a BridgeGatewayEA (MT5 Live) per " << symbol << "...\n";

    bool ready = false;
    for (int step = 0; step < 25; ++step) {
        if (std::filesystem::exists(done_file, ec) &&
            std::filesystem::exists(common_csv, ec) &&
            std::filesystem::file_size(common_csv, ec) > 100u) {
            ready = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    if (!ready) {
        std::cerr << "[WARN] Timeout 5s attesa risposta da BridgeGatewayEA (MT5 Live) per "
                  << symbol << "\n";
        return std::nullopt;
    }

    const std::filesystem::path local_dir = "E:/Software/CPP-TERMINAL/data/history";
    std::filesystem::create_directories(local_dir, ec);
    const std::filesystem::path local_csv = local_dir / (symbol + "_M1.csv");
    std::filesystem::copy_file(common_csv, local_csv, std::filesystem::copy_options::overwrite_existing, ec);
    const auto sz = std::filesystem::file_size(ec ? common_csv : local_csv, ec);
    std::cout << "[AUTO-FETCH] Storico Tickmill pronto: " << (ec ? common_csv.string() : local_csv.string())
              << " (" << sz << " bytes)\n";
    return ec ? common_csv : local_csv;
}

bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0u; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool icontains_ascii(std::string_view hay, std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    if (hay.size() < needle.size()) {
        return false;
    }
    for (std::size_t i = 0u; i + needle.size() <= hay.size(); ++i) {
        if (iequals_ascii(hay.substr(i, needle.size()), needle)) {
            return true;
        }
    }
    return false;
}

int broker_dir_tier(const std::string& broker_name) noexcept {
    if (iequals_ascii(broker_name, "TickmillEU-Live")) {
        return 0;
    }
    if (iequals_ascii(broker_name, "TickmillEU-Demo")) {
        return 1;
    }
    if (icontains_ascii(broker_name, "tickmill")) {
        return 2;
    }
    return 3;
}

std::optional<int> try_parse_year_stem(const std::string& stem) noexcept {
    if (stem.size() != 4u) {
        return std::nullopt;
    }
    int yr = 0;
    for (char ch : stem) {
        if (ch < '0' || ch > '9') {
            return std::nullopt;
        }
        yr = yr * 10 + (ch - '0');
    }
    if (yr < 2000 || yr > 2100) {
        return std::nullopt;
    }
    return yr;
}

bool is_hcc_v502_readable(const std::filesystem::path& p) noexcept {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    std::uint8_t hdr[4]{};
    if (!ifs.read(reinterpret_cast<char*>(hdr), 4)) {
        return false;
    }
    const std::uint32_t magic = static_cast<std::uint32_t>(hdr[0]) |
                                (static_cast<std::uint32_t>(hdr[1]) << 8u) |
                                (static_cast<std::uint32_t>(hdr[2]) << 16u) |
                                (static_cast<std::uint32_t>(hdr[3]) << 24u);
    return magic == 502u;
}

std::vector<std::filesystem::path> auto_discover_mt5_hcc_files(
    const std::string& symbol,
    int history_days) {
    std::vector<std::filesystem::path> out;
#ifdef _WIN32
    char* appdata_buf = nullptr;
    std::size_t appdata_len = 0u;
    if (_dupenv_s(&appdata_buf, &appdata_len, "APPDATA") != 0 || appdata_buf == nullptr) {
        return out;
    }
    const std::filesystem::path root =
        std::filesystem::path(appdata_buf) / "MetaQuotes" / "Terminal";
    std::free(appdata_buf);

    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
        return out;
    }

    const auto now_tt = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm now_tm{};
    gmtime_s(&now_tm, &now_tt);
    const int now_year = now_tm.tm_year + 1900;
    const int years_back = std::max(1, (std::max(1, history_days) + 364) / 365);
    const int min_year = now_year - years_back;

    struct HccCand {
        int tier = 3;
        int year = 0;
        std::uintmax_t size = 0u;
        std::filesystem::path path;
    };
    std::vector<HccCand> cands;
    bool has_tickmill_tier = false;

    for (const auto& term_ent : std::filesystem::directory_iterator(root, ec)) {
        if (!term_ent.is_directory(ec)) {
            continue;
        }
        const auto bases_dir = term_ent.path() / "bases";
        if (!std::filesystem::is_directory(bases_dir, ec)) {
            continue;
        }
        for (const auto& broker_ent : std::filesystem::directory_iterator(bases_dir, ec)) {
            if (!broker_ent.is_directory(ec)) {
                continue;
            }
            const std::string broker_name = broker_ent.path().filename().string();
            const int tier = broker_dir_tier(broker_name);
            for (const auto& sub_ent : std::filesystem::directory_iterator(broker_ent.path(), ec)) {
                if (!sub_ent.is_directory(ec) || !iequals_ascii(sub_ent.path().filename().string(), "history")) {
                    continue;
                }
                for (const auto& sym_ent : std::filesystem::directory_iterator(sub_ent.path(), ec)) {
                    if (!sym_ent.is_directory(ec) || !iequals_ascii(sym_ent.path().filename().string(), symbol)) {
                        continue;
                    }
                    for (const auto& f_ent : std::filesystem::directory_iterator(sym_ent.path(), ec)) {
                        if (!f_ent.is_regular_file(ec)) {
                            continue;
                        }
                        if (!iequals_ascii(f_ent.path().extension().string(), ".hcc")) {
                            continue;
                        }
                        const auto yr_opt = try_parse_year_stem(f_ent.path().stem().string());
                        if (!yr_opt.has_value() || *yr_opt < min_year) {
                            continue;
                        }
                        const auto fsz = f_ent.file_size(ec);
                        if (ec || fsz < 512ULL * 1024ULL) {
                            continue;
                        }
                        if (!is_hcc_v502_readable(f_ent.path())) {
                            continue;
                        }
                        if (tier <= 2) {
                            has_tickmill_tier = true;
                        }
                        cands.push_back(HccCand{tier, *yr_opt, fsz, f_ent.path()});
                    }
                }
            }
        }
    }

    if (cands.empty()) {
        return out;
    }

    std::map<int, HccCand> best_by_year;
    for (const auto& c : cands) {
        if (has_tickmill_tier && c.tier > 2) {
            continue;
        }
        auto it = best_by_year.find(c.year);
        if (it == best_by_year.end() ||
            c.tier < it->second.tier ||
            (c.tier == it->second.tier &&
             (c.size > it->second.size ||
              (c.size == it->second.size && c.path.string() < it->second.path.string())))) {
            best_by_year[c.year] = c;
        }
    }

    std::vector<HccCand> selected;
    selected.reserve(best_by_year.size());
    for (const auto& [yr, c] : best_by_year) {
        (void)yr;
        selected.push_back(c);
    }
    std::sort(
        selected.begin(),
        selected.end(),
        [](const HccCand& a, const HccCand& b) {
            if (a.tier != b.tier) {
                return a.tier < b.tier;
            }
            return a.year < b.year;
        });
    for (const auto& s : selected) {
        out.push_back(s.path);
    }
#else
    (void)symbol;
    (void)history_days;
#endif
    return out;
}

std::string format_utc_ts(cpp_terminal::core::TimestampMs msc) {
    const std::time_t tt = static_cast<std::time_t>(msc / 1000LL);
    std::tm tm_utc{};
#ifdef _WIN32
    gmtime_s(&tm_utc, &tt);
#else
    gmtime_r(&tt, &tm_utc);
#endif
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M UTC", &tm_utc);
    return std::string(buf);
}

std::optional<std::filesystem::path> auto_detect_space_file(
    const std::string& strategy_type,
    const std::string& symbol) {
    if (strategy_type != "micro_scalper") {
        return std::nullopt;
    }
    std::vector<std::filesystem::path> candidates;
    const std::string sym_tag = (symbol.find("XAU") != std::string::npos) ? "XAUUSD" : symbol;
    candidates.emplace_back(
        "G:/Il mio Drive/GESTIONE TITS/99_PROGETTI/P2606 - Bot26/MICROSCALPER/MS_" + sym_tag + "_Phase1_Coarse.set");
    candidates.emplace_back(
        "E:/Software/CPP-TERMINAL/config/spaces/" + strategy_type + "_" + sym_tag + ".set");

    std::error_code ec;
    for (const auto& p : candidates) {
        if (std::filesystem::exists(p, ec)) {
            return p;
        }
    }
    return std::nullopt;
}

std::string timestamp_slug() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_loc{};
#ifdef _WIN32
    localtime_s(&tm_loc, &tt);
#else
    localtime_r(&tt, &tm_loc);
#endif
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm_loc);
    return std::string(buf);
}

void print_usage() {
    std::cout
        << "Uso: app_optimizer [opzioni]\n"
        << "  --strategy <micro_scalper|night_owl_mr|ema_atr_breakout>\n"
        << "  --symbol <EURUSD|XAUUSD|GBPUSD|...>\n"
        << "  --tf <M1|M5|M15|H1>                 (default M5)\n"
        << "  --data <percorso.csv>               (auto-detect da data/history o FILE_COMMON\\cpp_history)\n"
        << "  --synthetic-bars <N>                (genera N barre M1 sintetiche se assente CSV)\n"
        << "  --space <file.set|file.json>        (auto-detect MS_<SYMBOL>_Phase1_Coarse.set se omesso)\n"
        << "  --mode <auto|genetic|lhs|grid|single> (default auto)\n"
        << "  --threads <N>                       (default 0 = tutti i core logici)\n"
        << "  --pop <N> --gens <N> --max-evals <N> --phase2-evals <N>\n"
        << "  --from <YYYY-MM-DD|ms> --to <YYYY-MM-DD|ms> --is-ratio <0.70>\n"
        << "  --balance <1200> --leverage <30> --commission <6.0> --extra-spread <0.0> --slippage <1.0>\n"
        << "  --min-trades <40> --max-dd <15.0> --seed <42>\n"
        << "  --mt5-exe <path> --history-days <730> --max-history-age-hours <24>\n"
        << "  --refresh-history --no-auto-fetch\n"
        << "  --config <config/app.json> --baseline <params.json|.set> --out-dir <dir>\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    cpp_terminal::analytics::OptimizerConfig opt_cfg;
    opt_cfg.replay_cfg.fidelity = cpp_terminal::bridge::ReplayFidelity::L2_BrokerConstraints;
    opt_cfg.replay_cfg.initial_balance = 1200.0;
    opt_cfg.replay_cfg.leverage = 30;
    opt_cfg.replay_cfg.commission_per_lot_roundtrip = 6.0;
    opt_cfg.replay_cfg.extra_spread_pts = 0.0;
    opt_cfg.replay_cfg.max_slippage_pts = 1.0;
    opt_cfg.replay_cfg.simulated_latency_ms = 25;

    std::filesystem::path config_path = "E:/Software/CPP-TERMINAL/config/app.json";
    if (!std::filesystem::exists(config_path)) {
        config_path = "config/app.json";
    }
    std::filesystem::path mt5_exe = "C:/Program Files/MetaTrader 5 - 2/terminal64.exe";
    (void)mt5_exe;
    int history_days = 730;
    int max_history_age_hours = 24;
    bool refresh_history = false;
    bool no_auto_fetch = false;
    std::optional<std::filesystem::path> data_csv;
    std::optional<std::filesystem::path> space_path;
    std::optional<std::filesystem::path> baseline_path;
    std::optional<std::filesystem::path> out_dir;
    std::string tf_str = "M5";
    int synthetic_bars = 0;
    bool verbose = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto need_val = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                throw std::runtime_error(std::string("Valore mancante per ") + flag);
            }
            return argv[++i];
        };
        try {
            if (arg == "--help" || arg == "-h") {
                print_usage();
                return 0;
            } else if (arg == "--strategy") {
                opt_cfg.strategy_type = need_val("--strategy");
            } else if (arg == "--symbol") {
                opt_cfg.symbol = need_val("--symbol");
            } else if (arg == "--tf") {
                tf_str = need_val("--tf");
            } else if (arg == "--data") {
                data_csv = need_val("--data");
            } else if (arg == "--synthetic-bars") {
                synthetic_bars = std::stoi(need_val("--synthetic-bars"));
            } else if (arg == "--space") {
                space_path = need_val("--space");
            } else if (arg == "--mode") {
                opt_cfg.mode = need_val("--mode");
            } else if (arg == "--threads") {
                opt_cfg.threads = static_cast<std::size_t>(std::stoul(need_val("--threads")));
            } else if (arg == "--pop") {
                opt_cfg.population_size = static_cast<std::size_t>(std::stoul(need_val("--pop")));
            } else if (arg == "--gens") {
                opt_cfg.generations = static_cast<std::size_t>(std::stoul(need_val("--gens")));
            } else if (arg == "--max-evals") {
                opt_cfg.max_evals = static_cast<std::size_t>(std::stoul(need_val("--max-evals")));
            } else if (arg == "--phase2-evals") {
                opt_cfg.phase2_max_evals = static_cast<std::size_t>(std::stoul(need_val("--phase2-evals")));
            } else if (arg == "--from") {
                const auto parsed = cpp_terminal::analytics::parse_utc_date_or_ms(need_val("--from"));
                if (!parsed.has_value()) {
                    std::cerr << "[ERRORE] Data --from non valida\n";
                    return 2;
                }
                opt_cfg.from_msc = *parsed;
            } else if (arg == "--to") {
                const auto parsed = cpp_terminal::analytics::parse_utc_date_or_ms(need_val("--to"));
                if (!parsed.has_value()) {
                    std::cerr << "[ERRORE] Data --to non valida\n";
                    return 2;
                }
                opt_cfg.to_msc = *parsed;
            } else if (arg == "--is-ratio") {
                opt_cfg.is_ratio = std::stod(need_val("--is-ratio"));
            } else if (arg == "--balance") {
                opt_cfg.replay_cfg.initial_balance = std::stod(need_val("--balance"));
            } else if (arg == "--leverage") {
                opt_cfg.replay_cfg.leverage = std::stoi(need_val("--leverage"));
            } else if (arg == "--commission") {
                opt_cfg.replay_cfg.commission_per_lot_roundtrip = std::stod(need_val("--commission"));
            } else if (arg == "--extra-spread") {
                opt_cfg.replay_cfg.extra_spread_pts = std::stod(need_val("--extra-spread"));
            } else if (arg == "--slippage") {
                opt_cfg.replay_cfg.max_slippage_pts = std::stod(need_val("--slippage"));
            } else if (arg == "--latency") {
                opt_cfg.replay_cfg.simulated_latency_ms = std::stoi(need_val("--latency"));
            } else if (arg == "--min-trades") {
                opt_cfg.min_trades = static_cast<std::uint64_t>(std::stoull(need_val("--min-trades")));
            } else if (arg == "--max-dd") {
                opt_cfg.max_dd_pct = std::stod(need_val("--max-dd"));
            } else if (arg == "--seed") {
                opt_cfg.seed = static_cast<std::uint64_t>(std::stoull(need_val("--seed")));
                opt_cfg.replay_cfg.seed = opt_cfg.seed;
            } else if (arg == "--mt5-exe") {
                mt5_exe = need_val("--mt5-exe");
            } else if (arg == "--history-days") {
                history_days = std::stoi(need_val("--history-days"));
            } else if (arg == "--max-history-age-hours") {
                max_history_age_hours = std::stoi(need_val("--max-history-age-hours"));
            } else if (arg == "--refresh-history") {
                refresh_history = true;
            } else if (arg == "--no-auto-fetch") {
                no_auto_fetch = true;
            } else if (arg == "--config") {
                config_path = need_val("--config");
            } else if (arg == "--baseline") {
                baseline_path = need_val("--baseline");
            } else if (arg == "--out-dir") {
                out_dir = need_val("--out-dir");
            } else if (arg == "--verbose") {
                verbose = true;
            } else {
                std::cerr << "[ERRORE] Argomento sconosciuto: " << arg << "\n";
                print_usage();
                return 2;
            }
        } catch (const std::exception& ex) {
            std::cerr << "[ERRORE] Argomento non valido: " << ex.what() << "\n";
            return 2;
        }
    }

    opt_cfg.timeframe = cpp_terminal::market::parse_timeframe(tf_str);

    cpp_terminal::core::AppConfig app_cfg;
    if (std::filesystem::exists(config_path)) {
        try {
            app_cfg = cpp_terminal::core::load_config_from_file(config_path);
        } catch (const std::exception& ex) {
            std::cerr << "[ERRORE] Config non valida: " << ex.what() << "\n";
            return 1;
        }
    }
    opt_cfg.risk_app_cfg = app_cfg;
    // Assicura che i limiti di rischio per il simulatore consentano esposizioni coerenti
    opt_cfg.risk_app_cfg.risk.max_daily_dd_pct = std::max(opt_cfg.risk_app_cfg.risk.max_daily_dd_pct, 10.0);
    opt_cfg.risk_app_cfg.risk.max_consecutive_sl = std::max(opt_cfg.risk_app_cfg.risk.max_consecutive_sl, 5);
    opt_cfg.risk_app_cfg.risk.max_orders_per_minute = std::max(opt_cfg.risk_app_cfg.risk.max_orders_per_minute, 20);

    cpp_terminal::core::install_crash_dump_handler(app_cfg.logging.directory, "optimizer");
    auto log_ring = std::make_shared<cpp_terminal::core::GuiLogRingBuffer>(1000u);
    auto log_cfg = app_cfg.logging;
    log_cfg.level = verbose ? "info" : "warn";
    cpp_terminal::core::init_logging(log_cfg, log_ring);

    auto proto = cpp_terminal::strategy::StrategyFactory::create(opt_cfg.strategy_type, 1u);
    if (!proto) {
        std::cerr << "[ERRORE] Strategia non supportata: " << opt_cfg.strategy_type << "\n";
        cpp_terminal::core::shutdown_logging();
        return 2;
    }
    opt_cfg.base_params = proto->default_params();

    // Carica SymbolSpec reale da telemetry.db se disponibile
    cpp_terminal::market::SymbolSpec spec = cpp_terminal::analytics::default_symbol_spec(opt_cfg.symbol);
    bool spec_from_db = false;
    if (const auto db_spec = cpp_terminal::analytics::load_symbol_spec_from_telemetry_db(
            app_cfg.databases.telemetry_path, opt_cfg.symbol);
        db_spec.has_value()) {
        spec = *db_spec;
        spec_from_db = true;
    }

    // Carica spazio di ricerca
    if (!space_path.has_value()) {
        space_path = auto_detect_space_file(opt_cfg.strategy_type, opt_cfg.symbol);
    }
    if (space_path.has_value()) {
        const auto sp_res = cpp_terminal::strategy::load_search_space_from_file(
            *space_path, opt_cfg.strategy_type, opt_cfg.base_params);
        if (!sp_res.ok) {
            std::cerr << "[ERRORE] Spazio di ricerca non valido (" << space_path->string()
                      << "): " << sp_res.error << "\n";
            cpp_terminal::core::shutdown_logging();
            return 2;
        }
        opt_cfg.base_params = sp_res.base_params;
        opt_cfg.ranges = sp_res.ranges;
    } else {
        opt_cfg.ranges = cpp_terminal::analytics::default_search_space_for(opt_cfg.strategy_type, opt_cfg.symbol);
    }

    // Carica eventuale baseline (da --baseline oppure dalla strategia matching in config/app.json)
    std::optional<nlohmann::json> baseline_params;
    if (baseline_path.has_value()) {
        const auto bl_res = cpp_terminal::strategy::load_strategy_params_from_file(
            *baseline_path, opt_cfg.strategy_type, opt_cfg.base_params);
        if (bl_res.ok) {
            baseline_params = bl_res.params;
        }
    } else {
        for (const auto& sc : app_cfg.strategies) {
            if (sc.type == opt_cfg.strategy_type && sc.symbol == opt_cfg.symbol) {
                baseline_params = sc.params;
                break;
            }
        }
    }

    // Carica serie storica tick, M1 CSV o file binari nativi MT5 .hcc (100% autonomo)
    std::vector<cpp_terminal::protocol::TickMsg> ticks;
    std::string data_src;
    if (data_csv.has_value()) {
        try {
            std::error_code ec;
            if (std::filesystem::is_directory(*data_csv, ec)) {
                std::vector<std::filesystem::path> hcc_files;
                for (const auto& ent : std::filesystem::directory_iterator(*data_csv, ec)) {
                    if (ent.is_regular_file(ec) &&
                        iequals_ascii(ent.path().extension().string(), ".hcc") &&
                        is_hcc_v502_readable(ent.path())) {
                        hcc_files.push_back(ent.path());
                    }
                }
                std::sort(hcc_files.begin(), hcc_files.end());
                ticks = cpp_terminal::bridge::ReplayAdapter::load_mt5_hcc_files_as_ticks(
                    hcc_files, opt_cfg.symbol, spec.point, opt_cfg.from_msc, opt_cfg.to_msc);
                data_src = "MT5_HCC_DIR(" + data_csv->string() + ", " + std::to_string(hcc_files.size()) + " file)";
            } else if (iequals_ascii(data_csv->extension().string(), ".hcc")) {
                ticks = cpp_terminal::bridge::ReplayAdapter::load_mt5_hcc_file_as_ticks(
                    *data_csv, opt_cfg.symbol, spec.point, opt_cfg.from_msc, opt_cfg.to_msc);
                data_src = data_csv->string();
            } else {
                const double def_spr = 10.0 * spec.point;
                ticks = cpp_terminal::bridge::ReplayAdapter::load_ticks_or_bars_auto(
                    *data_csv, opt_cfg.symbol, spec.point, def_spr);
                data_src = data_csv->string();
            }
        } catch (const std::exception& ex) {
            std::cerr << "[ERRORE] Caricamento dati fallito: " << ex.what() << "\n";
            cpp_terminal::core::shutdown_logging();
            return 2;
        }
    } else if (synthetic_bars > 0) {
        ticks = cpp_terminal::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
            opt_cfg.symbol, 1735689600000LL, synthetic_bars,
            (spec.digits == 2 ? 2650.0 : 1.10000), spec.point);
        data_src = "SYNTHETIC(" + std::to_string(synthetic_bars) + " barre M1)";
    } else {
        const auto existing_csv = auto_detect_history_csv(opt_cfg.symbol);
        if (existing_csv.has_value() && !refresh_history && !is_file_stale(*existing_csv, max_history_age_hours)) {
            data_csv = existing_csv;
        } else {
            const auto hcc_files = auto_discover_mt5_hcc_files(opt_cfg.symbol, history_days);
            if (!hcc_files.empty()) {
                cpp_terminal::core::TimestampMs cutoff_msc = 0;
                if (opt_cfg.from_msc > 0) {
                    cutoff_msc = opt_cfg.from_msc - 7LL * 86400000LL;
                } else {
                    const auto now_msc = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    cutoff_msc = now_msc - static_cast<cpp_terminal::core::TimestampMs>(std::max(1, history_days)) * 86400000LL;
                }
                ticks = cpp_terminal::bridge::ReplayAdapter::load_mt5_hcc_files_as_ticks(
                    hcc_files, opt_cfg.symbol, spec.point, cutoff_msc, opt_cfg.to_msc);
                if (!ticks.empty()) {
                    std::cout << "[HCC-DISCOVERY] Caricati " << hcc_files.size() << " file .hcc per " << opt_cfg.symbol << ":\n";
                    std::string names;
                    for (std::size_t idx = 0u; idx < hcc_files.size(); ++idx) {
                        std::cout << "  - " << hcc_files[idx].string() << "\n";
                        if (idx > 0u) {
                            names += ",";
                        }
                        names += hcc_files[idx].filename().string();
                    }
                    std::cout << "[HCC-DISCOVERY] Range caricato: " << format_utc_ts(ticks.front().time_msc)
                              << " .. " << format_utc_ts(ticks.back().time_msc)
                              << " (" << ticks.size() << " tick)\n";
                    data_src = "MT5_HCC(" + std::to_string(hcc_files.size()) + " file: " + names + ")";
                }
            }
        }

        if (ticks.empty()) {
            if (!data_csv.has_value() && !no_auto_fetch) {
                data_csv = auto_fetch_history_via_bridge(opt_cfg.symbol, history_days);
            }
            if (!data_csv.has_value() && existing_csv.has_value()) {
                data_csv = existing_csv;
                std::cerr << "[WARN] Fallback su cache CSV locale: " << data_csv->string() << "\n";
            }
            if (data_csv.has_value()) {
                try {
                    const double def_spr = 10.0 * spec.point;
                    ticks = cpp_terminal::bridge::ReplayAdapter::load_ticks_or_bars_auto(
                        *data_csv, opt_cfg.symbol, spec.point, def_spr);
                    data_src = data_csv->string();
                } catch (const std::exception& ex) {
                    std::cerr << "[ERRORE] Caricamento CSV fallito: " << ex.what() << "\n";
                    cpp_terminal::core::shutdown_logging();
                    return 2;
                }
            } else {
                std::cerr << "[ERRORE] Nessuno storico (.hcc v502 o CSV) trovato per " << opt_cfg.symbol
                          << ". Passa --data <file.csv|.hcc>.\n";
                cpp_terminal::core::shutdown_logging();
                return 2;
            }
        }
    }

    if (ticks.empty()) {
        std::cerr << "[ERRORE] Serie tick vuota da " << data_src << "\n";
        cpp_terminal::core::shutdown_logging();
        return 2;
    }

    std::cout << "=== CPP-TERMINAL // APP_OPTIMIZER C++20 ===\n"
              << "Strategia: " << opt_cfg.strategy_type << " | Simbolo: " << opt_cfg.symbol
              << " [" << tf_str << "] | Spec: " << (spec_from_db ? "telemetry.db" : "default")
              << " (pt=" << spec.point << ", digits=" << spec.digits << ")\n"
              << "Dati: " << data_src << " (" << ticks.size() << " tick)\n"
              << "Spazio: " << (space_path.has_value() ? space_path->string() : "default_nativo")
              << " (" << opt_cfg.ranges.size() << " parametri attivi) | Modo: " << opt_cfg.mode << "\n"
              << "Broker Sim L2: Balance=" << opt_cfg.replay_cfg.initial_balance
              << " | Lev=1:" << opt_cfg.replay_cfg.leverage
              << " | Comm=" << opt_cfg.replay_cfg.commission_per_lot_roundtrip << "/lot\n";

    opt_cfg.progress_cb = [](std::string_view phase, std::size_t done, std::size_t total) {
        std::cout << "\r[" << phase << "] " << done << "/" << total << std::flush;
        if (done == total) {
            std::cout << "\n";
        }
    };

    const auto res = cpp_terminal::analytics::run_optimization(opt_cfg, spec, ticks, baseline_params);

    if (!out_dir.has_value()) {
        out_dir = std::filesystem::path(default_data_root()) / "optimizations" /
                  (opt_cfg.strategy_type + "_" + opt_cfg.symbol + "_" + timestamp_slug());
    }
    cpp_terminal::analytics::write_optimization_artifacts(*out_dir, opt_cfg, res);

    if (res.validation.promoted) {
        const std::filesystem::path cand_path =
            std::filesystem::path("E:/Software/CPP-TERMINAL/config/candidates") /
            (opt_cfg.strategy_type + "_" + opt_cfg.symbol + "_candidate.json");
        cpp_terminal::strategy::save_strategy_params_to_json_file(cand_path, res.winner.params);
        std::cout << "[CANDIDATO SALVATO] " << cand_path.string() << "\n";
    }

    std::cout << std::fixed << std::setprecision(2)
              << "\n--- RISULTATO OTTIMIZZAZIONE ---\n"
              << "Valutazioni Totali: " << res.total_evals
              << " | Tempo: " << (res.elapsed_ms / 1000.0) << " s"
              << " | Throughput: " << res.aggregate_tps << " ticks/s\n"
              << "IS     : Trades=" << res.winner.trades
              << " | WR=" << res.winner.wr_pct << "%"
              << " | PF=" << res.winner.pf
              << " | NetPnL=" << res.winner.net_pnl
              << " | MaxDD=" << res.winner.max_dd_pct << "%"
              << " | PlateauScore=" << res.winner.plateau_score
              << " (nb=" << res.winner.neighbor_count << ", nb_pf=" << res.winner.neighbor_mean_pf << ")\n"
              << "OOS    : Trades=" << res.validation.oos_eval.trades
              << " | WR=" << res.validation.oos_eval.wr_pct << "%"
              << " | PF=" << res.validation.oos_eval.pf
              << " | NetPnL=" << res.validation.oos_eval.net_pnl
              << " | MaxDD=" << res.validation.oos_eval.max_dd_pct << "%"
              << " | Sharpe=" << res.validation.oos_eval.sharpe << "\n"
              << "Stress : Trades=" << res.validation.stress_eval.trades
              << " | PF=" << res.validation.stress_eval.pf
              << " | NetPnL=" << res.validation.stress_eval.net_pnl
              << " | MaxDD=" << res.validation.stress_eval.max_dd_pct << "%\n";

    if (!res.validation.wf_folds.empty()) {
        std::cout << "WalkFwd:";
        for (std::size_t f = 0u; f < res.validation.wf_folds.size(); ++f) {
            const auto& wf = res.validation.wf_folds[f];
            std::cout << " [F" << (f + 1u) << ": Tr=" << wf.trades
                      << " PF=" << wf.pf << " PnL=" << wf.net_pnl << "]";
        }
        std::cout << "\n";
    }
    if (res.validation.baseline_oos_eval.has_value()) {
        const auto& bl = *res.validation.baseline_oos_eval;
        std::cout << "BaseOOS: Trades=" << bl.trades
                  << " | WR=" << bl.wr_pct << "%"
                  << " | PF=" << bl.pf
                  << " | NetPnL=" << bl.net_pnl
                  << " | MaxDD=" << bl.max_dd_pct << "%\n";
    }
    std::cout << "VERDETTO: " << (res.validation.promoted ? "PROMOTED" : "REJECTED") << "\n";
    for (const auto& reason : res.validation.rejection_reasons) {
        std::cout << "  - Motivo scarto: " << reason << "\n";
    }
    std::cout << "Output : " << out_dir->string() << "\n";

    cpp_terminal::core::shutdown_logging();
    return 0;
}
