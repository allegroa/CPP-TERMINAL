#include "bridge/runtime_m2_wiring.hpp"
#include "bridge/session_registry.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/clock_sync.hpp"
#include "core/config.hpp"
#include "core/logger.hpp"
#include "core/snapshot_publisher.hpp"
#include "core/triple_buffer.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/symbol_spec_cache.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "protocol/hmac_auth.hpp"
#include "risk/position_sizer.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"

#include <asio.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirM4Guard {
    std::filesystem::path path;
    explicit TempDirM4Guard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m4_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirM4Guard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class SimM4Client {
public:
    explicit SimM4Client(std::uint16_t port)
        : socket_(io_) {
        const asio::ip::tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), port);
        socket_.connect(ep);
        socket_.set_option(asio::ip::tcp::no_delay(true));
    }

    ~SimM4Client() { close(); }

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

    void authenticate_data(std::int64_t login, const std::string& server, std::string_view secret) {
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
        hello.channel = ct::protocol::Channel::Data;
        hello.hmac_hex = ct::protocol::hmac_sha256_hex(
            secret,
            ct::protocol::build_hello_hmac_input(ch_obj.nonce_hex, login, server, hello.channel));
        send_json(ct::protocol::MsgType::Hello, ct::protocol::Channel::Data, 1u, ct::protocol::to_json(hello));

        const auto ack = read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(ack.header.msg_type) ==
                ct::protocol::MsgType::HelloAck);
    }

private:
    asio::io_context io_;
    asio::ip::tcp::socket socket_;
    ct::protocol::FrameStreamParser parser_;
};

}  // namespace

TEST_CASE("TripleBuffer garantisce consegna lock-free SPSC senza race ne' corruzioni", "[core][triplebuffer]") {
    struct Snap {
        std::uint64_t seq = 0u;
        std::uint64_t check = 0u;
        std::string label;
    };

    ct::core::TripleBuffer<Snap> tb;
    {
        auto& w = tb.write_buffer();
        w.seq = 1u;
        w.check = 7u;
        w.label = "1";
        tb.publish();
    }
    REQUIRE(tb.has_unread());
    const auto& s1 = tb.read_latest();
    REQUIRE(s1.seq == 1u);
    REQUIRE(s1.check == 7u);
    REQUIRE_FALSE(tb.has_unread());

    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};

    std::thread producer([&]() {
        for (std::uint64_t i = 2u; i <= 15000u; ++i) {
            auto& w = tb.write_buffer();
            w.seq = i;
            w.check = i * 7u;
            w.label = std::to_string(i);
            tb.publish();
        }
        done.store(true, std::memory_order_release);
    });

    std::uint64_t last_seq = 1u;
    while (!done.load(std::memory_order_acquire) || tb.has_unread()) {
        const auto& snap = tb.read_latest();
        if (snap.seq < last_seq || snap.check != snap.seq * 7u || snap.label != std::to_string(snap.seq)) {
            failed.store(true, std::memory_order_release);
            break;
        }
        last_seq = snap.seq;
    }

    producer.join();
    REQUIRE_FALSE(failed.load());
    REQUIRE(last_seq == 15000u);
}

TEST_CASE("SessionRegistry isola RTT su EXEC evitando inquinamento da backfill su DATA", "[bridge][rtt]") {
    ct::bridge::SessionRegistry reg;
    const ct::core::AccountKey key{"TickmillEU-Live", 55740898};

    ct::protocol::HelloMsg h_data;
    h_data.login = key.login;
    h_data.server = key.server;
    h_data.channel = ct::protocol::Channel::Data;
    reg.on_channel_authenticated(1u, h_data, "Live", false, 1000);

    ct::protocol::HelloMsg h_exec = h_data;
    h_exec.channel = ct::protocol::Channel::Exec;
    reg.on_channel_authenticated(2u, h_exec, "Live", false, 1000);

    // 5 PING/PONG veloci su EXEC (~400 us)
    for (int i = 1; i <= 5; ++i) {
        ct::protocol::PingPongMsg p;
        p.t_pc_send_us = static_cast<ct::core::TimestampUs>(i) * 1000000;
        p.t_pc_recv_us = p.t_pc_send_us + 400;
        p.t_srv_msc = 1763930000000LL;
        p.terminal_connected = true;
        reg.on_ping_pong(key, ct::protocol::Channel::Exec, p, p.t_pc_recv_us);
    }

    // PONG accodato sul canale DATA da backfill pesante (5991 ms) NON deve inquinare rtt_p99
    ct::protocol::PingPongMsg stale_data;
    stale_data.t_pc_send_us = 10000000;
    stale_data.t_pc_recv_us = 10000000 + 5991000;
    stale_data.t_srv_msc = 1763930000000LL;
    stale_data.terminal_connected = true;
    reg.on_ping_pong(key, ct::protocol::Channel::Data, stale_data, stale_data.t_pc_recv_us);

    const auto snap = reg.find_account(key);
    REQUIRE(snap.has_value());
    REQUIRE(snap->rtt_p99_us < 2000);
    REQUIRE(snap->rtt_p50_us == 400);
}

