#include "bridge/runtime_m2_wiring.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/logger.hpp"
#include "market/bar_builder.hpp"
#include "market/indicators.hpp"
#include "market/market_data_store.hpp"
#include "market/market_types.hpp"
#include "market/symbol_spec_cache.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "protocol/hmac_auth.hpp"
#include "protocol/messages.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"

#include <asio.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirM2Guard {
    std::filesystem::path path;
    explicit TempDirM2Guard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m2_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirM2Guard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class SimMt5M2Client {
public:
    explicit SimMt5M2Client(std::uint16_t port)
        : socket_(io_) {
        const asio::ip::tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), port);
        socket_.connect(ep);
        socket_.set_option(asio::ip::tcp::no_delay(true));
    }

    ~SimMt5M2Client() { close(); }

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

    void send_chunked_json(
        ct::protocol::MsgType type,
        ct::protocol::Channel ch,
        std::uint32_t seq_or_req,
        const nlohmann::json& j,
        std::uint32_t max_frame_bytes = 4096u) {
        const auto frames = ct::protocol::build_chunked_json_frames(
            type, ch, ct::protocol::kFlagPriority, 1u, seq_or_req, j, max_frame_bytes);
        REQUIRE(frames.size() > 1u);
        for (const auto& f : frames) {
            asio::write(socket_, asio::buffer(f));
        }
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

TEST_CASE("SymbolSpecCache normalizza lotti, spread e gestisce piu' account", "[market][specs]") {
    ct::market::SymbolSpecCache cache;
    const ct::core::AccountKey acc{"TickmillEU-Demo", 101};

    ct::market::SymbolSpec eurusd;
    eurusd.symbol = "EURUSD";
    eurusd.digits = 5;
    eurusd.point = 0.00001;
    eurusd.volume_min = 0.01;
    eurusd.volume_max = 50.0;
    eurusd.volume_step = 0.01;
    eurusd.trade_mode = 4;

    REQUIRE(eurusd.normalize_volume(0.129) == Catch::Approx(0.12));
    REQUIRE(eurusd.normalize_volume(0.001) == Catch::Approx(0.01));
    REQUIRE(eurusd.normalize_volume(999.0) == Catch::Approx(50.0));
    REQUIRE(eurusd.normalize_volume(-1.0) == Catch::Approx(0.0));
    REQUIRE(eurusd.spread_points(1.10000, 1.10012) == Catch::Approx(12.0));
    REQUIRE(eurusd.is_tradable());

    cache.upsert(acc, eurusd);
    const auto got = cache.get(acc, "EURUSD");
    REQUIRE(got.has_value());
    REQUIRE(got->digits == 5);
    REQUIRE(cache.size() == 1u);
}

TEST_CASE("BarBuilder esegue bucketing server, N-tick, range-bar e backfill stitching", "[market][bars]") {
    using ct::market::Bar;
    using ct::market::BarAggregation;
    using ct::market::BarBuilder;
    using ct::market::Timeframe;

    // 1. Bucketing su time_msc server (M1 = 60.000 ms) + deduplica tick identici
    BarBuilder m1_builder(Timeframe::M1, 0.00001);
    const ct::core::TimestampMs min0 = 1763930040000LL;  // multiplo esatto di 60.000 ms
    REQUIRE_FALSE(m1_builder.on_tick({0, "EURUSD", min0 + 1000, 1.10000, 1.10008, 0.0, 10, 0, 1}).has_value());
    // Tick duplicato ignorato
    REQUIRE_FALSE(m1_builder.on_tick({0, "EURUSD", min0 + 1000, 1.10000, 1.10008, 0.0, 10, 0, 2}).has_value());
    REQUIRE_FALSE(m1_builder.on_tick({0, "EURUSD", min0 + 25000, 1.10050, 1.10058, 0.0, 15, 0, 3}).has_value());
    // Cambio minuto chiude min0 e apre min1
    const auto closed_m0 = m1_builder.on_tick({0, "EURUSD", min0 + 60000, 1.10020, 1.10030, 0.0, 5, 0, 4});
    REQUIRE(closed_m0.has_value());
    REQUIRE(closed_m0->open_time_msc == min0);
    REQUIRE(closed_m0->open == Catch::Approx(1.10000));
    REQUIRE(closed_m0->high == Catch::Approx(1.10050));
    REQUIRE(closed_m0->tick_volume == 2);

    // 2. Backfill & Stitching senza buchi ne' duplicati
    BarBuilder stitch_builder(Timeframe::M1, 0.00001);
    stitch_builder.begin_backfill();
    // Tick vecchi prima della coda storica (vengono scartati nello stitch), tick sullo stesso bucket e tick su bucket successivo
    REQUIRE_FALSE(stitch_builder.on_tick({0, "EURUSD", min0 + 5000, 1.09900, 1.09908, 0.0, 1, 0, 10}).has_value());
    REQUIRE_FALSE(stitch_builder.on_tick({0, "EURUSD", min0 + 120000 + 3000, 1.10200, 1.10208, 0.0, 12, 0, 11}).has_value());
    REQUIRE_FALSE(stitch_builder.on_tick({0, "EURUSD", min0 + 180000 + 1000, 1.10180, 1.10190, 0.0, 8, 0, 12}).has_value());

    std::vector<Bar> hist = {
        Bar{min0, 1.1000, 1.1005, 1.0998, 1.1002, 40, 400, 8.0, true},
        Bar{min0 + 60000, 1.1002, 1.1010, 1.1001, 1.1009, 50, 500, 8.0, true},
        Bar{min0 + 120000, 1.1009, 1.1012, 1.1008, 1.1010, 5, 50, 8.0, false}  // ultima incompleta
    };
    const auto stitched_closed = stitch_builder.complete_backfill(hist);
    REQUIRE(stitched_closed.size() == 1u);
    REQUIRE(stitched_closed[0].open_time_msc == min0 + 120000);
    REQUIRE(stitched_closed[0].high == Catch::Approx(1.10200));  // esteso dal tick live durante backfill
    REQUIRE(stitched_closed[0].close == Catch::Approx(1.10200));
    REQUIRE(stitched_closed[0].tick_volume == 6);  // 5 storici + 1 tick live
    REQUIRE(stitch_builder.closed_count() == 3u);
    REQUIRE(stitch_builder.current_bar().has_value());
    REQUIRE(stitch_builder.current_bar()->open_time_msc == min0 + 180000);

    // 3. Aggregazione N-tick e Range-bar
    BarBuilder tick3(Timeframe::M1, 0.0001, 100u, BarAggregation::TickCount, 3);
    REQUIRE_FALSE(tick3.on_tick({0, "EURUSD", 1000, 1.10, 1.11, 0.0, 1, 0, 1}).has_value());
    REQUIRE_FALSE(tick3.on_tick({0, "EURUSD", 2000, 1.12, 1.13, 0.0, 1, 0, 2}).has_value());
    const auto closed_t3 = tick3.on_tick({0, "EURUSD", 3000, 1.11, 1.12, 0.0, 1, 0, 3});
    REQUIRE(closed_t3.has_value());
    REQUIRE(closed_t3->tick_volume == 3);

    BarBuilder range10(Timeframe::M1, 0.0001, 100u, BarAggregation::RangePts, 10);
    REQUIRE_FALSE(range10.on_tick({0, "EURUSD", 1000, 1.1000, 1.1001, 0.0, 1, 0, 1}).has_value());
    const auto closed_r10 = range10.on_tick({0, "EURUSD", 2000, 1.1011, 1.1012, 0.0, 1, 0, 2});
    REQUIRE(closed_r10.has_value());
}

TEST_CASE("Indicatori C++ SMA, EMA, Bollinger, RSI, ATR, ADX e VWAP producono valori esatti", "[market][indicators]") {
    ct::market::SmaIndicator sma(3);
    REQUIRE_FALSE(sma.update(10.0).has_value());
    REQUIRE_FALSE(sma.update(20.0).has_value());
    REQUIRE(*sma.update(30.0) == Catch::Approx(20.0));
    REQUIRE(*sma.update(40.0) == Catch::Approx(30.0));

    ct::market::EmaIndicator ema(3);  // alpha = 2/(3+1) = 0.5
    REQUIRE_FALSE(ema.update(10.0).has_value());
    REQUIRE_FALSE(ema.update(20.0).has_value());
    REQUIRE(*ema.update(30.0) == Catch::Approx(20.0));        // seed SMA
    REQUIRE(*ema.update(40.0) == Catch::Approx(30.0));        // 0.5*40 + 0.5*20

    ct::market::BollingerBandsIndicator bb(3, 2.0);
    REQUIRE_FALSE(bb.update(10.0).has_value());
    REQUIRE_FALSE(bb.update(20.0).has_value());
    const auto bv = bb.update(30.0);
    REQUIRE(bv.has_value());
    // media=20, varianza popolaz = ((100+0+100)/3) = 66.6666..., stddev = 8.1649658...
    REQUIRE(bv->middle == Catch::Approx(20.0));
    REQUIRE(bv->upper == Catch::Approx(20.0 + 2.0 * std::sqrt(200.0 / 3.0)));
    REQUIRE(bv->lower == Catch::Approx(20.0 - 2.0 * std::sqrt(200.0 / 3.0)));

    ct::market::RsiIndicator rsi(3);
    REQUIRE_FALSE(rsi.update(100.0).has_value());
    REQUIRE_FALSE(rsi.update(101.0).has_value());
    REQUIRE_FALSE(rsi.update(102.0).has_value());
    REQUIRE(*rsi.update(103.0) == Catch::Approx(100.0));  // tutti rialzi -> RSI 100

    ct::market::AtrIndicator atr(3);
    REQUIRE_FALSE(atr.update(102.0, 100.0, 101.0).has_value());  // TR=2
    REQUIRE_FALSE(atr.update(105.0, 101.0, 104.0).has_value());  // TR=4
    const auto a1 = atr.update(106.0, 103.0, 105.0);              // TR=3 => SMA=3
    REQUIRE(a1.has_value());
    REQUIRE(*a1 == Catch::Approx(3.0));

    ct::market::AdxIndicator adx(3);
    std::optional<ct::market::AdxValue> adx_val;
    for (int i = 0; i < 10; ++i) {
        const double base = 100.0 + static_cast<double>(i) * 2.0;
        adx_val = adx.update(base + 1.5, base - 0.5, base + 1.0);
    }
    REQUIRE(adx_val.has_value());
    REQUIRE(adx_val->plus_di > adx_val->minus_di);
    REQUIRE(adx_val->adx > 0.0);

    ct::market::VwapIndicator vwap;
    const auto v1 = vwap.update(12.0, 6.0, 9.0, 100.0);  // typical=9.0
    REQUIRE(v1.has_value());
    REQUIRE(*v1 == Catch::Approx(9.0));
    const auto v2 = vwap.update(15.0, 9.0, 12.0, 100.0);  // typical=12.0
    REQUIRE(*v2 == Catch::Approx(10.5));
}

TEST_CASE("IntentJournal (journal.db FULL) gestisce FK, salto COID +1000, KillSwitch latch e Online Backup", "[storage][journal]") {
    TempDirM2Guard tmp("journal");
    const auto db_path = tmp.path / "journal.db";
    const auto backup_path = tmp.path / "backup" / "journal_backup.db";

    ct::core::AccountId acc_id = 0;
    ct::core::ClientOrderId first_coid = 0u;
    std::uint64_t ep1 = 0u;

    {
        ct::storage::IntentJournal jnl;
        jnl.open(db_path);
        REQUIRE(jnl.journal_mode() == "wal");
        REQUIRE(jnl.foreign_keys_enabled());
        REQUIRE(jnl.schema_version() == 1);
        const auto sync_mode = jnl.synchronous_mode();
        REQUIRE((sync_mode == "2" || sync_mode == "full"));

        ep1 = jnl.next_epoch();
        REQUIRE(ep1 == 1u);
        REQUIRE_FALSE(jnl.is_kill_switch_latched());
        jnl.set_kill_switch_latched(true);
        REQUIRE(jnl.is_kill_switch_latched());

        acc_id = jnl.upsert_account(
            {"TickmillEU-Demo", 55740898},
            "EUR",
            ct::core::TradeMode::Demo,
            ct::core::MarginMode::Hedging);
        REQUIRE(acc_id > 0);

        first_coid = jnl.allocate_coid();
        REQUIRE(first_coid == 1u);

        ct::storage::OrderRecord ord;
        ord.client_order_id = first_coid;
        ord.account_id = acc_id;
        ord.strategy_id = 1u;
        ord.magic = ct::core::make_magic32(1u, first_coid);
        ord.symbol = "EURUSD";
        ord.side = "BUY";
        ord.type = "MARKET";
        ord.volume_req = 0.05;
        ord.price_req = 1.1000;
        ord.sl = 1.0950;
        ord.tp = 1.1100;
        ord.state = "CREATED";
        ord.epoch = ep1;
        ord.t_signal_us = 100000;
        jnl.insert_order_intent(ord);

        jnl.update_order_state(first_coid, "SENT", 0, 0, 0, 0.0, 0.0, 100500, 1763930000000LL, "Inviato");
        jnl.backup_to(backup_path);
        jnl.close();
    }

    // Riapertura: verifica persistenza stato latched, epoch 2, salto high-water +1000 e backup integro
    {
        ct::storage::IntentJournal jnl2;
        jnl2.open(db_path);
        REQUIRE(jnl2.next_epoch() == 2u);
        REQUIRE(jnl2.is_kill_switch_latched());
        const auto coid_after_restart = jnl2.allocate_coid();
        REQUIRE(coid_after_restart >= first_coid + 1000u);

        const auto loaded = jnl2.load_order(first_coid);
        REQUIRE(loaded.has_value());
        REQUIRE(loaded->state == "SENT");
        const auto events = jnl2.load_order_events(first_coid);
        REQUIRE(events.size() == 2u);
        REQUIRE(jnl2.load_open_orders().size() == 1u);
        jnl2.close();
    }

    {
        ct::storage::IntentJournal bk;
        bk.open(backup_path);
        REQUIRE(bk.load_order(first_coid).has_value());
        bk.close();
    }
}

TEST_CASE("PersistenceWriter (telemetry.db NORMAL) scrive in batch tutte le 7 tabelle senza perdita", "[storage][telemetry]") {
    TempDirM2Guard tmp("telemetry");
    const auto db_path = tmp.path / "telemetry.db";
    const auto bk_path = tmp.path / "telemetry_backup.db";

    ct::storage::PersistenceWriter writer;
    writer.start(db_path);
    REQUIRE(writer.is_running());
    REQUIRE(writer.journal_mode() == "wal");
    const auto sync_mode = writer.synchronous_mode();
    REQUIRE((sync_mode == "1" || sync_mode == "normal"));

    for (int i = 1; i <= 500; ++i) {
        REQUIRE(writer.enqueue_clock_sync({i * 1000LL, "TickmillEU-Demo:1", 250, 900, 7200000, 12000, true}));
    }
    REQUIRE(writer.enqueue_deal({9001, 1, 8001, 7001, "OUT", "TP", 0.1, 1.105, 45.5, -0.4, -0.1, 0.0, 1763930000000LL, 1074790401, "CT1"}));
    REQUIRE(writer.enqueue_position_snapshot({5000, "TickmillEU-Demo:1", 7001, "EURUSD", "BUY", 0.1, 1.10, 1.095, 1.105, 12.0, 0.0, 1200.0, 1212.0, 36.0, 1176.0, 3366.0}));
    REQUIRE(writer.enqueue_risk_event({6000, "TickmillEU-Demo:1", 1u, "EURUSD", "SPREAD_MAX", "Spread alto", "WARN"}));

    ct::market::SymbolSpec sp;
    sp.symbol = "EURUSD";
    REQUIRE(writer.enqueue_symbol_spec({"TickmillEU-Demo:1", sp}));
    REQUIRE(writer.enqueue_latency_metric({7000, "TickmillEU-Demo:1", "BRIDGE_RTT", 420, 300, 900}));
    REQUIRE(writer.enqueue_alert_outbox({1763930000000LL, "TEST_ALERT", "INFO", R"({"ok":true})", "PENDING", 0, ""}));

    writer.flush();
    REQUIRE(writer.dropped_count() == 0u);
    REQUIRE(writer.written_count() == 506u);
    REQUIRE(writer.count_rows("clock_sync") == 500);
    REQUIRE(writer.count_rows("deals") == 1);
    REQUIRE(writer.count_rows("positions_snapshot") == 1);
    REQUIRE(writer.count_rows("risk_events") == 1);
    REQUIRE(writer.count_rows("symbol_specs") == 1);
    REQUIRE(writer.count_rows("latency_metrics") == 1);
    REQUIRE(writer.count_rows("alerts_outbox") == 1);

    writer.backup_to(bk_path);
    writer.stop();
    REQUIRE(std::filesystem::exists(bk_path));
}

TEST_CASE("Integrazione M2 RuntimeHooks: specs, history chunked > 64KiB, MarketDataStore, Dual-DB e JSONL", "[m2][integration]") {
    TempDirM2Guard tmp("integration");

    ct::core::AppConfig cfg;
    cfg.server.bind_address = "127.0.0.1";
    cfg.server.port = 0u;
    cfg.server.heartbeat_interval_ms = 5000;
    cfg.logging.directory = (tmp.path / "logs").string();
    cfg.databases.journal_path = (tmp.path / "journal.db").string();
    cfg.databases.telemetry_path = (tmp.path / "telemetry.db").string();
    cfg.accounts.push_back(ct::core::AccountConfig{
        .server = "TickmillEU-Demo",
        .login = 777001,
        .label = "Demo M2",
        .enabled = true,
        .trading_enabled = true,
        .managed_strategy_ids = {1},
        .symbol_whitelist = {"EURUSD"},
        .failsafe = {5000, "FREEZE"}});

    ct::core::init_logging(cfg.logging, nullptr);
    ct::core::log_execution_jsonl(R"({"event":"M2_TEST","ok":true})");

    ct::storage::IntentJournal journal;
    journal.open(cfg.databases.journal_path);
    const auto epoch = journal.next_epoch();

    ct::storage::PersistenceWriter persistence;
    persistence.start(cfg.databases.telemetry_path);

    auto spec_cache = std::make_shared<ct::market::SymbolSpecCache>();
    auto market_data = std::make_shared<ct::market::MarketDataStore>();
    const std::string secret = "secret_m2_integration_key";
    ct::core::SystemClock clock;

    ct::bridge::Mt5TcpServer server(cfg, secret, clock, epoch);
    ct::bridge::install_m2_runtime_hooks(ct::bridge::RuntimeM2Context{
        cfg, clock, server, journal, persistence, spec_cache, market_data});
    REQUIRE(server.start());

    SimMt5M2Client client(server.bound_port());
    client.authenticate_data(777001, "TickmillEU-Demo", secret);

    // Server invia GET_SYMBOL_SPECS e GET_HISTORY_BARS all'autenticazione DATA
    for (int i = 0; i < 2; ++i) {
        const auto cmd = client.read_next();
        const auto type = static_cast<ct::protocol::MsgType>(cmd.header.msg_type);
        if (type == ct::protocol::MsgType::GetSymbolSpecs) {
            ct::protocol::CmdReplyMsg rep;
            rep.req_id = cmd.header.seq_or_req_id;
            rep.ok = true;
            rep.data_json = R"({"specs":[{"symbol":"EURUSD","digits":5,"point":0.00001,"volume_min":0.01,"volume_max":100.0,"volume_step":0.01,"trade_mode":4}]})";
            client.send_json(ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Data, rep.req_id, ct::protocol::to_json(rep));
        } else if (type == ct::protocol::MsgType::GetHistoryBars) {
            // Costruisce > 70 KiB di barre storiche per verificare il chunking end-to-end > 64 KiB
            nlohmann::json bars = nlohmann::json::array();
            for (int b = 0; b < 600; ++b) {
                bars.push_back({
                    {"open_time_msc", 1763900040000LL + static_cast<std::int64_t>(b) * 60000LL},
                    {"open", 1.10000},
                    {"high", 1.10050},
                    {"low", 1.09950},
                    {"close", 1.10020},
                    {"tick_volume", 25},
                    {"real_volume", 100},
                    {"spread_pts", 7.0},
                    {"is_closed", b < 599}
                });
            }
            const nlohmann::json rep_payload = {
                {"req_id", cmd.header.seq_or_req_id},
                {"ok", true},
                {"dedup_hit", false},
                {"retcode", 0},
                {"err_msg", ""},
                {"data", {{"symbol", "EURUSD"}, {"timeframe", "M1"}, {"bars", bars}}}
            };
            REQUIRE(rep_payload.dump().size() > 70000u);
            client.send_chunked_json(
                ct::protocol::MsgType::CmdReply,
                ct::protocol::Channel::Data,
                cmd.header.seq_or_req_id,
                rep_payload,
                16384u);
        } else {
            FAIL("Comando inatteso dal server");
        }
    }

    const ct::core::AccountKey key{"TickmillEU-Demo", 777001};
    bool ready = false;
    for (int attempt = 0; attempt < 200; ++attempt) {
        if (spec_cache->get(key, "EURUSD").has_value() &&
            market_data->bars(key, "EURUSD", ct::market::Timeframe::M1, true).size() == 600u) {
            ready = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(ready);

    // Invio tick live su bucket successivo per verificare avanzamento Post-Stitch
    ct::protocol::TickMsg live_tk;
    live_tk.symbol = "EURUSD";
    live_tk.time_msc = 1763900040000LL + 600LL * 60000LL;
    live_tk.bid = 1.10110;
    live_tk.ask = 1.10118;
    live_tk.vol = 5;
    client.send_json(ct::protocol::MsgType::Tick, ct::protocol::Channel::Data, 99u, ct::protocol::to_json(live_tk));

    bool stitched_tick = false;
    for (int attempt = 0; attempt < 150; ++attempt) {
        if (market_data->bars(key, "EURUSD", ct::market::Timeframe::M1, true).size() == 601u) {
            stitched_tick = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(stitched_tick);

    persistence.flush();
    REQUIRE(persistence.count_rows("symbol_specs") == 1);

    client.close();
    server.stop();
    persistence.stop();
    journal.close();
    ct::core::shutdown_logging();

    // Verifica presenza file JSONL generato
    bool found_jsonl = false;
    for (const auto& entry : std::filesystem::directory_iterator(cfg.logging.directory)) {
        if (entry.path().filename().string().find("execution") != std::string::npos) {
            found_jsonl = true;
            std::ifstream ifs(entry.path());
            std::stringstream ss;
            ss << ifs.rdbuf();
            REQUIRE(ss.str().find("M2_TEST") != std::string::npos);
        }
    }
    REQUIRE(found_jsonl);
}
