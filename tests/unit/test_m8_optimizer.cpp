#include "analytics/optimizer.hpp"
#include "analytics/performance_report.hpp"
#include "bridge/replay_adapter.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "market/market_types.hpp"
#include "strategy/params_loader.hpp"
#include "strategy/strategies/micro_scalper.hpp"
#include "strategy/strategy_host.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirM8Guard {
    std::filesystem::path path;
    explicit TempDirM8Guard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m8_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirM8Guard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

ct::market::SymbolSpec make_eurusd_spec_m8() {
    ct::market::SymbolSpec spec;
    spec.symbol = "EURUSD";
    spec.digits = 5;
    spec.point = 0.00001;
    spec.tick_size = 0.00001;
    spec.tick_value = 1.0;
    spec.contract_size = 100000.0;
    spec.volume_min = 0.01;
    spec.volume_max = 100.0;
    spec.volume_step = 0.01;
    spec.stops_level = 0;
    spec.trade_mode = 4;
    spec.currency_base = "EUR";
    spec.currency_profit = "USD";
    spec.currency_margin = "EUR";
    return spec;
}

ct::core::AppConfig make_risk_cfg_m8() {
    ct::core::AppConfig cfg;
    cfg.risk.max_risk_per_trade_pct = 2.0;
    cfg.risk.max_margin_usage_pct = 30.0;
    cfg.risk.min_margin_level_pct = 150.0;
    cfg.risk.max_daily_dd_pct = 15.0;
    cfg.risk.max_consecutive_sl = 10;
    cfg.risk.max_orders_per_minute = 30;
    cfg.risk.max_inflight_per_account = 4;
    cfg.risk.max_tick_age_ms = 5000;
    cfg.risk.max_ccy_exposure_lots = 0.50;
    cfg.risk.rollover_blackout_server = {"23:55", "00:10"};
    return cfg;
}

}  // namespace

TEST_CASE("M8-TC1: Parita Fast Replay vs Standard Replay su MicroScalperStrategy", "[m8][fast_replay]") {
    const auto spec = make_eurusd_spec_m8();
    const auto ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1735689600000LL, 3200, 1.10000, spec.point);

    auto run_mode = [&](bool fast) {
        ct::bridge::ReplayConfig rc;
        rc.fidelity = ct::bridge::ReplayFidelity::L2_BrokerConstraints;
        rc.seed = 42u;
        rc.initial_balance = 1200.0;
        rc.commission_per_lot_roundtrip = 6.0;
        rc.fast_mode = fast;
        rc.collect_deals = !fast;

        ct::bridge::ReplayAdapter adapter(rc, make_risk_cfg_m8());
        adapter.register_symbol_spec(spec);
        ct::strategy::StrategyHost host(adapter.clock(), adapter);
        adapter.set_order_update_callback(
            [&host](const ct::core::AccountKey& a, const ct::strategy::StrategyOrderUpdate& u) {
                host.on_order_update(a, u);
            });

        auto strat = std::make_unique<ct::strategy::MicroScalperStrategy>(4u);
        auto p = strat->default_params();
        p["start_hour"] = 0;
        p["end_hour"] = 24;
        std::string err;
        REQUIRE(host.register_strategy(
            std::move(strat), rc.account, "EURUSD", ct::market::Timeframe::M5, p, true, err));
        return adapter.run_ticks_presorted("EURUSD", ct::market::Timeframe::M5, ticks, host);
    };

    const auto std_rep = run_mode(false);
    const auto fast_rep = run_mode(true);

    REQUIRE(fast_rep.ticks_processed == std_rep.ticks_processed);
    REQUIRE(fast_rep.bars_closed == std_rep.bars_closed);
    REQUIRE(fast_rep.orders_submitted == std_rep.orders_submitted);
    REQUIRE(fast_rep.orders_filled == std_rep.orders_filled);
    REQUIRE(fast_rep.closed_trades == std_rep.closed_trades);
    REQUIRE(fast_rep.winning_trades == std_rep.winning_trades);
    REQUIRE(fast_rep.final_balance == Catch::Approx(std_rep.final_balance).margin(1e-6));
    REQUIRE(fast_rep.max_drawdown_pct == Catch::Approx(std_rep.max_drawdown_pct).margin(1e-6));
    REQUIRE(fast_rep.deals.empty());

    const auto std_m = ct::analytics::compute_performance_metrics(std_rep);
    const auto fast_m = ct::analytics::compute_performance_metrics(fast_rep);
    REQUIRE(fast_m.trades_total == std_m.trades_total);
    REQUIRE(fast_m.profit_factor == Catch::Approx(std_m.profit_factor).margin(1e-6));
}

