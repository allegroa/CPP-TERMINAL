#pragma once

#include "bridge/session_registry.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "protocol/messages.hpp"

#include <asio.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::bridge {

struct AccountAuthPolicy {
    bool accepted = false;
    std::string reason;
    std::string label;
    bool trading_allowed = false;
    std::vector<std::string> subscribe_symbols;
    protocol::FailsafePolicyMsg failsafe;
    std::uint32_t max_frame_bytes = protocol::kDefaultMaxFrameBytes;
};

struct SessionCallbacks {
    std::function<AccountAuthPolicy(const protocol::HelloMsg&)> validate_account;
    std::function<void(std::shared_ptr<class Mt5Session>)> on_authenticated;
    std::function<void(std::uint64_t session_id)> on_closed;
    std::function<void(const core::AccountKey&, const protocol::CmdAckMsg&)> on_cmd_ack;
    std::function<void(const protocol::CmdReplyMsg&)> on_cmd_reply;
    std::function<void(const core::AccountKey&, const protocol::TickMsg&)> on_tick;
    std::function<void(const core::AccountKey&, const protocol::PingPongMsg&, core::TimestampUs)> on_ping_pong;
    std::function<void(const core::AccountKey&, const protocol::AccountSnapshotMsg&, core::TimestampUs)> on_account_snapshot;
    std::function<void(const core::AccountKey&, const protocol::TradeEventMsg&)> on_trade_event;
};

// Singola sessione TCP verso un EA MT5 (canale DATA oppure EXEC)
class Mt5Session final : public std::enable_shared_from_this<Mt5Session> {
public:
    Mt5Session(
        std::uint64_t session_id,
        asio::ip::tcp::socket socket,
        const core::ServerConfig& server_cfg,
        std::string hmac_secret,
        std::uint64_t epoch,
        const core::IClock& clock,
        std::shared_ptr<SessionRegistry> registry,
        SessionCallbacks callbacks);

    void start();
    void close();

    // Invio thread-safe di un frame gia' serializzato (con supporto priorita')
    void send_frame(std::vector<std::uint8_t> frame, bool priority = false);

    [[nodiscard]] std::uint64_t session_id() const noexcept { return session_id_; }
    [[nodiscard]] bool is_authenticated() const noexcept { return authenticated_; }
    [[nodiscard]] const core::AccountKey& account_key() const noexcept { return key_; }
    [[nodiscard]] protocol::Channel channel() const noexcept { return channel_; }
    [[nodiscard]] const protocol::HelloMsg& hello_info() const noexcept { return hello_info_; }
    [[nodiscard]] const std::vector<std::string>& subscribe_symbols() const noexcept { return subscribe_symbols_; }

private:
    void arm_auth_timer();
    void arm_heartbeat_timer();
    void do_read();
    void do_write();
    void handle_message(const protocol::DecodedMessage& msg);
    void handle_hello(const nlohmann::json& payload);
    void enqueue_frame_on_io(std::vector<std::uint8_t> frame, bool priority);
    void close_on_io();

    std::uint64_t session_id_ = 0u;
    asio::ip::tcp::socket socket_;
    asio::steady_timer auth_timer_;
    asio::steady_timer heartbeat_timer_;
    core::ServerConfig server_cfg_;
    std::string hmac_secret_;
    std::uint64_t epoch_ = 1u;
    const core::IClock& clock_;
    std::shared_ptr<SessionRegistry> registry_;
    SessionCallbacks callbacks_;

    std::string nonce_hex_;
    bool authenticated_ = false;
    bool closing_ = false;
    bool close_notified_ = false;

    core::AccountKey key_;
    protocol::Channel channel_ = protocol::Channel::Ctrl;
    protocol::HelloMsg hello_info_;
    std::vector<std::string> subscribe_symbols_;
    protocol::FrameStreamParser parser_;
    std::array<std::uint8_t, 16384> read_buf_{};
    std::deque<std::vector<std::uint8_t>> tx_queue_;
    std::uint32_t tx_seq_ = 0u;
};

}  // namespace cpp_terminal::bridge
