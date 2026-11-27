#include "bridge/live_broker_adapter.hpp"
#include "bridge/replay_adapter.hpp"
#include "bridge/runtime_m2_wiring.hpp"
#include "bridge/session_registry.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/symbol_spec_cache.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "protocol/hmac_auth.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"
#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategy_host.hpp"

#include <asio.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirM5Guard {
    std::filesystem::path path;
    explicit TempDirM5Guard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m5_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirM5Guard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

ct::market::SymbolSpec make_eurusd_spec() {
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
    spec.stops_level = 5;
    spec.trade_mode = 4;
    spec.currency_base = "EUR";
    spec.currency_profit = "USD";
    spec.currency_margin = "EUR";
    return spec;
}

ct::core::AppConfig make_replay_app_cfg() {
    ct::core::AppConfig cfg;
    cfg.risk.max_risk_per_trade_pct = 1.0;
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

ct::bridge::ReplayReport execute_replay_eurusd(
    ct::bridge::ReplayFidelity fidelity,
    std::uint64_t seed,
    const std::vector<ct::protocol::TickMsg>& ticks,
    const nlohmann::json& strat_params,
    double commission_rt = 4.0) {
    ct::bridge::ReplayConfig rc;
    rc.fidelity = fidelity;
    rc.seed = seed;
    rc.account = ct::core::AccountKey{"TickmillEU-Replay", 100001};
    rc.commission_per_lot_roundtrip = commission_rt;

    ct::bridge::ReplayAdapter adapter(rc, make_replay_app_cfg());
    adapter.register_symbol_spec(make_eurusd_spec());

    ct::strategy::StrategyHost host(adapter.clock(), adapter);
    adapter.set_order_update_callback(
        [&host](const ct::core::AccountKey& acc, const ct::strategy::StrategyOrderUpdate& upd) {
            host.on_order_update(acc, upd);
        });

    std::string err;
    REQUIRE(host.register_strategy(
        std::make_unique<ct::strategy::EmaAtrStrategy>(1u),
        rc.account,
        "EURUSD",
        ct::market::Timeframe::M1,
        strat_params,
        true,
        err));

    return adapter.run_ticks("EURUSD", ct::market::Timeframe::M1, ticks, host);
}

std::vector<ct::protocol::TickMsg> build_cross_bars_ticks(
    const std::string& symbol,
    ct::core::TimestampMs start_msc,
    double base_price,
    double point) {
    // 8 barre in leggero calo seguite da 8 barre in forte salita: innesca crossover BULL netto
    std::vector<ct::protocol::TickMsg> out;
    double prev = base_price;
    std::uint32_t seq = 0u;
    for (int b = 0; b < 16; ++b) {
        const double delta = (b < 8) ? (-8.0 * point) : (+35.0 * point);
        const double open = prev;
        const double close = prev + delta;
        const double hi = std::max(open, close) + 12.0 * point;
        const double lo = std::min(open, close) - 12.0 * point;
        prev = close;

        const ct::core::TimestampMs bar_open = start_msc + static_cast<ct::core::TimestampMs>(b) * 60000LL;
        const std::array<double, 4> seq_px =
            (close >= open) ? std::array<double, 4>{open, lo, hi, close}
                            : std::array<double, 4>{open, hi, lo, close};
        for (int k = 0; k < 4; ++k) {
            ct::protocol::TickMsg tk;
            tk.symbol = symbol;
            tk.time_msc = bar_open + static_cast<ct::core::TimestampMs>(k) * 15000LL;
            tk.bid = seq_px[static_cast<std::size_t>(k)];
            tk.ask = tk.bid + 10.0 * point;
            tk.last = tk.bid;
            tk.vol = 10;
            tk.stream_seq = ++seq;
            out.push_back(std::move(tk));
        }
    }
    return out;
}

class SimM5Client {
public:
    explicit SimM5Client(std::uint16_t port)
        : socket_(io_) {
        const asio::ip::tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), port);
        socket_.connect(ep);
        socket_.set_option(asio::ip::tcp::no_delay(true));
    }

    ~SimM5Client() { close(); }

    void close() {
        std::error_code ec;
        if (socket_.is_open()) {
            socket_.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
            socket_.close(ec);
        }
    }

    ct::protocol::DecodedMessage read_next() {
        for (;;) {
            ct::protocol::DecodedMessage msg;
            std::string err;
            if (parser_.next_message(msg, err)) {
                return msg;
            }
            REQUIRE(err.empty());
            std::array<std::uint8_t, 4096> buf{};
            const std::size_t n = socket_.read_some(asio::buffer(buf));
            parser_.feed(std::span<const std::uint8_t>(buf.data(), n));
        }
    }

    void send_json(
        ct::protocol::MsgType type,
        ct::protocol::Channel ch,
        std::uint32_t seq_or_req,
        const nlohmann::json& j) {
        auto frame = ct::protocol::build_json_frame(type, ch, ct::protocol::kFlagPriority, 1u, seq_or_req, j);
        asio::write(socket_, asio::buffer(frame));
    }

    void authenticate(
        ct::protocol::Channel channel,
        std::int64_t login,
        const std::string& server,
        std::string_view secret) {
        const auto ch = read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(ch.header.msg_type) ==
                ct::protocol::MsgType::AuthChallenge);
        const auto ch_obj = ct::protocol::decode_auth_challenge(nlohmann::json::parse(ch.payload_text()));

        ct::protocol::HelloMsg hello;
        hello.login = login;
        hello.server = server;
        hello.currency = "EUR";
        hello.leverage = 30;
        hello.trade_mode = ct::core::TradeMode::Demo;
        hello.margin_mode = ct::core::MarginMode::Hedging;
        hello.channel = channel;
        hello.hmac_hex = ct::protocol::hmac_sha256_hex(
            secret,
            ct::protocol::build_hello_hmac_input(ch_obj.nonce_hex, login, server, hello.channel));
        send_json(ct::protocol::MsgType::Hello, channel, 1u, ct::protocol::to_json(hello));

        const auto ack = read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(ack.header.msg_type) ==
                ct::protocol::MsgType::HelloAck);
    }

    void send_ready_ping(ct::protocol::Channel channel, ct::core::TimestampMs srv_msc) {
        ct::protocol::PingPongMsg pp;
        pp.t_pc_send_us = 1000;
        pp.t_srv_msc = srv_msc;
        pp.terminal_connected = true;
        pp.trade_allowed = {true, true, true, true};
        pp.ping_last_us = 500;
        send_json(ct::protocol::MsgType::Ping, channel, 0u, ct::protocol::to_json(pp));
    }

