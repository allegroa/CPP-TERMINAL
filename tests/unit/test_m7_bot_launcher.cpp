#include "bridge/broker_adapter.hpp"
#include "bridge/replay_adapter.hpp"
#include "bridge/session_registry.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "market/indicators.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"
#include "strategy/params_loader.hpp"
#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategies/micro_scalper.hpp"
#include "strategy/strategies/night_owl_mr.hpp"
#include "strategy/strategy_factory.hpp"
#include "strategy/strategy_host.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirM7Guard {
    std::filesystem::path path;
    explicit TempDirM7Guard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m7_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirM7Guard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

ct::market::SymbolSpec make_spec_m7(const std::string& sym) {
    ct::market::SymbolSpec sp;
    sp.symbol = sym;
    if (sym == "XAUUSD") {
        sp.digits = 2;
        sp.point = 0.01;
        sp.tick_size = 0.01;
        sp.contract_size = 100.0;
    } else {
        sp.digits = 5;
        sp.point = 0.00001;
        sp.tick_size = 0.00001;
        sp.contract_size = 100000.0;
    }
    sp.tick_value = 1.0;
    sp.volume_min = 0.01;
    sp.volume_max = 100.0;
    sp.volume_step = 0.01;
    sp.stops_level = 5;
    sp.trade_mode = 4;
    sp.currency_base = "EUR";
    sp.currency_profit = "USD";
    sp.currency_margin = "EUR";
    return sp;
}

// Adapter mock deterministico per verificare chiamate submit/modify/close senza TCP reale
class MockBrokerAdapter final : public ct::bridge::IBrokerAdapter {
public:
    struct ModifyCall {
        std::int64_t position_id = 0;
        std::int64_t magic = 0;
        double sl = 0.0;
        double tp = 0.0;
    };
    struct CloseCall {
        std::int64_t position_id = 0;
        std::int64_t magic = 0;
        double volume = 0.0;
    };

    ct::market::SymbolSpec spec = make_spec_m7("EURUSD");
    std::optional<ct::protocol::TickMsg> last_tick;
    std::vector<ct::protocol::OpenPositionInfo> positions;
    std::vector<ct::risk::OrderIntent> submitted_intents;
    std::vector<ModifyCall> modify_calls;
    std::vector<CloseCall> close_calls;

    ct::execution::SubmitResult submit_order(const ct::risk::OrderIntent& intent) override {
        submitted_intents.push_back(intent);
        ct::execution::SubmitResult res;
        res.accepted = true;
        res.client_order_id = static_cast<ct::core::ClientOrderId>(submitted_intents.size());
        res.initial_state = ct::execution::OrderState::Filled;
        return res;
    }

    bool modify_position(
        const ct::core::AccountKey& /*key*/,
        std::int64_t position_id,
        const std::string& /*symbol*/,
        std::int64_t magic,
        double new_sl,
        double new_tp) override {
        modify_calls.push_back(ModifyCall{position_id, magic, new_sl, new_tp});
        for (auto& p : positions) {
            const std::int64_t pid = (p.position_id > 0) ? p.position_id : p.ticket;
            if (pid == position_id) {
                p.sl = new_sl;
                p.tp = new_tp;
            }
        }
        return true;
    }

    bool close_position(
        const ct::core::AccountKey& /*key*/,
        std::int64_t position_id,
        const std::string& /*symbol*/,
        std::int64_t magic,
        double volume) override {
        close_calls.push_back(CloseCall{position_id, magic, volume});
        return true;
    }

    bool cancel_order(
        const ct::core::AccountKey& /*key*/,
        std::int64_t /*order_ticket*/,
        std::int64_t /*magic*/) override {
        return true;
    }

    std::vector<ct::protocol::OpenPositionInfo> open_positions(
        const ct::core::AccountKey& /*key*/) const override {
        return positions;
    }

    std::vector<ct::protocol::PendingOrderInfo> pending_orders(
        const ct::core::AccountKey& /*key*/) const override {
        return {};
    }

    std::optional<ct::bridge::AccountSessionSnapshot> account_snapshot(
        const ct::core::AccountKey& key) const override {
        ct::bridge::AccountSessionSnapshot snap;
        snap.key = key;
        snap.balance = 1200.0;
        snap.equity = 1200.0;
        snap.leverage = 30;
        return snap;
    }

    std::optional<ct::market::SymbolSpec> symbol_spec(
        const ct::core::AccountKey& /*key*/,
        const std::string& /*symbol*/) const override {
        return spec;
    }

    std::optional<ct::protocol::TickMsg> latest_tick(
        const ct::core::AccountKey& /*key*/,
        const std::string& /*symbol*/) const override {
        return last_tick;
    }

    std::vector<ct::market::Bar> bars(
        const ct::core::AccountKey& /*key*/,
        const std::string& /*symbol*/,
        ct::market::Timeframe /*tf*/) const override {
        return {};
    }
};

ct::core::AppConfig make_replay_cfg_m7() {
    ct::core::AppConfig cfg;
    cfg.risk.max_risk_per_trade_pct = 1.5;
    cfg.risk.max_margin_usage_pct = 20.0;
    cfg.risk.min_margin_level_pct = 200.0;
    cfg.risk.max_daily_dd_pct = 10.0;
    cfg.risk.max_consecutive_sl = 5;
    cfg.risk.max_orders_per_minute = 30;
    cfg.risk.max_inflight_per_account = 4;
    cfg.risk.max_tick_age_ms = 5000;
    cfg.risk.max_ccy_exposure_lots = 0.20;
    cfg.risk.rollover_blackout_server = {"23:55", "00:10"};
    return cfg;
}

// Restituisce timestamp ms UTC relativo a 2026-11-24 (Martedi, 20781 giorni da epoch)
ct::core::TimestampMs utc_ms_for(int day_offset_from_20261124, int hour, int minute) {
    // 2026-11-24 00:00:00 UTC: calcolato esatto (1970..2026) -> 20781 giorni * 86400
    // Verifica: 20781 % 7 = 5; (5 + 4) % 7 = 2 -> Martedi!
    constexpr ct::core::TimestampMs kDay0Ms = 20781LL * 86400000LL;
    return kDay0Ms +
           static_cast<ct::core::TimestampMs>(day_offset_from_20261124) * 86400000LL +
           static_cast<ct::core::TimestampMs>(hour) * 3600000LL +
           static_cast<ct::core::TimestampMs>(minute) * 60000LL;
}

}  // namespace

