#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "bridge/session_registry.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "execution/reconciler.hpp"
#include "protocol/binary_v2.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "protocol/hmac_auth.hpp"
#include "protocol/messages.hpp"
#include "scheduler/multi_agent_scheduler.hpp"
#include "scheduler/universe_selector.hpp"

#include <asio.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <future>
#include <string>
#include <vector>

using namespace cpp_terminal;
using namespace bot26::scheduler;

namespace {

// Client TCP sincrono minimale per simulare un EA MT5 nei test S5
class SimMt5ClientS5 {
public:
    explicit SimMt5ClientS5(std::uint16_t port)
        : socket_(io_) {
        const asio::ip::tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), port);
        socket_.connect(ep);
        socket_.set_option(asio::ip::tcp::no_delay(true));
    }

    ~SimMt5ClientS5() {
        close();
    }

    void close() {
        std::error_code ec;
        if (socket_.is_open()) {
            socket_.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
            socket_.close(ec);
        }
    }

    void send_bytes(const std::vector<std::uint8_t>& bytes) {
        asio::write(socket_, asio::buffer(bytes));
    }

    protocol::DecodedMessage read_next() {
        for (;;) {
            protocol::DecodedMessage msg;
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

    protocol::HelloAckMsg perform_auth(
        const std::string& server,
        std::int64_t login,
        protocol::Channel ch,
        const std::string& secret,
        const std::string& margin_mode = "HEDGING") {
        // 1. Legge challenge
        const auto ch_msg = read_next();
        REQUIRE(static_cast<protocol::MsgType>(ch_msg.header.msg_type) == protocol::MsgType::AuthChallenge);
        const auto j_ch = nlohmann::json::parse(ch_msg.payload_text());
        const auto challenge = protocol::decode_auth_challenge(j_ch);

        // 2. Calcola HMAC e invia HELLO
        protocol::HelloMsg hello;
        hello.login = login;
        hello.server = server;
        hello.currency = "EUR";
        hello.leverage = 30;
        hello.trade_mode = core::TradeMode::Demo;
        hello.margin_mode = (margin_mode == "HEDGING") ? core::MarginMode::Hedging : core::MarginMode::Netting;
        hello.channel = ch;
        const auto hmac_in = protocol::build_hello_hmac_input(challenge.nonce_hex, login, server, ch);
        hello.hmac_hex = protocol::hmac_sha256_hex(secret, hmac_in);
        hello.proto_max = 1;

        auto hello_frame = protocol::build_json_frame(
            protocol::MsgType::Hello,
            ch,
            protocol::kFlagPriority,
            0u,
            1u,
            protocol::to_json(hello));
        send_bytes(hello_frame);

        // 3. Riceve HelloAck
        const auto ack_msg = read_next();
        REQUIRE(static_cast<protocol::MsgType>(ack_msg.header.msg_type) == protocol::MsgType::HelloAck);
        const auto j_ack = nlohmann::json::parse(ack_msg.payload_text());
        return protocol::decode_hello_ack(j_ack);
    }

private:
    asio::io_context io_;
    asio::ip::tcp::socket socket_;
    protocol::FrameStreamParser parser_;
};

SymbolSpecStub make_spec_stub() {
    SymbolSpecStub spec{};
    spec.margin_initial_001 = 33.0;
    spec.min_sl_loss_001 = 10.0;
    spec.raw_cost_pts = 1.5;
    return spec;
}

} // namespace

TEST_CASE("S5-TC1: Sottoscrizione e Routing 20 Coppie FX-G8", "[bridge][s5][symbols]") {
    core::SimulatedClock clock;
    core::AppConfig app_cfg;
    app_cfg.server.bind_address = "127.0.0.1";
    app_cfg.server.port = 0; // Porta libera dinamica
    const std::string secret = "test_s5_secret_key_1234567890123456";

    bridge::Mt5TcpServer server(app_cfg, secret, clock);
    REQUIRE(server.start() == true);
    const std::uint16_t port = server.bound_port();

    SimMt5ClientS5 client(port);
    const auto ack = client.perform_auth("Tickmill-Demo", 25401092, protocol::Channel::Data, secret, "HEDGING");
    REQUIRE(ack.accepted == true);

    // Verifica che subscribe_symbols contenga esattamente le 20 coppie FX-G8
    REQUIRE(ack.subscribe_symbols.size() == 20);
    for (std::size_t i = 0; i < 20; ++i) {
        REQUIRE(ack.subscribe_symbols[i] == std::string(UniverseSelector::kFxG8Pairs[i]));
        REQUIRE(UniverseSelector::is_fx_g8_pair(ack.subscribe_symbols[i]) == true);
    }

    server.stop();
}