private:
    asio::io_context io_;
    asio::ip::tcp::socket socket_;
    ct::protocol::FrameStreamParser parser_;
};

}  // namespace

TEST_CASE("TC1: ReplayAdapter produce risultati bit-identici su L0, L1 e L2", "[replay][determinism]") {
    const auto ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1764000000000LL, 180, 1.10000, 0.00001);
    const auto params = ct::strategy::EmaAtrStrategy(1u).default_params();

    for (const auto fid : {
             ct::bridge::ReplayFidelity::L0_BasicBidAsk,
             ct::bridge::ReplayFidelity::L1_LatencyAndSlippage,
             ct::bridge::ReplayFidelity::L2_BrokerConstraints}) {
        const auto r1 = execute_replay_eurusd(fid, 42u, ticks, params);
        const auto r2 = execute_replay_eurusd(fid, 42u, ticks, params);

        REQUIRE(r1.orders_filled > 0u);
        REQUIRE(r1.deterministic_hash == r2.deterministic_hash);
        REQUIRE(r1.deals.size() == r2.deals.size());
        REQUIRE(r1.orders_submitted == r2.orders_submitted);
        REQUIRE(r1.orders_filled == r2.orders_filled);
        REQUIRE(r1.orders_rejected == r2.orders_rejected);
        REQUIRE(r1.final_balance == r2.final_balance);
        REQUIRE(r1.final_equity == r2.final_equity);
        REQUIRE(r1.net_pnl == r2.net_pnl);
    }
}