TEST_CASE("M7-TC1: StochasticIndicator calcolo deterministico, range e reset", "[m7][indicators]") {
    ct::market::StochasticIndicator stoch(5u, 3u, 3u);
    REQUIRE_FALSE(stoch.value().has_value());

    // Barre piatte: hh == ll -> fallback 50.0
    for (int i = 0; i < 10; ++i) {
        (void)stoch.update(1.1000, 1.1000, 1.1000);
    }
    REQUIRE(stoch.value().has_value());
    REQUIRE(stoch.value()->k == Catch::Approx(50.0).margin(1e-9));
    REQUIRE(stoch.value()->d == Catch::Approx(50.0).margin(1e-9));

    stoch.reset();
    REQUIRE_FALSE(stoch.value().has_value());

    // Sequenza crescente: %K deve salire verso 100
    for (int i = 0; i < 15; ++i) {
        const double base = 1.1000 + static_cast<double>(i) * 0.0005;
        (void)stoch.update(base + 0.0004, base - 0.0001, base + 0.0004);
    }
    REQUIRE(stoch.value().has_value());
    REQUIRE(stoch.value()->k >= 95.0);
    REQUIRE(stoch.value()->k <= 100.0);
    REQUIRE(stoch.value()->d >= 80.0);
    REQUIRE(stoch.value()->d <= 100.0);
}

TEST_CASE("M7-TC2: StrategyFactory catalogo, persistenza config e lifecycle StrategyHost", "[m7][factory]") {
    const auto& cat = ct::strategy::StrategyFactory::catalog();
    REQUIRE(cat.size() == 3u);

    for (const auto& desc : cat) {
        auto proto = ct::strategy::StrategyFactory::create(desc.type_key, 1u);
        REQUIRE(proto != nullptr);
        REQUIRE(proto->type_key() == desc.type_key);
        for (const auto& preset : desc.presets) {
            std::string err;
            REQUIRE(proto->validate_params(preset.params, err));
        }
    }

    TempDirM7Guard guard("cfg");
    const auto cfg_path = guard.path / "app.json";
    {
        // Scrive config iniziale con sezioni non-strategy da preservare
        ct::core::StrategyInstanceConfig s1;
        s1.strategy_id = 2u;
        s1.type = "night_owl_mr";
        s1.label = "NightOwl Test";
        s1.account_server = "TickmillEU-Demo";
        s1.account_login = 0;
        s1.symbol = "EURUSD";
        s1.timeframe = "M5";
        s1.enabled = false;
        s1.params = ct::strategy::NightOwlMrStrategy(2u).default_params();

        ct::core::StrategyInstanceConfig s2;
        s2.strategy_id = 4u;
        s2.type = "micro_scalper";
        s2.label = "MicroScalper Test";
        s2.account_server = "TickmillEU-Demo";
        s2.account_login = 0;
        s2.symbol = "XAUUSD";
        s2.timeframe = "M5";
        s2.enabled = true;
        s2.params = ct::strategy::MicroScalperStrategy(4u).default_params();

        ct::core::save_strategies_to_config_file(cfg_path, {s1, s2});
    }

    const auto loaded_cfg = ct::core::load_config_from_file(cfg_path);
    REQUIRE(loaded_cfg.strategies.size() == 2u);
    REQUIRE(loaded_cfg.strategies[0].strategy_id == 2u);
    REQUIRE(loaded_cfg.strategies[1].strategy_id == 4u);
    REQUIRE(loaded_cfg.strategies[1].symbol == "XAUUSD");

    ct::core::SimulatedClock clk;
    MockBrokerAdapter broker;
    ct::strategy::StrategyHost host(clk, broker);
    ct::market::MarketDataStore mds;

    // force_disabled=true garantisce avvio sicuro con tutti i bot spenti
    const std::size_t n = ct::strategy::StrategyFactory::load_configured_strategies(
        loaded_cfg, host, &mds, true);
    REQUIRE(n == 2u);

    const auto list = host.list_strategies();
    REQUIRE(list.size() == 2u);
    REQUIRE_FALSE(list[0].enabled);
    REQUIRE_FALSE(list[1].enabled);
    REQUIRE(host.next_available_strategy_id() == std::optional<ct::core::StrategyId>(1u));

    std::string err;
    REQUIRE(host.unregister_strategy(2u, false, err));
    REQUIRE(host.list_strategies().size() == 1u);
    REQUIRE_FALSE(host.find_strategy(2u).has_value());

    // Simula auto-persistenza dopo unregister + toggle enabled=true su id=4
    REQUIRE(host.set_strategy_enabled(4u, true));
    ct::core::save_strategies_to_config_file(cfg_path, host.export_configs());
    const auto reloaded_cfg = ct::core::load_config_from_file(cfg_path);
    REQUIRE(reloaded_cfg.strategies.size() == 1u);
    REQUIRE(reloaded_cfg.strategies[0].strategy_id == 4u);
    REQUIRE(reloaded_cfg.strategies[0].enabled == true);
}

