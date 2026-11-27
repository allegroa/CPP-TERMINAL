#include "bridge/mt5_session.hpp"

#include "protocol/binary_v2.hpp"
#include "protocol/hmac_auth.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace cpp_terminal::bridge {

namespace {

inline constexpr std::size_t kMaxTxQueueFrames = 4096u;
inline constexpr std::int64_t kAuthTimeoutMs = 2000;

}  // namespace

Mt5Session::Mt5Session(
    std::uint64_t session_id,
    asio::ip::tcp::socket socket,
    const core::ServerConfig& server_cfg,
    std::string hmac_secret,
    std::uint64_t epoch,
    const core::IClock& clock,
    std::shared_ptr<SessionRegistry> registry,
    SessionCallbacks callbacks)
    : session_id_(session_id),
      socket_(std::move(socket)),
      auth_timer_(socket_.get_executor()),
      heartbeat_timer_(socket_.get_executor()),
      server_cfg_(server_cfg),
      hmac_secret_(std::move(hmac_secret)),
      epoch_(epoch),
      clock_(clock),
      registry_(std::move(registry)),
      callbacks_(std::move(callbacks)),
      parser_(server_cfg_.default_max_frame_bytes) {}

void Mt5Session::start() {
    auto self = shared_from_this();
    asio::post(socket_.get_executor(), [self]() {
        if (self->closing_) {
            return;
        }
        std::error_code ec;
        self->socket_.set_option(asio::ip::tcp::no_delay(true), ec);

        self->nonce_hex_ = protocol::generate_nonce_hex(16u);
        protocol::AuthChallengeMsg challenge;
        challenge.nonce_hex = self->nonce_hex_;
        challenge.proto_max = protocol::kProtocolVersion;

        auto frame = protocol::build_json_frame(
            protocol::MsgType::AuthChallenge,
            protocol::Channel::Ctrl,
            protocol::kFlagPriority,
            static_cast<std::uint8_t>(self->epoch_ & 0xFFu),
            ++self->tx_seq_,
            protocol::to_json(challenge));

        self->enqueue_frame_on_io(std::move(frame), true);
        self->arm_auth_timer();
        self->do_read();
    });
}

void Mt5Session::close() {
    auto self = shared_from_this();
    asio::post(socket_.get_executor(), [self]() { self->close_on_io(); });
}

void Mt5Session::send_frame(std::vector<std::uint8_t> frame, bool priority) {
    auto self = shared_from_this();
    asio::post(socket_.get_executor(), [self, f = std::move(frame), priority]() mutable {
        self->enqueue_frame_on_io(std::move(f), priority);
    });
}

void Mt5Session::arm_auth_timer() {
    auth_timer_.expires_after(std::chrono::milliseconds(kAuthTimeoutMs));
    auto self = shared_from_this();
    auth_timer_.async_wait([self](const std::error_code& ec) {
        if (ec || self->closing_ || self->authenticated_) {
            return;
        }
        spdlog::warn("Sessione MT5 #{} chiusa per timeout autenticazione ({} ms)",
                     self->session_id_,
                     kAuthTimeoutMs);
        self->close_on_io();
    });
}

void Mt5Session::arm_heartbeat_timer() {
    if (closing_ || !authenticated_) {
        return;
    }
    heartbeat_timer_.expires_after(std::chrono::milliseconds(server_cfg_.heartbeat_interval_ms));
    auto self = shared_from_this();
    heartbeat_timer_.async_wait([self](const std::error_code& ec) {
        if (ec || self->closing_ || !self->authenticated_) {
            return;
        }
        protocol::PingPongMsg ping;
        ping.t_pc_send_us = self->clock_.monotonic_us();
        auto frame = protocol::build_json_frame(
            protocol::MsgType::Ping,
            self->channel_,
            protocol::kFlagPriority,
            static_cast<std::uint8_t>(self->epoch_ & 0xFFu),
            ++self->tx_seq_,
            protocol::to_json(ping));
        self->enqueue_frame_on_io(std::move(frame), true);
        self->arm_heartbeat_timer();
    });
}