TEST_CASE("TC2: Fedelta L0 vs L2, blackout rollover e zero-lookahead truncation check", "[replay][fidelity][zerolookahead]") {
    const auto trend_ticks = ct::bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1764000000000LL, 180, 1.10000, 0.00001);
    const auto default_params = ct::strategy::EmaAtrStrategy(1u).default_params();

    const auto r_l0 = execute_replay_eurusd(
        ct::bridge::ReplayFidelity::L0_BasicBidAsk, 42u, trend_ticks, default_params, 4.0);
    const auto r_l2 = execute_replay_eurusd(
        ct::bridge::ReplayFidelity::L2_BrokerConstraints, 42u, trend_ticks, default_params, 4.0);

    REQUIRE(r_l0.orders_filled > 0u);
    REQUIRE(r_l2.orders_filled > 0u);
    REQUIRE(r_l0.total_commission == 0.0);
    REQUIRE(r_l2.total_commission < 0.0);
    REQUIRE(r_l0.deterministic_hash != r_l2.deterministic_hash);

    // Finestra blackout rollover: start alle 23:46 UTC => cross barre 9..13 avviene in [23:55..23:59 UTC]
    const ct::core::TimestampMs day_start_msc = 20416LL * 86400000LL;
    const ct::core::TimestampMs blackout_start_msc = day_start_msc + 23LL * 3600000LL + 46LL * 60000LL;
    const auto blackout_ticks = build_cross_bars_ticks("EURUSD", blackout_start_msc, 1.10000, 0.00001);
    const nlohmann::json fast_params{
        {"ema_fast", 3},
        {"ema_slow", 6},
        {"atr_period", 4},
        {"sl_atr_mult", 1.5},
        {"tp_atr_mult", 2.5},
        {"risk_pct", 0.50},
        {"max_open_positions", 1},
        {"max_lots", 0.05},
        {"min_atr_pts", 0.0}};

    const auto rb_l0 = execute_replay_eurusd(
        ct::bridge::ReplayFidelity::L0_BasicBidAsk, 42u, blackout_ticks, fast_params);
    const auto rb_l2 = execute_replay_eurusd(
        ct::bridge::ReplayFidelity::L2_BrokerConstraints, 42u, blackout_ticks, fast_params);

    REQUIRE(rb_l0.orders_filled > 0u);
    REQUIRE(rb_l0.orders_rejected == 0u);
    REQUIRE(rb_l2.orders_rejected > 0u);
    REQUIRE(rb_l2.orders_filled == 0u);

    // Zero-lookahead truncation check su L2: prime K = 80 barre (320 tick) vs serie completa 180 barre
    constexpr std::size_t kCutoffTicks = 80u * 4u;
    REQUIRE(trend_ticks.size() > kCutoffTicks);
    const std::vector<ct::protocol::TickMsg> prefix_ticks(
        trend_ticks.begin(),
        trend_ticks.begin() + static_cast<std::ptrdiff_t>(kCutoffTicks));
    const ct::core::TimestampMs cutoff_msc = prefix_ticks.back().time_msc;

    const auto r_prefix = execute_replay_eurusd(
        ct::bridge::ReplayFidelity::L2_BrokerConstraints, 42u, prefix_ticks, default_params);
    const auto r_full = r_l2;

    std::vector<ct::storage::DealRecord> full_prefix_deals;
    for (const auto& d : r_full.deals) {
        if (d.time_msc <= cutoff_msc) {
            full_prefix_deals.push_back(d);
        }
    }
    REQUIRE(r_prefix.deals.size() == full_prefix_deals.size());
    for (std::size_t i = 0u; i < r_prefix.deals.size(); ++i) {
        REQUIRE(r_prefix.deals[i].entry == full_prefix_deals[i].entry);
        REQUIRE(r_prefix.deals[i].time_msc == full_prefix_deals[i].time_msc);
        REQUIRE(r_prefix.deals[i].price == Catch::Approx(full_prefix_deals[i].price));
        REQUIRE(r_prefix.deals[i].volume == Catch::Approx(full_prefix_deals[i].volume));
        REQUIRE(r_prefix.deals[i].profit == Catch::Approx(full_prefix_deals[i].profit));
        REQUIRE(r_prefix.deals[i].commission == Catch::Approx(full_prefix_deals[i].commission));
    }
    REQUIRE(r_prefix.equity_curve.size() == 79u);
    REQUIRE(r_full.equity_curve.size() >= r_prefix.equity_curve.size());
    for (std::size_t i = 0u; i < r_prefix.equity_curve.size(); ++i) {
        REQUIRE(r_prefix.equity_curve[i] == Catch::Approx(r_full.equity_curve[i]));
    }
}

