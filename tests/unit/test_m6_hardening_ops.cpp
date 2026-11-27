#include "analytics/performance_report.hpp"
#include "bridge/broker_adapter.hpp"
#include "bridge/replay_adapter.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/crash_handler.hpp"
#include "core/secret_store.hpp"
#include "core/triple_buffer.hpp"
#include "core/ui_snapshot.hpp"
#include "execution/multi_account_replicator.hpp"
#include "market/market_data_store.hpp"
#include "ops/alert_service.hpp"
#include "ops/mt5_supervisor.hpp"
#include "ops/standby_lease.hpp"
#include "protocol/binary_v2.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "risk/news_calendar.hpp"
#include "risk/risk_manager.hpp"
#include "storage/persistence_writer.hpp"
#include "storage/sqlite_db.hpp"
#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategy_host.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirM6Guard {
    std::filesystem::path path;
    explicit TempDirM6Guard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m6_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirM6Guard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

ct::market::SymbolSpec make_spec_m6(const std::string& sym) {
    ct::market::SymbolSpec sp;
    sp.symbol = sym;
    sp.digits = 5;
    sp.point = 0.00001;
    sp.tick_size = 0.00001;
    sp.tick_value = 1.0;
    sp.contract_size = 100000.0;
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

class MockHttpTransport final : public ct::ops::IHttpTransport {
public:
    std::deque<ct::ops::HttpResponse> scripted;
    int call_count = 0;
    std::string last_url;
    std::string last_body;

    ct::ops::HttpResponse post_json(
        const std::string& url,
        const std::string& json_body,
        int /*timeout_ms*/) override {
        ++call_count;
        last_url = url;
        last_body = json_body;
        if (!scripted.empty()) {
            auto r = scripted.front();
            scripted.pop_front();
            return r;
        }
        return ct::ops::HttpResponse{200, "ok", ""};
    }
};

class FakeMultiBroker final : public ct::bridge::IBrokerAdapter {
public:
    struct CloseRecord {
        ct::core::AccountKey account;
        std::int64_t position_id = 0;
        std::string symbol;
        std::int64_t magic = 0;
        double volume = 0.0;
    };

    std::map<ct::core::AccountKey, ct::bridge::AccountSessionSnapshot> snapshots;
    std::map<std::pair<ct::core::AccountKey, std::string>, ct::market::SymbolSpec> specs;
    std::map<ct::core::AccountKey, std::vector<ct::protocol::OpenPositionInfo>> positions;
    std::vector<ct::risk::OrderIntent> submitted_intents;
    std::vector<CloseRecord> close_records;
    ct::core::ClientOrderId next_coid = 100u;

    ct::execution::SubmitResult submit_order(const ct::risk::OrderIntent& intent) override {
        submitted_intents.push_back(intent);
        ct::protocol::OpenPositionInfo pos;
        pos.ticket = static_cast<std::int64_t>(++next_coid);
        pos.position_id = pos.ticket;
        pos.magic = static_cast<std::int64_t>(ct::core::make_magic32(intent.strategy_id, next_coid));
        pos.symbol = intent.symbol;
        pos.side = intent.side;
        pos.volume = intent.volume;
        pos.price_open = 1.10000;
        pos.sl = intent.sl;
        pos.tp = intent.tp;
        positions[intent.account].push_back(pos);

        ct::execution::SubmitResult res;
        res.accepted = true;
        res.client_order_id = next_coid;
        res.risk_decision.allowed = true;
        res.risk_decision.normalized_volume = intent.volume;
        res.initial_state = ct::execution::OrderState::Filled;
        return res;
    }

    bool modify_position(
        const ct::core::AccountKey&,
        std::int64_t,
        const std::string&,
        std::int64_t,
        double,
        double) override {
        return true;
    }

    bool close_position(
        const ct::core::AccountKey& key,
        std::int64_t position_id,
        const std::string& symbol,
        std::int64_t magic,
        double volume) override {
        close_records.push_back(CloseRecord{key, position_id, symbol, magic, volume});
        return true;
    }

    bool cancel_order(const ct::core::AccountKey&, std::int64_t, std::int64_t) override {
        return true;
    }

    std::vector<ct::protocol::OpenPositionInfo> open_positions(
        const ct::core::AccountKey& key) const override {
        if (const auto it = positions.find(key); it != positions.end()) {
            return it->second;
        }
        return {};
    }

    std::vector<ct::protocol::PendingOrderInfo> pending_orders(
        const ct::core::AccountKey&) const override {
        return {};
    }

    std::optional<ct::bridge::AccountSessionSnapshot> account_snapshot(
        const ct::core::AccountKey& key) const override {
        if (const auto it = snapshots.find(key); it != snapshots.end()) {
            return it->second;
        }
        return std::nullopt;
    }

    std::optional<ct::market::SymbolSpec> symbol_spec(
        const ct::core::AccountKey& key,
        const std::string& symbol) const override {
        if (const auto it = specs.find({key, symbol}); it != specs.end()) {
            return it->second;
        }
        return std::nullopt;
    }

    std::optional<ct::protocol::TickMsg> latest_tick(
        const ct::core::AccountKey&,
        const std::string&) const override {
        return std::nullopt;
    }

    std::vector<ct::market::Bar> bars(
        const ct::core::AccountKey&,
        const std::string&,
        ct::market::Timeframe) const override {
        return {};
    }
};

class MockProcessRunner final : public ct::ops::IProcessRunner {
public:
    std::map<std::uint64_t, bool> alive_map;
    std::uint64_t next_pid = 9000u;
    std::vector<std::string> launched_args;

    bool launch(
        const std::filesystem::path&,
        const std::string& args,
        std::uint64_t& pid_out,
        std::string&) override {
        pid_out = ++next_pid;
        alive_map[pid_out] = true;
        launched_args.push_back(args);
        return true;
    }

    bool is_alive(std::uint64_t pid) const override {
        const auto it = alive_map.find(pid);
        return (it != alive_map.end()) && it->second;
    }

    void terminate(std::uint64_t pid) override {
        alive_map[pid] = false;
    }
};

}  // namespace