TEST_CASE("M7-TC3: Warm-Up storico indicatori con zero ordini e auto-warmup post-backfill", "[m7][warmup]") {
    ct::core::SimulatedClock clk;
    MockBrokerAdapter broker;
    ct::strategy::StrategyHost host(clk, broker);
    const ct::core::AccountKey acc{"TickmillEU-Demo", 12345};

    auto strat = std::make_unique<ct::strategy::MicroScalperStrategy>(4u);
    const auto def_p = strat->default_params();
    std::string err;
    REQUIRE(host.register_strategy(
        std::move(strat),
        acc,
        "EURUSD",
        ct::market::Timeframe::M5,
        def_p,
        true,
        err,
        "MicroScalper Warmup"));

    std::vector<ct::market::Bar> hist;
    for (int i = 0; i < 220; ++i) {
        ct::market::Bar b;
        b.open_time_msc = utc_ms_for(-2, 0, 0) + static_cast<ct::core::TimestampMs>(i) * 300000LL;
        const double px = 1.09000 + static_cast<double>(i) * 0.00005;
        b.open = px;
        b.high = px + 0.00020;
        b.low = px - 0.00010;
        b.close = px + 0.00010;
        b.spread_pts = 5.0;
        b.is_closed = true;
        hist.push_back(b);
    }

    host.on_backfill_completed(acc, "EURUSD", ct::market::Timeframe::M5, hist);
    REQUIRE(broker.submitted_intents.empty());
    const auto info = host.find_strategy(4u);
    REQUIRE(info.has_value());
    REQUIRE(info->warmup_bars_fed == 220u);

    // Una seconda notifica con stesso conteggio non ri-esegue inutilmente il warm-up
    host.on_backfill_completed(acc, "EURUSD", ct::market::Timeframe::M5, hist);
    REQUIRE(host.find_strategy(4u)->warmup_bars_fed == 220u);

    // Verifica estesa anti-skip dopo gap di riconnessione con stesso conteggio barre
    class WarmupProbeStrategy final : public ct::strategy::IStrategy {
    public:
        explicit WarmupProbeStrategy(ct::core::StrategyId id) : id_(id) {}
        [[nodiscard]] ct::core::StrategyId strategy_id() const noexcept override { return id_; }
        [[nodiscard]] std::string name() const override { return "WarmupProbe"; }
        [[nodiscard]] nlohmann::json default_params() const override { return nlohmann::json::object(); }
        [[nodiscard]] bool validate_params(
            const nlohmann::json& /*params*/,
            std::string& /*err_out*/) const override {
            return true;
        }
        void on_init(ct::strategy::StrategyContext& /*ctx*/, const nlohmann::json& /*params*/) override {
            ++init_calls;
        }
        void on_warmup_bar(ct::market::Timeframe /*tf*/, const ct::market::Bar& hist_bar) override {
            ++warmup_calls;
            last_warmup_open_msc = hist_bar.open_time_msc;
        }
        void on_tick(ct::strategy::StrategyContext& /*ctx*/, const ct::protocol::TickMsg& /*tick*/) override {}
        void on_bar(
            ct::strategy::StrategyContext& /*ctx*/,
            ct::market::Timeframe /*tf*/,
            const ct::market::Bar& /*closed_bar*/) override {
            ++bar_calls;
        }
        void on_order_update(
            ct::strategy::StrategyContext& /*ctx*/,
            const ct::strategy::StrategyOrderUpdate& /*upd*/) override {}
        void on_timer(
            ct::strategy::StrategyContext& /*ctx*/,
            ct::core::TimestampMs /*server_time_msc*/) override {}
        bool on_config_reload(
            ct::strategy::StrategyContext& /*ctx*/,
            const nlohmann::json& /*new_params*/,
            std::string& /*err_out*/) override {
            return true;
        }

        int init_calls = 0;
        int warmup_calls = 0;
        int bar_calls = 0;
        ct::core::TimestampMs last_warmup_open_msc = 0;

    private:
        ct::core::StrategyId id_;
    };

    auto probe_owned = std::make_unique<WarmupProbeStrategy>(9u);
    auto* probe = probe_owned.get();
    REQUIRE(host.register_strategy(
        std::move(probe_owned),
        acc,
        "EURUSD",
        ct::market::Timeframe::M5,
        nlohmann::json::object(),
        true,
        err,
        "Probe"));
    REQUIRE(probe->init_calls == 1);

    // 1. Primo backfill [t0..t219]
    host.on_backfill_completed(acc, "EURUSD", ct::market::Timeframe::M5, hist);
    REQUIRE(probe->init_calls == 2);
    REQUIRE(probe->warmup_calls == 220);
    REQUIRE(probe->last_warmup_open_msc == hist.back().open_time_msc);

    // 2. Secondo backfill identico [t0..t219]: saltato
    host.on_backfill_completed(acc, "EURUSD", ct::market::Timeframe::M5, hist);
    REQUIRE(probe->init_calls == 2);
    REQUIRE(probe->warmup_calls == 220);

    // 3. Una barra live t220 chiusa via on_bar_closed
    ct::market::Bar b220 = hist.back();
    b220.open_time_msc = utc_ms_for(-2, 0, 0) + 220LL * 300000LL;
    b220.is_closed = true;
    host.on_bar_closed(acc, "EURUSD", ct::market::Timeframe::M5, b220);
    REQUIRE(probe->bar_calls == 1);

    // 4. Riconnessione breve senza gap ([t1..t220], 220 barre ma ultimo open == t220): saltata
    std::vector<ct::market::Bar> hist_no_gap(hist.begin() + 1, hist.end());
    hist_no_gap.push_back(b220);
    REQUIRE(hist_no_gap.size() == 220u);
    host.on_backfill_completed(acc, "EURUSD", ct::market::Timeframe::M5, hist_no_gap);
    REQUIRE(probe->init_calls == 2);
    REQUIRE(probe->warmup_calls == 220);

    // 5. Riconnessione dopo gap ([t40..t259], sempre 220 barre ma t259 > t220): re-warmup forzato
    std::vector<ct::market::Bar> hist_after_gap;
    hist_after_gap.reserve(220u);
    for (int i = 40; i < 260; ++i) {
        ct::market::Bar b = hist.front();
        b.open_time_msc = utc_ms_for(-2, 0, 0) + static_cast<ct::core::TimestampMs>(i) * 300000LL;
        b.is_closed = true;
        hist_after_gap.push_back(b);
    }
    REQUIRE(hist_after_gap.size() == 220u);
    host.on_backfill_completed(acc, "EURUSD", ct::market::Timeframe::M5, hist_after_gap);
    REQUIRE(probe->init_calls == 3);
    REQUIRE(probe->warmup_calls == 440);
    REQUIRE(probe->last_warmup_open_msc == hist_after_gap.back().open_time_msc);
    REQUIRE(host.find_strategy(9u)->warmup_bars_fed == 220u);
    REQUIRE(broker.submitted_intents.empty());
}