TEST_CASE("TC3: StrategyHost lifecycle, validazione hot-reload JSON e metriche", "[strategy][host]") {
    ct::bridge::ReplayConfig rc;
    ct::bridge::ReplayAdapter adapter(rc, make_replay_app_cfg());
    ct::strategy::StrategyHost host(adapter.clock(), adapter);

    const ct::core::AccountKey acc{"TickmillEU-Demo", 12345};
    std::string err;

    REQUIRE(host.register_strategy(
        std::make_unique<ct::strategy::EmaAtrStrategy>(1u),
        acc,
        "EURUSD",
        ct::market::Timeframe::M1,
        ct::strategy::EmaAtrStrategy(1u).default_params(),
        false,
        err));

    // Duplicato rifiutato
    REQUIRE_FALSE(host.register_strategy(
        std::make_unique<ct::strategy::EmaAtrStrategy>(1u),
        acc,
        "EURUSD",
        ct::market::Timeframe::M1,
        nlohmann::json::object(),
        false,
        err));

    REQUIRE(host.set_strategy_enabled(1u, true));
    REQUIRE(host.find_strategy(1u)->enabled);
    REQUIRE(host.set_strategy_enabled(1u, false));
    REQUIRE_FALSE(host.find_strategy(1u)->enabled);

    // Hot-reload JSON valido
    const nlohmann::json valid_cfg{
        {"ema_fast", 5},
        {"ema_slow", 13},
        {"atr_period", 10},
        {"sl_atr_mult", 2.0},
        {"tp_atr_mult", 3.0},
        {"risk_pct", 0.75},
        {"max_open_positions", 1},
        {"max_lots", 0.05},
        {"min_atr_pts", 2.0}};
    REQUIRE(host.reload_strategy_params(1u, valid_cfg, err));
    REQUIRE(host.find_strategy(1u)->params_json.at("ema_fast").get<int>() == 5);
    REQUIRE(host.find_strategy(1u)->last_error.empty());

    // Hot-reload JSON invalido (ema_fast >= ema_slow): rifiutato ma parametri precedenti preservati
    const nlohmann::json invalid_cfg{
        {"ema_fast", 30},
        {"ema_slow", 10}};
    REQUIRE_FALSE(host.reload_strategy_params(1u, invalid_cfg, err));
    const auto info_after = host.find_strategy(1u);
    REQUIRE(info_after.has_value());
    REQUIRE(info_after->params_json.at("ema_fast").get<int>() == 5);
    REQUIRE_FALSE(info_after->last_error.empty());

    // Aggiornamento metriche P&L chiuso
    for (const double pnl : {30.0, -10.0, 20.0}) {
        ct::strategy::StrategyOrderUpdate upd;
        upd.strategy_id = 1u;
        upd.symbol = "EURUSD";
        upd.state = ct::execution::OrderState::Filled;
        upd.has_realized_pnl = true;
        upd.realized_net_pnl = pnl;
        host.on_order_update(acc, upd);
    }
    const auto m = host.find_strategy(1u)->metrics;
    REQUIRE(m.trades_total == 3u);
    REQUIRE(m.wins == 2u);
    REQUIRE(m.losses == 1u);
    REQUIRE(m.net_pnl == Catch::Approx(40.0));
    REQUIRE(m.win_rate_pct() == Catch::Approx(66.6666667));
    REQUIRE(m.profit_factor() == Catch::Approx(5.0));
    REQUIRE(m.max_drawdown_pct > 0.0);
}