TEST_CASE("TC1: Binary v2 LE roundtrip golden vector e fuzzing FrameStreamParser", "[m6][binary_v2][fuzz]") {
    ct::protocol::TickMsg tk;
    tk.sym_id = 0x1234u;
    tk.time_msc = 1764000123456LL;
    tk.bid = 1.10525;
    tk.ask = 1.10537;
    tk.last = 1.10525;
    tk.vol = 42;
    tk.flags = 6u;
    tk.stream_seq = 0x0A0B0C0Du;

    const auto payload = ct::protocol::encode_tick_v2(tk);
    REQUIRE(payload.size() == ct::protocol::kTickV2Bytes);
    REQUIRE(payload[0] == 0x34u);
    REQUIRE(payload[1] == 0x12u);
    REQUIRE(payload[46] == 0x0Du);
    REQUIRE(payload[49] == 0x0Au);

    ct::protocol::TickMsg dec_tk;
    REQUIRE(ct::protocol::decode_tick_v2(payload, dec_tk));
    REQUIRE(dec_tk.sym_id == tk.sym_id);
    REQUIRE(dec_tk.time_msc == tk.time_msc);
    REQUIRE(dec_tk.bid == Catch::Approx(tk.bid));
    REQUIRE(dec_tk.ask == Catch::Approx(tk.ask));
    REQUIRE(dec_tk.vol == tk.vol);
    REQUIRE(dec_tk.stream_seq == tk.stream_seq);

    // Frame completo da 66 byte con kFlagBinary
    const auto frame = ct::protocol::build_binary_tick_frame(
        ct::protocol::Channel::Data, 3u, tk);
    REQUIRE(frame.size() == 66u);
    ct::protocol::FrameStreamParser parser;
    parser.feed(frame);
    ct::protocol::DecodedMessage msg;
    std::string err;
    REQUIRE(parser.next_message(msg, err));
    REQUIRE(err.empty());
    REQUIRE((msg.header.flags & ct::protocol::kFlagBinary) != 0u);
    REQUIRE(msg.payload.size() == 50u);

    ct::protocol::PlaceOrderMsg po;
    po.client_order_id = 987654ULL;
    po.epoch = 4u;
    po.strategy_id = 7u;
    po.symbol = "EURUSD";
    po.side = "SELL";
    po.type = "LIMIT";
    po.filling = "FOK";
    po.deviation_pts = 15;
    po.volume = 0.08;
    po.price = 1.10800;
    po.sl = 1.11100;
    po.tp = 1.10200;
    po.expiration_msc = 1764009999000LL;
    po.magic = static_cast<std::int64_t>(ct::core::make_magic32(po.strategy_id, po.client_order_id));
    po.comment = "CT123";
    po.ttl_ms = 3000;

    auto po_bytes = ct::protocol::encode_place_order_v2(po);
    ct::protocol::PlaceOrderMsg po_out;
    REQUIRE(ct::protocol::decode_place_order_v2(po_bytes, po_out));
    REQUIRE(po_out.client_order_id == po.client_order_id);
    REQUIRE(po_out.strategy_id == po.strategy_id);
    REQUIRE(po_out.symbol == "EURUSD");
    REQUIRE(po_out.side == "SELL");
    REQUIRE(po_out.type == "LIMIT");
    REQUIRE(po_out.filling == "FOK");
    REQUIRE(po_out.volume == Catch::Approx(0.08));
    REQUIRE(po_out.comment == "CT123");

    // Corruzione / bounds
    po_bytes[18] = 9u;
    REQUIRE_FALSE(ct::protocol::decode_place_order_v2(po_bytes, po_out));
    REQUIRE_FALSE(ct::protocol::decode_tick_v2(std::span<const std::uint8_t>(payload.data(), 49u), dec_tk));

    // Fuzzing deterministico 5000 iterazioni su FrameStreamParser
    std::mt19937_64 rng(1337u);
    for (int iter = 0; iter < 5000; ++iter) {
        const std::size_t len = static_cast<std::size_t>(rng() % 96u) + 1u;
        std::vector<std::uint8_t> fuzz(len);
        for (std::size_t j = 0u; j < len; ++j) {
            fuzz[j] = static_cast<std::uint8_t>(rng() & 0xFFu);
        }
        if ((iter % 5) == 0 && len >= 16u) {
            fuzz[0] = 0x43u;
            fuzz[1] = 0x54u;
            fuzz[2] = 1u;
        }
        ct::protocol::FrameStreamParser fp;
        fp.feed(fuzz);
        for (int p = 0; p < 4; ++p) {
            ct::protocol::DecodedMessage dm;
            std::string ferr;
            if (!fp.next_message(dm, ferr)) {
                break;
            }
        }
    }
}

