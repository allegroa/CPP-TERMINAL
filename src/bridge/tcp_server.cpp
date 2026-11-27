#include "bridge/tcp_server.hpp"

#include "protocol/codec.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>
#include <vector>

namespace cpp_terminal::bridge {

Mt5TcpServer::Mt5TcpServer(
    core::AppConfig config,
    std::string hmac_secret,
    const core::IClock& clock,
    std::uint64_t initial_epoch)
    : config_(std::move(config)),
      hmac_secret_(std::move(hmac_secret)),
      clock_(clock),
      epoch_(initial_epoch),
      registry_(std::make_shared<SessionRegistry>()),
      acceptor_(io_),
      watchdog_timer_(io_) {}

Mt5TcpServer::~Mt5TcpServer() {
    stop();
}

void Mt5TcpServer::set_event_hooks(ServerEventHooks hooks) {
    std::lock_guard<std::mutex> lock(hooks_mutex_);
    hooks_ = std::move(hooks);
}

void Mt5TcpServer::update_config(core::AppConfig config) {
    core::AppConfig snap;
    {
        std::lock_guard<std::mutex> lock(config_mutex_);
        config_ = std::move(config);
        snap = config_;
    }
    if (registry_) {
        registry_->apply_config_policies(snap);
    }
}

core::AppConfig Mt5TcpServer::config_snapshot() const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    return config_;
}

bool Mt5TcpServer::start() {
    if (running_.load(std::memory_order_acquire)) {
        return true;
    }

    core::ServerConfig srv_cfg;
    {
        std::lock_guard<std::mutex> lock(config_mutex_);
        srv_cfg = config_.server;
    }

    std::error_code ec;
    const auto addr = asio::ip::make_address(srv_cfg.bind_address, ec);
    if (ec) {
        spdlog::error("Indirizzo bind non valido '{}': {}", srv_cfg.bind_address, ec.message());
        return false;
    }

    const asio::ip::tcp::endpoint endpoint(addr, srv_cfg.port);
    acceptor_.open(endpoint.protocol(), ec);
    if (ec) {
        spdlog::error("Impossibile aprire acceptor TCP: {}", ec.message());
        return false;
    }

#ifdef _WIN32
    {
        const int exclusive = 1;
        ::setsockopt(acceptor_.native_handle(),
                     SOL_SOCKET,
                     SO_EXCLUSIVEADDRUSE,
                     reinterpret_cast<const char*>(&exclusive),
                     sizeof(exclusive));
    }
#else
    acceptor_.set_option(asio::ip::tcp::acceptor::reuse_address(true), ec);
#endif
    acceptor_.bind(endpoint, ec);
    if (ec) {
        spdlog::error("Bind TCP fallita su {}:{}: {}", srv_cfg.bind_address, srv_cfg.port, ec.message());
        acceptor_.close(ec);
        return false;
    }

    acceptor_.listen(asio::socket_base::max_listen_connections, ec);
    if (ec) {
        spdlog::error("Listen TCP fallita: {}", ec.message());
        acceptor_.close(ec);
        return false;
    }

    const auto local_ep = acceptor_.local_endpoint(ec);
    bound_port_.store(local_ep.port(), std::memory_order_release);

    work_guard_.emplace(asio::make_work_guard(io_));
    running_.store(true, std::memory_order_release);

    do_accept();
    arm_watchdog_timer();

    io_thread_ = std::thread([this]() { io_.run(); });

    spdlog::info("Mt5TcpServer in ascolto su {}:{} (epoch={})",
                 srv_cfg.bind_address,
                 bound_port_.load(std::memory_order_acquire),
                 epoch_);
    return true;
}

