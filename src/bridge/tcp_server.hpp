#pragma once

#include "bridge/mt5_session.hpp"
#include "bridge/session_registry.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "protocol/frame.hpp"
#include "protocol/messages.hpp"

#include <asio.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace cpp_terminal::bridge {

struct ServerEventHooks {
    std::function<void(const std::shared_ptr<Mt5Session>&)> on_authenticated;
    std::function<void(const core::AccountKey&, const protocol::TickMsg&)> on_tick;
    std::function<void(const core::AccountKey&, const protocol::PingPongMsg&, core::TimestampUs)> on_ping_pong;
    std::function<void(const core::AccountKey&, const protocol::AccountSnapshotMsg&, core::TimestampUs)> on_account_snapshot;
    std::function<void(const core::AccountKey&, const protocol::CmdAckMsg&)> on_cmd_ack;
    std::function<void(const core::AccountKey&, const protocol::TradeEventMsg&)> on_trade_event;
};

// Server TCP asincrono multi-sessione (Standalone Asio IOCP) per bridge MT5 DATA/EXEC
class Mt5TcpServer final {
public:
    using ReplyCallback = std::function<void(const protocol::CmdReplyMsg&)>;

    Mt5TcpServer(
        core::AppConfig config,
        std::string hmac_secret,
        const core::IClock& clock,
        std::uint64_t initial_epoch = 1u);
    ~Mt5TcpServer();

    Mt5TcpServer(const Mt5TcpServer&) = delete;
    Mt5TcpServer& operator=(const Mt5TcpServer&) = delete;

    void set_event_hooks(ServerEventHooks hooks);
    void update_config(core::AppConfig config);
    [[nodiscard]] core::AppConfig config_snapshot() const;

    bool start();
    void stop();

    // Invia un comando JSON al canale indicato (o all'altro disponibile) tracciando la risposta via req_id
    std::uint32_t send_command(
        const core::AccountKey& key,
        protocol::Channel preferred_channel,
        protocol::MsgType msg_type,
        const nlohmann::json& payload,
        ReplyCallback on_reply,
        std::int32_t timeout_ms = 5000);

    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint16_t bound_port() const noexcept { return bound_port_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t epoch() const noexcept { return epoch_; }
    [[nodiscard]] std::shared_ptr<SessionRegistry> registry() const noexcept { return registry_; }

private:
    struct ChannelSlot {
        core::AccountKey key;
        protocol::Channel channel = protocol::Channel::Ctrl;
        auto operator<=>(const ChannelSlot&) const = default;
    };

    struct PendingRequest {
        std::shared_ptr<asio::steady_timer> timer;
        ReplyCallback callback;
    };

    void do_accept();
    void arm_watchdog_timer();
    AccountAuthPolicy evaluate_policy(const protocol::HelloMsg& hello) const;
    void register_authenticated_session(const std::shared_ptr<Mt5Session>& session);
    void unregister_session(std::uint64_t session_id);
    void resolve_cmd_reply(const protocol::CmdReplyMsg& reply);

    mutable std::mutex config_mutex_;
    core::AppConfig config_;
    std::string hmac_secret_;
    const core::IClock& clock_;
    std::uint64_t epoch_ = 1u;
    std::shared_ptr<SessionRegistry> registry_;

    asio::io_context io_;
    asio::ip::tcp::acceptor acceptor_;
    asio::steady_timer watchdog_timer_;
    std::optional<asio::executor_work_guard<asio::io_context::executor_type>> work_guard_;
    std::thread io_thread_;

    std::atomic<bool> running_{false};
    std::atomic<std::uint16_t> bound_port_{0u};
    std::atomic<std::uint64_t> next_session_id_{0u};
    std::atomic<std::uint32_t> next_req_id_{0u};

    mutable std::mutex hooks_mutex_;
    ServerEventHooks hooks_;

    mutable std::mutex sessions_mutex_;
    std::map<std::uint64_t, std::shared_ptr<Mt5Session>> all_sessions_;
    std::map<ChannelSlot, std::shared_ptr<Mt5Session>> routed_sessions_;
    std::map<std::uint32_t, PendingRequest> pending_requests_;
};

}  // namespace cpp_terminal::bridge