TEST_CASE("TC2: AlertService deduplica, retry con backoff esponenziale e stato FAILED", "[m6][alerts]") {
    TempDirM6Guard tmp("alerts");
    ct::core::SimulatedClock clk;
    clk.set_time(1000000LL, 10000LL);

    auto http = std::make_shared<MockHttpTransport>();
    http->scripted.push_back(ct::ops::HttpResponse{503, "", "Service Unavailable"});
    http->scripted.push_back(ct::ops::HttpResponse{200, "ok", ""});

    ct::ops::AlertConfig cfg;
    cfg.enabled = true;
    cfg.webhook_url = "https://example.invalid/webhook";
    cfg.dedup_window_ms = 5000;
    cfg.max_retries = 3;
    cfg.base_backoff_ms = 1000;

    ct::ops::AlertService svc(cfg, clk, http);
    svc.open_outbox(tmp.path / "telemetry.db");

    REQUIRE(svc.enqueue_alert("KS_1", "CRITICAL", "KillSwitch", "Attivato"));
    clk.advance_ms(1000);
    // Entro finestra dedup (1000 < 5000) -> scartato
    REQUIRE_FALSE(svc.enqueue_alert("KS_1", "CRITICAL", "KillSwitch", "Duplicato"));
    REQUIRE(svc.count_by_status("PENDING") == 1);

    // 1o tentativo -> HTTP 503 -> RETRY
    REQUIRE(svc.process_pending_once() == 0u);
    REQUIRE(http->call_count == 1);
    REQUIRE(svc.count_by_status("RETRY") == 1);

    // Prima del backoff (+200ms < 1000ms) non deve ritentare
    clk.advance_ms(200);
    REQUIRE(svc.process_pending_once() == 0u);
    REQUIRE(http->call_count == 1);

    // Oltre backoff -> HTTP 200 -> SENT
    clk.advance_ms(1000);
    REQUIRE(svc.process_pending_once() == 1u);
    REQUIRE(http->call_count == 2);
    REQUIRE(svc.count_by_status("SENT") == 1);

    // Esaurimento max_retries = 3 -> FAILED
    http->scripted = {
        ct::ops::HttpResponse{500, "", "Err1"},
        ct::ops::HttpResponse{500, "", "Err2"},
        ct::ops::HttpResponse{500, "", "Err3"}};
    REQUIRE(svc.enqueue_alert("FAIL_KEY", "ERROR", "Test", "Drop"));
    REQUIRE(svc.process_pending_once() == 0u);
    clk.advance_ms(1500);
    REQUIRE(svc.process_pending_once() == 0u);
    clk.advance_ms(2500);
    REQUIRE(svc.process_pending_once() == 0u);
    REQUIRE(svc.count_by_status("FAILED") == 1);
}

