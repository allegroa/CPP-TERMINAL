#include "analytics/optimizer.hpp"
#include "analytics/performance_report.hpp"
#include "bridge/live_broker_adapter.hpp"
#include "bridge/replay_adapter.hpp"
#include "bridge/runtime_m2_wiring.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/crash_handler.hpp"
#include "core/logger.hpp"
#include "core/secret_store.hpp"
#include "core/types.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "protocol/binary_v2.hpp"
#include "protocol/codec.hpp"
#include "strategy/params_loader.hpp"
#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategy_factory.hpp"
#include "strategy/strategy_host.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <memory>
#include <vector>
#include "market/symbol_spec_cache.hpp"
#include "protocol/frame.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"
#include "storage/sqlite_smoke.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_stop_requested{false};

BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
        g_stop_requested.store(true, std::memory_order_release);
        return TRUE;
    }
    return FALSE;
}

struct CliReplayOptions {
    std::optional<std::filesystem::path> csv_path;
    std::string symbol = "EURUSD";
    std::string strategy_type = "ema_atr_breakout";
    std::string tf_str = "M1";
    std::optional<std::filesystem::path> report_html_path;
    std::optional<std::filesystem::path> params_file;
    std::optional<std::filesystem::path> out_json_path;
    cpp_terminal::core::TimestampMs from_msc = 0;
    cpp_terminal::core::TimestampMs to_msc = 0;
    double balance = 10000.0;
    double commission = 4.0;
    double extra_spread = 2.0;
    double slippage = 3.0;
    bool fast_mode = false;
};