void Mt5TcpServer::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    std::vector<std::shared_ptr<Mt5Session>> to_close;
    std::vector<PendingRequest> to_cancel;
    {
        std::lock_guard<std::mutex> lock(sessions_mutex_);
        for (const auto& [id, sess] : all_sessions_) {
            (void)id;
            to_close.push_back(sess);
        }
        all_sessions_.clear();
        routed_sessions_.clear();
        for (auto& [req_id, pending] : pending_requests_) {
            (void)req_id;
            to_cancel.push_back(std::move(pending));
        }
        pending_requests_.clear();
    }

    asio::post(io_, [this, to_close = std::move(to_close), to_cancel = std::move(to_cancel)]() mutable {
        std::error_code ec;
        acceptor_.close(ec);
        watchdog_timer_.cancel();
        for (auto& sess : to_close) {
            if (sess) {
                sess->close();
            }
        }
        for (auto& p : to_cancel) {
            if (p.timer) {
                p.timer->cancel();
            }
            if (p.callback) {
                protocol::CmdReplyMsg reply;
                reply.ok = false;
                reply.err_msg = "Server arrestato";
                p.callback(reply);
            }
        }
    });

    work_guard_.reset();
    if (io_thread_.joinable()) {
        io_thread_.join();
    }
    io_.restart();
    bound_port_.store(0u, std::memory_order_release);
}

void Mt5TcpServer::do_accept() {
    if (!running_.load(std::memory_order_acquire)) {
        return;
    }

    acceptor_.async_accept([this](const std::error_code& ec, asio::ip::tcp::socket socket) {
        if (!running_.load(std::memory_order_acquire)) {
            return;
        }
        if (!ec) {
            const std::uint64_t sid = ++next_session_id_;
            SessionCallbacks cb;
            cb.validate_account = [this](const protocol::HelloMsg& hello) { return evaluate_policy(hello); };
            cb.on_authenticated = [this](std::shared_ptr<Mt5Session> s) { register_authenticated_session(s); };
            cb.on_closed = [this](std::uint64_t closed_id) { unregister_session(closed_id); };
            cb.on_cmd_reply = [this](const protocol::CmdReplyMsg& reply) { resolve_cmd_reply(reply); };
            cb.on_cmd_ack = [this](const core::AccountKey& key, const protocol::CmdAckMsg& ack) {
                std::function<void(const core::AccountKey&, const protocol::CmdAckMsg&)> fn;
                {
                    std::lock_guard<std::mutex> lock(hooks_mutex_);
                    fn = hooks_.on_cmd_ack;
                }
                if (fn) {
                    fn(key, ack);
                }
            };
            cb.on_trade_event = [this](const core::AccountKey& key, const protocol::TradeEventMsg& ev) {
                std::function<void(const core::AccountKey&, const protocol::TradeEventMsg&)> fn;
                {
                    std::lock_guard<std::mutex> lock(hooks_mutex_);
                    fn = hooks_.on_trade_event;
                }
                if (fn) {
                    fn(key, ev);
                }
            };
            cb.on_tick = [this](const core::AccountKey& key, const protocol::TickMsg& tick) {
                std::function<void(const core::AccountKey&, const protocol::TickMsg&)> fn;
                {
                    std::lock_guard<std::mutex> lock(hooks_mutex_);
                    fn = hooks_.on_tick;
                }
                if (fn) {
                    fn(key, tick);
                }
            };
            cb.on_ping_pong = [this](
                                  const core::AccountKey& key,
                                  const protocol::PingPongMsg& msg,
                                  core::TimestampUs now_us) {
                std::function<void(const core::AccountKey&, const protocol::PingPongMsg&, core::TimestampUs)> fn;
                {
                    std::lock_guard<std::mutex> lock(hooks_mutex_);
                    fn = hooks_.on_ping_pong;
                }
                if (fn) {
                    fn(key, msg, now_us);
                }
            };
            cb.on_account_snapshot = [this](
                                         const core::AccountKey& key,
                                         const protocol::AccountSnapshotMsg& snap,
                                         core::TimestampUs now_us) {
                std::function<void(const core::AccountKey&, const protocol::AccountSnapshotMsg&, core::TimestampUs)> fn;
                {
                    std::lock_guard<std::mutex> lock(hooks_mutex_);
                    fn = hooks_.on_account_snapshot;
                }
                if (fn) {
                    fn(key, snap, now_us);
                }
            };

            core::ServerConfig srv_cfg;
            {
                std::lock_guard<std::mutex> lock(config_mutex_);
                srv_cfg = config_.server;
            }
            auto session = std::make_shared<Mt5Session>(
                sid,
                std::move(socket),
                srv_cfg,
                hmac_secret_,
                epoch_,
                clock_,
                registry_,
                std::move(cb));

            {
                std::lock_guard<std::mutex> lock(sessions_mutex_);
                all_sessions_[sid] = session;
            }
            session->start();
        } else if (ec != asio::error::operation_aborted) {
            spdlog::warn("Errore accept TCP: {}", ec.message());
        }

        do_accept();
    });
}