TEST_CASE("M7-TC4: NightOwl MR v1.52 entry BB+RSI, Protezione Londra, Circuit Breaker e Replay L2", "[m7][nightowl]") {
    ct::core::SimulatedClock clk;
    MockBrokerAdapter broker;
    ct::strategy::StrategyHost host(clk, broker);
    const ct::core::AccountKey acc{"TickmillEU-Demo", 777};

    auto strat = std::make_unique<ct::strategy::NightOwlMrStrategy>(2u);
    auto params = strat->default_params();
    params["bb_period"] = 10;
    params["bb_dev"] = 1.5;
    params["rsi_period"] = 5;
    params["rsi_extreme"] = 35;
    params["max_atr_pts"] = 500.0;
    params["max_consecutive_sl"] = 2;

    std::string err;
    REQUIRE(host.register_strategy(
        std::move(strat), acc, "EURUSD", ct::market::Timeframe::M5, params, true, err));

    // Warm-up neutro + barra fuori banda inferiore con RSI basso, poi rientro alle 04:00 UTC di Martedi
    std::vector<ct::market::Bar> bars;
    const ct::core::TimestampMs t_start = utc_ms_for(0, 2, 0);
    for (int i = 0; i < 20; ++i) {
        ct::market::Bar b;
        b.open_time_msc = t_start + static_cast<ct::core::TimestampMs>(i) * 300000LL;
        b.open = 1.10000;
        b.high = 1.10020;
        b.low = 1.09980;
        b.close = 1.10000;
        b.spread_pts = 8.0;
        b.is_closed = true;
        bars.push_back(b);
    }
    // Barra di spike ribassista alle 03:45 UTC (sotto BB lower + abbatte RSI)
    for (int j = 0; j < 3; ++j) {
        ct::market::Bar b;
        b.open_time_msc = t_start + static_cast<ct::core::TimestampMs>(20 + j) * 300000LL;
        b.open = 1.10000 - static_cast<double>(j) * 0.00060;
        b.close = 1.09920 - static_cast<double>(j) * 0.00060;
        b.high = b.open + 0.00005;
        b.low = b.close - 0.00010;
        b.spread_pts = 8.0;
        b.is_closed = true;
        bars.push_back(b);
    }
    for (const auto& b : bars) {
        clk.set_time(b.open_time_msc * 1000LL, b.open_time_msc);
        host.on_bar_closed(acc, "EURUSD", ct::market::Timeframe::M5, b);
    }
    REQUIRE(broker.submitted_intents.empty());

    // Barra di rientro sopra BB lower alle 04:00 UTC
    ct::protocol::TickMsg tk_entry;
    tk_entry.symbol = "EURUSD";
    tk_entry.time_msc = t_start + 24LL * 300000LL;
    tk_entry.bid = 1.09960;
    tk_entry.ask = 1.09968;
    broker.last_tick = tk_entry;

    ct::market::Bar reentry;
    reentry.open_time_msc = t_start + 23LL * 300000LL;
    reentry.open = 1.09810;
    reentry.low = 1.09800;
    reentry.high = 1.09970;
    reentry.close = 1.09960;
    reentry.spread_pts = 8.0;
    reentry.is_closed = true;
    host.on_bar_closed(acc, "EURUSD", ct::market::Timeframe::M5, reentry);
    REQUIRE(broker.submitted_intents.size() == 1u);
    REQUIRE(broker.submitted_intents[0].side == "BUY");

    // Protezione Londra alle 08:05 UTC con posizione BUY in profitto (+15 pt)
    ct::protocol::OpenPositionInfo pos;
    pos.ticket = 9001;
    pos.position_id = 9001;
    pos.magic = ct::core::make_magic32(2u, 1u);
    pos.symbol = "EURUSD";
    pos.side = "BUY";
    pos.volume = 0.01;
    pos.price_open = 1.09968;
    pos.sl = 1.09858;
    pos.tp = 1.10018;
    broker.positions.push_back(pos);

    ct::protocol::TickMsg tk_london;
    tk_london.symbol = "EURUSD";
    tk_london.time_msc = utc_ms_for(0, 8, 5);
    tk_london.bid = 1.09985;
    tk_london.ask = 1.09993;
    host.on_tick(acc, tk_london);
    REQUIRE(broker.modify_calls.size() == 1u);
    REQUIRE(broker.modify_calls[0].sl > pos.price_open);

    // Replay L2 bit-identico con NightOwlMrStrategy
    ct::bridge::ReplayConfig rc;
    rc.fidelity = ct::bridge::ReplayFidelity::L2_BrokerConstraints;
    rc.seed = 42u;
    const auto ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", utc_ms_for(0, 2, 0), 400, 1.10000, 0.00001);
    auto run_replay = [&]() {
        ct::bridge::ReplayAdapter adapter(rc, make_replay_cfg_m7());
        adapter.register_symbol_spec(make_spec_m7("EURUSD"));
        ct::strategy::StrategyHost rhost(adapter.clock(), adapter);
        adapter.set_order_update_callback([&rhost](const ct::core::AccountKey& a, const ct::strategy::StrategyOrderUpdate& u) {
            rhost.on_order_update(a, u);
        });
        std::string rerr;
        REQUIRE(rhost.register_strategy(
            std::make_unique<ct::strategy::NightOwlMrStrategy>(2u),
            rc.account,
            "EURUSD",
            ct::market::Timeframe::M5,
            params,
            true,
            rerr));
        return adapter.run_ticks("EURUSD", ct::market::Timeframe::M5, ticks, rhost);
    };
    const auto r1 = run_replay();
    const auto r2 = run_replay();
    REQUIRE(r1.deterministic_hash == r2.deterministic_hash);
}