[[nodiscard]] int run_cli_replay(
    const cpp_terminal::core::AppConfig& cfg,
    const CliReplayOptions& opts) {
    cpp_terminal::bridge::ReplayConfig rc;
    rc.fidelity = cpp_terminal::bridge::ReplayFidelity::L2_BrokerConstraints;
    rc.seed = 42u;
    rc.account = cpp_terminal::core::AccountKey{"TickmillEU-Replay", 100001};
    rc.initial_balance = opts.balance;
    rc.commission_per_lot_roundtrip = opts.commission;
    rc.extra_spread_pts = opts.extra_spread;
    rc.max_slippage_pts = opts.slippage;
    rc.from_msc = opts.from_msc;
    rc.to_msc = opts.to_msc;
    rc.fast_mode = opts.fast_mode;
    rc.collect_deals = !opts.fast_mode || opts.report_html_path.has_value();

    const cpp_terminal::market::Timeframe tf = cpp_terminal::market::parse_timeframe(opts.tf_str);
    cpp_terminal::market::SymbolSpec spec = cpp_terminal::analytics::default_symbol_spec(opts.symbol);
    if (const auto db_spec = cpp_terminal::analytics::load_symbol_spec_from_telemetry_db(
            cfg.databases.telemetry_path, opts.symbol);
        db_spec.has_value()) {
        spec = *db_spec;
    }
    const double start_price = (spec.digits == 2) ? 2650.0 : 1.10000;

    std::vector<cpp_terminal::protocol::TickMsg> ticks;
    if (opts.csv_path.has_value()) {
        ticks = cpp_terminal::bridge::ReplayAdapter::load_ticks_or_bars_auto(
            *opts.csv_path, opts.symbol, spec.point, 10.0 * spec.point);
        if (ticks.empty()) {
            std::cerr << "[ERRORE] Nessun tick/barra valido in CSV: " << opts.csv_path->string() << "\n";
            return 2;
        }
    } else {
        const int synth_m1_bars =
            (tf == cpp_terminal::market::Timeframe::M1)
                ? 180
                : std::min(3000, 260 * static_cast<int>(std::max<std::int64_t>(1, static_cast<std::int64_t>(tf) / 60LL)));
        ticks = cpp_terminal::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
            opts.symbol, 1764000000000LL, synth_m1_bars, start_price, spec.point);
    }

    cpp_terminal::bridge::ReplayAdapter replay(rc, cfg);
    replay.register_symbol_spec(spec);

    cpp_terminal::strategy::StrategyHost host(replay.clock(), replay);
    replay.set_order_update_callback(
        [&host](const cpp_terminal::core::AccountKey& acc,
                const cpp_terminal::strategy::StrategyOrderUpdate& upd) {
            host.on_order_update(acc, upd);
        });

    auto strat = cpp_terminal::strategy::StrategyFactory::create(opts.strategy_type, 1u);
    if (!strat) {
        std::cerr << "[ERRORE] Tipo strategia sconosciuto per replay: " << opts.strategy_type << "\n";
        return 2;
    }
    nlohmann::json run_params = strat->default_params();
    if (opts.params_file.has_value()) {
        const auto p_res = cpp_terminal::strategy::load_strategy_params_from_file(
            *opts.params_file, opts.strategy_type, run_params);
        if (!p_res.ok) {
            std::cerr << "[ERRORE] Caricamento parametri fallito: " << p_res.error << "\n";
            return 2;
        }
        run_params = p_res.params;
    }
    std::string err;
    if (!host.register_strategy(
            std::move(strat),
            rc.account,
            opts.symbol,
            tf,
            run_params,
            true,
            err)) {
        std::cerr << "[ERRORE] Registrazione strategia replay fallita: " << err << "\n";
        return 2;
    }

    const auto rep = replay.run_ticks(opts.symbol, tf, ticks, host);
    const auto metrics = cpp_terminal::analytics::compute_performance_metrics(rep);
    std::cout << "REPLAY L2 [" << opts.symbol << "] ticks=" << rep.ticks_processed
              << " bars=" << rep.bars_closed
              << " orders=" << rep.orders_filled << "/" << rep.orders_submitted
              << " rejected=" << rep.orders_rejected
              << " deals=" << rep.deals.size()
              << " balance=" << rep.final_balance
              << " equity=" << rep.final_equity
              << " net_pnl=" << rep.net_pnl
              << " wr_pct=" << rep.win_rate_pct
              << " pf=" << rep.profit_factor
              << " max_dd_pct=" << rep.max_drawdown_pct
              << " sharpe=" << metrics.sharpe_ratio
              << " sortino=" << metrics.sortino_ratio
              << " sqn=" << metrics.sqn
              << " hash=0x" << std::hex << std::uppercase << rep.deterministic_hash << std::dec
              << "\n";
    if (opts.report_html_path.has_value()) {
        cpp_terminal::analytics::write_html_report(
            *opts.report_html_path,
            "Replay Deterministico L2 - " + opts.symbol,
            rep,
            metrics);
        std::cout << "REPORT_HTML_WRITTEN=" << opts.report_html_path->string() << "\n";
        spdlog::info("Report HTML+SVG generato in {}", opts.report_html_path->string());
    }
    if (opts.out_json_path.has_value()) {
        nlohmann::json out_j{
            {"symbol", opts.symbol},
            {"strategy", opts.strategy_type},
            {"timeframe", opts.tf_str},
            {"trades", metrics.trades_total},
            {"wins", metrics.wins},
            {"wr_pct", metrics.win_rate_pct},
            {"net_pnl", metrics.net_pnl},
            {"pf", metrics.profit_factor},
            {"max_dd_pct", metrics.max_drawdown_pct},
            {"sharpe", metrics.sharpe_ratio},
            {"sortino", metrics.sortino_ratio},
            {"sqn", metrics.sqn},
            {"hash", rep.deterministic_hash},
        };
        cpp_terminal::strategy::save_strategy_params_to_json_file(*opts.out_json_path, out_j);
    }
    spdlog::info(
        "Replay L2 {}: ticks={} bars={} orders={}/{} rejected={} balance={:.2f} equity={:.2f} "
        "net_pnl={:.2f} WR={:.1f}% PF={:.2f} MaxDD={:.2f}% SQN={:.2f} hash=0x{:016X}",
        opts.symbol,
        rep.ticks_processed,
        rep.bars_closed,
        rep.orders_filled,
        rep.orders_submitted,
        rep.orders_rejected,
        rep.final_balance,
        rep.final_equity,
        rep.net_pnl,
        rep.win_rate_pct,
        rep.profit_factor,
        rep.max_drawdown_pct,
        metrics.sqn,
        rep.deterministic_hash);
    return 0;
}