TEST_CASE("M8-TC2: Parser search-space MT5 .set (||Y), doppia sessione e CSV M1 con spread", "[m8][search_space]") {
    TempDirM8Guard guard("space_csv");

    // 1) Search space da .set MT5 con doppia sessione e ||Y
    const auto set_path = guard.path / "ms_space.set";
    {
        std::ofstream ofs(set_path, std::ios::out | std::ios::binary);
        ofs << "Periodo_EMA_Trend=200||150||50||250||Y\n"
            << "Ora_inizio_Mattina_GMT=8||7||1||9||N\n"
            << "Ora_fine_Mattina_GMT=12||11||1||13||N\n"
            << "Ora_inizio_Pomeriggio_GMT=14||13||1||15||N\n"
            << "Ora_fine_Pomeriggio_GMT=20||19||1||21||N\n"
            << "Stop_Loss_in_punti=80||50||15||110||Y\n"
            << "Soglia_Stocastico_Ipervenduto=20||15||5||25||Y\n";
    }

    const auto base = ct::strategy::MicroScalperStrategy(4u).default_params();
    const auto sp = ct::strategy::load_search_space_from_file(set_path, "micro_scalper", base);
    REQUIRE(sp.ok);
    REQUIRE(sp.ranges.size() == 3u);
    REQUIRE(sp.base_params.at("start_hour").get<int>() == 8);
    REQUIRE(sp.base_params.at("morning_end_hour").get<int>() == 12);
    REQUIRE(sp.base_params.at("afternoon_start_hour").get<int>() == 14);
    REQUIRE(sp.base_params.at("end_hour").get<int>() == 20);
    std::string val_err;
    REQUIRE(ct::strategy::MicroScalperStrategy(4u).validate_params(sp.base_params, val_err));

    // Export .set e re-import
    const auto out_set = guard.path / "exported.set";
    ct::strategy::save_strategy_params_to_mt5_set_file(out_set, "micro_scalper", sp.base_params);
    REQUIRE(std::filesystem::exists(out_set));

    // 2) CSV M1 con colonna spread_pts variabile e formato MT5
    const auto csv1 = guard.path / "eurusd_m1_spread.csv";
    {
        std::ofstream ofs(csv1, std::ios::out | std::ios::binary);
        ofs << "time_msc,open,high,low,close,tick_volume,spread_pts\n"
            << "1764000000000,1.10000,1.10020,1.09990,1.10010,20,6\n"
            << "1764000060000,1.10010,1.10030,1.10000,1.10020,24,14\n";
    }
    const auto t1 = ct::bridge::ReplayAdapter::load_ticks_or_bars_auto(csv1, "EURUSD", 0.00001, 0.00010);
    REQUIRE(t1.size() == 8u);
    REQUIRE((t1[0].ask - t1[0].bid) == Catch::Approx(0.00006).margin(1e-7));
    REQUIRE((t1[4].ask - t1[4].bid) == Catch::Approx(0.00014).margin(1e-7));

    const auto csv_mt5 = guard.path / "eurusd_mt5.csv";
    {
        std::ofstream ofs(csv_mt5, std::ios::out | std::ios::binary);
        ofs << "<DATE>\t<TIME>\t<OPEN>\t<HIGH>\t<LOW>\t<CLOSE>\t<TICKVOL>\t<VOL>\t<SPREAD>\n"
            << "2026.11.24\t08:00:00\t1.10000\t1.10020\t1.09990\t1.10010\t20\t0\t9\n";
    }
    const auto t2 = ct::bridge::ReplayAdapter::load_ticks_or_bars_auto(csv_mt5, "EURUSD", 0.00001, 0.00010);
    REQUIRE(t2.size() == 4u);
    REQUIRE((t2[0].ask - t2[0].bid) == Catch::Approx(0.00009).margin(1e-7));
}