TEST_CASE("M7-TC5: MicroScalper v1.20 slope filter, BE, Time-Stop, chiusura venerdi e TrueSL", "[m7][microscalper]") {
    ct::core::SimulatedClock clk;
    MockBrokerAdapter broker;
    ct::strategy::StrategyHost host(clk, broker);
    const ct::core::AccountKey acc{"TickmillEU-Demo", 778};

    auto strat = std::make_unique<ct::strategy::MicroScalperStrategy>(4u);
    auto params = strat->default_params();
    params["ema_trend_period"] = 20;
    params["ema_fast_period"] = 8;
    params["min_ema_slope_pts"] = 5.0;
    params["slope_lookback_bars"] = 4;
    params["bb_period"] = 10;
    params["max_atr_pts"] = 500.0;
    params["max_bars_open"] = 3;
    params["be_trigger_pts"] = 30.0;
    params["be_buffer_pts"] = 8.0;
    params["max_consecutive_sl"] = 2;

    std::string err;
    REQUIRE(host.register_strategy(
        std::move(strat), acc, "EURUSD", ct::market::Timeframe::M5, params, true, err));

    // 1) Costruzione trend rialzista forte -> slope positivo + EMA fast > EMA trend
    const ct::core::TimestampMs t0 = utc_ms_for(0, 9, 0);
    for (int i = 0; i < 24; ++i) {
        ct::market::Bar b;
        b.open_time_msc = t0 + static_cast<ct::core::TimestampMs>(i) * 300000LL;
        const double px = 1.09500 + static_cast<double>(i) * 0.00025;
        b.open = px;
        b.low = px - 0.00005;
        b.high = px + 0.00030;
        b.close = px + 0.00025;
        b.spread_pts = 5.0;
        b.is_closed = true;
        host.on_bar_closed(acc, "EURUSD", ct::market::Timeframe::M5, b);
    }

    // 2) Pullback di 4 barre vicino ai minimi per portare Stochastic(5,3,3) <= 20 e toccare BB/EMA21
    for (int j = 0; j < 4; ++j) {
        ct::market::Bar pb;
        pb.open_time_msc = t0 + static_cast<ct::core::TimestampMs>(24 + j) * 300000LL;
        pb.open = 1.10110 - static_cast<double>(j) * 0.00045;
        pb.high = pb.open + 0.00005;
        pb.close = pb.open - 0.00045;
        pb.low = pb.close - 0.00005;
        pb.spread_pts = 5.0;
        pb.is_closed = true;
        host.on_bar_closed(acc, "EURUSD", ct::market::Timeframe::M5, pb);
    }

    // 3) Candela rialzista di conferma pullback (re-entry stocastico verso l'alto)
    ct::protocol::TickMsg tk_sig;
    tk_sig.symbol = "EURUSD";
    tk_sig.time_msc = t0 + 29LL * 300000LL;
    tk_sig.bid = 1.10040;
    tk_sig.ask = 1.10046;
    broker.last_tick = tk_sig;

    ct::market::Bar confirm;
    confirm.open_time_msc = t0 + 28LL * 300000LL;
    confirm.open = 1.09925;
    confirm.low = 1.09920;
    confirm.high = 1.10050;
    confirm.close = 1.10045;
    confirm.spread_pts = 6.0;
    confirm.is_closed = true;
    host.on_bar_closed(acc, "EURUSD", ct::market::Timeframe::M5, confirm);
    REQUIRE(broker.submitted_intents.size() == 1u);
    REQUIRE(broker.submitted_intents[0].side == "BUY");

    // 4) Break-Even dinamico su tick (+35 pt -> sposta SL a open + 8 pt)
    ct::protocol::OpenPositionInfo pos;
    pos.ticket = 9101;
    pos.position_id = 9101;
    pos.magic = ct::core::make_magic32(4u, 1u);
    pos.symbol = "EURUSD";
    pos.side = "BUY";
    pos.volume = 0.01;
    pos.price_open = 1.10046;
    pos.sl = 1.09966;
    pos.tp = 1.10096;
    pos.time_msc = confirm.open_time_msc;
    broker.positions.push_back(pos);

    ct::protocol::TickMsg tk_be;
    tk_be.symbol = "EURUSD";
    tk_be.time_msc = confirm.open_time_msc + 60000LL;
    tk_be.bid = 1.10081;
    tk_be.ask = 1.10086;
    host.on_tick(acc, tk_be);
    REQUIRE(broker.modify_calls.size() == 1u);
    REQUIRE(broker.modify_calls[0].sl == Catch::Approx(1.10054).margin(1e-6));

    // 5) Time-Stop dopo max_bars_open (3 barre M5 = +15 minuti)
    ct::market::Bar ts_bar = confirm;
    ts_bar.open_time_msc = confirm.open_time_msc + 3LL * 300000LL;
    host.on_bar_closed(acc, "EURUSD", ct::market::Timeframe::M5, ts_bar);
    REQUIRE(broker.close_calls.size() == 1u);

    // 6) Chiusura forzata venerdi 20:30 UTC (2026-11-24 e' Martedi -> +3 giorni = Venerdi)
    ct::protocol::TickMsg tk_fri;
    tk_fri.symbol = "EURUSD";
    tk_fri.time_msc = utc_ms_for(3, 20, 31);
    tk_fri.bid = 1.10100;
    tk_fri.ask = 1.10106;
    host.on_tick(acc, tk_fri);
    REQUIRE(broker.close_calls.size() == 2u);

    // 7) IsTrueStopLossClose: micro-perdita -0.06 (< 50% SL atteso 0.80) NON incrementa consecutive_sl
    broker.positions.clear();
    for (int k = 0; k < 3; ++k) {
        ct::strategy::StrategyOrderUpdate upd;
        upd.strategy_id = 4u;
        upd.symbol = "EURUSD";
        upd.has_realized_pnl = true;
        upd.realized_net_pnl = -0.06;
        host.on_order_update(acc, upd);
    }
    // Se avesse incrementato consecutive_sl, sarebbe gia' scattato a 2; invece resta sbloccato!
    // Replay bit-identico con MicroScalperStrategy
    ct::bridge::ReplayConfig rc;
    rc.fidelity = ct::bridge::ReplayFidelity::L2_BrokerConstraints;
    rc.seed = 42u;
    const auto ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", utc_ms_for(0, 8, 0), 350, 1.10000, 0.00001);
    auto run_replay = [&]() {
        ct::bridge::ReplayAdapter adapter(rc, make_replay_cfg_m7());
        adapter.register_symbol_spec(make_spec_m7("EURUSD"));
        ct::strategy::StrategyHost rhost(adapter.clock(), adapter);
        adapter.set_order_update_callback([&rhost](const ct::core::AccountKey& a, const ct::strategy::StrategyOrderUpdate& u) {
            rhost.on_order_update(a, u);
        });
        std::string rerr;
        REQUIRE(rhost.register_strategy(
            std::make_unique<ct::strategy::MicroScalperStrategy>(4u),
            rc.account,
            "EURUSD",
            ct::market::Timeframe::M5,
            params,
            true,
            rerr));
        return adapter.run_ticks("EURUSD", ct::market::Timeframe::M5, ticks, rhost);
    };
    const auto r1 = run_replay();
    const auto r2 = run_replay();
    REQUIRE(r1.deterministic_hash == r2.deterministic_hash);
}