TEST_CASE("TC3: NewsCalendar CSV/JSON e blocco R19_NEWS_BLACKOUT in RiskManager", "[m6][news][risk]") {
    TempDirM6Guard tmp("news");
    const ct::core::TimestampMs t_nfp = 1764000000000LL;  // 16:00 UTC

    const auto csv_path = tmp.path / "news.csv";
    {
        std::ofstream ofs(csv_path);
        ofs << "time_msc,currency,impact,title\n";
        ofs << t_nfp << ",USD,HIGH,US Non-Farm Payrolls\n";
    }

    auto cal = std::make_shared<ct::risk::NewsCalendar>();
    cal->load_from_csv(csv_path);
    cal->load_from_json_string(R"([{"time_msc":1764007200000,"currency":"JPY","impact":"HIGH","title":"BOJ Policy"}])");
    REQUIRE(cal->size() == 2u);

    ct::core::AppConfig cfg;
    cfg.risk.max_risk_per_trade_pct = 2.0;
    cfg.risk.max_margin_usage_pct = 50.0;
    cfg.risk.min_margin_level_pct = 150.0;
    cfg.risk.max_ccy_exposure_lots = 1.0;

    ct::risk::RiskManager rm(cfg);
    rm.set_news_calendar(cal, 15, 15);

    ct::risk::OrderIntent intent;
    intent.account = {"TickmillEU-Demo", 1001};
    intent.strategy_id = 1u;
    intent.symbol = "EURUSD";
    intent.side = "BUY";
    intent.volume = 0.02;
    intent.sl = 1.09500;

    ct::risk::PreTradeContext ctx;
    ctx.session.key = intent.account;
    ctx.session.health = ct::bridge::SessionHealth::Ready;
    ctx.session.data_connected = true;
    ctx.session.exec_connected = true;
    ctx.session.terminal_connected = true;
    ctx.session.trading_allowed = true;
    ctx.session.trade_allowed_flags = {true, true, true, true};
    ctx.session.balance = 10000.0;
    ctx.session.equity = 10000.0;
    ctx.session.leverage = 30;
    ctx.spec = make_spec_m6("EURUSD");
    ctx.latest_tick = ct::protocol::TickMsg{1u, "EURUSD", t_nfp - 10LL * 60000LL, 1.10000, 1.10010, 1.10000, 10, 0u, 1u};
    ctx.server_time_msc = ctx.latest_tick->time_msc;
    ctx.now_mono_us = 1000;

    const auto d_blk = rm.evaluate(intent, ctx);
    REQUIRE_FALSE(d_blk.allowed);
    REQUIRE(d_blk.rule_id == "R19_NEWS_BLACKOUT");

    // GBPUSD lontano dall'evento JPY (T+20m dopo NFP USD, ma su USD c'e' T0) -> usiamo GBPJPY? No, testiamo EURUSD fuori finestra (+20m)
    ctx.latest_tick->time_msc = t_nfp + 20LL * 60000LL;
    ctx.server_time_msc = ctx.latest_tick->time_msc;
    const auto d_ok = rm.evaluate(intent, ctx);
    REQUIRE(d_ok.allowed);
}

