#include "bridge/session_registry.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/clock_sync.hpp"
#include "core/config.hpp"
#include "core/secret_store.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "protocol/hmac_auth.hpp"
#include "protocol/messages.hpp"

#include <asio.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m1_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Client TCP sincrono minimale per simulare un EA MT5 nei test M1
class SimMt5Client {
public:
    explicit SimMt5Client(std::uint16_t port)
        : socket_(io_) {
        const asio::ip::tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), port);
        socket_.connect(ep);
        socket_.set_option(asio::ip::tcp::no_delay(true));
    }

    ~SimMt5Client() {
        close();
    }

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

    bool expect_disconnect_or_reject() {
        std::array<std::uint8_t, 4096> buf{};
        std::error_code ec;
        for (;;) {
            const std::size_t n = socket_.read_some(asio::buffer(buf), ec);
            if (ec) {
                return true;
            }
            parser_.feed(std::span<const std::uint8_t>(buf.data(), n));
            ct::protocol::DecodedMessage msg;
            std::string err;
            while (parser_.next_message(msg, err)) {
                if (static_cast<ct::protocol::MsgType>(msg.header.msg_type) ==
                    ct::protocol::MsgType::HelloAck) {
                    const auto j = nlohmann::json::parse(msg.payload_text());
                    const auto ack = ct::protocol::decode_hello_ack(j);
                    if (!ack.accepted) {
                        return true;
                    }
                }
            }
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

    ct::protocol::HelloAckMsg authenticate(
        std::int64_t login,
        std::string server,
        ct::protocol::Channel ch,
        std::string_view secret) {
        const auto challenge_msg = read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(challenge_msg.header.msg_type) ==
                ct::protocol::MsgType::AuthChallenge);
        const auto ch_obj = ct::protocol::decode_auth_challenge(nlohmann::json::parse(challenge_msg.payload_text()));

        ct::protocol::HelloMsg hello;
        hello.login = login;
        hello.server = std::move(server);
        hello.currency = "EUR";
        hello.leverage = 30;
        hello.trade_mode = ct::core::TradeMode::Demo;
        hello.margin_mode = ct::core::MarginMode::Hedging;
        hello.channel = ch;
        hello.hmac_hex = ct::protocol::hmac_sha256_hex(
            secret,
            ct::protocol::build_hello_hmac_input(ch_obj.nonce_hex, hello.login, hello.server, ch));
        hello.ea_version = "1.00";

        send_json(ct::protocol::MsgType::Hello, ch, 1u, ct::protocol::to_json(hello));

        const auto ack_msg = read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(ack_msg.header.msg_type) ==
                ct::protocol::MsgType::HelloAck);
        return ct::protocol::decode_hello_ack(nlohmann::json::parse(ack_msg.payload_text()));
    }

private:
    asio::io_context io_;
    asio::ip::tcp::socket socket_;
    ct::protocol::FrameStreamParser parser_;
};

}  // namespace