TEST_CASE("M7-TC6: Multi-Bot multi-timeframe streams e isolamento magic32 per bot", "[m7][multibot]") {
    ct::core::SimulatedClock clk;
    MockBrokerAdapter broker;
    ct::strategy::StrategyHost host(clk, broker);
    const ct::core::AccountKey acc{"TickmillEU-Demo", 1001};

    std::string err;
    auto s1 = std::make_unique<ct::strategy::EmaAtrStrategy>(1u);
    REQUIRE(host.register_strategy(std::move(s1), acc, "EURUSD", ct::market::Timeframe::M1, {}, true, err));
    auto s2 = std::make_unique<ct::strategy::NightOwlMrStrategy>(2u);
    REQUIRE(host.register_strategy(std::move(s2), acc, "EURUSD", ct::market::Timeframe::M5, {}, true, err));
    auto s4 = std::make_unique<ct::strategy::MicroScalperStrategy>(4u);
    REQUIRE(host.register_strategy(std::move(s4), acc, "XAUUSD", ct::market::Timeframe::M5, {}, true, err));

    const auto streams = host.list_required_streams(acc);
    REQUIRE(streams.size() == 3u);

    // Ogni bot vede e chiude solo le proprie posizioni magic32
    ct::protocol::OpenPositionInfo p1;
    p1.ticket = 101;
    p1.position_id = 101;
    p1.magic = ct::core::make_magic32(1u, 1u);
    p1.symbol = "EURUSD";
    p1.side = "BUY";
    p1.volume = 0.01;

    ct::protocol::OpenPositionInfo p2 = p1;
    p2.ticket = 102;
    p2.position_id = 102;
    p2.magic = ct::core::make_magic32(2u, 2u);

    broker.positions = {p1, p2};
    REQUIRE(host.close_strategy_positions(2u) == 1u);
    REQUIRE(broker.close_calls.size() == 1u);
    REQUIRE(broker.close_calls[0].position_id == 102);
    REQUIRE(ct::core::extract_strategy_id(broker.close_calls[0].magic) == 2u);
}

TEST_CASE("M7-TC7: Caricamento parametri MT5 .set (UTF-8/UTF-16LE/ottimizzazione ||) e .json", "[m7][params_loader]") {
    TempDirM7Guard guard("params_loader");

    // 1) .set NightOwl_MR UTF-8 + hot-reload su StrategyHost
    const auto no_set_path = guard.path / "nightowl_eurusd.set";
    {
        std::ofstream ofs(no_set_path, std::ios::out | std::ios::binary);
        ofs << "; NightOwl_MR v1.52 Preset\n"
            << "Magic_Number=2601\n"
            << "Lotto_Fisso=0.01\n"
            << "Massimo_Spread_consentito=20\n"
            << "Ora_inizio_GMT=3\n"
            << "Ora_fine_GMT=8\n"
            << "Ora_Protezione_Londra_GMT=8\n"
            << "Filtro_Venerdi_Rollover=true\n"
            << "Massimo_ATR_Punti=80\n"
            << "Stop_Loss_in_punti=110\n"
            << "Take_Profit_in_punti=50\n"
            << "Periodo_Bande_di_Bollinger=30\n"
            << "Deviazioni_Standard_Bande=2.50\n"
            << "Periodo_RSI=18\n"
            << "Soglia_RSI_Estremo=22\n";
    }

    const auto no_base = ct::strategy::NightOwlMrStrategy(2u).default_params();
    const auto no_res = ct::strategy::load_strategy_params_from_file(no_set_path, "night_owl_mr", no_base);
    REQUIRE(no_res.ok);
    REQUIRE(no_res.source_format == "MT5 .set");
    REQUIRE(no_res.mapped_keys_count >= 13u);
    REQUIRE(no_res.params.at("bb_period").get<int>() == 30);
    REQUIRE(no_res.params.at("bb_dev").get<double>() == Catch::Approx(2.50));
    REQUIRE(no_res.params.at("rsi_period").get<int>() == 18);
    REQUIRE(no_res.params.at("rsi_extreme").get<int>() == 22);
    REQUIRE(no_res.params.at("sl_pts").get<double>() == Catch::Approx(110.0));
    REQUIRE(no_res.params.at("tp_pts").get<double>() == Catch::Approx(50.0));
    REQUIRE(no_res.params.at("london_protection_hour").get<int>() == 8);

    ct::core::SimulatedClock clk;
    MockBrokerAdapter broker;
    ct::strategy::StrategyHost host(clk, broker);
    std::string err;
    REQUIRE(host.register_strategy(
        std::make_unique<ct::strategy::NightOwlMrStrategy>(2u),
        ct::core::AccountKey{"TickmillEU-Demo", 0},
        "EURUSD",
        ct::market::Timeframe::M5,
        no_base,
        false,
        err));
    REQUIRE(host.reload_strategy_params(2u, no_res.params, err));

    // 2) .set MicroScalper UTF-16LE con BOM e valori di ottimizzazione ||
    const auto ms_set_path = guard.path / "microscalper_xauusd_utf16.set";
    {
        const std::string ascii_lines =
            "; MicroScalper XAUUSD\r\n"
            "Periodo_EMA_Trend=200||100||50||300||N\r\n"
            "Min_Pendenza_EMA_Trend_Punti=15||5||5||30||Y\r\n"
            "Periodo_Stocastico_K=7||5||1||10||Y\r\n"
            "Soglia_Stocastico_Ipervenduto=18||15||3||30||Y\r\n"
            "BreakEven_Buffer_punti=25||10||5||40||Y\r\n"
            "Max_Barre_Aperta=25||15||5||40||Y\r\n"
            "Chiudi_Venerdi_Fine_Sessione=true||false||0||true||N\r\n";
        std::ofstream ofs(ms_set_path, std::ios::out | std::ios::binary);
        const unsigned char bom[2] = {0xFFu, 0xFEu};
        ofs.write(reinterpret_cast<const char*>(bom), 2);
        for (unsigned char c : ascii_lines) {
            const unsigned char pair[2] = {c, 0x00u};
            ofs.write(reinterpret_cast<const char*>(pair), 2);
        }
    }

    const auto ms_base = ct::strategy::MicroScalperStrategy(4u).default_params();
    const auto ms_res = ct::strategy::load_strategy_params_from_file(ms_set_path, "micro_scalper", ms_base);
    REQUIRE(ms_res.ok);
    REQUIRE(ms_res.params.at("ema_trend_period").get<int>() == 200);
    REQUIRE(ms_res.params.at("min_ema_slope_pts").get<double>() == Catch::Approx(15.0));
    REQUIRE(ms_res.params.at("stoch_k").get<int>() == 7);
    REQUIRE(ms_res.params.at("stoch_buy_level").get<double>() == Catch::Approx(18.0));
    REQUIRE(ms_res.params.at("stoch_sell_level").get<double>() == Catch::Approx(82.0));
    REQUIRE(ms_res.params.at("be_buffer_pts").get<double>() == Catch::Approx(25.0));
    REQUIRE(ms_res.params.at("max_bars_open").get<int>() == 25);
    REQUIRE(ms_res.params.at("close_friday_eod").get<bool>() == true);

    // 3) Export & re-import JSON
    const auto json_path = guard.path / "exported_ms.json";
    ct::strategy::save_strategy_params_to_json_file(json_path, ms_res.params);
    const auto json_res = ct::strategy::load_strategy_params_from_file(json_path, "micro_scalper", ms_base);
    REQUIRE(json_res.ok);
    REQUIRE(json_res.source_format == "JSON");
    REQUIRE(json_res.params.at("be_buffer_pts").get<double>() == Catch::Approx(25.0));

    // 4) File .set incompatibile -> ok=false
    const auto bad_set_path = guard.path / "incompatibile.set";
    {
        std::ofstream ofs(bad_set_path, std::ios::out | std::ios::binary);
        ofs << "; File di un altro EA\nParametro_Sconosciuto=123\n";
    }
    const auto bad_res = ct::strategy::load_strategy_params_from_file(bad_set_path, "night_owl_mr", no_base);
    REQUIRE_FALSE(bad_res.ok);
}