TEST_CASE("TC4: PerformanceMetrics Sharpe/Sortino/SQN/MFE/MAE e report HTML+SVG", "[m6][analytics]") {
    TempDirM6Guard tmp("analytics");
    ct::core::AppConfig cfg;
    cfg.risk.max_ccy_exposure_lots = 0.20;
    ct::bridge::ReplayConfig rc;
    rc.fidelity = ct::bridge::ReplayFidelity::L2_BrokerConstraints;
    rc.seed = 42u;

    ct::bridge::ReplayAdapter adapter(rc, cfg);
    adapter.register_symbol_spec(make_spec_m6("EURUSD"));
    ct::strategy::StrategyHost host(adapter.clock(), adapter);
    adapter.set_order_update_callback(
        [&host](const ct::core::AccountKey& acc, const ct::strategy::StrategyOrderUpdate& u) {
            host.on_order_update(acc, u);
        });
    std::string err;
    REQUIRE(host.register_strategy(
        std::make_unique<ct::strategy::EmaAtrStrategy>(1u),
        rc.account,
        "EURUSD",
        ct::market::Timeframe::M1,
        ct::strategy::EmaAtrStrategy(1u).default_params(),
        true,
        err));

    const auto ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1764000000000LL, 180, 1.10000, 0.00001);
    const auto rep = adapter.run_ticks("EURUSD", ct::market::Timeframe::M1, ticks, host);
    const auto pm = ct::analytics::compute_performance_metrics(rep);

    REQUIRE(pm.trades_total > 0u);
    REQUIRE(std::isfinite(pm.sharpe_ratio));
    REQUIRE(std::isfinite(pm.sortino_ratio));
    REQUIRE(std::isfinite(pm.sqn));
    REQUIRE(pm.max_favorable_excursion >= 0.0);
    REQUIRE(pm.max_adverse_excursion >= 0.0);

    const auto html_path = tmp.path / "report_m6.html";
    ct::analytics::write_html_report(html_path, "M6 Verify Report", rep, pm);
    REQUIRE(std::filesystem::exists(html_path));

    std::ifstream ifs(html_path);
    const std::string content(
        (std::istreambuf_iterator<char>(ifs)),
        std::istreambuf_iterator<char>());
    REQUIRE(content.find("<svg") != std::string::npos);
    REQUIRE(content.find("<polyline") != std::string::npos);
    REQUIRE(content.find("0x") != std::string::npos);
}

TEST_CASE("TC5: MultiAccountReplicator scala volumi, mappa simboli ed esegue unwind selettivo", "[m6][replicator]") {
    FakeMultiBroker broker;
    const ct::core::AccountKey master{"TickmillEU-Demo", 1};
    const ct::core::AccountKey f1{"TickmillEU-Demo", 2};
    const ct::core::AccountKey f2{"TickmillEU-Demo", 3};

    ct::bridge::AccountSessionSnapshot s_master{master, "M"};
    s_master.equity = 10000.0;
    ct::bridge::AccountSessionSnapshot s_f1{f1, "F1"};
    s_f1.equity = 5000.0;
    ct::bridge::AccountSessionSnapshot s_f2{f2, "F2"};
    s_f2.equity = 20000.0;

    broker.snapshots[master] = s_master;
    broker.snapshots[f1] = s_f1;
    broker.snapshots[f2] = s_f2;
    broker.specs[{f1, "EURUSD.r"}] = make_spec_m6("EURUSD.r");
    broker.specs[{f2, "EURUSD"}] = make_spec_m6("EURUSD");

    ct::execution::MultiAccountReplicator rep(broker);
    rep.add_route(ct::execution::FollowerRoute{
        .follower_account = f1,
        .symbol_map = {{"EURUSD", "EURUSD.r"}},
        .risk_scale = 1.0,
        .enabled = true,
        .unwind_policy = ct::execution::UnwindPolicy::Proportional});
    rep.add_route(ct::execution::FollowerRoute{
        .follower_account = f2,
        .symbol_map = {},
        .risk_scale = 0.5,
        .enabled = true,
        .unwind_policy = ct::execution::UnwindPolicy::FullClose});

    ct::risk::OrderIntent mi;
    mi.account = master;
    mi.strategy_id = 1u;
    mi.symbol = "EURUSD";
    mi.side = "BUY";
    mi.volume = 0.10;
    mi.sl = 1.09500;

    const auto open_res = rep.replicate_open(master, mi);
    REQUIRE(open_res.size() == 2u);
    REQUIRE(open_res[0].accepted);
    REQUIRE(open_res[0].mapped_symbol == "EURUSD.r");
    REQUIRE(open_res[0].target_volume == Catch::Approx(0.05));
    REQUIRE(open_res[1].accepted);
    REQUIRE(open_res[1].mapped_symbol == "EURUSD");
    REQUIRE(open_res[1].target_volume == Catch::Approx(0.10));

    // Unwind parziale 50% su master: f1 chiude 0.02 (floor di 0.025), f2 usa FullClose (0.0)
    const auto close_res = rep.replicate_close(master, 1u, "EURUSD", 0.5);
    REQUIRE(close_res.size() == 2u);
    REQUIRE(broker.close_records.size() == 2u);
    REQUIRE(broker.close_records[0].account == f1);
    REQUIRE(broker.close_records[0].volume == Catch::Approx(0.02));
    REQUIRE(broker.close_records[1].account == f2);
    REQUIRE(broker.close_records[1].volume == Catch::Approx(0.0));
}