void Mt5Session::do_read() {
    if (closing_) {
        return;
    }
    auto self = shared_from_this();
    socket_.async_read_some(
        asio::buffer(read_buf_),
        [self](const std::error_code& ec, std::size_t bytes_transferred) {
            if (ec) {
                if (ec != asio::error::operation_aborted && ec != asio::error::eof) {
                    spdlog::debug("Lettura TCP chiusa sessione #{}: {}", self->session_id_, ec.message());
                }
                self->close_on_io();
                return;
            }

            self->parser_.feed(std::span<const std::uint8_t>(self->read_buf_.data(), bytes_transferred));
            protocol::DecodedMessage msg;
            std::string parse_err;
            while (self->parser_.next_message(msg, parse_err)) {
                self->handle_message(msg);
                if (self->closing_) {
                    return;
                }
            }
            if (!parse_err.empty()) {
                spdlog::warn("Errore framing sessione #{}: {}", self->session_id_, parse_err);
                self->close_on_io();
                return;
            }

            self->do_read();
        });
}

void Mt5Session::enqueue_frame_on_io(std::vector<std::uint8_t> frame, bool priority) {
    if (closing_ || frame.empty()) {
        return;
    }

    if (tx_queue_.size() >= kMaxTxQueueFrames) {
        if (!priority) {
            return;  // Scarta frame non prioritario sotto congestione
        }
        if (tx_queue_.size() > 1u) {
            tx_queue_.pop_back();
        }
    }

    const bool was_idle = tx_queue_.empty();
    if (priority && tx_queue_.size() > 1u) {
        // Preserva index 0 attualmente in volo di async_write
        tx_queue_.insert(tx_queue_.begin() + 1, std::move(frame));
    } else {
        tx_queue_.push_back(std::move(frame));
    }

    if (was_idle) {
        do_write();
    }
}

void Mt5Session::do_write() {
    if (tx_queue_.empty() || !socket_.is_open()) {
        return;
    }
    auto self = shared_from_this();
    asio::async_write(
        socket_,
        asio::buffer(tx_queue_.front()),
        [self](const std::error_code& ec, std::size_t /*bytes_written*/) {
            if (ec) {
                if (ec != asio::error::operation_aborted) {
                    spdlog::debug("Scrittura TCP fallita sessione #{}: {}", self->session_id_, ec.message());
                }
                self->close_on_io();
                return;
            }
            self->tx_queue_.pop_front();
            if (!self->tx_queue_.empty() && !self->closing_) {
                self->do_write();
            }
        });
}