TEST_CASE("Backfill sequenziale M1 e richiesta on-demand H1 via request_history_bars_async", "[bridge][history]") {
    TempDirM4Guard tmp("seq_history");

    ct::core::AppConfig cfg;
    cfg.server.bind_address = "127.0.0.1";
    cfg.server.port = 0u;
    cfg.server.heartbeat_interval_ms = 5000;
    cfg.databases.journal_path = (tmp.path / "journal.db").string();
    cfg.databases.telemetry_path = (tmp.path / "telemetry.db").string();
    cfg.accounts.push_back(ct::core::AccountConfig{
        .server = "TickmillEU-Demo",
        .login = 888001,
        .label = "Seq Demo",
        .enabled = true,
        .trading_enabled = true,
        .managed_strategy_ids = {1},
        .symbol_whitelist = {"EURUSD", "GBPUSD"},
        .failsafe = {5000, "FREEZE"}});

    ct::storage::IntentJournal journal;
    journal.open(cfg.databases.journal_path);
    const auto epoch = journal.next_epoch();

    ct::storage::PersistenceWriter persistence;
    persistence.start(cfg.databases.telemetry_path);

    auto spec_cache = std::make_shared<ct::market::SymbolSpecCache>();
    auto market_data = std::make_shared<ct::market::MarketDataStore>();
    const std::string secret = "seq_secret_m4";
    ct::core::SystemClock clock;

    ct::bridge::Mt5TcpServer server(cfg, secret, clock, epoch);
    ct::bridge::install_m2_runtime_hooks(ct::bridge::RuntimeM2Context{
        cfg, clock, server, journal, persistence, spec_cache, market_data});
    REQUIRE(server.start());

    SimM4Client client(server.bound_port());
    client.authenticate_data(888001, "TickmillEU-Demo", secret);

    // 1. Deve arrivare prima GET_SYMBOL_SPECS (solo dopo partira' la catena sequenziale)
    const auto specs_cmd = client.read_next();
    REQUIRE(static_cast<ct::protocol::MsgType>(specs_cmd.header.msg_type) ==
            ct::protocol::MsgType::GetSymbolSpecs);
    ct::protocol::CmdReplyMsg specs_rep;
    specs_rep.req_id = specs_cmd.header.seq_or_req_id;
    specs_rep.ok = true;
    specs_rep.data_json = R"({"specs":[{"symbol":"EURUSD","digits":5,"point":0.00001},{"symbol":"GBPUSD","digits":5,"point":0.00001}]})";
    client.send_json(ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Data, specs_rep.req_id, ct::protocol::to_json(specs_rep));

    // 2. Deve arrivare EURUSD M1 prima che venga richiesto GBPUSD M1
    const auto h1 = client.read_next();
    REQUIRE(static_cast<ct::protocol::MsgType>(h1.header.msg_type) == ct::protocol::MsgType::GetHistoryBars);
    const auto p1 = nlohmann::json::parse(h1.payload_text());
    REQUIRE(p1.at("symbol").get<std::string>() == "EURUSD");
    REQUIRE(p1.at("timeframe").get<std::string>() == "M1");

    ct::protocol::CmdReplyMsg rep1;
    rep1.req_id = h1.header.seq_or_req_id;
    rep1.ok = true;
    rep1.data_json = R"({"symbol":"EURUSD","timeframe":"M1","bars":[{"open_time_msc":1763930040000,"open":1.1000,"high":1.1010,"low":1.0990,"close":1.1005,"tick_volume":10,"real_volume":100,"spread_pts":8,"is_closed":true}]})";
    client.send_json(ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Data, rep1.req_id, ct::protocol::to_json(rep1));

    const auto h2 = client.read_next();
    REQUIRE(static_cast<ct::protocol::MsgType>(h2.header.msg_type) == ct::protocol::MsgType::GetHistoryBars);
    const auto p2 = nlohmann::json::parse(h2.payload_text());
    REQUIRE(p2.at("symbol").get<std::string>() == "GBPUSD");

    ct::protocol::CmdReplyMsg rep2;
    rep2.req_id = h2.header.seq_or_req_id;
    rep2.ok = true;
    rep2.data_json = R"({"symbol":"GBPUSD","timeframe":"M1","bars":[{"open_time_msc":1763930040000,"open":1.2600,"high":1.2610,"low":1.2590,"close":1.2605,"tick_volume":12,"real_volume":120,"spread_pts":9,"is_closed":true}]})";
    client.send_json(ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Data, rep2.req_id, ct::protocol::to_json(rep2));

    // 3. Richiesta on-demand di timeframe H1 per EURUSD
    const ct::core::AccountKey key{"TickmillEU-Demo", 888001};
    std::atomic<bool> on_demand_done{false};
    ct::bridge::request_history_bars_async(
        server,
        market_data,
        key,
        "EURUSD",
        ct::market::Timeframe::H1,
        100,
        [&]() { on_demand_done.store(true, std::memory_order_release); });

    const auto h3 = client.read_next();
    REQUIRE(static_cast<ct::protocol::MsgType>(h3.header.msg_type) == ct::protocol::MsgType::GetHistoryBars);
    const auto p3 = nlohmann::json::parse(h3.payload_text());
    REQUIRE(p3.at("symbol").get<std::string>() == "EURUSD");
    REQUIRE(p3.at("timeframe").get<std::string>() == "H1");

    ct::protocol::CmdReplyMsg rep3;
    rep3.req_id = h3.header.seq_or_req_id;
    rep3.ok = true;
    rep3.data_json = R"({"symbol":"EURUSD","timeframe":"H1","bars":[{"open_time_msc":1763928000000,"open":1.0950,"high":1.1020,"low":1.0940,"close":1.1005,"tick_volume":500,"real_volume":5000,"spread_pts":8,"is_closed":true}]})";
    client.send_json(ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Data, rep3.req_id, ct::protocol::to_json(rep3));

    for (int i = 0; i < 150 && !on_demand_done.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(on_demand_done.load(std::memory_order_acquire));
    REQUIRE(market_data->bars(key, "EURUSD", ct::market::Timeframe::M1, true).size() == 1u);
    REQUIRE(market_data->bars(key, "GBPUSD", ct::market::Timeframe::M1, true).size() == 1u);
    REQUIRE(market_data->bars(key, "EURUSD", ct::market::Timeframe::H1, true).size() == 1u);

    client.close();
    server.stop();
    persistence.stop();
    journal.close();
}

TEST_CASE("ClockSync rtt_histogram e SessionRegistry daily_dd_pct", "[core][m4][metrics]") {
    ct::core::ClockSync sync(16u);
    sync.on_pong(1000, 1763930000000LL, 1200);    // 200 us -> bucket 0 (<500)
    sync.on_pong(2000, 1763930000000LL, 3500);    // 1500 us -> bucket 2 (1000-1999)
    sync.on_pong(3000, 1763930000000LL, 9000);    // 6000 us -> bucket 4 (5000-9999)
    sync.on_pong(4000, 1763930000000LL, 150000);  // 146000 us -> bucket 7 (>=100000)

    const auto hist = sync.rtt_histogram();
    REQUIRE(hist[0] == 1u);
    REQUIRE(hist[1] == 0u);
    REQUIRE(hist[2] == 1u);
    REQUIRE(hist[3] == 0u);
    REQUIRE(hist[4] == 1u);
    REQUIRE(hist[5] == 0u);
    REQUIRE(hist[6] == 0u);
    REQUIRE(hist[7] == 1u);

    ct::bridge::SessionRegistry reg;
    ct::protocol::HelloMsg hello;
    hello.login = 555001;
    hello.server = "TickmillEU-Demo";
    hello.currency = "EUR";
    hello.leverage = 30;
    hello.channel = ct::protocol::Channel::Exec;
    reg.on_channel_authenticated(1u, hello, "Demo M4", true, 100000LL);

    ct::protocol::PingPongMsg pong;
    pong.t_pc_send_us = 10000;
    pong.t_pc_recv_us = 12500;  // 2500 us -> bucket 3
    pong.t_srv_msc = 1768435200000LL;
    pong.terminal_connected = true;
    pong.trade_allowed = {true, true, true, true};
    reg.on_ping_pong(ct::core::AccountKey{"TickmillEU-Demo", 555001}, ct::protocol::Channel::Exec, pong, 200000LL);

    const auto key = ct::core::AccountKey{"TickmillEU-Demo", 555001};
    ct::protocol::AccountSnapshotMsg s1;
    s1.balance = 10000.0;
    s1.equity = 10000.0;
    s1.srv_time_msc = 1768435200000LL;
    reg.on_account_snapshot(key, s1, 210000LL);

    auto snap1 = reg.find_account(key);
    REQUIRE(snap1.has_value());
    REQUIRE(snap1->rtt_samples == 1u);
    REQUIRE(snap1->rtt_histogram[3] == 1u);
    REQUIRE(snap1->daily_equity_high == Catch::Approx(10000.0));
    REQUIRE(snap1->daily_dd_pct == Catch::Approx(0.0));

    ct::protocol::AccountSnapshotMsg s2 = s1;
    s2.equity = 9500.0;  // -5% nella stessa giornata server
    s2.srv_time_msc = 1768435200000LL + 3600000LL;
    reg.on_account_snapshot(key, s2, 220000LL);
    auto snap2 = reg.find_account(key);
    REQUIRE(snap2.has_value());
    REQUIRE(snap2->daily_dd_pct == Catch::Approx(5.0));

    // Cambio giorno server (+24h): high water si riancora al nuovo giorno
    ct::protocol::AccountSnapshotMsg s3;
    s3.balance = 9500.0;
    s3.equity = 9500.0;
    s3.srv_time_msc = 1768435200000LL + 86400000LL;
    reg.on_account_snapshot(key, s3, 230000LL);
    auto snap3 = reg.find_account(key);
    REQUIRE(snap3.has_value());
    REQUIRE(snap3->daily_equity_high == Catch::Approx(9500.0));
    REQUIRE(snap3->daily_dd_pct == Catch::Approx(0.0));
}

TEST_CASE("GuiLogRingBuffer snapshot_since su 20k+ righe con wraparound", "[core][m4][logring]") {
    ct::core::GuiLogRingBuffer ring(20000u);
    for (int i = 0; i < 500; ++i) {
        ring.push(ct::core::LogEntry{0u, 1000 + i, 2, "core", "msg_" + std::to_string(i)});
    }
    const auto d1 = ring.snapshot_since(0u);
    REQUIRE(d1.size() == 500u);
    REQUIRE(d1.front().seq == 1u);
    REQUIRE(d1.back().seq == 500u);

    for (int i = 500; i < 20600; ++i) {
        ring.push(ct::core::LogEntry{0u, 1000 + i, 2, "core", "msg_" + std::to_string(i)});
    }
    REQUIRE(ring.size() == 20000u);
    REQUIRE(ring.total_pushed() == 20600u);

    const auto d2 = ring.snapshot_since(d1.back().seq, 20000u);
    REQUIRE(d2.size() == 20000u);
    REQUIRE(d2.front().seq == 601u);
    REQUIRE(d2.back().seq == 20600u);
    for (std::size_t i = 1u; i < d2.size(); ++i) {
        REQUIRE(d2[i].seq == d2[i - 1u].seq + 1u);
    }

    REQUIRE(ring.snapshot_since(d2.back().seq).empty());
}

TEST_CASE("PositionSizer calcola lotti normalizzati da rischio percentuale e rifiuta SL invalido", "[risk][m4][sizing]") {
    ct::market::SymbolSpec spec;
    spec.symbol = "EURUSD";
    spec.digits = 5;
    spec.point = 0.00001;
    spec.tick_size = 0.00001;
    spec.tick_value = 1.0;
    spec.contract_size = 100000.0;
    spec.volume_min = 0.01;
    spec.volume_max = 50.0;
    spec.volume_step = 0.01;

    const auto est = ct::risk::calculate_position_size(spec, 10000.0, 30, 1.0, 1.10000, 1.09800);
    REQUIRE(est.valid);
    REQUIRE(est.sl_distance_pts == Catch::Approx(200.0));
    REQUIRE(est.normalized_volume == Catch::Approx(0.50));
    REQUIRE(est.estimated_risk_ccy == Catch::Approx(100.0));
    REQUIRE(est.estimated_risk_pct == Catch::Approx(1.0));
    REQUIRE(est.estimated_margin_ccy == Catch::Approx((0.50 * 100000.0 * 1.10000) / 30.0));

    REQUIRE(!ct::risk::calculate_position_size(spec, 10000.0, 30, 1.0, 1.10000, 1.10000).valid);
    REQUIRE(!ct::risk::calculate_position_size(spec, 0.0, 30, 1.0, 1.10000, 1.09800).valid);
    REQUIRE(!ct::risk::calculate_position_size(spec, 10000.0, 30, 0.0, 1.10000, 1.09800).valid);
}

TEST_CASE("OrderManager M4: global_paused, account_manual_trading e isolamento 0x40000000 su modify/close/cancel", "[execution][m4]") {
    TempDirM4Guard tmp("om_controls");
    ct::core::AppConfig cfg;
    cfg.server.bind_address = "127.0.0.1";
    cfg.server.port = 0u;
    cfg.databases.journal_path = (tmp.path / "journal.db").string();
    cfg.databases.telemetry_path = (tmp.path / "telemetry.db").string();
    cfg.accounts.push_back(ct::core::AccountConfig{
        .server = "TickmillEU-Demo",
        .login = 888002,
        .label = "Exec M4",
        .enabled = true,
        .trading_enabled = true,
        .managed_strategy_ids = {1u},
        .symbol_whitelist = {"EURUSD"},
        .failsafe = {5000, "FREEZE"}});

    ct::storage::IntentJournal journal;
    journal.open(cfg.databases.journal_path);
    const auto epoch = journal.next_epoch();
    ct::storage::PersistenceWriter persistence;
    persistence.start(cfg.databases.telemetry_path);

    auto spec_cache = std::make_shared<ct::market::SymbolSpecCache>();
    auto market_data = std::make_shared<ct::market::MarketDataStore>();
    const std::string secret = "m4_exec_secret";
    ct::core::SystemClock clock;
    ct::bridge::Mt5TcpServer server(cfg, secret, clock, epoch);
    ct::risk::RiskManager risk(cfg);
    ct::execution::OrderManager orders(clock, server, risk, journal, persistence, spec_cache, market_data);
    orders.load_state_from_journal();
    ct::execution::Reconciler reconciler(server, orders);
    ct::bridge::install_m2_runtime_hooks(ct::bridge::RuntimeM2Context{
        cfg, clock, server, journal, persistence, spec_cache, market_data, &orders, &reconciler});
    REQUIRE(server.start());

    const ct::core::AccountKey acc{"TickmillEU-Demo", 888002};
    asio::io_context io;
    asio::ip::tcp::socket exec_sock(io);
    exec_sock.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), server.bound_port()));
    exec_sock.set_option(asio::ip::tcp::no_delay(true));
    ct::protocol::FrameStreamParser exec_parser;

    auto read_exec = [&]() {
        for (;;) {
            ct::protocol::DecodedMessage msg;
            std::string err;
            if (exec_parser.next_message(msg, err)) {
                return msg;
            }
            REQUIRE(err.empty());
            std::array<std::uint8_t, 4096> buf{};
            const std::size_t n = exec_sock.read_some(asio::buffer(buf));
            exec_parser.feed(std::span<const std::uint8_t>(buf.data(), n));
        }
    };
    auto send_exec = [&](ct::protocol::MsgType t, std::uint32_t seq_or_req, const nlohmann::json& j) {
        auto fr = ct::protocol::build_json_frame(t, ct::protocol::Channel::Exec, ct::protocol::kFlagPriority, 1u, seq_or_req, j);
        asio::write(exec_sock, asio::buffer(fr));
    };

    const auto ch = read_exec();
    REQUIRE(static_cast<ct::protocol::MsgType>(ch.header.msg_type) == ct::protocol::MsgType::AuthChallenge);
    const auto chal = ct::protocol::decode_auth_challenge(nlohmann::json::parse(ch.payload_text()));
    ct::protocol::HelloMsg hello;
    hello.login = 888002;
    hello.server = "TickmillEU-Demo";
    hello.channel = ct::protocol::Channel::Exec;
    hello.hmac_hex = ct::protocol::hmac_sha256_hex(
        secret,
        ct::protocol::build_hello_hmac_input(chal.nonce_hex, hello.login, hello.server, hello.channel));
    send_exec(ct::protocol::MsgType::Hello, 1u, ct::protocol::to_json(hello));
    const auto hack = read_exec();
    REQUIRE(static_cast<ct::protocol::MsgType>(hack.header.msg_type) == ct::protocol::MsgType::HelloAck);

    send_exec(ct::protocol::MsgType::Pong, 2u, nlohmann::json{
        {"t_pc_send", 0}, {"t_srv", clock.wall_ms()}, {"t_pc_recv", 0},
        {"terminal_connected", true},
        {"trade_allowed", {{"terminal", true}, {"mql", true}, {"account", true}, {"expert", true}}},
        {"ping_last_us", 100}});

    // 1. Pausa globale e blocco manuale per account rifiutano submit_order con R01_SESSION_READY
    ct::risk::OrderIntent intent;
    intent.account = acc;
    intent.strategy_id = 1u;
    intent.symbol = "EURUSD";
    intent.side = "BUY";
    intent.type = "MARKET";
    intent.volume = 0.01;
    intent.sl = 1.09500;

    orders.set_global_paused(true);
    REQUIRE(orders.is_global_paused());
    const auto paused_res = orders.submit_order(intent);
    REQUIRE(!paused_res.accepted);
    REQUIRE(paused_res.risk_decision.rule_id == "R01_SESSION_READY");

    orders.set_global_paused(false);
    orders.set_account_manual_trading(acc, false);
    REQUIRE(!orders.is_account_manual_trading_allowed(acc));
    const auto dis_res = orders.submit_order(intent);
    REQUIRE(!dis_res.accepted);
    REQUIRE(dis_res.risk_decision.rule_id == "R01_SESSION_READY");
    orders.set_account_manual_trading(acc, true);

    // 2. Isolamento assoluto 0x40000000: rifiuto netto di modify/close/cancel su magic esterno 2603
    REQUIRE(!orders.modify_position(acc, 9911, "EURUSD", 2603, 1.09500, 1.11000));
    REQUIRE(!orders.close_position(acc, 9911, "EURUSD", 2603, 0.01));
    REQUIRE(!orders.cancel_order(acc, 9912, 2603));

    // 3. Su magic gestito 0x40000000 i comandi vengono inviati sul canale EXEC
    const auto managed_magic = static_cast<std::int64_t>(ct::core::make_magic32(1u, 50u));
    auto wait_for_cmd = [&](ct::protocol::MsgType expected) -> ct::protocol::DecodedMessage {
        for (;;) {
            const auto msg = read_exec();
            const auto mt = static_cast<ct::protocol::MsgType>(msg.header.msg_type);
            if (mt == expected) {
                return msg;
            }
            if (mt == ct::protocol::MsgType::GetOpenPositions) {
                send_exec(ct::protocol::MsgType::CmdReply, msg.header.seq_or_req_id, nlohmann::json{
                    {"req_id", msg.header.seq_or_req_id}, {"ok", true}, {"data", {{"positions", nlohmann::json::array()}}}});
            } else if (mt == ct::protocol::MsgType::GetPendingOrders) {
                send_exec(ct::protocol::MsgType::CmdReply, msg.header.seq_or_req_id, nlohmann::json{
                    {"req_id", msg.header.seq_or_req_id}, {"ok", true}, {"data", {{"orders", nlohmann::json::array()}}}});
            } else if (mt == ct::protocol::MsgType::Ping) {
                send_exec(ct::protocol::MsgType::Pong, msg.header.seq_or_req_id, nlohmann::json{
                    {"t_pc_send", 0}, {"t_srv", clock.wall_ms()}, {"t_pc_recv", 0},
                    {"terminal_connected", true},
                    {"trade_allowed", {{"terminal", true}, {"mql", true}, {"account", true}, {"expert", true}}}});
            }
        }
    };

    REQUIRE(orders.modify_position(acc, 5501, "EURUSD", managed_magic, 1.09600, 1.10900));
    const auto mod_msg = wait_for_cmd(ct::protocol::MsgType::ModifyPosition);
    const auto mod_j = nlohmann::json::parse(mod_msg.payload_text());
    REQUIRE(mod_j.at("position_id").get<std::int64_t>() == 5501);
    REQUIRE(mod_j.at("magic32").get<std::int64_t>() == managed_magic);
    send_exec(ct::protocol::MsgType::CmdReply, mod_msg.header.seq_or_req_id, nlohmann::json{
        {"req_id", mod_msg.header.seq_or_req_id}, {"ok", true}, {"retcode", 10009}});

    REQUIRE(orders.close_position(acc, 5501, "EURUSD", managed_magic, 0.01));
    const auto cls_msg = wait_for_cmd(ct::protocol::MsgType::ClosePosition);
    const auto cls_j = nlohmann::json::parse(cls_msg.payload_text());
    REQUIRE(cls_j.at("position_id").get<std::int64_t>() == 5501);
    send_exec(ct::protocol::MsgType::CmdReply, cls_msg.header.seq_or_req_id, nlohmann::json{
        {"req_id", cls_msg.header.seq_or_req_id}, {"ok", true}, {"retcode", 10009}});

    REQUIRE(orders.cancel_order(acc, 6601, managed_magic));
    const auto can_msg = wait_for_cmd(ct::protocol::MsgType::CancelOrder);
    const auto can_j = nlohmann::json::parse(can_msg.payload_text());
    REQUIRE(can_j.at("order_ticket").get<std::int64_t>() == 6601);
    send_exec(ct::protocol::MsgType::CmdReply, can_msg.header.seq_or_req_id, nlohmann::json{
        {"req_id", can_msg.header.seq_or_req_id}, {"ok", true}, {"retcode", 10009}});

    std::error_code ec;
    exec_sock.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    exec_sock.close(ec);
    reconciler.stop_periodic();
    server.stop();
    persistence.stop();
    journal.close();
}