TEST_CASE("M8-TC3: Optimizer C++20 multi-thread deterministico con Plateau e artefatti", "[m8][optimizer]") {
    TempDirM8Guard guard("opt_run");
    const auto spec = make_eurusd_spec_m8();
    const auto ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1735689600000LL, 4500, 1.10000, spec.point);

    ct::analytics::OptimizerConfig cfg;
    cfg.strategy_type = "ema_atr_breakout";
    cfg.symbol = "EURUSD";
    cfg.timeframe = ct::market::Timeframe::M5;
    cfg.mode = "auto";
    cfg.threads = 4u;
    cfg.population_size = 16u;
    cfg.generations = 2u;
    cfg.max_evals = 24u;
    cfg.phase2_max_evals = 12u;
    cfg.is_ratio = 0.70;
    cfg.wf_folds = 3;
    cfg.seed = 42u;
    cfg.min_trades = 1u;
    cfg.replay_cfg.fidelity = ct::bridge::ReplayFidelity::L2_BrokerConstraints;
    cfg.replay_cfg.initial_balance = 1200.0;
    cfg.replay_cfg.commission_per_lot_roundtrip = 6.0;
    cfg.risk_app_cfg = make_risk_cfg_m8();
    cfg.base_params = nlohmann::json{
        {"ema_fast", 9},
        {"ema_slow", 21},
        {"atr_period", 14},
        {"sl_atr_mult", 1.5},
        {"tp_atr_mult", 2.5},
        {"risk_pct", 0.5},
        {"max_open_positions", 1},
        {"max_lots", 0.08},
        {"min_atr_pts", 0.0},
    };
    cfg.ranges = ct::analytics::default_search_space_for("ema_atr_breakout", "EURUSD");

    const auto r1 = ct::analytics::run_optimization(cfg, spec, ticks);
    const auto r2 = ct::analytics::run_optimization(cfg, spec, ticks);

    REQUIRE(r1.phase1_evals.size() >= 12u);
    REQUIRE(r1.winner.valid);
    REQUIRE(r1.validation.wf_folds.size() == 3u);
    REQUIRE(r1.winner.deterministic_hash == r2.winner.deterministic_hash);
    REQUIRE(r1.winner.plateau_score == Catch::Approx(r2.winner.plateau_score).margin(1e-9));

    const auto out_dir = guard.path / "out";
    ct::analytics::write_optimization_artifacts(out_dir, cfg, r1);
    REQUIRE(std::filesystem::exists(out_dir / "phase1_results.csv"));
    REQUIRE(std::filesystem::exists(out_dir / "summary.json"));
    REQUIRE(std::filesystem::exists(out_dir / "winner_params.json"));
    REQUIRE(std::filesystem::exists(out_dir / "winner_params.set"));
    REQUIRE(std::filesystem::exists(out_dir / "oos_report.html"));
}

namespace {

void write_u16_le(std::vector<std::uint8_t>& buf, std::size_t off, std::uint16_t v) {
    buf[off + 0u] = static_cast<std::uint8_t>(v & 0xFFu);
    buf[off + 1u] = static_cast<std::uint8_t>((v >> 8u) & 0xFFu);
}

void write_u32_le(std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v) {
    buf[off + 0u] = static_cast<std::uint8_t>(v & 0xFFu);
    buf[off + 1u] = static_cast<std::uint8_t>((v >> 8u) & 0xFFu);
    buf[off + 2u] = static_cast<std::uint8_t>((v >> 16u) & 0xFFu);
    buf[off + 3u] = static_cast<std::uint8_t>((v >> 24u) & 0xFFu);
}

#pragma pack(push, 1)
struct TestHccRec60 {
    std::int64_t time_sec;
    double open;
    double high;
    double low;
    double close;
    std::int64_t tick_volume;
    std::int32_t spread;
    std::int64_t real_volume;
};
#pragma pack(pop)

void append_hcc_block(
    std::vector<std::uint8_t>& buf,
    const std::string& symbol,
    std::int64_t d1_time_sec,
    const std::vector<TestHccRec60>& bars) {
    const std::size_t base = buf.size();
    buf.resize(base + 189u + bars.size() * 60u, 0u);
    write_u16_le(buf, base, 0x0081u);
    for (std::size_t i = 0u; i < symbol.size() && i < 30u; ++i) {
        buf[base + 2u + i * 2u] = static_cast<std::uint8_t>(symbol[i]);
        buf[base + 3u + i * 2u] = 0x00u;
    }
    write_u32_le(buf, base + 84u, static_cast<std::uint32_t>(bars.size()));

    TestHccRec60 d1{d1_time_sec, 1.1000, 1.1050, 1.0950, 1.1020, 100, 5, 0};
    std::memcpy(buf.data() + base + 129u, &d1, sizeof(d1));
    for (std::size_t i = 0u; i < bars.size(); ++i) {
        std::memcpy(buf.data() + base + 189u + i * 60u, &bars[i], sizeof(TestHccRec60));
    }
}

}  // namespace