TEST_CASE("TC6: StandbyLease fencing epoch, Mt5Supervisor watchdog e write_minidump_now", "[m6][ops][standby][supervisor][crash]") {
    TempDirM6Guard tmp("ops");
    ct::core::SimulatedClock clk;
    clk.set_time(1000000LL, 10000LL);

    // 1. Hot-Standby Lease con fencing epoch
    ct::ops::StandbyLease lease(clk);
    lease.open(tmp.path / "lease.db");

    auto tok_p = lease.try_acquire("node_primary", 5000);
    REQUIRE(tok_p.has_value());
    REQUIRE(tok_p->epoch == 1u);
    REQUIRE_FALSE(lease.try_acquire("node_secondary", 5000).has_value());
    REQUIRE(lease.renew(*tok_p, 5000));

    clk.advance_ms(6000);  // Scaduto TTL primary
    auto tok_s = lease.try_acquire("node_secondary", 5000);
    REQUIRE(tok_s.has_value());
    REQUIRE(tok_s->epoch == 2u);

    REQUIRE_FALSE(lease.renew(*tok_p, 5000));
    REQUIRE_FALSE(lease.is_active_owner(*tok_p));
    REQUIRE(lease.is_active_owner(*tok_s));
    REQUIRE(lease.release(*tok_s));
    lease.close();

    // 2. Mt5Supervisor portable INI + DPAPI + watchdog backoff
    const auto pwd_dpapi = tmp.path / "mt5_pwd.dpapi";
    ct::core::SecretStore::save_secret(pwd_dpapi, "SupSecret!2026");

    auto runner = std::make_shared<MockProcessRunner>();
    ct::ops::Mt5Supervisor sup(clk, runner);
    ct::ops::Mt5InstanceConfig icfg;
    icfg.instance_id = "demo_node";
    icfg.terminal_exe = "C:/MT5/terminal64.exe";
    icfg.portable_dir = tmp.path / "mt5_portable";
    icfg.login = 888001;
    icfg.server = "TickmillEU-Demo";
    icfg.password_dpapi_path = pwd_dpapi;
    icfg.max_restarts = 2;
    icfg.base_backoff_ms = 2000;
    REQUIRE(sup.add_instance(icfg));
    REQUIRE(sup.start_instance("demo_node"));

    auto st = sup.states();
    REQUIRE(st.size() == 1u);
    REQUIRE(st[0].running);
    const std::uint64_t pid1 = st[0].pid;

    // Controlla che il file INI sia stato scritto con Login/Server/Password
    const auto ini_file = icfg.portable_dir / "supervisor_demo_node.ini";
    REQUIRE(std::filesystem::exists(ini_file));
    {
        std::ifstream ifs(ini_file);
        const std::string ini_txt((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        REQUIRE(ini_txt.find("Login=888001") != std::string::npos);
        REQUIRE(ini_txt.find("Server=TickmillEU-Demo") != std::string::npos);
        REQUIRE(ini_txt.find("Password=SupSecret!2026") != std::string::npos);
    }

    // Simula crash -> backoff 2000 ms
    runner->terminate(pid1);
    REQUIRE(sup.poll_watchdog() == 0u);  // Rilevato crash, attende backoff 2000ms
    clk.advance_ms(1999);
    REQUIRE(sup.poll_watchdog() == 0u);
    clk.advance_ms(1);
    REQUIRE(sup.poll_watchdog() == 1u);
    st = sup.states();
    REQUIRE(st[0].running);
    REQUIRE(st[0].pid != pid1);
    REQUIRE(st[0].restart_count == 1);

    sup.stop_all();
    REQUIRE_FALSE(sup.states()[0].running);

    // 3. Crash dump handler / write_minidump_now
    ct::core::install_crash_dump_handler(tmp.path / "dumps", "test_m6");
    std::string dump_err;
    const auto dmp_path = tmp.path / "dumps" / "diag_m6.dmp";
    REQUIRE(ct::core::write_minidump_now(dmp_path, dump_err));
    REQUIRE(std::filesystem::exists(dmp_path));
    REQUIRE(std::filesystem::file_size(dmp_path) > 0u);
}

TEST_CASE("TC7: Soak test 20.000 tick su MarketDataStore + StrategyHost + PersistenceWriter + Backup WAL", "[m6][soak][benchmark]") {
    TempDirM6Guard tmp("soak");
    const auto tel_path = tmp.path / "telemetry_soak.db";
    const auto bkp_path = tmp.path / "telemetry_soak_backup.db";

    ct::storage::PersistenceWriter persistence(32768u);
    persistence.start(tel_path);

    FakeMultiBroker broker;
    const ct::core::AccountKey acc{"TickmillEU-Replay", 999001};
    ct::bridge::AccountSessionSnapshot snap{acc, "Soak"};
    snap.equity = 10000.0;
    broker.snapshots[acc] = snap;
    broker.specs[{acc, "EURUSD"}] = make_spec_m6("EURUSD");

    ct::core::SimulatedClock clk;
    ct::market::MarketDataStore mds(4096u, 10000u);
    mds.set_symbol_point(acc, "EURUSD", 0.00001);
    ct::strategy::StrategyHost host(clk, broker);
    std::string err;
    REQUIRE(host.register_strategy(
        std::make_unique<ct::strategy::EmaAtrStrategy>(1u),
        acc,
        "EURUSD",
        ct::market::Timeframe::M1,
        ct::strategy::EmaAtrStrategy(1u).default_params(),
        true,
        err));

    ct::core::TripleBuffer<ct::core::UiSnapshot> ui_tb;
    const auto ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1764000000000LL, 5000, 1.10000, 0.00001);
    REQUIRE(ticks.size() == 20000u);

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0u; i < ticks.size(); ++i) {
        const auto& tk = ticks[i];
        clk.set_time(tk.time_msc * 1000LL, tk.time_msc);
        const auto closed = mds.on_tick(acc, tk);
        host.on_tick(acc, tk);
        for (const auto& [tf, bar] : closed) {
            host.on_bar_closed(acc, "EURUSD", tf, bar);
        }
        if ((i % 100u) == 0u) {
            (void)persistence.enqueue_clock_sync(ct::storage::ClockSyncRecord{
                clk.monotonic_us(), "TickmillEU-Replay:999001", 200, 500, 0, 180, true});
            auto& w = ui_tb.write_buffer();
            w.seq = i + 1u;
            w.total_ticks = i + 1u;
            ui_tb.publish();
            (void)ui_tb.read_latest();
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double elapsed_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
    const double us_per_tick = elapsed_us / static_cast<double>(ticks.size());

    persistence.flush();
    persistence.backup_to(bkp_path);
    REQUIRE(persistence.dropped_count() == 0u);
    REQUIRE(mds.total_ticks_ingested() == 20000u);
    REQUIRE(mds.total_bars_closed() >= 4999u);
    REQUIRE(us_per_tick < 250.0);

    persistence.stop();

    ct::storage::SqliteDb verify_db;
    verify_db.open(bkp_path, false);
    auto st = verify_db.prepare("PRAGMA integrity_check;");
    REQUIRE(st.step_row());
    REQUIRE(st.col_text(0) == "ok");
    verify_db.close();
}