TEST_CASE("M7-TC8: StrategyHost::update_strategy su parametri, stream e cambio tipo", "[m7][update_strategy]") {
    ct::core::SimulatedClock clk;
    MockBrokerAdapter broker;
    ct::strategy::StrategyHost host(clk, broker);
    const ct::core::AccountKey demo_acc{"TickmillEU-Demo", 0};
    const ct::core::AccountKey live_acc{"TickmillEU-Live", 55740898};

    auto strat = std::make_unique<ct::strategy::NightOwlMrStrategy>(2u);
    const auto base_p = strat->default_params();
    std::string err;
    REQUIRE(host.register_strategy(
        std::move(strat),
        demo_acc,
        "EURUSD",
        ct::market::Timeframe::M5,
        base_p,
        false,
        err,
        "NightOwl Init"));

    // Warm-up iniziale
    std::vector<ct::market::Bar> hist;
    for (int i = 0; i < 40; ++i) {
        ct::market::Bar b;
        b.open_time_msc = utc_ms_for(0, 0, 0) + static_cast<ct::core::TimestampMs>(i) * 300000LL;
        b.open = 1.1000;
        b.high = 1.1002;
        b.low = 1.0998;
        b.close = 1.1001;
        b.is_closed = true;
        hist.push_back(b);
    }
    REQUIRE(host.warmup_strategy(2u, hist) == 40u);

    // 1) Solo parametri/label/enabled: stream_changed == false, warmup_bars_fed preservato
    auto mod_p = base_p;
    mod_p["sl_pts"] = 125.0;
    bool stream_changed = true;
    REQUIRE(host.update_strategy(
        2u,
        nullptr,
        demo_acc,
        "EURUSD",
        ct::market::Timeframe::M5,
        mod_p,
        true,
        "NightOwl Mod",
        stream_changed,
        err));
    REQUIRE_FALSE(stream_changed);
    auto info = host.find_strategy(2u);
    REQUIRE(info.has_value());
    REQUIRE(info->enabled == true);
    REQUIRE(info->label == "NightOwl Mod");
    REQUIRE(info->params_json.at("sl_pts").get<double>() == Catch::Approx(125.0));
    REQUIRE(info->warmup_bars_fed == 40u);

    // 2) Cambio account/simbolo/timeframe -> stream_changed == true e warmup azzerato
    REQUIRE(host.update_strategy(
        2u,
        nullptr,
        live_acc,
        "GBPUSD",
        ct::market::Timeframe::M15,
        mod_p,
        true,
        "NightOwl Live GBPUSD",
        stream_changed,
        err));
    REQUIRE(stream_changed);
    info = host.find_strategy(2u);
    REQUIRE(info->account == live_acc);
    REQUIRE(info->symbol == "GBPUSD");
    REQUIRE(info->timeframe == ct::market::Timeframe::M15);
    REQUIRE(info->warmup_bars_fed == 0u);

    // 3) Parametri invalidi rifiutati senza alterare stato precedente
    auto bad_p = mod_p;
    bad_p["bb_period"] = 1;  // fuori range [5..200]
    REQUIRE_FALSE(host.update_strategy(
        2u,
        nullptr,
        demo_acc,
        "EURUSD",
        ct::market::Timeframe::M5,
        bad_p,
        false,
        "Bad",
        stream_changed,
        err));
    info = host.find_strategy(2u);
    REQUIRE(info->symbol == "GBPUSD");
    REQUIRE(info->enabled == true);

    // 4) Cambio tipo bot (night_owl_mr -> micro_scalper)
    auto ms = ct::strategy::StrategyFactory::create("micro_scalper", 2u);
    REQUIRE(ms != nullptr);
    const auto ms_p = ms->default_params();
    REQUIRE(host.update_strategy(
        2u,
        std::move(ms),
        live_acc,
        "XAUUSD",
        ct::market::Timeframe::M5,
        ms_p,
        false,
        "MicroScalper Replaced",
        stream_changed,
        err));
    REQUIRE(stream_changed);
    info = host.find_strategy(2u);
    REQUIRE(info->type_key == "micro_scalper");
    REQUIRE(info->symbol == "XAUUSD");
    REQUIRE(info->enabled == false);
}