TEST_CASE("TC4: End-to-end EmaAtrStrategy -> LiveBrokerAdapter -> Mt5TcpServer PLACE_ORDER", "[strategy][live]") {
    TempDirM5Guard tmp("live_e2e");

    ct::core::AppConfig cfg = make_replay_app_cfg();
    cfg.server.bind_address = "127.0.0.1";
    cfg.server.port = 0u;
    cfg.server.heartbeat_interval_ms = 5000;
    cfg.databases.journal_path = (tmp.path / "journal.db").string();
    cfg.databases.telemetry_path = (tmp.path / "telemetry.db").string();
    cfg.accounts.push_back(ct::core::AccountConfig{
        .server = "TickmillEU-Demo",
        .login = 777001,
        .label = "LiveE2E Demo",
        .enabled = true,
        .trading_enabled = true,
        .managed_strategy_ids = {1},
        .symbol_whitelist = {"EURUSD"},
        .failsafe = {5000, "FREEZE"}});

    ct::storage::IntentJournal journal;
    journal.open(cfg.databases.journal_path);
    const auto epoch = journal.next_epoch();

    ct::storage::PersistenceWriter persistence;
    persistence.start(cfg.databases.telemetry_path);

    auto spec_cache = std::make_shared<ct::market::SymbolSpecCache>();
    auto market_data = std::make_shared<ct::market::MarketDataStore>();
    const std::string secret = "m5_live_e2e_secret";
    ct::core::SystemClock clock;

    ct::bridge::Mt5TcpServer server(cfg, secret, clock, epoch);
    ct::risk::RiskManager risk(cfg);
    ct::execution::OrderManager order_manager(
        clock, server, risk, journal, persistence, spec_cache, market_data);
    order_manager.load_state_from_journal();
    ct::execution::Reconciler reconciler(server, order_manager);
    ct::bridge::LiveBrokerAdapter broker_adapter(
        order_manager, reconciler, server.registry(), spec_cache, market_data);
    ct::strategy::StrategyHost strategy_host(clock, broker_adapter);

    const ct::core::AccountKey acc_key{"TickmillEU-Demo", 777001};
    const nlohmann::json live_params{
        {"ema_fast", 3},
        {"ema_slow", 6},
        {"atr_period", 4},
        {"sl_atr_mult", 1.5},
        {"tp_atr_mult", 2.5},
        {"risk_pct", 0.50},
        {"max_open_positions", 1},
        {"max_lots", 0.05},
        {"min_atr_pts", 0.0}};
    std::string reg_err;
    REQUIRE(strategy_host.register_strategy(
        std::make_unique<ct::strategy::EmaAtrStrategy>(1u),
        acc_key,
        "EURUSD",
        ct::market::Timeframe::M1,
        live_params,
        false,
        reg_err));

    ct::bridge::install_m2_runtime_hooks(ct::bridge::RuntimeM2Context{
        cfg, clock, server, journal, persistence, spec_cache, market_data,
        &order_manager, &reconciler, &strategy_host});
    REQUIRE(server.start());

    const ct::core::TimestampMs base_msc = 1764000000000LL;  // 16:00 UTC

    // 1. Client Data autenticato + Specs + Backfill vuoto + Ping + AccountSnapshot
    SimM5Client data_client(server.bound_port());
    data_client.authenticate(ct::protocol::Channel::Data, 777001, "TickmillEU-Demo", secret);

    const auto specs_cmd = data_client.read_next();
    REQUIRE(static_cast<ct::protocol::MsgType>(specs_cmd.header.msg_type) ==
            ct::protocol::MsgType::GetSymbolSpecs);
    ct::protocol::CmdReplyMsg specs_rep;
    specs_rep.req_id = specs_cmd.header.seq_or_req_id;
    specs_rep.ok = true;
    specs_rep.data_json = R"({"specs":[{"symbol":"EURUSD","digits":5,"point":0.00001,"tick_size":0.00001,"tick_value":1.0,"contract_size":100000.0,"volume_min":0.01,"volume_max":100.0,"volume_step":0.01,"stops_level":5,"trade_mode":4,"currency_base":"EUR","currency_profit":"USD","currency_margin":"EUR"}]})";
    data_client.send_json(
        ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Data, specs_rep.req_id, ct::protocol::to_json(specs_rep));

    const auto hist_cmd = data_client.read_next();
    REQUIRE(static_cast<ct::protocol::MsgType>(hist_cmd.header.msg_type) ==
            ct::protocol::MsgType::GetHistoryBars);
    ct::protocol::CmdReplyMsg hist_rep;
    hist_rep.req_id = hist_cmd.header.seq_or_req_id;
    hist_rep.ok = true;
    hist_rep.data_json = R"({"symbol":"EURUSD","timeframe":"M1","bars":[]})";
    data_client.send_json(
        ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Data, hist_rep.req_id, ct::protocol::to_json(hist_rep));

    data_client.send_ready_ping(ct::protocol::Channel::Data, base_msc);
    ct::protocol::AccountSnapshotMsg acc_snap;
    acc_snap.balance = 10000.0;
    acc_snap.equity = 10000.0;
    acc_snap.margin = 0.0;
    acc_snap.free_margin = 10000.0;
    acc_snap.margin_level = 0.0;
    acc_snap.srv_time_msc = base_msc;
    acc_snap.stream_seq = 1u;
    data_client.send_json(
        ct::protocol::MsgType::AccountSnapshot, ct::protocol::Channel::Data, 1u, ct::protocol::to_json(acc_snap));

    // 2. Client Exec autenticato + thread responder per Reconciler + PlaceOrder
    SimM5Client exec_client(server.bound_port());
    exec_client.authenticate(ct::protocol::Channel::Exec, 777001, "TickmillEU-Demo", secret);
    exec_client.send_ready_ping(ct::protocol::Channel::Exec, base_msc);

    std::atomic<bool> place_order_received{false};
    std::optional<ct::protocol::PlaceOrderMsg> captured_order;

    std::thread exec_thread([&]() {
        while (!place_order_received.load(std::memory_order_acquire)) {
            const auto msg = exec_client.read_next();
            const auto mtype = static_cast<ct::protocol::MsgType>(msg.header.msg_type);
            if (mtype == ct::protocol::MsgType::GetOpenPositions) {
                ct::protocol::CmdReplyMsg rep;
                rep.req_id = msg.header.seq_or_req_id;
                rep.ok = true;
                rep.data_json = R"({"positions":[]})";
                exec_client.send_json(
                    ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Exec, rep.req_id, ct::protocol::to_json(rep));
            } else if (mtype == ct::protocol::MsgType::GetPendingOrders) {
                ct::protocol::CmdReplyMsg rep;
                rep.req_id = msg.header.seq_or_req_id;
                rep.ok = true;
                rep.data_json = R"({"orders":[]})";
                exec_client.send_json(
                    ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Exec, rep.req_id, ct::protocol::to_json(rep));
            } else if (mtype == ct::protocol::MsgType::GetDealsHistory) {
                ct::protocol::CmdReplyMsg rep;
                rep.req_id = msg.header.seq_or_req_id;
                rep.ok = true;
                rep.data_json = R"({"deals":[]})";
                exec_client.send_json(
                    ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Exec, rep.req_id, ct::protocol::to_json(rep));
            } else if (mtype == ct::protocol::MsgType::PlaceOrder) {
                const auto po = ct::protocol::decode_place_order(nlohmann::json::parse(msg.payload_text()));
                captured_order = po;

                ct::protocol::CmdAckMsg ack;
                ack.req_id = msg.header.seq_or_req_id;
                ack.client_order_id = po.client_order_id;
                ack.recv_time_msc = base_msc + 1000000LL;
                exec_client.send_json(
                    ct::protocol::MsgType::CmdAck, ct::protocol::Channel::Exec, ack.req_id, ct::protocol::to_json(ack));

                ct::protocol::CmdReplyMsg rep;
                rep.req_id = msg.header.seq_or_req_id;
                rep.ok = true;
                rep.retcode = 10009;
                rep.order_ticket = 7001;
                rep.deal_ticket = 9001;
                rep.position_id = 8001;
                exec_client.send_json(
                    ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Exec, rep.req_id, ct::protocol::to_json(rep));

                ct::protocol::TradeEventMsg tev;
                tev.event = "DEAL_ADD";
                tev.deal_entry = "OUT";
                tev.deal_reason = "CLIENT";
                tev.order_ticket = 7001;
                tev.deal_ticket = 9002;
                tev.position_id = 8001;
                tev.time_msc = base_msc + 1000500LL;
                tev.symbol = "EURUSD";
                tev.magic = po.magic;
                tev.price = 1.10500;
                tev.vol = po.volume;
                tev.profit = 25.0;
                tev.retcode = 10009;
                tev.stream_seq = 1u;
                exec_client.send_json(
                    ct::protocol::MsgType::TradeEvent, ct::protocol::Channel::Exec, 1u, ct::protocol::to_json(tev));

                place_order_received.store(true, std::memory_order_release);
            }
        }
    });

    // Attendi sessione Ready e SpecCache popolata prima di inviare tick
    for (int w = 0; w < 100; ++w) {
        const auto s = server.registry()->find_account(acc_key);
        if (s.has_value() && s->health == ct::bridge::SessionHealth::Ready &&
            s->trade_allowed_flags.all_allowed() && spec_cache->get(acc_key, "EURUSD").has_value()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Con strategia disabilitata nessun ordine deve partire
    ct::protocol::TickMsg warmup_tk;
    warmup_tk.symbol = "EURUSD";
    warmup_tk.time_msc = base_msc - 60000LL;
    warmup_tk.bid = 1.10000;
    warmup_tk.ask = 1.10010;
    warmup_tk.last = 1.10000;
    warmup_tk.vol = 5;
    warmup_tk.stream_seq = 1u;
    data_client.send_json(ct::protocol::MsgType::Tick, ct::protocol::Channel::Data, 1u, ct::protocol::to_json(warmup_tk));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    REQUIRE_FALSE(place_order_received.load(std::memory_order_acquire));

    // Abilita strategia e invia barre M1 sintetiche che generano crossover BULL
    REQUIRE(strategy_host.set_strategy_enabled(1u, true));
    const auto live_ticks = build_cross_bars_ticks("EURUSD", base_msc, 1.10000, 0.00001);
    std::uint32_t tseq = 10u;
    for (const auto& tk : live_ticks) {
        auto send_tk = tk;
        send_tk.stream_seq = ++tseq;
        data_client.send_json(
            ct::protocol::MsgType::Tick, ct::protocol::Channel::Data, tseq, ct::protocol::to_json(send_tk));
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        if (place_order_received.load(std::memory_order_acquire)) {
            break;
        }
    }

    for (int w = 0; w < 100 && !place_order_received.load(std::memory_order_acquire); ++w) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    REQUIRE(place_order_received.load(std::memory_order_acquire));
    exec_thread.join();

    REQUIRE(captured_order.has_value());
    REQUIRE(captured_order->symbol == "EURUSD");
    REQUIRE(ct::core::is_managed_magic(captured_order->magic));
    REQUIRE(ct::core::extract_strategy_id(captured_order->magic) == 1u);
    REQUIRE(captured_order->sl > 0.0);
    REQUIRE(captured_order->volume > 0.0);

    bool metrics_updated = false;
    for (int w = 0; w < 50; ++w) {
        const auto st = strategy_host.find_strategy(1u);
        if (st.has_value() && st->metrics.trades_total >= 1u) {
            metrics_updated = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(metrics_updated);
    const auto final_info = strategy_host.find_strategy(1u);
    REQUIRE(final_info->metrics.wins == 1u);
    REQUIRE(final_info->metrics.net_pnl == Catch::Approx(25.0));

    data_client.close();
    exec_client.close();
    reconciler.stop_periodic();
    server.stop();
    persistence.stop();
    journal.close();
}

TEST_CASE("TC5: Caricamento CSV tick e barre M1 con ReplayAdapter", "[replay][csv]") {
    TempDirM5Guard tmp("csv_loader");

    const auto ticks_csv = tmp.path / "ticks.csv";
    {
        std::ofstream ofs(ticks_csv);
        ofs << "timestamp_msc,bid,ask,vol\n";
        ofs << "\n";
        ofs << "1764000000000,1.10000,1.10010,12\n";
        ofs << "1764000030000,1.10025,1.10035,18\n";
    }
    const auto loaded_ticks = ct::bridge::ReplayAdapter::load_ticks_csv(ticks_csv, "EURUSD");
    REQUIRE(loaded_ticks.size() == 2u);
    REQUIRE(loaded_ticks[0].time_msc == 1764000000000LL);
    REQUIRE(loaded_ticks[0].bid == Catch::Approx(1.10000));
    REQUIRE(loaded_ticks[0].ask == Catch::Approx(1.10010));
    REQUIRE(loaded_ticks[1].vol == 18);

    const auto bars_csv = tmp.path / "bars_m1.csv";
    {
        std::ofstream ofs(bars_csv);
        ofs << "time_msc,open,high,low,close,tick_volume\n";
        double prev = 1.10000;
        for (int b = 0; b < 16; ++b) {
            const double delta = (b < 8) ? -0.00008 : 0.00035;
            const double o = prev;
            const double c = prev + delta;
            const double h = std::max(o, c) + 0.00012;
            const double l = std::min(o, c) - 0.00012;
            prev = c;
            ofs << (1764000000000LL + static_cast<std::int64_t>(b) * 60000LL) << ","
                << o << "," << h << "," << l << "," << c << ",40\n";
        }
    }
    const auto bar_ticks = ct::bridge::ReplayAdapter::load_bars_m1_csv_as_ticks(bars_csv, "EURUSD", 0.00010);
    REQUIRE(bar_ticks.size() == 64u);

    const nlohmann::json fast_params{
        {"ema_fast", 3},
        {"ema_slow", 6},
        {"atr_period", 4},
        {"sl_atr_mult", 1.5},
        {"tp_atr_mult", 2.5},
        {"risk_pct", 0.50},
        {"max_open_positions", 1},
        {"max_lots", 0.05},
        {"min_atr_pts", 0.0}};
    const auto rep = execute_replay_eurusd(
        ct::bridge::ReplayFidelity::L2_BrokerConstraints, 42u, bar_ticks, fast_params);
    REQUIRE(rep.ticks_processed == 64u);
    REQUIRE(rep.bars_closed >= 15u);
    REQUIRE(rep.orders_filled >= 1u);
}