TEST_CASE("M8-TC4: Decoder nativo MT5 .hcc v502 con ordinamento blocchi e spread reale", "[m8][hcc]") {
    TempDirM8Guard guard("hcc_v502");
    const auto hcc_primary = guard.path / "2026_live.hcc";
    const auto hcc_secondary = guard.path / "2026_demo.hcc";

    const std::int64_t t_day2_a = 1770105600LL;  // 2026-02-03 08:00:00 UTC
    const std::int64_t t_day2_b = 1770105660LL;  // 2026-02-03 08:01:00 UTC
    const std::int64_t t_day1_a = 1770019200LL;  // 2026-02-02 08:00:00 UTC
    const std::int64_t t_day1_b = 1770019260LL;  // 2026-02-02 08:01:00 UTC

    {
        std::vector<std::uint8_t> raw(512u, 0u);
        write_u32_le(raw, 0u, 502u);
        // Scrive prima day2 poi day1 per verificare ordinamento cronologico
        append_hcc_block(raw, "EURUSD", t_day2_a, {
            TestHccRec60{t_day2_a, 1.11000, 1.11050, 1.10990, 1.11040, 20, 12, 0},
            TestHccRec60{t_day2_b, 1.11040, 1.11060, 1.11010, 1.11020, 16, 8, 0},
        });
        append_hcc_block(raw, "EURUSD", t_day1_a, {
            TestHccRec60{t_day1_a, 1.10000, 1.10040, 1.09980, 1.10020, 12, 5, 0},
            TestHccRec60{t_day1_b, 1.10020, 1.10030, 1.09990, 1.10000, 12, 7, 0},
        });
        std::ofstream ofs(hcc_primary, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    }

    // File secondario con 1 barra sovrapposta (deve vincere il file primario) e 1 barra nuova
    const std::int64_t t_day3_a = 1770192000LL;  // 2026-02-04 08:00:00 UTC
    {
        std::vector<std::uint8_t> raw(512u, 0u);
        write_u32_le(raw, 0u, 502u);
        append_hcc_block(raw, "EURUSD", t_day2_a, {
            TestHccRec60{t_day2_a, 1.99999, 1.99999, 1.99999, 1.99999, 99, 99, 0},
        });
        append_hcc_block(raw, "EURUSD", t_day3_a, {
            TestHccRec60{t_day3_a, 1.12000, 1.12030, 1.11990, 1.12010, 24, 4, 0},
        });
        std::ofstream ofs(hcc_secondary, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    }

    const auto single_ticks = ct::bridge::ReplayAdapter::load_ticks_or_bars_auto(
        hcc_primary, "EURUSD", 0.00001, 0.00010);
    REQUIRE(single_ticks.size() == 16u);
    REQUIRE(single_ticks.front().time_msc == t_day1_a * 1000LL);
    REQUIRE((single_ticks[0].ask - single_ticks[0].bid) == Catch::Approx(0.00005).margin(1e-7));
    REQUIRE((single_ticks[8].ask - single_ticks[8].bid) == Catch::Approx(0.00012).margin(1e-7));

    const auto merged = ct::bridge::ReplayAdapter::load_mt5_hcc_files_as_ticks(
        {hcc_primary, hcc_secondary}, "EURUSD", 0.00001);
    REQUIRE(merged.size() == 20u);
    for (std::size_t i = 1u; i < merged.size(); ++i) {
        REQUIRE(merged[i].time_msc > merged[i - 1u].time_msc);
    }
    // Verifica che la barra sovrapposta t_day2_a abbia i valori del file primario e non 1.99999
    REQUIRE(merged[8].bid == Catch::Approx(1.11000).margin(1e-7));
    REQUIRE((merged[8].ask - merged[8].bid) == Catch::Approx(0.00012).margin(1e-7));
    REQUIRE(merged[16].bid == Catch::Approx(1.12000).margin(1e-7));
    REQUIRE((merged[16].ask - merged[16].bid) == Catch::Approx(0.00004).margin(1e-7));
}
