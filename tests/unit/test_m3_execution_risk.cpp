#include "bridge/mt5_session.hpp"
#include "bridge/runtime_m2_wiring.hpp"
#include "bridge/session_registry.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "execution/order_manager.hpp"
#include "execution/order_types.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/market_types.hpp"
#include "market/symbol_spec_cache.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "protocol/hmac_auth.hpp"
#include "protocol/messages.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"

#include <asio.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace ct = cpp_terminal;

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m3_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

template <typename Pred>
bool wait_until(Pred&& pred, std::chrono::milliseconds timeout = std::chrono::milliseconds(4000)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

ct::core::TimestampMs epoch_ms_from_ymdhms(int hour, int min) {
    // 2026-01-15 (UTC): giorno arbitrario per verificare finestra HH:MM su server_time_msc
    constexpr ct::core::TimestampMs kDayBaseMs = 1768435200000LL;  // multiplo di 86400000
    return kDayBaseMs + (static_cast<ct::core::TimestampMs>(hour) * 60LL +
                         static_cast<ct::core::TimestampMs>(min)) *
                            60000LL;
}

ct::core::AppConfig make_base_m3_config(const std::filesystem::path& dir) {
    ct::core::AppConfig cfg;
    cfg.server.bind_address = "127.0.0.1";
    cfg.server.port = 0u;
    cfg.security.allow_live_trading = false;
    cfg.databases.journal_path = (dir / "journal.db").string();
    cfg.databases.telemetry_path = (dir / "telemetry.db").string();

    cfg.risk.max_risk_per_trade_pct = 1.0;
    cfg.risk.max_daily_dd_pct = 3.0;
    cfg.risk.max_margin_usage_pct = 25.0;
    cfg.risk.min_margin_level_pct = 300.0;
    cfg.risk.max_consecutive_sl = 3;
    cfg.risk.max_orders_per_minute = 3;
    cfg.risk.max_ccy_exposure_lots = 0.50;
    cfg.risk.max_tick_age_ms = 5000;
    cfg.risk.max_inflight_per_account = 4;
    cfg.risk.rollover_blackout_server.start = "23:55";
    cfg.risk.rollover_blackout_server.end = "00:10";

    ct::core::AccountConfig acc;
    acc.server = "TickmillEU-Demo";
    acc.login = 990001;
    acc.label = "Tickmill Demo Test";
    acc.enabled = true;
    acc.trading_enabled = true;
    acc.symbol_whitelist = {"EURUSD"};
    acc.managed_strategy_ids = {1u};
    cfg.accounts.push_back(std::move(acc));
    return cfg;
}

ct::market::SymbolSpec make_eurusd_spec() {
    ct::market::SymbolSpec s;
    s.symbol = "EURUSD";
    s.digits = 5;
    s.point = 0.00001;
    s.tick_size = 0.00001;
    s.tick_value = 1.0;
    s.contract_size = 100000.0;
    s.volume_min = 0.01;
    s.volume_max = 50.0;
    s.volume_step = 0.01;
    s.stops_level = 10;
    s.freeze_level = 5;
    s.filling_mode = 2;  // IOC
    s.trade_mode = 4;    // FULL
    s.currency_base = "EUR";
    s.currency_profit = "USD";
    s.currency_margin = "EUR";
    return s;
}

ct::risk::PreTradeContext make_valid_risk_ctx(const ct::core::AccountKey& key) {
    ct::risk::PreTradeContext ctx;
    ctx.session.key = key;
    ctx.session.label = "Tickmill Demo Test";
    ctx.session.trade_mode = ct::core::TradeMode::Demo;
    ctx.session.margin_mode = ct::core::MarginMode::Hedging;
    ctx.session.currency = "EUR";
    ctx.session.leverage = 30;
    ctx.session.trading_allowed = true;
    ctx.session.data_connected = true;
    ctx.session.exec_connected = true;
    ctx.session.terminal_connected = true;
    ctx.session.health = ct::bridge::SessionHealth::Ready;
    ctx.session.trade_allowed_flags.terminal = true;
    ctx.session.trade_allowed_flags.mql = true;
    ctx.session.trade_allowed_flags.account = true;
    ctx.session.trade_allowed_flags.expert = true;
    ctx.session.balance = 10000.0;
    ctx.session.equity = 10000.0;
    ctx.session.margin = 0.0;
    ctx.session.free_margin = 10000.0;
    ctx.session.margin_level = 0.0;

    ctx.spec = make_eurusd_spec();
    ct::protocol::TickMsg tick;
    tick.symbol = "EURUSD";
    tick.bid = 1.10000;
    tick.ask = 1.10010;  // spread = 10 pts
    tick.time_msc = epoch_ms_from_ymdhms(12, 0);
    ctx.latest_tick = tick;

    ctx.current_epoch = 1u;
    ctx.now_mono_us = 1'000'000'000LL;
    ctx.server_time_msc = tick.time_msc + 50;
    ctx.inflight_orders = 0;
    ctx.max_spread_pts = 40.0;
    ctx.market_open = true;
    ctx.manual_trading_allowed = true;
    ctx.require_broker_order_check = false;
    return ctx;
}

ct::risk::OrderIntent make_valid_buy_intent(const ct::core::AccountKey& key) {
    ct::risk::OrderIntent intent;
    intent.account = key;
    intent.strategy_id = 1u;
    intent.symbol = "EURUSD";
    intent.side = "BUY";
    intent.type = "MARKET";
    intent.volume = 0.05;
    intent.price = 1.10010;
    intent.sl = 1.09910;  // 100 pts (10 pips) -> 5 USD rischiati su 0.05 (< 1% su 10k)
    intent.tp = 1.10210;
    intent.deviation_pts = 20;
    intent.ttl_ms = 5000;
    return intent;
}

// Stato condiviso del finto EA MT5 dual-channel per i test di Fault Injection M3
struct MockBrokerState {
    enum class PlaceFaultMode {
        Normal,
        DropFirstAckAndReply,
        DropReplyAfterAck,
        ReturnRetcode10012AfterAck,
        OutOfOrderDealBeforeReply,
        DropReplyAndNotFoundStatus
    };

    struct DedupEntry {
        std::int32_t retcode = 0;
        std::int64_t order_ticket = 0;
        std::int64_t deal_ticket = 0;
        std::int64_t position_id = 0;
        std::int64_t request_id = 0;
        std::int64_t magic = 0;
    };

    std::mutex mutex;
    PlaceFaultMode place_mode = PlaceFaultMode::Normal;
    std::atomic<int> broker_exec_count{0};
    std::atomic<int> place_attempts{0};
    std::int64_t next_ticket = 2000;
    std::int64_t next_deal = 3000;
    std::int64_t next_pos = 4000;
    std::int64_t next_mt5_req = 9000;
    bool create_position_on_place = false;

    std::map<ct::core::ClientOrderId, DedupEntry> dedup_ring;
    std::vector<ct::protocol::OpenPositionInfo> positions;
    std::vector<ct::protocol::PendingOrderInfo> pendings;
    std::vector<std::int64_t> closed_position_ids;
    std::vector<std::int64_t> canceled_order_tickets;
    std::vector<ct::core::ClientOrderId> status_queried_coids;
};

// Client TCP singolo canale che autentica e processa i comandi server in thread dedicato
class MockEaChannel {
public:
    MockEaChannel(
        std::uint16_t port,
        ct::protocol::Channel ch,
        std::int64_t login,
        std::string server,
        std::string secret,
        std::shared_ptr<MockBrokerState> state,
        const ct::core::IClock& clock)
        : ch_(ch),
          login_(login),
          server_(std::move(server)),
          secret_(std::move(secret)),
          state_(std::move(state)),
          clock_(clock),
          socket_(io_) {
        const asio::ip::tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), port);
        socket_.connect(ep);
        socket_.set_option(asio::ip::tcp::no_delay(true));
        authenticate_sync();
        socket_.non_blocking(true);
        worker_ = std::thread([this]() { run_loop(); });
    }

    ~MockEaChannel() {
        stop();
    }

    MockEaChannel(const MockEaChannel&) = delete;
    MockEaChannel& operator=(const MockEaChannel&) = delete;

    void stop() {
        if (stopped_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(send_mutex_);
            std::error_code ec;
            if (socket_.is_open()) {
                socket_.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
                socket_.close(ec);
            }
        }
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    void send_frame(ct::protocol::MsgType type, std::uint32_t seq_or_req, const nlohmann::json& j) {
        auto frame = ct::protocol::build_json_frame(
            type, ch_, ct::protocol::kFlagPriority, 1u, seq_or_req, j);
        std::lock_guard<std::mutex> lock(send_mutex_);
        std::error_code ec;
        if (socket_.is_open()) {
            asio::write(socket_, asio::buffer(frame), ec);
        }
    }

    void send_startup_telemetry(const std::string& symbol, double bid, double ask) {
        const auto now_msc = clock_.wall_ms();
        send_frame(
            ct::protocol::MsgType::Pong,
            ++stream_seq_,
            nlohmann::json{
                {"t_pc_send", 0},
                {"t_srv", now_msc},
                {"t_pc_recv", 0},
                {"terminal_connected", true},
                {"trade_allowed",
                 {{"terminal", true}, {"mql", true}, {"account", true}, {"expert", true}}},
                {"ping_last_us", 100}});
        if (ch_ == ct::protocol::Channel::Data) {
            send_frame(
                ct::protocol::MsgType::AccountSnapshot,
                ++stream_seq_,
                nlohmann::json{
                    {"balance", 10000.0},
                    {"equity", 10000.0},
                    {"margin", 0.0},
                    {"free_margin", 10000.0},
                    {"margin_level", 0.0},
                    {"srv_time_msc", now_msc},
                    {"stream_seq", stream_seq_.load()}});
            send_frame(
                ct::protocol::MsgType::Tick,
                ++stream_seq_,
                nlohmann::json{
                    {"sym_id", 0},
                    {"symbol", symbol},
                    {"time_msc", now_msc},
                    {"bid", bid},
                    {"ask", ask},
                    {"last", bid},
                    {"vol", 1},
                    {"flags", 2},
                    {"stream_seq", stream_seq_.load()}});
        }
    }

private:
    ct::protocol::DecodedMessage read_sync_frame() {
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

    void authenticate_sync() {
        const auto ch_msg = read_sync_frame();
        REQUIRE(static_cast<ct::protocol::MsgType>(ch_msg.header.msg_type) ==
                ct::protocol::MsgType::AuthChallenge);
        const auto chal = ct::protocol::decode_auth_challenge(nlohmann::json::parse(ch_msg.payload_text()));

        ct::protocol::HelloMsg hello;
        hello.login = login_;
        hello.server = server_;
        hello.currency = "EUR";
        hello.leverage = 30;
        hello.trade_mode = ct::core::TradeMode::Demo;
        hello.margin_mode = ct::core::MarginMode::Hedging;
        hello.channel = ch_;
        hello.hmac_hex = ct::protocol::hmac_sha256_hex(
            secret_,
            ct::protocol::build_hello_hmac_input(chal.nonce_hex, hello.login, hello.server, ch_));
        hello.ea_version = "1.00";
        send_frame(ct::protocol::MsgType::Hello, ++stream_seq_, ct::protocol::to_json(hello));

        for (;;) {
            const auto frame = read_sync_frame();
            if (static_cast<ct::protocol::MsgType>(frame.header.msg_type) ==
                ct::protocol::MsgType::HelloAck) {
                const auto ack = ct::protocol::decode_hello_ack(nlohmann::json::parse(frame.payload_text()));
                REQUIRE(ack.accepted);
                break;
            }
            queued_msgs_.push_back(frame);
        }
    }

    void run_loop() {
        for (const auto& pre : queued_msgs_) {
            if (!stopped_.load(std::memory_order_acquire)) {
                handle_message(pre);
            }
        }
        queued_msgs_.clear();

        while (!stopped_.load(std::memory_order_acquire)) {
            std::array<std::uint8_t, 8192> buf{};
            std::error_code ec;
            std::size_t n = 0u;
            {
                std::lock_guard<std::mutex> lock(send_mutex_);
                if (!socket_.is_open()) {
                    break;
                }
                n = socket_.read_some(asio::buffer(buf), ec);
            }
            if (n > 0u) {
                parser_.feed(std::span<const std::uint8_t>(buf.data(), n));
                ct::protocol::DecodedMessage msg;
                std::string err;
                while (parser_.next_message(msg, err)) {
                    handle_message(msg);
                }
                continue;
            }
            if (ec && ec != asio::error::would_block && ec != asio::error::try_again) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void handle_message(const ct::protocol::DecodedMessage& msg) {
        const auto mtype = static_cast<ct::protocol::MsgType>(msg.header.msg_type);
        const std::uint32_t req_id = msg.header.seq_or_req_id;
        nlohmann::json j = nlohmann::json::object();
        const auto txt = msg.payload_text();
        if (!txt.empty()) {
            j = nlohmann::json::parse(txt, nullptr, false);
            if (j.is_discarded()) {
                j = nlohmann::json::object();
            }
        }

        switch (mtype) {
            case ct::protocol::MsgType::Ping: {
                send_frame(
                    ct::protocol::MsgType::Pong,
                    req_id,
                    nlohmann::json{
                        {"t_pc_send", j.value("t_pc_send", std::int64_t{0})},
                        {"t_srv", clock_.wall_ms()},
                        {"t_pc_recv", 0},
                        {"terminal_connected", true},
                        {"trade_allowed",
                         {{"terminal", true}, {"mql", true}, {"account", true}, {"expert", true}}},
                        {"ping_last_us", 100}});
                break;
            }
            case ct::protocol::MsgType::GetSymbolSpecs: {
                const auto spec = make_eurusd_spec();
                send_frame(
                    ct::protocol::MsgType::CmdReply,
                    req_id,
                    nlohmann::json{
                        {"req_id", req_id},
                        {"ok", true},
                        {"dedup_hit", false},
                        {"retcode", 0},
                        {"err_msg", ""},
                        {"data",
                         {{"specs",
                           nlohmann::json::array({{{"symbol", spec.symbol},
                                                   {"digits", spec.digits},
                                                   {"point", spec.point},
                                                   {"tick_size", spec.tick_size},
                                                   {"tick_value", spec.tick_value},
                                                   {"contract_size", spec.contract_size},
                                                   {"volume_min", spec.volume_min},
                                                   {"volume_max", spec.volume_max},
                                                   {"volume_step", spec.volume_step},
                                                   {"volume_limit", spec.volume_limit},
                                                   {"stops_level", spec.stops_level},
                                                   {"freeze_level", spec.freeze_level},
                                                   {"filling_mode", spec.filling_mode},
                                                   {"trade_mode", spec.trade_mode},
                                                   {"currency_base", spec.currency_base},
                                                   {"currency_profit", spec.currency_profit},
                                                   {"currency_margin", spec.currency_margin},
                                                   {"swap_long", 0.0},
                                                   {"swap_short", 0.0},
                                                   {"updated_at_msc", clock_.wall_ms()}}})}}}});
                break;
            }
            case ct::protocol::MsgType::GetHistoryBars: {
                send_frame(
                    ct::protocol::MsgType::CmdReply,
                    req_id,
                    nlohmann::json{
                        {"req_id", req_id},
                        {"ok", true},
                        {"dedup_hit", false},
                        {"retcode", 0},
                        {"err_msg", ""},
                        {"data",
                         {{"symbol", j.value("symbol", "EURUSD")},
                          {"timeframe", j.value("timeframe", "M1")},
                          {"bars", nlohmann::json::array()}}}});
                break;
            }
            case ct::protocol::MsgType::GetOpenPositions: {
                nlohmann::json arr = nlohmann::json::array();
                {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    for (const auto& p : state_->positions) {
                        arr.push_back(nlohmann::json{
                            {"ticket", p.ticket},
                            {"position_id", p.position_id},
                            {"magic", p.magic},
                            {"symbol", p.symbol},
                            {"side", p.side},
                            {"volume", p.volume},
                            {"price_open", p.price_open},
                            {"sl", p.sl},
                            {"tp", p.tp},
                            {"profit", p.profit},
                            {"swap", p.swap},
                            {"time_msc", p.time_msc},
                            {"comment", p.comment}});
                    }
                }
                send_frame(
                    ct::protocol::MsgType::CmdReply,
                    req_id,
                    nlohmann::json{
                        {"req_id", req_id},
                        {"ok", true},
                        {"dedup_hit", false},
                        {"retcode", 0},
                        {"err_msg", ""},
                        {"data", {{"positions", arr}}}});
                break;
            }
            case ct::protocol::MsgType::GetPendingOrders: {
                nlohmann::json arr = nlohmann::json::array();
                {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    for (const auto& o : state_->pendings) {
                        arr.push_back(nlohmann::json{
                            {"ticket", o.ticket},
                            {"magic", o.magic},
                            {"symbol", o.symbol},
                            {"type", o.type},
                            {"volume", o.volume},
                            {"price_open", o.price_open},
                            {"sl", o.sl},
                            {"tp", o.tp},
                            {"time_msc", o.time_msc},
                            {"comment", o.comment}});
                    }
                }
                send_frame(
                    ct::protocol::MsgType::CmdReply,
                    req_id,
                    nlohmann::json{
                        {"req_id", req_id},
                        {"ok", true},
                        {"dedup_hit", false},
                        {"retcode", 0},
                        {"err_msg", ""},
                        {"data", {{"orders", arr}}}});
                break;
            }
            case ct::protocol::MsgType::GetCmdStatus: {
                const auto coid = j.value("client_order_id", ct::core::ClientOrderId{0u});
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->status_queried_coids.push_back(coid);
                const auto it = state_->dedup_ring.find(coid);
                if (it == state_->dedup_ring.end()) {
                    send_frame(
                        ct::protocol::MsgType::CmdReply,
                        req_id,
                        nlohmann::json{
                            {"req_id", req_id},
                            {"ok", true},
                            {"dedup_hit", false},
                            {"retcode", 0},
                            {"order_ticket", 0},
                            {"deal_ticket", 0},
                            {"position_id", 0},
                            {"request_id", 0},
                            {"err_msg", "NOT_FOUND"}});
                } else {
                    const auto& e = it->second;
                    send_frame(
                        ct::protocol::MsgType::CmdReply,
                        req_id,
                        nlohmann::json{
                            {"req_id", req_id},
                            {"ok", true},
                            {"dedup_hit", true},
                            {"retcode", e.retcode},
                            {"order_ticket", e.order_ticket},
                            {"deal_ticket", e.deal_ticket},
                            {"position_id", e.position_id},
                            {"request_id", e.request_id},
                            {"err_msg", ""}});
                }
                break;
            }
            case ct::protocol::MsgType::ClosePosition: {
                const auto pid = j.value("position_id", std::int64_t{0});
                {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    state_->closed_position_ids.push_back(pid);
                    state_->positions.erase(
                        std::remove_if(
                            state_->positions.begin(),
                            state_->positions.end(),
                            [pid](const ct::protocol::OpenPositionInfo& p) {
                                return p.position_id == pid || p.ticket == pid;
                            }),
                        state_->positions.end());
                }
                send_frame(
                    ct::protocol::MsgType::CmdReply,
                    req_id,
                    nlohmann::json{
                        {"req_id", req_id},
                        {"ok", true},
                        {"dedup_hit", false},
                        {"retcode", 10009},
                        {"position_id", pid},
                        {"err_msg", ""}});
                break;
            }
            case ct::protocol::MsgType::CancelOrder: {
                const auto ticket = j.value("order_ticket", std::int64_t{0});
                {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    state_->canceled_order_tickets.push_back(ticket);
                    state_->pendings.erase(
                        std::remove_if(
                            state_->pendings.begin(),
                            state_->pendings.end(),
                            [ticket](const ct::protocol::PendingOrderInfo& o) { return o.ticket == ticket; }),
                        state_->pendings.end());
                }
                send_frame(
                    ct::protocol::MsgType::CmdReply,
                    req_id,
                    nlohmann::json{
                        {"req_id", req_id},
                        {"ok", true},
                        {"dedup_hit", false},
                        {"retcode", 10009},
                        {"order_ticket", ticket},
                        {"err_msg", ""}});
                break;
            }
            case ct::protocol::MsgType::PlaceOrder: {
                handle_place_order(req_id, j);
                break;
            }
            default:
                break;
        }
    }

    void handle_place_order(std::uint32_t req_id, const nlohmann::json& j) {
        const auto coid = j.value("client_order_id", ct::core::ClientOrderId{0u});
        const auto magic = j.value("magic32", std::int64_t{0});
        const std::string sym = j.value("symbol", "EURUSD");
        const std::string side = j.value("side", "BUY");
        const double vol = j.value("volume", 0.01);
        const double px = j.value("price", 1.10010);
        const double sl = j.value("sl", 1.09910);
        const double tp = j.value("tp", 1.10210);
        const int attempt = state_->place_attempts.fetch_add(1, std::memory_order_acq_rel) + 1;

        MockBrokerState::PlaceFaultMode mode = MockBrokerState::PlaceFaultMode::Normal;
        MockBrokerState::DedupEntry entry;
        bool was_dedup = false;

        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            mode = state_->place_mode;

            if (const auto it = state_->dedup_ring.find(coid); it != state_->dedup_ring.end()) {
                was_dedup = true;
                entry = it->second;
            } else {
                state_->broker_exec_count.fetch_add(1, std::memory_order_acq_rel);
                entry.retcode = 10009;
                entry.order_ticket = ++state_->next_ticket;
                entry.deal_ticket = ++state_->next_deal;
                entry.position_id = ++state_->next_pos;
                entry.request_id = ++state_->next_mt5_req;
                entry.magic = magic;

                if (state_->create_position_on_place) {
                    ct::protocol::OpenPositionInfo pos;
                    pos.ticket = entry.position_id;
                    pos.position_id = entry.position_id;
                    pos.magic = magic;
                    pos.symbol = sym;
                    pos.side = side;
                    pos.volume = vol;
                    pos.price_open = px;
                    pos.sl = sl;
                    pos.tp = tp;
                    pos.time_msc = clock_.wall_ms();
                    pos.comment = j.value("comment", "CT");
                    state_->positions.push_back(std::move(pos));
                }

                // In DropReplyAndNotFoundStatus simuliamo posizione aperta su MT5 ma dedup ring non popolato
                if (mode != MockBrokerState::PlaceFaultMode::DropReplyAndNotFoundStatus) {
                    state_->dedup_ring[coid] = entry;
                }
            }
        }

        if (was_dedup) {
            send_frame(
                ct::protocol::MsgType::CmdAck,
                req_id,
                nlohmann::json{
                    {"req_id", req_id},
                    {"client_order_id", coid},
                    {"recv_time_msc", clock_.wall_ms()}});
            send_frame(
                ct::protocol::MsgType::CmdReply,
                req_id,
                nlohmann::json{
                    {"req_id", req_id},
                    {"ok", true},
                    {"dedup_hit", true},
                    {"retcode", entry.retcode},
                    {"order_ticket", entry.order_ticket},
                    {"deal_ticket", entry.deal_ticket},
                    {"position_id", entry.position_id},
                    {"request_id", entry.request_id},
                    {"err_msg", ""}});
            return;
        }

        if (mode == MockBrokerState::PlaceFaultMode::DropFirstAckAndReply && attempt == 1) {
            // Simula perdita di rete pre-CMD_ACK dopo esecuzione effettiva sul broker
            return;
        }

        // Fase 1: invio CMD_ACK
        send_frame(
            ct::protocol::MsgType::CmdAck,
            req_id,
            nlohmann::json{
                {"req_id", req_id},
                {"client_order_id", coid},
                {"recv_time_msc", clock_.wall_ms()}});

        if (mode == MockBrokerState::PlaceFaultMode::DropReplyAfterAck ||
            mode == MockBrokerState::PlaceFaultMode::DropReplyAndNotFoundStatus) {
            // Simula perdita della sola CMD_REPLY dopo CMD_ACK
            return;
        }

        if (mode == MockBrokerState::PlaceFaultMode::ReturnRetcode10012AfterAck) {
            send_frame(
                ct::protocol::MsgType::CmdReply,
                req_id,
                nlohmann::json{
                    {"req_id", req_id},
                    {"ok", false},
                    {"dedup_hit", false},
                    {"retcode", 10012},
                    {"order_ticket", 0},
                    {"deal_ticket", 0},
                    {"position_id", 0},
                    {"request_id", entry.request_id},
                    {"err_msg", "TRADE_RETCODE_TIMEOUT simulato"}});
            return;
        }

        if (mode == MockBrokerState::PlaceFaultMode::OutOfOrderDealBeforeReply) {
            // Prima arriva TRADE_EVENT DEAL_ADD
            send_frame(
                ct::protocol::MsgType::TradeEvent,
                ++stream_seq_,
                nlohmann::json{
                    {"event", "DEAL_ADD"},
                    {"position_id", entry.position_id},
                    {"deal_entry", "IN"},
                    {"deal_reason", "DEAL_REASON_EXPERT"},
                    {"order_ticket", entry.order_ticket},
                    {"deal_ticket", entry.deal_ticket},
                    {"request_id", entry.request_id},
                    {"time_msc", clock_.wall_ms()},
                    {"symbol", sym},
                    {"magic", magic},
                    {"comment", j.value("comment", "CT")},
                    {"price", px},
                    {"vol", vol},
                    {"profit", 0.0},
                    {"commission", -0.35},
                    {"swap", 0.0},
                    {"fee", 0.0},
                    {"retcode", 10009},
                    {"stream_seq", stream_seq_.load()}});
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            // Poi arriva in ritardo CMD_REPLY iniziale (PLACED senza deal_ticket)
            send_frame(
                ct::protocol::MsgType::CmdReply,
                req_id,
                nlohmann::json{
                    {"req_id", req_id},
                    {"ok", true},
                    {"dedup_hit", false},
                    {"retcode", 10008},
                    {"order_ticket", entry.order_ticket},
                    {"deal_ticket", 0},
                    {"position_id", entry.position_id},
                    {"request_id", entry.request_id},
                    {"err_msg", ""}});
            return;
        }

        send_frame(
            ct::protocol::MsgType::CmdReply,
            req_id,
            nlohmann::json{
                {"req_id", req_id},
                {"ok", true},
                {"dedup_hit", false},
                {"retcode", entry.retcode},
                {"order_ticket", entry.order_ticket},
                {"deal_ticket", entry.deal_ticket},
                {"position_id", entry.position_id},
                {"request_id", entry.request_id},
                {"err_msg", ""}});
    }

    ct::protocol::Channel ch_;
    std::int64_t login_ = 0;
    std::string server_;
    std::string secret_;
    std::shared_ptr<MockBrokerState> state_;
    const ct::core::IClock& clock_;

    asio::io_context io_;
    asio::ip::tcp::socket socket_;
    ct::protocol::FrameStreamParser parser_;
    std::vector<ct::protocol::DecodedMessage> queued_msgs_;

    std::mutex send_mutex_;
    std::atomic<bool> stopped_{false};
    std::atomic<std::uint32_t> stream_seq_{10u};
    std::thread worker_;
};

// Ambiente completo M3 con Server, Journal(FULL), Persistence(NORMAL), Risk, OrderManager, Reconciler e Dual EA TCP
struct M3TestHarness {
    TempDirGuard tmp;
    ct::core::AppConfig cfg;
    ct::core::AccountKey account{"TickmillEU-Demo", 990001};
    std::string secret = "00112233445566778899aabbccddeeff";
    ct::core::SystemClock clock;
    ct::storage::IntentJournal journal;
    ct::storage::PersistenceWriter persistence;
    std::shared_ptr<ct::market::SymbolSpecCache> spec_cache;
    std::shared_ptr<ct::market::MarketDataStore> market_data;
    std::unique_ptr<ct::bridge::Mt5TcpServer> server;
    std::unique_ptr<ct::risk::RiskManager> risk;
    std::unique_ptr<ct::execution::OrderManager> orders;
    std::unique_ptr<ct::execution::Reconciler> reconciler;
    std::shared_ptr<MockBrokerState> broker;
    std::unique_ptr<MockEaChannel> data_ea;
    std::unique_ptr<MockEaChannel> exec_ea;

    explicit M3TestHarness(std::string_view suffix, MockBrokerState::PlaceFaultMode mode = MockBrokerState::PlaceFaultMode::Normal)
        : tmp(suffix),
          cfg(make_base_m3_config(tmp.path)),
          spec_cache(std::make_shared<ct::market::SymbolSpecCache>()),
          market_data(std::make_shared<ct::market::MarketDataStore>()),
          broker(std::make_shared<MockBrokerState>()) {
        broker->place_mode = mode;
        journal.open(tmp.path / "journal.db");
        const auto epoch = journal.next_epoch();
        persistence.start(tmp.path / "telemetry.db");

        server = std::make_unique<ct::bridge::Mt5TcpServer>(cfg, secret, clock, epoch);
        risk = std::make_unique<ct::risk::RiskManager>(cfg);
        orders = std::make_unique<ct::execution::OrderManager>(
            clock, *server, *risk, journal, persistence, spec_cache, market_data);
        orders->load_state_from_journal();
        orders->set_command_timeout_ms(120);
        reconciler = std::make_unique<ct::execution::Reconciler>(*server, *orders);

        ct::bridge::install_m2_runtime_hooks(ct::bridge::RuntimeM2Context{
            cfg, clock, *server, journal, persistence, spec_cache, market_data, orders.get(), reconciler.get()});
        REQUIRE(server->start());

        const auto port = server->bound_port();
        REQUIRE(port > 0u);

        data_ea = std::make_unique<MockEaChannel>(
            port, ct::protocol::Channel::Data, account.login, account.server, secret, broker, clock);
        exec_ea = std::make_unique<MockEaChannel>(
            port, ct::protocol::Channel::Exec, account.login, account.server, secret, broker, clock);

        data_ea->send_startup_telemetry("EURUSD", 1.10000, 1.10010);
        exec_ea->send_startup_telemetry("EURUSD", 1.10000, 1.10010);

        const bool ready = wait_until([this]() {
            const auto snap = server->registry()->find_account(account);
            return snap.has_value() &&
                   snap->health == ct::bridge::SessionHealth::Ready &&
                   snap->data_connected &&
                   snap->exec_connected &&
                   snap->terminal_connected &&
                   snap->trade_allowed_flags.all_allowed() &&
                   snap->trading_allowed &&
                   snap->equity > 0.0 &&
                   spec_cache->get(account, "EURUSD").has_value() &&
                   market_data->latest_tick(account, "EURUSD").has_value();
        });
        REQUIRE(ready);
    }

    ~M3TestHarness() {
        shutdown();
    }

    void shutdown() {
        if (reconciler) {
            reconciler->stop_periodic();
        }
        exec_ea.reset();
        data_ea.reset();
        if (server) {
            server->stop();
        }
        persistence.stop();
        journal.close();
    }
};

}  // namespace

TEST_CASE("M3 RiskManager: copertura completa R00..R18, Rollover wrap, Netting e PNL netto", "[m3][risk]") {
    TempDirGuard tmp("risk_rules");
    const ct::core::AccountKey key{"TickmillEU-Demo", 990001};
    auto cfg = make_base_m3_config(tmp.path);
    ct::risk::RiskManager risk(cfg);

    const auto intent_ok = make_valid_buy_intent(key);
    const auto ctx_ok = make_valid_risk_ctx(key);

    // Percorso nominale
    {
        const auto d = risk.evaluate(intent_ok, ctx_ok);
        REQUIRE(d.allowed);
        REQUIRE(d.rule_id == "OK");
        REQUIRE(d.normalized_volume == Catch::Approx(0.05));
        REQUIRE(d.spread_pts == Catch::Approx(10.0));
    }

    // R00 Kill Switch
    {
        risk.set_kill_switch_latched(true);
        const auto d = risk.evaluate(intent_ok, ctx_ok);
        REQUIRE(!d.allowed);
        REQUIRE(d.rule_id == "R00_KILL_SWITCH");
        risk.set_kill_switch_latched(false);
    }

    // R01 Session Ready & strategy whitelist
    {
        auto ctx = ctx_ok;
        ctx.session.trade_allowed_flags.expert = false;
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R01_SESSION_READY");

        auto ctx2 = ctx_ok;
        ctx2.manual_trading_allowed = false;
        REQUIRE(risk.evaluate(intent_ok, ctx2).rule_id == "R01_SESSION_READY");

        auto bad_sid = intent_ok;
        bad_sid.strategy_id = 77u;
        REQUIRE(risk.evaluate(bad_sid, ctx_ok).rule_id == "R01_SESSION_READY");
    }

    // R02 Live Lock
    {
        auto ctx = ctx_ok;
        ctx.session.trade_mode = ct::core::TradeMode::Live;
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R02_LIVE_LOCK");
    }

    // R03 Symbol Whitelist
    {
        auto i = intent_ok;
        i.symbol = "GBPUSD";
        REQUIRE(risk.evaluate(i, ctx_ok).rule_id == "R03_SYMBOL_WHITELIST");
    }

    // R15 Symbol Tradable (mercato chiuso, trade_mode disabled/closeonly/longonly/shortonly)
    {
        auto ctx = ctx_ok;
        ctx.market_open = false;
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R15_SYMBOL_TRADABLE");

        ctx = ctx_ok;
        ctx.spec->trade_mode = 3;  // close only
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R15_SYMBOL_TRADABLE");

        ctx = ctx_ok;
        ctx.spec->trade_mode = 2;  // short only contro BUY
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R15_SYMBOL_TRADABLE");
    }

    // R14 Tick Age / Tick mancante
    {
        auto ctx = ctx_ok;
        ctx.latest_tick.reset();
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R14_TICK_AGE");

        ctx = ctx_ok;
        ctx.server_time_msc = ctx.latest_tick->time_msc + 6000;
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R14_TICK_AGE");
    }

    // R04 Max Spread
    {
        auto ctx = ctx_ok;
        ctx.latest_tick->ask = 1.10060;  // 60 pts > 40 pts
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R04_MAX_SPREAD");
    }

    // R13 Mandatory SL
    {
        auto i = intent_ok;
        i.sl = 0.0;
        REQUIRE(risk.evaluate(i, ctx_ok).rule_id == "R13_MANDATORY_SL");
    }

    // R05 Stops & Freeze Level
    {
        auto i = intent_ok;
        i.sl = 1.10008;  // solo 2 pts di distanza (< stops_level=10)
        REQUIRE(risk.evaluate(i, ctx_ok).rule_id == "R05_STOPS_FREEZE_LEVEL");

        auto pend = intent_ok;
        pend.type = "LIMIT";
        pend.price = 1.10008;  // dentro freeze_level=5 pts rispetto ask=1.10010
        REQUIRE(risk.evaluate(pend, ctx_ok).rule_id == "R05_STOPS_FREEZE_LEVEL");
    }

    // R06 Max Margin Usage & R11 Min Margin Level
    {
        auto ctx = ctx_ok;
        ctx.session.margin = 2400.0;  // post_margin oltre 25% di 10000
        ctx.session.margin_level = 416.0;
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R06_MAX_MARGIN_USAGE");

        auto ctx_ml = ctx_ok;
        ctx_ml.session.margin = 100.0;
        ctx_ml.session.margin_level = 250.0;  // < min_margin_level_pct 300%
        REQUIRE(risk.evaluate(intent_ok, ctx_ml).rule_id == "R11_MIN_MARGIN_LEVEL");
    }

    // R07 Max Risk per Trade
    {
        auto i = intent_ok;
        i.sl = 1.05010;  // 500 pips su 0.05 -> ~250 EUR (> 1% di 10k)
        REQUIRE(risk.evaluate(i, ctx_ok).rule_id == "R07_MAX_RISK_PER_TRADE");
    }

    // R08 Daily Drawdown ancorato a server_time_msc
    {
        auto ctx_h = ctx_ok;
        ctx_h.session.balance = 10000.0;
        ctx_h.session.equity = 10000.0;
        REQUIRE(risk.evaluate(intent_ok, ctx_h).allowed);

        ctx_h.session.equity = 9650.0;  // -3.5% >= max_daily_dd_pct (3.0%)
        REQUIRE(risk.evaluate(intent_ok, ctx_h).rule_id == "R08_DAILY_DD");
    }

    // R09 Consecutive SL circuit breaker + reset su chiusura positiva
    {
        risk.record_trade_closed_pnl(key, 1u, -10.0);
        risk.record_trade_closed_pnl(key, 1u, -5.0);
        risk.record_trade_closed_pnl(key, 1u, -2.0);
        REQUIRE(risk.consecutive_losses(key, 1u) == 3);
        REQUIRE(risk.evaluate(intent_ok, ctx_ok).rule_id == "R09_CONSECUTIVE_SL");

        risk.record_trade_closed_pnl(key, 1u, +12.0);
        REQUIRE(risk.consecutive_losses(key, 1u) == 0);
        REQUIRE(risk.evaluate(intent_ok, ctx_ok).allowed);
    }

    // R10 Rate Limit ordini/minuto
    {
        ct::risk::RiskManager risk_rl(cfg);
        risk_rl.record_order_dispatched(key, 1u, ctx_ok.now_mono_us - 5'000'000LL);
        risk_rl.record_order_dispatched(key, 1u, ctx_ok.now_mono_us - 3'000'000LL);
        risk_rl.record_order_dispatched(key, 1u, ctx_ok.now_mono_us - 1'000'000LL);
        REQUIRE(risk_rl.evaluate(intent_ok, ctx_ok).rule_id == "R10_RATE_LIMIT");
    }

    // R12 Broker OrderCheck
    {
        auto ctx = ctx_ok;
        ctx.require_broker_order_check = true;
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R12_BROKER_ORDER_CHECK");

        ctx.require_broker_order_check = false;
        ctx.broker_check.has_order_check = true;
        ctx.broker_check.order_check_ok = false;
        ctx.broker_check.order_check_err = "No money";
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R12_BROKER_ORDER_CHECK");
    }

    // R16 Esposizione cumulativa valuta
    {
        auto ctx = ctx_ok;
        ct::protocol::OpenPositionInfo p;
        p.symbol = "EURJPY";  // condivide EUR
        p.volume = 0.48;
        ctx.open_positions.push_back(std::move(p));
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R16_CCY_EXPOSURE");
    }

    // R17 Rollover Blackout a cavallo mezzanotte, epoch=0, inflight max
    {
        ct::core::RolloverBlackoutConfig ro{"23:55", "00:10"};
        REQUIRE(ct::risk::RiskManager::is_in_rollover_blackout(epoch_ms_from_ymdhms(23, 56), ro));
        REQUIRE(ct::risk::RiskManager::is_in_rollover_blackout(epoch_ms_from_ymdhms(0, 5), ro));
        REQUIRE(!ct::risk::RiskManager::is_in_rollover_blackout(epoch_ms_from_ymdhms(12, 0), ro));

        auto ctx_ro = ctx_ok;
        ctx_ro.latest_tick->time_msc = epoch_ms_from_ymdhms(23, 58);
        ctx_ro.server_time_msc = ctx_ro.latest_tick->time_msc;
        REQUIRE(risk.evaluate(intent_ok, ctx_ro).rule_id == "R17_BLACKOUT_EPOCH_INFLIGHT");

        auto ctx_ep = ctx_ok;
        ctx_ep.current_epoch = 0u;
        REQUIRE(risk.evaluate(intent_ok, ctx_ep).rule_id == "R17_BLACKOUT_EPOCH_INFLIGHT");

        auto ctx_inf = ctx_ok;
        ctx_inf.inflight_orders = 4;
        REQUIRE(risk.evaluate(intent_ok, ctx_inf).rule_id == "R17_BLACKOUT_EPOCH_INFLIGHT");
    }

    // R18 Conflitto strategy_id su conto NETTING
    {
        auto ctx = ctx_ok;
        ctx.session.margin_mode = ct::core::MarginMode::Netting;
        ct::protocol::OpenPositionInfo p;
        p.symbol = "EURUSD";
        p.magic = static_cast<std::int64_t>(ct::core::make_magic32(2u, 100u));
        p.volume = 0.01;
        ctx.open_positions.push_back(std::move(p));
        REQUIRE(risk.evaluate(intent_ok, ctx).rule_id == "R18_NETTING_STRATEGY_CONFLICT");
    }

    // Contabilita' P&L netto per position_id, comment COID e classificazione retcode
    {
        std::vector<ct::storage::DealRecord> deals;
        ct::storage::DealRecord d1;
        d1.position_id = 7001;
        d1.profit = 0.0;
        d1.commission = -0.35;
        d1.swap = 0.0;
        d1.fee = -0.05;
        ct::storage::DealRecord d2;
        d2.position_id = 7001;
        d2.profit = 15.40;
        d2.commission = -0.35;
        d2.swap = -0.25;
        d2.fee = -0.05;
        ct::storage::DealRecord other;
        other.position_id = 9999;
        other.profit = 1000.0;
        deals.push_back(d1);
        deals.push_back(d2);
        deals.push_back(other);

        const auto net = ct::execution::compute_position_net_pnl(7001, deals);
        REQUIRE(net.deal_count == 2u);
        REQUIRE(net.gross_profit == Catch::Approx(15.40));
        REQUIRE(net.commission == Catch::Approx(-0.70));
        REQUIRE(net.swap == Catch::Approx(-0.25));
        REQUIRE(net.fee == Catch::Approx(-0.10));
        REQUIRE(net.net_pnl == Catch::Approx(14.35));

        REQUIRE(ct::execution::classify_mt5_retcode(10009) == ct::execution::RetcodeClass::Success);
        REQUIRE(ct::execution::classify_mt5_retcode(10012) == ct::execution::RetcodeClass::UncertainTimeout);
        REQUIRE(ct::execution::classify_mt5_retcode(10004) == ct::execution::RetcodeClass::TransientRetryable);
        REQUIRE(ct::execution::classify_mt5_retcode(10016) == ct::execution::RetcodeClass::FatalNoRetry);
        REQUIRE(ct::protocol::format_coid_comment(42u) == "CT16");
        REQUIRE(ct::protocol::format_coid_comment(0xFFFFFFFFULL).size() <= 31u);
    }
}

TEST_CASE("M3 FI-1: Drop CMD_ACK e prima CMD_REPLY -> retry sicuro con stesso COID e dedup hit", "[m3][fault]") {
    M3TestHarness h("fi1", MockBrokerState::PlaceFaultMode::DropFirstAckAndReply);
    const auto res = h.orders->submit_order(make_valid_buy_intent(h.account));
    REQUIRE(res.accepted);

    const bool ok = wait_until([&]() {
        const auto mo = h.orders->get_order(res.client_order_id);
        return mo.has_value() && mo->state == ct::execution::OrderState::Filled;
    });
    REQUIRE(ok);

    const auto mo = h.orders->get_order(res.client_order_id);
    REQUIRE(mo.has_value());
    REQUIRE(h.broker->broker_exec_count.load() == 1);
    REQUIRE(h.broker->place_attempts.load() == 2);
    REQUIRE(mo->transport_retries == 1);
}

TEST_CASE("M3 FI-2: Drop CMD_REPLY dopo CMD_ACK -> divieto retry cieco, UNKNOWN poi risolto da GET_CMD_STATUS", "[m3][fault]") {
    M3TestHarness h("fi2", MockBrokerState::PlaceFaultMode::DropReplyAfterAck);
    const auto res = h.orders->submit_order(make_valid_buy_intent(h.account));
    REQUIRE(res.accepted);

    const bool ok = wait_until([&]() {
        const auto mo = h.orders->get_order(res.client_order_id);
        return mo.has_value() && mo->state == ct::execution::OrderState::Filled;
    });
    REQUIRE(ok);

    const auto mo = h.orders->get_order(res.client_order_id);
    REQUIRE(mo.has_value());
    REQUIRE(mo->cmd_acked);
    REQUIRE(mo->transport_retries == 0);
    REQUIRE(h.broker->broker_exec_count.load() == 1);
    REQUIRE(h.broker->place_attempts.load() == 1);
    {
        std::lock_guard<std::mutex> lock(h.broker->mutex);
        REQUIRE(std::find(h.broker->status_queried_coids.begin(),
                          h.broker->status_queried_coids.end(),
                          res.client_order_id) != h.broker->status_queried_coids.end());
    }
}

TEST_CASE("M3 FI-3: Retcode 10012 (TIMEOUT) -> divieto retry cieco, UNKNOWN poi risolto da GET_CMD_STATUS", "[m3][fault]") {
    M3TestHarness h("fi3", MockBrokerState::PlaceFaultMode::ReturnRetcode10012AfterAck);
    const auto res = h.orders->submit_order(make_valid_buy_intent(h.account));
    REQUIRE(res.accepted);

    const bool ok = wait_until([&]() {
        const auto mo = h.orders->get_order(res.client_order_id);
        return mo.has_value() && mo->state == ct::execution::OrderState::Filled;
    });
    REQUIRE(ok);

    const auto mo = h.orders->get_order(res.client_order_id);
    REQUIRE(mo.has_value());
    REQUIRE(h.broker->broker_exec_count.load() == 1);
    REQUIRE(h.broker->place_attempts.load() == 1);
    REQUIRE(mo->position_id > 0);
}

TEST_CASE("M3 FI-4: Out-of-order TRADE_EVENT DEAL_ADD prima di CMD_REPLY -> stato Filled non regredisce", "[m3][fault]") {
    M3TestHarness h("fi4", MockBrokerState::PlaceFaultMode::OutOfOrderDealBeforeReply);
    const auto res = h.orders->submit_order(make_valid_buy_intent(h.account));
    REQUIRE(res.accepted);

    const bool ok = wait_until([&]() {
        const auto mo = h.orders->get_order(res.client_order_id);
        return mo.has_value() && mo->state == ct::execution::OrderState::Filled;
    });
    REQUIRE(ok);

    // Attesa oltre l'arrivo ritardato della CMD_REPLY con retcode 10008 (PLACED)
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    const auto mo = h.orders->get_order(res.client_order_id);
    REQUIRE(mo.has_value());
    REQUIRE(mo->state == ct::execution::OrderState::Filled);
    REQUIRE(mo->deal_ticket > 0);
}

TEST_CASE("M3 FI-5: Reconciler hash FNV-1a isola EA esterni, rileva drift gestito e risolve UNKNOWN via fuzzy match", "[m3][reconciler]") {
    // 1. Verifica determinismo hash FNV-1a ed esclusione magic esterni
    {
        ct::protocol::OpenPositionInfo managed_pos;
        managed_pos.position_id = 1001;
        managed_pos.ticket = 1001;
        managed_pos.magic = static_cast<std::int64_t>(ct::core::make_magic32(1u, 15u));
        managed_pos.symbol = "EURUSD";
        managed_pos.side = "BUY";
        managed_pos.volume = 0.05;
        managed_pos.sl = 1.0950;

        ct::protocol::OpenPositionInfo external_pos;
        external_pos.position_id = 9991;
        external_pos.ticket = 9991;
        external_pos.magic = 2603;
        external_pos.symbol = "GBPUSD";
        external_pos.side = "SELL";
        external_pos.volume = 1.25;

        const auto h_only = ct::execution::Reconciler::compute_positions_hash({managed_pos}, {});
        const auto h_with_ext =
            ct::execution::Reconciler::compute_positions_hash({managed_pos, external_pos}, {});
        REQUIRE(h_only == h_with_ext);

        auto modified = managed_pos;
        modified.volume = 0.10;
        REQUIRE(ct::execution::Reconciler::compute_positions_hash({modified}, {}) != h_only);
    }

    // 2. Verifica end-to-end drift & fuzzy match su UNKNOWN non presente nel ring dedup
    M3TestHarness h("fi5", MockBrokerState::PlaceFaultMode::DropReplyAndNotFoundStatus);
    h.broker->create_position_on_place = true;

    // Baseline sync
    auto run_reconcile_sync = [&]() {
        std::promise<ct::execution::ReconcileReport> prom;
        auto fut = prom.get_future();
        h.reconciler->reconcile_account(h.account, [&prom](const ct::execution::ReconcileReport& rep) {
            prom.set_value(rep);
        });
        REQUIRE(fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        return fut.get();
    };

    const auto rep0 = run_reconcile_sync();
    REQUIRE(rep0.ok);
    const auto base_drift = h.reconciler->drift_count();

    // Aggiunta posizione esterna -> zero drift
    {
        std::lock_guard<std::mutex> lock(h.broker->mutex);
        ct::protocol::OpenPositionInfo ext;
        ext.ticket = 9501;
        ext.position_id = 9501;
        ext.magic = 2603;
        ext.symbol = "EURUSD";
        ext.side = "SELL";
        ext.volume = 0.20;
        h.broker->positions.push_back(std::move(ext));
    }
    const auto rep_ext = run_reconcile_sync();
    REQUIRE(rep_ext.ok);
    REQUIRE(!rep_ext.hash_changed);
    REQUIRE(h.reconciler->drift_count() == base_drift);

    // Invio ordine che finisce in UNKNOWN con GET_CMD_STATUS=NOT_FOUND ma posizione reale sul broker
    const auto sub = h.orders->submit_order(make_valid_buy_intent(h.account));
    REQUIRE(sub.accepted);
    const bool is_unknown = wait_until([&]() {
        const auto mo = h.orders->get_order(sub.client_order_id);
        return mo.has_value() && mo->state == ct::execution::OrderState::Unknown;
    });
    REQUIRE(is_unknown);

    const auto rep_rec = run_reconcile_sync();
    REQUIRE(rep_rec.ok);
    REQUIRE(rep_rec.hash_changed);
    REQUIRE(h.reconciler->drift_count() == base_drift + 1u);
    REQUIRE(rep_rec.unknown_resolved == 1u);

    const auto resolved = h.orders->get_order(sub.client_order_id);
    REQUIRE(resolved.has_value());
    REQUIRE(resolved->state == ct::execution::OrderState::Filled);
    REQUIRE(resolved->position_id > 0);
}

TEST_CASE("M3 FI-6: KillSwitch HARD latched su journal.db, chiusura selettiva 0x40000000 e reset", "[m3][killswitch]") {
    TempDirGuard tmp("fi6");
    const std::filesystem::path j_path = tmp.path / "journal.db";
    const std::filesystem::path t_path = tmp.path / "telemetry.db";
    const ct::core::AccountKey acc_key{"TickmillEU-Demo", 990001};

    {
        M3TestHarness h("fi6_run1");
        {
            std::lock_guard<std::mutex> lock(h.broker->mutex);

            ct::protocol::OpenPositionInfo m_pos;
            m_pos.ticket = 5101;
            m_pos.position_id = 5101;
            m_pos.magic = static_cast<std::int64_t>(ct::core::make_magic32(1u, 77u));
            m_pos.symbol = "EURUSD";
            m_pos.side = "BUY";
            m_pos.volume = 0.01;
            h.broker->positions.push_back(m_pos);

            ct::protocol::OpenPositionInfo e_pos;
            e_pos.ticket = 9101;
            e_pos.position_id = 9101;
            e_pos.magic = 2603;
            e_pos.symbol = "EURUSD";
            e_pos.side = "SELL";
            e_pos.volume = 0.25;
            h.broker->positions.push_back(e_pos);

            ct::protocol::PendingOrderInfo m_ord;
            m_ord.ticket = 6101;
            m_ord.magic = static_cast<std::int64_t>(ct::core::make_magic32(1u, 78u));
            m_ord.symbol = "EURUSD";
            m_ord.type = "ORDER_TYPE_BUY_LIMIT";
            m_ord.volume = 0.01;
            m_ord.price_open = 1.09500;
            h.broker->pendings.push_back(m_ord);

            ct::protocol::PendingOrderInfo e_ord;
            e_ord.ticket = 9102;
            e_ord.magic = 2603;
            e_ord.symbol = "EURUSD";
            e_ord.type = "ORDER_TYPE_SELL_LIMIT";
            e_ord.volume = 0.10;
            e_ord.price_open = 1.11000;
            h.broker->pendings.push_back(e_ord);
        }

        h.orders->trigger_kill_switch_hard("Test isolation e latch M3");
        REQUIRE(h.orders->is_kill_switch_latched());
        REQUIRE(h.risk->is_kill_switch_latched());
        REQUIRE(h.journal.is_kill_switch_latched());

        const auto blocked = h.orders->submit_order(make_valid_buy_intent(h.account));
        REQUIRE(!blocked.accepted);
        REQUIRE(blocked.risk_decision.rule_id == "R00_KILL_SWITCH");

        const bool selective_ok = wait_until([&]() {
            std::lock_guard<std::mutex> lock(h.broker->mutex);
            return h.broker->closed_position_ids.size() == 1u &&
                   h.broker->canceled_order_tickets.size() == 1u;
        });
        REQUIRE(selective_ok);

        std::lock_guard<std::mutex> lock(h.broker->mutex);
        REQUIRE(h.broker->closed_position_ids == std::vector<std::int64_t>{5101});
        REQUIRE(h.broker->canceled_order_tickets == std::vector<std::int64_t>{6101});
        // Posizione/pendente esterni con magic 2603 devono restare intatti sul broker
        REQUIRE(h.broker->positions.size() == 1u);
        REQUIRE(h.broker->positions.front().position_id == 9101);
        REQUIRE(h.broker->pendings.size() == 1u);
        REQUIRE(h.broker->pendings.front().ticket == 9102);
    }

    // Verifica persistenza latched attraverso riavvio su journal.db separato
    auto cfg = make_base_m3_config(tmp.path);
    ct::core::SystemClock clk;
    ct::storage::IntentJournal j1;
    ct::storage::PersistenceWriter p1;
    j1.open(j_path);
    p1.start(t_path);
    auto sp1 = std::make_shared<ct::market::SymbolSpecCache>();
    auto md1 = std::make_shared<ct::market::MarketDataStore>();
    ct::bridge::Mt5TcpServer srv1(cfg, "00112233445566778899aabbccddeeff", clk, 1u);
    ct::risk::RiskManager r1(cfg);
    ct::execution::OrderManager om1(clk, srv1, r1, j1, p1, sp1, md1);
    om1.trigger_kill_switch_hard("Latch persistente pre-restart");
    REQUIRE(j1.is_kill_switch_latched());
    p1.stop();
    j1.close();

    // Riapertura da zero (cold start) -> deve ereditare latched=true
    ct::storage::IntentJournal j2;
    ct::storage::PersistenceWriter p2;
    j2.open(j_path);
    p2.start(t_path);
    ct::bridge::Mt5TcpServer srv2(cfg, "00112233445566778899aabbccddeeff", clk, 2u);
    ct::risk::RiskManager r2(cfg);
    ct::execution::OrderManager om2(clk, srv2, r2, j2, p2, sp1, md1);
    om2.load_state_from_journal();
    REQUIRE(om2.is_kill_switch_latched());
    REQUIRE(r2.is_kill_switch_latched());
    REQUIRE(r2.evaluate(make_valid_buy_intent(acc_key), make_valid_risk_ctx(acc_key)).rule_id == "R00_KILL_SWITCH");

    om2.reset_kill_switch();
    REQUIRE(!om2.is_kill_switch_latched());
    REQUIRE(!r2.is_kill_switch_latched());
    REQUIRE(!j2.is_kill_switch_latched());

    p2.stop();
    j2.close();
}