[[nodiscard]] int run_cli_backup_db(
    const cpp_terminal::core::AppConfig& cfg,
    const std::filesystem::path& backup_dir) {
    try {
        std::filesystem::create_directories(backup_dir);
        const std::filesystem::path j_src(cfg.databases.journal_path);
        const std::filesystem::path t_src(cfg.databases.telemetry_path);
        const std::filesystem::path j_dst = backup_dir / "journal_backup.db";
        const std::filesystem::path t_dst = backup_dir / "telemetry_backup.db";

        if (std::filesystem::exists(j_src)) {
            cpp_terminal::storage::SqliteDb db;
            db.open(j_src, true);
            db.backup_to(j_dst);
        } else {
            cpp_terminal::storage::IntentJournal j;
            j.open(j_src);
            j.backup_to(j_dst);
            j.close();
        }

        if (std::filesystem::exists(t_src)) {
            cpp_terminal::storage::SqliteDb db;
            db.open(t_src, false);
            db.backup_to(t_dst);
        } else {
            cpp_terminal::storage::PersistenceWriter p;
            p.start(t_src);
            p.flush();
            p.backup_to(t_dst);
            p.stop();
        }

        const auto j_sz = std::filesystem::file_size(j_dst);
        const auto t_sz = std::filesystem::file_size(t_dst);
        std::cout << "BACKUP_DB_OK dir=" << backup_dir.string()
                  << " journal_bytes=" << j_sz
                  << " telemetry_bytes=" << t_sz << "\n";
        spdlog::info("Backup SQLite Online completato in {} (journal={}B, telemetry={}B)",
                     backup_dir.string(), j_sz, t_sz);
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[ERRORE] Backup DB fallito: " << ex.what() << "\n";
        return 2;
    }
}