void Mt5TcpServer::arm_watchdog_timer() {
    if (!running_.load(std::memory_order_acquire)) {
        return;
    }
    watchdog_timer_.expires_after(std::chrono::milliseconds(500));
    watchdog_timer_.async_wait([this](const std::error_code& ec) {
        if (ec || !running_.load(std::memory_order_acquire)) {
            return;
        }
        std::int32_t degraded_ms = 2000;
        std::int32_t timeout_ms = 3000;
        {
            std::lock_guard<std::mutex> lock(config_mutex_);
            degraded_ms = config_.server.degraded_threshold_ms;
            timeout_ms = config_.server.heartbeat_timeout_ms;
        }
        const auto timed_out = registry_->evaluate_timeouts(
            clock_.monotonic_us(),
            degraded_ms,
            timeout_ms);
        for (const auto& key : timed_out) {
            spdlog::warn("Heartbeat timeout su account {}:{} -> stato DEGRADED", key.server, key.login);
        }
        arm_watchdog_timer();
    });
}

AccountAuthPolicy Mt5TcpServer::evaluate_policy(const protocol::HelloMsg& hello) const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    AccountAuthPolicy pol;
    pol.accepted = true;
    pol.label = hello.server;
    pol.max_frame_bytes = config_.server.default_max_frame_bytes;
    // Default 20 coppie FX-G8 (ARC-02 / ALG-06)
    pol.subscribe_symbols = {
        "EURUSD", "GBPUSD", "USDJPY", "USDCHF", "AUDUSD",
        "NZDUSD", "USDCAD", "EURGBP", "EURJPY", "EURCHF",
        "EURAUD", "EURNZD", "EURCAD", "GBPJPY", "GBPCHF",
        "GBPAUD", "GBPCAD", "AUDJPY", "AUDCAD", "NZDJPY"
    };

    if (hello.margin_mode != core::MarginMode::Hedging) {
        spdlog::warn("Account {}:{} margin_mode non e' HEDGING (valore={}) - Ammissione in POOL_DEMO sara' bloccata (ERR-16)",
                     hello.server, hello.login, static_cast<int>(hello.margin_mode));
    }

    for (const auto& acc : config_.accounts) {
        const bool server_match = (acc.server == hello.server);
        const bool login_match = (acc.login == hello.login || acc.login == 0);
        if (server_match && login_match) {
            if (!acc.enabled) {
                pol.accepted = false;
                pol.reason = "ACCOUNT_DISABLED";
                return pol;
            }
            pol.label = acc.label.empty() ? hello.server : acc.label;
            const bool live_ok = (hello.trade_mode != core::TradeMode::Live) || config_.security.allow_live_trading;
            pol.trading_allowed = acc.trading_enabled && live_ok;
            if (!acc.symbol_whitelist.empty()) {
                pol.subscribe_symbols = acc.symbol_whitelist;
            }
            pol.failsafe.ping_timeout_ms = acc.failsafe.ping_timeout_ms;
            pol.failsafe.action = acc.failsafe.action;
            return pol;
        }
    }

    // Account non ancora censito in app.json ma con HMAC valido: ammesso in sola lettura
    pol.trading_allowed = false;
    return pol;
}

void Mt5TcpServer::register_authenticated_session(const std::shared_ptr<Mt5Session>& session) {
    if (!session) {
        return;
    }
    std::shared_ptr<Mt5Session> old_session;
    {
        std::lock_guard<std::mutex> lock(sessions_mutex_);
        const ChannelSlot slot{session->account_key(), session->channel()};
        if (auto it = routed_sessions_.find(slot); it != routed_sessions_.end() && it->second != session) {
            old_session = it->second;
        }
        routed_sessions_[slot] = session;
    }
    if (old_session) {
        spdlog::info("Sostituita vecchia sessione #{} su stesso slot {}:{}",
                     old_session->session_id(),
                     session->account_key().server,
                     session->account_key().login);
        old_session->close();
    }

    std::function<void(const std::shared_ptr<Mt5Session>&)> auth_hook;
    {
        std::lock_guard<std::mutex> lock(hooks_mutex_);
        auth_hook = hooks_.on_authenticated;
    }
    if (auth_hook) {
        auth_hook(session);
    }
}