TEST_CASE("SnapshotPublisher pubblica UiSnapshot lock-free su TripleBuffer a 30 Hz", "[core][m4][snapshot]") {
    TempDirM4Guard tmp("pub");
    ct::core::AppConfig cfg;
    cfg.server.bind_address = "127.0.0.1";
    cfg.server.port = 0u;
    cfg.databases.journal_path = (tmp.path / "journal.db").string();
    cfg.databases.telemetry_path = (tmp.path / "telemetry.db").string();

    ct::storage::IntentJournal journal;
    journal.open(cfg.databases.journal_path);
    const auto epoch = journal.next_epoch();
    ct::storage::PersistenceWriter persistence;
    persistence.start(cfg.databases.telemetry_path);

    auto spec_cache = std::make_shared<ct::market::SymbolSpecCache>();
    auto market_data = std::make_shared<ct::market::MarketDataStore>();
    const ct::core::AccountKey acc{"TickmillEU-Demo", 888003};
    ct::market::SymbolSpec sp;
    sp.symbol = "EURUSD";
    sp.digits = 5;
    sp.point = 0.00001;
    spec_cache->upsert(acc, sp);

    ct::protocol::TickMsg tk;
    tk.symbol = "EURUSD";
    tk.bid = 1.10000;
    tk.ask = 1.10010;
    tk.time_msc = 1768435200000LL;
    market_data->on_tick(acc, tk);

    ct::core::SystemClock clock;
    ct::bridge::Mt5TcpServer server(cfg, "m4_pub_secret", clock, epoch);
    ct::risk::RiskManager risk(cfg);
    ct::execution::OrderManager orders(clock, server, risk, journal, persistence, spec_cache, market_data);
    ct::execution::Reconciler reconciler(server, orders);
    ct::bridge::install_m2_runtime_hooks(ct::bridge::RuntimeM2Context{
        cfg, clock, server, journal, persistence, spec_cache, market_data, &orders, &reconciler});
    REQUIRE(server.start());

    SimM4Client client(server.bound_port());
    client.authenticate_data(888003, "TickmillEU-Demo", "m4_pub_secret");

    ct::core::SnapshotPublisher publisher(
        clock, server.registry(), spec_cache, market_data, persistence, orders, reconciler, epoch);
    publisher.publish_once();
    const auto& s0 = publisher.consume_latest();
    REQUIRE(s0.journal_epoch == epoch);
    REQUIRE(s0.specs_count == 1u);
    REQUIRE(s0.total_ticks >= 1u);
    REQUIRE(s0.accounts.size() == 1u);

    publisher.start(30);
    for (int i = 0; i < 60 && publisher.published_count() < 4u; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        (void)publisher.consume_latest();
    }
    REQUIRE(publisher.published_count() >= 4u);
    const auto& latest = publisher.consume_latest();
    REQUIRE(latest.target_hz == 30);
    REQUIRE(latest.seq >= 4u);

    publisher.stop();
    reconciler.stop_periodic();
    client.close();
    server.stop();
    persistence.stop();
    journal.close();
}