TEST_CASE("HMAC-SHA256 rispetta i vettori ufficiali RFC 4231", "[protocol][hmac]") {
    // Test Case 1
    {
        const std::string key(20, '\x0b');
        REQUIRE(ct::protocol::hmac_sha256_hex(key, "Hi There") ==
                "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    }
    // Test Case 2
    {
        REQUIRE(ct::protocol::hmac_sha256_hex("Jefe", "what do ya want for nothing?") ==
                "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    }
    // Test Case 3
    {
        const std::string key(20, '\xaa');
        const std::string data(50, '\xdd');
        REQUIRE(ct::protocol::hmac_sha256_hex(key, data) ==
                "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe");
    }

    const auto nonce = ct::protocol::generate_nonce_hex(16u);
    REQUIRE(nonce.size() == 32u);

    const std::string secret = "chiave_segreta_test_m1";
    const auto msg = ct::protocol::build_hello_hmac_input(nonce, 55740898, "TickmillEU-Demo", ct::protocol::Channel::Data);
    const auto sig = ct::protocol::hmac_sha256_hex(secret, msg);
    REQUIRE(ct::protocol::verify_hello_hmac(secret, nonce, 55740898, "TickmillEU-Demo", ct::protocol::Channel::Data, sig));
    REQUIRE_FALSE(ct::protocol::verify_hello_hmac(secret, nonce, 55740898, "TickmillEU-Demo", ct::protocol::Channel::Exec, sig));
    REQUIRE_FALSE(ct::protocol::constant_time_equals("abcd", "abce"));
}

TEST_CASE("SecretStore DPAPI cifra su disco e decifra correttamente", "[core][dpapi]") {
    TempDirGuard tmp("dpapi");
    const auto sec_file = tmp.path / "test_bridge.dpapi";

    const std::string original = "segreto_super_riservato_2026";
    ct::core::SecretStore::save_secret(sec_file, original);
    REQUIRE(std::filesystem::exists(sec_file));

    // Verifica che su disco il plaintext non sia leggibile in chiaro
    std::ifstream ifs(sec_file, std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    REQUIRE(raw.find(original) == std::string::npos);

    const auto loaded = ct::core::SecretStore::load_secret(sec_file);
    REQUIRE(loaded.has_value());
    REQUIRE(*loaded == original);

    const auto generated_file = tmp.path / "auto_generated.dpapi";
    const auto s1 = ct::core::SecretStore::load_or_create_secret(generated_file);
    const auto s2 = ct::core::SecretStore::load_or_create_secret(generated_file);
    REQUIRE(s1.size() == 32u);
    REQUIRE(s1 == s2);
}

TEST_CASE("ClockSync calcola offset server e percentili RTT p50/p99", "[core][clocksync]") {
    ct::core::ClockSync cs(128u);
    const std::int64_t server_offset_ms = 7200000;  // +2 ore rispetto al clock locale
    for (int i = 1; i <= 100; ++i) {
        const ct::core::TimestampUs send_us = static_cast<ct::core::TimestampUs>(i) * 10000;
        const ct::core::TimestampUs rtt_us = (i == 100) ? 4000 : (200 + (i % 5) * 100);
        const ct::core::TimestampUs recv_us = send_us + rtt_us;
        const ct::core::TimestampMs srv_ms = ((send_us + recv_us) / 2000) + server_offset_ms;
        cs.on_pong(send_us, srv_ms, recv_us);
    }

    REQUIRE(cs.has_sync());
    REQUIRE(cs.sample_count() == 100u);
    REQUIRE(cs.offset_ms() == server_offset_ms);
    REQUIRE(cs.rtt_p50_us() >= 300);
    REQUIRE(cs.rtt_p50_us() <= 600);
    REQUIRE(cs.rtt_p99_us() >= 600);
    REQUIRE(cs.tick_age_ms(1000 + server_offset_ms - 15, 1000 * 1000) == 15);
}

TEST_CASE("FrameStreamParser gestisce resync su magic, limiti frame e chunking", "[protocol][chunk]") {
    ct::protocol::FrameStreamParser parser(64u * 1024u);

    // 1. Prefisso spazzatura + frame valido
    const auto frame = ct::protocol::build_json_frame(
        ct::protocol::MsgType::Ping,
        ct::protocol::Channel::Exec,
        ct::protocol::kFlagPriority,
        1u,
        77u,
        nlohmann::json{{"t_pc_send", 12345}});

    std::vector<std::uint8_t> noisy = {0xFFu, 0x00u, 0x11u, 0x43u, 0x99u};
    noisy.insert(noisy.end(), frame.begin(), frame.end());
    parser.feed(noisy);

    ct::protocol::DecodedMessage out;
    std::string err;
    REQUIRE(parser.next_message(out, err));
    REQUIRE(err.empty());
    REQUIRE(parser.resync_events() >= 1u);
    REQUIRE(out.header.seq_or_req_id == 77u);

    // 2. Riassemblaggio multi-chunk (3 parti)
    const auto c1 = ct::protocol::build_wire_frame(
        ct::protocol::MsgType::GetHistoryBars, ct::protocol::Channel::Data, ct::protocol::kFlagChunkCont, 1u, 99u, R"({"bars":[1,)");
    const auto c2 = ct::protocol::build_wire_frame(
        ct::protocol::MsgType::GetHistoryBars, ct::protocol::Channel::Data, ct::protocol::kFlagChunkCont, 1u, 99u, R"(2,)");
    const auto c3 = ct::protocol::build_wire_frame(
        ct::protocol::MsgType::GetHistoryBars, ct::protocol::Channel::Data, ct::protocol::kFlagChunkLast, 1u, 99u, R"(3]})");

    parser.feed(c1);
    REQUIRE_FALSE(parser.next_message(out, err));
    parser.feed(c2);
    REQUIRE_FALSE(parser.next_message(out, err));
    parser.feed(c3);
    REQUIRE(parser.next_message(out, err));
    REQUIRE(std::string(out.payload_text()) == R"({"bars":[1,2,3]})");

    // 3. Controllo DoS frame oltre limite
    const std::string oversized(65000u, 'a');
    ct::protocol::FrameStreamParser strict_parser(1024u);
    strict_parser.feed(ct::protocol::build_wire_frame(
        ct::protocol::MsgType::Tick, ct::protocol::Channel::Data, 0u, 1u, 1u, oversized));
    REQUIRE_FALSE(strict_parser.next_message(out, err));
    REQUIRE_FALSE(err.empty());
}

TEST_CASE("Mt5TcpServer gestisce 2 login x 2 canali, rifiuta HMAC errato, misura RTT p99 e 0 tick persi", "[bridge][integration]") {
    ct::core::AppConfig cfg;
    cfg.server.bind_address = "127.0.0.1";
    cfg.server.port = 0u;  // Porta effimera
    cfg.server.heartbeat_interval_ms = 5000;
    cfg.accounts.push_back(ct::core::AccountConfig{
        .server = "TickmillEU-Demo",
        .login = 100001,
        .label = "Demo A",
        .enabled = true,
        .trading_enabled = true,
        .managed_strategy_ids = {1},
        .symbol_whitelist = {"EURUSD"},
        .failsafe = {5000, "FREEZE"}});
    cfg.accounts.push_back(ct::core::AccountConfig{
        .server = "TickmillEU-Demo",
        .login = 100002,
        .label = "Demo B",
        .enabled = true,
        .trading_enabled = true,
        .managed_strategy_ids = {2},
        .symbol_whitelist = {"GBPUSD"},
        .failsafe = {5000, "FREEZE"}});

    const std::string secret = "00112233445566778899aabbccddeeff";
    ct::core::SystemClock clock;
    ct::bridge::Mt5TcpServer server(cfg, secret, clock, 7u);
    REQUIRE(server.start());
    const auto port = server.bound_port();
    REQUIRE(port > 0u);

    // 1. Client con HMAC errato deve essere rifiutato e disconnesso
    {
        SimMt5Client bad_client(port);
        const auto ch = bad_client.read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(ch.header.msg_type) == ct::protocol::MsgType::AuthChallenge);
        ct::protocol::HelloMsg bad_hello;
        bad_hello.login = 100001;
        bad_hello.server = "TickmillEU-Demo";
        bad_hello.channel = ct::protocol::Channel::Data;
        bad_hello.hmac_hex = std::string(64u, '0');
        bad_client.send_json(ct::protocol::MsgType::Hello, ct::protocol::Channel::Data, 1u, ct::protocol::to_json(bad_hello));
        REQUIRE(bad_client.expect_disconnect_or_reject());
    }

    // 2. Connessione simultanea di 2 login x 2 canali = 4 socket attivi
    SimMt5Client data_a(port);
    SimMt5Client exec_a(port);
    SimMt5Client data_b(port);
    SimMt5Client exec_b(port);

    const auto ack_da = data_a.authenticate(100001, "TickmillEU-Demo", ct::protocol::Channel::Data, secret);
    const auto ack_ea = exec_a.authenticate(100001, "TickmillEU-Demo", ct::protocol::Channel::Exec, secret);
    const auto ack_db = data_b.authenticate(100002, "TickmillEU-Demo", ct::protocol::Channel::Data, secret);
    const auto ack_eb = exec_b.authenticate(100002, "TickmillEU-Demo", ct::protocol::Channel::Exec, secret);

    REQUIRE(ack_da.accepted);
    REQUIRE(ack_ea.accepted);
    REQUIRE(ack_db.accepted);
    REQUIRE(ack_eb.accepted);
    REQUIRE(ack_da.epoch == 7u);

    // 3. Scambio 20 PING/PONG su EXEC per misurare RTT p99 reale su loopback
    for (std::uint32_t i = 1u; i <= 20u; ++i) {
        ct::protocol::PingPongMsg p;
        p.t_pc_send_us = clock.monotonic_us();
        p.t_srv_msc = clock.wall_ms();
        p.terminal_connected = true;
        p.trade_allowed = {true, true, true, true};
        exec_a.send_json(ct::protocol::MsgType::Ping, ct::protocol::Channel::Exec, i, ct::protocol::to_json(p));
        const auto pong_a = exec_a.read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(pong_a.header.msg_type) == ct::protocol::MsgType::Pong);

        p.t_pc_send_us = clock.monotonic_us();
        exec_b.send_json(ct::protocol::MsgType::Ping, ct::protocol::Channel::Exec, i, ct::protocol::to_json(p));
        const auto pong_b = exec_b.read_next();
        REQUIRE(static_cast<ct::protocol::MsgType>(pong_b.header.msg_type) == ct::protocol::MsgType::Pong);
    }

    // 4. Invio 100 tick per login + ACCOUNT_SNAPSHOT su DATA
    for (std::uint32_t i = 1u; i <= 100u; ++i) {
        ct::protocol::TickMsg tk;
        tk.sym_id = 0u;
        tk.symbol = "EURUSD";
        tk.time_msc = 1763930000000LL + static_cast<std::int64_t>(i) * 100;
        tk.bid = 1.10000 + static_cast<double>(i) * 0.00001;
        tk.ask = tk.bid + 0.00008;
        tk.vol = 10;
        tk.stream_seq = i;
        data_a.send_json(ct::protocol::MsgType::Tick, ct::protocol::Channel::Data, i, ct::protocol::to_json(tk));

        tk.symbol = "GBPUSD";
        tk.bid = 1.26000 + static_cast<double>(i) * 0.00001;
        tk.ask = tk.bid + 0.00010;
        data_b.send_json(ct::protocol::MsgType::Tick, ct::protocol::Channel::Data, i, ct::protocol::to_json(tk));
    }

    ct::protocol::AccountSnapshotMsg snap_a;
    snap_a.balance = 1200.0;
    snap_a.equity = 1234.56;
    snap_a.free_margin = 1150.0;
    snap_a.stream_seq = 101u;
    data_a.send_json(ct::protocol::MsgType::AccountSnapshot, ct::protocol::Channel::Data, 101u, ct::protocol::to_json(snap_a));

    ct::protocol::AccountSnapshotMsg snap_b;
    snap_b.balance = 2000.0;
    snap_b.equity = 2345.67;
    snap_b.free_margin = 1900.0;
    snap_b.stream_seq = 101u;
    data_b.send_json(ct::protocol::MsgType::AccountSnapshot, ct::protocol::Channel::Data, 101u, ct::protocol::to_json(snap_b));

    const ct::core::AccountKey key_a{"TickmillEU-Demo", 100001};
    const ct::core::AccountKey key_b{"TickmillEU-Demo", 100002};

    // Attende elaborazione asincrona completa di tutti i 100 tick e snapshot
    bool synced = false;
    for (int attempt = 0; attempt < 150; ++attempt) {
        const auto sa = server.registry()->find_account(key_a);
        const auto sb = server.registry()->find_account(key_b);
        if (sa && sb && sa->ticks_received == 100u && sb->ticks_received == 100u &&
            sa->equity > 1234.0 && sb->equity > 2345.0) {
            synced = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(synced);

    const auto sa = server.registry()->find_account(key_a);
    const auto sb = server.registry()->find_account(key_b);
    REQUIRE(sa.has_value());
    REQUIRE(sb.has_value());
    REQUIRE(sa->data_connected);
    REQUIRE(sa->exec_connected);
    REQUIRE(sa->health == ct::bridge::SessionHealth::Ready);
    REQUIRE(sa->rtt_p99_us < 50000);
    REQUIRE(sa->latest_ticks.contains("EURUSD"));
    REQUIRE(sb->data_connected);
    REQUIRE(sb->exec_connected);
    REQUIRE(sb->health == ct::bridge::SessionHealth::Ready);
    REQUIRE(sb->latest_ticks.contains("GBPUSD"));

    // 5. Invio comando bidirezionale GET_OPEN_POSITIONS -> CMD_REPLY correlato da req_id
    std::promise<ct::protocol::CmdReplyMsg> prom_a;
    auto fut_a = prom_a.get_future();
    const auto req_a = server.send_command(
        key_a,
        ct::protocol::Channel::Exec,
        ct::protocol::MsgType::GetOpenPositions,
        nlohmann::json::object(),
        [&prom_a](const ct::protocol::CmdReplyMsg& r) { prom_a.set_value(r); });

    const auto cmd_msg_a = exec_a.read_next();
    REQUIRE(static_cast<ct::protocol::MsgType>(cmd_msg_a.header.msg_type) ==
            ct::protocol::MsgType::GetOpenPositions);
    REQUIRE(cmd_msg_a.header.seq_or_req_id == req_a);

    ct::protocol::CmdReplyMsg rep_a;
    rep_a.req_id = req_a;
    rep_a.ok = true;
    rep_a.data_json = R"({"positions":[]})";
    exec_a.send_json(ct::protocol::MsgType::CmdReply, ct::protocol::Channel::Exec, req_a, ct::protocol::to_json(rep_a));

    REQUIRE(fut_a.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto got_rep = fut_a.get();
    REQUIRE(got_rep.ok);
    REQUIRE(got_rep.req_id == req_a);

    data_a.close();
    exec_a.close();
    data_b.close();
    exec_b.close();
    server.stop();
}