[[nodiscard]] int run_cli_benchmark(const cpp_terminal::core::AppConfig& cfg) {
    constexpr std::size_t kIterations = 10000u;
    std::vector<double> bin_lat_us;
    bin_lat_us.reserve(kIterations);

    cpp_terminal::protocol::TickMsg tk;
    tk.sym_id = 1u;
    tk.symbol = "EURUSD";
    tk.time_msc = 1764000000000LL;
    tk.bid = 1.10005;
    tk.ask = 1.10017;
    tk.last = 1.10005;
    tk.vol = 12;
    tk.flags = 6u;

    cpp_terminal::protocol::FrameStreamParser parser;
    cpp_terminal::protocol::DecodedMessage decoded;
    cpp_terminal::protocol::TickMsg out_tk;

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0u; i < kIterations; ++i) {
        tk.stream_seq = static_cast<std::uint32_t>(i + 1u);
        tk.time_msc += 100LL;
        const auto s0 = std::chrono::steady_clock::now();
        const auto frame = cpp_terminal::protocol::build_binary_tick_frame(
            cpp_terminal::protocol::Channel::Data, 1u, tk);
        parser.feed(frame);
        std::string err;
        (void)parser.next_message(decoded, err);
        (void)cpp_terminal::protocol::decode_tick_v2(decoded.payload, out_tk);
        const auto s1 = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::micro>(s1 - s0).count();
        bin_lat_us.push_back(us);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double bin_sec = std::max(1e-9, std::chrono::duration<double>(t1 - t0).count());
    std::sort(bin_lat_us.begin(), bin_lat_us.end());
    const double p50_us = bin_lat_us[bin_lat_us.size() / 2u];
    const double p99_us = bin_lat_us[(bin_lat_us.size() * 99u) / 100u];
    const double bin_fps = static_cast<double>(kIterations) / bin_sec;

    cpp_terminal::bridge::ReplayConfig rc;
    rc.fidelity = cpp_terminal::bridge::ReplayFidelity::L2_BrokerConstraints;
    rc.seed = 42u;
    cpp_terminal::market::SymbolSpec spec;
    spec.symbol = "EURUSD";
    spec.digits = 5;
    spec.point = 0.00001;
    spec.tick_size = 0.00001;
    spec.tick_value = 1.0;
    spec.contract_size = 100000.0;
    spec.volume_min = 0.01;
    spec.volume_max = 100.0;
    spec.volume_step = 0.01;
    spec.stops_level = 5;
    spec.trade_mode = 4;

    const auto ticks = cpp_terminal::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1764000000000LL, 2500, 1.10000, 0.00001);
    cpp_terminal::bridge::ReplayAdapter replay(rc, cfg);
    replay.register_symbol_spec(spec);
    cpp_terminal::strategy::StrategyHost host(replay.clock(), replay);
    replay.set_order_update_callback(
        [&host](const cpp_terminal::core::AccountKey& acc,
                const cpp_terminal::strategy::StrategyOrderUpdate& upd) {
            host.on_order_update(acc, upd);
        });
    std::string reg_err;
    auto strat = std::make_unique<cpp_terminal::strategy::EmaAtrStrategy>(1u);
    const auto def_p = strat->default_params();
    (void)host.register_strategy(
        std::move(strat), rc.account, "EURUSD", cpp_terminal::market::Timeframe::M1, def_p, true, reg_err);

    const auto r0 = std::chrono::steady_clock::now();
    const auto rep = replay.run_ticks("EURUSD", cpp_terminal::market::Timeframe::M1, ticks, host);
    const auto r1 = std::chrono::steady_clock::now();
    const double rep_ms = std::chrono::duration<double, std::milli>(r1 - r0).count();
    const double ticks_per_sec =
        static_cast<double>(rep.ticks_processed) / std::max(1e-9, rep_ms / 1000.0);

    // Benchmark Fast Path presorted senza mutex/MarketDataStore/deals
    rc.fast_mode = true;
    rc.collect_deals = false;
    cpp_terminal::bridge::ReplayAdapter fast_replay(rc, cfg);
    fast_replay.register_symbol_spec(spec);
    cpp_terminal::strategy::StrategyHost fast_host(fast_replay.clock(), fast_replay);
    fast_replay.set_order_update_callback(
        [&fast_host](const cpp_terminal::core::AccountKey& acc,
                     const cpp_terminal::strategy::StrategyOrderUpdate& upd) {
            fast_host.on_order_update(acc, upd);
        });
    auto fast_strat = std::make_unique<cpp_terminal::strategy::EmaAtrStrategy>(1u);
    (void)fast_host.register_strategy(
        std::move(fast_strat), rc.account, "EURUSD", cpp_terminal::market::Timeframe::M1, def_p, true, reg_err);
    const auto f0 = std::chrono::steady_clock::now();
    const auto frep = fast_replay.run_ticks_presorted("EURUSD", cpp_terminal::market::Timeframe::M1, ticks, fast_host);
    const auto f1 = std::chrono::steady_clock::now();
    const double frep_ms = std::chrono::duration<double, std::milli>(f1 - f0).count();
    const double fast_tps =
        static_cast<double>(frep.ticks_processed) / std::max(1e-9, frep_ms / 1000.0);

    std::cout << std::fixed << std::setprecision(2)
              << "BENCHMARK_BINARY_V2 frames=" << kIterations
              << " throughput_fps=" << bin_fps
              << " p50_us=" << p50_us
              << " p99_us=" << p99_us << "\n"
              << "BENCHMARK_REPLAY_L2 ticks=" << rep.ticks_processed
              << " bars=" << rep.bars_closed
              << " elapsed_ms=" << rep_ms
              << " throughput_tps=" << ticks_per_sec
              << " hash=0x" << std::hex << std::uppercase << rep.deterministic_hash << std::dec << "\n"
              << "BENCHMARK_REPLAY_FAST ticks=" << frep.ticks_processed
              << " bars=" << frep.bars_closed
              << " elapsed_ms=" << frep_ms
              << " throughput_tps=" << fast_tps
              << " speedup_x=" << (fast_tps / std::max(1.0, ticks_per_sec)) << "\n";
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    std::filesystem::path config_path = "config/app.json";
    bool smoke_test = false;
    bool print_secret = false;
    bool list_strategies = false;
    bool replay_demo = false;
    bool run_benchmark = false;
    CliReplayOptions replay_opts;
    std::optional<std::filesystem::path> backup_db_dir;
    std::optional<std::string> set_secret_value;
    std::optional<std::uint16_t> override_port;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--smoke-test") {
            smoke_test = true;
        } else if (arg == "--print-secret") {
            print_secret = true;
        } else if (arg == "--list-strategies") {
            list_strategies = true;
        } else if (arg == "--replay-demo") {
            replay_demo = true;
        } else if (arg == "--benchmark") {
            run_benchmark = true;
        } else if (arg == "--replay-csv" && (i + 1) < argc) {
            replay_opts.csv_path = argv[++i];
        } else if (arg == "--replay-strategy" && (i + 1) < argc) {
            replay_opts.strategy_type = argv[++i];
            replay_demo = true;
        } else if (arg == "--tf" && (i + 1) < argc) {
            replay_opts.tf_str = argv[++i];
        } else if (arg == "--report-html" && (i + 1) < argc) {
            replay_opts.report_html_path = argv[++i];
        } else if (arg == "--params-file" && (i + 1) < argc) {
            replay_opts.params_file = argv[++i];
        } else if (arg == "--out-json" && (i + 1) < argc) {
            replay_opts.out_json_path = argv[++i];
        } else if (arg == "--from" && (i + 1) < argc) {
            if (const auto ts = cpp_terminal::analytics::parse_utc_date_or_ms(argv[++i]); ts.has_value()) {
                replay_opts.from_msc = *ts;
            }
        } else if (arg == "--to" && (i + 1) < argc) {
            if (const auto ts = cpp_terminal::analytics::parse_utc_date_or_ms(argv[++i]); ts.has_value()) {
                replay_opts.to_msc = *ts;
            }
        } else if (arg == "--balance" && (i + 1) < argc) {
            replay_opts.balance = std::stod(argv[++i]);
        } else if (arg == "--commission" && (i + 1) < argc) {
            replay_opts.commission = std::stod(argv[++i]);
        } else if (arg == "--extra-spread" && (i + 1) < argc) {
            replay_opts.extra_spread = std::stod(argv[++i]);
        } else if (arg == "--slippage" && (i + 1) < argc) {
            replay_opts.slippage = std::stod(argv[++i]);
        } else if (arg == "--fast") {
            replay_opts.fast_mode = true;
        } else if (arg == "--backup-db" && (i + 1) < argc) {
            backup_db_dir = argv[++i];
        } else if (arg == "--symbol" && (i + 1) < argc) {
            replay_opts.symbol = argv[++i];
        } else if (arg == "--set-secret" && (i + 1) < argc) {
            set_secret_value = argv[++i];
        } else if (arg == "--port" && (i + 1) < argc) {
            override_port = static_cast<std::uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--config" && (i + 1) < argc) {
            config_path = argv[++i];
        }
    }

    cpp_terminal::core::AppConfig cfg;
    bool loaded_file = false;
    if (std::filesystem::exists(config_path)) {
        try {
            cfg = cpp_terminal::core::load_config_from_file(config_path);
            loaded_file = true;
        } catch (const std::exception& ex) {
            std::cerr << "[ERRORE] Config non valida: " << ex.what() << "\n";
            return 1;
        }
    }

    cpp_terminal::core::install_crash_dump_handler(cfg.logging.directory, "headless");

    const std::filesystem::path data_dir = std::filesystem::path(cfg.databases.journal_path).parent_path();
    const std::filesystem::path secret_path =
        data_dir / "secrets" / (cfg.security.secret_key_alias + ".dpapi");

    if (set_secret_value.has_value()) {
        try {
            cpp_terminal::core::SecretStore::save_secret(secret_path, *set_secret_value);
            std::cout << "Segreto HMAC salvato con cifratura DPAPI in " << secret_path.string() << "\n";
            return 0;
        } catch (const std::exception& ex) {
            std::cerr << "[ERRORE] Salvataggio segreto fallito: " << ex.what() << "\n";
            return 1;
        }
    }

    if (list_strategies) {
        std::cout << "CATALOGO BOT DISPONIBILI:\n";
        for (const auto& desc : cpp_terminal::strategy::StrategyFactory::catalog()) {
            std::cout << "  - " << desc.type_key << " (" << desc.display_name << ") presets=" << desc.presets.size() << "\n";
            for (const auto& p : desc.presets) {
                std::cout << "      * " << p.preset_id << " [" << p.symbol << " "
                          << cpp_terminal::market::timeframe_to_string(p.timeframe) << "]\n";
            }
        }
        std::cout << "BOT CONFIGURATI (" << cfg.strategies.size() << "):\n";
        for (const auto& sc : cfg.strategies) {
            std::cout << "  - id=" << sc.strategy_id << " type=" << sc.type
                      << " symbol=" << sc.symbol << " tf=" << sc.timeframe
                      << " enabled=" << (sc.enabled ? "true" : "false")
                      << " label=\"" << sc.label << "\"\n";
        }
        return 0;
    }

    if (replay_demo || replay_opts.csv_path.has_value() || backup_db_dir.has_value() || run_benchmark) {
        auto log_ring = std::make_shared<cpp_terminal::core::GuiLogRingBuffer>(cfg.logging.gui_ring_buffer_lines);
        cpp_terminal::core::init_logging(cfg.logging, log_ring);
        int exit_code = 0;
        if (replay_demo || replay_opts.csv_path.has_value()) {
            exit_code = run_cli_replay(cfg, replay_opts);
        } else if (backup_db_dir.has_value()) {
            exit_code = run_cli_backup_db(cfg, *backup_db_dir);
        } else {
            exit_code = run_cli_benchmark(cfg);
        }
        cpp_terminal::core::shutdown_logging();
        return exit_code;
    }

    std::string hmac_secret;
    try {
        hmac_secret = cpp_terminal::core::SecretStore::load_or_create_secret(secret_path);
    } catch (const std::exception& ex) {
        std::cerr << "[ERRORE] Caricamento DPAPI fallito: " << ex.what() << "\n";
        return 1;
    }

    if (print_secret) {
        std::cout << "HMAC_SECRET=" << hmac_secret << "\n";
        return 0;
    }

    if (smoke_test) {
        cfg.server.port = 0u;
    } else if (override_port.has_value()) {
        cfg.server.port = *override_port;
    }

    auto log_ring = std::make_shared<cpp_terminal::core::GuiLogRingBuffer>(cfg.logging.gui_ring_buffer_lines);
    cpp_terminal::core::init_logging(cfg.logging, log_ring);

    spdlog::info("CPP-TERMINAL Headless M2 avviato (config={})",
                 loaded_file ? config_path.string() : "default_interni");

    const std::filesystem::path journal_path =
        smoke_test ? (data_dir / "smoke_headless_journal_m2.db") : std::filesystem::path(cfg.databases.journal_path);
    const std::filesystem::path telemetry_path =
        smoke_test ? (data_dir / "smoke_headless_telemetry_m2.db") : std::filesystem::path(cfg.databases.telemetry_path);

    cpp_terminal::storage::IntentJournal journal;
    cpp_terminal::storage::PersistenceWriter persistence;
    std::uint64_t epoch = 1u;
    try {
        journal.open(journal_path);
        epoch = journal.next_epoch();
        persistence.start(telemetry_path);
    } catch (const std::exception& ex) {
        spdlog::error("Inizializzazione Dual-DB SQLite fallita: {}", ex.what());
        persistence.stop();
        journal.close();
        cpp_terminal::core::shutdown_logging();
        return 2;
    }

    auto spec_cache = std::make_shared<cpp_terminal::market::SymbolSpecCache>();
    auto market_data = std::make_shared<cpp_terminal::market::MarketDataStore>();
    const cpp_terminal::core::SystemClock sys_clock;
    cpp_terminal::bridge::Mt5TcpServer server(cfg, hmac_secret, sys_clock, epoch);
    cpp_terminal::risk::RiskManager risk_manager(cfg);
    cpp_terminal::execution::OrderManager order_manager(
        sys_clock, server, risk_manager, journal, persistence, spec_cache, market_data);
    order_manager.load_state_from_journal();
    cpp_terminal::execution::Reconciler reconciler(server, order_manager);
    cpp_terminal::bridge::LiveBrokerAdapter broker_adapter(
        order_manager, reconciler, server.registry(), spec_cache, market_data);
    cpp_terminal::strategy::StrategyHost strategy_host(sys_clock, broker_adapter);
    {
        const std::size_t loaded_bots = cpp_terminal::strategy::StrategyFactory::load_configured_strategies(
            cfg, strategy_host, market_data.get(), smoke_test);
        spdlog::info("StrategyHost Headless inizializzato con {} bot registrati", loaded_bots);
    }

    cpp_terminal::bridge::install_m2_runtime_hooks(cpp_terminal::bridge::RuntimeM2Context{
        cfg, sys_clock, server, journal, persistence, spec_cache, market_data,
        &order_manager, &reconciler, &strategy_host});
    const bool server_ok = server.start();
    const auto actual_port = server.bound_port();

    if (smoke_test) {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        reconciler.stop_periodic();
        server.stop();
        persistence.flush();
        const bool j_ok = (journal.journal_mode() == "wal");
        const bool t_ok = (persistence.journal_mode() == "wal");
        persistence.stop();
        journal.close();
        std::error_code ec;
        for (const auto& p : {journal_path, telemetry_path}) {
            std::filesystem::remove(p, ec);
            std::filesystem::remove(std::filesystem::path(p.string() + "-wal"), ec);
            std::filesystem::remove(std::filesystem::path(p.string() + "-shm"), ec);
        }
        const auto magic_sample = cpp_terminal::core::make_magic32(1, 42);
        spdlog::info("Check M3: asio_server={} bound_port={} journal_wal={} telemetry_wal={} magic32=0x{:08X}",
                     server_ok,
                     actual_port,
                     j_ok,
                     t_ok,
                     magic_sample);
        cpp_terminal::core::shutdown_logging();
        return (server_ok && j_ok && t_ok) ? 0 : 2;
    }

    if (!server_ok) {
        spdlog::error("Avvio daemon M3 fallito (server=false)");
        reconciler.stop_periodic();
        server.stop();
        persistence.stop();
        journal.close();
        cpp_terminal::core::shutdown_logging();
        return 2;
    }

    reconciler.start_periodic(std::chrono::milliseconds(5000));
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    spdlog::info("Bridge TCP attivo su {}:{} (epoch={}, M3 Execution/Reconciler attivi) — Ctrl+C per arresto",
                 cfg.server.bind_address,
                 server.bound_port(),
                 epoch);
    cpp_terminal::core::TimestampMs last_timer_ms = sys_clock.wall_ms();
    while (!g_stop_requested.load(std::memory_order_acquire)) {
        const auto now_ms = sys_clock.wall_ms();
        if (now_ms - last_timer_ms >= 1000LL) {
            last_timer_ms = now_ms;
            strategy_host.on_timer(now_ms);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    spdlog::info("Arresto daemon richiesto...");
    reconciler.stop_periodic();
    server.stop();
    persistence.stop();
    journal.close();
    cpp_terminal::core::shutdown_logging();
    return 0;
}