void Mt5TcpServer::unregister_session(std::uint64_t session_id) {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    auto it = all_sessions_.find(session_id);
    if (it == all_sessions_.end()) {
        return;
    }
    const auto sess = it->second;
    all_sessions_.erase(it);

    if (sess && sess->is_authenticated()) {
        const ChannelSlot slot{sess->account_key(), sess->channel()};
        auto rit = routed_sessions_.find(slot);
        if (rit != routed_sessions_.end() && rit->second == sess) {
            routed_sessions_.erase(rit);
        }
    }
}

std::uint32_t Mt5TcpServer::send_command(
    const core::AccountKey& key,
    protocol::Channel preferred_channel,
    protocol::MsgType msg_type,
    const nlohmann::json& payload,
    ReplyCallback on_reply,
    std::int32_t timeout_ms) {
    const std::uint32_t req_id = ++next_req_id_;

    std::shared_ptr<Mt5Session> target;
    protocol::Channel actual_channel = preferred_channel;
    {
        std::lock_guard<std::mutex> lock(sessions_mutex_);
        auto it = routed_sessions_.find(ChannelSlot{key, preferred_channel});
        if (it != routed_sessions_.end()) {
            target = it->second;
        } else {
            const auto fallback = (preferred_channel == protocol::Channel::Exec)
                                      ? protocol::Channel::Data
                                      : protocol::Channel::Exec;
            auto fit = routed_sessions_.find(ChannelSlot{key, fallback});
            if (fit != routed_sessions_.end()) {
                target = fit->second;
                actual_channel = fallback;
            }
        }
    }

    if (!target || !running_.load(std::memory_order_acquire)) {
        if (on_reply) {
            protocol::CmdReplyMsg err;
            err.req_id = req_id;
            err.ok = false;
            err.err_msg = "Sessione MT5 non connessa";
            on_reply(err);
        }
        return req_id;
    }

    if (on_reply) {
        auto timer = std::make_shared<asio::steady_timer>(io_);
        {
            std::lock_guard<std::mutex> lock(sessions_mutex_);
            pending_requests_[req_id] = PendingRequest{timer, std::move(on_reply)};
        }
        asio::post(io_, [this, req_id, timer, timeout_ms]() {
            timer->expires_after(std::chrono::milliseconds(timeout_ms));
            timer->async_wait([this, req_id](const std::error_code& ec) {
                if (ec) {
                    return;
                }
                ReplyCallback cb;
                {
                    std::lock_guard<std::mutex> lock(sessions_mutex_);
                    auto pit = pending_requests_.find(req_id);
                    if (pit == pending_requests_.end()) {
                        return;
                    }
                    cb = std::move(pit->second.callback);
                    pending_requests_.erase(pit);
                }
                if (cb) {
                    protocol::CmdReplyMsg timeout_reply;
                    timeout_reply.req_id = req_id;
                    timeout_reply.ok = false;
                    timeout_reply.err_msg = "Timeout risposta comando MT5";
                    cb(timeout_reply);
                }
            });
        });
    }

    auto frame = protocol::build_json_frame(
        msg_type,
        actual_channel,
        protocol::kFlagPriority,
        static_cast<std::uint8_t>(epoch_ & 0xFFu),
        req_id,
        payload);
    target->send_frame(std::move(frame), true);
    return req_id;
}

void Mt5TcpServer::resolve_cmd_reply(const protocol::CmdReplyMsg& reply) {
    PendingRequest req;
    {
        std::lock_guard<std::mutex> lock(sessions_mutex_);
        auto it = pending_requests_.find(reply.req_id);
        if (it == pending_requests_.end()) {
            return;
        }
        req = std::move(it->second);
        pending_requests_.erase(it);
    }

    if (req.timer) {
        std::error_code ec;
        req.timer->cancel();
    }
    if (req.callback) {
        req.callback(reply);
    }
}

}  // namespace cpp_terminal::bridge