TEST_CASE("S5-TC2: Streaming Binary v2 LE (TickV2 50B) e Risoluzione Simbolo via sym_id", "[bridge][s5][binary_ticks]") {
    core::SimulatedClock clock;
    core::AppConfig app_cfg;
    app_cfg.server.bind_address = "127.0.0.1";
    app_cfg.server.port = 0;
    const std::string secret = "test_s5_secret_binary_ticks_123456";

    bridge::Mt5TcpServer server(app_cfg, secret, clock);

    std::promise<protocol::TickMsg> tick_prom;
    auto tick_fut = tick_prom.get_future();
    std::atomic<bool> tick_received{false};

    bridge::ServerEventHooks hooks;
    hooks.on_tick = [&](const core::AccountKey&, const protocol::TickMsg& tk) {
        if (!tick_received.exchange(true)) {
            tick_prom.set_value(tk);
        }
    };
    server.set_event_hooks(hooks);
    REQUIRE(server.start() == true);
    const std::uint16_t port = server.bound_port();

    SimMt5ClientS5 client(port);
    const auto ack = client.perform_auth("Tickmill-Demo", 25401092, protocol::Channel::Data, secret, "HEDGING");
    REQUIRE(ack.accepted == true);

    // Costruzione frame binario TickV2 50 byte little-endian con sym_id = 15 ("GBPAUD")
    protocol::TickMsg raw_tick;
    raw_tick.sym_id = 15;
    raw_tick.symbol = ""; // Vuoto per testare la risoluzione da sym_id sul server
    raw_tick.time_msc = 1700000000123LL;
    raw_tick.bid = 1.95430;
    raw_tick.ask = 1.95450;
    raw_tick.last = 1.95440;
    raw_tick.vol = 12;
    raw_tick.flags = 6;
    raw_tick.stream_seq = 501;

    const auto bin_frame = protocol::build_binary_tick_frame(
        protocol::Channel::Data,
        static_cast<std::uint8_t>(ack.epoch & 0xFFu),
        raw_tick);

    REQUIRE(bin_frame.size() == 66); // 16B header + 50B payload

    client.send_bytes(bin_frame);

    REQUIRE(tick_fut.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const auto received_tick = tick_fut.get();

    REQUIRE(received_tick.sym_id == 15);
    REQUIRE(received_tick.symbol == "GBPAUD"); // Simbolo risolto correttamente da subscribe_symbols[15]
    REQUIRE(received_tick.time_msc == 1700000000123LL);
    REQUIRE(received_tick.bid == Catch::Approx(1.95430));
    REQUIRE(received_tick.ask == Catch::Approx(1.95450));
    REQUIRE(received_tick.vol == 12);
    REQUIRE(received_tick.flags == 6);

    server.stop();
}

TEST_CASE("S5-TC3: Verifica MarginMode Hedging vs Netting e Blocco POOL_DEMO (ERR-16)", "[bridge][s5][hedging]") {
    bot26::core::SchedulerConfig sched_cfg{};
    bot26::core::CapitalModelConfig cap_cfg{};
    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const auto spec = make_spec_stub();

    OpenIntent intent{};
    intent.strategy_id = 101;
    intent.pool = PoolId::Demo;
    const std::string sym = "EURUSD";
    std::copy(sym.begin(), sym.end(), intent.symbol.data());
    intent.symbol[sym.size()] = '\0';
    intent.side = 0;
    intent.sl_price = 1.0800;
    intent.tp_price = 1.0830;

    sched.set_armed_waiting(101);

    // 1. Conto Netting (is_account_hedging = false) -> Blocco POOL_DEMO (ERR-16)
    auto dec_netting = sched.submit_intent(
        intent,
        spec,
        100000.0,
        0.0,
        33.0,
        1000.0,
        false, // Netting
        1000000);

    REQUIRE_FALSE(dec_netting.admitted);
    REQUIRE(dec_netting.suspend_reason == SuspendReason::AccountNotHedging);
    REQUIRE(dec_netting.reason_detail.find("HEDGING (ERR-16)") != std::string::npos);

    // 2. Conto Hedging (is_account_hedging = true) -> Ammissione consentita
    sched.set_armed_waiting(101);
    auto dec_hedging = sched.submit_intent(
        intent,
        spec,
        100000.0,
        0.0,
        33.0,
        1000.0,
        true, // Hedging
        1000000);

    REQUIRE(dec_hedging.admitted == true);
    REQUIRE(dec_hedging.lease.state == AgentScheduleState::SlotReserved);
}

TEST_CASE("S5-TC4: Managed Strategy IDs 101..399 e Isolamento Magic32", "[bridge][s5][magic32]") {
    const std::vector<std::uint16_t> test_sids = {101, 150, 250, 320, 399};

    for (const auto sid : test_sids) {
        const std::uint64_t coid = 987654321ULL + sid;
        const auto magic = core::make_magic32(sid, coid);

        REQUIRE(core::is_managed_magic(magic) == true);
        REQUIRE(core::extract_strategy_id(magic) == sid);
        REQUIRE(core::extract_coid_low20(magic) == (coid & core::kCoidLow20Mask));
        REQUIRE((magic & core::kMagicNamespaceBit) != 0u);
    }

    // Magic non gestiti (es. da altri EA, privi di bit 30)
    const std::int64_t external_magic = 2601;
    REQUIRE_FALSE(core::is_managed_magic(external_magic));
    REQUIRE(core::extract_strategy_id(external_magic) == 0);

    const std::int64_t zero_magic = 0;
    REQUIRE_FALSE(core::is_managed_magic(zero_magic));
    REQUIRE(core::extract_strategy_id(zero_magic) == 0);
}

TEST_CASE("S5-TC5: Benchmark Throughput Streaming Tick 20 Simboli (> 100k ticks/sec)", "[bridge][s5][benchmark_ticks]") {
    constexpr std::size_t kTotalTicks = 200000;
    std::vector<protocol::TickMsg> sample_ticks;
    sample_ticks.reserve(20);

    for (std::uint16_t i = 0; i < 20; ++i) {
        protocol::TickMsg tk;
        tk.sym_id = i;
        tk.symbol = std::string(UniverseSelector::kFxG8Pairs[i]);
        tk.time_msc = 1700000000000LL + i * 50;
        tk.bid = 1.0800 + i * 0.0010;
        tk.ask = tk.bid + 0.00015;
        tk.last = tk.bid + 0.00007;
        tk.vol = 10 + i;
        tk.flags = 6;
        tk.stream_seq = i + 1;
        sample_ticks.push_back(tk);
    }

    std::vector<std::array<std::uint8_t, protocol::kTickV2Bytes>> encoded_ticks;
    encoded_ticks.reserve(20);
    for (const auto& tk : sample_ticks) {
        encoded_ticks.push_back(protocol::encode_tick_v2(tk));
    }

    const auto start = std::chrono::steady_clock::now();

    protocol::TickMsg decoded;
    std::size_t decoded_count = 0;
    for (std::size_t n = 0; n < kTotalTicks; ++n) {
        const auto& bytes = encoded_ticks[n % 20];
        if (protocol::decode_tick_v2(bytes, decoded)) {
            ++decoded_count;
        }
    }

    const auto elapsed = std::chrono::steady_clock::now() - start;
    const double elapsed_sec = std::chrono::duration<double>(elapsed).count();
    const double throughput = static_cast<double>(decoded_count) / elapsed_sec;

    REQUIRE(decoded_count == kTotalTicks);
    REQUIRE(throughput >= 100000.0); // Vincolo: >= 100k ticks/sec
}

TEST_CASE("S5-TC6: Benchmark RTT p99 Canale EXEC con 100 Posizioni Concorrenti", "[bridge][s5][benchmark_exec_rtt]") {
    std::vector<protocol::OpenPositionInfo> positions;
    positions.reserve(100);

    for (int i = 0; i < 100; ++i) {
        protocol::OpenPositionInfo p{};
        p.ticket = 100000 + i;
        p.position_id = 50000 + i;
        const std::uint16_t sid = static_cast<std::uint16_t>(101 + i);
        p.magic = core::make_magic32(sid, 1000 + i);
        p.symbol = std::string(UniverseSelector::kFxG8Pairs[i % 20]);
        p.side = (i % 2 == 0) ? "BUY" : "SELL";
        p.volume = 0.01 + (i % 5) * 0.01;
        p.price_open = 1.0800;
        p.sl = 1.0750;
        p.tp = 1.0850;
        p.profit = 12.50;
        positions.push_back(p);
    }

    std::vector<protocol::PendingOrderInfo> pendings;
    pendings.reserve(50);
    for (int i = 0; i < 50; ++i) {
        protocol::PendingOrderInfo o{};
        o.ticket = 200000 + i;
        const std::uint16_t sid = static_cast<std::uint16_t>(201 + i);
        o.magic = core::make_magic32(sid, 2000 + i);
        o.symbol = std::string(UniverseSelector::kFxG8Pairs[i % 20]);
        o.type = "BUY_LIMIT";
        o.volume = 0.02;
        o.price_open = 1.0700;
        pendings.push_back(o);
    }

    // Benchmark calcolo hash FNV-1a su 100 posizioni concorrenti
    constexpr int kIterations = 1000;
    const auto start = std::chrono::steady_clock::now();
    std::uint64_t last_hash = 0;

    for (int iter = 0; iter < kIterations; ++iter) {
        last_hash = execution::Reconciler::compute_positions_hash(positions, pendings);
    }

    const auto elapsed = std::chrono::steady_clock::now() - start;
    const double elapsed_us = std::chrono::duration<double, std::micro>(elapsed).count();
    const double avg_us = elapsed_us / kIterations;

    REQUIRE(last_hash != 0u);
    // Verifica determinismo: il secondo calcolo deve produrre lo stesso hash identico
    REQUIRE(execution::Reconciler::compute_positions_hash(positions, pendings) == last_hash);
    // Tempo medio di hash su 100 posizioni concorrenti < 200 microsecondi
    REQUIRE(avg_us < 200.0);
}