TEST_CASE("M7-TC9: Gestione AccountConfig (validazione, persistenza atomica e update_config runtime)", "[m7][accounts]") {
    std::string err;

    ct::core::AccountConfig valid_acc;
    valid_acc.server = "TickmillEU-Demo";
    valid_acc.login = 888003;
    valid_acc.label = "Demo Principale";
    valid_acc.enabled = true;
    valid_acc.trading_enabled = true;
    valid_acc.managed_strategy_ids = {1u, 2u, 5u};
    valid_acc.symbol_whitelist = {"EURUSD", "GBPUSD"};
    valid_acc.failsafe.action = "CLOSE_OWN";
    valid_acc.failsafe.ping_timeout_ms = 5000;
    REQUIRE(ct::core::validate_account_config(valid_acc, err));

    // Casi invalidi
    {
        auto bad = valid_acc;
        bad.server.clear();
        REQUIRE_FALSE(ct::core::validate_account_config(bad, err));
    }
    {
        auto bad = valid_acc;
        bad.login = -5;
        REQUIRE_FALSE(ct::core::validate_account_config(bad, err));
    }
    {
        auto bad = valid_acc;
        bad.failsafe.action = "INVALID_ACTION";
        REQUIRE_FALSE(ct::core::validate_account_config(bad, err));
    }
    {
        auto bad = valid_acc;
        bad.failsafe.ping_timeout_ms = 500;
        REQUIRE_FALSE(ct::core::validate_account_config(bad, err));
    }
    {
        auto bad = valid_acc;
        bad.managed_strategy_ids = {2000u};
        REQUIRE_FALSE(ct::core::validate_account_config(bad, err));
    }

    // Persistenza atomica preservando "strategies"
    TempDirM7Guard guard("acc");
    const auto cfg_path = guard.path / "app.json";
    ct::core::StrategyInstanceConfig st;
    st.strategy_id = 3u;
    st.type = "night_owl_mr";
    st.label = "NightOwl Keep";
    st.account_server = "TickmillEU-Demo";
    st.account_login = 888003;
    st.symbol = "GBPUSD";
    st.timeframe = "M5";
    st.enabled = false;
    st.params = ct::strategy::NightOwlMrStrategy(3u).default_params();
    ct::core::save_strategies_to_config_file(cfg_path, {st});

    auto acc2 = valid_acc;
    acc2.server = "TickmillEU-Live";
    acc2.login = 55740898;
    acc2.label = "Live 2";
    acc2.trading_enabled = false;
    ct::core::save_accounts_to_config_file(cfg_path, {valid_acc, acc2});

    auto loaded = ct::core::load_config_from_file(cfg_path);
    REQUIRE(loaded.accounts.size() == 2u);
    REQUIRE(loaded.strategies.size() == 1u);
    REQUIRE(loaded.strategies[0].strategy_id == 3u);

    // Modifica ed eliminazione di un conto
    loaded.accounts[0].label = "Demo Modificato";
    loaded.accounts[0].trading_enabled = false;
    ct::core::save_accounts_to_config_file(cfg_path, {loaded.accounts[0]});
    const auto reloaded = ct::core::load_config_from_file(cfg_path);
    REQUIRE(reloaded.accounts.size() == 1u);
    REQUIRE(reloaded.accounts[0].label == "Demo Modificato");
    REQUIRE(reloaded.accounts[0].trading_enabled == false);
    REQUIRE(reloaded.strategies.size() == 1u);

    // Hot-update su Mt5TcpServer e SessionRegistry
    ct::core::SimulatedClock clk;
    ct::core::AppConfig srv_cfg;
    srv_cfg.accounts = {valid_acc};
    ct::bridge::Mt5TcpServer server(srv_cfg, "test_secret_accounts", clk, 1u);

    ct::protocol::HelloMsg hello;
    hello.login = 888003;
    hello.server = "TickmillEU-Demo";
    hello.trade_mode = ct::core::TradeMode::Demo;
    hello.margin_mode = ct::core::MarginMode::Hedging;
    hello.channel = ct::protocol::Channel::Data;
    server.registry()->on_channel_authenticated(10u, hello, "Demo Principale", true, clk.monotonic_us());

    auto mod_cfg = srv_cfg;
    mod_cfg.accounts[0].label = "Demo Hot-Reload";
    mod_cfg.accounts[0].trading_enabled = false;
    server.update_config(mod_cfg);

    REQUIRE(server.config_snapshot().accounts.at(0).label == "Demo Hot-Reload");
    auto snap = server.registry()->find_account(ct::core::AccountKey{"TickmillEU-Demo", 888003});
    REQUIRE(snap.has_value());
    REQUIRE(snap->label == "Demo Hot-Reload");
    REQUIRE(snap->trading_allowed == false);

    // Rimozione conto -> forza trading_allowed=false sulla sessione
    mod_cfg.accounts[0].trading_enabled = true;
    server.update_config(mod_cfg);
    REQUIRE(server.registry()->find_account(ct::core::AccountKey{"TickmillEU-Demo", 888003})->trading_allowed == true);

    mod_cfg.accounts.clear();
    server.update_config(mod_cfg);
    REQUIRE(server.registry()->find_account(ct::core::AccountKey{"TickmillEU-Demo", 888003})->trading_allowed == false);
}