void Mt5Session::handle_message(const protocol::DecodedMessage& msg) {
    const auto type = static_cast<protocol::MsgType>(msg.header.msg_type);
    const auto now_us = clock_.monotonic_us();

    // Gestione ad altissima frequenza per frame binari (es. TickV2 50B con kFlagBinary)
    if ((msg.header.flags & protocol::kFlagBinary) != 0) {
        if (!authenticated_) {
            spdlog::warn("Sessione #{} ha inviato frame binario prima di HELLO", session_id_);
            close_on_io();
            return;
        }

        if (type == protocol::MsgType::Tick) {
            protocol::TickMsg tick;
            if (protocol::decode_tick_v2(msg.payload, tick)) {
                if (tick.symbol.empty() && tick.sym_id < subscribe_symbols_.size()) {
                    tick.symbol = subscribe_symbols_[tick.sym_id];
                }
                if (registry_) {
                    registry_->on_tick(key_, tick, now_us);
                }
                if (callbacks_.on_tick) {
                    callbacks_.on_tick(key_, tick);
                }
            } else {
                spdlog::warn("Decodifica binaria TickV2 fallita su sessione #{}", session_id_);
            }
            return;
        }
    }

    const auto j = nlohmann::json::parse(msg.payload_text(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        spdlog::warn("Payload JSON invalido su sessione #{}", session_id_);
        return;
    }

    if (!authenticated_) {
        if (type != protocol::MsgType::Hello) {
            spdlog::warn("Sessione #{} ha inviato msg_type={} prima di HELLO",
                         session_id_,
                         static_cast<int>(msg.header.msg_type));
            close_on_io();
            return;
        }
        handle_hello(j);
        return;
    }

    switch (type) {
        case protocol::MsgType::Ping: {
            auto ping = protocol::decode_ping_pong(j);
            ping.t_pc_recv_us = now_us;
            if (ping.t_pc_send_us <= 0) {
                ping.t_pc_send_us = now_us;
            }
            if (registry_) {
                registry_->on_ping_pong(key_, channel_, ping, now_us);
            }
            if (callbacks_.on_ping_pong) {
                callbacks_.on_ping_pong(key_, ping, now_us);
            }
            auto pong_frame = protocol::build_json_frame(
                protocol::MsgType::Pong,
                channel_,
                protocol::kFlagPriority,
                static_cast<std::uint8_t>(epoch_ & 0xFFu),
                msg.header.seq_or_req_id,
                protocol::to_json(ping));
            enqueue_frame_on_io(std::move(pong_frame), true);
            break;
        }
        case protocol::MsgType::Pong: {
            auto pong = protocol::decode_ping_pong(j);
            pong.t_pc_recv_us = now_us;
            if (registry_) {
                registry_->on_ping_pong(key_, channel_, pong, now_us);
            }
            if (callbacks_.on_ping_pong) {
                callbacks_.on_ping_pong(key_, pong, now_us);
            }
            break;
        }
        case protocol::MsgType::Tick: {
            const auto tick = protocol::decode_tick(j);
            if (registry_) {
                registry_->on_tick(key_, tick, now_us);
            }
            if (callbacks_.on_tick) {
                callbacks_.on_tick(key_, tick);
            }
            break;
        }
        case protocol::MsgType::AccountSnapshot: {
            const auto snap = protocol::decode_account_snapshot(j);
            if (registry_) {
                registry_->on_account_snapshot(key_, snap, now_us);
            }
            if (callbacks_.on_account_snapshot) {
                callbacks_.on_account_snapshot(key_, snap, now_us);
            }
            break;
        }
        case protocol::MsgType::CmdAck: {
            if (callbacks_.on_cmd_ack) {
                callbacks_.on_cmd_ack(key_, protocol::decode_cmd_ack(j));
            }
            break;
        }
        case protocol::MsgType::TradeEvent: {
            if (callbacks_.on_trade_event) {
                callbacks_.on_trade_event(key_, protocol::decode_trade_event(j));
            }
            break;
        }
        case protocol::MsgType::CmdReply: {
            if (callbacks_.on_cmd_reply) {
                auto reply = protocol::decode_cmd_reply(j);
                if (reply.req_id == 0u) {
                    reply.req_id = msg.header.seq_or_req_id;
                }
                callbacks_.on_cmd_reply(reply);
            }
            break;
        }
        default:
            spdlog::debug("Messaggio non gestito in M1 msg_type={} su sessione #{}",
                          static_cast<int>(msg.header.msg_type),
                          session_id_);
            break;
    }
}

void Mt5Session::handle_hello(const nlohmann::json& payload) {
    const auto hello = protocol::decode_hello(payload);

    const bool hmac_ok = protocol::verify_hello_hmac(
        hmac_secret_,
        nonce_hex_,
        hello.login,
        hello.server,
        hello.channel,
        hello.hmac_hex);

    if (!hmac_ok) {
        spdlog::warn("Autenticazione HMAC FALLITA su sessione #{} (server={}, login={}, ch={})",
                     session_id_,
                     hello.server,
                     hello.login,
                     protocol::channel_to_string(hello.channel));
        protocol::HelloAckMsg ack;
        ack.accepted = false;
        ack.reason = "HMAC_INVALID";
        auto frame = protocol::build_json_frame(
            protocol::MsgType::HelloAck,
            protocol::Channel::Ctrl,
            protocol::kFlagPriority,
            0u,
            0u,
            protocol::to_json(ack));
        enqueue_frame_on_io(std::move(frame), true);
        // Chiude dopo piccolo delay per consentire l'invio dell'ACK di rifiuto
        auth_timer_.expires_after(std::chrono::milliseconds(50));
        auto self = shared_from_this();
        auth_timer_.async_wait([self](const std::error_code&) { self->close_on_io(); });
        return;
    }

    AccountAuthPolicy policy;
    policy.accepted = true;
    policy.label = hello.server;
    if (callbacks_.validate_account) {
        policy = callbacks_.validate_account(hello);
    }

    if (!policy.accepted) {
        spdlog::warn("Account rifiutato su sessione #{}: {}", session_id_, policy.reason);
        protocol::HelloAckMsg ack;
        ack.accepted = false;
        ack.reason = policy.reason;
        auto frame = protocol::build_json_frame(
            protocol::MsgType::HelloAck,
            protocol::Channel::Ctrl,
            protocol::kFlagPriority,
            0u,
            0u,
            protocol::to_json(ack));
        enqueue_frame_on_io(std::move(frame), true);
        auth_timer_.expires_after(std::chrono::milliseconds(50));
        auto self = shared_from_this();
        auth_timer_.async_wait([self](const std::error_code&) { self->close_on_io(); });
        return;
    }

    authenticated_ = true;
    auth_timer_.cancel();
    key_ = core::AccountKey{hello.server, hello.login};
    channel_ = hello.channel;
    hello_info_ = hello;
    subscribe_symbols_ = policy.subscribe_symbols;
    parser_.set_max_frame_bytes(policy.max_frame_bytes);

    const auto now_us = clock_.monotonic_us();
    if (registry_) {
        registry_->on_channel_authenticated(session_id_, hello, policy.label, policy.trading_allowed, now_us);
    }

    protocol::HelloAckMsg ack;
    ack.accepted = true;
    ack.reason = "OK";
    ack.epoch = epoch_;
    ack.subscribe_symbols = policy.subscribe_symbols;
    ack.heartbeat_ms = server_cfg_.heartbeat_interval_ms;
    ack.snapshot_ms = 1000;
    ack.failsafe = policy.failsafe;
    ack.clock_sync_t0_us = now_us;
    ack.max_frame_bytes = policy.max_frame_bytes;

    auto frame = protocol::build_json_frame(
        protocol::MsgType::HelloAck,
        channel_,
        protocol::kFlagPriority,
        static_cast<std::uint8_t>(epoch_ & 0xFFu),
        ++tx_seq_,
        protocol::to_json(ack));
    enqueue_frame_on_io(std::move(frame), true);

    spdlog::info("Sessione MT5 #{} autenticata: {}:{} [{}] mode={} margin={} trading={} ea_version={}",
                 session_id_,
                 hello.server,
                 hello.login,
                 protocol::channel_to_string(hello.channel),
                 protocol::trade_mode_to_string(hello.trade_mode),
                 protocol::margin_mode_to_string(hello.margin_mode),
                 policy.trading_allowed ? "ABILITATO" : "SOLA_LETTURA",
                 hello.ea_version.empty() ? "N/A" : hello.ea_version);

    if (callbacks_.on_authenticated) {
        callbacks_.on_authenticated(shared_from_this());
    }

    arm_heartbeat_timer();
}

void Mt5Session::close_on_io() {
    if (closing_) {
        return;
    }
    closing_ = true;
    auth_timer_.cancel();
    heartbeat_timer_.cancel();

    std::error_code ec;
    if (socket_.is_open()) {
        socket_.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
        socket_.close(ec);
    }

    if (!close_notified_) {
        close_notified_ = true;
        if (authenticated_ && registry_) {
            registry_->on_channel_disconnected(key_, channel_, session_id_, clock_.monotonic_us());
        }
        if (callbacks_.on_closed) {
            callbacks_.on_closed(session_id_);
        }
    }
}

}  // namespace cpp_terminal::bridge
